#!/bin/bash
# Compilation Linux (ALSA/JACK) + tests
set -euo pipefail
cd "$(dirname "$0")/.."
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
./build/BALTests_artefacts/Release/BALTests
