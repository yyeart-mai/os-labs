#include "command.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <limits.h>

const char *skip_spaces(const char *p) {
    while (isspace((unsigned char)*p)) {
        ++p;
    }

    return p;
}

int read_long(const char **cursor, long *result) {
    const char *start = skip_spaces(*cursor);
    char *end;

    errno = 0;
    long value = strtol(start, &end, 10);

    if (end == start || errno == ERANGE) {
        return 0;
    }

    if (*end != '\0' && !isspace((unsigned char)*end)) {
        return 0;
    }

    *cursor = end;
    *result = value;

    return 1;
}

int read_float(const char **cursor, float *result) {
    const char *start = skip_spaces(*cursor);
    char *end;

    errno = 0;
    float value = strtof(start, &end);

    if (end == start || errno == ERANGE || !isfinite(value)) {
        return 0;
    }

    if (*end != '\0' && !isspace((unsigned char)*end)) {
        return 0;
    }

    *cursor = end;
    *result = value;

    return 1;
}

int parse_command(const char* line, Command *command) {
    const char *cursor = skip_spaces(line);

    if (*cursor == '\0') {
        return 0;
    }

    Command parsed = {0};
    long number;

    if (!read_long(&cursor, &number)) {
        return -1;
    }

    switch (number) {
        case 0:
            parsed.type = CMD_SWITCH;
            break;
        
        case 1:
            parsed.type = CMD_DERIVATIVE;
            
            if (!read_float(&cursor, &parsed.a) ||
                !read_float(&cursor, &parsed.delta_x) ||
                parsed.delta_x <= 0.0f) {
                return -1;
            }

            break;

        case 2: {
            parsed.type = CMD_E;
            long x;

            if (!read_long(&cursor, &x) || x < 1 || x > INT_MAX) {
                return -1;
            }

            parsed.x = (int)x;
            break;
        }

        default:
            return -1;
    }

    if (*skip_spaces(cursor) != '\0') {
        return -1;
    }

    *command = parsed;
    
    return 1;
}