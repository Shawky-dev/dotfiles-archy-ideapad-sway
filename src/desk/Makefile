# desk: the notification list and the to-do card in one program.
PREFIX ?= $(HOME)/.local
PKGS = gtk+-3.0 gtk-layer-shell-0 gio-unix-2.0 json-glib-1.0
CFLAGS ?= -O2
override CFLAGS += -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror $(shell pkg-config --cflags $(PKGS))
LIBS = $(shell pkg-config --libs $(PKGS)) -lm
SRC = main.c notify.c list.c picture.c card.c colors.c sway.c logic.c trim.c
HDR = $(wildcard *.h)
TEST_PKGS = glib-2.0 pango

all: desk

desk: $(SRC:%.c=build/%.o)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LIBS)

build/%.o: %.c $(HDR) | build
	$(CC) $(CFLAGS) -c -o $@ $<

build:
	mkdir -p build

build/test_logic: test_logic.c logic.c logic.h | build
	$(CC) $(CFLAGS) -o $@ test_logic.c logic.c $(shell pkg-config --libs $(TEST_PKGS))

build/test_logic_san: test_logic.c logic.c logic.h | build
	$(CC) $(CFLAGS) -g -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_logic.c logic.c $(shell pkg-config --libs $(TEST_PKGS))

# Pango and fontconfig keep caches until exit, so leak checking would only report those.
test: build/test_logic build/test_logic_san
	./build/test_logic
	ASAN_OPTIONS=detect_leaks=0 ./build/test_logic_san

install: desk
	install -Dm755 desk $(DESTDIR)$(PREFIX)/bin/desk

clean:
	rm -rf build desk

.PHONY: all test install clean
