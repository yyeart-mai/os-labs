CC = cc
CPPFLAGS = -D_POSIX_C_SOURCE=200809L
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -g
BUILD = build
PYTHON = python3
SANITIZERS = -fsanitize=address,undefined -fno-omit-frame-pointer
SERVER_SRC = src/server.c src/process.c src/scheduler.c src/exchange.c
CLIENT_SRC = src/client.c src/exchange.c

.PHONY: all server client clean test sanitize benchmark

all: server client

server: $(BUILD)/server
client: $(BUILD)/client

$(BUILD):
	mkdir -p $@

$(BUILD)/server: $(SERVER_SRC) src/exchange.h src/scheduler.h src/process.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SERVER_SRC) $(LDFLAGS) -o $@

$(BUILD)/client: $(CLIENT_SRC) src/exchange.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CLIENT_SRC) $(LDFLAGS) -o $@

$(BUILD)/test_scheduler: tests/test_scheduler.c src/scheduler.c src/scheduler.h src/exchange.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc tests/test_scheduler.c src/scheduler.c $(LDFLAGS) -o $@

test: all $(BUILD)/test_scheduler
	$(BUILD)/test_scheduler
	CHAT_BUILD=$(BUILD) $(PYTHON) -m unittest discover -s tests -v

sanitize:
	UBSAN_OPTIONS=halt_on_error=1 $(MAKE) BUILD=build/sanitize CFLAGS="$(CFLAGS) $(SANITIZERS)" test

benchmark: all
	CHAT_BUILD=$(BUILD) $(PYTHON) tests/benchmark.py

clean:
	rm -rf ./build
