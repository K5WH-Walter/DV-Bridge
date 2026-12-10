#include "DongleSet.h"

#include "../Common/Logger.h"

namespace Bridge {

int DongleSet::IndexFor(VocoderProfile profile) {
    switch (profile) {
        case VocoderProfile::DStar: return 0;
        case VocoderProfile::YsfVdMode1: return 1;
        case VocoderProfile::YsfVdMode2: return 2;
    }
    return 0;
}

int DongleSet::PortOffsetFor(VocoderProfile profile) {
    switch (profile) {
        case VocoderProfile::DStar: return 0;
        case VocoderProfile::YsfVdMode2: return 1; // the format everything actually transmits - keep it next to D-Star
        case VocoderProfile::YsfVdMode1: return 2;
    }
    return 0;
}

bool DongleSet::Open(const std::wstring& target, uint32_t baudRate) {
    Close();

    std::wstring host;
    uint16_t basePort = 0;
    if (!DongleDevice::SplitUdpTarget(target, host, basePort)) {
        // Single serial dongle: one chip serves every profile.
        m_pinned = false;
        if (!m_devices[0].Open(target, baudRate)) {
            m_lastError = m_devices[0].LastError();
            return false;
        }
        return true;
    }

    // Network server with consecutive virtual chips: one per profile, pinned.
    constexpr VocoderProfile kProfiles[kProfileCount] = {
        VocoderProfile::DStar, VocoderProfile::YsfVdMode1, VocoderProfile::YsfVdMode2};
    for (VocoderProfile profile : kProfiles) {
        if (profile == VocoderProfile::YsfVdMode1 && !m_mode1Enabled) {
            Logger::Instance().Info(L"YSF V/D Mode 1 vocoder disabled - not opening port " +
                                     std::to_wstring(basePort + PortOffsetFor(profile)));
            continue;
        }
        int offset = PortOffsetFor(profile);
        unsigned port = static_cast<unsigned>(basePort) + static_cast<unsigned>(offset);
        if (port > 65535u) {
            m_lastError = L"UDP port out of range for " + target + L" (needs three consecutive ports)";
            Close();
            return false;
        }
        std::wstring endpoint = host + L":" + std::to_wstring(port);
        DongleDevice& device = m_devices[IndexFor(profile)];
        if (!device.Open(endpoint)) {
            m_lastError = device.LastError();
            Close();
            return false;
        }
        if (device.QueryProductId().empty()) {
            m_lastError = L"No response from the AMBE server at " + endpoint + L": " + device.LastError();
            Close();
            return false;
        }
        // Pin the profile now, once, so the first transmission doesn't pay for
        // it and nothing ever has to switch afterwards.
        if (!device.SetRateProfile(profile)) {
            m_lastError = L"Failed to set the rate profile on " + endpoint + L": " + device.LastError();
            Close();
            return false;
        }
        Logger::Instance().Info(L"Vocoder " + endpoint + L" pinned to its rate profile");
    }
    m_pinned = true;
    return true;
}

void DongleSet::Close() {
    for (DongleDevice& device : m_devices) {
        device.Close();
    }
    m_pinned = false;
}

bool DongleSet::SupportsProfile(VocoderProfile profile) const {
    if (!m_pinned) return true; // single serial chip serves everything
    return profile != VocoderProfile::YsfVdMode1 || m_mode1Enabled;
}

bool DongleSet::IsOpen() const {
    return m_devices[0].IsOpen();
}

std::wstring DongleSet::QueryProductId() {
    return m_devices[0].QueryProductId();
}

DongleDevice& DongleSet::For(VocoderProfile profile) {
    return m_pinned ? m_devices[IndexFor(profile)] : m_devices[0];
}

} // namespace Bridge
