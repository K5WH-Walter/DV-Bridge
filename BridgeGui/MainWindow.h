#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

#include "../BridgeCore/Bridge/BridgeEngine.h"
#include "../BridgeCore/AllStar/AllStarClient.h"
#include "../BridgeCore/Dmr/DmrClient.h"
#include "../BridgeCore/EchoLink/EchoLinkClient.h"
#include "../BridgeCore/M17/M17ReflectorList.h"
#include "../BridgeCore/Common/IniConfig.h"
#include "../BridgeCore/Dongle/DongleSet.h"
#include "LogView.h"

namespace BridgeGui {

class MainWindow {
public:
    bool Create(HINSTANCE hInstance, int nCmdShow);
    int RunMessageLoop();

private:
    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateControls(HWND hwnd, HINSTANCE hInstance);
    void LoadConfig();
    void SaveConfig();

    void OnConnectClicked();
    void OnDisconnectClicked();
    void OnDestroy();
    void RefreshScheduleButtons();
    void OnScheduleClicked(Bridge::Link link, const wchar_t* networkName);
    void OnEchoLinkPick();
    void OnBackup();
    void OnRestore();
    void OnEchoLinkSettings();
    void OnAllStarPick();
    void OnDmrSettings();
    void LoadDmrConfig();
    void SaveDmrConfig();
    void OnAllStarSettings();
    void LoadAllStarConfig();
    void SaveAllStarConfig();
    void LoadEchoLinkConfig();
    void SaveEchoLinkConfig();

    // Fills the reflector combo from the M17 host list, keeping/choosing `select`.
    void PopulateM17Reflectors(const std::wstring& select);
    std::wstring SelectedM17ReflectorName() const;

    void AppendLogFromGuiThread(const std::wstring& line);
    void UpdateStatusLabel(Bridge::BridgeState state);

    std::wstring GetEditText(HWND edit) const;
    void SetEditText(HWND edit, const std::wstring& text) const;

    HFONT m_boldFont = nullptr;
    HWND m_scheduleButton[Bridge::kLinkCount] = {};
    std::vector<Bridge::ScheduleEntry> m_entries[Bridge::kLinkCount];
    std::vector<Bridge::ScheduleEntry> ResolvedEntries(Bridge::Link link) const;
    bool PickEchoLinkStation(std::wstring& choice);
    bool PickAllStarNode(std::wstring& choice);
    bool PickM17Reflector(std::wstring& choice);

    // EchoLink
    Bridge::EchoLink::Settings m_echoSettings;
    HWND m_echoEnableCheck = nullptr;
    HWND m_echoTargetEdit = nullptr;
    HWND m_gainEchoEdit = nullptr;
    HWND m_echoStatusStatic = nullptr;

    // DMR
    Bridge::Dmr::Settings m_dmrSettings;
    HWND m_dmrEnableCheck = nullptr;
    HWND m_dmrTargetEdit = nullptr;
    HWND m_gainDmrEdit = nullptr;
    HWND m_dmrStatusStatic = nullptr;

    // AllStar
    Bridge::AllStar::Settings m_allStarSettings;
    HWND m_allStarEnableCheck = nullptr;
    HWND m_allStarTargetEdit = nullptr;
    HWND m_gainAllStarEdit = nullptr;
    HWND m_allStarStatusStatic = nullptr;
    HWND m_hwnd = nullptr;
    HINSTANCE m_hInstance = nullptr;

    HWND m_comPortEdit = nullptr;
    HWND m_mode1Check = nullptr;
    HWND m_gainDStarEdit = nullptr;
    HWND m_gainYsfEdit = nullptr;
    HWND m_dstarProtocolDExtra = nullptr;
    HWND m_dstarProtocolDcs = nullptr;
    HWND m_dstarProtocolRef = nullptr;
    HWND m_dstarProtocolXlx = nullptr;
    HWND m_dstarHostEdit = nullptr;
    HWND m_dstarModuleEdit = nullptr;
    HWND m_ysfHostEdit = nullptr;
    HWND m_dstarEnableCheck = nullptr;
    HWND m_ysfEnableCheck = nullptr;
    HWND m_m17EnableCheck = nullptr;
    HWND m_m17ReflectorCombo = nullptr;
    HWND m_m17ModuleCombo = nullptr;
    HWND m_gainM17Edit = nullptr;
    HWND m_callsignEdit = nullptr;
    HWND m_connectButton = nullptr;
    HWND m_disconnectButton = nullptr;
    HWND m_statusStatic = nullptr;
    LogView m_logView;

    std::vector<Bridge::M17::ReflectorInfo> m_m17Reflectors; // parallel to the combo items

    std::unique_ptr<Bridge::IniConfig> m_config;

    Bridge::DongleSet m_dongle;
    std::unique_ptr<Bridge::BridgeEngine> m_engine;
    std::thread m_tickThread;
    std::atomic<bool> m_running{false};
};

} // namespace BridgeGui
