.DEFAULT_GOAL := all

CC ?= cc
CFLAGS = -std=gnu11 -Wall -Wextra -g -MMD -MP -I. $(shell pkg-config --cflags glib-2.0)
LDLIBS = $(shell pkg-config --libs glib-2.0)

CORE_SRC = $(wildcard core/*.c)
CORE_OBJ = $(CORE_SRC:.c=.o)
TEST_SRC = $(wildcard tests/*.c)
TEST_OBJ = $(TEST_SRC:.c=.o)

-include $(CORE_OBJ:.o=.d) $(TEST_OBJ:.o=.d) cli/main.d

.PHONY: all check clean

all: myvcs

core/libmyvcs.a: $(CORE_OBJ)
	$(AR) rcs $@ $^

myvcs: cli/main.o core/libmyvcs.a
	$(CC) $(CFLAGS) -o $@ cli/main.o core/libmyvcs.a $(LDLIBS)

tests/unit: $(TEST_OBJ) core/libmyvcs.a
	$(CC) $(CFLAGS) -o $@ $(TEST_OBJ) core/libmyvcs.a $(LDLIBS)

check: tests/unit myvcs
	./tests/unit && bash tests/cli_test.sh

clean:
	rm -f core/*.o core/*.a tests/*.o core/*.d tests/*.d cli/*.o cli/*.d tests/unit myvcs
