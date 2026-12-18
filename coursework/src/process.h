#ifndef PROCESS_H
#define PROCESS_H

#include <sys/types.h>

struct connection {
    pid_t pid;
    int input;
    int output;
    dev_t device;
};

int start_client(struct connection *conn, int terminal);
int resolve_client_path(void);
int open_terminal(const char *path, dev_t *device);
int setup_signals(void);
void drain_signals(void);
int stopping(void);

#endif
