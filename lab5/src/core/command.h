#ifndef COMMAND_H
#define COMMAND_H

typedef enum {
    CMD_SWITCH,
    CMD_DERIVATIVE,
    CMD_E
} CommandType;

typedef struct {
    CommandType type;
    float a;
    float delta_x;
    int x;
} Command;

int parse_command(const char* line, Command *command);

#endif