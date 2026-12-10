#pragma once

#include <string>

#include "Types.h"

// Forward-declare instead of pulling in <windows.h> here so consumers of this
// header aren't forced to take the Win32 macro soup too.
using HANDLE = void*;

namespace Bridge {

// Thin RAII wrapper over the Win32 COMM API for talking to the DVSI dongle
// (ThumbDV/DV3000/DVstick-33 all enumerate as a USB-CDC virtual COM port).
class SerialPort {
public:
    SerialPort();
    ~SerialPort();

    SerialPort(const SerialPort&) = delete;
    SerialPort& operator=(const SerialPort&) = delete;

    // portName e.g. L"COM7". Internally opened as L"\\\\.\\COM7" so port
    // numbers above 9 work correctly. useRtsCtsFlowControl is an experimental
    // override for dongles that may require real RTS/CTS handshaking rather
    // than RTS held statically high (see DongleTestTool's DVstick-33
    // troubleshooting).
    bool Open(const std::wstring& portName, uint32_t baudRate = 460800, bool useRtsCtsFlowControl = false);
    void Close();
    bool IsOpen() const { return m_handle != nullptr; }

    // Writes the full buffer; returns false on any I/O error.
    bool Write(const ByteBuffer& data);

    // Reads up to maxBytes, blocking up to timeoutMs for the first byte and
    // returning whatever has arrived (may be less than maxBytes). Returns
    // false only on a hard I/O error; a timeout with zero bytes read returns
    // true with an empty buffer.
    bool Read(ByteBuffer& outData, size_t maxBytes, uint32_t timeoutMs);

    std::wstring LastError() const { return m_lastError; }

private:
    HANDLE m_handle;
    std::wstring m_lastError;
};

} // namespace Bridge
