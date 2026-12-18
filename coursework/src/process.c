#include "process.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int wakeup[2];
static char client_path[PATH_MAX];
static volatile sig_atomic_t stop_requested;

static int server_fd(int fd) {
    int flags = fcntl(fd, F_GETFL);
    if (flags == -1 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        return -1;
    }
    return fcntl(fd, F_SETFD, FD_CLOEXEC);
}

static void wake_server(int signo) {
    int saved = errno;
    if (signo != SIGCHLD) {
        stop_requested = 1;
    }
    char byte = 1;
    while (write(wakeup[1], &byte, 1) == -1 && errno == EINTR) {
    }
    errno = saved;
}

int setup_signals(void) {
    if (pipe(wakeup) == -1 || server_fd(wakeup[0]) == -1 || server_fd(wakeup[1]) == -1) {
        return -1;
    }
    struct sigaction action = {0};
    action.sa_handler = wake_server;
    action.sa_flags = SA_NOCLDSTOP;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGCHLD, &action, NULL) == -1 ||
        sigaction(SIGTERM, &action, NULL) == -1 ||
        sigaction(SIGINT, &action, NULL) == -1 ||
        sigaction(SIGHUP, &action, NULL) == -1) {
        return -1;
    }
    return wakeup[0];
}

void drain_signals(void) {
    char buffer[128];
    while (read(wakeup[0], buffer, sizeof buffer) > 0) {
    }
}

int stopping(void) {
    return stop_requested;
}

static int check_client(void);

int resolve_client_path(void) {
    ssize_t size = readlink("/proc/self/exe", client_path, sizeof client_path);
    if (size < 0 || (size_t)size >= sizeof client_path) {
        return -1;
    }
    client_path[size] = '\0';
    char *slash = strrchr(client_path, '/');
    if (!slash || (size_t)(slash - client_path) > sizeof client_path - sizeof "/client") {
        return -1;
    }
    memcpy(slash, "/client", sizeof "/client");
    return check_client();
}

static int check_client(void) {
    struct stat st;
    if (lstat(client_path, &st) < 0) {
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        errno = EACCES;
        return -1;
    }
    return access(client_path, X_OK);
}

int open_terminal(const char *path, dev_t *device) {
    static const char prefix[] = "/dev/pts/";
    const size_t prefix_len = sizeof prefix - 1;
    if (strncmp(path, prefix, prefix_len) != 0 || !path[prefix_len]) {
        errno = EINVAL;
        return -1;
    }
    char *end;
    errno = 0;
    unsigned long number = strtoul(path + prefix_len, &end, 10);
    if (errno == ERANGE || *end || number > UINT_MAX) {
        errno = EINVAL;
        return -1;
    }
    char terminal[32];
    int len = snprintf(terminal, sizeof terminal, "%s%u", prefix, (unsigned)number);
    if (len < 0 || (size_t)len >= sizeof terminal || strcmp(path, terminal) != 0) {
        errno = EINVAL;
        return -1;
    }
    int fd = open(terminal, O_RDWR | O_NOCTTY | O_NONBLOCK | O_NOFOLLOW);
    if (fd == -1) {
        return -1;
    }
    struct stat st;
    if (!isatty(fd) || fstat(fd, &st) == -1 || fcntl(fd, F_SETFL, 0) == -1) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    *device = st.st_rdev;
    return fd;
}

static void exec_client(int terminal, int output, int input) {
    if (dup2(terminal, STDIN_FILENO) == -1 ||
        dup2(terminal, STDOUT_FILENO) == -1 ||
        dup2(terminal, STDERR_FILENO) == -1) {
        perror("dup2");
        _exit(1);
    }
    close(terminal);
    char fd_write[16];
    char fd_read[16];
    snprintf(fd_write, sizeof fd_write, "%d", output);
    snprintf(fd_read, sizeof fd_read, "%d", input);
    execl(client_path, "client", fd_write, fd_read, (char *)NULL);
    perror("exec client");
    _exit(1);
}

int start_client(struct connection *conn, int terminal) {
    int requests[2], responses[2];
    if (check_client() < 0 || pipe(requests) == -1) {
        return -1;
    }
    if (pipe(responses) == -1) {
        int saved = errno;
        close(requests[0]);
        close(requests[1]);
        errno = saved;
        return -1;
    }

    pid_t pid = -1;
    if (server_fd(requests[0]) == 0 && server_fd(responses[1]) == 0) {
        pid = fork();
    }
    if (pid == 0) {
        close(requests[0]);
        close(responses[1]);
        exec_client(terminal, requests[1], responses[0]);
    }
    int saved = errno;
    close(requests[1]);
    close(responses[0]);
    if (pid < 0) {
        close(requests[0]);
        close(responses[1]);
        errno = saved;
        return -1;
    }
    conn->pid = pid;
    conn->input = requests[0];
    conn->output = responses[1];
    return 0;
}
