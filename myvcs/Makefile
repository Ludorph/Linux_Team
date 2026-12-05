.DEFAULT_GOAL := all

CC ?= cc
CFLAGS = -std=gnu11 -Wall -Wextra -g -MMD -MP -I. $(shell pkg-config --cflags glib-2.0)
LDLIBS = $(shell pkg-config --libs glib-2.0)

CORE_SRC = $(wildcard core/*.c)
CORE_OBJ = $(CORE_SRC:.c=.o)
TEST_SRC = $(wildcard tests/*.c)
TEST_OBJ = $(TEST_SRC:.c=.o)

## GUI: 모델 계층은 GTK 를 쓰지 않으므로 tests/unit 에도 링크한다
HAVE_ADW  := $(shell pkg-config --exists 'libadwaita-1 >= 1.5' && echo yes)
GTK_CFLAGS = $(shell pkg-config --cflags libadwaita-1)
GTK_LIBS   = $(shell pkg-config --libs libadwaita-1)

MODEL_SRC = gui/model.c gui/recent.c
MODEL_OBJ = $(MODEL_SRC:.c=.o)
GUI_RES   = gui/resources.c
VIEW_SRC  = $(filter-out $(MODEL_SRC) $(GUI_RES), $(wildcard gui/*.c)) $(GUI_RES)
VIEW_OBJ  = $(VIEW_SRC:.c=.o)

-include $(CORE_OBJ:.o=.d) $(TEST_OBJ:.o=.d) $(MODEL_OBJ:.o=.d) $(VIEW_OBJ:.o=.d) cli/main.d

.PHONY: all gui check clean

all: myvcs $(if $(HAVE_ADW),myvcs-gui)

core/libmyvcs.a: $(CORE_OBJ)
	$(AR) rcs $@ $^

myvcs: cli/main.o core/libmyvcs.a
	$(CC) $(CFLAGS) -o $@ cli/main.o core/libmyvcs.a $(LDLIBS)

tests/unit: $(TEST_OBJ) $(MODEL_OBJ) core/libmyvcs.a
	$(CC) $(CFLAGS) -o $@ $(TEST_OBJ) $(MODEL_OBJ) core/libmyvcs.a $(LDLIBS)

## GUI 화면 계층
$(VIEW_OBJ): CFLAGS += $(GTK_CFLAGS)

$(GUI_RES): gui/myvcs.gresource.xml $(shell glib-compile-resources --sourcedir=gui --generate-dependencies gui/myvcs.gresource.xml 2>/dev/null)
	glib-compile-resources --sourcedir=gui --generate-source --target=$@ $<

myvcs-gui: $(VIEW_OBJ) $(MODEL_OBJ) core/libmyvcs.a
	$(CC) $(CFLAGS) -o $@ $(VIEW_OBJ) $(MODEL_OBJ) core/libmyvcs.a $(GTK_LIBS) $(LDLIBS)

ifeq ($(HAVE_ADW),yes)
gui: myvcs-gui
else
gui:
	@echo "libadwaita-1 (>= 1.5) 가 없어요: sudo apt install libgtk-4-dev libadwaita-1-dev" && false
endif

check: tests/unit myvcs
	./tests/unit && bash tests/cli_test.sh

clean:
	rm -f core/*.o core/*.a tests/*.o core/*.d tests/*.d cli/*.o cli/*.d tests/unit myvcs
	rm -f gui/*.o gui/*.d $(GUI_RES) myvcs-gui
