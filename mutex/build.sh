#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

build_dir=build/arm
case "${1:-}" in
  arm)
    cmake -S . -B "$build_dir" -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-Release}"
    cmake --build "$build_dir" --parallel "${JOBS:-2}"
    ;;
  test)
    cmake -S . -B build/tests -DBUILD_DEVICE=OFF -DBUILD_TESTING=ON
    cmake --build build/tests --parallel "${JOBS:-2}"
    (cd build/tests && ctest --output-on-failure)
    ;;
  depends)
    packages=(build-essential cmake pkg-config libgpiod-dev libzmq3-dev
              libopencv-dev alsa-utils qtbase5-dev qttools5-dev-tools)
    # Some distributions ship zmq.hpp in a separate package.
    if apt-cache show cppzmq-dev >/dev/null 2>&1; then
      packages+=(cppzmq-dev)
    fi
    apt-get install -y "${packages[@]}"
    ;;
  install)
    cmake --install "$build_dir" --prefix "${PREFIX:-/usr/local}"
    ;;
  run)
    exec "$build_dir/modules/main/mutex"
    ;;
  *)
    echo "Usage: bash build.sh {arm|test|depends|install|run}" >&2
    exit 2
    ;;
esac
