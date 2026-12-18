#include "scheduler.h"

#include <assert.h>
#include <limits.h>

int main(void) {
    struct scheduler queue = {0};
    struct timespec now = {10, 999999999};
    assert(timeout_ms(&queue, now) == -1);
    assert(!schedule(&queue, "alice", "bob", "invalid", 0));
    assert(!schedule(&queue, "alice", "bob", "invalid", MAX_DELAY + 1));

    struct message item = {.due = now};
    queue.future = &item;
    assert(timeout_ms(&queue, now) == 0);
    item.due = (struct timespec){11, 0};
    assert(timeout_ms(&queue, now) == 1);
    item.due.tv_nsec = 999999;
    assert(timeout_ms(&queue, now) == 1);
    item.due.tv_nsec++;
    assert(timeout_ms(&queue, now) == 2);
    item.due = (struct timespec){10 + MAX_DELAY, 999999999};
    assert(timeout_ms(&queue, now) == MAX_DELAY * 1000);
    item.due.tv_sec = INT_MAX;
    assert(timeout_ms(&queue, now) == INT_MAX);
    return 0;
}
