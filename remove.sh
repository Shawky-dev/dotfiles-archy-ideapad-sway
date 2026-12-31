#!/bin/sh
# Takes the dotfiles out of $HOME again: removes only the links stow made, never real files.
set -eu
stow -d "$(cd "$(dirname "$0")" && pwd)" -t "$HOME" -D home
