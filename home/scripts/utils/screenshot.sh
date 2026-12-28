#!/bin/sh
# Select a region, then annotate it (satty) or read its text into the clipboard.
# Usage: screenshot.sh [ocr]
# rofi-args: ocr
region=$(slurp) || exit 0
if [ "$1" = ocr ]; then
  if text=$(grim -g "$region" - | tesseract - - -l eng 2>/dev/null) && [ -n "$text" ]; then
    printf '%s' "$text" | wl-copy
    notify-send "OCR Screenshot" "Text copied to clipboard!"
  else
    notify-send "OCR Screenshot" "No text found"
  fi
else
  mkdir -p "$HOME/Pictures/Screenshots"
  grim -g "$region" - | satty --filename - --copy-command wl-copy \
    --output-filename "$HOME/Pictures/Screenshots/$(date +%Y-%m-%d_%H-%M-%S).png"
fi
