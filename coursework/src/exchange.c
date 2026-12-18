#include "exchange.h"

#include <errno.h>
#include <signal.h>
#include <unistd.h>

enum line_state feed_byte(struct line_reader *reader, unsigned char byte) {
    if (byte == '\n') {
        reader->data[reader->used] = '\0';
        reader->used = 0;
        int invalid = reader->invalid;
        reader->invalid = 0;
        return invalid ? INVALID : COMPLETE;
    }

    if (reader->used == LINE_MAX_BYTES || byte < 32 || byte == 127) {
        reader->invalid = 1;
    } else if (!reader->invalid) {
        reader->data[reader->used++] = (char)byte;
    }
    return MORE;
}

int ignore_sigpipe(void) {
    struct sigaction action = {0};
    action.sa_handler = SIG_IGN;
    sigemptyset(&action.sa_mask);
    return sigaction(SIGPIPE, &action, NULL);
}

int write_all(int fd, const char *data, size_t size) {
    while (size > 0) {
        ssize_t n = write(fd, data, size);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            if (n == 0) {
                errno = EIO;
            }
            return -1;
        }
        data += n;
        size -= (size_t)n;
    }
    return 0;
}
