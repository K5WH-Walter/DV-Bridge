#include "BridgeEngine.h"

#include <algorithm>
#include <cctype>

#include "../Common/Logger.h"
#include "../Dongle/Ambe3000Protocol.h"
#include "../DStar/DStarFrame.h"
#include "../Ysf/YsfFrame.h"

namespace Bridge {

using namespace std::chrono;

namespace {

// Which YSF voice format we TRANSMIT. V/D Mode 2 ("VW", DT=2) is what real
// radios, hotspots and clients (QSOone, DroidStar...) actually send, and the
// Mode 2 packing has been verified against real traffic and real speech;
// Mode 1 ("DN") was never reproduced by any receiver in testing (callsign
// shown, no audio). Received traffic is still accepted in either mode.
constexpr uint8_t kYsfTransmitDataType = Ysf::DataType::VdMode2;

// A source that goes quiet without an end marker (lost packet) is closed after this.
constexpr auto kSourceSilenceTimeout = seconds(3);
// Safety net: the outputs of an ended transmission should drain well within this.
constexpr auto kDrainTimeout = seconds(8);

// Loop protection. If two of the networks are also joined elsewhere (e.g. a
// reflector interlink), what we relay to one comes straight back on another.
// While we are relaying, such an echo is dropped as talk-over; the guard below
// stops its tail from starting a fresh relay once we are free again.
//  - for this long after a relay ends, a transmission from the same caller
//    arriving on a DIFFERENT network is treated as an echo, and so is any
//    stream we join mid-way (the rest of something already dropped);
//  - a single relay may not run longer than kMaxTransmission (a loop that
//    feeds itself would otherwise never end).
constexpr auto kLoopHold = seconds(4);
constexpr auto kMaxTransmission = std::chrono::minutes(5);

// D-Star callsigns may only hold A-Z, 0-9 and '/'. M17 (and YSF) stations often
// carry an SSID or module tag after a '-' or space ("K5WH-7", "K5WH B"); sent
// as-is, strict D-Star gateways drop the stream. Split it: the base call goes in
// MY, the tag (letters/digits only, 4 chars max) in the MY suffix field.
void SplitForDStar(const std::string& caller, std::string& base, std::string& tag) {
    base.clear();
    tag.clear();
    size_t i = 0;
    while (i < caller.size() && (caller[i] == ' ' || caller[i] == '-')) ++i; // leading junk
    for (; i < caller.size(); ++i) {
        char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(caller[i])));
        if (ch == '-' || ch == ' ') break;
        if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '/') base.push_back(ch);
    }
    for (; i < caller.size() && tag.size() < 4; ++i) {
        char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(caller[i])));
        if (std::isalnum(static_cast<unsigned char>(ch))) tag.push_back(ch);
    }
}

// "K5WH", "k5wh-b", "K5WH /P" -> "K5WH": the base callsign, for comparing callers.
std::string BaseCall(const std::string& s) {
    std::string out;
    for (char ch : s) {
        if (ch == ' ' || ch == '/' || ch == '-') {
            if (!out.empty()) break;
            continue;
        }
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }
    return out;
}

bool HasLetter(const std::string& s) {
    for (char ch : s) {
        if (std::isalpha(static_cast<unsigned char>(ch))) return true;
    }
    return false;
}

std::wstring Wide(const std::string& s) {
    std::wstring w;
    w.reserve(s.size());
    for (char c : s) w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    return w;
}

const char* LinkName(Link link) {
    switch (link) {
        case Link::DStar: return "D-Star";
        case Link::Ysf: return "YSF";
        case Link::M17: return "M17";
    }
    return "?";
}

} // namespace

BridgeEngine::BridgeEngine(std::unique_ptr<DStar::IDStarReflectorClient> dstarClient, DongleSet& dongles)
    : m_dstarClient(std::move(dstarClient)), m_dongles(dongles), m_dongleWorker(dongles) {}

DStar::Callsign8 BridgeEngine::BuildRepeaterCallsign(const std::string& callsign, char suffix) {
    DStar::Callsign8 result;
    result.fill(' ');
    size_t n = std::min(callsign.size(), size_t(7));
    std::copy(callsign.begin(), callsign.begin() + n, result.begin());
    result[7] = suffix;
    return result;
}

Link BridgeEngine::LinkOf(Source source) {
    switch (source) {
        case Source::DStar: return Link::DStar;
        case Source::Ysf: return Link::Ysf;
        case Source::M17: return Link::M17;
        case Source::None: break;
    }
    return Link::DStar;
}

BridgeState BridgeEngine::TxStateFor(Source source) const {
    switch (source) {
        case Source::DStar: return BridgeState::TxFromDStar;
        case Source::Ysf: return BridgeState::TxFromYsf;
        case Source::M17: return BridgeState::TxFromM17;
        case Source::None: break;
    }
    return BridgeState::BridgeActive;
}

bool BridgeEngine::IsLinkUp(Link link) const {
    switch (link) {
        case Link::DStar: return m_enabled[0] && m_dstarClient && m_dstarClient->IsLinked();
        case Link::Ysf: return m_enabled[1] && m_ysfClient.IsLinked();
        case Link::M17: return m_enabled[2] && m_m17Client.IsLinked();
    }
    return false;
}

// ---------------------------------------------------------------------------
// connect / disconnect / tick
// ---------------------------------------------------------------------------

bool BridgeEngine::Connect(const BridgeSettings& settings) {
    m_ourCallsign = settings.callsign;
    m_module = settings.dstarModule;
    m_enabled[0] = settings.dstarEnabled;
    m_enabled[1] = settings.ysfEnabled;
    m_enabled[2] = settings.m17Enabled;

    int enabledCount = int(m_enabled[0]) + int(m_enabled[1]) + int(m_enabled[2]);
    if (enabledCount < 2) {
        Logger::Instance().Error(L"BridgeEngine: enable at least two networks - there is nothing to bridge with one.");
        return false;
    }

    m_dongleWorker.SetResultCallback([this](const TranscodeResult& r) { OnTranscodeResult(r); });
    m_dongleWorker.Start();

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_source = Source::None;
        m_haveLastTx = false;
        m_loopGuardLogged = false;
        m_state = BridgeState::Idle;
    }

    if (m_enabled[0]) {
        m_dstarClient->SetHeaderCallback([this](const DStar::Header& h) { OnDStarHeader(h); });
        m_dstarClient->SetVoiceFrameCallback([this](const DStar::VoiceFrame& f) { OnDStarVoiceFrame(f); });
        if (!m_dstarClient->Connect(settings.dstarHost, settings.callsign, settings.dstarModule)) {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_state = BridgeState::Error;
            return false;
        }
    }
    if (m_enabled[1]) {
        m_ysfClient.SetFrameCallback(
            [this](const Ysf::Frame& f, const std::string& src, bool end) { OnYsfFrame(f, src, end); });
        if (!m_ysfClient.Connect(settings.ysfHost, settings.callsign)) {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_state = BridgeState::Error;
            return false;
        }
    }
    if (m_enabled[2]) {
        m_m17Client.SetStreamCallback([this](const M17::StreamFrame& f) { OnM17Stream(f); });
        if (!m_m17Client.Connect(settings.m17Host, settings.m17Port, settings.callsign, settings.m17Module)) {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_state = BridgeState::Error;
            return false;
        }
    }
    return true;
}

void BridgeEngine::Disconnect() {
    if (m_enabled[0] && m_dstarClient) m_dstarClient->Disconnect();
    if (m_enabled[1]) m_ysfClient.Disconnect();
    if (m_enabled[2]) m_m17Client.Disconnect();
    m_dongleWorker.Stop();
    m_startPending = false;
    std::lock_guard<std::mutex> lock(m_stateMutex);
    m_source = Source::None;
    m_state = BridgeState::Idle;
}

void BridgeEngine::Tick() {
    if (m_enabled[0] && m_dstarClient) m_dstarClient->Tick();
    if (m_enabled[1]) m_ysfClient.Tick();
    if (m_enabled[2]) m_m17Client.Tick();
    ResolvePendingStart();
    PumpDStarOutboundQueue();
    PumpYsfOutboundQueue();
    PumpM17OutboundQueue();

    std::lock_guard<std::mutex> lock(m_stateMutex);
    CheckWatchdogLocked();
    if (m_source != Source::None) {
        m_state = TxStateFor(m_source);
        return; // an active transmission's state is authoritative
    }

    BridgeState state = BridgeState::BridgeActive;
    if (m_enabled[0] && !IsLinkUp(Link::DStar)) state = BridgeState::DStarLinking;
    else if (m_enabled[1] && !IsLinkUp(Link::Ysf)) state = BridgeState::YsfLinking;
    else if (m_enabled[2] && !IsLinkUp(Link::M17)) state = BridgeState::M17Linking;
    m_state = state;
}

BridgeState BridgeEngine::GetState() const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    return m_state;
}

// ---------------------------------------------------------------------------
// transmission lifecycle
// ---------------------------------------------------------------------------

bool BridgeEngine::LoopGuardBlocksLocked(Source source, const std::string& callsign, bool midStream) {
    if (!m_haveLastTx) return false;
    auto now = steady_clock::now();
    if (now - m_lastReleaseAt > kLoopHold) return false;

    if (midStream) {
        // The rest of a stream we already declined (or never saw the start of).
        // Keep the window open for as long as it keeps arriving.
        m_lastReleaseAt = now;
        if (!m_loopGuardLogged) {
            m_loopGuardLogged = true;
            Logger::Instance().Warning(std::wstring(L"Loop guard: ignoring the tail of a ") +
                                       Wide(LinkName(LinkOf(source))) + L" stream that began while we were relaying");
        }
        return true;
    }
    if (source != m_lastSource) {
        std::string who = BaseCall(callsign);
        if (!who.empty() && (who == BaseCall(m_lastCallerRaw) || who == BaseCall(m_lastCallerCall))) {
            m_lastReleaseAt = now;
            Logger::Instance().Warning(L"Loop guard: " + Wide(callsign) + L" just came back on " +
                                       Wide(LinkName(LinkOf(source))) + L" right after we relayed it from " +
                                       Wide(LinkName(LinkOf(m_lastSource))) +
                                       L" - an echo through another link? Not relaying it again.");
            return true;
        }
    }
    return false;
}

bool BridgeEngine::TryBeginTransmissionLocked(Source source, const std::string& callsign, bool midStream) {
    if (m_source != Source::None) {
        return false; // callers have already handled "same source again" / talk-over reporting
    }
    if (LoopGuardBlocksLocked(source, callsign, midStream)) {
        return false;
    }

    uint32_t mask = 0;
    for (Link link : {Link::DStar, Link::Ysf, Link::M17}) {
        if (link != LinkOf(source) && IsLinkUp(link)) mask |= LinkBit(link);
    }
    if (mask == 0) {
        Logger::Instance().Info(std::wstring(L"Ignoring a ") + Wide(LinkName(LinkOf(source))) +
                                 L" transmission: none of the other enabled links is up.");
        return false;
    }

    m_source = source;
    m_sourceEnded = false;
    m_destMask = mask;
    m_pendingEndMask = mask;
    m_firstJob = true;
    m_callerRaw = callsign;
    m_callerCall = callsign;
    m_lastSourceRx = steady_clock::now();
    m_txStartedAt = m_lastSourceRx;
    m_sourceFrameCount = 0;
    m_m17TypeWarned = false;
    m_state = TxStateFor(source);

    // Reset every destination's output state now: the vocoder results start
    // arriving before the headers below are sent (see m_startPending).
    m_dstarTxSeq = 0;
    m_dstarTxLogCount = 0;
    m_ysfAccumCount = 0;
    m_ysfAccum = {};
    m_ysfFrameNumber = 0;
    m_m17AccumCount = 0;
    m_m17TxFrameNumber = 0;
    m_m17TxLogCount = 0;
    uint16_t sid = static_cast<uint16_t>(
        (static_cast<unsigned long long>(steady_clock::now().time_since_epoch().count()) * 2654435761ull) >> 11);
    m_m17TxStreamId = sid ? sid : 1;

    std::string looked;
    if (DmrIdLookup::LooksLikeDmrId(m_callerRaw) && !m_dmrIds.TryGetCached(m_callerRaw, looked)) {
        // Not known yet: hold the headers (and the voice behind them) until the lookup finishes.
        std::lock_guard<std::mutex> lookupLock(m_lookupMutex);
        std::string id = m_callerRaw;
        m_startPending = true;
        m_lookupFuture = std::async(std::launch::async, [this, id] { return m_dmrIds.Fetch(id); });
    } else {
        StartOutputsLocked(looked);
    }
    return true;
}

void BridgeEngine::StartOutputsLocked(const std::string& lookedUpCallsign) {
    if (!lookedUpCallsign.empty()) m_callerCall = lookedUpCallsign;
    if (m_destMask & LinkBit(Link::DStar)) SendDStarHeader(lookedUpCallsign);
    if (m_destMask & LinkBit(Link::Ysf)) SendYsfHeader();
    // M17 needs no header: every stream packet carries the full link setup data.
}

void BridgeEngine::ResolvePendingStart() {
    if (!m_startPending) return;
    std::string looked;
    {
        std::lock_guard<std::mutex> lookupLock(m_lookupMutex);
        if (!m_lookupFuture.valid() ||
            m_lookupFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return; // still looking up (the lookup itself gives up after ~1.5 s)
        }
        looked = m_lookupFuture.get();
    }
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (m_source != Source::None) StartOutputsLocked(looked);
    }
    m_startPending = false;
}

void BridgeEngine::SubmitJobLocked(AudioFormat format, ByteBuffer bits, bool end) {
    TranscodeJob job;
    job.sourceFormat = format;
    job.destMask = m_destMask;
    job.sourceBits = std::move(bits);
    job.endOfTransmission = end;
    job.newStream = m_firstJob;
    m_firstJob = false;
    m_dongleWorker.Submit(std::move(job));
}

void BridgeEngine::SubmitSilenceEndLocked() {
    TranscodeJob job;
    job.destMask = m_destMask;
    job.silence = true;
    job.endOfTransmission = true;
    job.newStream = m_firstJob;
    m_firstJob = false;
    m_dongleWorker.Submit(std::move(job));
}

void BridgeEngine::MarkSourceEndedLocked() {
    m_sourceEnded = true;
    m_sourceEndedAt = steady_clock::now();
}

void BridgeEngine::ReleaseSourceLocked() {
    m_lastSource = m_source;
    m_lastCallerRaw = m_callerRaw;
    m_lastCallerCall = m_callerCall;
    m_lastReleaseAt = steady_clock::now();
    m_haveLastTx = true;
    m_loopGuardLogged = false;
    m_source = Source::None;
    m_sourceEnded = false;
    m_destMask = 0;
    m_pendingEndMask = 0;
    m_state = BridgeState::BridgeActive;
}

void BridgeEngine::CheckWatchdogLocked() {
    if (m_source == Source::None) return;
    auto now = steady_clock::now();

    if (!m_sourceEnded) {
        if (!m_startPending && now - m_lastSourceRx > kSourceSilenceTimeout) {
            Logger::Instance().Warning(L"BridgeEngine: the source stopped without an end marker - closing the transmission");
            SubmitSilenceEndLocked();
            MarkSourceEndedLocked();
        } else if (!m_startPending && now - m_txStartedAt > kMaxTransmission) {
            Logger::Instance().Warning(L"Loop guard: a single transmission has run for over 5 minutes - cutting it off "
                                       L"(a loop through another link, or a stuck transmitter?)");
            SubmitSilenceEndLocked();
            MarkSourceEndedLocked();
        }
        return;
    }

    // Source finished: free the bridge once every destination has delivered its
    // closing frame AND its send queue has drained (so a new transmission can't
    // reset counters under frames that are still waiting to go out).
    bool drained = m_dstarOutQueue.Size() == 0 && m_ysfOutQueue.Size() == 0 && m_m17OutQueue.Size() == 0;
    if (m_pendingEndMask == 0 && drained && !m_startPending) {
        ReleaseSourceLocked();
    } else if (now - m_sourceEndedAt > kDrainTimeout) {
        Logger::Instance().Warning(L"BridgeEngine: a transmission did not finish draining - forcing the bridge free");
        ReleaseSourceLocked();
    }
}

// ---------------------------------------------------------------------------
// D-Star source
// ---------------------------------------------------------------------------

void BridgeEngine::OnDStarHeader(const DStar::Header& header) {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if (m_source == Source::DStar) {
        return; // D-Star retransmits its header as a resync aid; ignore mid-transmission repeats
    }
    if (m_source != Source::None) {
        Logger::Instance().Warning(L"BridgeEngine: D-Star side keyed up while another network is being relayed - dropping (talk-over)");
        return;
    }

    {
        // Validates ComputeHeaderCrc() against a real, known-good header from a
        // real hotspot, and records what a real header's fields look like.
        uint16_t computed = DStar::ComputeHeaderCrc(header);
        wchar_t crcText[96];
        swprintf_s(crcText, L"D-Star RX header CRC: stored=%04X computed=%04X (%s)", header.crc, computed,
                   header.crc == computed ? L"match" : L"MISMATCH");
        auto field = [](const char* p, size_t n) {
            std::wstring s;
            for (size_t i = 0; i < n; ++i) s.push_back(p[i] >= 32 && p[i] < 127 ? static_cast<wchar_t>(p[i]) : L'?');
            return s;
        };
        Logger::Instance().Info(crcText);
        wchar_t flagText[48];
        swprintf_s(flagText, L" flags=%02X %02X %02X", header.flag1, header.flag2, header.flag3);
        Logger::Instance().Info(L"D-Star RX header fields: RPT1='" + field(header.rpt1.data(), 8) + L"' RPT2='" +
                                 field(header.rpt2.data(), 8) + L"' UR='" + field(header.urCall.data(), 8) +
                                 L"' MY='" + field(header.myCall1.data(), 8) + L"/" +
                                 field(header.myCall2.data(), 4) + L"'" + flagText);
    }

    std::string callsign = DStar::TrimCallsign(header.myCall1.data(), header.myCall1.size());
    if (TryBeginTransmissionLocked(Source::DStar, callsign)) {
        Logger::Instance().Info(L"D-Star RX header: MY=" + Wide(callsign) + L" - starting D-Star relay");
    }
}

void BridgeEngine::OnDStarVoiceFrame(const DStar::VoiceFrame& frame) {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if (m_source != Source::DStar || m_sourceEnded) {
        if (m_source == Source::None) {
            // Stragglers right after our own D-Star transmission (the reflector
            // echoing the tail of it back) are expected - don't warn about them.
            long long nowMs = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
            const bool inLoopHold = m_haveLastTx && steady_clock::now() - m_lastReleaseAt <= kLoopHold;
            if (nowMs - m_lastDStarTxMs.load() >= 3000 && !inLoopHold) {
                Logger::Instance().Warning(L"D-Star RX voice frame with no active header - ignoring (is the radio "
                                            L"really keying up on this module/reflector?)");
            }
        }
        return;
    }

    m_lastSourceRx = steady_clock::now();
    ++m_sourceFrameCount;
    if (m_sourceFrameCount % 25 == 0 || frame.endOfTransmission) {
        Logger::Instance().Info(L"D-Star RX voice frame #" + std::to_wstring(m_sourceFrameCount) +
                                 (frame.endOfTransmission ? L" (end)" : L""));
    }

    SubmitJobLocked(AudioFormat::DStar, ByteBuffer(frame.ambe.begin(), frame.ambe.end()), frame.endOfTransmission);
    if (frame.endOfTransmission) MarkSourceEndedLocked();
}

// ---------------------------------------------------------------------------
// YSF source
// ---------------------------------------------------------------------------

void BridgeEngine::OnYsfFrame(const Ysf::Frame& frame, const std::string& sourceCallsign, bool endOfTransmission) {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    uint8_t fi = frame.fich.GetFI();

    if (m_source != Source::Ysf) {
        if (m_source != Source::None) {
            if (fi == Ysf::FrameInfo::Header) {
                Logger::Instance().Warning(L"BridgeEngine: YSF side keyed up while another network is being relayed - dropping (talk-over)");
            }
            return;
        }
        if (fi == Ysf::FrameInfo::Terminator) {
            return; // stray terminator with nothing active
        }
        if (!TryBeginTransmissionLocked(Source::Ysf, sourceCallsign, fi != Ysf::FrameInfo::Header)) {
            return;
        }
        Logger::Instance().Info(L"YSF RX: src=" + Wide(sourceCallsign) + L" FI=" + std::to_wstring(fi) +
                                 L" - starting YSF relay");
    }
    if (m_sourceEnded) {
        return; // frames after the end marker (e.g. the terminator following an end-flagged frame)
    }
    m_lastSourceRx = steady_clock::now();

    if (fi == Ysf::FrameInfo::Communications) {
        ++m_sourceFrameCount;
        if (m_sourceFrameCount % 5 == 0 || endOfTransmission) {
            Logger::Instance().Info(L"YSF RX Communications frame #" + std::to_wstring(m_sourceFrameCount) +
                                     (endOfTransmission ? L" (end)" : L""));
        }
        bool isVdMode2 = (frame.fich.GetDT() == Ysf::DataType::VdMode2);
        if (!isVdMode2 && !m_dongles.SupportsProfile(VocoderProfile::YsfVdMode1)) {
            // Mode 1 (DN) station but the Mode 1 vocoder is switched off.
            if (m_sourceFrameCount == 1) {
                Logger::Instance().Warning(
                    L"YSF RX is V/D Mode 1 (DT=0) but the Mode 1 vocoder is disabled - audio dropped. "
                    L"Tick \"YSF Mode 1 vocoder\" and reconnect to enable it.");
            }
            if (endOfTransmission) {
                SubmitSilenceEndLocked();
                MarkSourceEndedLocked();
            }
            return;
        }
        for (int i = 0; i < Ysf::kVoiceSegmentsPerFrame; ++i) {
            bool isLast = (i == Ysf::kVoiceSegmentsPerFrame - 1);
            if (isVdMode2) {
                SubmitJobLocked(AudioFormat::YsfVdMode2, ByteBuffer(frame.voice[i].begin(), frame.voice[i].begin() + 7),
                                isLast && endOfTransmission);
            } else {
                SubmitJobLocked(AudioFormat::YsfVdMode1, ByteBuffer(frame.voice[i].begin(), frame.voice[i].end()),
                                isLast && endOfTransmission);
            }
        }
        if (endOfTransmission) MarkSourceEndedLocked();
    } else if (fi == Ysf::FrameInfo::Terminator) {
        // Terminator frames carry no real voice - close the transmission with a
        // silent end-flagged frame so the far ends close out even if no
        // Communications frame was itself flagged as the last one.
        SubmitSilenceEndLocked();
        MarkSourceEndedLocked();
    }
}

// ---------------------------------------------------------------------------
// M17 source
// ---------------------------------------------------------------------------

void BridgeEngine::OnM17Stream(const M17::StreamFrame& frame) {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    // Plain, unencrypted 3200 bit/s voice only (CAN and the META type don't matter).
    const bool supported = (frame.type & 0x081F) == (M17::kTypeVoiceStream & 0x081F);

    if (m_source != Source::M17) {
        if (m_source != Source::None) {
            if (frame.frameNumber == 0) {
                Logger::Instance().Warning(L"BridgeEngine: M17 side keyed up while another network is being relayed - dropping (talk-over)");
            }
            return;
        }
        if (!supported) {
            Logger::Instance().Warning(L"M17 stream is not plain Codec 2 3200 voice (encrypted, signed, or voice+data) - not relayed");
            return;
        }
        std::string src = M17::DecodeAddress(frame.src);
        while (!src.empty() && src.back() == ' ') src.pop_back();
        if (!TryBeginTransmissionLocked(Source::M17, src, frame.frameNumber != 0)) {
            return;
        }
        m_m17SourceStreamId = frame.streamId;
        wchar_t id[16];
        swprintf_s(id, L"0x%04X", frame.streamId);
        Logger::Instance().Info(L"M17 RX: src=" + Wide(src) + L" dst=" + Wide(M17::DecodeAddress(frame.dst)) +
                                 L" stream " + id + L" - starting M17 relay");
    } else if (frame.streamId != m_m17SourceStreamId) {
        return; // some other stream on the module while we relay this one
    }
    if (m_sourceEnded || !supported) {
        return;
    }

    m_lastSourceRx = steady_clock::now();
    ++m_sourceFrameCount;
    if (m_sourceFrameCount % 25 == 0 || frame.lastFrame) {
        Logger::Instance().Info(L"M17 RX frame #" + std::to_wstring(m_sourceFrameCount) + (frame.lastFrame ? L" (end)" : L""));
    }

    // One M17 packet = two 20 ms Codec 2 frames.
    SubmitJobLocked(AudioFormat::M17, ByteBuffer(frame.payload.begin(), frame.payload.begin() + 8), false);
    SubmitJobLocked(AudioFormat::M17, ByteBuffer(frame.payload.begin() + 8, frame.payload.end()), frame.lastFrame);
    if (frame.lastFrame) MarkSourceEndedLocked();
}

// ---------------------------------------------------------------------------
// destinations
// ---------------------------------------------------------------------------

void BridgeEngine::SendDStarHeader(const std::string& lookedUpCallsign) {
    DStar::Header header;
    // For a header addressed to a reflector, RPT2 is the DESTINATION and its
    // last character is the module the reflector routes the stream to (XLX/
    // DExtra read the target module from there); RPT1 is the originating
    // gateway ("G"). Real headers forwarded by the reflector look like
    // RPT1='XRFSAT G' RPT2='XRFSAT C'.
    header.rpt1 = BuildRepeaterCallsign(m_ourCallsign, 'G');
    header.rpt2 = BuildRepeaterCallsign(m_ourCallsign, m_module);
    // A source with no letters at all is a raw DMR ID (a DMR->YSF bridge that
    // couldn't resolve it to a callsign). A number-only MY is not a valid
    // D-Star callsign and reflectors/gateways may silently drop the stream, so
    // carry it as "<our callsign> / <last 4 digits>" instead.
    if (!lookedUpCallsign.empty()) {
        // DMR ID resolved to a callsign: show it, tagged "DMR" in the suffix.
        header.myCall1 = DStar::PadCallsign8(lookedUpCallsign);
        header.myCall2 = DStar::PadCallsign4("DMR");
    } else if (!HasLetter(m_callerRaw) && !m_callerRaw.empty()) {
        std::string tail = m_callerRaw.size() > 4 ? m_callerRaw.substr(m_callerRaw.size() - 4) : m_callerRaw;
        header.myCall1 = DStar::PadCallsign8(m_ourCallsign);
        header.myCall2 = DStar::PadCallsign4(tail);
    } else {
        std::string base, tag;
        SplitForDStar(m_callerRaw, base, tag);
        if (base.empty()) base = m_ourCallsign; // nothing usable in the source name
        header.myCall1 = DStar::PadCallsign8(base);
        header.myCall2 = DStar::PadCallsign4(tag);
    }
    auto text = [](const auto& chars) {
        std::wstring w;
        for (char c : chars) w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
        return w;
    };
    Logger::Instance().Info(L"D-Star TX header: from source '" + Wide(m_callerRaw) + L"', MY='" +
                             text(header.myCall1) + L"/" + text(header.myCall2) + L"' RPT2 module=" +
                             std::wstring(1, m_module));
    header.urCall = DStar::PadCallsign8("CQCQCQ");
    m_dstarClient->SendHeader(header);
}

void BridgeEngine::SendYsfHeader() {
    Ysf::Frame ysfHeader;
    ysfHeader.fich.SetFI(Ysf::FrameInfo::Header);
    ysfHeader.fich.SetDT(kYsfTransmitDataType);
    ysfHeader.fich.SetFN(0);
    ysfHeader.fich.SetFT(6);
    m_ysfClient.SendFrame(ysfHeader, m_callerCall, "ALL", false);
}

void BridgeEngine::OnTranscodeResult(const TranscodeResult& result) {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    if (m_source == Source::None || !(m_destMask & LinkBit(result.dest))) {
        return; // a late result for a transmission that was already closed
    }

    switch (result.dest) {
        case Link::DStar: {
            DStar::VoiceFrame frame;
            if (result.destBits.size() >= 9) {
                std::copy(result.destBits.begin(), result.destBits.begin() + 9, frame.ambe.begin());
            }
            // Slow data: the sync pattern is added by the DExtra client on frame 0.
            std::copy(std::begin(DStar::kNullSlowData), std::end(DStar::kNullSlowData), frame.slowData.begin());
            frame.sequence = m_dstarTxSeq % DStar::kFramesPerHeaderCycle;
            frame.endOfTransmission = result.endOfTransmission;
            m_dstarOutQueue.Push(frame);
            ++m_dstarTxSeq;
            break;
        }
        case Link::Ysf: {
            // Mode 2 results are 7 bytes (49 bits), Mode 1 are 9 (72 bits); the
            // accumulator slot is 9 bytes and was zeroed after the last flush.
            if (m_ysfAccumCount < Ysf::kVoiceSegmentsPerFrame && result.destBits.size() >= 7) {
                size_t n = std::min<size_t>(result.destBits.size(), m_ysfAccum[m_ysfAccumCount].size());
                std::copy(result.destBits.begin(), result.destBits.begin() + n, m_ysfAccum[m_ysfAccumCount].begin());
                ++m_ysfAccumCount;
            }
            if (m_ysfAccumCount == Ysf::kVoiceSegmentsPerFrame || result.endOfTransmission) {
                FlushYsfAccumulatorLocked(result.endOfTransmission);
            }
            break;
        }
        case Link::M17: {
            if (m_m17AccumCount < 2 && result.destBits.size() >= 8) {
                std::copy(result.destBits.begin(), result.destBits.begin() + 8, m_m17Accum[m_m17AccumCount].begin());
                ++m_m17AccumCount;
            }
            if (m_m17AccumCount == 2 || result.endOfTransmission) {
                FlushM17AccumulatorLocked(result.endOfTransmission);
            }
            break;
        }
    }

    if (result.endOfTransmission) {
        m_pendingEndMask &= ~LinkBit(result.dest);
    }
}

void BridgeEngine::FlushYsfAccumulatorLocked(bool endOfTransmission) {
    Ysf::Frame ysfFrame;
    ysfFrame.fich.SetFI(endOfTransmission ? Ysf::FrameInfo::Terminator : Ysf::FrameInfo::Communications);
    ysfFrame.fich.SetDT(kYsfTransmitDataType);
    ysfFrame.fich.SetFN(m_ysfFrameNumber % 7);
    ysfFrame.fich.SetFT(6);

    for (int i = m_ysfAccumCount; i < Ysf::kVoiceSegmentsPerFrame; ++i) {
        m_ysfAccum[i].fill(0);
    }
    ysfFrame.voice = m_ysfAccum;

    // Each frame is streamed as soon as it is ready rather than buffering the
    // whole transmission: store-and-forward was tried and reverted (it makes a
    // multi-second gap between the header and the first voice frame, and a real
    // MMDVM hotspot then showed the callsign but played no audio).
    m_ysfOutQueue.Push(YsfOutboundFrame{ysfFrame, std::string(), endOfTransmission});

    m_ysfAccumCount = 0;
    m_ysfAccum = {};
    ++m_ysfFrameNumber;
    if (endOfTransmission) {
        m_ysfFrameNumber = 0;
    }
}

void BridgeEngine::FlushM17AccumulatorLocked(bool endOfTransmission) {
    static const uint8_t kQuiet[8] = {0x01, 0x00, 0x09, 0x43, 0x9C, 0xE4, 0x21, 0x08};
    M17OutboundFrame out;
    for (int half = 0; half < 2; ++half) {
        const uint8_t* src = half < m_m17AccumCount ? m_m17Accum[half].data() : kQuiet;
        std::copy(src, src + 8, out.payload.begin() + half * 8);
    }
    out.streamId = m_m17TxStreamId;
    out.frameNumber = m_m17TxFrameNumber++ & 0x7FFF;
    out.last = endOfTransmission;
    m_m17OutQueue.Push(out);
    m_m17AccumCount = 0;
}

// ---------------------------------------------------------------------------
// paced senders
// ---------------------------------------------------------------------------
//
// m_last*SendTime is the *scheduled* time of the previous frame, not the time
// Tick() happened to run it. The tick thread sleeps ~10 ms, which Windows rounds
// up to ~15.6 ms, so "now - lastSend >= 20 ms" fired only every ~31 ms and
// stretched a D-Star stream to ~65% speed. Advancing by the exact period keeps
// the long-run rate correct and lets a late tick send a couple of frames to
// catch up; after an idle gap we resync to now.

void BridgeEngine::PumpDStarOutboundQueue() {
    if (m_startPending) {
        return; // headers not sent yet (DMR-ID lookup in flight): voice must follow them
    }
    const auto period = milliseconds(20);
    auto now = steady_clock::now();
    for (int sent = 0; sent < 3; ++sent) {
        if (now - m_lastDStarSendTime < period) {
            return;
        }
        auto frameOpt = m_dstarOutQueue.Pop(milliseconds(0));
        if (!frameOpt.has_value()) {
            return;
        }
        if (now - m_lastDStarSendTime > period * 3) {
            m_lastDStarSendTime = now; // idle gap (new transmission): resync
        } else {
            m_lastDStarSendTime += period;
        }
        if (m_dstarClient) {
            m_dstarClient->SendVoiceFrame(*frameOpt);
            m_lastDStarTxMs = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
            // sequence wraps at 21, so it can't be used to pick every Nth frame.
            if (frameOpt->endOfTransmission) {
                Logger::Instance().Info(L"D-Star TX end after " + std::to_wstring(m_dstarTxLogCount + 1) + L" frames");
                m_dstarTxLogCount = 0;
            } else if (++m_dstarTxLogCount % 50 == 0) {
                Logger::Instance().Info(L"D-Star TX " + std::to_wstring(m_dstarTxLogCount) + L" frames sent");
            }
        }
    }
}

void BridgeEngine::PumpYsfOutboundQueue() {
    if (m_startPending) return;
    const auto period = milliseconds(100);
    auto now = steady_clock::now();
    for (int sent = 0; sent < 2; ++sent) {
        if (now - m_lastYsfSendTime < period) {
            return;
        }
        auto frameOpt = m_ysfOutQueue.Pop(milliseconds(0));
        if (!frameOpt.has_value()) {
            return;
        }
        if (now - m_lastYsfSendTime > period * 3) {
            m_lastYsfSendTime = now;
        } else {
            m_lastYsfSendTime += period;
        }
        m_ysfClient.SendFrame(frameOpt->frame, m_callerCall, "ALL", frameOpt->endOfTransmission);
        Logger::Instance().Info(L"YSF TX frame FN=" + std::to_wstring(frameOpt->frame.fich.GetFN()) +
                                 (frameOpt->endOfTransmission ? L" (terminator)" : L""));
    }
}

void BridgeEngine::PumpM17OutboundQueue() {
    if (m_startPending) return;
    const auto period = milliseconds(40);
    auto now = steady_clock::now();
    for (int sent = 0; sent < 2; ++sent) {
        if (now - m_lastM17SendTime < period) {
            return;
        }
        auto frameOpt = m_m17OutQueue.Pop(milliseconds(0));
        if (!frameOpt.has_value()) {
            return;
        }
        if (now - m_lastM17SendTime > period * 3) {
            m_lastM17SendTime = now;
        } else {
            m_lastM17SendTime += period;
        }
        // A DMR ID that couldn't be resolved has no letters: send "" so the
        // client names the stream after the bridge's own callsign instead.
        std::string src = HasLetter(m_callerCall) ? m_callerCall : std::string();
        m_m17Client.SendVoice(frameOpt->streamId, src, frameOpt->frameNumber, frameOpt->last, frameOpt->payload.data());
        if (frameOpt->last) {
            Logger::Instance().Info(L"M17 TX end after " + std::to_wstring(m_m17TxLogCount + 1) + L" packets");
            m_m17TxLogCount = 0;
        } else if (++m_m17TxLogCount % 25 == 0) {
            Logger::Instance().Info(L"M17 TX " + std::to_wstring(m_m17TxLogCount) + L" packets sent");
        }
    }
}

} // namespace Bridge
