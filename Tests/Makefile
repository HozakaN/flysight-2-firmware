# tests/Makefile
CC = gcc
CFLAGS = -Wall -Wextra -std=c99 -g
TARGETS = test_time test_config test_app_arm test_replay

all: $(TARGETS)

test_time: test_time.c
	$(CC) $(CFLAGS) -o $@ test_time.c

# config.c is built as it is, with stubs/ standing for the HAL and FatFs
test_config: test_config.c test_files.c ../FlySight/config.c ../FlySight/config.h
	$(CC) $(CFLAGS) -Istubs -o $@ test_config.c test_files.c

# The history of the arms of APP mode: app_arm_history.c has no dependency on the HAL
test_app_arm: test_app_arm.c ../FlySight/app_arm_history.c ../FlySight/app_arm_history.h
	$(CC) $(CFLAGS) -o $@ test_app_arm.c

# The replay of a track folder: replay_core.c has no dependency on the HAL nor on FatFs
test_replay: test_replay.c ../FlySight/replay_core.c ../FlySight/replay_core.h ../FlySight/time.c
	$(CC) $(CFLAGS) -o $@ test_replay.c

run: $(TARGETS)
	./test_time
	./test_config
	./test_app_arm
	./test_replay

clean:
	rm -rf $(TARGETS) $(addsuffix .dSYM,$(TARGETS))

.PHONY: all run clean
