#ifndef EXCHANGE_H
#define EXCHANGE_H

#include <stddef.h>

#define LINE_MAX_BYTES 768
#define LOGIN_MAX_BYTES 32
#define RESPONSE_SIZE (LINE_MAX_BYTES + LOGIN_MAX_BYTES + 8)

struct line_reader {
    char data[LINE_MAX_BYTES + 1];
    size_t used;
    int invalid;
};

enum line_state { MORE, COMPLETE, INVALID };

enum line_state feed_byte(struct line_reader *reader, unsigned char byte);
int ignore_sigpipe(void);
int write_all(int fd, const char *data, size_t size);

#endif
