# Source provenance

This project starts from the author's DiRT 2 Recompiled implementation at
`XITRIX/Dirt-2-Recomp`, commit `188336ddea4b0079440bed1cb5decd17adc38628`.
The x86 lifter, guest runtime, Win32/COM bridges, SDL platform layer, build
helpers, and third-party patches are adapted from that project. Some internal
APIs and optional diagnostics retain the original design. WRC4 has a different
engine and its compatibility still needs independent validation.

WRC4 additions include PE export discovery, module metadata namespaces,
HIGHLOW rebasing, multi-module import binding, DLL/TLS initialization, foreign
callback-thread guest contexts, input identity verification, and staged-file
game exclusion checks. Compatibility work includes Win32 memory/resources,
logical UI/GDI objects, BSTR/VARIANT ownership, a bounded MSXML DOM interface,
private file storage, guest32 audio COM marshaling and DirectShow delivery.
These bridges use public interfaces and observed local call signatures; they
do not include copied proprietary game implementations. Component tests use
synthetic fixtures, with separate optional local checks against user-owned
media. Passing those tests does not establish a working game menu.

No original game executables, DLL bytes, assets, lifted source, shader caches,
media captures or packaged game data are part of this repository. The fixed
Dirt2 shader bytecode and its guest-address hooks are excluded. Original game
files are read in place. Writable settings/logs/cache use private storage and
bounded copy-on-write settings overlays, rather than modifying the installation.
Game-derived analysis, generated C, captures and binaries remain ignored.

The original Microsoft `d3dx9_43.dll` is extracted from the user's own DirectX
June 2010 CAB by the hash-verifying `tools/extract_directx.py`. It is a local
ignored input under `build/runtime-dlls/`, not distributed source or a bundled
runtime. `D3DCompiler_43.dll` is optional analysis input. The original Steam DLL
is also optional; default Steam behavior is the project's native offline shim.

## Public dependency sources

Graphics dependencies such as DXVK, MoltenVK and DXMT remain pinned Git
submodules, with the repository's documented platform patches. The additional
XML/audio dependencies use the sources below; their licenses and notices are
retained alongside the vendored files or downloaded source trees.

| Dependency | Pinned public source | License and local use |
|---|---|---|
| pugixml 1.15 | [upstream commit ee86beb30e4973f5feffe3ce63bfa4fbadf72f38](https://github.com/zeux/pugixml/tree/ee86beb30e4973f5feffe3ce63bfa4fbadf72f38) | MIT; three unmodified source files and license in `third_party/pugixml/`, backing the bounded native MSXML DOM. |
| FAudio / FACT / F3DAudio | [upstream commit 0c423758079863fc3044ba26dd00fc89c41f469e](https://github.com/FNA-XNA/FAudio/tree/0c423758079863fc3044ba26dd00fc89c41f469e) | zlib; vendored spatializer subset, plus a separately downloaded full static SDL3 backend. |
| FFmpeg 7.1.1 | [official release source](https://ffmpeg.org/releases/ffmpeg-7.1.1.tar.xz) | LGPL-2.1-or-later configuration, without GPL codecs; static ASF/WMV/WMA and Bink decoding with conversion libraries. Sources/build output are local ignored dependencies. |

Pugixml's source archive SHA-256 is
`51c102d4187fac99daa38af281b0772c5e6c586f65004cdc63f8f2e011a21492`.
See [its upstream record](../third_party/pugixml/UPSTREAM.md) and retained
[MIT license](../third_party/pugixml/LICENSE.md). The DOM bridge is project code;
pugixml does not itself implement MSXML COM or Windows Automation semantics.

The full pinned FAudio archive SHA-256 is
`1fc6b6827a5c5cc4050136dcccd45ec2e3f3695de1704553cef3178082fcc4d1`.
`third_party/faudio/build_backend.sh` validates this archive and builds under
ignored `build/deps/`. Its upstream CMake edit preserves the caller's Apple
deployment target. The vendored F3DAudio subset has marked validation/LFE safety
changes and a small project portability header. The guest spatial wrapper's
stereo delay approximation is not Windows bit parity; upstream InnerRadiusAngle
support is incomplete. See [the detailed source hashes, changes and build
record](../third_party/faudio/README.md) and [zlib license](../third_party/faudio/LICENSE).

The FAudio backend is built for SDL3. Its native XAudio2/XACT implementation is
wrapped by project guest32 marshaling rather than overlaid on guest structures.
The project guest FAPO adapter calls the original public IXAPO2.7 and optional
IXAPOParameters interfaces, with real COM ownership, guest32 descriptors and
aligned PCM transfer. Interface contracts follow the [Microsoft XAPO
documentation](https://learn.microsoft.com/en-us/windows/win32/api/xapo/nn-xapo-ixapo)
and the public 2.7 interface identifiers in [Wine's xapo.idl](https://github.com/wine-mirror/wine/blob/master/include/xapo.idl);
no proprietary DSP implementation is copied into the bridge. Synthetic gain
effects test actual FAudio mixing, and native startup now invokes the original
guest effects. The full XACT debug/authoring surface remains unsupported.
macOS component mixing/streaming tests have run; routing the
dependency helper for iOS/Switch/Switch 2 does not establish a device-tested port.

FFmpeg build flags in `tools/scripts/build_deps.sh` select the needed public
decoders/demuxers and `swscale`/`swresample`; the full FFmpeg source tree is not
vendored here. Original WMV/XWB payloads and decode outputs remain local and
ignored. Dependency licenses and static-link redistribution requirements still
apply to any binary release.

This project is not affiliated with the game's publisher or developer.

## Switch launcher UI

The native Switch frontend uses the public
[XITRIX Borealis fork](https://github.com/XITRIX/borealis/tree/ecd896f068efe1899c09cf7b14ba548507fe7cec)
at `ecd896f068efe1899c09cf7b14ba548507fe7cec`, also pinned by Moonlight-Switch
`30db8fded38ae1dbeb57f34b130afebfffe8e1c5`. The preparation helper writes source
only into ignored `build/src/borealis`. WRC4 provides its existing SDL3 target;
the dependency's nested SDL/GLFW checkouts are not used.

ROMFS includes public Material Icons and its Apache license, generic English
UI translations and system-status/cursor images. Standard/controller glyph
fonts come from the console's shared-font service. The upstream repository's
copied system-font files are not packaged. The package includes Borealis and
bundled dependency notices. The settings layout and persistence model are
authored WRC4 source, with no UI assets taken from the Steam installation.
