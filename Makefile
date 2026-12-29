CC ?= cc
OPT ?= -O2
CFLAGS += $(OPT) -std=gnu11 -Wall -Wextra -fPIC -pthread -ffp-contract=off -Isrc
LDLIBS += -lm -pthread

ifeq ($(NATIVE),1)
CFLAGS += -march=native
endif

UNAME := $(shell uname -s)
ifeq ($(UNAME),Darwin)
ADDON_LDFLAGS = -bundle -undefined dynamic_lookup
else
ADDON_LDFLAGS = -shared
endif

LIB_SRC := $(filter-out src/cli.c src/napi.c,$(wildcard src/*.c))
LIB_OBJ := $(patsubst src/%.c,build/obj/%.o,$(LIB_SRC))

all: build/pied build/pied.node build/libpied.a

build/obj/%.o: src/%.c src/pied.h src/internal.h $(wildcard src/*.h)
	@mkdir -p build/obj
	$(CC) $(CFLAGS) -c $< -o $@

build/libpied.a: $(LIB_OBJ)
	rm -f $@
	ar rcs $@ $^

build/pied: build/obj/cli.o $(LIB_OBJ)
	$(CC) $(CFLAGS) $^ -o $@ $(LDLIBS)

build/pied.node: build/obj/napi.o $(LIB_OBJ)
	$(CC) $(CFLAGS) $(ADDON_LDFLAGS) $^ -o $@ $(LDLIBS)

test: all
	node test/js.test.js
	node test/render.test.js
	@if command -v bun >/dev/null; then \
	  bun test/js.test.js && bun test/render.test.js; fi

test-rust:
	cargo test

clean:
	rm -rf build

.PHONY: all test test-rust clean
