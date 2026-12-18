DMR burst/LC encoders from MMDVMHost
====================================

Source:  https://github.com/G4KLX/MMDVMHost  (master, fetched 2026-12-17)
Authors: Jonathan Naylor G4KLX and contributors (see each file's header)
Licence: GNU GPL v2 or (at your option) any later version - used here under GPL v3, like the
         rest of DV-Bridge.

Files copied unchanged: BPTC19696, CRC, DMRLC, DMRFullLC, DMRSlotType, DMREMB, DMREmbeddedData,
Golay2087, Hamming, QR1676, RS129, DMRDefines.h.

Replaced by small DV-Bridge shims (not from MMDVMHost): Defines.h, Log.h, Utils.h, Utils.cpp
(MMDVMHost's own Utils.cpp is "GPL v2 only" and is therefore not used).

Used to build DMR voice headers, voice bursts (sync + embedded link control) and terminators
for the DMR network (BrandMeister, TGIF, ...).
