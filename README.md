# DV-Bridge

**D-Star / YSF / M17 / DMR / EchoLink / AllStar voice bridge**

A native Windows program that links six voice networks and relays voice between
them in real time:

- **D-Star** - DExtra (XRF) reflectors
- **YSF** - Yaesu System Fusion reflectors (V/D Mode 2 voice)
- **M17** - M17 reflectors (Codec 2 3200)
- **DMR** - one talkgroup on a DMR network (TGIF by default; any Homebrew/MMDVM master)
- **EchoLink** - one station or conference, directly or through an EchoLink proxy
- **AllStar** - one AllStar node, linked out like any other node

Any two or more can be enabled; each can be switched off from the window, and each
has its own **schedules** (see below). Whichever network is first to key up becomes
the source and its audio is sent to every other enabled network (one transmission
at a time, "talk-over" is dropped).
The caller's callsign is passed along; a DMR ID (e.g. from a DMR-to-YSF bridge) is
looked up on RadioID.net and shown as a callsign.

Written in C++ for Win32/Winsock, no installer, no runtime dependencies
(static CRT). Written by K5WH.

## What you need

- Windows 10/11 (x64).
- An **AMBE3000 vocoder reachable as an AMBEServer** (needed for D-Star, YSF and DMR; for example PA7LIM's
  AMBEServer with a ThumbDV/DVstick-style dongle on a PC or Raspberry Pi).
  D-Star, YSF and DMR use AMBE/AMBE+/AMBE+2 and the bridge transcodes between them
  with the chip; M17's Codec 2 is done in software. Three UDP ports are used on
  the AMBEServer host:
  - 2460 - D-Star rate profile
  - 2461 - YSF V/D Mode 2 profile
  - 2462 - YSF V/D Mode 1 (optional, off unless you tick "YSF Mode 1 vocoder";
    switched on automatically when DMR is enabled, since DMR uses the same format)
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
   - DMR: click **Settings...**, pick the network (**TGIF** is the default), and enter
     your DMR ID, the hotspot security key/password from your account and, if the
     network wants one, a 2-digit hotspot suffix (01-99). Then type the
     **talkgroup** number. Time slot 2 and colour code 1 are the defaults. See
     "About DMR" below.
   - EchoLink: click **Settings...** and enter your EchoLink callsign and password
     (use **Test login**), then type or **Pick...** the station or conference to
     link to. If UDP 5198/5199 can't be forwarded to your PC, tick *Connect through an
     EchoLink proxy* and enter a proxy from the public list at
     <http://echolink.org/proxylist.jsp> (port 8100, blank password for a public proxy).
   - AllStar: click **Settings...** and enter your own AllStar node number and
     callsign; add the node password and tick *Register* if you want the node listed
     with AllStarLink (**Test registration** checks it). Then type or **Pick...** the
     node to link to (a searchable list of every AllStar node).
5. Optionally adjust the per-direction gain (dB) - "Gain to D-Star" is often
   worth raising by about 10 dB.
6. Press **Connect**. At least two networks must be enabled.

Settings are saved to `%APPDATA%\DStarYSFBridge\config.ini`. Your EchoLink, AllStar and DMR
passwords are stored encrypted for your Windows user (not as plain text).

### About DMR

DV-Bridge logs in to a DMR master with the Homebrew/MMDVM protocol, the way a hotspot
does, and relays one talkgroup in each direction. When you transmit into DMR from another
network, the DMR ID used is the caller's if the caller is a number; otherwise the
callsign is looked up on RadioID.net (and cached), falling back to your own DMR ID.

**Please check the network's rules first.** DV-Bridge has no radio and reports no
frequency. [BrandMeister's wiki](https://wiki.brandmeister.network/index.php/Homebrew_repeater_protocol)
says this protocol is reserved for repeaters and hotspots with an RF module and asks
software bridges to use its separate Open Bridge arrangement, so a BrandMeister master
may refuse DV-Bridge (it is listed in the settings, with a note). It has been tested
with TGIF. For FreeDMR, DMR+ or any other master, choose *FreeDMR*, *DMR+* or *Other*
and enter the master host and port its operator gives you.

### Schedules

Each network has a **Schedule** button. With no schedules the network is linked
whenever the bridge is connected. Add named schedule entries to link only at certain
times - and to link to a **different reflector, station or node** in each entry,
for example one reflector for a weekly net and another the rest of the week. An
entry can be a weekly window (chosen days, from/to time, local or UTC) or a one-time
date range. The first entry whose time is open decides where that network links;
outside every entry the network stays unlinked while the others keep bridging.

### Backup and restore

**Back up...** / **Restore...** (also under the File menu) save and reload your
settings, schedules and the small lookup files as one `.dvb` file. The big station
and node lists are not included (they download again). Because passwords are
encrypted for the Windows user, a restore on a different PC or account asks you to
enter them again.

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
three-way bridge. DMR has been tested on TGIF. EchoLink (through a proxy, linked to the `*ECHOTEST*` conference)
and AllStar (linked out to the Parrot+ test node) have been used on the air in both
directions. Reports and bug reports are welcome.

Not supported yet: DCS / REF / XLX on the D-Star side, M17 voice+data (1600) and
encrypted/signed M17 streams (these are skipped), and **incoming** AllStar
connections (AllStar links go out from the bridge). Direct EchoLink connections need
UDP 5198/5199 reachable from the internet; incoming EchoLink calls only work in
that direct mode, not through a proxy.

## Licence and credits

GPL-3.0 - see `LICENSE`.

- **Codec 2** by David Rowe et al. ([drowe67/codec2](https://github.com/drowe67/codec2)),
  LGPL 2.1, compiled in from source under
  `BridgeCore/ThirdParty/Codec2` (see `README-BRIDGE.txt` there for the exact
  origin and the small build patches).
- **GSM 06.10** (EchoLink audio) by Jutta Degener and Carsten Bormann, TU Berlin
  (libgsm 1.0.22, permissive licence), under `BridgeCore/ThirdParty/gsm` - see the
  `COPYRIGHT` file there.
- **MMDVMHost** by Jonathan Naylor G4KLX et al. ([g4klx/MMDVMHost](https://github.com/g4klx/MMDVMHost)),
  GPL-2.0-or-later, used for DMR burst, link control and FEC encoding under
  `BridgeCore/ThirdParty/MMDVM` (see `README-BRIDGE.txt` there; the GPL-2.0-only
  `Utils` files were not used and replaced by a small implementation of our own).
- Protocol behaviour checked against the M17 specification and `mrefd`,
  MMDVM/YSFClients, MMDVMHost and DMRGateway (Homebrew DMR master protocol), the D-Star DExtra protocol as documented by the community,
  the EchoLink protocol as implemented by SvxLink, and IAX2 (RFC 5456) with the
  Asterisk and AllStarLink `app_rpt` behaviour.
- M17 reflector list: Pi-Star host files, generated from dvref.com.
- DMR ID lookup: RadioID.net.
- AllStar node list and registration: AllStarLink (allstarlink.org). EchoLink directory: echolink.org.
