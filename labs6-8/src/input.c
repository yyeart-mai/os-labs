#include "input.h"
#include "ipc.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int input_read(Input *input) {
    ssize_t count = read(STDIN_FILENO, input->chunk, sizeof input->chunk);
    if (count < 0) {
        return errno == EINTR || errno == EAGAIN ? 0 : -1;
    }

    input->offset = 0;
    input->count = (size_t)count;
    input->ended = count == 0;

    return 0;
}

int append(Input *input, const char *segment, size_t length) {
    if (input->oversized || length > TEXT_LIMIT + 1U - input->length) {
        input->oversized = 1;
        return 0;
    }

    size_t needed = input->length + length + 1;
    if (needed > input->capacity) {
        size_t capacity = input->capacity * 2;
        if (capacity < needed) {
            capacity = needed;
        }
        if (capacity > TEXT_LIMIT + 2U) {
            capacity = TEXT_LIMIT + 2U;
        }

        char *line = realloc(input->line, capacity);
        if (!line) {
            return -1;
        }

        input->line = line;
        input->capacity = capacity;
    }

    memcpy(input->line + input->length, segment, length);
    input->length += length;
    input->line[input->length] = '\0';

    return 0;
}

int input_line(Input *input, char **line, size_t *length) {
    size_t available = input->count - input->offset;
    if (!available && !(input->ended && (input->length || input->oversized))) {
        return 0;
    }

    const char *start = input->chunk + input->offset;
    const char *newline = memchr(start, '\n', available);
    size_t consumed = newline ? (size_t)(newline - start) : available;
    if (append(input, start, consumed) == -1) {
        return -1;
    }
    input->offset += consumed + (newline != NULL);
    if (!newline && !input->ended) {
        return 0;
    }
    if (newline && input->length && input->line[input->length - 1] == '\r') {
        input->line[--input->length] = '\0';
    }

    *line = input->oversized ? NULL : input->line;
    *length = input->length;
    if (input->oversized) {
        free(input->line);
    }
    input->line = NULL;
    input->length = input->capacity = 0;
    input->oversized = 0;
    
    return 1;
}
