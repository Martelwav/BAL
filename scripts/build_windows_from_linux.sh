#!/bin/bash
# Build Windows (installeur NSIS) depuis Linux : MinGW-w64 + JUCE 7.0.12 (JUCE 8 ne supporte plus MinGW).
# Prérequis Ubuntu : apt install g++-mingw-w64-x86-64-posix nsis cmake ninja-build git
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION="$(grep -Eo 'project\(BAL VERSION [0-9.]+' CMakeLists.txt | awk '{print $3}')"
[ -d deps/JUCE7 ] || git clone --depth 1 --branch 7.0.12 https://github.com/juce-framework/JUCE.git deps/JUCE7
[ -d deps/asiosdk ] || git clone --depth 1 https://github.com/jcelerier/asio-2 deps/asiosdk
cmake -G Ninja -B build-win -DCMAKE_BUILD_TYPE=Release -DBAL_JUCE_DIR="$PWD/deps/JUCE7" \
      -DBAL_ASIO_SDK_DIR="$PWD/deps/asiosdk" -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake
cmake --build build-win --parallel
x86_64-w64-mingw32-strip "build-win/BAL_artefacts/Release/La Boite A Live.exe"
mkdir -p dist
makensis -V2 -DVERSION="$VERSION" installer/windows/BAL.nsi
ls -la dist
