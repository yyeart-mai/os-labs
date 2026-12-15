#include "search.h"

#include <stdio.h>
#include <stdlib.h>

void search_clear(Search *search) {
    if (!search->active) return;
    if (zmq_msg_close(&search->text) == -1) perror("close search text");
    if (zmq_msg_close(&search->pattern) == -1) perror("close search pattern");
    free(search->prefix);
    *search = (Search){0};
}

int search_start(Search *search, void *socket, int ticket, int *more) {
    if (search->active || zmq_msg_init(&search->text) == -1) {
        return -1;
    }

    if (zmq_msg_init(&search->pattern) == -1) {
        if (zmq_msg_close(&search->text) == -1) {
            perror("close search text");
        }

        return -1;
    }

    search->active = 1;
    search->ticket = ticket;
    if (!*more || receive_frame(socket, &search->text, more) == -1 ||
        !*more || receive_frame(socket, &search->pattern, more) == -1 || *more) {
        goto failed;
    }

    size_t length = zmq_msg_size(&search->pattern);
    if (!length || zmq_msg_size(&search->text) > TEXT_LIMIT) {
        goto failed;
    }

    if (length <= zmq_msg_size(&search->text)) {
        search->prefix = malloc(length * sizeof *search->prefix);
        if (!search->prefix) goto failed;
        search->prefix[0] = 0;
        search->prepared = 1;
    }

    return 0;

failed:
    search_clear(search);
    return -1;
}

void prepare_prefix(Search *search, const char *pattern, size_t length) {
    size_t i = search->prepared;
    size_t matched = search->prefix[i - 1];
    for (size_t stop = i + MATCH_BLOCK; i < length && i < stop; ++i) {
        while (matched && pattern[i] != pattern[matched]) {
            matched = search->prefix[matched - 1];
        }

        if (pattern[i] == pattern[matched]) {
            ++matched;
        }

        search->prefix[i] = (int)matched;
    }
    search->prepared = i;
}

int search_step(Search *search, void *parent, int id) {
    size_t length = zmq_msg_size(&search->pattern);
    size_t text_size = zmq_msg_size(&search->text);
    const char *pattern = zmq_msg_data(&search->pattern);
    const char *text = zmq_msg_data(&search->text);
    Message reply = { .kind = DONE, .id = id, .ticket = search->ticket };

    if (search->prefix && search->prepared < length) {
        prepare_prefix(search, pattern, length);
        return 0;
    }

    if (search->prefix) {
        int positions[MATCH_BLOCK];
        size_t count = 0, matched = search->matched;
        size_t stop = search->scanned + MATCH_BLOCK;
        while (search->scanned < text_size && search->scanned < stop) {
            size_t i = search->scanned++;
            while (matched && text[i] != pattern[matched]) {
                matched = search->prefix[matched - 1];
            }

            if (text[i] == pattern[matched]) {
                ++matched;
            }

            if (matched == length) {
                positions[count++] = (int)(i + 1 - length);
                matched = search->prefix[matched - 1];
            }
        }
        
        search->matched = matched;

        if (count) {
            Part block = { positions, count * sizeof positions[0] };
            reply.kind = POSITIONS;
            if (send_message(parent, reply, &block, 1) == -1) {
                search_clear(search);
                reply.kind = SEARCH_ERROR;
                return send_message(parent, reply, NULL, 0);
            }
            search->found += count;
        }

        if (search->scanned < text_size) {
            return 0;
        }
    }
    
    reply.kind = DONE;
    reply.value = (int)search->found;
    search_clear(search);

    return send_message(parent, reply, NULL, 0);
}
