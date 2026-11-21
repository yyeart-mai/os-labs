#include "cli.h"
#include "command.h"

#include <errno.h>
#include <stdlib.h>
#include <stdio.h>

int run_cli(CommandHandler handler, void *ctx) {
    char *line = NULL;
    size_t cap = 0;
    int status = EXIT_SUCCESS;

    while (1) {
        errno = 0;

        if (getline(&line, &cap, stdin) == -1) {
            if (!feof(stdin)) {
                perror("getline");
                status = EXIT_FAILURE;
            }

            break;
        }

        Command cmd;
        int parsed = parse_command(line, &cmd);

        if (parsed == 0) {
            continue;
        }

        if (parsed == -1) {
            if (fprintf(stderr, "Unknown command\n") < 0) {
                status = EXIT_FAILURE;
                break;
            }

            continue;
        }

        if (handler(&cmd, ctx) != 0) {
            status = EXIT_FAILURE;
            break;
        }

        if (fflush(stdout) == EOF) {
            perror("fflush");
            status = EXIT_FAILURE;
            break;
        }
    }

    free(line);

    return status;
}