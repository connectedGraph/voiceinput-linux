#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${MIMO_BUILD_DIR:-/data/cache/mimo-asr/native}"

bash "$DIR/scripts/build-native.sh"

c++ -std=c++20 -O2 -Wall -Wextra -DMIMO_DEFAULT_PROJECT_DIR="\"$DIR\"" \
  -I"$BUILD_DIR" -I"$DIR/native/app" \
  "$DIR/tests/test_core.cpp" \
  "$DIR/native/app/config.cpp" "$DIR/native/app/recorder.cpp" "$DIR/native/app/asr.cpp" \
  "$DIR/native/app/evdev.cpp" "$DIR/native/app/clipboard.cpp" \
  "$BUILD_DIR/ext-data-control-v1-client-protocol.o" \
  $(pkg-config --cflags --libs gtk+-3.0 gio-2.0 gio-unix-2.0 libcurl libudev wayland-client) \
  -lm -o "$BUILD_DIR/test_core"

env -u WAYLAND_DISPLAY xvfb-run -a "$BUILD_DIR/test_core"
if [[ -S "${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/${WAYLAND_DISPLAY:-wayland-1}" ]]; then
  timeout 15 env WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-wayland-1}" "$BUILD_DIR/test_core" --wayland-only
fi
dbus-run-session -- env -u WAYLAND_DISPLAY xvfb-run -a python3 "$DIR/tests/test_perf_and_desktop.py"
echo "bridge Version: $("$DIR/build/bridge-client" Version)"
