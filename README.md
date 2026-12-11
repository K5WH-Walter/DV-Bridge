# DV-Bridge

**D-Star / YSF / M17 voice bridge**

A native Windows program that links reflectors on three digital-voice networks and
relays voice between them in real time:

- **D-Star** - DExtra (XRF) reflectors
- **YSF** - Yaesu System Fusion reflectors (V/D Mode 2 voice)
- **M17** - M17 reflectors (Codec 2 3200)

Any two or all three can be enabled; each can be switched off from the window.
Whichever network is first to key up becomes the source and its audio is sent to
every other enabled network (one transmission at a time, "talk-over" is dropped).
The caller's callsign is passed along; a DMR ID (e.g. from a DMR-to-YSF bridge) is
looked up on RadioID.net and shown as a callsign.

Written in C++ for Win32/Winsock, no installer, no runtime dependencies
(static CRT). Written by K5WH.

## What you need

- Windows 10/11 (x64).
- An **AMBE3000 vocoder reachable as an AMBEServer** (for example PA7LIM's
  AMBEServer with a ThumbDV/DVstick-style dongle on a PC or Raspberry Pi).
  D-Star and YSF use AMBE+/AMBE+2 and the bridge transcodes between them
  with the chip; M17's Codec 2 is done in software. Three UDP ports are used on
  the AMBEServer host:
  - 2460 - D-Star rate profile
  - 2461 - YSF V/D Mode 2 profile
  - 2462 - YSF V/D Mode 1 (optional, off unless you tick "YSF Mode 1 vocoder")
- An amateur radio licence and a callsign. Please read each reflector's rules
  before linking to it.

## Using it

1. Run `DV-Bridge.exe`.
2. In **Dongle COM Port** enter the AMBEServer as `host:port`, e.g.
   `192.168.3.27:2460` (the other two ports are derived from it).
3. Enter **your callsign**.
4. Tick the networks you want and fill in their reflectors:
   - D-Star: host and module (DExtra/XRF),
   - YSF: reflector host,
   - M17: pick the reflector from the list (downloaded from Pi-Star's
     `M17_Hosts.txt`, cached locally) and the module A-Z. Default is M17-555 / A.
5. Optionally adjust the per-direction gain (dB) - "Gain to D-Star" is often
   worth raising by about 10 dB.
6. Press **Connect**. At least two networks must be enabled.

Settings are saved to `%APPDATA%\DStarYSFBridge\config.ini`.

### Loop protection

If two of the networks are also joined elsewhere (a reflector interlink), what the
bridge relays can come straight back. The bridge drops echoes of the caller it
just relayed, ignores the tail of streams it joined mid-way, and cuts off any
single transmission longer than 5 minutes. These actions are logged as
`Loop guard: ...`.

## Building

Visual Studio 2022 or newer with the "Desktop development with C++" workload:

```
msbuild DStarYSFBridge.sln /p:Configuration=Release /p:Platform=x64
```

Output is in `bin\x64\Release`. Projects:

| Project | Purpose |
| --- | --- |
| `BridgeCore` | static library: protocol clients, vocoder interface, bridge engine |
| `BridgeGui` | the Windows application |
| `BridgeTestTool` | console version of the bridge |
| `DongleTestTool` | exercises the AMBEServer and Codec 2 |
| `DStarClientTestTool`, `YSFClientTestTool`, `M17ClientTestTool` | single-network monitors |
| `SyntheticDStarTx` | sends a synthetic D-Star transmission for testing |

## Status

D-Star, YSF and M17 have all been used on the air, in every direction, through a
three-way bridge. Reports and bug reports are welcome. Not supported yet:
DCS / REF / XLX on the D-Star side, M17 voice+data (1600) and encrypted/signed
M17 streams (these are skipped).

## Licence and credits

GPL-3.0 - see `LICENSE`.

- **Codec 2** by David Rowe et al. ([drowe67/codec2](https://github.com/drowe67/codec2)),
  LGPL 2.1, compiled in from source under
  `BridgeCore/ThirdParty/Codec2` (see `README-BRIDGE.txt` there for the exact
  origin and the small build patches).
- Protocol behaviour checked against the M17 specification and `mrefd`,
  MMDVM/YSFClients and the D-Star DExtra protocol as documented by the community.
- M17 reflector list: Pi-Star host files, generated from dvref.com.
- DMR ID lookup: RadioID.net.
