#include "ipc.h"
#include "search.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    int id;
    const char *identity;
    void *context, *down, *up, *candidate;
    int move, heartbit, interval;
    long long next_alive;
    Search search;
} Worker;

int announce(void *socket, Message header) {
    zmq_pollitem_t item = { .socket = socket, .events = ZMQ_POLLOUT };
    int ready = zmq_poll(&item, 1, 200);
    if (ready > 0) {
        return send_message(socket, header, NULL, 0);
    }
    if (!ready) {
        errno = EAGAIN;
    }

    return -1;
}

void prepare_parent(Worker *worker, int ticket, const char *endpoint) {
    close_socket(worker->candidate);
    worker->candidate = open_dealer(worker->context, endpoint, worker->identity);
    worker->move = ticket;
    if (worker->candidate &&
        announce(worker->candidate, (Message){ .kind = PREPARED, .id = worker->id, .ticket = ticket }) == -1) {
        perror("prepare parent");
        close_socket(worker->candidate);
        worker->candidate = NULL;
    }
}

void adopt_parent(Worker *worker, void *incoming, int ticket) {
    Message reply = { .kind = ADOPTED, .id = worker->id, .ticket = ticket };

    if (ticket != worker->move) {
        return;
    }

    if (send_message(incoming, reply, NULL, 0) == -1) {
        perror("adopt parent");
        return;
    }
    if (incoming == worker->candidate) {
        close_socket(worker->up);
        worker->up = worker->candidate;
        worker->candidate = NULL;
    }
}

int from_parent(Worker *worker, void *incoming) {
    char identity[16];
    int more;
    int length = receive_part(incoming, identity, sizeof identity, &more);
    if (length == -1 || !more) return -1;
    if (length) {
        void *target = worker->down;
        if (incoming != worker->up || length > (int)sizeof identity ||
            zmq_send(target, identity, (size_t)length, ZMQ_SNDMORE) == -1) {
            target = NULL;
        }

        return forward_parts(incoming, target, more);
    }

    Message msg;
    if (receive_part(incoming, &msg, sizeof msg, &more) != sizeof msg) {
        return -1;
    }

    if (msg.kind == ADOPT) {
        adopt_parent(worker, incoming, msg.ticket);
    } else if (incoming == worker->up) {
        switch (msg.kind) {
        case EXEC:
            if (search_start(&worker->search, incoming, msg.ticket, &more) == -1 &&
                send_message(incoming, (Message){ SEARCH_ERROR, worker->id, msg.ticket, 0 }, NULL, 0) == -1) {
                perror("report search error");
            }
            break;
        case HEARTBIT:
            worker->interval = msg.value;
            worker->heartbit = msg.ticket;
            worker->next_alive = 0;
            break;
        case PREPARE: {
            char endpoint[ENDPOINT_SIZE];
            if (!more) {
                return -1;
            }
            int size = receive_part(incoming, endpoint, sizeof endpoint, &more);
            if (size <= 0 || size >= (int)sizeof endpoint) {
                return -1;
            }

            endpoint[size] = '\0';
            prepare_parent(worker, msg.ticket, endpoint);
            break;
        }
        case STOP:
            return 1;
        default:
            break;
        }
    }

    return more ? forward_parts(incoming, NULL, more) : 0;
}

int work(Worker *worker) {
    while (1) {
        long long now = now_ms();
        if (now < 0) {
            return -1;
        }

        if (worker->interval && now >= worker->next_alive) {
            Message alive = { ALIVE, worker->id, worker->heartbit, 0 };
            if (send_message(worker->up, alive, NULL, 0) == -1 && errno != EAGAIN) {
                perror("send heartbit");
            }
            worker->next_alive = now + worker->interval;
        }
        long timeout = worker->interval ? (long)(worker->next_alive - now) : -1;
        void *previous_up = worker->up;
        zmq_pollitem_t items[] = {
            { .socket = worker->down, .events = ZMQ_POLLIN },
            { .socket = previous_up, .events = ZMQ_POLLIN },
            { .socket = worker->candidate, .events = ZMQ_POLLIN },
        };
        if (zmq_poll(items, worker->candidate ? 3 : 2, worker->search.active ? 0 : timeout) == -1) {
            if (errno == EINTR) {
                continue;
            }

            return -1;
        }
        if (items[2].revents & ZMQ_POLLIN) {
            int result = from_parent(worker, worker->candidate);
            if (result != 0) {
                return result;
            }
        }
        if (previous_up == worker->up && (items[1].revents & ZMQ_POLLIN)) {
            int result = from_parent(worker, worker->up);
            if (result != 0) {
                return result;
            }
        }
        if (items[0].revents & ZMQ_POLLIN) {
            char identity[16];
            int more;
            if (receive_part(worker->down, identity, sizeof identity, &more) == -1 ||
                forward_parts(worker->down, worker->up, more) == -1) {
                return -1;
            }
        }
        if (worker->search.active && search_step(&worker->search, worker->up, worker->id) == -1) {
            perror("send search result");
        }
    }
}

int main(int argc, char **argv) {
    if (argc != 5) {
        return EXIT_FAILURE;
    }
    if (signal(SIGINT, SIG_IGN) == SIG_ERR) {
        perror("signal");
        return EXIT_FAILURE;
    }

    Worker worker = { .id = atoi(argv[1]), .identity = argv[1], .context = zmq_ctx_new() };
    if (!worker.context) {
        perror("zmq_ctx_new");
        return EXIT_FAILURE;
    }

    worker.down = open_router(worker.context, argv[2]);
    worker.up = worker.down ? open_dealer(worker.context, argv[3], argv[1]) : NULL;

    Message ready = { READY, worker.id, atoi(argv[4]), 0 };
    int result = EXIT_FAILURE;
    if (worker.up && announce(worker.up, ready) == 0) {
        if (work(&worker) == 1) result = EXIT_SUCCESS;
        else perror("worker loop");
    } else if (worker.up) {
        perror("send READY");
    }

    search_clear(&worker.search);

    if (close_socket(worker.candidate) == -1) {
        result = EXIT_FAILURE;
    }
    if (close_socket(worker.up) == -1) {
        result = EXIT_FAILURE;
    }
    if (close_socket(worker.down) == -1) {
        result = EXIT_FAILURE;
    }
    if (close_context(worker.context) == -1) {
        result = EXIT_FAILURE;
    }
    
    return result;
}
