#!/bin/sh
# Debian and Ubuntu packages needed to build the pinned dependencies and to run
# every check. CI and new development machines both use this list.
set -eu
sudo=''
[ "$(id -u)" = 0 ] || sudo=sudo
$sudo apt-get update -q
$sudo apt-get install -y -q build-essential git curl cmake ninja-build pkg-config python3 \
	libasound2-dev libpulse-dev libpipewire-0.3-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxtst-dev \
	libwayland-dev libxkbcommon-dev wayland-protocols libdecor-0-dev libdbus-1-dev libudev-dev libibus-1.0-dev \
	libegl1-mesa-dev libgl1-mesa-dev libgles2-mesa-dev libdrm-dev libgbm-dev \
	xvfb xauth libgl1-mesa-dri
# For scripts/lint.sh and make fuzz.
$sudo apt-get install -y -q clang clang-tidy
# Newer releases package the sanitizer and fuzzer runtimes separately.
rt="libclang-rt-$(clang -dumpversion | cut -d. -f1)-dev"
if apt-cache show "$rt" >/dev/null 2>&1; then $sudo apt-get install -y -q "$rt"; fi
