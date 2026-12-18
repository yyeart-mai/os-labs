#include "scheduler.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

struct timespec monotonic_now(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) == -1) {
        perror("clock_gettime");
        exit(EXIT_FAILURE);
    }
    return now;
}

static bool before(struct timespec a, struct timespec b) {
    return a.tv_sec < b.tv_sec ||
           (a.tv_sec == b.tv_sec && a.tv_nsec < b.tv_nsec);
}

bool schedule(struct scheduler *queue, const char *sender, const char *recipient,
              const char *text, int delay) {
    if (queue->count >= MAX_SCHEDULED || delay < 1 || delay > MAX_DELAY) {
        return false;
    }
    struct timespec due = monotonic_now();
    if (__builtin_add_overflow(due.tv_sec, delay, &due.tv_sec)) {
        return false;
    }
    struct message *item = calloc(1, sizeof *item);
    if (!item) {
        return false;
    }
    item->due = due;
    snprintf(item->recipient, sizeof item->recipient, "%s", recipient);
    snprintf(item->line, sizeof item->line, "[%s] %s\n", sender, text);

    struct message **pos = &queue->future;
    while (*pos && !before(item->due, (*pos)->due)) {
        pos = &(*pos)->next;
    }
    item->next = *pos;
    *pos = item;
    queue->count++;
    return true;
}

int timeout_ms(const struct scheduler *queue, struct timespec now) {
    if (!queue->future) {
        return -1;
    }
    struct timespec due = queue->future->due;
    if (!before(now, due)) {
        return 0;
    }
    long long seconds;
    if (__builtin_sub_overflow(due.tv_sec, now.tv_sec, &seconds) ||
        seconds > INT_MAX / 1000 + 1) {
        return INT_MAX;
    }
    long ns = due.tv_nsec - now.tv_nsec;
    if (ns < 0) {
        seconds--;
        ns += 1000000000L;
    }
    long long ms = seconds * 1000 + (ns + 999999L) / 1000000L;
    return ms > INT_MAX ? INT_MAX : (int)ms;
}

void collect_due(struct scheduler *queue, struct timespec now) {
    if (!queue->future || before(now, queue->future->due)) {
        return;
    }
    struct message **tail = &queue->ready;
    while (*tail) {
        tail = &(*tail)->next;
    }
    *tail = queue->future;
    while (*tail && !before(now, (*tail)->due)) {
        tail = &(*tail)->next;
    }
    queue->future = *tail;
    *tail = NULL;
}

void delivered(struct scheduler *queue, struct message *message) {
    struct message **pos = &queue->ready;
    while (*pos != message) {
        pos = &(*pos)->next;
    }
    *pos = message->next;
    free(message);
    queue->count--;
}

void clear_scheduler(struct scheduler *queue) {
    while (queue->ready) {
        delivered(queue, queue->ready);
    }
    while (queue->future) {
        struct message *next = queue->future->next;
        free(queue->future);
        queue->future = next;
    }
    queue->count = 0;
}
