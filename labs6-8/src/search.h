#ifndef SEARCH_H
#define SEARCH_H

#include "ipc.h"

typedef struct {
    int active;
    zmq_msg_t text, pattern;
    int *prefix;
    size_t prepared, scanned, matched, found;
    int ticket;
} Search;

int search_start(Search *search, void *socket, int ticket, int *more);
int search_step(Search *search, void *parent, int id);
void search_clear(Search *search);

#endif
