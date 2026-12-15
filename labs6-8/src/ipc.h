#ifndef IPC_H
#define IPC_H

#include <stddef.h>
#include <zmq.h>

enum { TEXT_LIMIT = 100000000, ENDPOINT_SIZE = 80, MATCH_BLOCK = 4096 };
enum Kind { READY, EXEC, POSITIONS, DONE, SEARCH_ERROR, HEARTBIT, ALIVE,
            PREPARE, PREPARED, ADOPT, ADOPTED, STOP };

typedef struct {
    enum Kind kind;
    int id;
    int ticket;
    int value;
} Message;

typedef struct {
    const void *data;
    size_t size;
} Part;

void *open_router(void *context, const char *endpoint);
void *open_dealer(void *context, const char *endpoint, const char *identity);
int close_socket(void *socket);
int close_context(void *context);
long long now_ms(void);
int send_message(void *socket, Message header, const Part *parts, size_t count);
int receive_part(void *socket, void *data, size_t size, int *more);
int receive_frame(void *socket, zmq_msg_t *frame, int *more);
int forward_parts(void *source, void *destination, int more);

#endif
