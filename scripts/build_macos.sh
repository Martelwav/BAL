#!/bin/bash
# Compilation complète + tests + installeurs sur un Mac (Xcode et CMake requis : brew install cmake ninja)
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION="$(grep -Eo 'project\(BAL VERSION [0-9.]+' CMakeLists.txt | awk '{print $3}')"
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
cmake --build build --parallel
./build/BALTests_artefacts/Release/BALTests
./installer/macos/make_installer.sh build "$VERSION"
