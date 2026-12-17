CC ?= cc
CFLAGS ?= -O2 -g "-ffile-prefix-map=$(CURDIR)=."
CPPFLAGS += -D_POSIX_C_SOURCE=200809L
WARN = -std=c11 -Wall -Wextra -Werror
PREFIX ?= /usr/local
OBJECTS = build/main.o build/frontend.o build/ownership.o build/x64.o build/math_ir.o build/opt.o build/cuda_lower.o build/embedded.o

all: bin/cprime
bin/cprime: cprime
	mkdir -p bin
	cp cprime bin/cprime
cprime: $(OBJECTS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJECTS)
build/%.o: src/%.c src/internal.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -c $< -o $@
build/runtime.o: src/runtime.c src/history.h src/transaction.h src/cprime_exact.h src/relspace.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIE -ftls-model=local-exec -DCP_STATS -c $< -o $@
build/embedded.o: src/embedded.S build/runtime.o stdlib/dtbr.cprime
	$(CC) -c $< -o $@
build:
	mkdir -p $@
