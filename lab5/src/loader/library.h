#ifndef LIBRARY_H
#define LIBRARY_H

typedef float (*DerivativeFn)(float, float);
typedef float (*EFn)(int);

typedef struct {
    void *handle;
    DerivativeFn derivative;
    EFn e;
} Library;

int library_load(Library *lib, const char *path);
int library_unload(Library *lib);

#endif