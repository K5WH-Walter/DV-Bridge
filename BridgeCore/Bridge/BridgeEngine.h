#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../Common/RingBuffer.h"
#include "../DStar/IDStarReflectorClient.h"
#include "../Dongle/DongleWorker.h"
#include "../M17/M17Client.h"
#include "../Ysf/YsfClient.h"
#include "BridgeState.h"
#include "DmrIdLookup.h"

namespace Bridge {

// Which networks to join and where each one connects. A link that is disabled
// is never connected: it neither sends nor receives anything.
struct BridgeSettings {
    std::string callsign;

    bool dstarEnabled = true;
    std::wstring dstarHost;
    char dstarModule = 'C';

    bool ysfEnabled = true;
    std::wstring ysfHost;

    bool m17Enabled = false;
    std::wstring m17Host;
    uint16_t m17Port = 17000;
    char m17Module = 'A';
};

// Routing core of the bridge. It joins up to three networks - D-Star (DExtra),
// YSF and M17 - into one half-duplex "conference": whichever link is first to
// carry a transmission becomes the source, and its audio is sent to every
// OTHER enabled link. Anything that keys up on another link meanwhile is
// dropped (talk-over), as a single transmission is relayed at a time.
//
// Audio path: each 20 ms voice frame from the source (AMBE for D-Star/YSF,
// Codec 2 for M17) is submitted to the DongleWorker as one job naming every
// destination. The worker decodes it once to PCM and encodes it once per
// destination format; results come back in order and are
//   D-Star: queued one frame at a time and sent every 20 ms,
//   YSF:    bundled five to a YSF frame and sent every 100 ms,
//   M17:    bundled two to an M17 packet and sent every 40 ms.
// The three send queues are drained at those fixed cadences by Tick() - the
// receiving ends need the on-air pacing, while the vocoders deliver in bursts.
class BridgeEngine {
public:
    BridgeEngine(std::unique_ptr<DStar::IDStarReflectorClient> dstarClient, DongleSet& dongles);

    bool Connect(const BridgeSettings& settings);
    void Disconnect();

    // Call frequently (every 10-20 ms): drives the clients and the send queues.
    void Tick();

    // Audio gain in dB for audio travelling toward each network.
    void SetGainsDb(double toDStarDb, double toYsfDb, double toM17Db) {
        m_dongleWorker.SetGainDb(Link::DStar, toDStarDb);
        m_dongleWorker.SetGainDb(Link::Ysf, toYsfDb);
        m_dongleWorker.SetGainDb(Link::M17, toM17Db);
    }

    BridgeState GetState() const;

private:
    // Which link is currently the source of a transmission.
    enum class Source { None, DStar, Ysf, M17 };
    static Link LinkOf(Source source);

    void OnDStarHeader(const DStar::Header& header);
    void OnDStarVoiceFrame(const DStar::VoiceFrame& frame);
    void OnYsfFrame(const Ysf::Frame& frame, const std::string& sourceCallsign, bool endOfTransmission);
    void OnM17Stream(const M17::StreamFrame& frame);
    void OnTranscodeResult(const TranscodeResult& result);

    // ---- transmission lifecycle (m_stateMutex held) ----
    // midStream: the first frame we saw of this stream was not its start.
    bool TryBeginTransmissionLocked(Source source, const std::string& callsign, bool midStream = false);
    bool LoopGuardBlocksLocked(Source source, const std::string& callsign, bool midStream);
    void StartOutputsLocked(const std::string& lookedUpCallsign);
    void SubmitJobLocked(AudioFormat format, ByteBuffer bits, bool end);
    void SubmitSilenceEndLocked();
    void MarkSourceEndedLocked();
    void ReleaseSourceLocked();
    void CheckWatchdogLocked();

    // ---- destination side ----
    void SendDStarHeader(const std::string& lookedUpCallsign);
    void SendYsfHeader();
    void FlushYsfAccumulatorLocked(bool endOfTransmission);
    void FlushM17AccumulatorLocked(bool endOfTransmission);
    void ResolvePendingStart();
    void PumpDStarOutboundQueue();
    void PumpYsfOutboundQueue();
    void PumpM17OutboundQueue();

    static DStar::Callsign8 BuildRepeaterCallsign(const std::string& callsign, char suffix);
    bool IsLinkUp(Link link) const;
    BridgeState TxStateFor(Source source) const;

    std::unique_ptr<DStar::IDStarReflectorClient> m_dstarClient;
    Ysf::YsfClient m_ysfClient;
    M17::M17Client m_m17Client;
    DongleSet& m_dongles;
    DongleWorker m_dongleWorker;

    std::string m_ourCallsign;
    char m_module = ' '; // D-Star module
    bool m_enabled[kLinkCount] = {false, false, false};

    mutable std::mutex m_stateMutex;
    BridgeState m_state = BridgeState::Idle;

    // ---- the transmission being relayed (guarded by m_stateMutex) ----
    Source m_source = Source::None;
    bool m_sourceEnded = false;        // the source has stopped sending
    uint32_t m_destMask = 0;           // links receiving this transmission
    uint32_t m_pendingEndMask = 0;     // links whose end-of-transmission result hasn't been processed yet
    bool m_firstJob = true;            // next submitted job is the first of the transmission
    std::string m_callerRaw;           // source name as received ("K5WH", "3214094", ...)
    std::string m_callerCall;          // best callsign to show: RadioID lookup of a DMR ID, else the raw name
    std::chrono::steady_clock::time_point m_lastSourceRx;
    std::chrono::steady_clock::time_point m_sourceEndedAt;
    int m_sourceFrameCount = 0;
    uint16_t m_m17SourceStreamId = 0;  // stream id of the M17 transmission being received
    bool m_m17TypeWarned = false;
    std::chrono::steady_clock::time_point m_txStartedAt;

    // ---- loop guard: the last relay that finished ----
    bool m_haveLastTx = false;
    Source m_lastSource = Source::None;
    std::string m_lastCallerRaw;
    std::string m_lastCallerCall;
    std::chrono::steady_clock::time_point m_lastReleaseAt;
    bool m_loopGuardLogged = false;

    // ---- D-Star destination ----
    int m_dstarTxSeq = 0;
    RingBuffer<DStar::VoiceFrame> m_dstarOutQueue{200};
    std::chrono::steady_clock::time_point m_lastDStarSendTime;
    std::atomic<long long> m_lastDStarTxMs{-100000}; // steady-clock ms of the last D-Star frame we sent
    int m_dstarTxLogCount = 0;

    // ---- YSF destination ----
    std::array<Ysf::VoiceSegment, Ysf::kVoiceSegmentsPerFrame> m_ysfAccum{};
    int m_ysfAccumCount = 0;
    int m_ysfFrameNumber = 0;
    struct YsfOutboundFrame {
        Ysf::Frame frame;
        std::string sourceCallsign;
        bool endOfTransmission = false;
    };
    RingBuffer<YsfOutboundFrame> m_ysfOutQueue{6000};
    std::chrono::steady_clock::time_point m_lastYsfSendTime;

    // ---- M17 destination ----
    std::array<std::array<uint8_t, 8>, 2> m_m17Accum{};
    int m_m17AccumCount = 0;
    uint16_t m_m17TxStreamId = 0;
    uint16_t m_m17TxFrameNumber = 0;
    struct M17OutboundFrame {
        std::array<uint8_t, M17::kPayloadBytes> payload{};
        uint16_t streamId = 0;
        uint16_t frameNumber = 0;
        bool last = false;
        std::string sourceCallsign;
    };
    RingBuffer<M17OutboundFrame> m_m17OutQueue{3000};
    std::chrono::steady_clock::time_point m_lastM17SendTime;
    int m_m17TxLogCount = 0;

    // ---- who is talking: DMR-ID -> callsign lookup (RadioID.net) ----
    // A DMR-ID source ("3214094") is looked up so the other networks can show
    // its callsign. While that is in flight (~0.2 s, 1.5 s worst case) every
    // output is held back - headers and voice both - so a header always goes
    // out ahead of its audio.
    DmrIdLookup m_dmrIds;
    std::atomic<bool> m_startPending{false};
    std::mutex m_lookupMutex;
    std::future<std::string> m_lookupFuture;
};

} // namespace Bridge
