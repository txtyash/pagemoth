#!/bin/sh
# Clang's static analyzer over the program. Any finding fails.
# Needs clang-tidy and the pinned dependencies (scripts/build-deps.sh).
set -eu
cd "$(dirname "$0")/.."
${CLANG_TIDY:-clang-tidy} --quiet \
	--checks='-*,clang-analyzer-*,-clang-analyzer-security.insecureAPI.*' \
	--warnings-as-errors='*' \
	src/*.c -- -std=gnu11 -Ideps/prefix/include -Isrc -DAPP_VERSION='"lint"'
