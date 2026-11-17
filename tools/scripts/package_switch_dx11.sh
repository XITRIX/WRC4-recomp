#!/bin/bash
# Legacy helper name retained only for the standalone native GPU diagnostic.
# The game uses package_switch.sh and D3D9, independently of this diagnostic.
set -euo pipefail
cd "$(dirname "$0")/../.."
exec python3 tools/scripts/package_switch2.py --platform switch --probe "$@"
