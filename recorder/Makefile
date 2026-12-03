# The recorder's tests on a desktop: `make check`.
CC = gcc
FLAGS = -std=c23 -D_GNU_SOURCE -ffp-contract=off -Wall -Wextra -Werror -I. -I../mathkit -pthread
SRC = recorder.c test/test_rec.c
DEP = $(SRC) recorder.h ../mathkit/mk_onset.h Makefile

all: build/test-san build/test-tsan
build/test-san: $(DEP)
	@mkdir -p build
	$(CC) $(FLAGS) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all $(SRC) -lm -o $@
build/test-tsan: $(DEP)
	@mkdir -p build
	$(CC) $(FLAGS) -O1 -g -fsanitize=thread $(SRC) -lm -o $@
build/test-f%: $(DEP)
	@mkdir -p build
	$(CC) $(FLAGS) -O1 -DREC_FAULT=$* -Wno-unused $(SRC) -lm -o $@
check:
	sh test/check.sh
clean:
	rm -rf build
.PHONY: all check clean
