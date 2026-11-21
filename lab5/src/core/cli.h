#ifndef CLI_H
#define CLI_H

#include "command.h"

typedef int (*CommandHandler)(const Command *command, void *ctx);

int run_cli(CommandHandler handler, void *ctx);

#endif