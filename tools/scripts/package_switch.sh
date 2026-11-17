#!/bin/bash
# Package WRC4's D3D9 -> DXVK -> NVK NRO, without game data.
# Usage: package_switch.sh [output directory] [--build-dir directory]
set -euo pipefail
cd "$(dirname "$0")/../.."
exec python3 tools/scripts/package_switch2.py --platform switch "$@"
