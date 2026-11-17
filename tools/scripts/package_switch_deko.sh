#!/bin/bash
# The inherited deko3d path needs a WRC4-specific offline shader pipeline.
# It must never package a renamed DiRT2 shader pack as WRC4 support.
set -euo pipefail
cat >&2 <<'EOF'
WRC4 deko3d packaging is not implemented: no WRC4 offline shader pack has been validated.
Use tools/scripts/build_switch_dx11.sh and tools/scripts/package_switch.sh for
WRC4's D3D9 -> DXVK -> NVK development target instead.
EOF
exit 1
