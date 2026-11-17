# Offline Steam compatibility

`offline.cpp` implements a local profile and cached statistics/achievements. It
never loads a Steam client, authenticates an online Steam account, uploads stats,
or exposes an overlay. `BLoggedOn` and `SteamAPI_IsSteamRunning` return false.
DLC queries return unavailable and enumerate no DLC. Unsupported methods stop
with the interface and slot number rather than return a fake online result.

Stats persist at `$WRC4_DATA_DIR/steam-offline.txt`, outside the game folder.
The record file stores stat values and achievement names supplied by the game;
there is no copied achievement schema or game data in this source. App ID 256330
is the public [WRC4 Steam app ID](https://store.steampowered.com/app/256330/).
The user ID is a synthetic local profile ID and provides no Steam authentication.

The supplied wrapper's strings identify SteamUser017, SteamUtils006,
STEAMUSERSTATS_INTERFACE_VERSION011 and STEAMAPPS_INTERFACE_VERSION006.
WRC4's consumer confirms these ABI slots:

| Interface | Slot | Observed use |
|---|---:|---|
| UserStats011 | 0 | RequestCurrentStats |
| Utils006 | 9 | GetAppID |
| Utils006 | 10 | SetOverlayNotificationPosition |
| Apps006 | 7 | BIsDlcInstalled |
| Apps006 | 10 | GetDLCCount |
| Apps006 | 11 | BGetDLCDataByIndex |

The three observed registrations are callbacks 1101, 1102, and 1103, with the
CCallbackBase layout `{vtable at 0, flags at 4, callback ID at 8}`. Interface
methods and callback virtual methods are MSVC x86 thiscall (`ECX=this`). The C
exports are cdecl. Callback data is emitted only from `SteamAPI_RunCallbacks`,
with compatible 4- or 8-byte packing selected from GetCallbackSizeBytes.
Registration and pending delivery are reentrant; unregister suppresses pending
callbacks for that object.

The asynchronous behavior follows the public Steamworks contracts for
[RunCallbacks](https://partner.steamgames.com/doc/api/steam_api) and
[ISteamUserStats](https://partner.steamgames.com/doc/api/ISteamUserStats).
Local operations succeed against local storage; that success does not represent
a Steam server response.

Run `python3 tests/steam/run_offline.py` for an isolated test of the actual guest
wrappers, callback packing/lifetime, stack cleanup, and profile persistence.
The default module registry must exclude the original steam_api.dll so imports
resolve to these host exports; keeping the original guest module takes priority
in the current module loader.
