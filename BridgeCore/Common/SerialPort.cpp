#include "SerialPort.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace Bridge {

SerialPort::SerialPort() : m_handle(nullptr) {}

SerialPort::~SerialPort() {
    Close();
}

bool SerialPort::Open(const std::wstring& portName, uint32_t baudRate, bool useRtsCtsFlowControl) {
    Close();

    // "\\.\COMn" form is required for port numbers >= 10, and works fine for
    // single-digit ports too.
    std::wstring devicePath = L"\\\\.\\" + portName;

    HANDLE h = CreateFileW(devicePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                            nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        m_lastError = L"CreateFile failed for " + devicePath;
        return false;
    }

    // Request generous driver-level RX/TX buffers. DongleWorker pipelines
    // many requests before reading any response (see DongleDevice::
    // DecodeBatch/EncodeBatch) - without this, a large batch's worth of
    // response bytes can arrive faster than we read them and overflow
    // whatever (often small, e.g. a few KB) default buffer the driver
    // allocated on open, silently dropping bytes and corrupting/timing-out
    // whichever responses landed in the overflowed portion.
    if (!SetupComm(h, 65536, 65536)) {
        m_lastError = L"SetupComm failed for " + devicePath;
        CloseHandle(h);
        return false;
    }

    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(h, &dcb)) {
        m_lastError = L"GetCommState failed";
        CloseHandle(h);
        return false;
    }
    dcb.BaudRate = baudRate;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    if (useRtsCtsFlowControl) {
        dcb.fOutxCtsFlow = TRUE;
        dcb.fOutxDsrFlow = FALSE;
        dcb.fDtrControl = DTR_CONTROL_ENABLE;
        dcb.fRtsControl = RTS_CONTROL_HANDSHAKE;
    } else {
        dcb.fOutxCtsFlow = FALSE;
        dcb.fOutxDsrFlow = FALSE;
        dcb.fDtrControl = DTR_CONTROL_ENABLE;
        dcb.fRtsControl = RTS_CONTROL_ENABLE;
    }
    if (!SetCommState(h, &dcb)) {
        m_lastError = L"SetCommState failed";
        CloseHandle(h);
        return false;
    }

    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = 0;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    timeouts.WriteTotalTimeoutConstant = 500;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    if (!SetCommTimeouts(h, &timeouts)) {
        m_lastError = L"SetCommTimeouts failed";
        CloseHandle(h);
        return false;
    }

    m_handle = h;
    return true;
}

void SerialPort::Close() {
    if (m_handle != nullptr) {
        CloseHandle(static_cast<HANDLE>(m_handle));
        m_handle = nullptr;
    }
}

bool SerialPort::Write(const ByteBuffer& data) {
    if (m_handle == nullptr || data.empty()) {
        return false;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(m_handle, data.data(), static_cast<DWORD>(data.size()),
                         &written, nullptr);
    return ok && written == data.size();
}

bool SerialPort::Read(ByteBuffer& outData, size_t maxBytes, uint32_t timeoutMs) {
    outData.clear();
    if (m_handle == nullptr) {
        return false;
    }

    COMMTIMEOUTS timeouts{};
    if (!GetCommTimeouts(m_handle, &timeouts)) {
        return false;
    }
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutConstant = timeoutMs;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    if (!SetCommTimeouts(m_handle, &timeouts)) {
        return false;
    }

    outData.resize(maxBytes);
    DWORD read = 0;
    BOOL ok = ReadFile(m_handle, outData.data(), static_cast<DWORD>(maxBytes),
                        &read, nullptr);
    if (!ok) {
        outData.clear();
        return false;
    }
    outData.resize(read);
    return true;
}

} // namespace Bridge
