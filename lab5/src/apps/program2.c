#include "cli.h"
#include "library.h"

#include <stdio.h>
#include <stdlib.h>

typedef struct {
    Library lib;
    int impl;
} ProgramState;

const char *const paths[] = {
    "./build/libimpl1." LIB_EXT,
    "./build/libimpl2." LIB_EXT
};

int switch_impl(ProgramState *state) {
    int next_impl = state->impl == 1 ? 2 : 1;
    Library next = {0};

    if (library_load(&next, paths[next_impl - 1]) != 0) {
        return 0;
    }

    if (library_unload(&state->lib) != 0) {
        (void)library_unload(&next);
        return -1;
    }

    state->lib = next;
    state->impl = next_impl;

    if (printf("Using implementation %d\n", state->impl) < 0) {
        perror("printf");
        return -1;
    }

    return 0;
}

int handler(const Command *cmd, void *ctx) {
    ProgramState *state = ctx;
    float result;

    switch (cmd->type) {
        case CMD_SWITCH:
            return switch_impl(state);

        case CMD_DERIVATIVE:
            result = state->lib.derivative(
                cmd->a, cmd->delta_x
            );
            break;

        case CMD_E:
            result = state->lib.e(cmd->x);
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
    ProgramState state = {0};
    int status = EXIT_SUCCESS;

    if (library_load(&state.lib, paths[0]) != 0) {
        return EXIT_FAILURE;
    }

    state.impl = 1;

    if (printf("Using implementation %d\n", state.impl) < 0 ||
        fflush(stdout) == EOF) {
        perror("stdout");
        status = EXIT_FAILURE;
    } else {
        status = run_cli(handler, &state);
    }

    if (library_unload(&state.lib) != 0) {
        status = EXIT_FAILURE;
    }

    return status;
}