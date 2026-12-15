#ifndef INPUT_H
#define INPUT_H

#include <stddef.h>

typedef struct {
    char chunk[65536];
    size_t offset, count;
    char *line;
    size_t length, capacity;
    int ended, oversized;
} Input;

int input_read(Input *input);
int input_line(Input *input, char **line, size_t *length);

#endif
