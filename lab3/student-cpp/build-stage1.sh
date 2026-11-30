#!/usr/bin/env bash
# Builds the stage 1 solver into out/stage1.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p out
CXX=${CXX:-g++}
"$CXX" -O3 -std=c++20 -pthread -Wall -Wextra src/stage1.cpp -ltbb -o out/stage1
echo "built $(pwd)/out/stage1"
