param(
    [ValidateSet('libraries','game','cpu-hot-inline','cpu-hot-clang','cpu-render-clang','probe','all','host','lift')][string]$Target = 'probe',
    [string]$GameDirectory,
    [string]$MsysRoot = "$env:USERPROFILE/.wrc4-tools/msys64",
    [string]$DevkitProDirectory = "$PSScriptRoot/../../../devkitPro"
)
$ErrorActionPreference = 'Stop'
$bash = Join-Path $MsysRoot 'usr/bin/bash.exe'
if (!(Test-Path -LiteralPath $bash)) { throw "MSYS2 bash is missing at $bash" }
$env:MSYSTEM = 'MSYS'
$env:CHERE_INVOKING = '1'
$env:WRC4_PROJECT_WIN = (Resolve-Path "$PSScriptRoot/../..").Path
$env:WRC4_DEVKIT_WIN = (Resolve-Path $DevkitProDirectory).Path
$env:WRC4_BUILD_TARGET = $Target
if ($GameDirectory) { $env:WRC4_GAME_WIN = (Resolve-Path -LiteralPath $GameDirectory).Path }
else { Remove-Item Env:WRC4_GAME_WIN -ErrorAction SilentlyContinue }
& $bash -lc '
set -euo pipefail
cd "$(cygpath -u "$WRC4_PROJECT_WIN")"
export DEVKITPRO=$(cygpath -u "$WRC4_DEVKIT_WIN")
export PATH="$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:/ucrt64/bin:$PATH"
case "$WRC4_BUILD_TARGET" in
    host|lift)
        cmake -S . -B build/host-msys -G Ninja -DWRC4_TOOLS_ONLY=ON -DCMAKE_BUILD_TYPE=Release
        cmake --build build/host-msys --target recomp -j4
        if [ "$WRC4_BUILD_TARGET" = lift ]; then
            [ -n "${WRC4_GAME_WIN:-}" ] || { echo "Use -GameDirectory with your PC v1.1 game folder" >&2; exit 1; }
            game=$(cygpath -u "$WRC4_GAME_WIN")
            build/host-msys/tools/recomp/recomp lift "$game/WRC4.exe" --out generated                 --entries tools/recomp/config/entries.txt --hooks tools/recomp/config/hooks.txt --include-dead
        fi ;;
    *) bash tools/scripts/build_switch2.sh "$WRC4_BUILD_TARGET" ;;
esac
'
if ($LASTEXITCODE -ne 0) { throw "Switch 2 $Target failed with exit $LASTEXITCODE" }
