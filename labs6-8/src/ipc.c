#include "ipc.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

int option(void *socket, int name, int value) {
    return zmq_setsockopt(socket, name, &value, sizeof value);
}

int close_socket(void *socket) {
    if (socket && zmq_close(socket) == -1) {
        perror("zmq_close");
        return -1;
    }

    return 0;
}

int close_context(void *context) {
    while (context && zmq_ctx_term(context) == -1) {
        if (errno == EINTR) {
            continue;
        }
        perror("zmq_ctx_term");

        return -1;
    }

    return 0;
}

void *open_socket(void *context, int type, const char *endpoint, const char *identity) {
    void *socket = zmq_socket(context, type);
    if (socket &&
        option(socket, ZMQ_LINGER, 0) == 0 &&
        option(socket, ZMQ_SNDTIMEO, 25) == 0 &&
        (type == ZMQ_ROUTER
            ? option(socket, ZMQ_ROUTER_MANDATORY, 1) == 0 &&
              option(socket, ZMQ_ROUTER_HANDOVER, 1) == 0 && zmq_bind(socket, endpoint) == 0
            : option(socket, ZMQ_IMMEDIATE, 1) == 0 &&
              zmq_setsockopt(socket, ZMQ_ROUTING_ID, identity, strlen(identity)) == 0 &&
              zmq_connect(socket, endpoint) == 0)) {
        return socket;
    }

    perror(endpoint);
    close_socket(socket);

    return NULL;
}

void *open_router(void *context, const char *endpoint) {
    return open_socket(context, ZMQ_ROUTER, endpoint, NULL);
}

void *open_dealer(void *context, const char *endpoint, const char *identity) {
    return open_socket(context, ZMQ_DEALER, endpoint, identity);
}

long long now_ms(void) {
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) == -1) {
        perror("clock_gettime");
        return -1;
    }

    return (long long)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

int send_message(void *socket, Message header, const Part *parts, size_t count) {
    if (zmq_send(socket, &header, sizeof header, count ? ZMQ_SNDMORE : 0) == -1) {
        return -1;
    }

    for (size_t i = 0; i < count; ++i) {
        if (zmq_send(socket, parts[i].data, parts[i].size, i + 1 < count ? ZMQ_SNDMORE : 0) == -1) {
            return -1;
        }
    }

    return 0;
}

int receive_part(void *socket, void *data, size_t size, int *more) {
    int length = zmq_recv(socket, data, size, 0);
    int pending;
    size_t capacity = sizeof pending;

    if (length == -1 || zmq_getsockopt(socket, ZMQ_RCVMORE, &pending, &capacity) == -1) {
        return -1;
    }
    *more = pending != 0;

    return length;
}

int receive_frame(void *socket, zmq_msg_t *frame, int *more) {
    if (zmq_msg_recv(frame, socket, 0) == -1) {
        return -1;
    }
    *more = zmq_msg_more(frame) != 0;

    return 0;
}

int forward_parts(void *source, void *destination, int more) {
    zmq_msg_t part;
    if (zmq_msg_init(&part) == -1) {
        return -1;
    }

    while (more) {
        if (receive_frame(source, &part, &more) == -1) {
            perror("receive IPC frame");
            zmq_msg_close(&part);
            return -1;
        }
        if (destination && zmq_msg_send(&part, destination, more ? ZMQ_SNDMORE : 0) == -1) {
            if (errno != EAGAIN && errno != EHOSTUNREACH) perror("forward IPC frame");
            destination = NULL;
        }
    }
    
    return zmq_msg_close(&part);
}
