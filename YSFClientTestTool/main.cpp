// Phase 3 diagnostic tool. Two parts:
//   1. A self-test (no network) that round-trips Golay(24,12,8) and a full
//      FICH encode/decode through our own code, catching implementation
//      bugs independent of live traffic before we even open a socket.
//   2. A live connectivity test: polls a real YSF reflector and prints
//      DT/FI/callsign fields decoded from any received traffic, proving the
//      interleave/convolution/Golay/CRC chain against real on-air frames -
//      this is the actual validation gate for the FICH bit-ordering
//      assumptions flagged in YsfFich.h.
//
// Usage: YSFClientTestTool.exe <host> <ourCallsign>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <thread>

#include "../BridgeCore/Common/Logger.h"
#include "../BridgeCore/Ysf/Golay24128.h"
#include "../BridgeCore/Ysf/YsfBits.h"
#include "../BridgeCore/Ysf/YsfClient.h"
#include "../BridgeCore/Ysf/YsfVdMode2Payload.h"

using namespace Bridge;
using namespace Bridge::Ysf;

namespace {

void ConsoleLogSink(LogLevel level, const std::wstring& message) {
    const wchar_t* prefix = L"[INFO] ";
    if (level == LogLevel::Warning) prefix = L"[WARN] ";
    if (level == LogLevel::Error) prefix = L"[ERROR] ";
    std::fwprintf(stdout, L"%ls%ls\n", prefix, message.c_str());
}

bool SelfTest() {
    bool allOk = true;

    // Golay24128 round trip, no errors.
    for (uint32_t data = 0; data < 4096; data += 37) {
        uint32_t code = Golay24128::Encode(data);
        bool ok = false;
        uint32_t decoded = Golay24128::Decode(code, ok);
        uint32_t decodedData = (decoded >> 12) & 0xFFF;
        if (!ok || decodedData != data) {
            Logger::Instance().Error(L"SelfTest: Golay round trip failed for data=" + std::to_wstring(data));
            allOk = false;
        }
    }

    // Golay24128 with a 2-bit error injected - should still correct (min distance 8, corrects <=3 errors).
    {
        uint32_t data = 0xABC;
        uint32_t code = Golay24128::Encode(data);
        uint32_t corrupted = code ^ 0x000005; // flip 2 low bits
        bool ok = false;
        uint32_t decoded = Golay24128::Decode(corrupted, ok);
        uint32_t decodedData = (decoded >> 12) & 0xFFF;
        if (!ok || decodedData != data) {
            Logger::Instance().Error(L"SelfTest: Golay error-correction test failed");
            allOk = false;
        }
    }

    // Full FICH encode/decode round trip through a synthetic 120-byte frame.
    {
        Byte frame[kFrameLengthBytes] = {};
        std::memcpy(frame, kSyncPattern, kSyncLengthBytes);

        YsfFich fich;
        fich.SetFI(FrameInfo::Communications);
        fich.SetDT(DataType::VdMode1);
        fich.SetFN(3);
        fich.SetFT(5);
        fich.SetCM(0);
        fich.SetBN(0);
        fich.SetBT(0);
        fich.Encode(frame);

        YsfFich decoded;
        bool ok = decoded.Decode(frame);
        if (!ok || decoded.GetFI() != FrameInfo::Communications || decoded.GetDT() != DataType::VdMode1 ||
            decoded.GetFN() != 3 || decoded.GetFT() != 5) {
            Logger::Instance().Error(L"SelfTest: FICH round trip failed");
            allOk = false;
        }
    }

    if (allOk) {
        Logger::Instance().Info(L"SelfTest: Golay/FICH round trips passed.");
    }
    return allOk;
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    Logger::Instance().SetSink(ConsoleLogSink);

    if (!SelfTest()) {
        Logger::Instance().Error(L"Self-test failed - fix before trusting live results.");
        return 1;
    }

    if (argc < 3) {
        std::fwprintf(stderr, L"Usage: %ls <host> <ourCallsign> [seconds]\n", argv[0]);
        return 1;
    }
    std::wstring host = argv[1];
    std::wstring callsignArg = argv[2];
    std::string ourCallsign;
    for (wchar_t ch : callsignArg) ourCallsign.push_back(static_cast<char>(ch));
    int runSeconds = argc >= 4 ? std::wcstol(argv[3], nullptr, 10) : 60;

    // Raw AMBE capture: every Communications frame's 5x9-byte voice segments,
    // in on-air order, exactly as received from the reflector - independent
    // of BridgeGui's own dongle (can't share one physical ThumbDV between two
    // processes), decoded later once BridgeGui releases the port. This is
    // the one thing not yet verified: not what the bridge encodes internally,
    // but what a real receiver actually gets off the network.
    YsfClient client;
    ByteBuffer rawCapture;

    // Payload-layout analysis of real traffic. For V/D Mode 1 (DT=0) each 18-byte
    // payload section is [9 bytes][9 bytes]; one half is the 72-bit AMBE voice
    // frame (laid out per the DMR A/B/C tables, whose 'A' word is a Golay(24,12)
    // codeword), the other half is the data channel. Counting valid-Golay 'A'
    // words at each half tells us, from real radio traffic rather than our own
    // chip's say-so, which half holds the voice.
    struct SrcStats {
        int framesByDt[4] = {0, 0, 0, 0};
        int sections = 0;       // DT=0 communications sections examined
        int validAt0 = 0;       // 'A' word valid when voice assumed in first half
        int validAt9 = 0;       // ... assumed in second half
        int vd2Groups = 0;      // DT=2: repetition-FEC groups examined
        int vd2AgreeWhitened = 0;   // ... unanimous after deinterleave + de-whiten (our decode)
        int vd2AgreePlain = 0;      // ... unanimous after deinterleave only (control)
        bool printedFich[4] = {false, false, false, false};
    };
    std::map<std::string, SrcStats> stats;
    static const unsigned kDmrA[24] = {0,4,8,12,16,20,24,28,32,36,40,44,48,52,56,60,64,68,1,5,9,13,17,21};
    auto aValid = [](const Byte* chunk9) {
        uint32_t a = 0;
        for (unsigned i = 0; i < 24; ++i) a = (a << 1) | (ReadBit(chunk9, kDmrA[i]) ? 1u : 0u);
        return Golay24128::Encode((a >> 12) & 0xFFF) == a;
    };

    // Raw 49-bit voice payloads from real V/D Mode 2 traffic (7 bytes per 20 ms
    // segment, exactly what the bridge would hand to the chip), kept per source
    // so a real person's speech can be decoded offline and listened to.
    std::map<std::string, ByteBuffer> vd2Raw;

    client.SetFrameCallback([&rawCapture, &stats, &aValid, &vd2Raw](const Frame& frame, const std::string& src, bool end) {
        if (frame.fich.GetFI() == FrameInfo::Communications && frame.fich.GetDT() == DataType::VdMode2) {
            ByteBuffer& buf = vd2Raw[src];
            for (const auto& seg : frame.voice) {
                buf.insert(buf.end(), seg.begin(), seg.begin() + 7);
            }
        }
        {
            SrcStats& st = stats[src];
            unsigned dt = frame.fich.GetDT() & 3;
            ++st.framesByDt[dt];
            if (!st.printedFich[dt]) {
                st.printedFich[dt] = true;
                std::wstring srcW0(src.begin(), src.end());
                Logger::Instance().Info(L"FICH src=" + srcW0 + L" first frame of DT=" + std::to_wstring(dt) +
                                         L": FI=" + std::to_wstring(frame.fich.GetFI()) + L" CM=" + std::to_wstring(frame.fich.GetCM()) +
                                         L" BN=" + std::to_wstring(frame.fich.GetBN()) + L" BT=" + std::to_wstring(frame.fich.GetBT()) +
                                         L" FN=" + std::to_wstring(frame.fich.GetFN()) + L" FT=" + std::to_wstring(frame.fich.GetFT()) +
                                         L" MR=" + std::to_wstring(frame.fich.GetMR()) + L" Dev=" + std::to_wstring(frame.fich.GetDev()) +
                                         L" DGId=" + std::to_wstring(frame.fich.GetDGId()));
            }
            if (frame.fich.GetFI() == FrameInfo::Communications && dt == DataType::VdMode2) {
                int agreeW = 0, totalW = 0, agreeP = 0, totalP = 0;
                VdMode2Payload::MeasureRepetitionAgreement(frame.raw.data(), true, agreeW, totalW);
                VdMode2Payload::MeasureRepetitionAgreement(frame.raw.data(), false, agreeP, totalP);
                st.vd2Groups += totalW;
                st.vd2AgreeWhitened += agreeW;
                st.vd2AgreePlain += agreeP;
            }
            if (frame.fich.GetFI() == FrameInfo::Communications && dt == DataType::VdMode1) {
                for (int k = 0; k < 5; ++k) {
                    const Byte* section = frame.raw.data() + kSyncLengthBytes + kFichLengthBytes + k * 18;
                    ++st.sections;
                    if (aValid(section)) ++st.validAt0;
                    if (aValid(section + 9)) ++st.validAt9;
                }
            }
        }
        std::wstring srcW(src.begin(), src.end());
        Logger::Instance().Info(L"FRAME   FI=" + std::to_wstring(frame.fich.GetFI()) +
                                 L" DT=" + std::to_wstring(frame.fich.GetDT()) +
                                 L" FN=" + std::to_wstring(frame.fich.GetFN()) +
                                 L" FT=" + std::to_wstring(frame.fich.GetFT()) +
                                 L" src=" + srcW +
                                 L" end=" + (end ? L"yes" : L"no"));
        if (frame.fich.GetFI() == FrameInfo::Communications && frame.fich.GetDT() == DataType::VdMode1) {
            for (const auto& seg : frame.voice) {
                rawCapture.insert(rawCapture.end(), seg.begin(), seg.end());
            }
        }
    });

    Logger::Instance().Info(L"Connecting to " + host + L"...");
    if (!client.Connect(host, ourCallsign)) {
        Logger::Instance().Error(L"Connect() failed to send the initial poll.");
        return 1;
    }

    Logger::Instance().Info(L"Running for " + std::to_wstring(runSeconds) + L" seconds - watching for reflector response and any traffic.");
    auto start = std::chrono::steady_clock::now();
    bool loggedLinked = false;
    while (std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count() < runSeconds) {
        client.Tick();
        if (client.IsLinked() && !loggedLinked) {
            Logger::Instance().Info(L"Link is UP (receiving responses from reflector).");
            loggedLinked = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    if (!loggedLinked) {
        Logger::Instance().Warning(L"Never received a response from the reflector within 60s.");
    }

    Logger::Instance().Info(L"Disconnecting...");
    client.Disconnect();

    for (const auto& kv : vd2Raw) {
        std::string safe;
        for (char c : kv.first) safe.push_back((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ? c : '_');
        std::wstring path = L"C:\\Users\\walterh\\AppData\\Local\\Temp\\claude\\s\\893600447447\\scratchpad\\ysf_vd2_raw49_" +
                            std::wstring(safe.begin(), safe.end()) + L".bin";
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(kv.second.data()), static_cast<std::streamsize>(kv.second.size()));
        Logger::Instance().Info(L"Wrote VD Mode 2 raw payloads (" + std::to_wstring(kv.second.size() / 7) + L" segments, 7 bytes each): " + path);
    }

    Logger::Instance().Info(L"=== PAYLOAD ANALYSIS (per source) ===");
    for (const auto& kv : stats) {
        const SrcStats& st = kv.second;
        std::wstring name(kv.first.begin(), kv.first.end());
        Logger::Instance().Info(L"src '" + name + L"': frames by DT  0=" + std::to_wstring(st.framesByDt[0]) +
                                 L" 1=" + std::to_wstring(st.framesByDt[1]) + L" 2=" + std::to_wstring(st.framesByDt[2]) +
                                 L" 3=" + std::to_wstring(st.framesByDt[3]));
        if (st.vd2Groups > 0) {
            Logger::Instance().Info(L"   DT=2 repetition groups: " + std::to_wstring(st.vd2Groups) +
                                     L"  unanimous with our deinterleave+de-whiten: " + std::to_wstring(st.vd2AgreeWhitened) +
                                     L" (" + std::to_wstring(st.vd2AgreeWhitened * 100 / st.vd2Groups) + L"%)" +
                                     L"  deinterleave only (control): " + std::to_wstring(st.vd2AgreePlain) +
                                     L" (" + std::to_wstring(st.vd2AgreePlain * 100 / st.vd2Groups) + L"%)");
        }
        if (st.sections > 0) {
            Logger::Instance().Info(L"   DT=0 voice sections: " + std::to_wstring(st.sections) +
                                     L"  valid 'A' word if voice in FIRST half (+0): " + std::to_wstring(st.validAt0) +
                                     L"  in SECOND half (+9): " + std::to_wstring(st.validAt9));
        }
    }

    if (!rawCapture.empty()) {
        std::wstring path = L"C:\\Users\\walterh\\AppData\\Local\\Temp\\claude\\C--Users-walterh--claude\\"
                             L"7396f01d-e884-4ef3-866e-a91e6dafd0fd\\scratchpad\\ysf_reflector_raw_ambe.bin";
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(rawCapture.data()), static_cast<std::streamsize>(rawCapture.size()));
        Logger::Instance().Info(L"Wrote raw AMBE capture (" + std::to_wstring(rawCapture.size()) + L" bytes, " +
                                 std::to_wstring(rawCapture.size() / 9) + L" frames): " + path);
    } else {
        Logger::Instance().Info(L"No Communications frames captured - nothing to write.");
    }

    return 0;
}
