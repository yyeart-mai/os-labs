#include "library.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

int library_load(Library *lib, const char *path) {
    dlerror();

    void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        const char *err = dlerror();
        if (fprintf(
            stderr, "dlopen error: %s\n",
            err ? err : "unknown error"
            ) < 0) {
            perror("dlerror, diagnostic output");
        }
        return -1;
    }

    DerivativeFn derivative;
    EFn e;

    dlerror();
    void *derivative_symbol = dlsym(handle, "Derivative");
    const char *err = dlerror();
    if (err != NULL) {
        goto symbol_error;
    }

    dlerror();
    void *e_symbol = dlsym(handle, "E");
    err = dlerror();
    if (err != NULL) {
        goto symbol_error;
    }

    memcpy(&derivative, &derivative_symbol, sizeof derivative);
    memcpy(&e, &e_symbol, sizeof e);

    lib->handle = handle;
    lib->derivative = derivative;
    lib->e = e;

    return 0;

symbol_error:
    if (fprintf(stderr, "dlsym error: %s\n", err) < 0) {
        perror("fprintf");
    }

    if (dlclose(handle) != 0) {
        const char *close_err = dlerror();
        if (fprintf(stderr, "dlclose error: %s\n",
            close_err ? close_err : "unknown error") < 0) {
            perror("fprintf");
        }
    }

    return -1;
}

int library_unload(Library *lib) {
    if (lib->handle == NULL) {
        return 0;
    }

    if (dlclose(lib->handle) != 0) {
        if (fprintf(
            stderr, "dlclose error\n"
            ) < 0) {
            perror("dlclose, diagnostic output");
        }

        return -1;
    }

    lib->derivative = NULL;
    lib->e = NULL;
    lib->handle = NULL;

    return 0;
}