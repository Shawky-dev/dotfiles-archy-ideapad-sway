# deskctl: the song in the bar, the screens, and what the lock screen shows.
PREFIX ?= $(HOME)/.local

all:
	cargo build --release --locked

test:
	cargo test --locked

install: all
	install -Dm755 target/release/deskctl $(DESTDIR)$(PREFIX)/bin/deskctl

clean:
	cargo clean

.PHONY: all test install clean
