#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

test_dir="$(mktemp -d /tmp/homenx-lan-tests.XXXXXX)"
trap 'rm -rf -- "$test_dir"' EXIT
sanitizer_flags=(-fsanitize=address,undefined -fno-pie -no-pie -g)
shopt -s nullglob
tests=(tests/lan_*_test.cpp)
if [[ ${#tests[@]} -eq 0 ]]; then
    echo 'No tests/lan_*_test.cpp found.' >&2
    exit 1
fi
for src in "${tests[@]}"; do
    name="$(basename -- "$src" .cpp)"
    c++ -std=gnu++20 -Iprojects/daemon/src "${sanitizer_flags[@]}" "$src" -o "$test_dir/$name"
    ASAN_OPTIONS=detect_leaks=0 timeout --kill-after=5s 20s "$test_dir/$name"
done
