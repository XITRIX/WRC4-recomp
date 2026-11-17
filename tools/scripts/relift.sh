#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
cmake --preset host-tools
cmake --build --preset host-tools
python3 tools/lift_game.py "$@"
