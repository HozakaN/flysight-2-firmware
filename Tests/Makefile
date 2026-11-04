# tests/Makefile
CC = gcc
CFLAGS = -Wall -Wextra -std=c99 -g
TARGETS = test_time test_config

all: $(TARGETS)

test_time: test_time.c
	$(CC) $(CFLAGS) -o $@ test_time.c

# config.c is built as it is, with stubs/ standing for the HAL and FatFs
test_config: test_config.c test_files.c ../FlySight/config.c ../FlySight/config.h
	$(CC) $(CFLAGS) -Istubs -o $@ test_config.c test_files.c

run: $(TARGETS)
	./test_time
	./test_config

clean:
	rm -rf $(TARGETS) $(addsuffix .dSYM,$(TARGETS))

.PHONY: all run clean
