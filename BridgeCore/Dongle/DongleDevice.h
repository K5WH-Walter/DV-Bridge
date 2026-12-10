#pragma once

#include <string>

#include "../Common/SerialPort.h"
#include "../Common/Sockets.h"
#include "../Common/Types.h"
#include "Ambe3000Protocol.h"

namespace Bridge {

// Owns the connection to a single AMBE3000-protocol vocoder and performs
// synchronous decode/encode request-response round trips. Not thread-safe by
// itself; DongleWorker is what makes it safe to share across the bridge's two
// network threads by funneling all calls through one dedicated thread.
//
// Two transports, same wire protocol (raw 0x61-framed AMBE3000 packets):
//   - Serial: a USB dongle on a COM port (ThumbDV/DV3000 - e.g. "COM27").
//   - UDP:    a network AMBE server that relays raw packets to a chip, one
//             packet per datagram (e.g. AMBEServer / the PA7LIM BlueDV
//             AMBEServer 3003, which presents one DVstick-33's AMBE3003 as
//             three independent AMBE3000-style chips on consecutive UDP
//             ports, so each can stay on one rate profile). Written as
//             "host:port" or "udp:host:port", e.g. "192.168.3.27:2460".
class DongleDevice {
public:
    DongleDevice();

    // True if `target` is a UDP endpoint ("host:port" / "udp:host:port"), in
    // which case host and port are filled in; false for a COM port name.
    static bool SplitUdpTarget(const std::wstring& target, std::wstring& host, uint16_t& port);

    // `target` is either a COM port name (baudRate applies) or a UDP endpoint
    // as described above (baudRate is ignored).
    bool Open(const std::wstring& target, uint32_t baudRate = 460800);
    void Close();
    bool IsOpen() const { return m_useUdp ? m_udp.IsOpen() : m_serial.IsOpen(); }

    // Sends a PRODID query and returns the chip's product id string, or an
    // empty string on failure/timeout. Useful as a first hardware sanity
    // check (DongleTestTool's Phase 1 use case).
    std::wstring QueryProductId();

    // Configures the chip's active rate profile. Safe to call every time a
    // caller thinks it might need to switch - internally a no-op (returns
    // true immediately, no serial traffic) if `profile` already matches the
    // last profile successfully set. This matters beyond avoiding wasted
    // ~75ms round trips: repeated real-world testing showed the chip's
    // internal codec state isn't fully reproducible across repeated
    // SetRateProfile calls even for the *same* profile, and re-issuing it
    // needlessly at batch boundaries produced an audible periodic click in
    // live testing - skipping redundant calls avoids that discontinuity.
    bool SetRateProfile(VocoderProfile profile);

    // Feeds one frame of packed AMBE channel bits (as delivered by the source
    // network protocol) through the chip and returns the decoded 20ms PCM
    // frame. Returns an empty vector on failure/timeout.
    PcmSamples Decode(const ByteBuffer& packedAmbeBits, int bitCount);

    // Feeds one 20ms PCM frame through the chip (configured for `profile`)
    // and returns the resulting packed AMBE channel bits for that profile.
    // Returns an empty buffer on failure/timeout.
    ByteBuffer Encode(const PcmSamples& samples);

    // Pipelined equivalents of Decode()/Encode(): every request in the batch
    // is written to the serial port before any response is read, instead of
    // waiting for each individual round trip. The AMBE3000 protocol has no
    // request-ID field, so responses are strictly FIFO - safe to pipeline as
    // long as responses are read back in the same order requests were sent,
    // which is what these do. Measured against a real ThumbDV, a single
    // Decode()/Encode() round trip costs ~75ms even though the chip's own
    // DSP compute is documented as a few ms - that gap is USB/serial
    // round-trip overhead, and pipelining amortizes it across the batch
    // instead of paying it once per frame.
    //
    // Returns one entry per input, in the same order; an entry is empty if
    // that particular request's response failed/timed out (matches the
    // per-item failure tolerance callers already have for Decode()/Encode()).
    // If a write itself fails, the whole batch is aborted (unsafe to keep
    // pipelining once the request stream is in a known-bad state) and every
    // entry comes back empty.
    std::vector<PcmSamples> DecodeBatch(const std::vector<ByteBuffer>& packedAmbeBitsList, int bitCount);
    std::vector<ByteBuffer> EncodeBatch(const std::vector<PcmSamples>& samplesList);

    std::wstring LastError() const { return m_lastError; }

private:
    // Reads from the transport, accumulating into m_readBuffer, until one
    // full AMBE3000 packet has been parsed or timeoutMs elapses overall.
    Ambe3000::ParsedPacket ReadOnePacket(uint32_t timeoutMs);

    // Transport dispatch: serial port or UDP, chosen once in Open().
    bool TransportWrite(const ByteBuffer& data);
    // Returns false only on a hard I/O error; a timeout yields true + empty.
    bool TransportRead(ByteBuffer& out, size_t maxBytes, uint32_t timeoutMs);

    SerialPort m_serial;
    UdpSocket m_udp;
    UdpEndpoint m_udpEndpoint;
    bool m_useUdp = false;
    ByteBuffer m_readBuffer;
    std::wstring m_lastError;
    VocoderProfile m_currentProfile = VocoderProfile::DStar;
    bool m_hasCurrentProfile = false;
};

} // namespace Bridge
