CC = cc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -g -fPIC
LDLIBS = -lm
CPPFLAGS += -D_POSIX_C_SOURCE=200809L
CPPFLAGS += -Isrc/core -Isrc/libs -Isrc/loader

OS := $(shell uname -s)

ifeq ($(OS),Darwin)
	LIB_EXT := dylib
	SHARED_FLAGS = -dynamiclib -Wl,-install_name,@rpath/$(@F)
	RPATH_FLAGS = -Wl,-rpath,@loader_path
	DL_LIBS =
else ifeq ($(OS),Linux)
	LIB_EXT := so
    SHARED_FLAGS = -shared
	RPATH_FLAGS = -Wl,-rpath,'$$ORIGIN'
	DL_LIBS = -ldl
else
	$(error Unsupported OS: $(OS))
endif

CPPFLAGS += -DLIB_EXT=\"$(LIB_EXT)\"

LIBRARIES := build/libimpl1.$(LIB_EXT) build/libimpl2.$(LIB_EXT)
PROGRAM1_SOURCES := src/apps/program1.c src/core/cli.c src/core/command.c
PROGRAM1_HEADERS := src/libs/contract.h src/core/cli.h src/core/command.h
PROGRAM2_SOURCES := src/apps/program2.c src/core/cli.c src/core/command.c src/loader/library.c
PROGRAM2_HEADERS := src/loader/library.h src/core/cli.h src/core/command.h

.PHONY: all clean run1 run2

all: $(LIBRARIES) build/program1 build/program2

build/libimpl%.$(LIB_EXT): src/libs/impl%.c src/libs/contract.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SHARED_FLAGS) $(LDFLAGS) $< -o $@ $(LDLIBS)

build/program1: $(PROGRAM1_SOURCES) $(PROGRAM1_HEADERS) build/libimpl1.$(LIB_EXT) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $(RPATH_FLAGS) $(PROGRAM1_SOURCES) -o $@ -Lbuild -limpl1 $(LDLIBS)

build/program2: $(PROGRAM2_SOURCES) $(PROGRAM2_HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) $(PROGRAM2_SOURCES) -o $@ $(LDLIBS) $(DL_LIBS)

build:
	mkdir -p $@

run1: build/program1
	./build/program1

run2: $(LIBRARIES) build/program2
	./build/program2

clean:
	rm -rf ./build