#include "contract.h"
#include "cli.h"

#include <stdio.h>
#include <stdlib.h>

int handler(const Command *command, void *ctx) {
    (void)ctx;

    float result;

    switch (command->type) {
        case CMD_SWITCH:
            if (fprintf(stderr, "Switch is unavailable\n") < 0) {
                perror("fprintf");
                return -1;
            }
            return 0;

        case CMD_DERIVATIVE:
            result = Derivative(command->a, command->delta_x);
            break;

        case CMD_E:
            result = E(command->x);
            break;

        default:
            return -1;
    }

    if (printf("%.9g\n", result) < 0) {
        perror("printf");
        return -1;
    }

    return 0;
}

int main(void) {
    if (printf("Using implementation №1\n") < 0 || fflush(stdout) == EOF) {
        perror("stdout");
        return EXIT_FAILURE;
    }

    return run_cli(handler, NULL);
}