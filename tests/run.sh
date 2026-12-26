#!/bin/sh
# Host tests for the protocol code. Needs gcc and g++.
set -e
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
src=components/commander_link
flags="-g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all"
for f in pb sec1 tiny_aes monocypher; do
  gcc $flags -std=c99 -c "$src/$f.c" -o "$out/$f.o"
done
g++ $flags -std=c++20 "$src/commander_session.cpp" tests/commander_session_test.cpp "$out"/*.o -o "$out/test"
"$out/test"
for suite in stick_motion stick_controls; do
  g++ $flags -std=c++20 "tests/${suite}_test.cpp" -o "$out/$suite"
  "$out/$suite"
done
