# myshell build: one object per source file, then link myshell, server, client, demo

CC      = gcc
# -pthread is needed by the server (client threads and the scheduler thread)
CFLAGS  = -Wall -Wextra -g -pthread
# exposes POSIX functions (sigaction, clock_gettime) on every Linux compiler setting
CPPFLAGS = -D_DEFAULT_SOURCE
SRC     = src
BUILD   = build
TARGET  = myshell

# objects every program needs to parse and run a command line (Phase 1 engine)
CORE_OBJS   = $(BUILD)/errors.o $(BUILD)/parser.o $(BUILD)/executor.o $(BUILD)/builtins.o

# phase 1: local shell
SHELL_OBJS  = $(CORE_OBJS) $(BUILD)/lineio.o $(BUILD)/main.o

# phase 4 scheduler modules. only the ones whose source exists are built, so the
# project also builds while the modules are being added one by one
SCHED_MODULES = scheduler policy timeline task runner srvlog
SCHED_SRCS  = $(wildcard $(addprefix $(SRC)/,$(addsuffix .c,$(SCHED_MODULES))))
SCHED_OBJS  = $(patsubst $(SRC)/%.c,$(BUILD)/%.o,$(SCHED_SRCS))

# phase 4: server (client threads, scheduler thread, runners) and client
SERVER_OBJS = $(CORE_OBJS) $(BUILD)/net.o $(BUILD)/server.o $(SCHED_OBJS)
CLIENT_OBJS = $(BUILD)/errors.o $(BUILD)/lineio.o $(BUILD)/net.o $(BUILD)/client.o

# every header; objects are rebuilt when any of them changes, which keeps the rules short
HEADERS     = $(wildcard $(SRC)/*.h)

all: $(TARGET) server client demo tests/hello

# link step for each program
$(TARGET): $(SHELL_OBJS)
	$(CC) $(SHELL_OBJS) -o $@

server: $(SERVER_OBJS)
	$(CC) $(SERVER_OBJS) -pthread -o $@

client: $(CLIENT_OBJS)
	$(CC) $(CLIENT_OBJS) -o $@

# the simulated program that the scheduler runs, stands on its own
demo: $(BUILD)/demo.o
	$(CC) $(BUILD)/demo.o -o $@

# compile step: one object per source file, shared by every program that uses it
$(BUILD)/%.o: $(SRC)/%.c $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD):
	mkdir -p $@

tests/hello: tests/hello.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $< -o $@

run: $(TARGET)
	./$(TARGET)

test: all
	sh tests/run_tests.sh

clean:
	rm -rf $(BUILD) $(TARGET) server client demo tests/hello tests/hello.dSYM

.PHONY: all run test clean
