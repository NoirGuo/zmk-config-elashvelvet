#!/bin/sh
set -eu
here=$(dirname "$0")
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
build() { cc -std=gnu11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -g -I"$here/stub" "$@"; }
build "$here/test_sync.c" -o "$out/sync" &
first=$!
build "$here/test_dance.c" -o "$out/dance"
wait "$first"
"$out/sync"
"$out/dance"
