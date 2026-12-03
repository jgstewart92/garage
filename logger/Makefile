# vbo2dlog on a desktop: `make` the program, `make check` its tests.
CFLAGS_REL = -std=c2x -D_GNU_SOURCE -O2 -ffp-contract=off -Wall -Wextra
CFLAGS_SAN = -std=c2x -D_GNU_SOURCE -O1 -g -ffp-contract=off -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra
# Planted faults for test.sh's negative controls: 1-16 and 19 change behaviour, 17 adds a warning, 18 a memory error (sanitizer build).
FAULTS = 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 19
SRC = vbo2dlog.c vbo2dlog.h

all: build/vbo2dlog build/vbo2dlog-san
build/vbo2dlog: $(SRC)
	@mkdir -p build
	$(CC) $(CFLAGS_REL) -o $@ vbo2dlog.c -lm
build/vbo2dlog-san: $(SRC)
	@mkdir -p build
	$(CC) $(CFLAGS_SAN) -o $@ vbo2dlog.c -lm
faults: $(FAULTS:%=build/vbo2dlog-f%) build/vbo2dlog-f18
build/vbo2dlog-f18: $(SRC)
	@mkdir -p build
	$(CC) $(CFLAGS_SAN) -DV2D_FAULT=18 -o $@ vbo2dlog.c -lm 2>/dev/null
build/vbo2dlog-f%: $(SRC)
	@mkdir -p build
	$(CC) $(CFLAGS_REL) -DV2D_FAULT=$* -o $@ vbo2dlog.c -lm 2>/dev/null
check:
	sh test.sh
cflags:
	@echo $(CFLAGS_REL)
clean:
	rm -rf build
.PHONY: all faults check clean cflags
