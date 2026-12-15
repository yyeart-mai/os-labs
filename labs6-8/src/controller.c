#include "input.h"
#include "ipc.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum { CONTROL_TIMEOUT = 1000, SEARCH_TIMEOUT = 10000, TICK = 25 };

typedef struct {
    int ticket;
    long long deadline;
    FILE *positions;
    size_t count;
} Pending;

typedef struct Node {
    struct Node *next;
    int id, parent, status;
    pid_t pid;
    char address[ENDPOINT_SIZE];
    long long last_alive;
    int unavailable;
    int adopting;
    Pending pending;
} Node;

typedef struct {
    void *router;
    Node *nodes;
    const char *directory;
    char address[ENDPOINT_SIZE];
    int ticket, heartbit, interval;
    long long now;
    int failed;
} Controller;

volatile sig_atomic_t interrupted;
extern char **environ;

void interrupt(int signal_number) {
    interrupted = signal_number;
}

int next_ticket(int *counter) {
    if (*counter == INT_MAX) {
        return 0;
    }

    return ++*counter;
}

Node **node_slot(Controller *controller, int id) {
    Node **slot = &controller->nodes;
    while (*slot && (*slot)->id != id) {
        slot = &(*slot)->next;
    }

    return slot;
}

Node *find_node(Controller *controller, int id) {
    return *node_slot(controller, id);
}

int reachable(Controller *controller, Node *node) {
    while (node && node->pid && !node->unavailable && !node->adopting) {
        if (node->parent == -1) {
            return 1;
        }
        node = find_node(controller, node->parent);
    }

    return 0;
}

int in_subtree(Controller *controller, Node *node, int root) {
    for (; node; node = find_node(controller, node->parent)) {
        if (node->id == root) {
            return 1;
        }
    }

    return 0;
}

int send_route(Controller *controller, int id, int parent) {
    if (parent != -1) {
        Node *ancestor = find_node(controller, parent);
        if (!ancestor || !ancestor->pid) {
            return -1;
        }

        if (send_route(controller, parent, ancestor->parent) == -1) {
            return -1;
        }
    }

    char identity[16];
    int length = snprintf(identity, sizeof identity, "%d", id);

    return zmq_send(controller->router, identity, (size_t)length, ZMQ_SNDMORE);
}

int send_to(Controller *controller, Message msg, int parent, const Part *parts, size_t count) {
    if (send_route(controller, msg.id, parent) == -1 ||
        zmq_send(controller->router, "", 0, ZMQ_SNDMORE) == -1)
        return -1;

    return send_message(controller->router, msg, parts, count);
}

void clear_pending(Pending *pending) {
    if (pending->positions && fclose(pending->positions) == EOF) {
        perror("close search results");
    }

    *pending = (Pending){0};
}

void search_error(Node *node, const char *error) {
    printf("Error:%d: %s\n", node->id, error);
    clear_pending(&node->pending);
}

void print_matches(Node *node) {
    Pending *pending = &node->pending;
    if (pending->count &&
        (!pending->positions || fseek(pending->positions, 0, SEEK_SET) == -1)) {
        search_error(node, "Search failed");
        return;
    }
    printf("Ok:%d:", node->id);

    if (!pending->count) {
        fputs(" -1", stdout);
    }
    for (size_t i = 0; i < pending->count;) {
        int positions[MATCH_BLOCK];
        size_t count = pending->count - i;
        if (count > MATCH_BLOCK) {
            count = MATCH_BLOCK;
        }
        if (fread(positions, sizeof positions[0], count, pending->positions) != count) {
            fputs("Failed to read search results\n", stderr);
            break;
        }
        for (size_t j = 0; j < count; ++j, ++i) {
            printf("%s%d", i ? ";" : "", positions[j]);
        }
    }

    putchar('\n');
    clear_pending(pending);
}

int receive_event(Controller *controller, const Message *expected) {
    void *router = controller->router;
    char identity[16];
    Message msg;
    int more;

    if (receive_part(router, identity, sizeof identity, &more) == -1 || !more ||
        receive_part(router, &msg, sizeof msg, &more) != sizeof msg) {
        return -1;
    }
    if (expected && !more && msg.kind == expected->kind &&
        msg.id == expected->id && msg.ticket == expected->ticket) {
        return 1;
    }

    Node *node = find_node(controller, msg.id);
    if (node && msg.kind == ALIVE && node->pid && msg.ticket == controller->heartbit) {
        node->last_alive = controller->now;
        node->unavailable = 0;
    } else if (node && node->pending.ticket && node->pending.ticket == msg.ticket &&
               (msg.kind == POSITIONS || msg.kind == DONE || msg.kind == SEARCH_ERROR)) {
        Pending *pending = &node->pending;
        if (msg.kind == POSITIONS && more) {
            int positions[MATCH_BLOCK];
            int bytes = receive_part(router, positions, sizeof positions, &more);
            if (bytes == -1) return -1;
            size_t count = (size_t)bytes / sizeof positions[0];
            if (!pending->positions) pending->positions = tmpfile();
            if (more || bytes % sizeof positions[0] || !count || count > MATCH_BLOCK ||
                count > TEXT_LIMIT - pending->count || !pending->positions ||
                fwrite(positions, sizeof positions[0], count, pending->positions) != count) {
                search_error(node, "Search failed");
            } else {
                pending->count += count;
                pending->deadline = controller->now + SEARCH_TIMEOUT;
            }
        } else if (msg.kind == DONE && !more && msg.value == (int)pending->count) {
            print_matches(node);
        } else {
            search_error(node, "Search failed");
        }
    }

    return more ? forward_parts(router, NULL, more) : 0;
}

void reap(Node *node, int options) {
    if (!node->pid) {
        return;
    }

    pid_t pid;
    do {
        pid = waitpid(node->pid, &node->status, options);
    } while (pid == -1 && errno == EINTR);

    if (pid > 0) {
        node->pid = 0;
    } else if (pid == -1) {
        perror("waitpid");
    }
}

int poll_events(Controller *controller, const Message *expected, int *stdin_ready, int buffered) {
    long timeout = controller->interval && controller->interval < TICK ? (long)controller->interval : TICK;
    zmq_pollitem_t items[] = {
        { .socket = controller->router, .events = ZMQ_POLLIN },
        { .fd = STDIN_FILENO, .events = ZMQ_POLLIN },
    };

    if (zmq_poll(items, stdin_ready ? 2 : 1, buffered ? 0 : timeout) == -1) {
        if (errno == EINTR) {
            return 0;
        }
    
        perror("zmq_poll");
        controller->failed = 1;

        return -1;
    }

    if (stdin_ready) {
        *stdin_ready = (items[1].revents & (ZMQ_POLLIN | ZMQ_POLLERR)) != 0;
    }

    controller->now = now_ms();
    int received = 0;

    if (items[0].revents & ZMQ_POLLIN) {
        received = receive_event(controller, expected);
    }
    if (received == -1 || controller->now < 0) {
        if (received == -1) {
            perror("receive worker message");
        }
        controller->failed = 1;
        return -1;
    }

    for (Node *node = controller->nodes; node; node = node->next) {
        reap(node, WNOHANG);
        if (controller->interval && !node->unavailable &&
            controller->now - node->last_alive >= 4LL * controller->interval) {
            node->unavailable = 1;
            printf("Heartbit: node %d is unavailable now\n", node->id);
        }
    }

    for (Node *node = controller->nodes; node; node = node->next) {
        if (node->pending.ticket &&
            (controller->now >= node->pending.deadline || !reachable(controller, node))) {
            search_error(node, "Node is unavailable");
        }
    }

    return received;
}

int await_reply(Controller *controller, Message expected) {
    long long deadline = controller->now + CONTROL_TIMEOUT;
    while (!interrupted && !controller->failed && controller->now < deadline) {
        if (poll_events(controller, &expected, NULL, 0) == 1) {
            return 1;
        }
    }

    return 0;
}

void configure_heartbit(Controller *controller, Node *node) {
    Message msg = {
        HEARTBIT, node->id,
        controller->heartbit, controller->interval
    };

    if (node->pid && send_to(controller, msg, node->parent, NULL, 0) == -1) {
        fprintf(stderr, "Could not configure heartbit for node %d\n", node->id);
    }
}

void heartbit(Controller *controller, int interval) {
    if (interval <= 0) {
        puts("Error: Invalid heartbit interval");
        return;
    }

    if (!next_ticket(&controller->heartbit)) {
        puts("Error: Too many operations");
        return;
    }

    controller->interval = interval;

    for (Node *node = controller->nodes; node; node = node->next) {
        node->last_alive = controller->now;
        configure_heartbit(controller, node);
    }

    puts("Ok");
}

int remove_address(const char *address) {
    if (*address && unlink(address + sizeof "ipc://" - 1) == -1 && errno != ENOENT) {
        perror(address);
        return -1;
    }

    return 0;
}

void force_stop(Node *node) {
    if (!node->pid) return;
    if (kill(node->pid, SIGKILL) == -1 && errno != ESRCH) {
        perror("kill worker");
        return;
    }

    reap(node, 0);
}

void create_node(Controller *controller, int id, int parent_id) {
    if (id == -1) {
        puts("Error: Invalid id");
        return;
    }
    if (find_node(controller, id)) {
        puts("Error: Already exists");
        return;
    }

    Node *parent = find_node(controller, parent_id);
    if (parent_id != -1 && !parent) {
        puts("Error: Parent not found");
        return;
    }
    if (parent && !reachable(controller, parent)) {
        puts("Error: Parent is unavailable");
        return;
    }

    Node *node = calloc(1, sizeof *node);
    if (!node) {
        puts("Error: Could not allocate node");
        return;
    }

    int ticket = next_ticket(&controller->ticket);
    if (!ticket) {
        puts("Error: Too many operations");
        free(node);
        return;
    }

    node->id = id;
    node->parent = parent_id;
    snprintf(node->address, sizeof node->address, "ipc://%s/%d.sock", controller->directory, ticket);

    char id_text[16], ticket_text[16];
    snprintf(id_text, sizeof id_text, "%d", id);
    snprintf(ticket_text, sizeof ticket_text, "%d", ticket);

    char *args[] = { "./build/worker", id_text, node->address,
                     parent ? parent->address : controller->address, ticket_text, NULL };
    int error = posix_spawn(&node->pid, args[0], NULL, NULL, args, environ);
    if (error) {
        fprintf(stderr, "posix_spawn: %s\n", strerror(error));
        puts("Error: Could not start worker");
        free(node);
        return;
    }

    Message expected = {
        READY, id, ticket, 0
    };
    if (!await_reply(controller, expected)) {
        force_stop(node);
        if (node->pid || remove_address(node->address) == -1) {
            node->next = controller->nodes;
            controller->nodes = node;
            controller->failed = 1;
        } else {
            free(node);
        }

        puts(parent_id != -1 ? "Error: Parent is unavailable" : "Error: Worker did not confirm readiness");

        return;
    }

    node->last_alive = controller->now;
    node->next = controller->nodes;
    controller->nodes = node;
    if (controller->interval) configure_heartbit(controller, node);

    printf("Ok: %ld\n", (long)node->pid);
}

int adopt(Controller *controller, Node *child, int parent, int ticket) {
    Message request = { ADOPT, child->id, ticket, 0 };
    child->adopting = ticket;

    if (send_to(controller, request, parent, NULL, 0) == -1) {
        return 0;
    }

    request.kind = ADOPTED;
    if (!await_reply(controller, request)) {
        return 0;
    }

    child->parent = parent;
    child->adopting = 0;
    
    if (controller->interval) {
        configure_heartbit(controller, child);
    }

    return 1;
}

int move_children(Controller *controller, Node *node) {
    Node *parent = find_node(controller, node->parent);
    const char *address = parent ? parent->address : controller->address;
    Part endpoint = {
        address, strlen(address)
    };

    int ticket = next_ticket(&controller->ticket);
    if (!ticket) return 0;

    for (Node *child = controller->nodes; child; child = child->next) {
        if (child->parent != node->id || !child->pid || child->adopting) {
            continue;
        }
        Message request = {
            PREPARE, child->id, ticket, 0
        };

        if (send_to(controller, request, node->id, &endpoint, 1) == -1) {
            return 0;
        }

        request.kind = PREPARED;

        if (!await_reply(controller, request)) {
            return 0;
        }
    }

    for (Node *child = controller->nodes; child; child = child->next) {
        if (child->parent == node->id && child->pid &&
            !adopt(controller, child, node->parent, child->adopting ? child->adopting : ticket)) {
            return 0;
        }
    }

    return 1;
}

void remove_node(Controller *controller, int id) {
    Node **slot = node_slot(controller, id);
    Node *node = *slot;
    if (!node) {
        puts("Error: Not found");
        return;
    }
    if (!reachable(controller, node)) {
        puts("Error: Node is unavailable");
        return;
    }

    for (Node *child = controller->nodes; child; child = child->next) {
        if (child->pending.ticket && in_subtree(controller, child, id)) {
            puts("Error: Subtree is busy");
            return;
        }
        Node *old_parent = child->adopting && child->pid ? find_node(controller, child->parent) : NULL;
        if (old_parent && old_parent->parent == id) {
            puts("Error: Child route could not be changed");
            return;
        }
    }

    if (!move_children(controller, node)) {
        puts("Error: Child route could not be changed");
        return;
    }

    Message msg = {.kind = STOP, .id = id};
    if (!node->pid || send_to(controller, msg, node->parent, NULL, 0) == -1) {
        puts("Error: Node is unavailable");
        return;
    }

    long long deadline = controller->now + CONTROL_TIMEOUT;
    while (node->pid && !interrupted && !controller->failed && controller->now < deadline) {
        poll_events(controller, NULL, NULL, 0);
    }

    if (node->pid || !WIFEXITED(node->status) || WEXITSTATUS(node->status) != 0) {
        puts("Error: Node is unavailable");
        return;
    }

    if (remove_address(node->address) == -1) {
        puts("Error: IPC cleanup failed");
        return;
    }

    for (Node *child = controller->nodes; child; child = child->next) {
        if (child->parent == id) {
            child->parent = node->parent;
        }
    }

    *slot = node->next;
    free(node);

    puts("Ok");
}

int valid_text(const char *text, size_t length) {
    if (!text || length > TEXT_LIMIT){
        return 0;
    }

    return strspn(text, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") == length;
}

void execute(Controller *controller, int id, Part text, Part pattern) {
    Node *node = find_node(controller, id);
    const char *error = NULL;
    if (!node) {
        error = "Not found";
    } else if (!reachable(controller, node)) {
        error = "Node is unavailable";
    } else if (node->pending.ticket) {
        error = "Node is busy";
    } else if (pattern.data && !pattern.size) {
        error = "Empty pattern";
    } else if (!valid_text(text.data, text.size)) {
        error = "Invalid text";
    } else if (!pattern.data || pattern.size > TEXT_LIMIT) {
        error = "Invalid pattern";
    } else {
        Message msg = { EXEC, id, next_ticket(&controller->ticket), 0 };
        Part parts[] = { text, pattern };
        if (!msg.ticket) {
            error = "Too many operations";
        } else if (send_to(controller, msg, node->parent, parts, 2) == 0) {
            node->pending = (Pending){ .ticket = msg.ticket, .deadline = controller->now + SEARCH_TIMEOUT };
            return;
        } else {
            error = "Node is unavailable";
        }
    }

    printf("Error:%d: %s\n", id, error);
}

int read_int(const char *word, int *out) {
    if (!word) {
        return 0;
    }

    errno = 0;
    char *end;

    long value = strtol(word, &end, 10);

    if (end == word || *end || errno == ERANGE || value < INT_MIN || value > INT_MAX) {
        return 0;
    }

    *out = (int)value;

    return 1;
}

int command(Controller *controller, char *line, size_t length, int *exec_id) {
    const char *spaces = " \t\r\v\f";
    if (line && !memchr(line, '\0', length)) {
        char *rest;
        char *name = strtok_r(line, spaces, &rest);
        char *first = strtok_r(NULL, spaces, &rest);
        char *second = strtok_r(NULL, spaces, &rest);
        int arg, parent;
        if (name && read_int(first, &arg)) {
            if (!strcmp(name, "create") && read_int(second, &parent) && !strtok_r(NULL, spaces, &rest)) {
                create_node(controller, arg, parent);
                return 0;
            }
            if (!second) {
                if (!strcmp(name, "remove")) { remove_node(controller, arg); return 0; }
                if (!strcmp(name, "heartbit")) { heartbit(controller, arg); return 0; }
                if (!strcmp(name, "exec")) { *exec_id = arg; return 1; }
            }
        }
    }

    fputs("Error: Invalid command\n", stderr);
    return 0;
}

int has_searches(const Controller *controller) {
    for (Node *node = controller->nodes; node; node = node->next) {
        if (node->pending.ticket) return 1;
    }

    return 0;
}

void run(Controller *controller) {
    Input input = {0};
    char *text = NULL;
    size_t text_size = 0;
    int exec_id = 0, stage = 0;
    while (!interrupted && !controller->failed) {
        int ready = 0, buffered = input.offset < input.count;
        if (poll_events(controller, NULL, input.ended ? NULL : &ready, buffered) == -1) {
            break;
        }
        if (interrupted) break;

        char *line = NULL;
        size_t length;
        int have_line;

        if ((!buffered && ready && input_read(&input) == -1) ||
            ((have_line = input_line(&input, &line, &length)) == -1)) {
            perror("read input");
            controller->failed = 1;
            break;
        }

        if (!have_line) {
            if (input.ended && stage) {
                printf("Error:%d: Expected text and pattern\n", exec_id);
                stage = 0;
            }

            if (input.ended && !has_searches(controller)){
                break;
            }

            continue;
        }
        if (stage == 1) {
            text = line;
            text_size = length;
            stage = 2;
        } else {
            if (stage == 2) {
                execute(controller, exec_id, (Part){ text, text_size }, (Part){ line, length });
                free(text);
                text = NULL;
                stage = 0;
            } else {
                stage = command(controller, line, length, &exec_id);
            }
            free(line);
        }
    }

    free(text);
    free(input.line);
}

void shutdown_nodes(Controller *controller) {
    while (controller->nodes) {
        Node *node = controller->nodes;
        controller->nodes = node->next;
        force_stop(node);
        if (node->pid) controller->failed = 1;
        if (remove_address(node->address) == -1) controller->failed = 1;
        clear_pending(&node->pending);
        free(node);
    }
}

int main(void) {
    struct sigaction action = { .sa_handler = interrupt };
    if (setvbuf(stdout, NULL, _IOLBF, 0) != 0 || sigemptyset(&action.sa_mask) == -1 ||
        sigaction(SIGINT, &action, NULL) == -1 || sigaction(SIGTERM, &action, NULL) == -1) {
        perror("initialize controller");
        return EXIT_FAILURE;
    }

    char directory[] = "/tmp/os-labs6-8.XXXXXX";
    if (!mkdtemp(directory)) {
        perror("mkdtemp");
        return EXIT_FAILURE;
    }

    Controller controller = { .directory = directory };
    snprintf(controller.address, sizeof controller.address, "ipc://%s/controller.sock", directory);

    void *context = zmq_ctx_new();
    if (!context) perror("zmq_ctx_new");

    controller.router = context ? open_router(context, controller.address) : NULL;
    if (controller.router) {
        run(&controller);
    } else {
        controller.failed = 1;
    }

    shutdown_nodes(&controller);

    if (close_socket(controller.router) == -1) {
        controller.failed = 1;
    }
    if (close_context(context) == -1) {
        controller.failed = 1;
    }
    if (remove_address(controller.address) == -1) {
        controller.failed = 1;
    }
    if (rmdir(directory) == -1) {
        perror("rmdir");
        controller.failed = 1;
    }
    if (controller.failed) {
        return EXIT_FAILURE;
    }

    return interrupted ? 128 + interrupted : EXIT_SUCCESS;
}
