#!/bin/sh
# Builds and runs the decoder tests with the computer's C++ compiler.
set -e
cd "$(dirname "$0")/.."
out="${TMPDIR:-/tmp}/leaf_can_tests"
c++ -std=c++17 -Wall -Wextra -Werror tests/test_leaf_can.cpp -o "$out"
"$out"
