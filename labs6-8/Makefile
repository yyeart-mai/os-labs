CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Wpedantic
CPPFLAGS += -D_POSIX_C_SOURCE=200809L $(shell pkg-config --cflags libzmq)
ifeq ($(shell uname -s),Darwin)
CPPFLAGS += -D_DARWIN_C_SOURCE
endif
LDLIBS += $(shell pkg-config --libs libzmq)

.PHONY: all run clean
all: build/controller build/worker

build/controller: src/controller.c src/input.c src/ipc.c src/input.h src/ipc.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $(filter %.c,$^) -o $@ $(LDLIBS)

build/worker: src/worker.c src/search.c src/ipc.c src/search.h src/ipc.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $(filter %.c,$^) -o $@ $(LDLIBS)

build:
	mkdir -p $@

run: all
	./build/controller

clean:
	$(RM) -r build
