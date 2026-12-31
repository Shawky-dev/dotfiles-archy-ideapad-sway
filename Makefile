# Builds and installs the programs of this setup into ~/.local/bin
PREFIX ?= $(HOME)/.local
export PREFIX

all test install clean:
	$(MAKE) -C src/desk $@
	$(MAKE) -C src/deskctl $@

.PHONY: all test install clean
