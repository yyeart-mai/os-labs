#include "exchange.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int parse_fd(const char *arg) {
    char *end;
    errno = 0;
    long value = strtol(arg, &end, 10);
    if (errno || end == arg || *end != '\0' || value <= STDERR_FILENO || value > INT_MAX) {
        return -1;
    }
    return (int)value;
}

#define INPUT_CHUNK 1024

struct commands {
    char data[LINE_MAX_BYTES + INPUT_CHUNK + 1];
    size_t size;
    size_t written;
    bool exiting;
};

static int append_command(struct commands *input, const char *line) {
    size_t len = strlen(line);
    if (input->size > sizeof input->data - 2 ||
        len > sizeof input->data - 2 - input->size) {
        errno = EMSGSIZE;
        return -1;
    }
    memmove(&input->data[input->size], line, len);
    input->size += len;
    input->data[input->size++] = '\n';
    input->data[input->size] = '\0';
    input->exiting = strcmp(line, "/exit") == 0;
    return 0;
}

static int read_commands(struct commands *input, struct line_reader *line) {
    char buffer[INPUT_CHUNK];
    ssize_t n = read(STDIN_FILENO, buffer, sizeof buffer);
    if (n < 0) {
        return errno == EINTR ? 0 : -1;
    }
    input->size = input->written = 0;
    if (n == 0) {
        return append_command(input, "/exit");
    }
    for (ssize_t i = 0; i < n; i++) {
        enum line_state state = feed_byte(line, buffer[i]);
        if (state == INVALID) {
            fprintf(stderr, "Error: invalid line (max %d bytes, no control characters)\n",
                    LINE_MAX_BYTES);
        } else if (state == COMPLETE) {
            if (append_command(input, line->data) < 0) {
                return -1;
            }
            if (input->exiting) {
                break;
            }
        }
    }
    return 0;
}

static int run_client(int fd_write, int fd_read) {
    int flags = fcntl(fd_write, F_GETFL);
    if (flags == -1 || fcntl(fd_write, F_SETFL, flags | O_NONBLOCK) == -1) {
        return -1;
    }
    struct pollfd fds[] = {{-1, POLLIN, 0}, {fd_read, POLLIN, 0}, {-1, POLLOUT, 0}};
    struct commands input = {0};
    struct line_reader line = {0};
    for (;;) {
        bool pending = input.written < input.size;
        fds[0].fd = pending || input.exiting ? -1 : STDIN_FILENO;
        fds[2].fd = pending ? fd_write : -1;
        if (poll(fds, 3, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (fds[1].revents) {
            char buffer[4096];
            ssize_t n = read(fd_read, buffer, sizeof buffer);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                return n == 0 ? 0 : -1;
            }
            if (write_all(STDOUT_FILENO, buffer, (size_t)n) == -1) {
                return -1;
            }
        }
        if (fds[0].revents && read_commands(&input, &line) < 0) {
            return -1;
        }
        if (fds[2].revents) {
            ssize_t n = write(fd_write, input.data + input.written, input.size - input.written);
            if (n > 0) {
                input.written += (size_t)n;
            } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
                return -1;
            }
        }
    }
}

int main(int argc, char *argv[]) {
    if (argc != 3) {
        fprintf(stderr, "Usage: client <fd_write> <fd_read>\n");
        return 1;
    }
    int fd_write = parse_fd(argv[1]);
    int fd_read = parse_fd(argv[2]);
    if (fd_write < 0 || fd_read < 0 || fd_write == fd_read) {
        fprintf(stderr, "Invalid pipe descriptors\n");
        return 1;
    }
    if (ignore_sigpipe() == -1) {
        perror("client: sigaction");
        return 1;
    }
    int result = run_client(fd_write, fd_read);
    if (result < 0) {
        perror("client");
    }
    close(fd_write);
    close(fd_read);
    return result < 0;
}
