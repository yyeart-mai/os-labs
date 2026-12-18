#include "exchange.h"
#include "process.h"
#include "scheduler.h"

#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_CLIENTS 32
#define OUTBOX_SIZE 64

struct frame {
    char data[RESPONSE_SIZE];
    size_t written;
    struct message *scheduled;
};

struct client {
    struct connection conn;
    struct line_reader input;
    char login[LOGIN_MAX_BYTES + 1];
    struct frame outbox[OUTBOX_SIZE];
    size_t head;
    size_t count;
    bool closing;
};

static struct client clients[MAX_CLIENTS];
static struct scheduler messages;

static struct client *find_client(const char *login) {
    for (size_t i = 0; i < MAX_CLIENTS; i++) {
        struct client *c = &clients[i];
        if (c->login[0] && strcmp(c->login, login) == 0) {
            return c;
        }
    }
    return NULL;
}

static void disconnect(struct client *c) {
    for (size_t i = 0; i < c->count; i++) {
        struct frame *frame = &c->outbox[(c->head + i) % OUTBOX_SIZE];
        if (frame->scheduled) {
            frame->scheduled->in_transit = false;
        }
    }
    close(c->conn.input);
    close(c->conn.output);
    c->conn.input = -1;
    c->conn.output = -1;
    printf("Disconnected: %s\n", c->login[0] ? c->login : "(guest)");
    c->login[0] = '\0';
    c->count = 0;
}

static void enqueue(struct client *c, const char *line, struct message *scheduled) {
    struct frame *frame = &c->outbox[(c->head + c->count) % OUTBOX_SIZE];
    snprintf(frame->data, sizeof frame->data, "%s", line);
    frame->written = 0;
    frame->scheduled = scheduled;
    c->count++;
    if (scheduled) {
        scheduled->in_transit = true;
    }
}

static void flush_output(struct client *c) {
    while (c->count) {
        struct frame *frame = &c->outbox[c->head];
        const char *rest = frame->data + frame->written;
        ssize_t n = write(c->conn.output, rest, strlen(rest));
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
            return;
        }
        if (n <= 0) {
            disconnect(c);
            return;
        }
        frame->written += (size_t)n;
        if (frame->data[frame->written]) {
            return;
        }
        if (frame->scheduled) {
            delivered(&messages, frame->scheduled);
        }
        c->head = (c->head + 1) % OUTBOX_SIZE;
        c->count--;
    }
    if (c->closing) {
        disconnect(c);
    }
}

static void dispatch_due(void) {
    collect_due(&messages, monotonic_now());
    for (struct message *m = messages.ready; m; m = m->next) {
        if (!m->in_transit) {
            struct client *c = find_client(m->recipient);
            if (c && !c->closing && c->count < OUTBOX_SIZE) {
                enqueue(c, m->line, m);
            }
        }
    }
}

static bool valid_login(const char *name) {
    if (!*name || strlen(name) > LOGIN_MAX_BYTES || strcmp(name, "me") == 0) {
        return false;
    }
    for (; *name; name++) {
        if (!isalnum((unsigned char)*name) && *name != '_' && *name != '-') {
            return false;
        }
    }
    return true;
}

static void login(struct client *c, const char *name) {
    if (!valid_login(name)) {
        enqueue(c, "Error: invalid login (1-32 letters, digits, _ or -, me reserved)\nLogin: ", NULL);
    } else if (find_client(name)) {
        enqueue(c, "Error: login taken\nLogin: ", NULL);
    } else {
        snprintf(c->login, sizeof c->login, "%s", name);
        char line[RESPONSE_SIZE];
        snprintf(line, sizeof line, "Connected as %s\n", name);
        enqueue(c, line, NULL);
    }
}

static void handle_command(struct client *c, char *line) {
    if (strcmp(line, "/exit") == 0) {
        c->closing = true;
        enqueue(c, "Disconnected\n", NULL);
        return;
    }
    if (!c->login[0]) {
        login(c, line);
        return;
    }

    char *rest = NULL;
    char *command = strtok_r(line, " ", &rest);
    bool delayed = command && strcmp(command, "/schedule") == 0;
    if (!command || (!delayed && strcmp(command, "/send") != 0)) {
        enqueue(c, "Error: use /send LOGIN TEXT, /schedule LOGIN SECONDS TEXT or /exit\n", NULL);
        return;
    }
    const char *recipient = strtok_r(NULL, " ", &rest);
    if (recipient && strcmp(recipient, "me") == 0) {
        recipient = c->login;
    }
    if (!recipient || !valid_login(recipient)) {
        enqueue(c, "Error: invalid recipient\n", NULL);
        return;
    }

    long delay = 0;
    if (delayed) {
        const char *seconds = strtok_r(NULL, " ", &rest);
        char *end;
        errno = 0;
        delay = seconds ? strtol(seconds, &end, 10) : 0;
        if (!seconds || !isdigit((unsigned char)*seconds) || errno == ERANGE ||
            *end || delay < 1 || delay > MAX_DELAY) {
            enqueue(c, "Error: delay must be 1-86400 seconds\n", NULL);
            return;
        }
    }
    line = strtok_r(NULL, "\n", &rest);
    while (line && *line == ' ') {
        line++;
    }
    if (!line || !*line) {
        enqueue(c, "Error: empty message\n", NULL);
    } else if (delayed) {
        if (schedule(&messages, c->login, recipient, line, (int)delay)) {
            enqueue(c, "Message scheduled.\n", NULL);
        } else {
            enqueue(c, "Error: schedule full\n", NULL);
        }
    } else {
        struct client *target = find_client(recipient);
        if (!target || target->closing) {
            enqueue(c, "Error: recipient offline\n", NULL);
        } else if (target->count == OUTBOX_SIZE) {
            enqueue(c, "Error: recipient busy\n", NULL);
        } else {
            char message[RESPONSE_SIZE];
            snprintf(message, sizeof message, "[%s] %s\n", c->login, line);
            enqueue(target, message, NULL);
            enqueue(c, "Message sent.\n", NULL);
        }
    }
}

static void read_client(struct client *c) {
    char buffer[OUTBOX_SIZE];
    size_t budget = (OUTBOX_SIZE - c->count) / 2;
    if (!budget) {
        return;
    }
    ssize_t n = read(c->conn.input, buffer, budget);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
        return;
    }
    if (n <= 0) {
        disconnect(c);
        return;
    }
    for (ssize_t i = 0; i < n && !c->closing; i++) {
        enum line_state state = feed_byte(&c->input, buffer[i]);
        if (state == COMPLETE) {
            handle_command(c, c->input.data);
        } else if (state == INVALID) {
            enqueue(c, "Error: invalid line\n", NULL);
        }
    }
}

static bool spawn(const char *path) {
    dev_t device;
    int tty = open_terminal(path, &device);
    if (tty < 0) {
        perror("Error: terminal");
        return false;
    }
    struct stat console;
    bool busy = fstat(STDIN_FILENO, &console) == 0 && S_ISCHR(console.st_mode)
                && console.st_rdev == device;
    struct client *slot = NULL;
    for (size_t i = 0; i < MAX_CLIENTS; i++) {
        struct client *c = &clients[i];
        if (c->conn.input < 0 && !c->conn.pid) {
            if (!slot) {
                slot = c;
            }
        } else if (c->conn.device == device) {
            busy = true;
        }
    }
    if (busy || !slot) {
        close(tty);
        fprintf(stderr, "Error: %s\n", busy ? "terminal in use" : "client limit");
        return false;
    }
    slot->conn.device = device;
    int result = start_client(&slot->conn, tty);
    close(tty);
    if (result < 0) {
        perror("Error: spawn");
        return false;
    }
    slot->input = (struct line_reader){0};
    slot->closing = false;
    enqueue(slot, "Login: ", NULL);
    printf("Client started: %ld\n", (long)slot->conn.pid);
    return true;
}

static bool console_input(void) {
    static struct line_reader input;
    char buffer[1024];
    ssize_t n = read(STDIN_FILENO, buffer, sizeof buffer);
    if (n <= 0) {
        return n < 0 && errno == EINTR;
    }
    for (ssize_t i = 0; i < n; i++) {
        enum line_state state = feed_byte(&input, buffer[i]);
        if (state == MORE) {
            continue;
        }
        if (state == INVALID) {
            puts("Error: invalid line");
        } else if (strncmp(input.data, "/spawn ", 7) == 0) {
            spawn(input.data + 7);
        } else if (strcmp(input.data, "/clients") == 0) {
            for (size_t j = 0; j < MAX_CLIENTS; j++) {
                if (clients[j].login[0] && !clients[j].closing) {
                    printf("%s online\n", clients[j].login);
                }
            }
            puts("End of clients");
        } else if (strcmp(input.data, "/exit") == 0) {
            return false;
        } else {
            puts("Commands: /spawn TTY, /clients, /exit");
        }
    }
    return true;
}

static void reap_children(void) {
    for (;;) {
        pid_t pid = waitpid(-1, NULL, WNOHANG);
        if (pid == -1 && errno == EINTR) {
            continue;
        }
        if (pid <= 0) {
            return;
        }
        for (size_t i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].conn.pid == pid) {
                clients[i].conn.pid = 0;
                break;
            }
        }
    }
}

static int run_server(int signal_fd) {
    struct pollfd fds[2 + 2 * MAX_CLIENTS];
    fds[0] = (struct pollfd){STDIN_FILENO, POLLIN, 0};
    fds[1] = (struct pollfd){signal_fd, POLLIN, 0};
    while (!stopping()) {
        dispatch_due();
        for (size_t i = 0; i < MAX_CLIENTS; i++) {
            struct client *c = &clients[i];
            int in = !c->closing && c->count <= OUTBOX_SIZE - 2 ? c->conn.input : -1;
            int out = c->count ? c->conn.output : -1;
            fds[2 + 2*i] = (struct pollfd){in, POLLIN, 0};
            fds[3 + 2*i] = (struct pollfd){out, POLLOUT, 0};
        }
        int timeout = timeout_ms(&messages, monotonic_now());
        if (poll(fds, 2 + 2 * MAX_CLIENTS, timeout) < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("poll");
            return 1;
        }
        if (fds[1].revents) {
            drain_signals();
            reap_children();
        }
        for (size_t i = 0; i < MAX_CLIENTS; i++) {
            struct client *c = &clients[i];
            if (fds[2 + 2*i].revents) {
                read_client(c);
            }
            if (c->count && fds[3 + 2*i].revents) {
                flush_output(c);
            }
        }
        if (fds[0].revents && !console_input()) {
            break;
        }
    }
    return 0;
}

static void shutdown_server(void) {
    for (size_t i = 0; i < MAX_CLIENTS; i++) {
        struct client *c = &clients[i];
        if (c->conn.input >= 0) {
            disconnect(c);
        }
        if (c->conn.pid > 0) {
            kill(c->conn.pid, SIGTERM);
            kill(c->conn.pid, SIGCONT);
        }
    }
    while (waitpid(-1, NULL, 0) > 0 || errno == EINTR) {
    }
    clear_scheduler(&messages);
}

int main(int argc, char *argv[]) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (resolve_client_path() < 0) {
        fprintf(stderr, "Cannot find client next to server\n");
        return 1;
    }
    int signal_fd = setup_signals();
    if (signal_fd < 0 || ignore_sigpipe() == -1) {
        perror("signal setup");
        return 1;
    }
    for (size_t i = 0; i < MAX_CLIENTS; i++) {
        clients[i].conn.input = -1;
    }
    for (int i = 1; i < argc; i++) {
        if (!spawn(argv[i])) {
            shutdown_server();
            return 1;
        }
    }
    puts("Commands: /spawn TTY, /clients, /exit");
    int result = run_server(signal_fd);
    shutdown_server();
    return result;
}
