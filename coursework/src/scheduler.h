#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdbool.h>
#include <time.h>
#include "exchange.h"

#define MAX_SCHEDULED 256
#define MAX_DELAY 86400

struct message {
    struct timespec due;
    char recipient[LOGIN_MAX_BYTES + 1];
    char line[RESPONSE_SIZE];
    bool in_transit;
    struct message *next;
};

struct scheduler {
    struct message *future;
    struct message *ready;
    size_t count;
};

struct timespec monotonic_now(void);
bool schedule(struct scheduler *queue, const char *sender, const char *recipient,
              const char *text, int delay);
int timeout_ms(const struct scheduler *queue, struct timespec now);
void collect_due(struct scheduler *queue, struct timespec now);
void delivered(struct scheduler *queue, struct message *message);
void clear_scheduler(struct scheduler *queue);

#endif
