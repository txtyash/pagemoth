#!/bin/sh
# Everything that must pass before a change is pushed. CI runs the same steps.
# Linux; first run scripts/linux-deps.sh. The first build of the pinned
# dependencies takes a while and is then reused.
set -eu
cd "$(dirname "$0")/.."
jobs=$(getconf _NPROCESSORS_ONLN)
step() { printf '\n== %s ==\n' "$*"; }

step "dependencies"
scripts/build-deps.sh >build-deps.log 2>&1 || { tail -40 build-deps.log; exit 1; }
rm build-deps.log
step "build, warnings are errors"
make -s -j"$jobs" BUNDLED=1 WERROR=1
step "unit and UI tests"
make -s BUNDLED=1 WERROR=1 check check-ui
step "unit and UI tests under AddressSanitizer and UBSan"
make -s -j"$jobs" BUNDLED=1 SANITIZE=1 WERROR=1
make -s BUNDLED=1 SANITIZE=1 WERROR=1 check check-ui
step "static analysis"
scripts/lint.sh
step "fuzzing"
make -s BUNDLED=1 fuzz FUZZ_SECONDS="${FUZZ_SECONDS:-30}"
step "all checks passed"
