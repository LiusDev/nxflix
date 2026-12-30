#!/bin/sh
# Prints the section of CHANGELOG.md for a version, such as 1.2.3.
set -eu
notes=$(awk -v heading="## $1" '
    /^## / { on = ($0 == heading || index($0, heading " ") == 1); next }
    on' "$(dirname "$0")/../CHANGELOG.md")
if [ -z "$(printf %s "$notes" | tr -d '[:space:]')" ]; then
    echo "CHANGELOG.md has nothing under \"## $1\"" >&2
    exit 1
fi
printf '%s\n' "$notes" | sed '/./,$!d'
