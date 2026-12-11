// Bitcoin Miner - Native Windows (Win32) application
// SHA-256d demonstrations and opt-in Stratum V1 solo mining.
// Multi-threaded nonce search with a native Win32 GUI.
//
// Build (MSVC):   cl /EHsc /O2 /std:c++17 main.cpp /link user32.lib gdi32.lib comctl32.lib shell32.lib advapi32.lib ws2_32.lib
// Build (MinGW):  g++ -O2 -std=c++17 main.cpp -o BitcoinMiner.exe -lcomctl32 -lgdi32 -luser32 -lshell32 -ladvapi32 -lws2_32 -mwindows -municode -static

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "solo_miner.h"
#include "chain_lookup.h"
#include <commctrl.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <deque>
#include <chrono>
#include <fstream>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <regex>
#include <uxtheme.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <uiautomation.h>

#include "sha256.h"
#include "bitcoin_address.h"
#include "nonce_db.h"
#include "resource_usage.h"
#include "dashboard_draw.h"
#include "monitor_history.h"
#include "sensor_monitor.h"
#include "rig_monitor.h"
#include "winning_history.h"
#include <dwmapi.h>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uiautomationcore.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
struct MinerState {
    std::atomic<bool> running{false};
    std::atomic<bool> found{false};
    std::atomic<unsigned long long> hashes{0};
    std::atomic<uint32_t> foundNonce{0};
    std::atomic<uint32_t> foundExtra{0};
    std::atomic<unsigned long long> lastIndex{0};
    unsigned long long startIndex{0};

    uint8_t headerTemplate[80];
    int mode = 0;            // 0 = leading zero bits, 1 = real target
    int leadBits = 20;
    uint8_t target[32];      // big-endian

    std::mutex bestMtx;
    uint8_t best[32];
    bool hasBest = false;

    uint8_t foundHashBE[32];

    std::vector<std::thread> threads;
    std::chrono::steady_clock::time_point startTime;
};

static MinerState g_m;
static SoloMiner g_solo;
static bool g_soloSession = false;
static std::chrono::steady_clock::time_point g_soloStart;

// Control IDs
enum {
    ID_VERSION = 1001, ID_TIME, ID_PREV, ID_MERKLE, ID_BITS, ID_STARTNONCE,
    ID_MODE_LEAD, ID_MODE_TARGET, ID_LEADBITS,
    ID_START, ID_STOP, ID_VERIFY, ID_RESET,
    ID_WALLET_ADDRESS, ID_WALLET_PASTE, ID_WALLET_COPY, ID_WALLET_OPEN,
    ID_START_SOLO, ID_SHARES, ID_WIN_STATUS,
    ID_HASHRATE, ID_TOTAL, ID_ELAPSED, ID_CURNONCE, ID_STATUS,
    ID_BESTHASH, ID_TARGETLINE, ID_LOG,
    ID_CLEAR_ADDRESS, ID_CHECK_ADDRESS, ID_ADDRESS_FEEDBACK, ID_DEMO_TOGGLE,
    ID_CLIPBOARD_STATUS,
    ID_SOLO_NONCE_RANDOM, ID_SOLO_NONCE_FIXED, ID_SOLO_STARTNONCE,
    ID_NONCE_OPTIONS, ID_NONCE_GENESIS, ID_NONCE_CLOCK, ID_FULL_CYCLE, ID_QUICK_WORK,
    ID_NONCE_EXPLANATION, ID_EFFICIENCY_EXPLANATION,
    ID_DIFFICULTY_TEXT, ID_COPY_HASH, ID_COPY_LOG, ID_CLEAR_LOG, ID_SETUP,
    ID_CKPOOL_STATS,
    ID_COPY_TARGET, ID_CLEAR_STATS, ID_CPU_THREADS, ID_GPU_ENABLE, ID_GPU_DEVICE,
    ID_USAGE, ID_CPU_LABEL, ID_CPU_NAME, ID_GPU_NAME, ID_CPU_RATE, ID_GPU_RATE,
    ID_CPU_USAGE, ID_GPU_USAGE, ID_CONNECTION, ID_HARDWARE_HINT, ID_DETAILS,
    ID_GRAPH_LABEL, ID_COMMS, ID_COMMS_DETAIL, ID_FOUND_LIST, ID_TRACK_BLOCKS, ID_FOUND_HINT,
    ID_MONITOR_TOGGLE, ID_WORKERS_LIST, ID_MONITOR_TITLE, ID_HISTORY_RANGE, ID_EXPORT_HISTORY, ID_HISTORY_LABEL,
    ID_SENSOR_TITLE, ID_SENSOR_STATUS, ID_LIBRE_TOGGLE, ID_RIG_TITLE, ID_RIG_HELP, ID_RIG_ADDRESS, ID_RIG_PORT, ID_RIG_ADD,
    ID_RIG_SELECT, ID_RIG_REMOVE, ID_RIG_STATUS,
    ID_NONCE_HISTORY, ID_HEADERS_SYNC, ID_HEADERS_IMPORT, ID_HEADERS_CANCEL,
    ID_HEADERS_STATUS, ID_HEADERS_MODEL, ID_HEADERS_TRIALS,
    ID_HEADERS_HEIGHT, ID_HEADERS_QUERY, ID_HEADERS_AUTO, UI_HEADERS_HEIGHT, ID_SOLVER_ENABLE, ID_HISTORY_PARALLEL,
    ID_THREAD_FIRST = 1400,
    ID_MENU_TOUR = 1500, ID_MENU_MINING101, ID_MENU_ELECTRUM, ID_MENU_ABOUT, ID_MENU_EXIT,
    ID_TOUR_BACK = 1600, ID_TOUR_NEXT, ID_TOUR_SKIP,
    ID_TIMER = 2001, ID_USAGE_TIMER, ID_ELECTRUM_BOOT
};
enum {
    UI_SUBTITLE = 3000, UI_ADDRESS_TITLE, UI_ADDRESS_HINT, UI_SOLO_WARNING,
    UI_ACTIVITY_TITLE, UI_STATS_TITLE, UI_RATE_LABEL, UI_TOTAL_LABEL, UI_TIME_LABEL,
    UI_NONCE_LABEL, UI_BEST_LABEL, UI_TARGET_LABEL, UI_DEMO_HINT,
    UI_VERSION_LABEL, UI_TIME_INPUT_LABEL, UI_PREV_LABEL, UI_MERKLE_LABEL, UI_SOLO_NONCE_LABEL,
    UI_BITS_LABEL, UI_NONCE_INPUT_LABEL, UI_DIFFICULTY_LABEL
};

static HWND  g_main = nullptr;
static HFONT g_font = nullptr;
static HFONT g_mono = nullptr;
static HFONT g_clipFont = nullptr;
static HFONT g_titleFont = nullptr;   // big banner title
static HFONT g_bubbleTitle = nullptr; // tour bubble title
static HBRUSH g_bgBrush = nullptr;    // soft window background
static HWND  g_banner = nullptr;      // banner title (colored gold)
static bool g_addressValid = false;
static bool g_clipboardHasAddress = false;
static bool g_clipboardAddressMatch = false;
static std::wstring g_clipboardAddress;
static DWORD g_clipboardSequence = 0;
#if 0
static std::wstring g_electrumProgram = L"electrum.exe";
static std::wstring g_electrumWalletName;
static std::wstring g_electrumOnchainAddress;
static std::wstring g_electrumLightningId;
static bool g_userEditedAddressSinceLaunch = false;
static bool g_electrumSyncInProgress = false;
#endif
static bool g_demoExpanded = false;
static bool g_detailsExpanded = false;
static bool g_monitorExpanded = false;
static bool g_nonceOptionsExpanded = false;
static winning_history::Summary g_winningSummary;
static std::shared_ptr<const nonce_model::Model> g_winningModel;
struct WinningHistoryOutput {
    winning_history::Summary summary;
    std::shared_ptr<const nonce_model::Model> model;
    std::wstring error;
};
static WinningHistoryOutput g_winningOutput;
static std::thread g_winningThread;
static std::atomic<bool> g_winningDone{false}, g_winningCancel{false};
static std::atomic<uint64_t> g_winningProgress{0}, g_winningTotal{0};
static std::chrono::steady_clock::time_point g_winningNextSync;
static bool g_winningAuto = true;
static std::chrono::steady_clock::time_point g_trialLastRecord;
static bool g_historyForcesFullCycle = false, g_savedFullCycle = false;
static UINT g_dpi = 96;
static UINT g_layoutDpi = 0;
static int g_scroll = 0, g_contentHeight = 0;
static std::vector<HWND> g_demoControls;
static std::vector<HWND> g_headings;
static std::vector<RECT> g_cards;
static HBRUSH g_cardBrush = nullptr;
static bool g_buildDemo = false;
static std::vector<GpuMiner::Device> g_gpuDevices;
static std::unique_ptr<ResourceUsage> g_usage;
static std::wstring g_gpuDiscoveryError;
static std::vector<unsigned> g_threadPresets;
static RECT g_cpuArt{}, g_gpuArt{}, g_cpuMeter{}, g_gpuMeter{}, g_graph{};
static RECT g_historyGraph{};
static ResourceUsage::Sample g_usageSample;
static std::deque<double> g_rateHistory;
static std::chrono::steady_clock::time_point g_rateTime;
static uint64_t g_previousCpuHashes = 0, g_previousGpuHashes = 0;
static bool g_hardwareStacked = false;
enum class BlockStatusTone { Neutral, Red, Yellow, Green };
static BlockStatusTone g_blockStatusTone = BlockStatusTone::Neutral;
static SoloMiner::Phase g_phase = SoloMiner::Phase::Stopped;
static std::filesystem::path g_commsLogPath;
static bool g_commsLogError = false;
static uint64_t g_announcedBlockCandidates = 0;
static uint64_t g_reportedDroppedMessages = 0;
struct ChainWatch {
    std::wstring status = L"Not checked";
    std::wstring rewardAddress;
    std::chrono::steady_clock::time_point nextCheck{};
};
struct ChainCheckOutput {
    std::string hash;
    std::wstring rewardAddress;
    std::wstring status;
};
static std::map<std::string, ChainWatch> g_chainWatch;
static std::deque<SoloMiner::Find> g_recentFinds;
static std::wstring g_soloRewardAddress;
static bool g_trackBlocks = false;
static std::thread g_chainThread;
static std::atomic<bool> g_chainDone{false};
static ChainCheckOutput g_chainOutput;
struct CkpoolStatsChoice {
    std::wstring address;
    std::wstring url;
    std::wstring notice;
    std::wstring error;
};
static std::thread g_ckpoolThread;
static std::atomic<bool> g_ckpoolDone{false};
static CkpoolStatsChoice g_ckpoolOutput;
static std::unique_ptr<monitor_history::Store> g_monitorHistory;
static std::vector<double> g_historyBuckets;
static monitor_history::Workers g_monitoredWorkers;
static std::chrono::steady_clock::time_point g_workerSampleTime, g_historySampleTime;
static uint64_t g_historyCpuHashes = 0, g_historyGpuHashes = 0;
static bool g_errorAlerted = false, g_historyError = false;
static bool g_historyFirstSample = true, g_monitorUseGpu = false;
static bool g_trayAdded = false;
static std::unique_ptr<sensor_monitor::Nvidia> g_sensors;
static std::chrono::steady_clock::time_point g_sensorTime, g_rigNext;
static std::vector<rig_monitor::Endpoint> g_rigs;
static std::vector<rig_monitor::Reading> g_rigReadings, g_rigOutput;
static std::thread g_rigThread;
static std::atomic<bool> g_rigDone{false}, g_rigCancel{false};
static bool g_rigConfigAvailable = false;
static bool g_libreEnabled = false, g_libreConfigAvailable = false;
static std::chrono::steady_clock::time_point g_libreNext;
static std::thread g_libreThread;
static std::atomic<bool> g_libreDone{false};
static std::vector<sensor_monitor::LibreSensor> g_libreSensors, g_libreOutput;
static std::string g_libreError, g_libreOutputError;
static void layoutControls();
static void syncControls();
static void ensureVisible(HWND control);
static void tourEnd();
static std::wstring getText(int id);
static void setText(int id, const std::wstring& s);
static bool checkClipboardAddress();
static bool tryParseAddressLooseFromText(const std::wstring& text, std::wstring& address);
static void updateClipboardStatus(const std::wstring& walletAddress = L"");
static void appendLog(const std::wstring& line);
static void updateFindsDisplay();
static void updateHistoryGraph();
static std::wstring widenMonitor(const std::string& value);
static int px(int value) { return MulDiv(value, g_dpi, 96); }

#if 0
static HWND findElectrumWindow();
static bool isElectrumProcessId(DWORD pid);
static bool extractFieldValue(const std::wstring& text, const std::wstring& key, std::wstring& out);
static std::wstring nextBcmLabel(uint32_t knownMax);
static bool isUsableElectrumExePath(const std::wstring& candidate);

static bool isElectrumRunning() {
    return findElectrumWindow() != nullptr;
}

static std::wstring getWindowTitleText(HWND hwnd) {
    wchar_t title[1024]{};
    int len = GetWindowTextW(hwnd, title, static_cast<int>(std::size(title)));
    if (len <= 0) return L"";
    return std::wstring(title, static_cast<size_t>(len));
}

static bool isElectrumCreateRestoreWindowVisible() {
    struct WindowScan {
        static BOOL CALLBACK callback(HWND hwnd, LPARAM lParam) {
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0) return TRUE;
            if (!isElectrumProcessId(pid)) return TRUE;
            std::wstring title = getWindowTitleText(hwnd);
            std::wstring lower = title;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (lower.find(L"create/restore wallet") != std::wstring::npos) {
                *reinterpret_cast<bool*>(lParam) = true;
                return FALSE;
            }
            return TRUE;
        }
    };
    bool found = false;
    EnumWindows(WindowScan::callback, reinterpret_cast<LPARAM>(&found));
    return found;
}

static bool isElectrumErrorDialogVisible() {
    struct WindowScan {
        static BOOL CALLBACK callback(HWND hwnd, LPARAM lParam) {
            if (!IsWindowVisible(hwnd)) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0) return TRUE;
            if (!isElectrumProcessId(pid)) return TRUE;
            std::wstring title = getWindowTitleText(hwnd);
            std::wstring lower = title;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (lower.find(L"unhandled exception in script") != std::wstring::npos) {
                *reinterpret_cast<bool*>(lParam) = true;
                return FALSE;
            }
            return TRUE;
        }
    };
    bool found = false;
    EnumWindows(WindowScan::callback, reinterpret_cast<LPARAM>(&found));
    return found;
}

static int closeElectrumErrorDialogs() {
    struct WindowScan {
        static BOOL CALLBACK callback(HWND hwnd, LPARAM lParam) {
            if (!IsWindowVisible(hwnd)) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0) return TRUE;
            if (!isElectrumProcessId(pid)) return TRUE;
            std::wstring title = getWindowTitleText(hwnd);
            std::wstring lower = title;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (lower.find(L"unhandled exception in script") == std::wstring::npos) return TRUE;
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            ++(*reinterpret_cast<int*>(lParam));
            return TRUE;
        }
    };
    int closed = 0;
    EnumWindows(WindowScan::callback, reinterpret_cast<LPARAM>(&closed));
    return closed;
}

static bool isElectrumProcessId(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t path[32768]{};
    DWORD size = static_cast<DWORD>(std::size(path));
    bool match = false;
    if (QueryFullProcessImageNameW(process, 0, path, &size) && size > 0) {
        std::wstring file = std::filesystem::path(std::wstring(path, size)).filename().wstring();
        std::transform(file.begin(), file.end(), file.begin(),
            [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        match = file.find(L"electrum") != std::wstring::npos &&
                file.size() >= 4 &&
                file.substr(file.size() - 4) == L".exe";
    }
    CloseHandle(process);
    return match;
}

static HWND findElectrumWindow() {
    struct WindowScan {
        static bool isMainWindow(HWND hwnd) {
            return GetWindow(hwnd, GW_OWNER) == nullptr;
        }
        static BOOL CALLBACK callback(HWND hwnd, LPARAM lParam) {
            if (!isMainWindow(hwnd)) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0) return TRUE;
            if (!isElectrumProcessId(pid)) return TRUE;
            std::wstring title = getWindowTitleText(hwnd);
            std::wstring lower = title;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (lower.find(L"unhandled exception in script") != std::wstring::npos) return TRUE;
            if (lower.find(L"create/restore wallet") != std::wstring::npos) return TRUE;
            *reinterpret_cast<HWND*>(lParam) = hwnd;
            return FALSE;
        }
        static BOOL CALLBACK callbackAny(HWND hwnd, LPARAM lParam) {
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0) return TRUE;
            if (!isElectrumProcessId(pid)) return TRUE;
            if (!isMainWindow(hwnd)) return TRUE;
            std::wstring title = getWindowTitleText(hwnd);
            std::wstring lower = title;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (lower.find(L"unhandled exception in script") != std::wstring::npos) return TRUE;
            if (lower.find(L"create/restore wallet") != std::wstring::npos) return TRUE;
            *reinterpret_cast<HWND*>(lParam) = hwnd;
            return FALSE;
        }
    };
    HWND found = nullptr;
    EnumWindows(WindowScan::callback, reinterpret_cast<LPARAM>(&found));
    if (!found) EnumWindows(WindowScan::callbackAny, reinterpret_cast<LPARAM>(&found));
    return found;
}

static void sendVirtualKey(WORD vk, DWORD flags) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.dwFlags = flags;
    SendInput(1, &input, sizeof(input));
}

static void clickScreenPoint(int x, int y) {
    SetCursorPos(x, y);
    Sleep(35);
    INPUT inputs[2]{};
    inputs[0].type = INPUT_MOUSE;
    inputs[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    inputs[1].type = INPUT_MOUSE;
    inputs[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, inputs, sizeof(INPUT));
}

static void postVirtualKey(HWND hwnd, WORD vk, bool keyDown) {
    if (!hwnd) return;
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    LPARAM lParam = 1 | (static_cast<LPARAM>(scan) << 16);
    if (!keyDown) lParam |= (1LL << 30) | (1LL << 31);
    PostMessageW(hwnd, keyDown ? WM_KEYDOWN : WM_KEYUP, static_cast<WPARAM>(vk), lParam);
}

static bool tryReadAddressFromElectrumUiAutomation(std::wstring& address) {
    HWND electrumWindow = findElectrumWindow();
    if (!electrumWindow) return false;
    ShowWindow(electrumWindow, SW_RESTORE);
    SetForegroundWindow(electrumWindow);
    Sleep(180);

    HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool shouldUninit = SUCCEEDED(initHr);

    IUIAutomation* automation = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
        IID_IUIAutomation, reinterpret_cast<void**>(&automation));
    if (FAILED(hr) || !automation) {
        if (shouldUninit) CoUninitialize();
        return false;
    }

    IUIAutomationElement* root = nullptr;
    hr = automation->ElementFromHandle(electrumWindow, &root);
    if (FAILED(hr) || !root) {
        automation->Release();
        if (shouldUninit) CoUninitialize();
        return false;
    }

    IUIAutomationCondition* trueCondition = nullptr;
    hr = automation->CreateTrueCondition(&trueCondition);
    if (FAILED(hr) || !trueCondition) {
        root->Release();
        automation->Release();
        if (shouldUninit) CoUninitialize();
        return false;
    }

    auto scoreCandidate = [](const std::wstring& text) -> int64_t {
        std::wstring lower = text;
        std::transform(lower.begin(), lower.end(), lower.begin(),
            [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        size_t pos = lower.find(L"time=");
        if (pos == std::wstring::npos) return 0;
        pos += 5;
        int64_t value = 0;
        bool any = false;
        while (pos < lower.size() && lower[pos] >= L'0' && lower[pos] <= L'9') {
            any = true;
            value = value * 10 + (lower[pos] - L'0');
            ++pos;
        }
        return any ? value : 0;
    };

    auto tryCandidate = [&](const std::wstring& candidate, std::wstring& bestAddress, int64_t& bestScore) {
        if (candidate.empty() || candidate.size() > 4096) return;
        auto parsed = parseReceiveAddress(candidate);
        std::wstring candidateAddress;
        if (parsed.valid) {
            candidateAddress = parsed.address;
        } else {
            tryParseAddressLooseFromText(candidate, candidateAddress);
        }
        if (!candidateAddress.empty()) {
            int64_t score = scoreCandidate(candidate);
            if (bestAddress.empty() || score >= bestScore) {
                bestScore = score;
                bestAddress = candidateAddress;
            }
        }
    };

    auto containsI = [](const std::wstring& haystack, const std::wstring& needle) {
        std::wstring h = haystack;
        std::wstring n = needle;
        std::transform(h.begin(), h.end(), h.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        std::transform(n.begin(), n.end(), n.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        return h.find(n) != std::wstring::npos;
    };

    auto clickFirstNamedControl = [&](const std::vector<std::wstring>& names, int wantedControlType) -> bool {
        IUIAutomationElementArray* elements = nullptr;
        if (FAILED(root->FindAll(TreeScope_Descendants, trueCondition, &elements)) || !elements) return false;
        int length = 0;
        elements->get_Length(&length);
        bool clicked = false;
        for (int i = 0; i < length && !clicked; ++i) {
            IUIAutomationElement* element = nullptr;
            if (FAILED(elements->GetElement(i, &element)) || !element) continue;
            CONTROLTYPEID controlType = 0;
            element->get_CurrentControlType(&controlType);
            BSTR name = nullptr;
            if (controlType == wantedControlType &&
                SUCCEEDED(element->get_CurrentName(&name)) && name) {
                std::wstring label(name, SysStringLen(name));
                SysFreeString(name);
                for (const auto& wantedName : names) {
                    if (!containsI(label, wantedName)) continue;
                    IUIAutomationSelectionItemPattern* selection = nullptr;
                    if (SUCCEEDED(element->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_IUIAutomationSelectionItemPattern,
                        reinterpret_cast<void**>(&selection))) && selection) {
                        if (SUCCEEDED(selection->Select())) clicked = true;
                        selection->Release();
                    }
                    if (!clicked) {
                        IUIAutomationInvokePattern* invoke = nullptr;
                        if (SUCCEEDED(element->GetCurrentPatternAs(UIA_InvokePatternId, IID_IUIAutomationInvokePattern,
                            reinterpret_cast<void**>(&invoke))) && invoke) {
                            if (SUCCEEDED(invoke->Invoke())) clicked = true;
                            invoke->Release();
                        }
                    }
                    if (clicked) break;
                }
            } else if (name) {
                SysFreeString(name);
            }
            element->Release();
        }
        elements->Release();
        return clicked;
    };

    auto setFirstNamedEditableText = [&](const std::vector<std::wstring>& names, const std::wstring& value) -> bool {
        IUIAutomationElementArray* elements = nullptr;
        if (FAILED(root->FindAll(TreeScope_Descendants, trueCondition, &elements)) || !elements) return false;
        int length = 0;
        elements->get_Length(&length);
        bool set = false;
        for (int i = 0; i < length && !set; ++i) {
            IUIAutomationElement* element = nullptr;
            if (FAILED(elements->GetElement(i, &element)) || !element) continue;
            CONTROLTYPEID controlType = 0;
            element->get_CurrentControlType(&controlType);
            BSTR name = nullptr;
            if (controlType == UIA_EditControlTypeId &&
                SUCCEEDED(element->get_CurrentName(&name)) && name) {
                std::wstring label(name, SysStringLen(name));
                SysFreeString(name);
                for (const auto& wantedName : names) {
                    if (!containsI(label, wantedName)) continue;
                    IUIAutomationValuePattern* valuePattern = nullptr;
                    if (SUCCEEDED(element->GetCurrentPatternAs(UIA_ValuePatternId, IID_IUIAutomationValuePattern,
                        reinterpret_cast<void**>(&valuePattern))) && valuePattern) {
                        BSTR b = SysAllocString(value.c_str());
                        if (b) {
                            if (SUCCEEDED(valuePattern->SetValue(b))) set = true;
                            SysFreeString(b);
                        }
                        valuePattern->Release();
                    }
                    if (set) break;
                }
            } else if (name) {
                SysFreeString(name);
            }
            element->Release();
        }
        elements->Release();
        return set;
    };

    auto scanVisibleAddress = [&](std::wstring& outAddress) -> bool {
        IUIAutomationElementArray* elements = nullptr;
        if (FAILED(root->FindAll(TreeScope_Descendants, trueCondition, &elements)) || !elements) return false;
        int length = 0;
        elements->get_Length(&length);
        int64_t bestScore = -1;
        std::wstring bestAddress;
        for (int i = 0; i < length; ++i) {
            IUIAutomationElement* element = nullptr;
            if (FAILED(elements->GetElement(i, &element)) || !element) continue;

            BSTR name = nullptr;
            if (SUCCEEDED(element->get_CurrentName(&name)) && name) {
                tryCandidate(std::wstring(name, SysStringLen(name)), bestAddress, bestScore);
                SysFreeString(name);
            }

            IUIAutomationValuePattern* valuePattern = nullptr;
            if (SUCCEEDED(element->GetCurrentPatternAs(UIA_ValuePatternId, IID_IUIAutomationValuePattern,
                reinterpret_cast<void**>(&valuePattern))) && valuePattern) {
                BSTR value = nullptr;
                if (SUCCEEDED(valuePattern->get_CurrentValue(&value)) && value) {
                    tryCandidate(std::wstring(value, SysStringLen(value)), bestAddress, bestScore);
                    SysFreeString(value);
                }
                valuePattern->Release();
            }

            IUIAutomationLegacyIAccessiblePattern* legacyPattern = nullptr;
            if (SUCCEEDED(element->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId, IID_IUIAutomationLegacyIAccessiblePattern,
                reinterpret_cast<void**>(&legacyPattern))) && legacyPattern) {
                BSTR legacyName = nullptr;
                if (SUCCEEDED(legacyPattern->get_CurrentName(&legacyName)) && legacyName) {
                    tryCandidate(std::wstring(legacyName, SysStringLen(legacyName)), bestAddress, bestScore);
                    SysFreeString(legacyName);
                }
                BSTR legacyValue = nullptr;
                if (SUCCEEDED(legacyPattern->get_CurrentValue(&legacyValue)) && legacyValue) {
                    tryCandidate(std::wstring(legacyValue, SysStringLen(legacyValue)), bestAddress, bestScore);
                    SysFreeString(legacyValue);
                }
                legacyPattern->Release();
            }

            element->Release();
        }
        elements->Release();
        if (bestAddress.empty()) return false;
        outAddress = bestAddress;
        return true;
    };

    auto tryCopyButtonAddress = [&](std::wstring& outAddress) -> bool {
        DWORD sequenceBefore = GetClipboardSequenceNumber();
        if (!clickFirstNamedControl({L"copy address", L"copy URI", L"copy"}, UIA_ButtonControlTypeId)) {
            return false;
        }
        Sleep(220);
        for (int i = 0; i < 10; ++i) {
            DWORD sequenceNow = GetClipboardSequenceNumber();
            if (sequenceNow != 0 && sequenceNow != sequenceBefore) {
                if (checkClipboardAddress() && g_clipboardHasAddress) {
                    outAddress = g_clipboardAddress;
                    return true;
                }
                return false;
            }
            Sleep(70);
        }
        return false;
    };

    clickFirstNamedControl({L"receive"}, UIA_TabItemControlTypeId);
    clickFirstNamedControl({L"onchain"}, UIA_TabItemControlTypeId);
    Sleep(180);
    if (scanVisibleAddress(address)) {
        trueCondition->Release();
        root->Release();
        automation->Release();
        if (shouldUninit) CoUninitialize();
        appendLog(L"Electrum UI Automation extracted a visible on-chain address.");
        return true;
    }
    if (tryCopyButtonAddress(address)) {
        trueCondition->Release();
        root->Release();
        automation->Release();
        if (shouldUninit) CoUninitialize();
        appendLog(L"Electrum UI Automation copied on-chain address via Electrum copy control.");
        return true;
    }

    if (clickFirstNamedControl({L"new", L"create"}, UIA_ButtonControlTypeId)) {
        std::wstring label = nextBcmLabel(0);
        if (setFirstNamedEditableText({L"memo", L"description", L"message", L"label"}, label)) {
            appendLog(L"Electrum UI Automation set request label: " + label);
        }
        Sleep(260);
        if (scanVisibleAddress(address)) {
            trueCondition->Release();
            root->Release();
            automation->Release();
            if (shouldUninit) CoUninitialize();
            appendLog(L"Electrum UI Automation extracted address after creating/selecting a receive request.");
            return true;
        }
        if (tryCopyButtonAddress(address)) {
            trueCondition->Release();
            root->Release();
            automation->Release();
            if (shouldUninit) CoUninitialize();
            appendLog(L"Electrum UI Automation copied address after creating/selecting a receive request.");
            return true;
        }
    }

    trueCondition->Release();
    root->Release();
    automation->Release();
    if (shouldUninit) CoUninitialize();
    appendLog(L"Electrum UI Automation could not read a visible on-chain address.");
    return false;
}

static bool copyAddressFromElectrumSelection() {
    HWND electrumWindow = findElectrumWindow();
    if (!electrumWindow) return false;
    DWORD sequenceBefore = GetClipboardSequenceNumber();
    std::wstring addressBefore = g_clipboardAddress;
    bool hadAddressBefore = g_clipboardHasAddress;
    HWND previousForeground = GetForegroundWindow();
    ShowWindow(electrumWindow, SW_RESTORE);
    SetForegroundWindow(electrumWindow);
    Sleep(150);
    auto pressKeyTarget = [&](WORD vk) {
        postVirtualKey(electrumWindow, vk, true);
        postVirtualKey(electrumWindow, vk, false);
    };
    auto ctrlChordTarget = [&](WORD vk) {
        postVirtualKey(electrumWindow, VK_CONTROL, true);
        postVirtualKey(electrumWindow, vk, true);
        postVirtualKey(electrumWindow, vk, false);
        postVirtualKey(electrumWindow, VK_CONTROL, false);
    };
    auto altChordTarget = [&](WORD vk) {
        postVirtualKey(electrumWindow, VK_MENU, true);
        postVirtualKey(electrumWindow, vk, true);
        postVirtualKey(electrumWindow, vk, false);
        postVirtualKey(electrumWindow, VK_MENU, false);
    };
    // Best-effort: switch to Receive via both known shortcuts.
    altChordTarget('3');
    sendVirtualKey(VK_MENU, 0);
    sendVirtualKey('3', 0);
    sendVirtualKey('3', KEYEVENTF_KEYUP);
    sendVirtualKey(VK_MENU, KEYEVENTF_KEYUP);
    Sleep(120);
    ctrlChordTarget('R');
    sendVirtualKey(VK_CONTROL, 0);
    sendVirtualKey('R', 0);
    sendVirtualKey('R', KEYEVENTF_KEYUP);
    sendVirtualKey(VK_CONTROL, KEYEVENTF_KEYUP);
    Sleep(220);
    // Try to focus a request and copy it.
    for (int i = 0; i < 4; ++i) {
        pressKeyTarget(VK_TAB);
        sendVirtualKey(VK_TAB, 0);
        sendVirtualKey(VK_TAB, KEYEVENTF_KEYUP);
        Sleep(25);
    }
    pressKeyTarget(VK_END);
    sendVirtualKey(VK_END, 0);
    sendVirtualKey(VK_END, KEYEVENTF_KEYUP);
    Sleep(80);
    ctrlChordTarget('C');
    sendVirtualKey(VK_CONTROL, 0);
    sendVirtualKey('C', 0);
    sendVirtualKey('C', KEYEVENTF_KEYUP);
    sendVirtualKey(VK_CONTROL, KEYEVENTF_KEYUP);
    Sleep(220);
    if (previousForeground && previousForeground != electrumWindow)
        SetForegroundWindow(previousForeground);
    auto tryCaptureClipboardAddressNow = [&]() -> bool {
        DWORD sequenceNow = GetClipboardSequenceNumber();
        if (sequenceNow == 0 || sequenceNow == sequenceBefore) return false;
        if (!checkClipboardAddress()) return false;
        return g_clipboardHasAddress;
    };
    for (int i = 0; i < 12; ++i) {
        if (tryCaptureClipboardAddressNow()) {
            appendLog(L"Electrum UI copy captured a usable address.");
            return true;
        }
        DWORD sequenceNow = GetClipboardSequenceNumber();
        if (sequenceNow != 0 && sequenceNow != sequenceBefore) {
            if (checkClipboardAddress() && g_clipboardHasAddress) {
                if (!hadAddressBefore || g_clipboardAddress != addressBefore) {
                    appendLog(L"Electrum UI copy produced a fresh clipboard address.");
                } else {
                    appendLog(L"Electrum UI copy refreshed the clipboard with the same address.");
                }
                return true;
            }
            appendLog(L"Electrum UI copy changed clipboard, but no valid on-chain address was found.");
            break;
        }
        Sleep(80);
    }
    // Fallback: ask Electrum to create/select a fresh request, then copy again.
    SetForegroundWindow(electrumWindow);
    Sleep(120);
    altChordTarget('N');
    sendVirtualKey(VK_MENU, 0);
    sendVirtualKey('N', 0);
    sendVirtualKey('N', KEYEVENTF_KEYUP);
    sendVirtualKey(VK_MENU, KEYEVENTF_KEYUP);
    Sleep(350);
    sequenceBefore = GetClipboardSequenceNumber();
    ctrlChordTarget('C');
    sendVirtualKey(VK_CONTROL, 0);
    sendVirtualKey('C', 0);
    sendVirtualKey('C', KEYEVENTF_KEYUP);
    sendVirtualKey(VK_CONTROL, KEYEVENTF_KEYUP);
    Sleep(220);
    if (previousForeground && previousForeground != electrumWindow)
        SetForegroundWindow(previousForeground);
    for (int i = 0; i < 12; ++i) {
        if (tryCaptureClipboardAddressNow()) {
            appendLog(L"Electrum fresh-request copy captured a usable address.");
            return true;
        }
        DWORD sequenceNow = GetClipboardSequenceNumber();
        if (sequenceNow != 0 && sequenceNow != sequenceBefore) {
            if (checkClipboardAddress() && g_clipboardHasAddress) {
                appendLog(L"Electrum UI copy succeeded after requesting a fresh receive entry.");
                return true;
            }
            appendLog(L"Electrum fresh-request copy did not yield a new valid on-chain address.");
            return false;
        }
        Sleep(80);
    }
    // Final fallback: cycle focus through Receive controls and try copy on each.
    SetForegroundWindow(electrumWindow);
    Sleep(120);
    DWORD sweepSequence = GetClipboardSequenceNumber();
    for (int i = 0; i < 24; ++i) {
        pressKeyTarget(VK_TAB);
        sendVirtualKey(VK_TAB, 0);
        sendVirtualKey(VK_TAB, KEYEVENTF_KEYUP);
        Sleep(30);
        sequenceBefore = GetClipboardSequenceNumber();
        ctrlChordTarget('C');
        sendVirtualKey(VK_CONTROL, 0);
        sendVirtualKey('C', 0);
        sendVirtualKey('C', KEYEVENTF_KEYUP);
        sendVirtualKey(VK_CONTROL, KEYEVENTF_KEYUP);
        Sleep(80);
        if (tryCaptureClipboardAddressNow()) {
            appendLog(L"Electrum focus-sweep copy captured a usable address.");
            if (previousForeground && previousForeground != electrumWindow)
                SetForegroundWindow(previousForeground);
            return true;
        }
        DWORD sequenceNow = GetClipboardSequenceNumber();
        if (sequenceNow != 0 && sequenceNow != sweepSequence) {
            sweepSequence = sequenceNow;
            if (checkClipboardAddress() && g_clipboardHasAddress) {
                appendLog(L"Electrum focus-sweep copy captured a usable address.");
                if (previousForeground && previousForeground != electrumWindow)
                    SetForegroundWindow(previousForeground);
                return true;
            }
        }
    }
    // Last-resort fallback for custom-drawn Qt controls: click likely Receive/Onchain/list/copy regions.
    RECT rc{};
    if (GetWindowRect(electrumWindow, &rc) && rc.right > rc.left + 300 && rc.bottom > rc.top + 200) {
        POINT oldCursor{};
        GetCursorPos(&oldCursor);
        auto clickPercent = [&](double px, double py) {
            int x = rc.left + static_cast<int>((rc.right - rc.left) * px);
            int y = rc.top + static_cast<int>((rc.bottom - rc.top) * py);
            clickScreenPoint(x, y);
            Sleep(90);
        };
        SetForegroundWindow(electrumWindow);
        Sleep(120);
        clickPercent(0.22, 0.08); // Receive tab
        clickPercent(0.31, 0.12); // Onchain sub-tab (if present)
        clickPercent(0.52, 0.40); // Latest request row region
        sequenceBefore = GetClipboardSequenceNumber();
        sendVirtualKey(VK_CONTROL, 0);
        sendVirtualKey('C', 0);
        sendVirtualKey('C', KEYEVENTF_KEYUP);
        sendVirtualKey(VK_CONTROL, KEYEVENTF_KEYUP);
        Sleep(140);
        if (tryCaptureClipboardAddressNow()) {
            appendLog(L"Electrum coordinate fallback copy captured a usable address.");
            if (previousForeground && previousForeground != electrumWindow)
                SetForegroundWindow(previousForeground);
            SetCursorPos(oldCursor.x, oldCursor.y);
            return true;
        }
        sequenceBefore = GetClipboardSequenceNumber();
        clickPercent(0.89, 0.30); // Copy button region
        if (tryCaptureClipboardAddressNow()) {
            appendLog(L"Electrum coordinate fallback copy-button click captured a usable address.");
            if (previousForeground && previousForeground != electrumWindow)
                SetForegroundWindow(previousForeground);
            SetCursorPos(oldCursor.x, oldCursor.y);
            return true;
        }
        SetCursorPos(oldCursor.x, oldCursor.y);
    }
    if (previousForeground && previousForeground != electrumWindow)
        SetForegroundWindow(previousForeground);
    appendLog(L"Electrum UI copy did not change clipboard data.");
    return false;
}

static bool resolveElectrumProgramPathFromRunningProcess() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    auto containsElectrum = [](const std::wstring& value) {
        std::wstring lower = value;
        std::transform(lower.begin(), lower.end(), lower.begin(),
            [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        return lower.find(L"electrum") != std::wstring::npos;
    };
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::wstring preferred;
    std::wstring fallback;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (!containsElectrum(entry.szExeFile)) continue;
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (!process) continue;
            wchar_t path[32768]{};
            DWORD size = static_cast<DWORD>(std::size(path));
            if (QueryFullProcessImageNameW(process, 0, path, &size) && size > 0) {
                std::wstring candidate(path, size);
                if (isUsableElectrumExePath(candidate)) {
                    std::wstring file = std::filesystem::path(candidate).filename().wstring();
                    std::transform(file.begin(), file.end(), file.begin(),
                        [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
                    if (file.find(L"debug") == std::wstring::npos) {
                        preferred = candidate;
                        CloseHandle(process);
                        break;
                    }
                    if (fallback.empty()) fallback = candidate;
                }
            }
            CloseHandle(process);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    if (!preferred.empty()) {
        g_electrumProgram = preferred;
        return true;
    }
    if (!fallback.empty()) {
        g_electrumProgram = fallback;
        return true;
    }
    return false;
}

static std::wstring extractExecutablePath(const std::wstring& raw) {
    size_t first = raw.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return L"";
    size_t last = raw.find_last_not_of(L" \t\r\n");
    std::wstring text = raw.substr(first, last - first + 1);
    if (text.size() >= 2 &&
        ((text.front() == L'"' && text.back() == L'"') ||
         (text.front() == L'\'' && text.back() == L'\''))) {
        text = text.substr(1, text.size() - 2);
    }
    if (text.empty()) return L"";
    if (text.front() == L'"') {
        size_t end = text.find(L'"', 1);
        if (end != std::wstring::npos) return text.substr(1, end - 1);
    }
    if (text.size() >= 4 &&
        text.substr(text.size() - 4) == L".exe") return text;
    std::wstring lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    size_t exePos = lower.find(L".exe");
    if (exePos != std::wstring::npos) return text.substr(0, exePos + 4);
    return L"";
}

static bool isUsableElectrumExePath(const std::wstring& candidate) {
    if (candidate.empty()) return false;
    std::filesystem::path p(candidate);
    std::wstring file = p.filename().wstring();
    std::wstring ext = p.extension().wstring();
    std::transform(file.begin(), file.end(), file.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    std::transform(ext.begin(), ext.end(), ext.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    if (ext != L".exe") return false;
    if (file.find(L"electrum") == std::wstring::npos) return false;
    std::error_code ec;
    return std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec);
}

static bool resolveElectrumProgramPathFromRegistry() {
    auto readAppPath = [](HKEY root, const std::wstring& keyName, std::wstring& outPath) -> bool {
        HKEY key = nullptr;
        if (RegOpenKeyExW(root, keyName.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
        wchar_t value[32768]{};
        DWORD type = 0;
        DWORD size = sizeof(value);
        LONG result = RegQueryValueExW(key, nullptr, nullptr, &type, reinterpret_cast<LPBYTE>(value), &size);
        RegCloseKey(key);
        if (result != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
        std::wstring path(value);
        if (path.empty()) return false;
        if (type == REG_EXPAND_SZ) {
            wchar_t expanded[32768]{};
            DWORD written = ExpandEnvironmentStringsW(path.c_str(), expanded, static_cast<DWORD>(std::size(expanded)));
            if (written > 0 && written < std::size(expanded)) path = expanded;
        }
        std::wstring exePath = extractExecutablePath(path);
        if (isUsableElectrumExePath(exePath)) {
            outPath = exePath;
            return true;
        }
        return false;
    };

    static const wchar_t* keys[] = {
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\electrum.exe",
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\electrum-4.8.4.exe",
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\electrum-4.8.4-debug.exe"
    };
    for (const auto* key : keys) {
        std::wstring path;
        if (readAppPath(HKEY_CURRENT_USER, key, path) || readAppPath(HKEY_LOCAL_MACHINE, key, path)) {
            g_electrumProgram = path;
            return true;
        }
    }
    return false;
}

static std::wstring getEnvVar(const wchar_t* name) {
    DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) return L"";
    std::wstring value(needed, L'\0');
    DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
    if (written == 0) return L"";
    value.resize(written);
    return value;
}

static bool resolveElectrumProgramPathFromKnownInstallLocations() {
    std::vector<std::wstring> roots;
    auto addRoot = [&roots](const std::wstring& value) {
        if (!value.empty() &&
            std::find(roots.begin(), roots.end(), value) == roots.end()) {
            roots.push_back(value);
        }
    };
    addRoot(getEnvVar(L"ProgramW6432"));
    addRoot(getEnvVar(L"ProgramFiles"));
    addRoot(getEnvVar(L"ProgramFiles(x86)"));
    addRoot(getEnvVar(L"LocalAppData"));

    std::wstring fallbackDebug;
    for (const auto& root : roots) {
        std::vector<std::wstring> directCandidates;
        directCandidates.push_back(root + L"\\Electrum\\electrum.exe");
        directCandidates.push_back(root + L"\\Programs\\Electrum\\electrum.exe");
        for (const auto& candidate : directCandidates) {
            if (std::filesystem::exists(candidate)) {
                g_electrumProgram = candidate;
                return true;
            }
        }

        std::vector<std::wstring> dirs;
        dirs.push_back(root + L"\\Electrum");
        dirs.push_back(root + L"\\Programs\\Electrum");
        for (const auto& dir : dirs) {
            std::error_code ec;
            if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) continue;
            for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                if (ec) break;
                if (!entry.is_regular_file(ec)) continue;
                auto name = entry.path().filename().wstring();
                std::wstring lower = name;
                std::transform(lower.begin(), lower.end(), lower.begin(),
                    [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
                if (lower.size() >= 4 &&
                    lower.substr(lower.size() - 4) == L".exe" &&
                    lower.find(L"electrum") != std::wstring::npos) {
                    std::wstring candidate = entry.path().wstring();
                    if (lower.find(L"debug") == std::wstring::npos) {
                        g_electrumProgram = candidate;
                        return true;
                    }
                    if (fallbackDebug.empty()) fallbackDebug = candidate;
                }
            }
        }
    }
    if (!fallbackDebug.empty()) {
        g_electrumProgram = fallbackDebug;
        return true;
    }
    return false;
}

static bool ensureElectrumProgramPath() {
    std::wstring configured = extractExecutablePath(g_electrumProgram);
    if (isUsableElectrumExePath(configured)) {
        std::wstring file = std::filesystem::path(configured).filename().wstring();
        std::transform(file.begin(), file.end(), file.begin(),
            [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        if (file.find(L"debug") == std::wstring::npos) {
            g_electrumProgram = configured;
            return true;
        }
    }
    if (resolveElectrumProgramPathFromRegistry()) return true;
    if (resolveElectrumProgramPathFromKnownInstallLocations()) return true;
    wchar_t resolved[32768]{};
    DWORD found = SearchPathW(nullptr, g_electrumProgram.c_str(), nullptr,
        static_cast<DWORD>(std::size(resolved)), resolved, nullptr);
    if (found > 0 && found < std::size(resolved)) {
        std::wstring resolvedExe = extractExecutablePath(resolved);
        if (isUsableElectrumExePath(resolvedExe)) {
            g_electrumProgram = resolvedExe;
            return true;
        }
    }
    return resolveElectrumProgramPathFromRunningProcess();
}
#endif

static std::wstring compactAddress(const std::wstring& address) {
    if (address.size() <= 18) return address;
    return address.substr(0, 8) + L"..." + address.substr(address.size() - 8);
}

static std::wstring compactId(const std::wstring& value) {
    if (value.empty()) return L"(unknown)";
    if (value.size() <= 22) return value;
    return value.substr(0, 10) + L"..." + value.substr(value.size() - 10);
}

static void updateClipboardStatus(const std::wstring& walletAddress) {
    if (!GetDlgItem(g_main, ID_CLIPBOARD_STATUS)) return;
    if (!g_clipboardHasAddress) {
        setText(ID_CLIPBOARD_STATUS, L"Clipboard watch: copy a Bitcoin receiving address to compare.");
        return;
    }
    std::wstring wallet = walletAddress;
    if (wallet.empty()) {
        auto parsed = parseReceiveAddress(getText(ID_WALLET_ADDRESS));
        if (parsed.valid) wallet = parsed.address;
    }
    g_clipboardAddressMatch = !wallet.empty() && wallet == g_clipboardAddress;
    std::wstring prefix;
    if (g_clipboardAddressMatch) prefix = L"Clipboard MATCH: ";
    else if (g_soloSession) prefix = L"Clipboard differs, stop: ";
    else if (wallet.empty()) prefix = L"Clipboard (click to use): ";
    else prefix = L"Clipboard differs, click: ";
    setText(ID_CLIPBOARD_STATUS, prefix + g_clipboardAddress);
}

// Friendly palette
static const COLORREF CLR_BG     = RGB(9, 15, 26);
static const COLORREF CLR_CARD   = RGB(17, 26, 43);
static const COLORREF CLR_ACCENT = RGB(173, 151, 255);
static const COLORREF CLR_MINT   = RGB(92, 224, 201);
static const COLORREF CLR_INK    = RGB(236, 240, 255);
static const COLORREF CLR_MUTED  = RGB(163, 177, 204);
static const COLORREF CLR_BUBBLE = RGB(17, 26, 43);

static void appendLog(const std::wstring& line) {
    HWND log = GetDlgItem(g_main, ID_LOG);
    if (!log) return;
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t ts[32];
    swprintf(ts, 32, L"[%02d:%02d:%02d] ", st.wHour, st.wMinute, st.wSecond);
    std::wstring full = ts + line + L"\r\n";
    int len = GetWindowTextLengthW(log);
    if (len > 48000) {
        SendMessageW(log, EM_SETSEL, 0, len - 32000);
        SendMessageW(log, EM_REPLACESEL, FALSE, (LPARAM)L"");
        len = GetWindowTextLengthW(log);
    }
    SendMessageW(log, EM_SETSEL, len, len);
    SendMessageW(log, EM_REPLACESEL, FALSE, (LPARAM)full.c_str());
}

static void recordCommsMessage(const std::string& message) {
    SYSTEMTIME time;
    GetLocalTime(&time);
    char timestamp[32];
    snprintf(timestamp, sizeof(timestamp), "[%04u-%02u-%02u %02u:%02u:%02u] ",
        time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
    std::string line = std::string(timestamp) + message + "\r\n";
    HANDLE file = CreateFileW(g_commsLogPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD error = ERROR_SUCCESS;
    if (file == INVALID_HANDLE_VALUE) {
        error = GetLastError();
    } else {
        DWORD written = 0;
        if (!WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr))
            error = GetLastError();
        else if (written != line.size())
            error = ERROR_WRITE_FAULT;
        if (!CloseHandle(file) && error == ERROR_SUCCESS) error = GetLastError();
    }
    if (error != ERROR_SUCCESS && !g_commsLogError) {
        g_commsLogError = true;
        appendLog(L"Communications history SAVE FAILED (Windows error " + std::to_wstring(error) +
            L"): " + g_commsLogPath.wstring() + L". Some events may be missing.");
    } else if (error == ERROR_SUCCESS && g_commsLogError) {
        g_commsLogError = false;
        appendLog(L"Communications history saving resumed; earlier failed events may be missing.");
    }
}

static void loadCandidateHistory() {
    std::error_code error;
    bool exists = std::filesystem::exists(g_commsLogPath, error);
    if (error) {
        appendLog(L"Could not inspect communications history for earlier candidates.");
        return;
    }
    if (!exists) return;
    std::ifstream history(g_commsLogPath, std::ios::binary);
    if (!history) {
        appendLog(L"Could not load earlier block candidates from communications history.");
        return;
    }
    const std::string marker = "Candidate block hash: ";
    const std::string association = "Candidate reward association: ";
    std::string line;
    while (std::getline(history, line)) {
        if (line.size() >= 22 && line.compare(22, association.size(), association) == 0) {
            std::string value = line.substr(22 + association.size());
            if (!value.empty() && value.back() == '\r') value.pop_back();
            if (value.size() > 65 && value[64] == ' ') {
                std::string hash = value.substr(0, 64);
                std::wstring address(value.begin() + 65, value.end());
                if (chain_lookup::validHash(hash) && isValidBitcoinMainnetAddress(address)) {
                    auto entry = g_chainWatch.emplace(hash, ChainWatch{}).first;
                    if (entry->second.rewardAddress.empty()) entry->second.rewardAddress = address;
                }
            }
            continue;
        }
        size_t position = line.find(marker);
        if (position == std::string::npos) continue;
        std::string hash = line.substr(position + marker.size(), 64);
        if (chain_lookup::validHash(hash)) g_chainWatch.emplace(hash, ChainWatch{});
    }
    if (history.bad()) appendLog(L"Reading candidate history failed; some earlier candidates may be missing.");
}

static void setScrollingText(int id, const std::wstring& text) {
    HWND list = GetDlgItem(g_main, id);
    if (!list) return;
    std::wstring previous = getText(id);
    if (previous == text) return;
    int firstLine = static_cast<int>(SendMessageW(list, EM_GETFIRSTVISIBLELINE, 0, 0));
    LRESULT firstChar = SendMessageW(list, EM_LINEINDEX, firstLine, 0);
    DWORD selectionStart = 0, selectionEnd = 0;
    SendMessageW(list, EM_GETSEL, reinterpret_cast<WPARAM>(&selectionStart), reinterpret_cast<LPARAM>(&selectionEnd));
    std::wstring anchor;
    if (firstLine > 0 && firstChar >= 0 && static_cast<size_t>(firstChar) < previous.size()) {
        size_t start = static_cast<size_t>(firstChar);
        size_t end = previous.find_first_of(L"\r\n", start);
        anchor = previous.substr(start, std::min<size_t>(48, end == std::wstring::npos ? previous.size() - start : end - start));
    }
    std::wstring selected;
    if (selectionEnd > selectionStart && selectionEnd <= previous.size())
        selected = previous.substr(selectionStart, selectionEnd - selectionStart);
    setText(id, text);
    if (!selected.empty()) {
        size_t match = text.find(selected);
        if (match != std::wstring::npos && text.find(selected, match + 1) == std::wstring::npos)
            SendMessageW(list, EM_SETSEL, match, match + selected.size());
    }
    if (!anchor.empty()) {
        size_t match = text.find(anchor);
        if (match != std::wstring::npos) {
            LRESULT line = SendMessageW(list, EM_LINEFROMCHAR, match, 0);
            SendMessageW(list, EM_LINESCROLL, 0, line - SendMessageW(list, EM_GETFIRSTVISIBLELINE, 0, 0));
        }
    }
}

static void updateFindsDisplay() {
    if (!GetDlgItem(g_main, ID_FOUND_LIST)) return;
    std::wstring text;
    if (!g_chainWatch.empty()) {
        text += L"POSSIBLE BLOCKS - explorer reports, not proof of payout:\r\n";
        for (const auto& entry : g_chainWatch) {
            text += std::wstring(entry.first.begin(), entry.first.end()) + L"\r\n  " + entry.second.status + L"\r\n";
        }
        text += L"\r\n";
    }
    if (g_recentFinds.empty()) text += L"No shares or possible blocks submitted this session.\r\n";
    for (auto it = g_recentFinds.rbegin(); it != g_recentFinds.rend(); ++it) {
        text += it->blockCandidate ? L"Possible block" : L"Share";
        if (it->id) text += L" #" + std::to_wstring(it->id);
        text += L": ";
        if (it->outcome == SoloMiner::Find::Outcome::Accepted) text += L"accepted by pool";
        else if (it->outcome == SoloMiner::Find::Outcome::Rejected) {
            text += L"rejected by pool";
            if (!it->detail.empty()) text += L" - " + std::wstring(it->detail.begin(), it->detail.end());
        } else if (it->outcome == SoloMiner::Find::Outcome::Detected)
            text += L"found - not yet sent to pool";
        else if (it->outcome == SoloMiner::Find::Outcome::SendUnknown)
            text += g_soloSession ? L"sending - delivery not yet confirmed"
                                  : L"submission interrupted - delivery unknown";
        else text += g_soloSession ? L"waiting for pool response" : L"unconfirmed - no pool response";
        text += L"\r\n";
        if (it->blockCandidate) text += L"  Block hash: " + std::wstring(it->hash.begin(), it->hash.end()) + L"\r\n";
    }
    text += L"\r\nRecent submissions from this session (up to 200). Older events are in communications history.\r\n";
    text += g_trackBlocks ? L"\r\nExplorer checking is ON (about every 60 seconds).\r\n"
                          : L"\r\nExplorer checking is OFF. Turn it on to check possible blocks.\r\n";
    text += L"Shares are not payments. There is no live ranking of competing block attempts.";
    setScrollingText(ID_FOUND_LIST, text);
}

static void pollChainChecks() {
    if (g_chainThread.joinable() && g_chainDone.load()) {
        g_chainThread.join();
        auto found = g_chainWatch.find(g_chainOutput.hash);
        if (found != g_chainWatch.end() && found->second.rewardAddress == g_chainOutput.rewardAddress) {
            SYSTEMTIME time;
            GetLocalTime(&time);
            wchar_t timestamp[32];
            swprintf(timestamp, 32, L"%04u-%02u-%02u %02u:%02u:%02u",
                time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
            found->second.status = g_chainOutput.status + L" Checked locally at " + timestamp + L".";
            found->second.nextCheck = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        }
        g_chainDone.store(false);
        updateFindsDisplay();
    }
    if (!g_trackBlocks || g_chainThread.joinable()) return;
    auto now = std::chrono::steady_clock::now();
    auto next = std::min_element(g_chainWatch.begin(), g_chainWatch.end(), [](const auto& a, const auto& b) {
        return a.second.nextCheck < b.second.nextCheck;
    });
    if (next == g_chainWatch.end() || next->second.nextCheck > now) return;
    std::string hash = next->first;
    std::wstring recordedAddress = next->second.rewardAddress;
    std::string rewardAddress;
    for (wchar_t c : next->second.rewardAddress) rewardAddress.push_back(static_cast<char>(c));
    next->second.status = L"Checking mempool.space...";
    updateFindsDisplay();
    try {
        g_chainThread = std::thread([hash, rewardAddress, recordedAddress] {
            ChainCheckOutput output;
            output.hash = hash;
            output.rewardAddress = recordedAddress;
            try {
                auto result = chain_lookup::check(hash, rewardAddress, chain_lookup::fetchPublic);
                if (result.state == chain_lookup::Result::State::NotFound)
                    output.status = L"Not found by explorer yet; not proof of rejection.";
                else if (result.state == chain_lookup::Result::State::Orphaned)
                    output.status = L"Explorer reports this block is NOT in the best chain.";
                else {
                    output.status = L"Explorer reports block in best chain. Later blocks: " +
                        std::to_wstring(result.laterBlocks) + L" (maturity wait: " +
                        std::to_wstring(std::min<uint64_t>(result.laterBlocks, 100)) + L"/100). ";
                    output.status += result.laterBlocks >= 100
                        ? L"Maturity wait reached; verify reward address and wallet."
                        : L"Reward still needs maturity and wallet verification.";
                    if (result.coinbaseState == chain_lookup::Result::CoinbaseState::NotChecked) {
                        output.status += L" Coinbase output not checked: this candidate has no recorded session reward address.";
                    } else if (result.coinbaseState == chain_lookup::Result::CoinbaseState::NoMatchingOutput) {
                        output.status += L" Explorer-reported raw coinbase has no output script matching the address recorded for this candidate.";
                    } else if (result.coinbaseState == chain_lookup::Result::CoinbaseState::ZeroValueOutput) {
                        output.status += L" Explorer-reported coinbase matches the recorded address only for zero BTC; this is not a reward.";
                    } else if (result.coinbaseState == chain_lookup::Result::CoinbaseState::AddressMatched) {
                        uint64_t wholeCoins = result.addressAmountSats / 100000000;
                        uint64_t fractional = result.addressAmountSats % 100000000;
                        std::wstring fraction = std::to_wstring(fractional);
                        fraction.insert(fraction.begin(), 8 - fraction.size(), L'0');
                        output.status += L" Explorer-reported coinbase output(s) match the locally recorded reward address; raw txid and Merkle inclusion checked against the candidate header: " +
                            std::to_wstring(wholeCoins) + L"." + fraction +
                            L" BTC; this does not prove wallet receipt or spendability.";
                    } else {
                        output.status += L" Coinbase transaction data is unavailable; reward destination was not verified.";
                    }
                }
            } catch (const std::exception& error) {
                std::string message = error.what();
                output.status = L"Explorer check failed: " + std::wstring(message.begin(), message.end());
            }
            g_chainOutput = std::move(output);
            g_chainDone.store(true);
        });
    } catch (const std::system_error& error) {
        std::string message = error.what();
        next->second.status = L"Could not start explorer check: " + std::wstring(message.begin(), message.end());
        next->second.nextCheck = now + std::chrono::seconds(60);
        updateFindsDisplay();
    }
}

static std::wstring getText(int id) {
    HWND h = GetDlgItem(g_main, id);
    int n = GetWindowTextLengthW(h);
    std::wstring s(n + 1, L'\0');
    int copied = GetWindowTextW(h, &s[0], n + 1);
    s.resize(copied);
    return s;
}

static void setText(int id, const std::wstring& s) {
    if (getText(id) != s) SetWindowTextW(GetDlgItem(g_main, id), s.c_str());
}

static void addressFeedback(const std::wstring& message, bool valid) {
    g_addressValid = valid;
    setText(ID_ADDRESS_FEEDBACK, message);
    InvalidateRect(GetDlgItem(g_main, ID_ADDRESS_FEEDBACK), nullptr, TRUE);
}

static void updateConnection() {
    std::wstring stage;
    switch (g_phase) {
    case SoloMiner::Phase::Connecting: stage = L"CONNECTING  /  CKPool"; break;
    case SoloMiner::Phase::Authorizing: stage = L"CONNECTED  >  AUTHORIZING"; break;
    case SoloMiner::Phase::Authorized: stage = L"AUTHORIZED  >  WAITING FOR WORK"; break;
    case SoloMiner::Phase::Mining: stage = L"CONNECTED  >  AUTHORIZED  >  MINING"; break;
    case SoloMiner::Phase::Error: stage = L"CONNECTION ERROR  /  See activity log; Start Solo to retry"; break;
    default: stage = g_m.running.load() ? L"OFFLINE DEMO  /  Not connected to Bitcoin" :
        (g_addressValid ? L"ADDRESS CHECKED  /  Not connected" : L"STOPPED  /  Paste your receiving address"); break;
    }
    setText(ID_CONNECTION, stage);
}

static void replaceAddress(const std::wstring& text) {
    SendDlgItemMessageW(g_main, ID_WALLET_ADDRESS, EM_SETSEL, 0, -1);
    SendDlgItemMessageW(g_main, ID_WALLET_ADDRESS, EM_REPLACESEL, TRUE, (LPARAM)text.c_str());
}

static void validateAddress(bool normalize = false) {
    auto parsed = parseReceiveAddress(getText(ID_WALLET_ADDRESS));
    if (normalize && parsed.valid && !g_soloSession && getText(ID_WALLET_ADDRESS) != parsed.address)
        replaceAddress(parsed.address);
    addressFeedback(parsed.message, parsed.valid);
    updateClipboardStatus(parsed.valid ? parsed.address : L"");
}

static bool openClipboard() {
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (OpenClipboard(g_main)) return true;
        Sleep(20);
    }
    return false;
}

#if 0
static std::wstring trim(const std::wstring& value) {
    size_t start = 0;
    while (start < value.size() && iswspace(value[start])) ++start;
    size_t end = value.size();
    while (end > start && iswspace(value[end - 1])) --end;
    return value.substr(start, end - start);
}

static std::wstring trimQuotes(const std::wstring& value) {
    std::wstring out = trim(value);
    if (out.size() >= 2 && ((out.front() == L'"' && out.back() == L'"') ||
        (out.front() == L'\'' && out.back() == L'\''))) {
        out = out.substr(1, out.size() - 2);
    }
    return trim(out);
}

static bool runProcessCapture(const std::wstring& commandLine, std::wstring& output, DWORD timeoutMs, DWORD& exitCode) {
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &security, 0)) return false;
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
    HANDLE nullInput = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = (nullInput != INVALID_HANDLE_VALUE) ? nullInput : nullptr;
    startup.hStdOutput = writePipe;
    startup.hStdError = writePipe;

    PROCESS_INFORMATION process{};
    std::wstring mutableCommand = commandLine;
    BOOL created = CreateProcessW(
        nullptr, &mutableCommand[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
    if (nullInput != INVALID_HANDLE_VALUE) CloseHandle(nullInput);
    CloseHandle(writePipe);
    if (!created) {
        CloseHandle(readPipe);
        return false;
    }

    DWORD started = GetTickCount();
    bool timedOut = false;
    for (;;) {
        DWORD wait = WaitForSingleObject(process.hProcess, 40);
        if (wait == WAIT_OBJECT_0) break;
        if (wait == WAIT_FAILED) break;
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        DWORD elapsed = GetTickCount() - started;
        if (elapsed >= timeoutMs) {
            timedOut = true;
            break;
        }
    }
    if (timedOut) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 1000);
    }

    std::string bytes;
    bytes.reserve(4096);
    char buffer[512];
    DWORD read = 0;
    while (ReadFile(readPipe, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
        bytes.append(buffer, buffer + read);
    }
    CloseHandle(readPipe);

    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    output.clear();
    if (!bytes.empty()) {
        int wideSize = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
        if (wideSize > 0) {
            std::wstring wide(wideSize, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), &wide[0], wideSize);
            output = wide;
        } else {
            wideSize = MultiByteToWideChar(CP_ACP, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
            if (wideSize > 0) {
                std::wstring wide(wideSize, L'\0');
                MultiByteToWideChar(CP_ACP, 0, bytes.data(), static_cast<int>(bytes.size()), &wide[0], wideSize);
                output = wide;
            }
        }
    }
    return true;
}

static std::wstring singleLinePreview(const std::wstring& text, size_t maxChars = 220) {
    std::wstring out = text;
    for (wchar_t& c : out) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
    if (out.size() > maxChars) out = out.substr(0, maxChars) + L"...";
    return out;
}

static std::wstring sanitizeElectrumOutput(const std::wstring& text) {
    std::wstringstream in(text);
    std::wstring line;
    std::wstring cleaned;
    while (std::getline(in, line)) {
        std::wstring lower = line;
        std::transform(lower.begin(), lower.end(), lower.begin(),
            [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        if (lower.find(L"pyimod02_importers.py") != std::wstring::npos) continue;
        if (lower.find(L"pkg_resources is deprecated as an api") != std::wstring::npos) continue;
        if (lower.find(L"setuptools.pypa.io") != std::wstring::npos) continue;
        if (lower.find(L"slated for removal as early as") != std::wstring::npos) continue;
        std::wstring trimmed = trim(line);
        if (trimmed.empty()) continue;
        if (!cleaned.empty()) cleaned += L"\n";
        cleaned += trimmed;
    }
    return cleaned;
}

static bool runElectrumCommand(const std::wstring& args, std::wstring& output, DWORD& exitCode) {
    if (!ensureElectrumProgramPath()) {
        output = L"Electrum executable path could not be resolved.";
        exitCode = 9001;
        return false;
    }
    std::wstring command = L"\"" + g_electrumProgram + L"\" " + args;
    std::wstring rawOutput;
    bool ok = runProcessCapture(command, rawOutput, 7000, exitCode);
    output = sanitizeElectrumOutput(rawOutput);
    appendLog(L"Electrum cmd [" + args + L"] exit=" + std::to_wstring(exitCode) +
        L" | raw: " + singleLinePreview(rawOutput) +
        L" | parsed: " + singleLinePreview(output));
    return ok;
}

static bool textContainsI(const std::wstring& text, const std::wstring& token) {
    std::wstring lowerText = text;
    std::wstring lowerToken = token;
    std::transform(lowerText.begin(), lowerText.end(), lowerText.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    std::transform(lowerToken.begin(), lowerToken.end(), lowerToken.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return lowerText.find(lowerToken) != std::wstring::npos;
}

static bool startElectrumDaemonProcess() {
    if (!ensureElectrumProgramPath()) return false;
    std::wstring command = L"\"" + g_electrumProgram + L"\" daemon";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::wstring mutableCommand = command;
    BOOL created = CreateProcessW(
        nullptr, &mutableCommand[0], nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
    if (!created) return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    appendLog(L"Started Electrum daemon process for request commands.");
    Sleep(400);
    return true;
}

static bool runElectrumCommandEnsuringDaemon(const std::wstring& args, std::wstring& output, DWORD& exitCode) {
    bool ok = runElectrumCommand(args, output, exitCode);
    if (textContainsI(output, L"daemon not running")) {
        startElectrumDaemonProcess();
        ok = runElectrumCommand(args, output, exitCode);
    }
    return ok;
}

static bool readCurrentElectrumWalletPath(std::wstring& walletPath) {
    std::wstring appData = getEnvVar(L"APPDATA");
    if (appData.empty()) return false;
    std::filesystem::path configPath = std::filesystem::path(appData) / L"Electrum" / L"config";
    std::ifstream in(configPath, std::ios::binary);
    if (!in) return false;
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.empty()) return false;
    UINT codePage = CP_UTF8;
    int wideSize = MultiByteToWideChar(codePage, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (wideSize <= 0) {
        codePage = CP_ACP;
        wideSize = MultiByteToWideChar(codePage, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    }
    if (wideSize <= 0) return false;
    std::wstring text(wideSize, L'\0');
    MultiByteToWideChar(codePage, 0, bytes.data(), static_cast<int>(bytes.size()), &text[0], wideSize);
    std::wstring currentWallet;
    if (!extractFieldValue(text, L"current_wallet", currentWallet)) return false;
    if (currentWallet.empty()) return false;
    walletPath = currentWallet;
    return true;
}

static std::wstring quoteArg(const std::wstring& value) {
    std::wstring out = L"\"";
    for (wchar_t c : value) {
        if (c == L'"') out += L"\\\"";
        else out.push_back(c);
    }
    out += L"\"";
    return out;
}

static bool runElectrumWalletCommand(const std::wstring& walletPath, const std::wstring& args, std::wstring& output, DWORD& exitCode) {
    std::wstring fullArgs = L"-w " + quoteArg(walletPath) + L" " + args;
    bool ok = runElectrumCommandEnsuringDaemon(fullArgs, output, exitCode);
    if (textContainsI(output, L"wallet not loaded")) {
        std::wstring loadOutput;
        DWORD loadExit = 0;
        std::wstring loadArgs = L"-w " + quoteArg(walletPath) + L" load_wallet";
        runElectrumCommandEnsuringDaemon(loadArgs, loadOutput, loadExit);
        appendLog(L"Electrum wallet auto-load attempt exit=" + std::to_wstring(loadExit) +
            L" | parsed: " + singleLinePreview(loadOutput));
        ok = runElectrumCommandEnsuringDaemon(fullArgs, output, exitCode);
    }
    return ok;
}

static uint32_t extractMaxBcmLabelIndex(const std::wstring& text) {
    const std::wregex labelPattern(L"BCM_(\\d{7})", std::regex_constants::icase);
    uint32_t maxIndex = 0;
    for (auto it = std::wsregex_iterator(text.begin(), text.end(), labelPattern);
         it != std::wsregex_iterator(); ++it) {
        try {
            uint32_t value = static_cast<uint32_t>(std::stoul((*it)[1].str()));
            if (value > maxIndex) maxIndex = value;
        } catch (const std::exception&) {
        }
    }
    return maxIndex;
}

static uint32_t loadBcmLabelCounter() {
    std::wstring appData = getEnvVar(L"APPDATA");
    if (appData.empty()) return 0;
    std::filesystem::path file = std::filesystem::path(appData) / L"BitcoinMiner" / L"bcm_label_counter.txt";
    std::wifstream in(file);
    uint32_t value = 0;
    if (!(in >> value)) return 0;
    return value;
}

static void saveBcmLabelCounter(uint32_t value) {
    std::wstring appData = getEnvVar(L"APPDATA");
    if (appData.empty()) return;
    std::filesystem::path dir = std::filesystem::path(appData) / L"BitcoinMiner";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::path file = dir / L"bcm_label_counter.txt";
    std::wofstream out(file, std::ios::trunc);
    if (!out) return;
    out << value;
}

static std::wstring nextBcmLabel(uint32_t knownMax) {
    uint32_t stored = loadBcmLabelCounter();
    uint32_t next = (stored > knownMax ? stored : knownMax) + 1;
    saveBcmLabelCounter(next);
    wchar_t buffer[32]{};
    swprintf(buffer, std::size(buffer), L"BCM_%07u", next);
    return buffer;
}

static std::wstring unquoteJsonToken(const std::wstring& text) {
    std::wstring value = trimQuotes(text);
    std::wstring out;
    out.reserve(value.size());
    bool escape = false;
    for (wchar_t c : value) {
        if (escape) {
            if (c == L'\\' || c == L'"' || c == L'\'') out.push_back(c);
            else if (c == L'n') out.push_back(L'\n');
            else if (c == L'r') out.push_back(L'\r');
            else if (c == L't') out.push_back(L'\t');
            else out.push_back(c);
            escape = false;
        } else if (c == L'\\') {
            escape = true;
        } else out.push_back(c);
    }
    return out;
}

static bool extractFieldValue(const std::wstring& text, const std::wstring& key, std::wstring& out) {
    size_t keyPos = text.find(L"\"" + key + L"\"");
    if (keyPos == std::wstring::npos) keyPos = text.find(L"'" + key + L"'");
    if (keyPos == std::wstring::npos) return false;
    size_t colon = text.find(L':', keyPos);
    if (colon == std::wstring::npos) return false;
    size_t start = colon + 1;
    while (start < text.size() && iswspace(text[start])) ++start;
    if (start >= text.size()) return false;
    if (text[start] == L'"' || text[start] == L'\'') {
        wchar_t quote = text[start++];
        std::wstring token;
        bool escape = false;
        for (; start < text.size(); ++start) {
            wchar_t c = text[start];
            if (escape) {
                token.push_back(c);
                escape = false;
            } else if (c == L'\\') {
                token.push_back(c);
                escape = true;
            } else if (c == quote) {
                out = unquoteJsonToken(token);
                return true;
            } else token.push_back(c);
        }
        return false;
    }
    size_t end = start;
    while (end < text.size() && text[end] != L',' && text[end] != L']' && text[end] != L'}') ++end;
    out = trim(text.substr(start, end - start));
    return !out.empty();
}

static std::wstring fileNameFromPath(const std::wstring& pathValue) {
    std::filesystem::path path(pathValue);
    if (path.filename().empty()) return pathValue;
    return path.filename().wstring();
}

static bool queryElectrumWalletName(std::wstring& walletName) {
    std::wstring output;
    DWORD exitCode = 0;
    if (!runElectrumCommand(L"list_wallets", output, exitCode) || exitCode != 0) return false;
    std::wstring pathValue;
    if (extractFieldValue(output, L"path", pathValue)) {
        walletName = fileNameFromPath(pathValue);
        return !walletName.empty();
    }
    return false;
}

static bool queryElectrumLightningId(std::wstring& lightningId) {
    std::wstring output;
    DWORD exitCode = 0;
    if (!runElectrumCommand(L"nodeid", output, exitCode) || exitCode != 0) return false;
    std::wstring id = trimQuotes(output);
    if (id.size() == 66 && std::all_of(id.begin(), id.end(), [](wchar_t c) {
            return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
        })) {
        lightningId = id;
        return true;
    }
    return false;
}

static bool queryLatestElectrumRequestAddress(std::wstring& address) {
    std::wstring output;
    DWORD exitCode = 0;
    if (!runElectrumCommandEnsuringDaemon(L"list_requests --pending", output, exitCode) || exitCode != 0) return false;
    auto scoreUri = [](const std::wstring& uri) -> int64_t {
        size_t q = uri.find(L'?');
        if (q == std::wstring::npos) return 0;
        std::wstring query = uri.substr(q + 1);
        std::wstringstream ss(query);
        std::wstring pair;
        while (std::getline(ss, pair, L'&')) {
            size_t eq = pair.find(L'=');
            std::wstring key = eq == std::wstring::npos ? pair : pair.substr(0, eq);
            std::wstring value = eq == std::wstring::npos ? L"" : pair.substr(eq + 1);
            std::transform(key.begin(), key.end(), key.begin(),
                [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (key == L"time") {
                try { return std::stoll(value); }
                catch (const std::exception&) { return 0; }
            }
        }
        return 0;
    };

    int64_t bestScore = -1;
    std::wstring bestAddress;
    const std::wregex uriPattern(L"(bitcoin:[^\\s\"'<>]+)", std::regex_constants::icase);
    for (auto it = std::wsregex_iterator(output.begin(), output.end(), uriPattern);
         it != std::wsregex_iterator(); ++it) {
        std::wstring uri = (*it)[1].str();
        auto parsed = parseReceiveAddress(uri);
        if (!parsed.valid) continue;
        int64_t score = scoreUri(uri);
        if (bestAddress.empty() || score >= bestScore) {
            bestScore = score;
            bestAddress = parsed.address;
        }
    }
    if (!bestAddress.empty()) {
        address = bestAddress;
        appendLog(L"Electrum selected latest request address: " + address);
        return true;
    }

    const std::wregex addressPattern(L"(bc1[ac-hj-np-z02-9]{11,87})", std::regex_constants::icase);
    for (auto it = std::wsregex_iterator(output.begin(), output.end(), addressPattern);
         it != std::wsregex_iterator(); ++it) {
        std::wstring candidate = (*it)[1].str();
        auto parsed = parseReceiveAddress(candidate);
        if (parsed.valid) {
            address = parsed.address;
            appendLog(L"Electrum selected fallback request address: " + address);
            return true;
        }
    }
    return false;
}

static bool queryLatestElectrumRequestAddressForWallet(const std::wstring& walletPath, std::wstring& address, std::wstring& output) {
    DWORD exitCode = 0;
    output.clear();
    if (!runElectrumWalletCommand(walletPath, L"list_requests --pending", output, exitCode) || exitCode != 0) return false;
    auto scoreUri = [](const std::wstring& uri) -> int64_t {
        size_t q = uri.find(L'?');
        if (q == std::wstring::npos) return 0;
        std::wstring query = uri.substr(q + 1);
        std::wstringstream ss(query);
        std::wstring pair;
        while (std::getline(ss, pair, L'&')) {
            size_t eq = pair.find(L'=');
            std::wstring key = eq == std::wstring::npos ? pair : pair.substr(0, eq);
            std::wstring value = eq == std::wstring::npos ? L"" : pair.substr(eq + 1);
            std::transform(key.begin(), key.end(), key.begin(),
                [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (key == L"time") {
                try { return std::stoll(value); }
                catch (const std::exception&) { return 0; }
            }
        }
        return 0;
    };

    int64_t bestScore = -1;
    std::wstring bestAddress;
    const std::wregex uriPattern(L"(bitcoin:[^\\s\"'<>]+)", std::regex_constants::icase);
    for (auto it = std::wsregex_iterator(output.begin(), output.end(), uriPattern);
         it != std::wsregex_iterator(); ++it) {
        std::wstring uri = (*it)[1].str();
        auto parsed = parseReceiveAddress(uri);
        if (!parsed.valid) continue;
        int64_t score = scoreUri(uri);
        if (bestAddress.empty() || score >= bestScore) {
            bestScore = score;
            bestAddress = parsed.address;
        }
    }
    if (bestAddress.empty()) return false;
    address = bestAddress;
    appendLog(L"Electrum selected latest request address for current wallet: " + address);
    return true;
}

static bool createElectrumRequestAddress(std::wstring& address) {
    std::wstring output;
    DWORD exitCode = 0;
    if (!runElectrumCommandEnsuringDaemon(L"add_request 0", output, exitCode) || exitCode != 0) return false;
    std::wstring candidate;
    if (!extractFieldValue(output, L"address", candidate))
        extractFieldValue(output, L"URI", candidate);
    auto parsed = parseReceiveAddress(candidate);
    if (!parsed.valid) return false;
    address = parsed.address;
    appendLog(L"Electrum created new request address: " + address);
    return true;
}

static bool createLabeledElectrumRequestAddressForWallet(const std::wstring& walletPath, const std::wstring& requestsOutput, std::wstring& address) {
    uint32_t knownMax = extractMaxBcmLabelIndex(requestsOutput);
    std::wstring label = nextBcmLabel(knownMax);
    std::wstring output;
    DWORD exitCode = 0;
    std::wstring args = L"add_request 0 --memo " + quoteArg(label);
    if (!runElectrumWalletCommand(walletPath, args, output, exitCode) || exitCode != 0) return false;
    std::wstring candidate;
    if (!extractFieldValue(output, L"address", candidate))
        extractFieldValue(output, L"URI", candidate);
    auto parsed = parseReceiveAddress(candidate);
    if (!parsed.valid) return false;
    address = parsed.address;
    appendLog(L"Electrum created new on-chain request with label " + label + L": " + address);
    return true;
}

static bool launchElectrum() {
        appendLog(L"Electrum launch requested.");
        if (!ensureElectrumProgramPath() ||
            !isUsableElectrumExePath(g_electrumProgram)) {
            g_electrumProgram.clear();
            appendLog(L"Electrum executable path not yet resolved to a usable .exe.");
        }
        bool launched = false;
        if (!g_electrumProgram.empty()) {
            appendLog(L"Launching Electrum executable: " + g_electrumProgram);
            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION process{};
            std::wstring walletPath;
            std::wstring command = L"\"" + g_electrumProgram + L"\"";
            if (readCurrentElectrumWalletPath(walletPath) && std::filesystem::exists(walletPath)) {
                command += L" -w " + quoteArg(walletPath);
                appendLog(L"Electrum launch wallet hint: " + walletPath);
            }
            command += L" gui";
            std::filesystem::path exePath(g_electrumProgram);
            std::wstring workingDir = exePath.parent_path().wstring();
            BOOL created = CreateProcessW(
                g_electrumProgram.c_str(), &command[0], nullptr, nullptr, FALSE,
                0, nullptr, workingDir.empty() ? nullptr : workingDir.c_str(), &startup, &process);
            if (created) {
                CloseHandle(process.hThread);
                CloseHandle(process.hProcess);
                launched = true;
            } else {
                appendLog(L"CreateProcess failed for Electrum executable. GetLastError=" + std::to_wstring(GetLastError()));
            }
        }
        if (!launched) {
            if (MessageBoxW(g_main, L"Windows could not find Electrum. You can open Electrum "
                L"from your Start menu, or locate its installed program now.\n\n"
                L"Locate the Electrum program (.exe)? Do not select your wallet file.",
                L"Locate Electrum", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return false;
            wchar_t path[32768]{};
            OPENFILENAMEW dialog{sizeof(dialog)};
            dialog.hwndOwner = g_main;
            dialog.lpstrFilter = L"Electrum program (*.exe)\0*.exe\0";
            dialog.lpstrFile = path;
            dialog.nMaxFile = 32768;
            dialog.lpstrTitle = L"Select your installed Electrum program - not a wallet file";
            dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
            if (!GetOpenFileNameW(&dialog)) {
                if (CommDlgExtendedError()) MessageBoxW(g_main, L"Windows could not open the program picker.",
                    L"Locate Electrum", MB_ICONERROR);
                return false;
}
            g_electrumProgram = path;
            g_electrumProgram = extractExecutablePath(g_electrumProgram);
            if (!isUsableElectrumExePath(g_electrumProgram)) {
                MessageBoxW(g_main, L"Please pick Electrum's real .exe file.",
                    L"Locate Electrum", MB_ICONERROR);
                return false;
            }
            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION process{};
            std::wstring walletPath;
            std::wstring command = L"\"" + g_electrumProgram + L"\"";
            if (readCurrentElectrumWalletPath(walletPath) && std::filesystem::exists(walletPath)) {
                command += L" -w " + quoteArg(walletPath);
                appendLog(L"Electrum launch wallet hint: " + walletPath);
            }
            command += L" gui";
            std::filesystem::path exePath(g_electrumProgram);
            std::wstring workingDir = exePath.parent_path().wstring();
            BOOL created = CreateProcessW(
                g_electrumProgram.c_str(), &command[0], nullptr, nullptr, FALSE,
                0, nullptr, workingDir.empty() ? nullptr : workingDir.c_str(), &startup, &process);
            if (!created) {
                appendLog(L"CreateProcess failed for user-selected Electrum executable. GetLastError=" + std::to_wstring(GetLastError()));
                MessageBoxW(g_main, L"Windows could not start the selected program. Open Electrum manually.",
                    L"Open Electrum", MB_ICONERROR);
                return false;
            }
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
        appendLog(L"Asked Windows to launch Electrum. This app does not access the wallet.");
        return true;
    }

static bool ensureElectrumRunningWithPrompt() {
        if (isElectrumRunning()) return true;
        if (!launchElectrum()) return false;
        for (int i = 0; i < 80; ++i) {
            if (isElectrumRunning()) return true;
            Sleep(100);
        }
        MessageBoxW(g_main, L"Electrum was launched, but this app could not confirm that its window is open yet.\n"
            L"Wait for Electrum to fully open, then try again.", L"Open Electrum", MB_ICONINFORMATION);
        return false;
    }

static bool tryFetchAddressFromElectrum(std::wstring& address, std::wstring& error) {
    (void)address;
    error = L"Automatic import cannot verify the selected Electrum request. "
        L"No address was imported; copy the current on-chain request explicitly.";
    appendLog(L"Electrum sync failed: " + error);
    return false;
}

static bool importAddressFromElectrum() {
    bool wasRunning = isElectrumRunning();
    if (!ensureElectrumRunningWithPrompt()) return false;
    if (!wasRunning) {
        for (int i = 0; i < 50; ++i) {
            if (findElectrumWindow()) break;
            Sleep(100);
        }
    }
    std::wstring fetched;
    std::wstring error;
    bool fetchedOk = tryFetchAddressFromElectrum(fetched, error);
    if (!fetchedOk) {
        std::wstring message = error.empty()
            ? L"Could not auto-read an Electrum on-chain receive address. The current address was left unchanged."
            : error + L"\n\nThe current address field was left unchanged.";
        if (!error.empty() && error.find(L"Create/Restore wallet") != std::wstring::npos) {
            message = L"Electrum opened to 'Create/Restore wallet', not an opened wallet.\n\n"
                L"Open your existing Electrum wallet first, then click New from Electrum again.";
        }
        MessageBoxW(g_main, message.c_str(), L"Electrum address", MB_ICONINFORMATION);
        appendLog(L"Electrum address fetch did not return a usable receive address.");
        return false;
    }
    replaceAddress(fetched);
    validateAddress(true);
    ensureVisible(GetDlgItem(g_main, ID_WALLET_ADDRESS));
    appendLog(L"Imported an Electrum receiving address.");
    return true;
}

static void autoSyncElectrumOnLaunch() {
    if (g_userEditedAddressSinceLaunch) return;
    if (!isElectrumRunning()) { updateClipboardStatus(); return; }
    updateClipboardStatus();
}
#endif

static bool copyToClipboard(const std::wstring& text) {
    if (!openClipboard()) {
        MessageBoxW(g_main, L"Windows could not open the clipboard.", L"Clipboard", MB_ICONERROR);
        return false;
    }

    SIZE_T size = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!memory) {
        CloseClipboard();
        MessageBoxW(g_main, L"Windows could not allocate clipboard memory.", L"Clipboard", MB_ICONERROR);
        return false;
    }

    void* data = GlobalLock(memory);
    if (!data) {
        GlobalFree(memory);
        CloseClipboard();
        MessageBoxW(g_main, L"Windows could not access clipboard memory.", L"Clipboard", MB_ICONERROR);
        return false;
    }
    memcpy(data, text.c_str(), size);
    GlobalUnlock(memory);

    if (!EmptyClipboard()) {
        GlobalFree(memory);
        CloseClipboard();
        MessageBoxW(g_main, L"Windows could not clear the clipboard.", L"Clipboard", MB_ICONERROR);
        return false;
    }
    if (!SetClipboardData(CF_UNICODETEXT, memory)) {
        GlobalFree(memory);
        CloseClipboard();
        MessageBoxW(g_main, L"Windows could not copy the address.", L"Clipboard", MB_ICONERROR);
        return false;
    }
    CloseClipboard();
    return true;
}

static bool tryParseAddressLooseFromText(const std::wstring& text, std::wstring& address) {
    if (text.empty()) return false;

    auto parseClipboardText = [&](const std::wstring& text) -> bool {
        if (text.empty()) return false;

        auto parsed = parseReceiveAddress(text);
        if (parsed.valid) {
            address = parsed.address;
            return true;
        }

        const std::wregex uriPattern(L"(bitcoin:[^\\s\"'<>]+)", std::regex_constants::icase);
        bool foundUri = false;
        for (auto it = std::wsregex_iterator(text.begin(), text.end(), uriPattern);
             it != std::wsregex_iterator(); ++it) {
            foundUri = true;
            parsed = parseReceiveAddress((*it)[1].str());
            if (parsed.valid) {
                address = parsed.address;
                return true;
            }
        }
        if (foundUri) return false;

        const std::wregex bech32Pattern(L"(bc1[ac-hj-np-z02-9]{11,87})", std::regex_constants::icase);
        for (auto it = std::wsregex_iterator(text.begin(), text.end(), bech32Pattern);
             it != std::wsregex_iterator(); ++it) {
            parsed = parseReceiveAddress((*it)[1].str());
            if (parsed.valid) {
                address = parsed.address;
                return true;
            }
        }

        const std::wregex base58Pattern(L"([13][1-9A-HJ-NP-Za-km-z]{25,62})", std::regex_constants::icase);
        for (auto it = std::wsregex_iterator(text.begin(), text.end(), base58Pattern);
             it != std::wsregex_iterator(); ++it) {
            parsed = parseReceiveAddress((*it)[1].str());
            if (parsed.valid) {
                address = parsed.address;
                return true;
            }
        }
        return false;
    };
    return parseClipboardText(text);
}

static bool checkClipboardAddress() {
    auto clearClipboardAddress = []() {
        g_clipboardHasAddress = false;
        g_clipboardAddressMatch = false;
        g_clipboardAddress.clear();
        updateClipboardStatus();
    };
    if (!openClipboard()) {
        clearClipboardAddress();
        return false;
    }
    HANDLE handle = GetClipboardData(CF_UNICODETEXT);
    if (!handle) {
        CloseClipboard();
        clearClipboardAddress();
        return true;
    }
    const wchar_t* data = static_cast<const wchar_t*>(GlobalLock(handle));
    if (!data) {
        CloseClipboard();
        clearClipboardAddress();
        return false;
    }
    SIZE_T chars = GlobalSize(handle) / sizeof(wchar_t);
    size_t length = 0;
    while (length < chars && length <= 4096 && data[length] != L'\0') ++length;
    bool bounded = length < chars && length <= 4096;
    std::wstring text = bounded ? std::wstring(data, length) : std::wstring();
    GlobalUnlock(handle);
    CloseClipboard();
    if (!bounded) {
        clearClipboardAddress();
        return true;
    }
    auto parsed = parseReceiveAddress(text);
    if (!parsed.valid) {
        clearClipboardAddress();
        return true;
    }
    if (!g_clipboardHasAddress || g_clipboardAddress != parsed.address) {
        g_clipboardAddress = parsed.address;
        g_clipboardHasAddress = true;
        appendLog(L"Clipboard monitor detected a valid receiving address: " + compactAddress(parsed.address));
    }
    updateClipboardStatus();
    return true;
}

static void pollClipboardAddress() {
    DWORD sequence = GetClipboardSequenceNumber();
    if (sequence == 0 || sequence == g_clipboardSequence) return;
    if (checkClipboardAddress()) g_clipboardSequence = sequence;
}

static void pasteFromClipboard() {
    if (!openClipboard()) {
        MessageBoxW(g_main, L"Windows could not open the clipboard.", L"Clipboard", MB_ICONERROR);
        return;
    }
    HANDLE handle = GetClipboardData(CF_UNICODETEXT);
    if (!handle) {
        CloseClipboard();
        MessageBoxW(g_main, L"The clipboard does not contain text.", L"Paste address", MB_ICONWARNING);
        return;
    }
    const wchar_t* data = static_cast<const wchar_t*>(GlobalLock(handle));
    if (!data) {
        CloseClipboard();
        MessageBoxW(g_main, L"Windows could not read clipboard text.", L"Paste address", MB_ICONERROR);
        return;
    }
    SIZE_T chars = GlobalSize(handle) / sizeof(wchar_t);
    size_t length = 0;
    while (length < chars && length <= 4096 && data[length] != L'\0') ++length;
    bool bounded = length < chars && length <= 4096;
    std::wstring text = bounded ? std::wstring(data, length) : std::wstring();
    GlobalUnlock(handle);
    CloseClipboard();
    if (!bounded) {
        addressFeedback(L"Clipboard text is too large or damaged. Copy only the receiving address.", false);
        return;
    }
    auto parsed = parseReceiveAddress(text);
    if (!parsed.valid) {
        addressFeedback(parsed.message + L" Your current address was not replaced.", false);
        SetFocus(GetDlgItem(g_main, ID_WALLET_ADDRESS));
        return;
    }
    replaceAddress(parsed.address);
    addressFeedback(parsed.message, true);
    SetFocus(GetDlgItem(g_main, ID_WALLET_ADDRESS));
    SendDlgItemMessageW(g_main, ID_WALLET_ADDRESS, EM_SETSEL, 0, -1);
}

static bool getValidWalletAddress(std::wstring& address) {
    auto parsed = parseReceiveAddress(getText(ID_WALLET_ADDRESS));
    addressFeedback(parsed.message, parsed.valid);
    if (!parsed.valid) {
        SetFocus(GetDlgItem(g_main, ID_WALLET_ADDRESS));
        ensureVisible(GetDlgItem(g_main, ID_WALLET_ADDRESS));
        return false;
    }
    address = parsed.address;
    if (!g_soloSession && getText(ID_WALLET_ADDRESS) != address) replaceAddress(address);
    return true;
}

static LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                 UINT_PTR, DWORD_PTR) {
    if (msg == WM_GETDLGCODE && lp &&
        reinterpret_cast<MSG*>(lp)->message == WM_KEYDOWN &&
        reinterpret_cast<MSG*>(lp)->wParam == VK_TAB &&
        (GetDlgCtrlID(hwnd) == ID_FOUND_LIST || GetDlgCtrlID(hwnd) == ID_LOG ||
         GetDlgCtrlID(hwnd) == ID_WORKERS_LIST || GetDlgCtrlID(hwnd) == ID_SENSOR_STATUS ||
         GetDlgCtrlID(hwnd) == ID_RIG_STATUS))
        return DefSubclassProc(hwnd, msg, wp, lp) & ~(DLGC_WANTALLKEYS | DLGC_WANTTAB);
    if (msg == WM_KEYDOWN && wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
        SendMessageW(hwnd, EM_SETSEL, 0, -1);
        return 0;
    }
    if (msg == WM_PASTE && GetDlgCtrlID(hwnd) == ID_WALLET_ADDRESS) {
        if (!g_soloSession) pasteFromClipboard();
        return 0;
    }
    if (msg == WM_SETFOCUS) ensureVisible(hwnd);
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, EditProc, 1);
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK FocusProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR, DWORD_PTR tracking) {
    if (msg == WM_SETFOCUS) ensureVisible(hwnd);
    if (msg == WM_MOUSEMOVE && !tracking) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        if (TrackMouseEvent(&track)) SetWindowSubclass(hwnd, FocusProc, 2, 1);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    if (msg == WM_MOUSELEAVE) {
        SetWindowSubclass(hwnd, FocusProc, 2, 0);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    if (msg == WM_ENABLE || msg == BM_SETCHECK)
        InvalidateRect(hwnd, nullptr, FALSE);
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, FocusProc, 2);
    return DefSubclassProc(hwnd, msg, wp, lp);
}

#if 0
static void openElectrum() {
    appendLog(L"New from Electrum button clicked.");
    if (g_electrumSyncInProgress) {
        appendLog(L"Electrum sync already in progress.");
        return;
    }
    g_electrumSyncInProgress = true;
    EnableWindow(GetDlgItem(g_main, ID_WALLET_OPEN), FALSE);
    setText(ID_STATUS, L"Electrum sync in progress...");
    importAddressFromElectrum();
    EnableWindow(GetDlgItem(g_main, ID_WALLET_OPEN), TRUE);
    g_electrumSyncInProgress = false;
    if (g_soloSession) setText(ID_STATUS, L"SOLO: connected and working");
    else if (g_m.running.load()) setText(ID_STATUS, L"DEMO: practice hashing (no Bitcoin)");
    else setText(ID_STATUS, L"Ready - paste your Electrum receiving address");
}
#endif

static std::wstring ckpoolStatsUrl(const ReceiveAddress& parsed) {
    std::wstring url = L"https://stats.ckpool.org/";
    if (parsed.valid) url += L"users/" + parsed.address;
    return url;
}

static chain_lookup::Response ckpoolRequest(const std::wstring& host, const std::wstring& path, bool readBody) {
    class Handle {
        HINTERNET value;
    public:
        explicit Handle(HINTERNET handle) : value(handle) {
            if (!value) throw std::runtime_error("CKPool request failed (Windows error " +
                std::to_string(GetLastError()) + ")");
        }
        ~Handle() { WinHttpCloseHandle(value); }
        Handle(const Handle&) = delete;
        Handle& operator=(const Handle&) = delete;
        operator HINTERNET() const { return value; }
    };
    Handle session(WinHttpOpen(L"BitcoinMiner/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!WinHttpSetTimeouts(session, 3000, 3000, 3000, 3000))
        throw std::runtime_error("Could not set CKPool request timeouts");
    Handle connection(WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    Handle request(WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)))
        throw std::runtime_error("Could not disable CKPool request redirects");
    if (!WinHttpSendRequest(request, L"Cache-Control: no-cache\r\n", static_cast<DWORD>(-1),
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr))
        throw std::runtime_error("CKPool request failed (Windows error " +
            std::to_string(GetLastError()) + ")");
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        throw std::runtime_error("Could not read CKPool HTTP status");
    std::string body;
    while (readBody && status == 200) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available))
            throw std::runtime_error("Could not read CKPool response");
        if (!available) break;
        if (body.size() + available > 4 * 1024 * 1024)
            throw std::runtime_error("CKPool response is too large to check");
        size_t offset = body.size();
        body.resize(offset + available);
        DWORD received = 0;
        if (!WinHttpReadData(request, &body[offset], available, &received) || !received)
            throw std::runtime_error("Could not read CKPool response");
        body.resize(offset + received);
    }
    return {status, body};
}

using CkpoolFetch = std::function<chain_lookup::Response(const std::wstring&, const std::wstring&, bool)>;

static bool ckpoolGraphicalMissing(const std::string& body) {
    if (body.find("NEXT_HTTP_ERROR_FALLBACK;404") != std::string::npos) return true;
    size_t pos = 0;
    while ((pos = body.find("<h1", pos)) != std::string::npos) {
        size_t start = body.find('>', pos + 3);
        if (start == std::string::npos) break;
        size_t end = body.find("</h1>", start + 1);
        if (end == std::string::npos) break;
        std::string heading = body.substr(start + 1, end - start - 1);
        size_t first = heading.find_first_not_of(" \t\r\n");
        size_t last = heading.find_last_not_of(" \t\r\n");
        if (first != std::string::npos && heading.substr(first, last - first + 1) == "404 - Page Not Found")
            return true;
        pos = end + 5;
    }
    return false;
}

static CkpoolStatsChoice chooseCkpoolStats(const ReceiveAddress& parsed, const CkpoolFetch& fetch) {
    CkpoolStatsChoice choice;
    choice.address = parsed.address;
    const std::wstring path = L"/users/" + parsed.address;
    try {
        auto graphical = fetch(L"stats.ckpool.org", path, true);
        if (graphical.status == 200 && !ckpoolGraphicalMissing(graphical.body)) {
            choice.url = ckpoolStatsUrl(parsed);
            choice.notice = L"CKPool's graphical stats are available for the current receiving address.";
            return choice;
        }
        if (graphical.status == 404 || graphical.status == 200)
            choice.notice = L"CKPool's graphical stats page was not found.";
        else
            choice.notice = L"CKPool's graphical stats check returned HTTP " + std::to_wstring(graphical.status) + L".";
    } catch (const std::exception& error) {
        std::string text = error.what();
        choice.notice = L"Could not check CKPool's graphical stats: " + std::wstring(text.begin(), text.end()) + L".";
    }
    try {
        auto raw = fetch(L"raw.stats.ckpool.org", path, true);
        if (raw.status == 200) {
            auto stats = stratum::parse(raw.body);
            if (stats.type != stratum::Json::Type::Object ||
                stats.at("hashrate5m").type != stratum::Json::Type::String ||
                stats.at("shares").type != stratum::Json::Type::Number ||
                stats.at("lastshare").type != stratum::Json::Type::Number)
                throw std::runtime_error("Raw stats did not contain CKPool user statistics");
            choice.url = L"https://raw.stats.ckpool.org" + path;
            choice.notice += L" Opening raw CKPool stats instead.";
        } else if (raw.status == 404) {
            choice.error = L"Raw CKPool stats were not found for this address; the graphical page could not be opened. "
                L"This does not prove mining failed or that shares were lost.\n\n"
                L"Submission IDs and accepted/rejected responses in this app come directly from the mining service. "
                L"CKstats maintains a separate website database. Its address search at https://stats.ckpool.org/ "
                L"can add a PUBLIC website entry; this app does not register one automatically.";
        } else {
            choice.error = L"Raw CKPool stats returned HTTP " + std::to_wstring(raw.status) + L".";
        }
    } catch (const std::exception& error) {
        std::string text = error.what();
        choice.error = L"Could not check raw CKPool stats: " + std::wstring(text.begin(), text.end()) + L".";
    }
    return choice;
}

static bool openCkpoolUrl(const std::wstring& url) {
    HINSTANCE result = ShellExecuteW(g_main, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if ((INT_PTR)result <= 32) {
        appendLog(L"Windows could not open CKPool in your browser.");
        MessageBoxW(g_main, L"Windows could not open CKPool in your browser.",
            L"Open CKPool", MB_ICONERROR);
        return false;
    }
    return true;
}

static void pollCkpoolStats() {
    if (!g_ckpoolThread.joinable() || !g_ckpoolDone.load()) return;
    g_ckpoolThread.join();
    g_ckpoolDone.store(false);
    EnableWindow(GetDlgItem(g_main, ID_CKPOOL_STATS), TRUE);
    auto current = parseReceiveAddress(getText(ID_WALLET_ADDRESS));
    if (!current.valid || current.address != g_ckpoolOutput.address) {
        appendLog(L"CKPool stats check discarded because the receiving address changed.");
        return;
    }
    if (!g_ckpoolOutput.notice.empty()) appendLog(g_ckpoolOutput.notice);
    if (!g_ckpoolOutput.error.empty()) {
        appendLog(g_ckpoolOutput.error);
        MessageBoxW(g_main, g_ckpoolOutput.error.c_str(), L"CKPool stats", MB_ICONWARNING);
        return;
    }
    openCkpoolUrl(g_ckpoolOutput.url);
}

static void openCkpoolStats(const CkpoolFetch& fetch = ckpoolRequest) {
    if (g_ckpoolThread.joinable()) return;
    auto parsed = parseReceiveAddress(getText(ID_WALLET_ADDRESS));
    if (!parsed.valid) {
        if (openCkpoolUrl(ckpoolStatsUrl(parsed)))
            appendLog(L"Opened CKPool's general stats. Enter a valid receiving address for address-specific stats.");
        return;
    }
    appendLog(L"Checking CKPool stats for the current receiving address...");
    EnableWindow(GetDlgItem(g_main, ID_CKPOOL_STATS), FALSE);
    try {
        g_ckpoolThread = std::thread([parsed, fetch] {
            g_ckpoolOutput = chooseCkpoolStats(parsed, fetch);
            g_ckpoolDone.store(true);
        });
    } catch (const std::exception& error) {
        EnableWindow(GetDlgItem(g_main, ID_CKPOOL_STATS), TRUE);
        std::string text = error.what();
        std::wstring message = L"Could not start CKPool stats check: " + std::wstring(text.begin(), text.end());
        appendLog(message);
        MessageBoxW(g_main, message.c_str(), L"CKPool stats", MB_ICONERROR);
    }
}

static std::filesystem::path winningHistoryPath() {
    return nonce_db::executableDirectory() / L"winning-history.sqlite";
}

static WinningHistoryOutput readWinningHistory() {
    winning_history::History history(winningHistoryPath().wstring());
    WinningHistoryOutput output;
    output.summary = history.summary();
    if (output.summary.rows >= 1024) {
        auto records = history.recent(65536);
        if (records.empty() || records.front().height != static_cast<uint64_t>(output.summary.height) ||
            records.front().hash != output.summary.hash)
            throw std::runtime_error("Historical snapshot changed while preparing the model; retry");
        std::vector<uint32_t> nonces;
        nonces.reserve(records.size());
        for (auto it = records.rbegin(); it != records.rend(); ++it) nonces.push_back(it->nonce);
        auto model = std::make_shared<nonce_model::Model>(nonces);
        model->anchorHeight = static_cast<uint64_t>(output.summary.height);
        model->anchorHash = output.summary.hash;
        output.model = std::move(model);
    }
    return output;
}

static void displayWinningHistory() {
    if (g_winningSummary.rows) {
        setText(ID_HEADERS_STATUS, std::to_wstring(g_winningSummary.rows) +
            L" verified headers / through height " + std::to_wstring(g_winningSummary.height) +
            L". Anchored snapshot; not a full validating node.");
    } else {
        setText(ID_HEADERS_STATUS, L"No historical headers yet. Sync downloads public mainnet headers; mining does not need this database.");
    }
    if (g_winningModel) {
        const auto& model = *g_winningModel;
        std::wstringstream text;
        text << L"Train " << model.training << L" / held out " << model.heldOut
             << L"; chi2 " << std::fixed << std::setprecision(2) << model.chiSquared << L" (255 df).\r\n"
             << L"Held-out top-quarter " << model.heldOutTopQuarter << L"/" << model.heldOut
             << L" (uniform 25%). Historical bias, NOT mining advantage.";
        setText(ID_HEADERS_MODEL, text.str());
    } else {
        setText(ID_HEADERS_MODEL, L"History-ranked A/B needs 1024 verified headers. No model or predictive advantage is assumed.");
    }
    EnableWindow(GetDlgItem(g_main, ID_HEADERS_SYNC), !g_winningThread.joinable());
    EnableWindow(GetDlgItem(g_main, ID_HEADERS_IMPORT), !g_winningThread.joinable());
    EnableWindow(GetDlgItem(g_main, ID_HEADERS_CANCEL), g_winningThread.joinable());
}

static void startWinningHistory(const std::wstring& importPath = L"") {
    if (g_winningThread.joinable()) return;
    g_winningDone = false;
    g_winningCancel = false;
    g_winningProgress = 0;
    g_winningTotal = 0;
    appendLog(importPath.empty()
        ? L"Historical header sync: public HTTPS headers from bitcoin-rest.bitcoin.ninja, anchored to blockstream.info. No receiving address is sent."
        : L"Importing historical headers; checking the last height against blockstream.info over HTTPS. No receiving address is sent.");
    try {
        g_winningThread = std::thread([importPath] {
            WinningHistoryOutput output;
            try {
                winning_history::History history(winningHistoryPath().wstring());
                auto progress = [](uint64_t done, uint64_t total) {
                    g_winningProgress = done;
                    g_winningTotal = total;
                };
                if (importPath.empty()) {
                    history.sync_rest((nonce_db::executableDirectory() / L"winning-headers.bin").wstring(),
                        &g_winningCancel, progress);
                } else {
                    std::ifstream input(importPath, std::ios::binary | std::ios::ate);
                    auto bytes = input.tellg();
                    if (!input || bytes <= 0 || bytes % 80)
                        throw std::runtime_error("Header import must contain complete 80-byte headers starting at genesis");
                    uint64_t height = static_cast<uint64_t>(bytes / 80) - 1;
                    auto body = winning_history::https_get_checked(L"blockstream.info",
                        L"/api/block-height/" + std::to_wstring(height), 80, &g_winningCancel);
                    std::string anchor(body.begin(), body.end());
                    while (!anchor.empty() && (anchor.back() == '\r' || anchor.back() == '\n')) anchor.pop_back();
                    history.import_file(importPath, anchor, &g_winningCancel, progress);
                }
                output = readWinningHistory();
            } catch (const std::exception& error) {
                output.error = widenMonitor(error.what());
            }
            g_winningOutput = std::move(output);
            g_winningDone = true;
        });
        displayWinningHistory();
    } catch (const std::exception& error) {
        appendLog(L"Cannot start historical header operation: " + widenMonitor(error.what()));
        displayWinningHistory();
    }
}

static void pollWinningHistory() {
    if (g_winningThread.joinable()) {
        if (!g_winningDone.load()) {
            setText(ID_HEADERS_STATUS, L"Downloading / validating headers: " +
                std::to_wstring(g_winningProgress.load()) + L" / " + std::to_wstring(g_winningTotal.load()) +
                L". Existing committed database is unchanged until verification finishes.");
            return;
        }
        g_winningThread.join();
        g_winningDone = false;
        if (g_winningOutput.error.empty()) {
            g_winningSummary = std::move(g_winningOutput.summary);
            g_winningModel = std::move(g_winningOutput.model);
            appendLog(L"Historical database committed: " + std::to_wstring(g_winningSummary.rows) +
                L" verified headers, height " + std::to_wstring(g_winningSummary.height) +
                L", tip " + widenMonitor(g_winningSummary.hash) + L". Header validation is not full-block consensus validation.");
            if (g_soloSession)
                appendLog(L"Active mining keeps its original model; a refreshed model is used only on the next Start Solo.");
        } else {
            appendLog(L"Historical header operation did not complete: " + g_winningOutput.error);
        }
        g_winningNextSync = std::chrono::steady_clock::now() + std::chrono::minutes(10);
        displayWinningHistory();
        if (!g_winningOutput.error.empty())
            setText(ID_HEADERS_STATUS, L"Last header operation failed/cancelled: " + g_winningOutput.error);
    } else if (g_winningAuto && g_winningSummary.rows &&
               std::chrono::steady_clock::now() >= g_winningNextSync) {
        startWinningHistory();
    }
}

static void importWinningHeaders() {
    if (g_winningThread.joinable()) return;
    wchar_t file[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = g_main;
    dialog.lpstrFilter = L"Raw Bitcoin headers (*.bin;*.headers)\0*.bin;*.headers\0All files\0*.*\0";
    dialog.lpstrFile = file;
    dialog.nMaxFile = static_cast<DWORD>(std::size(file));
    dialog.lpstrTitle = L"Import headers from genesis (verified against HTTPS height anchor)";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog)) startWinningHistory(file);
    else if (CommDlgExtendedError()) appendLog(L"Windows could not open the historical-header file picker.");
}

static void queryWinningHeader() {
    uint32_t height = 0;
    if (!parseUint32Input(getText(ID_HEADERS_HEIGHT), 10, height)) {
        appendLog(L"Header lookup needs a whole-number block height.");
        SetFocus(GetDlgItem(g_main, ID_HEADERS_HEIGHT));
        return;
    }
    try {
        winning_history::History history(winningHistoryPath().wstring());
        auto record = history.at_height(height);
        std::wstringstream text;
        text << L"Stored mainnet header at height " << record.height
             << L"\n\nHash:\n" << widenMonitor(record.hash)
             << L"\nPrevious hash:\n" << widenMonitor(record.previous_hash)
             << L"\nTarget (hash must be at or below):\n" << widenMonitor(record.target)
             << L"\n\nNonce: " << record.nonce << L"\nnBits: " << std::hex << record.bits
             << std::dec << L"\nTimestamp (UTC epoch seconds): " << record.timestamp
             << L"\n\nSHA-256d and proof of work rechecked locally."
             << L"\nThis historical nonce is not reserved on another header.";
        MessageBoxW(g_main, text.str().c_str(), L"Local winning header", MB_OK | MB_ICONINFORMATION);
    } catch (const std::exception& error) {
        std::wstring message = L"Header lookup failed: " + widenMonitor(error.what());
        appendLog(message);
        MessageBoxW(g_main, message.c_str(), L"Local winning header", MB_OK | MB_ICONWARNING);
    }
}

static std::wstring groupNumber(unsigned long long v) {
    std::wstring s = std::to_wstring(v);
    std::wstring out;
    int cnt = 0;
    for (auto it = s.rbegin(); it != s.rend(); ++it) {
        if (cnt && cnt % 3 == 0) out += L',';
        out += *it; cnt++;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

static std::wstring formatRate(double hps) {
    std::wstringstream ss;
    ss << std::fixed << std::setprecision(2);
    if (hps >= 1e9)      ss << (hps / 1e9) << L" GH/s";
    else if (hps >= 1e6) ss << (hps / 1e6) << L" MH/s";
    else if (hps >= 1e3) ss << (hps / 1e3) << L" kH/s";
    else                 ss << hps << L" H/s";
    return ss.str();
}

// Build the 80-byte header template from the UI fields (nonce left at 0).
static bool buildHeader(uint8_t header[80], std::wstring& err) {
    memset(header, 0, 80);

    // version (decimal) LE
    uint32_t version, t, bits, nonce;
    struct NumberField { int id; unsigned base; uint32_t* value; const wchar_t* name; };
    const NumberField fields[] = {
        {ID_VERSION, 10, &version, L"Version"}, {ID_TIME, 10, &t, L"Timestamp"},
        {ID_BITS, 16, &bits, L"nBits"}, {ID_STARTNONCE, 10, &nonce, L"Start nonce"}
    };
    for (const auto& field : fields) {
        if (!parseUint32Input(getText(field.id), field.base, *field.value)) {
            err = std::wstring(field.name) + L" must be a whole 32-bit unsigned number" +
                (field.base == 16 ? L" in hexadecimal (without 0x)." : L" between 0 and 4294967295.");
            SetFocus(GetDlgItem(g_main, field.id));
            ensureVisible(GetDlgItem(g_main, field.id));
            return false;
        }
    }
    header[0] = version & 0xff; header[1] = (version >> 8) & 0xff;
    header[2] = (version >> 16) & 0xff; header[3] = (version >> 24) & 0xff;

    // prev hash (hex, big-endian display) -> reversed into header
    std::vector<uint8_t> prev;
    if (!hexToBytes(getText(ID_PREV), prev) || prev.size() != 32) { err = L"Previous hash must be 32 bytes of hex."; return false; }
    for (int i = 0; i < 32; i++) header[4 + i] = prev[31 - i];

    // merkle root (hex, big-endian display) -> reversed into header
    std::vector<uint8_t> mk;
    if (!hexToBytes(getText(ID_MERKLE), mk) || mk.size() != 32) { err = L"Merkle root must be 32 bytes of hex."; return false; }
    for (int i = 0; i < 32; i++) header[36 + i] = mk[31 - i];

    // time (decimal) LE
    header[68] = t & 0xff; header[69] = (t >> 8) & 0xff;
    header[70] = (t >> 16) & 0xff; header[71] = (t >> 24) & 0xff;

    // bits (hex) LE
    try { stratum::compactTarget(bits); }
    catch (const std::runtime_error&) { err = L"nBits encodes a zero, negative or overflowing target."; return false; }
    header[72] = bits & 0xff; header[73] = (bits >> 8) & 0xff;
    header[74] = (bits >> 16) & 0xff; header[75] = (bits >> 24) & 0xff;

    return true;
}

// ---------------------------------------------------------------------------
// Worker thread
// ---------------------------------------------------------------------------
static void worker(int idx, int nthreads) {
    uint8_t header[80];
    memcpy(header, g_m.headerTemplate, 80);
    uint8_t hash[32], be[32];
    unsigned long long local = 0;
    uint8_t localBest[32];
    bool haveLocalBest = false;

    // The Bitcoin header nonce is a fixed 32-bit field. To avoid stopping at
    // 2^32 on a 64-bit machine, we search a 64-bit index: the low 32 bits are
    // the header nonce; the high bits perturb the merkle-root field for demo
    // puzzles only. Solo mining instead rebuilds the actual coinbase/merkle root.
    uint32_t curExtra = 0;  // header already holds extraNonce 0

    for (unsigned long long i = g_m.startIndex + (unsigned long long)idx;
         ; i += (unsigned long long)nthreads) {
        if (g_m.found.load(std::memory_order_relaxed) || !g_m.running.load(std::memory_order_relaxed))
            break;

        uint32_t nonce = (uint32_t)(i & 0xffffffffULL);
        uint32_t extra = (uint32_t)(i >> 32);

        if (extra != curExtra) {
            curExtra = extra;
            header[36] = g_m.headerTemplate[36] ^ (uint8_t)(extra & 0xff);
            header[37] = g_m.headerTemplate[37] ^ (uint8_t)((extra >> 8) & 0xff);
            header[38] = g_m.headerTemplate[38] ^ (uint8_t)((extra >> 16) & 0xff);
            header[39] = g_m.headerTemplate[39] ^ (uint8_t)((extra >> 24) & 0xff);
        }

        header[76] = nonce & 0xff;
        header[77] = (nonce >> 8) & 0xff;
        header[78] = (nonce >> 16) & 0xff;
        header[79] = (nonce >> 24) & 0xff;

        sha256d80(header, hash);
        for (int j = 0; j < 32; j++) be[j] = hash[31 - j];
        local++;

        if (!haveLocalBest || cmpBE(be, localBest) < 0) {
            memcpy(localBest, be, 32);
            haveLocalBest = true;
        }

        bool ok;
        if (g_m.mode == 0) ok = leadingZeroBits(be) >= g_m.leadBits;
        else               ok = cmpBE(be, g_m.target) <= 0;

        if (ok) {
            bool expected = false;
            if (g_m.found.compare_exchange_strong(expected, true)) {
                g_m.foundNonce.store(nonce);
                g_m.foundExtra.store(extra);
                std::lock_guard<std::mutex> lk(g_m.bestMtx);
                memcpy(g_m.foundHashBE, be, 32);
                memcpy(g_m.best, be, 32);
                g_m.hasBest = true;
            }
            break;
        }

        if ((local & 0xffff) == 0) {
            g_m.hashes.fetch_add(0x10000, std::memory_order_relaxed);
            g_m.lastIndex.store(i, std::memory_order_relaxed);
            local = 0;
            std::lock_guard<std::mutex> lk(g_m.bestMtx);
            if (!g_m.hasBest || cmpBE(localBest, g_m.best) < 0) {
                memcpy(g_m.best, localBest, 32);
                g_m.hasBest = true;
            }
        }
    }

    if (local) g_m.hashes.fetch_add(local, std::memory_order_relaxed);
    if (haveLocalBest) {
        std::lock_guard<std::mutex> lk(g_m.bestMtx);
        if (!g_m.hasBest || cmpBE(localBest, g_m.best) < 0) {
            memcpy(g_m.best, localBest, 32);
            g_m.hasBest = true;
        }
    }
}

static void joinAll() {
    for (auto& t : g_m.threads) if (t.joinable()) t.join();
    g_m.threads.clear();
}

static void syncControls() {
    bool active = g_soloSession || g_m.running.load();
    bool historyMode = SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (historyMode && !g_historyForcesFullCycle) {
        g_savedFullCycle = SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_GETCHECK, 0, 0) == BST_CHECKED;
        SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_SETCHECK, BST_CHECKED, 0);
        g_historyForcesFullCycle = true;
    } else if (!historyMode && g_historyForcesFullCycle) {
        SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_SETCHECK, g_savedFullCycle ? BST_CHECKED : BST_UNCHECKED, 0);
        g_historyForcesFullCycle = false;
    }
    const int locked[] = {ID_VERSION, ID_TIME, ID_PREV, ID_MERKLE, ID_BITS, ID_STARTNONCE,
        ID_MODE_LEAD, ID_MODE_TARGET, ID_LEADBITS, ID_START, ID_START_SOLO,
        ID_VERIFY, ID_RESET, ID_CPU_THREADS, ID_GPU_ENABLE, ID_GPU_DEVICE,
        ID_SOLO_NONCE_RANDOM, ID_SOLO_NONCE_FIXED, ID_SOLO_STARTNONCE,
        ID_NONCE_GENESIS, ID_NONCE_CLOCK, ID_NONCE_HISTORY, ID_FULL_CYCLE, ID_QUICK_WORK,
        ID_SOLVER_ENABLE, ID_HISTORY_PARALLEL};
    for (int id : locked) EnableWindow(GetDlgItem(g_main, id), !active);
    for (size_t i = 0; i < g_threadPresets.size(); ++i) {
        HWND button = GetDlgItem(g_main, ID_THREAD_FIRST + static_cast<int>(i));
        EnableWindow(button, !active);
        InvalidateRect(button, nullptr, FALSE);
    }
    SendDlgItemMessageW(g_main, ID_WALLET_ADDRESS, EM_SETREADONLY, g_soloSession, 0);
    EnableWindow(GetDlgItem(g_main, ID_WALLET_PASTE), !g_soloSession);
    EnableWindow(GetDlgItem(g_main, ID_CLEAR_STATS), !active);
    EnableWindow(GetDlgItem(g_main, ID_STOP), active);
    if (!active) {
        bool target = SendDlgItemMessageW(g_main, ID_MODE_TARGET, BM_GETCHECK, 0, 0) == BST_CHECKED;
        EnableWindow(GetDlgItem(g_main, ID_LEADBITS), !target);
        EnableWindow(GetDlgItem(g_main, ID_GPU_ENABLE), !g_gpuDevices.empty());
        EnableWindow(GetDlgItem(g_main, ID_GPU_DEVICE), !g_gpuDevices.empty() &&
            SendDlgItemMessageW(g_main, ID_GPU_ENABLE, BM_GETCHECK, 0, 0) == BST_CHECKED);
        bool fixedNonce = SendDlgItemMessageW(g_main, ID_SOLO_NONCE_FIXED, BM_GETCHECK, 0, 0) == BST_CHECKED;
        EnableWindow(GetDlgItem(g_main, ID_SOLO_STARTNONCE), fixedNonce);
        EnableWindow(GetDlgItem(g_main, ID_FULL_CYCLE), !historyMode);
    }
    setText(ID_CLEAR_ADDRESS, g_soloSession ? L"Stop && clear" : L"&Clear address");
    setText(ID_HARDWARE_HINT, active ? L"Stop to change" : L"Solo options");
    const wchar_t* optionCaption = L"Mining options";
    if (g_nonceOptionsExpanded) optionCaption = L"Hide options";
    else if (SendDlgItemMessageW(g_main, ID_SOLVER_ENABLE, BM_GETCHECK, 0, 0) == BST_CHECKED)
        optionCaption = L"Options: solver";
    else if (SendDlgItemMessageW(g_main, ID_NONCE_GENESIS, BM_GETCHECK, 0, 0) == BST_CHECKED)
        optionCaption = L"Options: genesis";
    else if (SendDlgItemMessageW(g_main, ID_NONCE_CLOCK, BM_GETCHECK, 0, 0) == BST_CHECKED)
        optionCaption = L"Options: clock";
    else if (SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_GETCHECK, 0, 0) == BST_CHECKED)
        optionCaption = SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_GETCHECK, 0, 0) == BST_CHECKED
            ? L"Options: parallel" : L"Options: history";
    else if (SendDlgItemMessageW(g_main, ID_SOLO_NONCE_FIXED, BM_GETCHECK, 0, 0) == BST_CHECKED)
        optionCaption = L"Options: fixed";
    else optionCaption = L"Options: random";
    setText(ID_NONCE_OPTIONS, optionCaption);
    setText(ID_START_SOLO, g_phase == SoloMiner::Phase::Error ? L"Retry &Solo" : L"Start &Solo");
    updateConnection();
}

static void resetRates() {
    g_rateHistory.clear();
    g_rateTime = std::chrono::steady_clock::now();
    g_previousCpuHashes = g_previousGpuHashes = 0;
    setText(ID_CPU_RATE, L"0 H/s");
    setText(ID_GPU_RATE, L"0 H/s");
    setText(ID_HASHRATE, L"0 H/s");
    InvalidateRect(g_main, &g_graph, FALSE);
}

static void sampleRates(uint64_t cpu, uint64_t gpu, std::chrono::steady_clock::time_point now) {
    double seconds = std::chrono::duration<double>(now - g_rateTime).count();
    if (seconds < 1) return;
    double cpuRate = cpu >= g_previousCpuHashes ? (cpu - g_previousCpuHashes) / seconds : 0;
    double gpuRate = gpu >= g_previousGpuHashes ? (gpu - g_previousGpuHashes) / seconds : 0;
    setText(ID_CPU_RATE, formatRate(cpuRate));
    setText(ID_GPU_RATE, formatRate(gpuRate));
    setText(ID_HASHRATE, formatRate(cpuRate + gpuRate));
    g_rateHistory.push_back(cpuRate + gpuRate);
    if (g_rateHistory.size() > 60) g_rateHistory.pop_front();
    g_rateTime = now;
    g_previousCpuHashes = cpu;
    g_previousGpuHashes = gpu;
    InvalidateRect(g_main, &g_graph, FALSE);
}

static std::wstring formatSoloCounters(const SoloMiner::Snapshot& state) {
    uint64_t responses = state.accepted + state.rejected;
    std::wstring pendingLabel = (state.phase == SoloMiner::Phase::Stopped || state.phase == SoloMiner::Phase::Error)
        ? L"unconfirmed"
        : L"pending";
    return L"Submissions: " + groupNumber(state.submitted) +
        L" | responses: " + groupNumber(responses) +
        L" | accepted: " + groupNumber(state.accepted) +
        L" | rejected: " + groupNumber(state.rejected) +
        L" | " + pendingLabel + L": " + groupNumber(state.pending) +
        L" (not payments)";
}

static std::wstring formatBlockWinStatus(const SoloMiner::Snapshot& state) {
    if (state.blockCandidateAccepted > 0) {
        g_blockStatusTone = BlockStatusTone::Green;
        return L"BLOCK CANDIDATE ACCEPTED by service - verify on explorer; not a confirmed payout.";
    }
    if (state.blockCandidates > 0) {
        for (auto it = state.finds.rbegin(); it != state.finds.rend(); ++it) {
            if (!it->blockCandidate) continue;
            if (it->outcome == SoloMiner::Find::Outcome::Detected) {
                g_blockStatusTone = BlockStatusTone::Yellow;
                return L"POSSIBLE BLOCK FOUND - not yet sent; see Finds and activity log.";
            }
            if (it->outcome == SoloMiner::Find::Outcome::SendUnknown) {
                g_blockStatusTone = BlockStatusTone::Yellow;
                bool stopped = state.phase == SoloMiner::Phase::Stopped || state.phase == SoloMiner::Phase::Error;
                return stopped ? L"POSSIBLE BLOCK - submission interrupted; delivery unknown. See Finds."
                               : L"POSSIBLE BLOCK - sending; delivery not yet confirmed. See Finds.";
            }
        }
        uint64_t pending = state.blockCandidates > state.blockCandidateResponses
            ? (state.blockCandidates - state.blockCandidateResponses)
            : 0;
        if (pending) {
            g_blockStatusTone = BlockStatusTone::Yellow;
            bool stopped = state.phase == SoloMiner::Phase::Stopped || state.phase == SoloMiner::Phase::Error;
            return stopped ? L"BLOCK CANDIDATE UNCONFIRMED - verify independently."
                           : L"BLOCK CANDIDATE SENT - waiting for service response.";
        }
        g_blockStatusTone = BlockStatusTone::Red;
        return L"BLOCK CANDIDATE REJECTED by service - see activity log.";
    }
    if (state.phase != SoloMiner::Phase::Mining &&
        state.phase != SoloMiner::Phase::Authorized &&
        state.phase != SoloMiner::Phase::Authorizing &&
        state.phase != SoloMiner::Phase::Connecting) {
        g_blockStatusTone = BlockStatusTone::Neutral;
        return L"BLOCK WIN STATUS: idle (start Solo to evaluate real network candidates)";
    }
    g_blockStatusTone = BlockStatusTone::Red;
    return L"BLOCK WIN STATUS: RED - no network-target candidate yet. Shares/accepts alone are not block wins.";
}

static std::wstring formatComms(const SoloMiner::Snapshot& state) {
    bool stopped = state.phase == SoloMiner::Phase::Stopped || state.phase == SoloMiner::Phase::Error;
    return std::wstring(stopped ? L"Comms off: sent " : L"Comms: sent ") +
        groupNumber(state.bytesSent) + L" B | received " + groupNumber(state.bytesReceived) + L" B";
}

static std::wstring formatCommsDetail(const SoloMiner::Snapshot& state) {
    std::wstring receive = L"none yet";
    bool stopped = state.phase == SoloMiner::Phase::Stopped || state.phase == SoloMiner::Phase::Error;
    if (state.lastReceive != std::chrono::steady_clock::time_point{} && stopped) {
        receive = L"before stop";
    } else if (state.lastReceive != std::chrono::steady_clock::time_point{}) {
        auto age = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - state.lastReceive).count();
        receive = std::to_wstring(std::max<int64_t>(0, age)) + L"s ago";
    }
    return L"Last RX: " + receive + L" | jobs: " + groupNumber(state.jobs) +
        (state.candidateJournalFailed ? L" | BLOCK HISTORY SAVE FAILED"
         : g_commsLogError ? L" | LOG SAVE FAILED" : L"");
}

static void monitorAlert(const std::wstring& message) {
    appendLog(L"MONITOR ALERT: " + message);
    MessageBeep(MB_ICONEXCLAMATION);
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = g_main;
    icon.uID = 1;
    icon.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    icon.uFlags = NIF_ICON | NIF_TIP;
    wcsncpy(icon.szTip, L"Bitcoin Miner monitoring", std::size(icon.szTip) - 1);
    if (!g_trayAdded) g_trayAdded = Shell_NotifyIconW(NIM_ADD, &icon) != FALSE;
    if (g_trayAdded) {
        icon.uFlags = NIF_INFO;
        icon.dwInfoFlags = NIIF_WARNING;
        wcsncpy(icon.szInfoTitle, L"Bitcoin Miner", std::size(icon.szInfoTitle) - 1);
        wcsncpy(icon.szInfo, message.c_str(), std::size(icon.szInfo) - 1);
        if (Shell_NotifyIconW(NIM_MODIFY, &icon)) return;
        g_trayAdded = false;
    }
    appendLog(L"Windows notification could not be displayed; the alert remains in the activity log.");
}

static std::wstring widenMonitor(const std::string& value) {
    if (value.empty()) return L"";
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (!size) return L"[invalid UTF-8]";
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), &result[0], size);
    return result;
}

static void updateSensors() {
    if (!g_sensors) return;
    auto reading = g_sensors->read();
    std::wstring text;
    bool cpuAvailable = g_libreEnabled && std::any_of(g_libreSensors.begin(), g_libreSensors.end(),
        [](const sensor_monitor::LibreSensor& sensor) { return sensor.cpu; });
    if (!cpuAvailable) text += L"CPU temperature / power: unavailable (enable Libre sensors if installed)\r\n";
    if (!reading.error.empty()) text += L"GPU sensors: " + widenMonitor(reading.error) + L"\r\n";
    for (const auto& gpu : reading.gpus) {
        std::wostringstream line;
        line << widenMonitor(gpu.name) << L": temperature ";
        if (gpu.temperatureAvailable) line << gpu.temperatureC << L" C";
        else line << L"unavailable (NVML error " << gpu.temperatureError << L")";
        line << L" | GPU power ";
        if (gpu.powerAvailable) line << std::fixed << std::setprecision(1) << gpu.powerMilliwatts / 1000.0 << L" W";
        else line << L"unavailable (NVML error " << gpu.powerError << L")";
        text += line.str() + L"\r\n";
    }
    if (g_libreEnabled) {
        if (!g_libreError.empty()) text += L"Libre sensors: " + widenMonitor(g_libreError) + L"\r\n";
        else if (g_libreSensors.empty()) text += L"Libre sensors: waiting for first check\r\n";
        for (const auto& sensor : g_libreSensors) {
            std::wostringstream line;
            line << L"Libre " << widenMonitor(sensor.hardware) << L" / " << widenMonitor(sensor.name)
                << L": " << std::fixed << std::setprecision(1) << sensor.value << L" " << widenMonitor(sensor.unit);
            text += line.str() + L"\r\n";
        }
    }
    setScrollingText(ID_SENSOR_STATUS, text);
}

static void toggleLibreSensors() {
    if (!g_libreConfigAvailable || !g_monitorHistory) {
        MessageBoxW(g_main, L"Sensor settings are unavailable; see the activity log.", L"Libre sensors", MB_ICONERROR);
        return;
    }
    bool enable = !g_libreEnabled;
    if (enable && MessageBoxW(g_main,
        L"Read CPU/GPU sensors from Libre Hardware Monitor at 127.0.0.1:8085?\n\n"
        L"Libre must already be running with its web server enabled without authentication. "
        L"Its server can also expose controls: bind it to localhost only, not the public network. "
        L"Bitcoin Miner reads metrics only and sends no wallet information.",
        L"Libre sensors", MB_OKCANCEL | MB_ICONINFORMATION | MB_DEFBUTTON2) != IDOK) return;
    try {
        rig_monitor::saveText(g_monitorHistory->path() / L"libre-sensors.txt", enable ? "enabled\n" : "disabled\n");
    } catch (const std::exception& error) {
        std::wstring message = L"Could not save sensor setting: " + widenMonitor(error.what());
        appendLog(message);
        MessageBoxW(g_main, message.c_str(), L"Libre sensors", MB_ICONERROR);
        return;
    }
    g_libreEnabled = enable;
    g_libreSensors.clear();
    g_libreError.clear();
    g_libreNext = {};
    setText(ID_LIBRE_TOGGLE, enable ? L"Disable Libre sensors" : L"Use Libre sensors");
    updateSensors();
}

static void pollLibre() {
    if (g_libreThread.joinable() && g_libreDone.load()) {
        g_libreThread.join();
        g_libreDone.store(false);
        if (g_libreEnabled) {
            g_libreSensors = std::move(g_libreOutput);
            g_libreError = std::move(g_libreOutputError);
            updateSensors();
        }
    }
    if (!g_libreEnabled || g_libreThread.joinable() || std::chrono::steady_clock::now() < g_libreNext) return;
    g_libreNext = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    try {
        g_libreThread = std::thread([] {
            g_libreOutput.clear();
            g_libreOutputError.clear();
            try { g_libreOutput = sensor_monitor::readLibre(); }
            catch (const std::exception& error) { g_libreOutputError = error.what(); }
            g_libreDone.store(true);
        });
    } catch (const std::system_error& error) {
        g_libreError = std::string("Could not start sensor polling: ") + error.what();
        appendLog(L"Libre sensor polling failed: " + widenMonitor(error.what()));
        updateSensors();
    }
}

static void updateRigDisplay() {
    std::wstring text;
    if (!g_rigConfigAvailable) text = L"Rig configuration unavailable; see activity log.";
    else if (g_rigs.empty()) text = L"No rigs added. Add one later using its IPv4 address and API port.";
    for (const auto& endpoint : g_rigs) {
        std::wstring label = widenMonitor(endpoint.address) + L":" + std::to_wstring(endpoint.port);
        auto found = std::find_if(g_rigReadings.begin(), g_rigReadings.end(),
            [&](const rig_monitor::Reading& reading) { return reading.endpoint == endpoint; });
        if (found == g_rigReadings.end()) { text += label + L" - waiting for first check\r\n"; continue; }
        auto age = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - found->checked).count();
        std::wstring freshness = L" (checked " + std::to_wstring(std::max<int64_t>(0, age)) + L"s ago)";
        if (!found->error.empty()) {
            text += label + L" - unavailable: " + widenMonitor(found->error) + freshness + L"\r\n";
            continue;
        }
        text += label + L" - online" + freshness + L" | ";
        text += found->rate >= 0 ? formatRate(found->rate) : L"rate unavailable";
        std::wostringstream counters;
        counters << std::fixed << std::setprecision(0);
        if (found->accepted >= 0) counters << L" | accepted " << found->accepted;
        if (found->rejected >= 0) counters << L" | rejected " << found->rejected;
        text += counters.str();
        text += L"\r\n";
        if (!found->deviceError.empty()) text += L"  Device details unavailable: " + widenMonitor(found->deviceError) + L"\r\n";
        for (const auto& device : found->devices) {
            std::wostringstream line;
            line << L"  " << widenMonitor(device.name);
            if (!device.status.empty()) line << L" (" << widenMonitor(device.status) << L")";
            if (device.rate >= 0) line << L" | " << formatRate(device.rate);
            if (device.temperature >= 0) line << L" | temperature reported: " << device.temperature << L" C";
            if (device.watts >= 0) line << L" | power reported: " << device.watts << L" W";
            text += line.str() + L"\r\n";
        }
    }
    setScrollingText(ID_RIG_STATUS, text);
}

static void refreshRigSelector() {
    SendDlgItemMessageW(g_main, ID_RIG_SELECT, CB_RESETCONTENT, 0, 0);
    for (const auto& endpoint : g_rigs) {
        std::wstring text = widenMonitor(endpoint.address) + L":" + std::to_wstring(endpoint.port);
        SendDlgItemMessageW(g_main, ID_RIG_SELECT, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }
    if (!g_rigs.empty()) SendDlgItemMessageW(g_main, ID_RIG_SELECT, CB_SETCURSEL, 0, 0);
    updateRigDisplay();
}

static bool saveRigs(const std::vector<rig_monitor::Endpoint>& endpoints) {
    if (!g_rigConfigAvailable || !g_monitorHistory) {
        MessageBoxW(g_main, L"Rig configuration is unavailable; see the activity log.", L"Remote rigs", MB_ICONERROR);
        return false;
    }
    try {
        rig_monitor::save(g_monitorHistory->path() / L"rigs.csv", endpoints);
        return true;
    } catch (const std::exception& error) {
        std::wstring message = L"Could not save rigs: " + widenMonitor(error.what());
        appendLog(message);
        MessageBoxW(g_main, message.c_str(), L"Remote rigs", MB_ICONERROR);
        return false;
    }
}

static void addRig() {
    auto address = getText(ID_RIG_ADDRESS), port = getText(ID_RIG_PORT);
    rig_monitor::Endpoint endpoint;
    for (wchar_t c : address) {
        if (c > 127) { MessageBoxW(g_main, L"Enter an IPv4 address.", L"Remote rigs", MB_ICONERROR); return; }
        endpoint.address.push_back(static_cast<char>(c));
    }
    if (port.empty() || port.size() > 5 || !std::all_of(port.begin(), port.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) {
        MessageBoxW(g_main, L"Enter a port from 1 to 65535.", L"Remote rigs", MB_ICONERROR);
        return;
    }
    endpoint.port = static_cast<unsigned>(std::stoul(port));
    if (!rig_monitor::valid(endpoint) || g_rigs.size() >= 16 ||
        std::find(g_rigs.begin(), g_rigs.end(), endpoint) != g_rigs.end()) {
        MessageBoxW(g_main, L"Enter a valid, unique IPv4 address and port (up to 16 rigs).", L"Remote rigs", MB_ICONERROR);
        return;
    }
    auto next = g_rigs;
    next.push_back(endpoint);
    if (!saveRigs(next)) return;
    g_rigs = std::move(next);
    setText(ID_RIG_ADDRESS, L"");
    refreshRigSelector();
    g_rigNext = {};
}

static void removeRig() {
    LRESULT selected = SendDlgItemMessageW(g_main, ID_RIG_SELECT, CB_GETCURSEL, 0, 0);
    if (selected == CB_ERR || static_cast<size_t>(selected) >= g_rigs.size()) return;
    if (MessageBoxW(g_main, L"Remove this rig from monitoring? This does not change the rig.",
        L"Remote rigs", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    auto next = g_rigs;
    auto removed = next[static_cast<size_t>(selected)];
    next.erase(next.begin() + selected);
    if (!saveRigs(next)) return;
    g_rigs = std::move(next);
    g_rigReadings.erase(std::remove_if(g_rigReadings.begin(), g_rigReadings.end(),
        [&](const rig_monitor::Reading& reading) { return reading.endpoint == removed; }), g_rigReadings.end());
    refreshRigSelector();
}

static void pollRigs() {
    if (g_rigThread.joinable() && g_rigDone.load()) {
        g_rigThread.join();
        g_rigDone.store(false);
        for (const auto& reading : g_rigOutput) {
            if (std::find(g_rigs.begin(), g_rigs.end(), reading.endpoint) == g_rigs.end()) continue;
            auto previous = std::find_if(g_rigReadings.begin(), g_rigReadings.end(),
                [&](const rig_monitor::Reading& item) { return item.endpoint == reading.endpoint; });
            bool wasFailed = previous != g_rigReadings.end() && !previous->error.empty();
            if (!reading.error.empty() && !wasFailed)
                monitorAlert(L"Remote rig " + widenMonitor(reading.endpoint.address) + L":" +
                    std::to_wstring(reading.endpoint.port) + L" is unavailable: " + widenMonitor(reading.error));
            else if (reading.error.empty() && wasFailed)
                appendLog(L"Remote rig " + widenMonitor(reading.endpoint.address) + L" is responding again.");
            if (previous == g_rigReadings.end()) g_rigReadings.push_back(reading);
            else *previous = reading;
        }
        updateRigDisplay();
    }
    if (g_rigThread.joinable() || g_rigs.empty() || std::chrono::steady_clock::now() < g_rigNext) return;
    auto endpoints = g_rigs;
    g_rigNext = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    g_rigCancel.store(false);
    try {
        g_rigThread = std::thread([endpoints] {
            std::vector<rig_monitor::Reading> output;
            for (const auto& endpoint : endpoints) {
                if (g_rigCancel.load()) break;
                output.push_back(rig_monitor::poll(endpoint));
            }
            g_rigOutput = std::move(output);
            g_rigDone.store(true);
        });
    } catch (const std::system_error& error) {
        appendLog(L"Remote rig polling could not start: " + widenMonitor(error.what()));
    }
}

static void updateHistoryGraph() {
    if (!g_monitorHistory) {
        setText(ID_HISTORY_LABEL, L"History unavailable - see activity log.");
        g_historyBuckets.clear();
    } else {
        LRESULT selection = SendDlgItemMessageW(g_main, ID_HISTORY_RANGE, CB_GETCURSEL, 0, 0);
        int64_t span = selection == 1 ? 24 * 60 * 60 : selection == 2 ? monitor_history::retentionSeconds : 60 * 60;
        g_historyBuckets = monitor_history::buckets(g_monitorHistory->data(), monitor_history::now(), span, 60);
        double peak = 0;
        bool hasSamples = false;
        for (double value : g_historyBuckets) if (std::isfinite(value)) {
            peak = std::max(peak, value);
            hasSamples = true;
        }
        setText(ID_HISTORY_LABEL, g_historyError ? L"History SAVE FAILED - see activity log." : hasSamples
            ? L"CPU + GPU sample averages | peak " + formatRate(peak) + L" | gaps: no sample"
            : L"CPU + GPU history | no samples in this period");
    }
    InvalidateRect(g_main, &g_historyGraph, FALSE);
}

static void exportMonitoringHistory() {
    if (!g_monitorHistory) {
        MessageBoxW(g_main, L"Mining history is unavailable; see the activity log.", L"Export history", MB_ICONERROR);
        return;
    }
    wchar_t file[MAX_PATH] = L"bitcoin-mining-history.csv";
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = g_main;
    dialog.lpstrFilter = L"CSV files (*.csv)\0*.csv\0All files (*.*)\0*.*\0";
    dialog.lpstrFile = file;
    dialog.nMaxFile = MAX_PATH;
    dialog.lpstrDefExt = L"csv";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&dialog)) {
        DWORD error = CommDlgExtendedError();
        if (error) {
            std::wstring message = L"Could not open the export dialog (Windows error " + std::to_wstring(error) + L").";
            appendLog(message);
            MessageBoxW(g_main, message.c_str(), L"Export history", MB_ICONERROR);
        }
        return;
    }
    try {
        g_monitorHistory->exportCsv(file, monitor_history::now());
        appendLog(L"Mining history exported to " + std::wstring(file) + L".");
    } catch (const std::exception& error) {
        std::string text = error.what();
        std::wstring message(text.begin(), text.end());
        appendLog(L"Mining history export failed: " + message);
        MessageBoxW(g_main, message.c_str(), L"Export history failed", MB_ICONERROR);
    }
}

static void updateMonitoring(const SoloMiner::Snapshot& state, bool finalSample) {
    auto now = std::chrono::steady_clock::now();
    if (state.phase == SoloMiner::Phase::Mining &&
        (g_workerSampleTime == std::chrono::steady_clock::time_point{} ||
         now - g_workerSampleTime >= std::chrono::seconds(1))) {
        g_workerSampleTime = now;
        auto readings = g_monitoredWorkers.observe(state.workerHashes, g_monitorUseGpu, state.gpuHashes,
            std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count());
        std::wstring text;
        if (readings.empty()) text = L"Sampling selected local workers...\r\n";
        for (const auto& worker : readings) {
            text += worker.name + L": " + (worker.stalled ? L"NO PROGRESS for " +
                std::to_wstring(worker.idleSeconds) + L"s" : formatRate(worker.rate)) + L"\r\n";
            if (worker.newAlert) monitorAlert(worker.name + L" has made no reported hash progress for 60 seconds.");
        }
        if (!g_monitorUseGpu) text += L"GPU worker: disabled\r\n";
        if (state.workerHashes.empty()) text += L"CPU workers: disabled or waiting for work\r\n";
        setScrollingText(ID_WORKERS_LIST, text);
    } else if (state.phase != SoloMiner::Phase::Mining) {
        setScrollingText(ID_WORKERS_LIST, state.phase == SoloMiner::Phase::Error
            ? L"Mining stopped due to an error. See the activity log."
            : L"Workers are waiting for authorized mining work or are stopped.");
    }

    if (state.phase == SoloMiner::Phase::Mining && g_historySampleTime == std::chrono::steady_clock::time_point{}) {
        g_historySampleTime = now;
        g_historyCpuHashes = state.cpuHashes;
        g_historyGpuHashes = state.gpuHashes;
    }
    if (!g_monitorHistory || g_historySampleTime == std::chrono::steady_clock::time_point{}) return;
    double elapsed = std::chrono::duration<double>(now - g_historySampleTime).count();
    if (elapsed < 1 || (!finalSample && elapsed < (g_historyFirstSample ? 1 : 60))) return;
    if (state.cpuHashes < g_historyCpuHashes || state.gpuHashes < g_historyGpuHashes) {
        appendLog(L"Mining counters reset; the affected history interval was not recorded.");
        g_historySampleTime = now;
        g_historyCpuHashes = state.cpuHashes;
        g_historyGpuHashes = state.gpuHashes;
        g_historyFirstSample = true;
        return;
    }
    monitor_history::Sample sample;
    sample.time = monitor_history::now();
    sample.cpuRate = (state.cpuHashes - g_historyCpuHashes) / elapsed;
    sample.gpuRate = (state.gpuHashes - g_historyGpuHashes) / elapsed;
    sample.cpuWorkers = static_cast<uint32_t>(state.workerHashes.size());
    sample.accepted = state.accepted; sample.rejected = state.rejected;
    sample.pending = state.pending; sample.candidates = state.blockCandidates;
    try {
        if (g_historyError) g_monitorHistory->load(sample.time);
        g_monitorHistory->append(sample);
        if (g_historyError) appendLog(L"Mining history saving resumed; earlier samples may be missing.");
        g_historyError = false;
        updateHistoryGraph();
    } catch (const std::exception& error) {
        if (!g_historyError) {
            std::string message = error.what();
            appendLog(L"Mining history SAVE FAILED: " + std::wstring(message.begin(), message.end()));
        }
        g_historyError = true;
        setText(ID_HISTORY_LABEL, L"History SAVE FAILED - see activity log.");
    }
    g_historySampleTime = now;
    g_historyCpuHashes = state.cpuHashes;
    g_historyGpuHashes = state.gpuHashes;
    g_historyFirstSample = false;
}

static void updateSolo(bool finalSample = false) {
    auto state = g_solo.snapshot();
    g_recentFinds = state.finds;
    for (const auto& find : state.finds) {
        if (!find.blockCandidate) continue;
        auto inserted = g_chainWatch.emplace(find.hash, ChainWatch{});
        if (inserted.first->second.rewardAddress.empty() && !g_soloRewardAddress.empty()) {
            inserted.first->second.rewardAddress = g_soloRewardAddress;
            inserted.first->second.nextCheck = {};
            inserted.first->second.status = L"Not checked for the recorded reward address";
            std::string savedAddress;
            for (wchar_t c : g_soloRewardAddress) savedAddress.push_back(static_cast<char>(c));
            recordCommsMessage("Candidate reward association: " + find.hash + " " + savedAddress);
        }
    }
    updateFindsDisplay();
    if (state.messagesDropped > g_reportedDroppedMessages) {
        std::string warning = "WARNING: " + std::to_string(state.messagesDropped - g_reportedDroppedMessages) +
            " communication event(s) were lost before display and history. History is incomplete.";
        appendLog(std::wstring(warning.begin(), warning.end()));
        recordCommsMessage(warning);
        g_reportedDroppedMessages = state.messagesDropped;
    }
    for (const auto& message : state.messages) {
        appendLog(std::wstring(message.begin(), message.end()));
        recordCommsMessage(message);
    }
    if (state.blockCandidates > g_announcedBlockCandidates) {
        monitorAlert(L"Possible block found. Pool acceptance and payout are not yet confirmed.");
        g_announcedBlockCandidates = state.blockCandidates;
    }
    if (state.phase == SoloMiner::Phase::Error && !g_errorAlerted) {
        monitorAlert(L"Solo mining stopped due to an error. See the activity log.");
        g_errorAlerted = true;
    }
    updateMonitoring(state, finalSample);
    setText(ID_STATUS, std::wstring(state.status.begin(), state.status.end()));
    g_phase = state.phase;
    updateConnection();
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_soloStart).count();
    sampleRates(state.cpuHashes, state.gpuHashes, std::chrono::steady_clock::now());
    setText(ID_TOTAL, groupNumber(state.hashes));
    std::wstringstream elapsed;
    elapsed << std::fixed << std::setprecision(1) << seconds << L"s";
    setText(ID_ELAPSED, elapsed.str());
    setText(ID_CURNONCE, groupNumber(state.nonce));
    setText(ID_SHARES, formatSoloCounters(state));
    setText(ID_WIN_STATUS, formatBlockWinStatus(state));
    setText(ID_COMMS, formatComms(state));
    setText(ID_COMMS_DETAIL, formatCommsDetail(state));
    if (state.trials[0].hashes + state.trials[1].hashes) {
        std::wstringstream trials;
        bool record = finalSample || g_trialLastRecord == std::chrono::steady_clock::time_point{} ||
            std::chrono::steady_clock::now() - g_trialLastRecord >= std::chrono::minutes(1);
        for (unsigned i = 0; i < state.trials.size(); ++i) {
            const auto& trial = state.trials[i];
            std::ostringstream line;
            line << (i ? "Control: " : "Ranked: ") << trial.hashes << " hashes / "
                 << trial.hits << " hits (expected " << std::setprecision(3)
                 << trial.expectedHits << ") / " << trial.workerSeconds << " worker-s";
            trials << (i ? L"\r\n" : L"") << widenMonitor(line.str());
            if (record) {
                std::string event = "History A/B audit / " + line.str();
                appendLog(widenMonitor(event));
                recordCommsMessage(event);
            }
        }
        if (record) g_trialLastRecord = std::chrono::steady_clock::now();
        setText(ID_HEADERS_TRIALS, trials.str());
    }
    if (state.hasBest) setText(ID_BESTHASH, bytesToHex(state.best.data(), 32));
    if (state.jobs) setText(ID_TARGETLINE, bytesToHex(state.target.data(), 32));
}

static void stopSolo() {
    g_solo.stop();
    updateSolo(true);
    g_soloSession = false;
    g_soloRewardAddress.clear();
    updateFindsDisplay();
    setText(ID_CPU_RATE, L"0 H/s");
    setText(ID_GPU_RATE, L"0 H/s");
    setText(ID_HASHRATE, L"0 H/s");
    syncControls();
    KillTimer(g_main, ID_TIMER);
}

static void stopMining(bool silent) {
    if (g_soloSession) stopSolo();
    if (!g_m.running.load() && g_m.threads.empty()) return;
    g_m.running.store(false);
    joinAll();
    g_phase = SoloMiner::Phase::Stopped;
    setText(ID_CPU_RATE, L"0 H/s");
    setText(ID_GPU_RATE, L"0 H/s");
    setText(ID_HASHRATE, L"0 H/s");
    setText(ID_TOTAL, groupNumber(g_m.hashes.load()));
    syncControls();
    KillTimer(g_main, ID_TIMER);
    if (!silent) {
        setText(ID_STATUS, L"Stopped");
        appendLog(L"Mining stopped by user.");
    }
}

static void startMining() {
    if (g_soloSession || g_m.running.load()) return;
    stopMining(true);
    tourEnd();

    std::wstring err;
    if (!buildHeader(g_m.headerTemplate, err)) {
        MessageBoxW(g_main, err.c_str(), L"Invalid input", MB_ICONERROR);
        return;
    }

    g_m.mode = (SendMessageW(GetDlgItem(g_main, ID_MODE_TARGET), BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    g_m.leadBits = (int)SendMessageW(GetDlgItem(g_main, ID_LEADBITS), TBM_GETPOS, 0, 0);
    uint32_t bits;
    parseUint32Input(getText(ID_BITS), 16, bits);
    auto target = stratum::compactTarget(bits);
    memcpy(g_m.target, target.data(), target.size());

    uint32_t startNonce;
    parseUint32Input(getText(ID_STARTNONCE), 10, startNonce);
    g_m.startIndex = (unsigned long long)startNonce;

    g_m.found.store(false);
    g_m.running.store(true);
    g_m.hashes.store(0);
    g_m.foundNonce.store(0);
    g_m.foundExtra.store(0);
    g_m.lastIndex.store(g_m.startIndex);
    {
        std::lock_guard<std::mutex> lk(g_m.bestMtx);
        g_m.hasBest = false;
        memset(g_m.best, 0xff, 32);
    }
    g_m.startTime = std::chrono::steady_clock::now();
    g_phase = SoloMiner::Phase::Stopped;
    resetRates();

    unsigned n = std::thread::hardware_concurrency();
    if (n == 0) n = 4;
    g_m.threads.clear();
    try {
        for (unsigned i = 0; i < n; i++)
            g_m.threads.emplace_back(worker, (int)i, (int)n);
    } catch (const std::system_error& error) {
        g_m.running.store(false);
        joinAll();
        syncControls();
        std::string text = error.what();
        appendLog(L"Could not start demo workers: " + std::wstring(text.begin(), text.end()));
        setText(ID_STATUS, L"Could not start demo; see activity log");
        return;
    }

    syncControls();
    SetTimer(g_main, ID_TIMER, 200, nullptr);

    setText(ID_STATUS, L"DEMO: practice hashing (no Bitcoin)");
    setText(ID_COMMS, L"Comms: offline demo (not connected)");
    setText(ID_COMMS_DETAIL, L"Last RX: none | jobs: 0");
    setText(ID_SHARES, L"Demo mode - not connected to a service");
    g_blockStatusTone = BlockStatusTone::Neutral;
    setText(ID_WIN_STATUS, L"BLOCK WIN STATUS: demo/offline mode (not real network work).");
    setText(ID_TARGETLINE, g_m.mode == 1 ? bytesToHex(g_m.target, 32)
                                         : (std::to_wstring(g_m.leadBits) + L" leading zero bits"));
    std::wstringstream ss;
    ss << L"Started mining with " << n << L" threads (64-bit search, nonce + extraNonce roll), mode="
       << (g_m.mode == 1 ? L"real target" : L"leading-zero-bits");
    appendLog(ss.str());
}

static void activateSoloUi() {
    g_soloSession = true;
    g_recentFinds.clear();
    g_soloStart = std::chrono::steady_clock::now();
    g_announcedBlockCandidates = 0;
    g_reportedDroppedMessages = 0;
    g_monitoredWorkers.reset();
    g_workerSampleTime = {};
    g_historySampleTime = {};
    g_historyFirstSample = true;
    g_errorAlerted = false;
    g_trialLastRecord = {};
    g_monitorUseGpu = SendDlgItemMessageW(g_main, ID_GPU_ENABLE, BM_GETCHECK, 0, 0) == BST_CHECKED;
    recordCommsMessage("=== Solo session started; shares are not payments ===");
    resetRates();
    syncControls();
    setText(ID_BESTHASH, L"");
    setText(ID_TARGETLINE, L"");
    setText(ID_SHARES, L"Submissions: 0 | responses: 0 | accepted: 0 | rejected: 0 | pending: 0 (not payments)");
    g_blockStatusTone = BlockStatusTone::Red;
    setText(ID_WIN_STATUS, L"BLOCK WIN STATUS: RED - no network-target candidate yet. Shares/accepts alone are not block wins.");
    appendLog(L"SOLO mode starting with selected CPU/GPU workers. Shares are NOT payments.");
    SetTimer(g_main, ID_TIMER, 200, nullptr);
    updateSolo();
}

static void startSolo() {
    if (g_soloSession || g_m.running.load()) return;
    tourEnd();
    std::wstring address;
    if (!getValidWalletAddress(address)) return;
    MiningOptions options;
    LRESULT cpuSelection = SendDlgItemMessageW(g_main, ID_CPU_THREADS, CB_GETCURSEL, 0, 0);
    if (cpuSelection == CB_ERR) {
        MessageBoxW(g_main, L"Select a CPU thread count.", L"Mining hardware", MB_ICONWARNING);
        return;
    }
    options.cpuThreads = static_cast<unsigned>(cpuSelection);
    options.useGpu = SendDlgItemMessageW(g_main, ID_GPU_ENABLE, BM_GETCHECK, 0, 0) == BST_CHECKED;
    LRESULT gpuSelection = SendDlgItemMessageW(g_main, ID_GPU_DEVICE, CB_GETCURSEL, 0, 0);
    if (options.useGpu) {
        if (gpuSelection == CB_ERR || static_cast<size_t>(gpuSelection) >= g_gpuDevices.size()) {
            MessageBoxW(g_main, L"Select an available graphics card.", L"Mining hardware", MB_ICONWARNING);
            return;
        }
        options.gpuIndex = g_gpuDevices[static_cast<size_t>(gpuSelection)].index;
    }
    if (!options.cpuThreads && !options.useGpu) {
        MessageBoxW(g_main, L"Select at least one CPU thread or enable GPU mining.", L"Mining hardware", MB_ICONWARNING);
        return;
    }
    options.randomNonceStart = SendDlgItemMessageW(g_main, ID_SOLO_NONCE_RANDOM, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (SendDlgItemMessageW(g_main, ID_NONCE_GENESIS, BM_GETCHECK, 0, 0) == BST_CHECKED)
        options.experimentalNonce = ExperimentalNonce::Genesis;
    else if (SendDlgItemMessageW(g_main, ID_NONCE_CLOCK, BM_GETCHECK, 0, 0) == BST_CHECKED)
        options.experimentalNonce = ExperimentalNonce::Clock;
    else if (SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_GETCHECK, 0, 0) == BST_CHECKED) {
        if (!g_winningModel) {
            MessageBoxW(g_main, L"Sync or import at least 1024 verified historical headers first. "
                L"The history experiment will not silently use a different mode.",
                L"Historical model unavailable", MB_OK | MB_ICONWARNING);
            return;
        }
        options.experimentalNonce = ExperimentalNonce::History;
        options.historyModel = g_winningModel;
    }
    options.fullNonceCycle = SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (options.experimentalNonce == ExperimentalNonce::History) options.fullNonceCycle = true;
    options.quickWorkSwitch = SendDlgItemMessageW(g_main, ID_QUICK_WORK, BM_GETCHECK, 0, 0) == BST_CHECKED;
    options.parallelHistoryComparison = options.experimentalNonce == ExperimentalNonce::History &&
        SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (options.parallelHistoryComparison && options.cpuThreads + (options.useGpu ? 1u : 0u) < 2) {
        MessageBoxW(g_main, L"Select at least two CPU threads, or one CPU thread plus a GPU, "
            L"to run both comparisons at the same time.", L"Simultaneous comparison", MB_OK | MB_ICONWARNING);
        return;
    }
    options.solverExperiment = SendDlgItemMessageW(g_main, ID_SOLVER_ENABLE, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (options.solverExperiment && options.experimentalNonce != ExperimentalNonce::History) {
        MessageBoxW(g_main, L"The parallel solver experiment requires History-ranked A/B and a verified historical model.",
            L"Solver experiment", MB_OK | MB_ICONWARNING);
        return;
    }
    if (options.solverExperiment) {
        DWORD needed = GetEnvironmentVariableW(L"PATH", nullptr, 0);
        std::wstring searchPath(needed, L'\0');
        DWORD written = needed ? GetEnvironmentVariableW(L"PATH", searchPath.data(), needed) : 0;
        if (written && written < needed) searchPath.resize(written);
        else searchPath.clear();
        wchar_t python[32768]{};
        DWORD length = searchPath.empty() ? 0 : SearchPathW(searchPath.c_str(), L"python.exe",
            nullptr, static_cast<DWORD>(std::size(python)), python, nullptr);
        auto script = nonce_db::executableDirectory() / L"sha256d_solver.py";
        std::error_code ec;
        if (!length || length >= std::size(python) || !std::filesystem::is_regular_file(script, ec)) {
            MessageBoxW(g_main, L"The solver needs python.exe on PATH and sha256d_solver.py beside the executable. "
                L"Install the optional z3-solver Python package as described in the README.",
                L"Solver unavailable", MB_OK | MB_ICONWARNING);
            return;
        }
        options.solver.executable = python;
        options.solver.script = script.wstring();
    }
    if (SendDlgItemMessageW(g_main, ID_SOLO_NONCE_FIXED, BM_GETCHECK, 0, 0) == BST_CHECKED) {
        uint32_t nonceValue = 0;
        if (!parseUint32Input(getText(ID_SOLO_STARTNONCE), 10, nonceValue)) {
            MessageBoxW(g_main, L"Solo start nonce must be a whole number from 0 to 4294967295.",
                L"Mining hardware", MB_ICONWARNING);
            SetFocus(GetDlgItem(g_main, ID_SOLO_STARTNONCE));
            ensureVisible(GetDlgItem(g_main, ID_SOLO_STARTNONCE));
            return;
        }
        options.fixedNonceStart = nonceValue;
    }
    std::wstring message =
        L"Start REAL solo Bitcoin mining through CKPool?\n\n"
        L"Reward address:\n" + address +
        L"\n\nCheck that this exactly matches your wallet's receiving address.\n\n"
        L"This sends your public address and IP to stratum.ckpool.org:3333 over "
        L"unencrypted Stratum V1. You trust the service to supply honest work and "
        L"the correct payout. Its stated fee is 2% if a block is found.\n\n"
        L"There are NO small regular payouts. A normal CPU should be expected "
        L"to earn NOTHING. Electricity and heat still cost money.\n\n"
        L"Selected hardware: " + std::to_wstring(options.cpuThreads) + L" CPU threads" +
        (options.useGpu ? L" + " + g_gpuDevices[static_cast<size_t>(gpuSelection)].name : L" (GPU off)") +
        L"\nNonce mode: " + (options.experimentalNonce == ExperimentalNonce::Genesis ? std::wstring(L"Historical genesis nonce (experimental)") :
            options.experimentalNonce == ExperimentalNonce::Clock ? std::wstring(L"Clock-derived start (experimental)") :
            options.experimentalNonce == ExperimentalNonce::History
                ? (options.parallelHistoryComparison ? std::wstring(L"Simultaneous history-ranked / random-start A/B (experimental)")
                                                     : std::wstring(L"History-ranked / random-bin control A/B (experimental)")) :
            options.randomNonceStart ? std::wstring(L"Random start each job") :
            (L"Fixed start nonce " + std::to_wstring(options.fixedNonceStart))) +
        L"\nNo nonce-selection method has a proven higher chance per hash." +
        (options.experimentalNonce == ExperimentalNonce::History
            ? (options.parallelHistoryComparison
                ? std::wstring(L"\nHistory A/B runs ranked and random-start work at the same time on separate headers. "
                    L"Workers switch sides on new jobs; CPU/GPU speed differences can distort comparisons.")
                : std::wstring(L"\nHistory A/B alternates complete headers between learned high-byte ranges and randomized-bin controls.")) +
                L" Both use exact hashing and targets and cover all 32 nonce bits. "
                L"Local hits and target-normalized expectations are diagnostics, not predicted wins."
            : std::wstring()) +
        (options.solverExperiment
            ? std::wstring(L"\nParallel solver research tries one limited range per job. It is slow, can time out, "
                L"and has no proven advantage. It uses additional CPU and memory alongside ordinary mining.")
            : std::wstring()) +
        L"\nFull nonce cycle: " + (options.fullNonceCycle ? std::wstring(L"on") : L"off") +
        L"; quick work switch: " + (options.quickWorkSwitch ? std::wstring(L"on") : L"off") +
        L"\nHistorical nonces are not reserved; the same nonce is valid to try on a different header."
        L"\nWorkers run until you press Stop or an error occurs. "
        L"No wallet password or recovery words are needed.\n\nStart now?";
    if (MessageBoxW(g_main, message.c_str(), L"Confirm real solo mining",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    stopMining(true);
    g_soloRewardAddress = address;
    try {
        std::string ascii;
        for (wchar_t c : address) ascii += static_cast<char>(c);
        g_solo.start(ascii, "stratum.ckpool.org", "3333", options, g_commsLogPath);
    } catch (const std::exception& error) {
        g_soloRewardAddress.clear();
        std::string text = error.what();
        std::wstring wide(text.begin(), text.end());
        appendLog(L"Solo start failed: " + wide);
        MessageBoxW(g_main, wide.c_str(), L"Solo start failed", MB_ICONERROR);
        return;
    }
    activateSoloUi();
    setText(ID_HEADERS_TRIALS, L"Ranked/control trial counters appear here. Local hits are not pool acknowledgements or block wins.");
    if (options.historyModel) {
        const auto& model = *options.historyModel;
        std::string audit = "History A/B model / anchored height " + std::to_string(model.anchorHeight) +
            " / hash " + model.anchorHash + " / training " + std::to_string(model.training) +
            " / held-out " + std::to_string(model.heldOut) + " / held-out top-quarter " +
            std::to_string(model.heldOutTopQuarter) + " / chi2 " + std::to_string(model.chiSquared) +
            (options.parallelHistoryComparison ? " / simultaneous ranked and random-start workers."
                                               : " / alternating ranked and random-bin headers.") +
            " Historical diagnostics do not establish prediction.";
        appendLog(widenMonitor(audit));
        recordCommsMessage(audit);
    }
}

static void clearAddress() {
    if (g_soloSession) {
        if (MessageBoxW(g_main, L"Stop solo mining and clear the receiving address?\n\n"
                L"This does not delete anything from your wallet.",
                L"Stop and clear address", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        stopMining(false);
    }
    replaceAddress(L"");
    validateAddress();
    SetFocus(GetDlgItem(g_main, ID_WALLET_ADDRESS));
    ensureVisible(GetDlgItem(g_main, ID_WALLET_ADDRESS));
}

static void clearStats() {
    if (g_m.running.load() || g_soloSession) return;
    setText(ID_HASHRATE, L"0 H/s");
    setText(ID_TOTAL, L"0");
    setText(ID_ELAPSED, L"0.0s");
    setText(ID_CURNONCE, L"0");
    setText(ID_BESTHASH, L"");
    setText(ID_TARGETLINE, L"");
    setText(ID_SHARES, L"Submissions: 0 | responses: 0 | accepted: 0 | rejected: 0 | pending: 0 (not payments)");
    g_blockStatusTone = BlockStatusTone::Neutral;
    setText(ID_WIN_STATUS, L"BLOCK WIN STATUS: demo/offline mode (not real network work).");
    setText(ID_STATUS, L"Ready - paste your receiving address");
    resetRates();
    g_phase = SoloMiner::Phase::Stopped;
    syncControls();
}

static void verifyGenesis() {
    // Known Bitcoin genesis block.
    setText(ID_VERSION, L"1");
    setText(ID_PREV, L"0000000000000000000000000000000000000000000000000000000000000000");
    setText(ID_MERKLE, L"4a5e1e4baab89f3a32518a88c31bc87f618f76673e2cc77ab2127b7afdeda33b");
    setText(ID_TIME, L"1231006505");
    setText(ID_BITS, L"1d00ffff");
    setText(ID_STARTNONCE, L"2083236893");

    uint8_t header[80];
    std::wstring err;
    if (!buildHeader(header, err)) { appendLog(L"Genesis build failed: " + err); return; }
    uint32_t nonce = 2083236893u;
    header[76] = nonce & 0xff; header[77] = (nonce >> 8) & 0xff;
    header[78] = (nonce >> 16) & 0xff; header[79] = (nonce >> 24) & 0xff;

    uint8_t hash[32], be[32];
    sha256d80(header, hash);
    for (int i = 0; i < 32; i++) be[i] = hash[31 - i];

    std::wstring got = bytesToHex(be, 32);
    std::wstring expected = L"000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f";

    setText(ID_BESTHASH, got);
    appendLog(L"Genesis hash:   " + got);
    appendLog(L"Expected hash:  " + expected);
    if (got == expected) {
        appendLog(L"SELF-TEST PASSED — SHA-256d engine is correct.");
        setText(ID_STATUS, L"Genesis verified OK");
        MessageBoxW(g_main, L"SHA-256d self-test PASSED.\nThe miner correctly reproduces the Bitcoin genesis block hash.",
                    L"Verify Genesis", MB_ICONINFORMATION);
    } else {
        appendLog(L"SELF-TEST FAILED.");
        setText(ID_STATUS, L"Genesis verify FAILED");
        MessageBoxW(g_main, L"SHA-256d self-test FAILED.", L"Verify Genesis", MB_ICONERROR);
    }
}

static void onTimer() {
    auto now = std::chrono::steady_clock::now();
    double secs = std::chrono::duration<double>(now - g_m.startTime).count();
    unsigned long long total = g_m.hashes.load();

    setText(ID_TOTAL, groupNumber(total));
    {
        std::wstringstream ss; ss << std::fixed << std::setprecision(1) << secs << L"s";
        setText(ID_ELAPSED, ss.str());
    }
    sampleRates(total, 0, now);
    {
        unsigned long long idx = g_m.lastIndex.load();
        uint32_t nn = (uint32_t)(idx & 0xffffffffULL);
        uint32_t ex = (uint32_t)(idx >> 32);
        std::wstring s = groupNumber(nn);
        if (ex) s += L"  (extraNonce " + groupNumber(ex) + L")";
        setText(ID_CURNONCE, s);
    }

    {
        std::lock_guard<std::mutex> lk(g_m.bestMtx);
        if (g_m.hasBest) setText(ID_BESTHASH, bytesToHex(g_m.best, 32));
    }

    if (g_m.found.load()) {
        stopMining(true);
        uint32_t nonce = g_m.foundNonce.load();
        uint32_t extra = g_m.foundExtra.load();
        std::wstring hashHex;
        { std::lock_guard<std::mutex> lk(g_m.bestMtx); hashHex = bytesToHex(g_m.foundHashBE, 32); }
        setText(ID_STATUS, L"Demo hash found (not a Bitcoin block)");
        setText(ID_CURNONCE, groupNumber(nonce) + (extra ? (L"  (extraNonce " + groupNumber(extra) + L")") : L""));
        appendLog(L"*** DEMO TARGET HASH FOUND (not a Bitcoin block) ***");
        appendLog(L"Nonce: " + groupNumber(nonce) + L"  (0x" + bytesToHex((uint8_t*)&nonce, 4) + L")");
        if (extra) appendLog(L"extraNonce: " + groupNumber(extra) + L"  (merkle-root roll)");
        appendLog(L"Hash:  " + hashHex);
    }
}

// ---------------------------------------------------------------------------
// Guided feature tour (highlight ring + chat bubble)
// ---------------------------------------------------------------------------
struct TourStep { int targetId; const wchar_t* title; const wchar_t* body; };

static const TourStep g_steps[] = {
    { 0,
      L"\u20BF  Welcome! What is mining?",
      L"Imagine a HUGE jar of jellybeans and everybody is guessing how many are "
      L"inside. Mining is just your computer guessing numbers SUPER fast, over and "
      L"over, until it guesses a lucky one. That's it. No shovels. Just guessing!\n\n"
      L"This little tour shows you each part. Click Next \u2192" },

    { ID_PREV,
      L"The puzzle (block header)",
      L"These boxes are the puzzle your computer is guessing about. You usually "
      L"don't touch them \u2014 they describe the \"page\" of Bitcoin's notebook you're "
      L"trying to sign. Think of it as the picture on the jar of jellybeans." },

    { ID_LEADBITS,
      L"Offline demo difficulty",
      L"This slider affects the offline demo only, not solo mining or Bitcoin's network difficulty. "
      L"Slide right = harder (a luckier guess is needed), slide left = easier. "
      L"Lower numbers find a winner in seconds so you can SEE it work. Real Bitcoin "
      L"is set VERY hard \u2014 like guessing the exact jellybean count on the first try, "
      L"a trillion times over." },

    { ID_START,
      L"\u25B6  How you \"get\" one",
      L"Press Start Demo and your computer starts guessing numbers as fast as it "
      L"can, on every CPU core at once. You don't do anything else \u2014 you just wait "
      L"and let it guess. Press Stop any time." },

    { ID_HASHRATE,
      L"What to expect",
      L"\"Hash rate\" = how many guesses per second (millions!). \"Total hashes\" keeps "
      L"counting up. Nothing exciting happens for a while \u2014 that's normal. Mining is "
      L"mostly patient guessing. Grab a snack." },

    { ID_BESTHASH,
      L"How you know you got one",
      L"Every guess makes a long number starting with zeros. The MORE zeros at the "
      L"front, the better the guess. \"Best hash so far\" shows your luckiest one yet. "
      L"When a guess meets the selected target, the app shows a matching hash and "
      L"nonce. That is only a puzzle result, not a real Bitcoin block or reward." },

    { ID_VERIFY,
      L"\u2713  How to check it's really yours",
      L"Click Verify Genesis. The app rebuilds Bitcoin's very FIRST block from 2009 "
      L"and checks its famous hash (000000000019d668...). This checks the hash "
      L"calculation only; it does not verify a mined block, ownership, or a reward." },

    { 0,
      L"That's it \u2014 happy learning!",
      L"You now know the idea: guess fast and compare hashes. "
      L"Start Demo uses practice puzzles. Start Solo separately connects to real "
      L"Bitcoin work after confirmation. A CPU should be expected to earn nothing. "
      L"See Help > Receiving address before trying solo mode." },
};
static const int g_stepCount = (int)(sizeof(g_steps) / sizeof(g_steps[0]));

static int  g_curStep = -1;
static HWND g_ring   = nullptr;
static HWND g_bubble = nullptr;

static void tourEnd() {
    g_curStep = -1;
    if (g_ring)   ShowWindow(g_ring, SW_HIDE);
    if (g_bubble) ShowWindow(g_bubble, SW_HIDE);
}

static void tourShow(int step);

static LRESULT CALLBACK RingProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        HBRUSH key = CreateSolidBrush(RGB(255, 0, 255));
        FillRect(dc, &rc, key);
        DeleteObject(key);
        HPEN pen = CreatePen(PS_SOLID, 4, CLR_ACCENT);
        HGDIOBJ op = SelectObject(dc, pen);
        HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, 2, 2, rc.right - 2, rc.bottom - 2, 12, 12);
        SelectObject(dc, op); SelectObject(dc, ob);
        DeleteObject(pen);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK BubbleProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(CLR_BUBBLE);
        FillRect(dc, &rc, bg); DeleteObject(bg);
        HPEN pen = CreatePen(PS_SOLID, 3, CLR_ACCENT);
        HGDIOBJ op = SelectObject(dc, pen);
        HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, 1, 1, rc.right - 1, rc.bottom - 1, 16, 16);
        SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pen);

        if (g_curStep >= 0 && g_curStep < g_stepCount) {
            const TourStep& s = g_steps[g_curStep];
            SetBkMode(dc, TRANSPARENT);

            RECT tr = { px(18), px(14), rc.right - px(18), px(64) };
            HGDIOBJ of = SelectObject(dc, g_bubbleTitle);
            SetTextColor(dc, CLR_INK);
            DrawTextW(dc, s.title, -1, &tr, DT_LEFT | DT_WORDBREAK);

            RECT br = { px(18), px(70), rc.right - px(18), rc.bottom - px(64) };
            SelectObject(dc, g_font);
            SetTextColor(dc, CLR_MUTED);
            DrawTextW(dc, s.body, -1, &br, DT_LEFT | DT_WORDBREAK);

            wchar_t cnt[32];
            swprintf(cnt, 32, L"%d of %d", g_curStep + 1, g_stepCount);
            RECT cr = { px(18), rc.bottom - px(44), px(120), rc.bottom - px(16) };
            SetTextColor(dc, CLR_ACCENT);
            DrawTextW(dc, cnt, -1, &cr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            SelectObject(dc, of);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == ID_TOUR_SKIP || id == IDCANCEL) { tourEnd(); return 0; }
        if (id == IDOK) id = ID_TOUR_NEXT;
        if (id == ID_TOUR_BACK) { if (g_curStep > 0) tourShow(g_curStep - 1); return 0; }
        if (id == ID_TOUR_NEXT) {
            if (g_curStep + 1 >= g_stepCount) tourEnd();
            else tourShow(g_curStep + 1);
            return 0;
        }
        break;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void ensureTourWindows(HINSTANCE hinst) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW rc{}; rc.lpfnWndProc = RingProc; rc.hInstance = hinst;
        rc.lpszClassName = L"MinerRing"; rc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&rc);
        WNDCLASSW bc{}; bc.lpfnWndProc = BubbleProc; bc.hInstance = hinst;
        bc.lpszClassName = L"MinerBubble"; bc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        bc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        RegisterClassW(&bc);
        reg = true;
    }
    if (!g_ring) {
        g_ring = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            L"MinerRing", L"", WS_POPUP, 0, 0, 10, 10, g_main, nullptr, hinst, nullptr);
        SetLayeredWindowAttributes(g_ring, RGB(255, 0, 255), 0, LWA_COLORKEY);
    }
    if (!g_bubble) {
        g_bubble = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_CONTROLPARENT,
            L"MinerBubble", L"", WS_POPUP, 0, 0, px(520), px(350), g_main, nullptr, hinst, nullptr);
        HWND b = CreateWindowExW(0, L"BUTTON", L"\u2190 Back", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                 px(204), px(298), px(90), px(34), g_bubble, (HMENU)(INT_PTR)ID_TOUR_BACK, hinst, nullptr);
        HWND n = CreateWindowExW(0, L"BUTTON", L"Next \u2192", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                 px(302), px(298), px(100), px(34), g_bubble, (HMENU)(INT_PTR)ID_TOUR_NEXT, hinst, nullptr);
        HWND k = CreateWindowExW(0, L"BUTTON", L"Skip", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                 px(410), px(298), px(90), px(34), g_bubble, (HMENU)(INT_PTR)ID_TOUR_SKIP, hinst, nullptr);
        SendMessageW(b, WM_SETFONT, (WPARAM)g_font, TRUE);
        SendMessageW(n, WM_SETFONT, (WPARAM)g_font, TRUE);
        SendMessageW(k, WM_SETFONT, (WPARAM)g_font, TRUE);
    }
    MoveWindow(GetDlgItem(g_bubble, ID_TOUR_BACK), px(204), px(298), px(90), px(34), TRUE);
    MoveWindow(GetDlgItem(g_bubble, ID_TOUR_NEXT), px(302), px(298), px(100), px(34), TRUE);
    MoveWindow(GetDlgItem(g_bubble, ID_TOUR_SKIP), px(410), px(298), px(90), px(34), TRUE);
}

static void tourShow(int step) {
    if (step < 0 || step >= g_stepCount) { tourEnd(); return; }
    ensureTourWindows((HINSTANCE)GetWindowLongPtrW(g_main, GWLP_HINSTANCE));
    g_curStep = step;
    const TourStep& s = g_steps[step];
    if (s.targetId == ID_PREV || s.targetId == ID_START || s.targetId == ID_VERIFY) {
        g_demoExpanded = true;
        setText(ID_DEMO_TOGGLE, L"Hide offline demo / advanced fields");
        layoutControls();
    }
    if (s.targetId == ID_BESTHASH || s.targetId == ID_TARGETLINE || s.targetId == ID_CURNONCE) {
        g_detailsExpanded = true;
        setText(ID_DETAILS, L"Hide technical details");
        layoutControls();
    }
    if (s.targetId) ensureVisible(GetDlgItem(g_main, s.targetId));

    // Back/Next button labels
    EnableWindow(GetDlgItem(g_bubble, ID_TOUR_BACK), step > 0);
    SetWindowTextW(GetDlgItem(g_bubble, ID_TOUR_NEXT),
                   (step + 1 >= g_stepCount) ? L"Finish \u2713" : L"Next \u2192");

    RECT mainRc; GetWindowRect(g_main, &mainRc);
    const int BW = px(520), BH = px(350);
    int bx, by;

    if (s.targetId == 0) {
        ShowWindow(g_ring, SW_HIDE);
        bx = mainRc.left + ((mainRc.right - mainRc.left) - BW) / 2;
        by = mainRc.top + ((mainRc.bottom - mainRc.top) - BH) / 2;
    } else {
        HWND t = GetDlgItem(g_main, s.targetId);
        RECT tr; GetWindowRect(t, &tr);
        int m = 6;
        MoveWindow(g_ring, tr.left - m, tr.top - m,
                   (tr.right - tr.left) + 2 * m, (tr.bottom - tr.top) + 2 * m, TRUE);
        ShowWindow(g_ring, SW_SHOWNOACTIVATE);
        InvalidateRect(g_ring, nullptr, TRUE);

        // Prefer placing the bubble to the right of the target, else below, else left.
        bx = tr.right + 24;
        by = tr.top - 10;
        if (bx + BW > mainRc.right + 40) {       // not enough room right -> below
            bx = tr.left;
            by = tr.bottom + 24;
        }
        if (by + BH > mainRc.bottom + 40) by = mainRc.bottom - BH - 10; // keep on screen
        if (bx + BW > mainRc.right + 40) bx = mainRc.right - BW - 10;
        if (bx < mainRc.left - 40) bx = mainRc.left + 10;
        if (by < mainRc.top + 10) by = mainRc.top + 10;
    }

    MoveWindow(g_bubble, bx, by, BW, BH, TRUE);
    MONITORINFO monitor{sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromWindow(g_main, MONITOR_DEFAULTTONEAREST), &monitor)) {
        bx = std::max<int>(monitor.rcWork.left, std::min<int>(bx, monitor.rcWork.right - BW));
        by = std::max<int>(monitor.rcWork.top, std::min<int>(by, monitor.rcWork.bottom - BH));
        MoveWindow(g_bubble, bx, by, BW, BH, TRUE);
    }
    ShowWindow(g_bubble, SW_SHOWNOACTIVATE);
    InvalidateRect(g_bubble, nullptr, TRUE);
    SetWindowPos(g_bubble, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (s.targetId != 0)
        SetWindowPos(g_ring, g_bubble, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static void tourStart() { tourShow(0); }

static void showMining101() {
    MessageBoxW(g_main,
        L"MINING, explained like you're two:\n\n"
        L"1) The game:  Everybody's computer guesses secret numbers really, really "
        L"fast. Whoever guesses a lucky one first wins that turn.\n\n"
        L"2) How to try the puzzle: Press Start Demo. Your computer guesses "
        L"numbers every second, all by itself. You just wait.\n\n"
        L"3) What to expect:  Watch the counter go up. Most guesses are duds. That's "
        L"normal! The 'Best hash' shows your luckiest guess so far (the one with the "
        L"most zeros at the front).\n\n"
        L"4) What a demo match means: The app can find a hash that meets the selected "
        L"puzzle target and show its nonce. This is NOT a complete Bitcoin block, is "
        L"not sent to the Bitcoin network, and earns no Bitcoin.\n\n"
        L"5) Wallet: Copy a public receiving address from your wallet into this app. "
        L"Start Demo earns nothing; Start Solo uses a separate service "
        L"and your public reward address. Never enter "
        L"your seed words or private keys here.\n\n"
        L"Tip: press F1 any time for the guided tour.",
        L"Mining 101", MB_ICONINFORMATION | MB_OK);
}

static void showAddressHelp() {
    MessageBoxW(g_main,
        L"Using a Bitcoin receiving address\n\n"
        L"1. Open your Bitcoin mainnet wallet and copy a public receiving address.\n"
        L"2. Paste an address OR bitcoin: request here. Check address validates it. "
        L"Clear address empties it; Stop & clear is available while mining.\n\n"
        L"3. For real work, choose Start Solo, check the address, then confirm. "
        L"Wait for 'SOLO: hashing real work'. Stop ends the connection.\n\n"
        L"CKPool handles block construction/submission. No small regular payouts: "
        L"only a successfully mined, accepted block can produce a reward, minus "
        L"the service fee. A CPU should be expected to earn nothing. An accepted "
        L"share is NOT a block or payment.\n\n"
        L"Your wallet need not remain open. If a reward ever appears, newly mined "
        L"coins have a 100-block maturity requirement before spending. Never enter recovery "
        L"words or private keys here. Address is not saved when this app closes.",
        L"Receiving address", MB_ICONINFORMATION | MB_OK);
}

// ---------------------------------------------------------------------------
// UI construction
// ---------------------------------------------------------------------------
static HWND mkLabel(HWND p, const wchar_t* text, int x, int y, int w, int h) {
    HWND c = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE,
                             x, y, w, h, p, nullptr, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    if (g_buildDemo) g_demoControls.push_back(c);
    return c;
}
static HWND mkEdit(HWND p, int id, const wchar_t* text, int x, int y, int w, int h, bool mono = false) {
    HWND c = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                             x, y, w, h, p, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)(mono ? g_mono : g_font), TRUE);
    SendMessageW(c, EM_SETLIMITTEXT, id == ID_WALLET_ADDRESS ? 4096 : 128, 0);
    SetWindowSubclass(c, EditProc, 1, 0);
    if (g_buildDemo) g_demoControls.push_back(c);
    return c;
}
static HWND mkButton(HWND p, int id, const wchar_t* text, int x, int y, int w, int h) {
    HWND c = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                             x, y, w, h, p, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    SetWindowTheme(c, L"Explorer", nullptr);
    SetWindowSubclass(c, FocusProc, 2, 0);
    if (g_buildDemo) g_demoControls.push_back(c);
    return c;
}

static std::wstring processorName() {
    wchar_t text[256]{};
    DWORD size = sizeof(text);
    LSTATUS result = RegGetValueW(HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
        RRF_RT_REG_SZ, nullptr, text, &size);
    if (result != ERROR_SUCCESS) return L"CPU - model unavailable";
    std::wstring name(text);
    size_t first = name.find_first_not_of(L' ');
    return first == std::wstring::npos ? L"CPU - model unavailable" : name.substr(first);
}

static void createControls(HWND hwnd) {
    g_demoControls.clear();
    g_headings.clear();
    auto label = [&](int id, const wchar_t* text, bool heading = false) {
        HWND h = mkLabel(hwnd, text, 0, 0, 10, 10);
        SetWindowLongPtrW(h, GWLP_ID, id);
        if (heading) {
            SendMessageW(h, WM_SETFONT, (WPARAM)g_bubbleTitle, TRUE);
            g_headings.push_back(h);
        }
        return h;
    };
    auto button = [&](int id, const wchar_t* text) { return mkButton(hwnd, id, text, 0, 0, 10, 10); };
    auto edit = [&](int id, const wchar_t* text, bool readOnly = false) {
        HWND h = mkEdit(hwnd, id, text, 0, 0, 10, 10, true);
        if (readOnly) SendMessageW(h, EM_SETREADONLY, TRUE, 0);
        return h;
    };
    g_banner = mkLabel(hwnd, L"Bitcoin Miner", 0, 0, 10, 10);
    SendMessageW(g_banner, WM_SETFONT, (WPARAM)g_titleFont, TRUE);
    label(UI_SUBTITLE, L"Hardware workbench / SHA-256d");
    button(ID_SETUP, L"Setup &help");
    label(UI_ADDRESS_TITLE, L"Receiving address", true);
    label(UI_ADDRESS_HINT, L"Paste a Bitcoin receiving address or bitcoin: request - never a private key.");
    edit(ID_WALLET_ADDRESS, L"");
    SendDlgItemMessageW(hwnd, ID_WALLET_ADDRESS, EM_SETCUEBANNER, FALSE,
        (LPARAM)L"Paste your public Bitcoin receiving address here");
    label(ID_ADDRESS_FEEDBACK, L"");
    label(ID_CLIPBOARD_STATUS, L"Clipboard watch: copy a Bitcoin receiving address to compare.");
    SendDlgItemMessageW(hwnd, ID_CLIPBOARD_STATUS, WM_SETFONT, (WPARAM)g_clipFont, TRUE);
    LONG_PTR style = GetWindowLongPtrW(GetDlgItem(hwnd, ID_CLIPBOARD_STATUS), GWL_STYLE);
    SetWindowLongPtrW(GetDlgItem(hwnd, ID_CLIPBOARD_STATUS), GWL_STYLE, style | SS_NOTIFY);
    button(ID_WALLET_PASTE, L"&Paste");
    button(ID_WALLET_COPY, L"Copy");
    button(ID_CHECK_ADDRESS, L"Check");
    button(ID_CLEAR_ADDRESS, L"&Clear address");
    button(ID_CKPOOL_STATS, L"CKPool stats");
#if 0
    button(ID_WALLET_OPEN, L"New from Electrum");
#endif
    button(ID_START_SOLO, L"Start &Solo (real)");
    button(ID_STOP, L"S&top mining");
    label(UI_SOLO_WARNING, L"CKPool solo / No regular payouts. Shares are not Bitcoin payments.");
    label(ID_CONNECTION, L"STOPPED / Not connected");
    label(ID_CPU_NAME, processorName().c_str(), true);
    label(ID_GPU_NAME, L"Graphics card", true);
    label(ID_CPU_RATE, L"0 H/s", true);
    label(ID_GPU_RATE, L"0 H/s", true);
    label(ID_CPU_USAGE, L"App CPU / sampling");
    label(ID_GPU_USAGE, L"App GPU / sampling");
    label(ID_HARDWARE_HINT, L"");
    label(UI_SOLO_NONCE_LABEL, L"Solo nonce start:");
    HWND randomNonce = CreateWindowExW(0, L"BUTTON", L"Random each job",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_GROUP,
        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_SOLO_NONCE_RANDOM, nullptr, nullptr);
    SendMessageW(randomNonce, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(randomNonce, BM_SETCHECK, BST_CHECKED, 0);
    SetWindowSubclass(randomNonce, FocusProc, 2, 0);
    HWND fixedNonce = CreateWindowExW(0, L"BUTTON", L"Fixed start nonce:",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE,
        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_SOLO_NONCE_FIXED, nullptr, nullptr);
    SendMessageW(fixedNonce, WM_SETFONT, (WPARAM)g_font, TRUE);
    SetWindowSubclass(fixedNonce, FocusProc, 2, 0);
    auto nonceRadio = [&](int id, const wchar_t* text) {
        HWND h = CreateWindowExW(0, L"BUTTON", text,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE,
            0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)id, nullptr, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);
        SetWindowSubclass(h, FocusProc, 2, 0);
    };
    nonceRadio(ID_NONCE_GENESIS, L"Historical genesis nonce");
    nonceRadio(ID_NONCE_CLOCK, L"Clock-derived start");
    nonceRadio(ID_NONCE_HISTORY, L"History-ranked A/B (research)");
    edit(ID_SOLO_STARTNONCE, L"0");
    SendDlgItemMessageW(hwnd, ID_SOLO_STARTNONCE, EM_SETCUEBANNER, FALSE, (LPARAM)L"0-4294967295");
    button(ID_NONCE_OPTIONS, L"Mining options");
    label(ID_NONCE_EXPLANATION, L"Experimental starts: no proven advantage. Starting nonce is logged for each job.");
    label(ID_EFFICIENCY_EXPLANATION, L"Workers already avoid overlapping batches. Faster switching may lower throughput.");
    button(ID_HEADERS_SYNC, L"Sync headers");
    button(ID_HEADERS_IMPORT, L"Import headers");
    button(ID_HEADERS_CANCEL, L"Cancel sync");
    label(ID_HEADERS_STATUS, L"Historical database: loading.");
    label(ID_HEADERS_MODEL, L"No historical model loaded.");
    label(ID_HEADERS_TRIALS, L"Ranked/control trial counters appear here. Local hits are not pool acknowledgements or block wins.");
    label(UI_HEADERS_HEIGHT, L"Height:");
    edit(ID_HEADERS_HEIGHT, L"0");
    button(ID_HEADERS_QUERY, L"Look up header");
    for (auto option : {std::pair<int, const wchar_t*>{ID_FULL_CYCLE, L"Full nonce cycle before rollover"},
                        {ID_QUICK_WORK, L"Quick switch to new work"},
                        {ID_HEADERS_AUTO, L"Auto sync / 10 min"},
                        {ID_SOLVER_ENABLE, L"Parallel solver experiment"},
                        {ID_HISTORY_PARALLEL, L"Run A/B simultaneously"}}) {
        HWND h = CreateWindowExW(0, L"BUTTON", option.second,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_PUSHLIKE,
            0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)option.first, nullptr, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);
        SetWindowSubclass(h, FocusProc, 2, 0);
    }
    SendDlgItemMessageW(hwnd, ID_HEADERS_AUTO, BM_SETCHECK, g_winningAuto ? BST_CHECKED : BST_UNCHECKED, 0);
    label(ID_GRAPH_LABEL, L"LIVE HASH RATE / last 60 samples");
    button(ID_DETAILS, L"Technical details");
    label(ID_CPU_LABEL, L"CPU threads:");
    HWND cpu = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_CPU_THREADS, nullptr, nullptr);
    SendMessageW(cpu, WM_SETFONT, (WPARAM)g_font, TRUE);
    SetWindowTheme(cpu, L"DarkMode_CFD", nullptr);
    SetWindowSubclass(cpu, FocusProc, 2, 0);
    unsigned maximum = std::max(1u, std::thread::hardware_concurrency());
    for (unsigned i = 0; i <= maximum; ++i) {
        std::wstring text = std::to_wstring(i);
        SendMessageW(cpu, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }
    SendMessageW(cpu, CB_SETCURSEL, std::max(1u, maximum / 2), 0);
    g_threadPresets.clear();
    for (unsigned count : {0u, 2u, 4u, 6u, 8u, maximum}) {
        if (count > maximum || std::find(g_threadPresets.begin(), g_threadPresets.end(), count) != g_threadPresets.end()) continue;
        int id = ID_THREAD_FIRST + static_cast<int>(g_threadPresets.size());
        g_threadPresets.push_back(count);
        std::wstring caption = L"Use " + std::to_wstring(count) + L" CPU threads";
        button(id, caption.c_str());
    }
    HWND gpu = button(ID_GPU_ENABLE, L"Use GPU");
    SetWindowLongPtrW(gpu, GWL_STYLE, (GetWindowLongPtrW(gpu, GWL_STYLE) & ~BS_TYPEMASK) | BS_AUTOCHECKBOX);
    HWND device = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_GPU_DEVICE, nullptr, nullptr);
    SendMessageW(device, WM_SETFONT, (WPARAM)g_font, TRUE);
    SetWindowTheme(device, L"DarkMode_CFD", nullptr);
    SetWindowSubclass(device, FocusProc, 2, 0);
    try { g_gpuDevices = GpuMiner::devices(); }
    catch (const std::exception& error) {
        std::string text = error.what();
        g_gpuDiscoveryError.assign(text.begin(), text.end());
    }
    size_t preferred = 0;
    for (size_t i = 0; i < g_gpuDevices.size(); ++i) {
        SendMessageW(device, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(g_gpuDevices[i].name.c_str()));
        if (g_gpuDevices[i].name.find(L"NVIDIA") != std::wstring::npos) preferred = i;
    }
    if (!g_gpuDevices.empty()) {
        SendMessageW(device, CB_SETCURSEL, preferred, 0);
        setText(ID_GPU_NAME, g_gpuDevices[preferred].name);
    }
    else {
        SendMessageW(device, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"No DirectCompute GPU available"));
        SendMessageW(device, CB_SETCURSEL, 0, 0);
    }
    label(ID_USAGE, L"App CPU: sampling | App GPU busiest engine: sampling");

    label(UI_STATS_TITLE, L"Mining activity", true);
    label(ID_STATUS, L"Ready - paste your receiving address");
    label(UI_RATE_LABEL, L"HASH RATE");
    label(ID_HASHRATE, L"0 H/s", true);
    label(UI_TOTAL_LABEL, L"HASHES");
    label(ID_TOTAL, L"0", true);
    label(UI_TIME_LABEL, L"ELAPSED");
    label(ID_ELAPSED, L"0.0s", true);
    label(UI_NONCE_LABEL, L"RUNNING NONCE");
    label(ID_CURNONCE, L"0");
    label(ID_SHARES, L"Submissions: 0 | responses: 0 | accepted: 0 | rejected: 0 | pending: 0 (not payments)");
    label(ID_WIN_STATUS, L"BLOCK WIN STATUS: idle (start Solo to evaluate real network candidates)");
    label(UI_BEST_LABEL, L"Best hash");
    edit(ID_BESTHASH, L"", true);
    button(ID_COPY_HASH, L"Copy hash");
    label(UI_TARGET_LABEL, L"Target");
    edit(ID_TARGETLINE, L"", true);
    button(ID_COPY_TARGET, L"Copy target");
    button(ID_CLEAR_STATS, L"Clear stats");
    label(ID_FOUND_HINT, L"Finds", true);
    button(ID_TRACK_BLOCKS, L"Chain check: off");
    HWND finds = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_FOUND_LIST, nullptr, nullptr);
    SendMessageW(finds, WM_SETFONT, (WPARAM)g_mono, TRUE);
    SendMessageW(finds, EM_SETLIMITTEXT, 262144, 0);
    SetWindowSubclass(finds, EditProc, 1, 0);

    button(ID_DEMO_TOGGLE, L"Offline demo / advanced");
    g_buildDemo = true;
    label(UI_DEMO_HINT, L"Offline practice only. These settings do not affect solo mining.");
    label(UI_VERSION_LABEL, L"&Version (decimal)");
    edit(ID_VERSION, L"1");
    label(UI_TIME_INPUT_LABEL, L"&Timestamp (Unix)");
    edit(ID_TIME, L"1231006505");
    label(UI_PREV_LABEL, L"Previous block hash (64 hex characters)");
    edit(ID_PREV, L"0000000000000000000000000000000000000000000000000000000000000000");
    label(UI_MERKLE_LABEL, L"Merkle root (64 hex characters)");
    edit(ID_MERKLE, L"4a5e1e4baab89f3a32518a88c31bc87f618f76673e2cc77ab2127b7afdeda33b");
    label(UI_BITS_LABEL, L"nBits (hex)");
    edit(ID_BITS, L"1d00ffff");
    label(UI_NONCE_INPUT_LABEL, L"Start nonce (decimal)");
    edit(ID_STARTNONCE, L"0");
    HWND r1 = CreateWindowExW(0, L"BUTTON", L"Demo difficulty (leading zero bits)",
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | WS_GROUP,
                              0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_MODE_LEAD, nullptr, nullptr);
    SendMessageW(r1, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(r1, BM_SETCHECK, BST_CHECKED, 0);
    HWND r2 = CreateWindowExW(0, L"BUTTON", L"Compare against nBits target",
                              WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                              0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_MODE_TARGET, nullptr, nullptr);
    SendMessageW(r2, WM_SETFONT, (WPARAM)g_font, TRUE);
    g_demoControls.push_back(r1); g_demoControls.push_back(r2);
    SetWindowSubclass(r1, FocusProc, 2, 0);
    SetWindowSubclass(r2, FocusProc, 2, 0);
    g_buildDemo = false;
    label(UI_DIFFICULTY_LABEL, L"Demo difficulty:");
    HWND trk = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | TBS_HORZ | TBS_AUTOTICKS,
                               0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_LEADBITS, nullptr, nullptr);
    SendMessageW(trk, TBM_SETRANGE, TRUE, MAKELPARAM(8, 56));
    SendMessageW(trk, TBM_SETPOS, TRUE, 20);
    SendMessageW(trk, TBM_SETTICFREQ, 4, 0);
    SetWindowSubclass(trk, FocusProc, 2, 0);
    label(ID_DIFFICULTY_TEXT, L"");
    g_buildDemo = true;
    button(ID_START, L"Start &Demo");
    button(ID_VERIFY, L"Verify Genesis");
    button(ID_RESET, L"Reset demo fields");
    g_buildDemo = false;
    label(UI_ACTIVITY_TITLE, L"Activity log", true);
    label(ID_COMMS, L"Comms: not connected");
    label(ID_COMMS_DETAIL, L"Last RX: none | jobs: 0");
    button(ID_COPY_LOG, L"Copy log");
    button(ID_CLEAR_LOG, L"Clear log");
    HWND log = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                               0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_LOG, nullptr, nullptr);
    SendMessageW(log, WM_SETFONT, (WPARAM)g_mono, TRUE);
    SendMessageW(log, EM_SETLIMITTEXT, 65536, 0);

    SetWindowSubclass(log, EditProc, 1, 0);
    button(ID_MONITOR_TOGGLE, L"Monitor / history");
    label(ID_MONITOR_TITLE, L"Local worker progress", true);
    label(ID_HISTORY_LABEL, L"History loading...");
    button(ID_EXPORT_HISTORY, L"Export CSV");
    HWND range = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_HISTORY_RANGE, nullptr, nullptr);
    SendMessageW(range, WM_SETFONT, (WPARAM)g_font, TRUE);
    SetWindowTheme(range, L"DarkMode_CFD", nullptr);
    SetWindowSubclass(range, FocusProc, 2, 0);
    for (const wchar_t* caption : {L"Last hour", L"Last 24 hours", L"Last 30 days"})
        SendMessageW(range, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(caption));
    SendMessageW(range, CB_SETCURSEL, 0, 0);
    HWND workers = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"Workers are stopped.",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_WORKERS_LIST, nullptr, nullptr);
    SendMessageW(workers, WM_SETFONT, (WPARAM)g_mono, TRUE);
    SetWindowSubclass(workers, EditProc, 1, 0);
    auto monitorList = [&](int id, const wchar_t* text) {
        HWND control = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)id, nullptr, nullptr);
        SendMessageW(control, WM_SETFONT, (WPARAM)g_mono, TRUE);
        SetWindowSubclass(control, EditProc, 1, 0);
    };
    monitorList(ID_SENSOR_STATUS, L"Checking local sensors...");
    label(ID_SENSOR_TITLE, L"Temperature / power", true);
    button(ID_LIBRE_TOGGLE, L"Use Libre sensors");
    label(ID_RIG_TITLE, L"Remote rigs (read-only)", true);
    label(ID_RIG_HELP, L"Add your own cgminer-compatible IPv4 API. Plaintext: use a trusted network or VPN.");
    edit(ID_RIG_ADDRESS, L"");
    SendDlgItemMessageW(hwnd, ID_RIG_ADDRESS, EM_SETCUEBANNER, FALSE, (LPARAM)L"Rig IPv4 address");
    edit(ID_RIG_PORT, L"4028");
    button(ID_RIG_ADD, L"Add rig");
    HWND rigs = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_RIG_SELECT, nullptr, nullptr);
    SendMessageW(rigs, WM_SETFONT, (WPARAM)g_font, TRUE);
    SetWindowTheme(rigs, L"DarkMode_CFD", nullptr);
    SetWindowSubclass(rigs, FocusProc, 2, 0);
    button(ID_RIG_REMOVE, L"Remove");
    monitorList(ID_RIG_STATUS, L"No rigs added.");
    for (int id : {ID_LOG, ID_WALLET_ADDRESS, ID_BESTHASH, ID_TARGETLINE, ID_FOUND_LIST,
        ID_WORKERS_LIST, ID_SENSOR_STATUS, ID_RIG_ADDRESS, ID_RIG_PORT, ID_RIG_STATUS})
        SetWindowTheme(GetDlgItem(hwnd, id), L"DarkMode_CFD", nullptr);
    validateAddress();
    syncControls();
    layoutControls();
}

static void updateLeadLabel(HWND hwnd) {
    int pos = (int)SendMessageW(GetDlgItem(hwnd, ID_LEADBITS), TBM_GETPOS, 0, 0);
    double expected = std::pow(2.0, pos);
    std::wstringstream es;
    if (expected >= 1e15) es << std::fixed << std::setprecision(1) << expected / 1e15 << L"Q";
    else if (expected >= 1e12) es << std::fixed << std::setprecision(1) << expected / 1e12 << L"T";
    else if (expected >= 1e9) es << std::fixed << std::setprecision(1) << expected / 1e9 << L"B";
    else if (expected >= 1e6) es << std::fixed << std::setprecision(1) << expected / 1e6 << L"M";
    else if (expected >= 1e3) es << std::fixed << std::setprecision(1) << expected / 1e3 << L"K";
    else es << (long long)expected;
    setText(ID_DIFFICULTY_TEXT, std::to_wstring(pos) + L" bits / ~" + es.str() + L" guesses");
    (void)hwnd;
}

static void layoutControls() {
    if (!g_main || !GetDlgItem(g_main, ID_LOG)) return;
    RECT client; GetClientRect(g_main, &client);
    int width = MulDiv(client.right, 96, g_dpi);
    int inner = std::max(620, width - 48);
    int x = 24, y = 44;
    auto oldCards = g_cards;
    RECT oldCpuArt = g_cpuArt, oldGpuArt = g_gpuArt, oldCpuMeter = g_cpuMeter,
         oldGpuMeter = g_gpuMeter, oldGraph = g_graph, oldHistoryGraph = g_historyGraph;
    bool layoutChanged = false;
    g_cards.clear();
    std::vector<std::pair<HWND, bool>> visibility;
    auto show = [&](HWND control, bool visible) {
        visibility.emplace_back(control, visible);
    };
    auto moveWindow = [&](HWND control, int left, int top, int w, int h) {
        RECT current{};
        GetWindowRect(control, &current);
        MapWindowPoints(nullptr, g_main, reinterpret_cast<POINT*>(&current), 2);
        int targetX = px(left), targetY = px(top) - g_scroll;
        int targetWidth = px(std::max(1, w)), targetHeight = px(std::max(1, h));
        bool heightChanged = current.bottom - current.top != targetHeight;
        if (heightChanged && g_layoutDpi == g_dpi) {
            wchar_t name[32]{};
            GetClassNameW(control, name, 32);
            // A closed combo box reports its field height, not its drop-down height.
            if (_wcsicmp(name, L"ComboBox") == 0) heightChanged = false;
        }
        if (current.left != targetX || current.top != targetY ||
            current.right - current.left != targetWidth || heightChanged) {
            MoveWindow(control, targetX, targetY, targetWidth, targetHeight, FALSE);
            layoutChanged = true;
        }
    };
    auto move = [&](int id, int left, int top, int w, int h) {
        moveWindow(GetDlgItem(g_main, id), left, top, w, h);
    };
    auto card = [&](int top, int height) {
        g_cards.push_back(RECT{px(x - 12), px(top) - g_scroll, px(x + inner + 12), px(top + height) - g_scroll});
    };
    auto area = [&](int left, int top, int w, int h) -> RECT {
        return {px(left), px(top) - g_scroll, px(left + w), px(top + h) - g_scroll};
    };
    moveWindow(g_banner, 16, 6, 220, 30);
    move(ID_STATUS, 244, 12, width - 380, 24);
    move(ID_SETUP, width - 120, 8, 104, 28);
    show(GetDlgItem(g_main, UI_SUBTITLE), false);
    show(GetDlgItem(g_main, UI_ADDRESS_HINT), false);
    show(GetDlgItem(g_main, UI_STATS_TITLE), false);
    card(y, 126);
    move(UI_ADDRESS_TITLE, x, y + 8, inner - 422, 22);
    move(ID_WALLET_PASTE, x + inner - 414, y + 6, 60, 26);
    move(ID_WALLET_COPY, x + inner - 346, y + 6, 64, 26);
    move(ID_CHECK_ADDRESS, x + inner - 274, y + 6, 64, 26);
    move(ID_CLEAR_ADDRESS, x + inner - 202, y + 6, 104, 26);
    move(ID_CKPOOL_STATS, x + inner - 90, y + 6, 90, 26);
#if 0
    move(ID_WALLET_OPEN, x + inner - 126, y + 6, 126, 26);
#endif
    move(ID_WALLET_ADDRESS, x, y + 38, inner, 26);
    move(ID_ADDRESS_FEEDBACK, x, y + 68, inner, 32);
    move(ID_CLIPBOARD_STATUS, x, y + 100, inner, 22);
    move(ID_CONNECTION, x, 178, inner, 18);

    int full = inner;
    if (!g_hardwareStacked && full < 820) g_hardwareStacked = true;
    else if (g_hardwareStacked && full > 880) g_hardwareStacked = false;
    bool stackedHardware = g_hardwareStacked;
    y = 200;
    int metricsTop = y + 184;
    if (!stackedHardware) {
        inner = (full - 32) / 2;
        card(y, 160);
        move(ID_CPU_NAME, x, y + 8, inner, 36);
        g_cpuArt = area(x, y + 44, 110, 60);
        g_cpuMeter = area(x + inner - 88, y + 42, 84, 84);
        move(ID_CPU_RATE, x + 112, y + 66, std::max(84, inner - 204), 26);
        move(ID_CPU_USAGE, x, y + 106, inner - 92, 20);
        move(ID_CPU_LABEL, x, y + 134, 84, 20);
        move(ID_CPU_THREADS, x + 86, y + 128, 72, 240);
        for (size_t i = 0; i < g_threadPresets.size(); ++i) {
            int id = ID_THREAD_FIRST + static_cast<int>(i);
            bool show = inner >= 384;
            visibility.emplace_back(GetDlgItem(g_main, id), show);
            if (show) move(id, x + 170 + static_cast<int>(i) * 34, y + 128, 28, 26);
        }
        x += inner + 32;
        card(y, 160);
        move(ID_GPU_NAME, x, y + 8, inner, 36);
        g_gpuArt = area(x, y + 44, 116, 60);
        g_gpuMeter = area(x + inner - 88, y + 42, 84, 84);
        move(ID_GPU_RATE, x + 120, y + 66, std::max(84, inner - 212), 26);
        move(ID_GPU_USAGE, x, y + 106, inner - 92, 20);
        move(ID_GPU_ENABLE, x, y + 128, 94, 26);
        move(ID_GPU_DEVICE, x + 100, y + 128, std::max(120, inner - 100), 240);
    } else {
        inner = full;
        card(y, 160);
        move(ID_CPU_NAME, x, y + 8, inner, 36);
        g_cpuArt = area(x, y + 44, 110, 60);
        g_cpuMeter = area(x + inner - 88, y + 42, 84, 84);
        move(ID_CPU_RATE, x + 112, y + 66, std::max(84, inner - 204), 26);
        move(ID_CPU_USAGE, x, y + 106, inner - 92, 20);
        move(ID_CPU_LABEL, x, y + 134, 84, 20);
        move(ID_CPU_THREADS, x + 86, y + 128, 72, 240);
        for (size_t i = 0; i < g_threadPresets.size(); ++i) {
            int id = ID_THREAD_FIRST + static_cast<int>(i);
            bool show = inner >= 468;
            visibility.emplace_back(GetDlgItem(g_main, id), show);
            if (show) move(id, x + 170 + static_cast<int>(i) * 34, y + 128, 28, 26);
        }
        y += 176;
        card(y, 160);
        move(ID_GPU_NAME, x, y + 8, inner, 36);
        g_gpuArt = area(x, y + 44, 116, 60);
        g_gpuMeter = area(x + inner - 88, y + 42, 84, 84);
        move(ID_GPU_RATE, x + 120, y + 66, std::max(84, inner - 212), 26);
        move(ID_GPU_USAGE, x, y + 106, inner - 92, 20);
        move(ID_GPU_ENABLE, x, y + 128, 94, 26);
        move(ID_GPU_DEVICE, x + 100, y + 128, std::max(120, inner - 100), 240);
        metricsTop = y + 184;
    }
    x = 24;
    inner = full;
    int nonceTop = metricsTop - 20;
    move(ID_NONCE_OPTIONS, x, nonceTop - 3, 134, 24);
    int hintWidth = inner - 142;
    show(GetDlgItem(g_main, ID_HARDWARE_HINT), hintWidth >= 100);
    if (hintWidth >= 100) move(ID_HARDWARE_HINT, x + 140, nonceTop, hintWidth, 18);
    y = metricsTop;
    const int nonceOptions[] = {UI_SOLO_NONCE_LABEL, ID_SOLO_NONCE_RANDOM, ID_SOLO_NONCE_FIXED, ID_SOLO_STARTNONCE,
        ID_NONCE_GENESIS, ID_NONCE_CLOCK, ID_NONCE_HISTORY, ID_FULL_CYCLE, ID_QUICK_WORK,
        ID_NONCE_EXPLANATION, ID_EFFICIENCY_EXPLANATION, ID_HEADERS_SYNC, ID_HEADERS_IMPORT,
        ID_HEADERS_CANCEL, ID_HEADERS_STATUS, ID_HEADERS_MODEL, ID_HEADERS_TRIALS,
        ID_HEADERS_HEIGHT, ID_HEADERS_QUERY, ID_HEADERS_AUTO, UI_HEADERS_HEIGHT, ID_SOLVER_ENABLE, ID_HISTORY_PARALLEL};
    for (int id : nonceOptions)
        show(GetDlgItem(g_main, id), g_nonceOptionsExpanded);
    if (g_nonceOptionsExpanded) {
        card(y, 378);
        move(UI_SOLO_NONCE_LABEL, x, y + 6, 96, 20);
        move(ID_SOLO_NONCE_RANDOM, x + 100, y + 2, 118, 24);
        move(ID_SOLO_NONCE_FIXED, x + 222, y + 2, 128, 24);
        move(ID_SOLO_STARTNONCE, x + 354, y + 1, 76, 24);
        move(ID_NONCE_EXPLANATION, x, y + 38, inner, 20);
        move(ID_NONCE_GENESIS, x, y + 60, 224, 25);
        move(ID_NONCE_CLOCK, x + 232, y + 60, 198, 25);
        move(ID_NONCE_HISTORY, x, y + 92, 250, 26);
        move(ID_HEADERS_SYNC, x + 258, y + 92, 114, 26);
        move(ID_HEADERS_IMPORT, x + 380, y + 92, 130, 26);
        move(ID_HEADERS_CANCEL, x + 518, y + 92, 102, 26);
        move(UI_HEADERS_HEIGHT, x, y + 132, 48, 20);
        move(ID_HEADERS_HEIGHT, x + 50, y + 128, 90, 26);
        move(ID_HEADERS_QUERY, x + 148, y + 128, 142, 26);
        move(ID_HEADERS_AUTO, x + 310, y + 128, 190, 26);
        move(ID_SOLVER_ENABLE, x, y + 162, 250, 26);
        move(ID_HISTORY_PARALLEL, x + 258, y + 162, 250, 26);
        move(ID_HEADERS_STATUS, x, y + 194, inner, 40);
        move(ID_HEADERS_MODEL, x, y + 238, inner, 40);
        move(ID_HEADERS_TRIALS, x, y + 284, inner, 40);
        move(ID_EFFICIENCY_EXPLANATION, x, y + 324, inner, 20);
        move(ID_FULL_CYCLE, x, y + 348, 255, 24);
        move(ID_QUICK_WORK, x + 266, y + 348, 230, 24);
        y += 388;
    }
    card(y, 58);
    int col = (inner - 280) / 3;
    const int labels[] = {UI_RATE_LABEL, UI_TOTAL_LABEL, UI_TIME_LABEL, UI_NONCE_LABEL};
    const int values[] = {ID_HASHRATE, ID_TOTAL, ID_ELAPSED, ID_CURNONCE};
    for (int i = 0; i < 3; ++i) {
        move(labels[i], x + i * col, y + 6, col - 8, 18);
        move(values[i], x + i * col, y + 26, col - 8, 24);
    }
    move(ID_START_SOLO, x + inner - 270, y + 10, 154, 38);
    move(ID_STOP, x + inner - 108, y + 10, 108, 38);
    int winStatusWidth = std::min(460, inner / 2);
    int statusTop = y + 58;
    move(ID_SHARES, x, statusTop, inner - winStatusWidth - 12, 18);
    move(ID_WIN_STATUS, x + inner - winStatusWidth, statusTop, winStatusWidth, 18);
    move(ID_GRAPH_LABEL, x, statusTop + 24, 192, 22);
    bool separateDifficultyRow = inner < 740;
    int difficultyLeft = separateDifficultyRow ? x : x + inner - 438;
    int difficultyTop = statusTop + (separateDifficultyRow ? 52 : 18);
    g_graph = area(x + 200, statusTop + 18,
        separateDifficultyRow ? inner - 200 : difficultyLeft - x - 208, 28);
    move(UI_DIFFICULTY_LABEL, difficultyLeft, difficultyTop + 6, 100, 22);
    move(ID_LEADBITS, difficultyLeft + 100, difficultyTop, 130, 32);
    move(ID_DIFFICULTY_TEXT, difficultyLeft + 238, difficultyTop + 6, 200, 22);
    int difficultyExtra = separateDifficultyRow ? 36 : 0;
    move(ID_DETAILS, x, statusTop + 52 + difficultyExtra, 150, 26);
    move(ID_MONITOR_TOGGLE, x + 156, statusTop + 52 + difficultyExtra, 150, 26);
    move(ID_DEMO_TOGGLE, x + 312, statusTop + 52 + difficultyExtra, inner - 440, 26);
    move(ID_CLEAR_STATS, x + inner - 120, statusTop + 52 + difficultyExtra, 120, 26);
    y = statusTop + 84 + difficultyExtra;
    const int details[] = {UI_NONCE_LABEL, ID_CURNONCE, UI_BEST_LABEL, ID_BESTHASH,
        ID_COPY_HASH, UI_TARGET_LABEL, ID_TARGETLINE, ID_COPY_TARGET, UI_SOLO_WARNING, ID_USAGE};
    for (int id : details) show(GetDlgItem(g_main, id), g_detailsExpanded);
    if (g_detailsExpanded) {
        card(y, 164);
        move(UI_NONCE_LABEL, x, y + 10, 64, 20);
        move(ID_CURNONCE, x + 70, y + 10, inner - 70, 20);
        move(UI_BEST_LABEL, x, y + 42, 64, 20);
        move(ID_BESTHASH, x + 70, y + 38, inner - 166, 26);
        move(ID_COPY_HASH, x + inner - 90, y + 38, 90, 26);
        move(UI_TARGET_LABEL, x, y + 74, 64, 20);
        move(ID_TARGETLINE, x + 70, y + 70, inner - 166, 26);
        move(ID_COPY_TARGET, x + inner - 90, y + 70, 90, 26);
        move(ID_USAGE, x, y + 102, inner, 32);
        move(UI_SOLO_WARNING, x, y + 138, inner, 22);
        y += 174;
    }
    for (HWND h : g_demoControls) show(h, g_demoExpanded);
    if (g_demoExpanded) {
        card(y, 382);
        move(UI_DEMO_HINT, x, y + 16, inner, 24);
        int half = inner / 2;
        move(UI_VERSION_LABEL, x, y + 48, 160, 24);
        move(ID_VERSION, x + 166, y + 44, half - 178, 32);
        move(UI_TIME_INPUT_LABEL, x + half, y + 48, 156, 24);
        move(ID_TIME, x + half + 160, y + 44, half - 160, 32);
        move(UI_PREV_LABEL, x, y + 88, inner, 24);
        move(ID_PREV, x, y + 116, inner, 32);
        move(UI_MERKLE_LABEL, x, y + 158, inner, 24);
        move(ID_MERKLE, x, y + 186, inner, 32);
        move(UI_BITS_LABEL, x, y + 232, 120, 24);
        move(ID_BITS, x + 128, y + 228, half - 140, 32);
        move(UI_NONCE_INPUT_LABEL, x + half, y + 232, 156, 24);
        move(ID_STARTNONCE, x + half + 160, y + 228, half - 160, 32);
        move(ID_MODE_LEAD, x, y + 274, half, 26);
        move(ID_MODE_TARGET, x + half, y + 274, half, 26);
        move(ID_START, x, y + 322, 160, 36);
        move(ID_VERIFY, x + 172, y + 322, 160, 36);
        move(ID_RESET, x + 344, y + 322, 160, 36);
        y += 398;
    }
    bool compactComms = inner >= 900;
    int logHeight = std::max(compactComms ? 100 : 132,
        static_cast<int>(client.bottom * 96 / g_dpi) - y - 12);
    card(y, logHeight);
    int leftWidth = (inner - 16) / 2;
    int rightX = x + leftWidth + 16;
    int rightWidth = inner - leftWidth - 16;
    if (compactComms) {
        move(ID_COMMS, x, y + 2, leftWidth, 18);
        move(ID_COMMS_DETAIL, rightX, y + 2, rightWidth, 18);
    } else {
        move(ID_COMMS, x, y + 2, inner, 18);
        move(ID_COMMS_DETAIL, x, y + 20, inner, 18);
    }
    int headingTop = y + (compactComms ? 22 : 40);
    move(UI_ACTIVITY_TITLE, x, headingTop + 4, leftWidth - 184, 22);
    move(ID_COPY_LOG, x + leftWidth - 178, headingTop, 86, 26);
    move(ID_CLEAR_LOG, x + leftWidth - 88, headingTop, 88, 26);
    move(ID_FOUND_HINT, rightX, headingTop + 4, rightWidth - 160, 22);
    move(ID_TRACK_BLOCKS, rightX + rightWidth - 154, headingTop, 154, 26);
    int contentTop = headingTop + 32;
    int contentHeight = logHeight - (contentTop - y) - 10;
    move(ID_LOG, x, contentTop, leftWidth, contentHeight);
    move(ID_FOUND_LIST, rightX, contentTop, rightWidth, contentHeight);
    y += logHeight;
    for (int id : {ID_MONITOR_TITLE, ID_WORKERS_LIST, ID_HISTORY_RANGE, ID_EXPORT_HISTORY, ID_HISTORY_LABEL,
        ID_SENSOR_TITLE, ID_SENSOR_STATUS, ID_LIBRE_TOGGLE, ID_RIG_TITLE, ID_RIG_HELP, ID_RIG_ADDRESS, ID_RIG_PORT, ID_RIG_ADD,
        ID_RIG_SELECT, ID_RIG_REMOVE, ID_RIG_STATUS})
        show(GetDlgItem(g_main, id), g_monitorExpanded);
    g_historyGraph = {};
    if (g_monitorExpanded) {
        y += 12;
        card(y, 594);
        move(ID_MONITOR_TITLE, x, y + 8, inner - 240, 22);
        move(ID_HISTORY_RANGE, x + inner - 232, y + 4, 130, 180);
        move(ID_EXPORT_HISTORY, x + inner - 96, y + 4, 96, 26);
        move(ID_WORKERS_LIST, x, y + 34, inner, 96);
        move(ID_SENSOR_TITLE, x, y + 138, inner - 190, 22);
        move(ID_LIBRE_TOGGLE, x + inner - 180, y + 134, 180, 26);
        move(ID_SENSOR_STATUS, x, y + 164, inner, 60);
        move(ID_HISTORY_LABEL, x, y + 230, inner, 22);
        g_historyGraph = area(x, y + 258, inner, 100);
        move(ID_RIG_TITLE, x, y + 366, inner, 22);
        move(ID_RIG_HELP, x, y + 393, inner, 22);
        move(ID_RIG_ADDRESS, x, y + 420, 165, 26);
        move(ID_RIG_PORT, x + 172, y + 420, 65, 26);
        move(ID_RIG_ADD, x + 244, y + 420, 85, 26);
        move(ID_RIG_SELECT, x + 336, y + 420, inner - 434, 180);
        move(ID_RIG_REMOVE, x + inner - 92, y + 420, 92, 26);
        move(ID_RIG_STATUS, x, y + 454, inner, 126);
        y += 606;
    }
    g_contentHeight = px(y + 12);
    int maximum = std::max<int>(0, g_contentHeight - client.bottom);
    if (g_scroll > maximum) {
        g_scroll = maximum;
        layoutControls();
        return;
    }
    std::vector<std::pair<HWND, bool>> visibilityChanges;
    for (const auto& entry : visibility) {
        bool currentlyVisible = (GetWindowLongPtrW(entry.first, GWL_STYLE) & WS_VISIBLE) != 0;
        if (currentlyVisible != entry.second) visibilityChanges.push_back(entry);
    }
    if (!visibilityChanges.empty()) {
        HDWP pending = BeginDeferWindowPos(static_cast<int>(visibilityChanges.size()));
        for (const auto& entry : visibilityChanges) {
            if (!pending) break;
            pending = DeferWindowPos(pending, entry.first, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW |
                (entry.second ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        }
        bool applied = pending && EndDeferWindowPos(pending);
        if (!applied) {
            appendLog(L"Windows could not batch panel visibility; using individual updates.");
            for (const auto& entry : visibilityChanges)
                ShowWindow(entry.first, entry.second ? SW_SHOW : SW_HIDE);
        }
        layoutChanged = true;
    }
    SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS};
    info.nMin = 0; info.nMax = g_contentHeight - 1;
    info.nPage = client.bottom; info.nPos = g_scroll;
    SetScrollInfo(g_main, SB_VERT, &info, TRUE);
    if (oldCards.size() != g_cards.size() ||
        !std::equal(oldCards.begin(), oldCards.end(), g_cards.begin(),
            [](const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; }) ||
        !EqualRect(&oldCpuArt, &g_cpuArt) || !EqualRect(&oldGpuArt, &g_gpuArt) ||
        !EqualRect(&oldCpuMeter, &g_cpuMeter) || !EqualRect(&oldGpuMeter, &g_gpuMeter) ||
        !EqualRect(&oldGraph, &g_graph) || !EqualRect(&oldHistoryGraph, &g_historyGraph))
        layoutChanged = true;
    g_layoutDpi = g_dpi;
    if (layoutChanged)
        RedrawWindow(g_main, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME | RDW_NOERASE);
}

static void ensureVisible(HWND control) {
    if (!g_main || !IsWindowVisible(control)) return;
    RECT bounds, client;
    GetWindowRect(control, &bounds);
    MapWindowPoints(nullptr, g_main, reinterpret_cast<POINT*>(&bounds), 2);
    GetClientRect(g_main, &client);
    int scroll = g_scroll;
    if (bounds.top < px(8)) scroll += bounds.top - px(8);
    else if (bounds.bottom > client.bottom - px(8)) scroll += bounds.bottom - client.bottom + px(8);
    scroll = std::max(0, std::min(scroll, std::max<int>(0, g_contentHeight - client.bottom)));
    if (scroll != g_scroll) { g_scroll = scroll; layoutControls(); }
}

static void rebuildFonts() {
    HFONT old[] = {g_font, g_mono, g_clipFont, g_titleFont, g_bubbleTitle};
    auto font = [](int size, int weight, const wchar_t* name) {
        return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, name);
    };
    g_font = font(13, FW_NORMAL, L"Segoe UI");
    g_mono = font(13, FW_NORMAL, L"Consolas");
    g_clipFont = font(11, FW_NORMAL, L"Consolas");
    g_titleFont = font(22, FW_BOLD, L"Segoe UI");
    g_bubbleTitle = font(16, FW_SEMIBOLD, L"Segoe UI");
    if (g_main) {
        EnumChildWindows(g_main, [](HWND h, LPARAM) -> BOOL {
            wchar_t name[32]; GetClassNameW(h, name, 32);
            SendMessageW(h, WM_SETFONT, (WPARAM)(wcscmp(name, L"Edit") == 0 ? g_mono : g_font), TRUE);
            return TRUE;
        }, 0);
        SendMessageW(g_banner, WM_SETFONT, (WPARAM)g_titleFont, TRUE);
        SendDlgItemMessageW(g_main, ID_CLIPBOARD_STATUS, WM_SETFONT, (WPARAM)g_clipFont, TRUE);
        for (HWND h : g_headings) SendMessageW(h, WM_SETFONT, (WPARAM)g_bubbleTitle, TRUE);
    }
    if (g_bubble) EnumChildWindows(g_bubble, [](HWND h, LPARAM) -> BOOL {
        SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE); return TRUE;
    }, 0);
    for (HFONT h : old) if (h) DeleteObject(h);
}

static void copyOutput(int id, const wchar_t* emptyMessage) {
    std::wstring text = getText(id);
    if (text.empty()) {
        appendLog(emptyMessage);
        ensureVisible(GetDlgItem(g_main, ID_LOG));
        return;
    }
    if (copyToClipboard(text) && id != ID_LOG) appendLog(L"Copied to clipboard.");
}

static void drawBubble(HDC dc, HWND control, RECT bounds, bool pressed, bool focused) {
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    int id = GetDlgCtrlID(control);
    bool enabled = IsWindowEnabled(control) != FALSE;
    LONG_PTR style = GetWindowLongPtrW(control, GWL_STYLE);
    bool checked = (id == ID_GPU_ENABLE || (style & BS_PUSHLIKE)) &&
        SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
    bool preset = id >= ID_THREAD_FIRST && static_cast<size_t>(id - ID_THREAD_FIRST) < g_threadPresets.size();
    if (preset) checked = SendDlgItemMessageW(g_main, ID_CPU_THREADS, CB_GETCURSEL, 0, 0) ==
        g_threadPresets[static_cast<size_t>(id - ID_THREAD_FIRST)];
    POINT cursor; GetCursorPos(&cursor);
    RECT screen; GetWindowRect(control, &screen);
    bool hover = enabled && PtInRect(&screen, cursor);
    bool primary = id == ID_START_SOLO || checked;
    RECT mapped = screen;
    MapWindowPoints(nullptr, g_main, reinterpret_cast<POINT*>(&mapped), 2);
    POINT center{(mapped.left + mapped.right) / 2, (mapped.top + mapped.bottom) / 2};
    COLORREF base = CLR_BG;
    for (const auto& card : g_cards) if (PtInRect(&card, center)) { base = CLR_CARD; break; }
    auto background = CreateSolidBrush(base);
    FillRect(dc, &bounds, background);
    DeleteObject(background);
    auto r = dashboard::rect(bounds);
    r.Inflate(-1.5f, -1.5f);
    Color fill = primary ? Color(255, 102, 80, 196) : Color(255, 34, 46, 66);
    Color edge = primary ? Color(255, 170, 150, 247) : Color(255, 64, 81, 110);
    if (!enabled) {
        fill = checked ? Color(255, 113, 89, 205) : Color(255, 22, 31, 47);
        edge = checked ? Color(255, 170, 150, 247) : Color(255, 44, 56, 76);
    }
    else if (pressed) fill = primary ? Color(255, 77, 58, 159) : Color(255, 24, 35, 53);
    else if (hover) { fill = primary ? Color(255, 117, 94, 213) : Color(255, 45, 59, 82); edge = Color(255, 161, 179, 212); }
    dashboard::panel(g, r, static_cast<REAL>(px(7)), fill, fill, edge);
    std::wstring caption = getText(id);
    if (id == ID_GPU_ENABLE) caption = checked ? L"GPU ON" : L"GPU OFF";
    if (preset) caption = std::to_wstring(g_threadPresets[static_cast<size_t>(id - ID_THREAD_FIRST)]);
    if (caption.find(L"&&") != std::wstring::npos) {
        size_t pos = caption.find(L"&&");
        caption.replace(pos, 2, L"\x01");
    }
    caption.erase(std::remove(caption.begin(), caption.end(), L'&'), caption.end());
    std::replace(caption.begin(), caption.end(), L'\x01', L'&');
    dashboard::text(g, dc, g_font, caption, r,
        dashboard::color(enabled || checked ? CLR_INK : CLR_MUTED));
    if (focused && enabled) {
        RECT focus = bounds;
        InflateRect(&focus, -px(5), -px(5));
        SetTextColor(dc, CLR_INK);
        SetBkColor(dc, CLR_CARD);
        DrawFocusRect(dc, &focus);
    }
}

static void paintDashboard(HDC dc) {
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    for (const RECT& r : g_cards)
        dashboard::panel(g, dashboard::rect(r), static_cast<REAL>(px(16)),
            dashboard::color(CLR_CARD), dashboard::color(CLR_CARD), Color(255, 48, 65, 94));
    dashboard::hardware(g, g_cpuArt, CLR_ACCENT, false);
    dashboard::hardware(g, g_gpuArt, CLR_MINT, true);
    dashboard::gauge(g, dc, g_font, g_cpuMeter, CLR_ACCENT,
        g_usageSample.cpu, g_usageSample.cpuValid, L"CPU", g_dpi);
    dashboard::gauge(g, dc, g_font, g_gpuMeter, CLR_MINT,
        g_usageSample.gpu, g_usageSample.gpuValid, L"GPU", g_dpi);
    dashboard::graph(g, g_graph, g_rateHistory, CLR_MINT);
    if (g_monitorExpanded) dashboard::historyGraph(g, g_historyGraph, g_historyBuckets, CLR_MINT);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        try {
            static dashboard::Runtime drawing;
        } catch (const std::runtime_error& error) {
            std::string text = error.what();
            std::wstring message(text.begin(), text.end());
            MessageBoxW(hwnd, message.c_str(), L"Dashboard startup failed", MB_ICONERROR);
            return -1;
        }
        g_main = hwnd;
        g_layoutDpi = 0;
        g_commsLogPath = nonce_db::instance().path().parent_path() / L"communications.log";
        createControls(hwnd);
        updateLeadLabel(hwnd);

        // Menu bar
        HMENU bar = CreateMenu();
        HMENU hFile = CreatePopupMenu();
        AppendMenuW(hFile, MF_STRING, ID_MENU_EXIT, L"E&xit");
        HMENU hHelp = CreatePopupMenu();
        AppendMenuW(hHelp, MF_STRING, ID_MENU_TOUR, L"&Guided Tour\tF1");
        AppendMenuW(hHelp, MF_STRING, ID_MENU_MINING101, L"&Mining 101 (ELI5)");
        AppendMenuW(hHelp, MF_STRING, ID_MENU_ELECTRUM, L"&Receiving address");
        AppendMenuW(hHelp, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hHelp, MF_STRING, ID_MENU_ABOUT, L"&About");
        AppendMenuW(bar, MF_POPUP, (UINT_PTR)hFile, L"&File");
        AppendMenuW(bar, MF_POPUP, (UINT_PTR)hHelp, L"&Help");
        SetMenu(hwnd, bar);

        appendLog(L"Ready. Start Demo = practice. Start Solo = real CKPool work after confirmation.");
        appendLog(L"Solo mining on a CPU should be expected to earn nothing. No automatic startup or reconnect.");
        appendLog(L"Legacy nonce reference loaded (not an exclusion list): " +
            std::wstring(nonce_db::instance().path().wstring()) +
            L" (" + std::to_wstring(nonce_db::instance().size()) + L" entries).");
        appendLog(L"Solo communications history: " + g_commsLogPath.wstring());
        try {
            auto history = readWinningHistory();
            g_winningSummary = std::move(history.summary);
            g_winningModel = std::move(history.model);
            appendLog(L"Historical headers: " + winningHistoryPath().wstring() +
                L" (" + std::to_wstring(g_winningSummary.rows) + L" rows). Stored headers are an anchored snapshot, not live consensus.");
            g_winningNextSync = std::chrono::steady_clock::now() + std::chrono::minutes(10);
            displayWinningHistory();
        } catch (const std::exception& error) {
            std::wstring message = L"Historical database unavailable: " + widenMonitor(error.what());
            appendLog(message);
            setText(ID_HEADERS_STATUS, message);
        }
        try {
            auto history = std::make_unique<monitor_history::Store>(nonce_db::instance().path().parent_path() / L"mining-history");
            history->load(monitor_history::now());
            appendLog(L"Local mining history: " + history->path().wstring());
            g_monitorHistory = std::move(history);
        } catch (const std::exception& error) {
            std::string text = error.what();
            appendLog(L"Mining history unavailable: " + std::wstring(text.begin(), text.end()));
        }
        updateHistoryGraph();
        if (g_monitorHistory) {
            try {
                g_rigs = rig_monitor::load(g_monitorHistory->path() / L"rigs.csv");
                g_rigConfigAvailable = true;
            } catch (const std::exception& error) {
                appendLog(L"Remote rig configuration unavailable: " + widenMonitor(error.what()));
            }
            try {
                auto path = g_monitorHistory->path() / L"libre-sensors.txt";
                if (std::filesystem::exists(path)) {
                    std::ifstream in(path, std::ios::binary);
                    std::string setting((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    if (!in || (setting != "enabled\n" && setting != "disabled\n"))
                        throw std::runtime_error("Invalid Libre sensor setting");
                    g_libreEnabled = setting == "enabled\n";
                }
                g_libreConfigAvailable = true;
            } catch (const std::exception& error) {
                appendLog(L"Libre sensor settings unavailable: " + widenMonitor(error.what()));
            }
        }
        g_sensors = std::make_unique<sensor_monitor::Nvidia>();
        setText(ID_LIBRE_TOGGLE, g_libreEnabled ? L"Disable Libre sensors" : L"Use Libre sensors");
        updateSensors();
        refreshRigSelector();
        loadCandidateHistory();
        updateFindsDisplay();
        appendLog(L"This miner uses on-chain Bitcoin only (no Lightning mining).");
        appendLog(L"New here? Press F1 for a friendly guided tour.");
        AddClipboardFormatListener(hwnd);
        DWORD clipboardSequence = GetClipboardSequenceNumber();
        if (checkClipboardAddress()) g_clipboardSequence = clipboardSequence;
#if 0
        SetTimer(hwnd, ID_ELECTRUM_BOOT, 250, nullptr);
#endif
        return 0;
    }

    case WM_APP + 1:
        tourStart();
        return 0;

    case WM_DRAWITEM: {
        auto item = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (item->CtlType == ODT_BUTTON) {
            drawBubble(item->hDC, item->hwndItem, item->rcItem,
                (item->itemState & ODS_SELECTED) != 0, (item->itemState & ODS_FOCUS) != 0);
            return TRUE;
        }
        break;
    }
    case WM_NOTIFY: {
        auto notice = reinterpret_cast<NMHDR*>(lp);
        if (notice->code == NM_CUSTOMDRAW &&
            (notice->idFrom == ID_GPU_ENABLE || (GetWindowLongPtrW(notice->hwndFrom, GWL_STYLE) & BS_PUSHLIKE))) {
            auto draw = reinterpret_cast<NMCUSTOMDRAW*>(lp);
            if (draw->dwDrawStage == CDDS_PREPAINT) {
                drawBubble(draw->hdc, notice->hwndFrom, draw->rc,
                    (draw->uItemState & CDIS_SELECTED) != 0, GetFocus() == notice->hwndFrom);
                return CDRF_SKIPDEFAULT;
            }
        }
        break;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetTextColor(reinterpret_cast<HDC>(wp), CLR_INK);
        SetBkColor(reinterpret_cast<HDC>(wp), CLR_CARD);
        return reinterpret_cast<LRESULT>(g_cardBrush);
    case WM_CTLCOLORBTN:
        SetTextColor(reinterpret_cast<HDC>(wp), CLR_INK);
        SetBkColor(reinterpret_cast<HDC>(wp), CLR_CARD);
        return reinterpret_cast<LRESULT>(g_cardBrush);
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        SetBkMode(dc, TRANSPARENT);
        int id = GetDlgCtrlID((HWND)lp);
        COLORREF color = (HWND)lp == g_banner ? CLR_ACCENT : CLR_INK;
        if (id == ID_ADDRESS_FEEDBACK) color = g_addressValid ? CLR_MINT :
            (getText(ID_WALLET_ADDRESS).empty() ? CLR_MUTED : RGB(255, 154, 164));
        if (id == ID_CLIPBOARD_STATUS) {
            if (!g_clipboardHasAddress) color = CLR_MUTED;
            else color = g_clipboardAddressMatch ? CLR_MINT : RGB(255, 154, 164);
        }
        if (id == ID_WIN_STATUS) {
            if (g_blockStatusTone == BlockStatusTone::Green) color = CLR_MINT;
            else if (g_blockStatusTone == BlockStatusTone::Yellow) color = RGB(255, 214, 120);
            else if (g_blockStatusTone == BlockStatusTone::Red) color = RGB(255, 154, 164);
            else color = CLR_MUTED;
        }
        if ((id == ID_STATUS || id == ID_CONNECTION) && g_phase == SoloMiner::Phase::Error)
            color = RGB(255, 154, 164);
        if (id == ID_CPU_RATE || id == ID_CPU_USAGE) color = CLR_ACCENT;
        if (id == ID_GPU_RATE || id == ID_GPU_USAGE) color = CLR_MINT;
        SetTextColor(dc, color);
        RECT bounds; GetWindowRect(reinterpret_cast<HWND>(lp), &bounds);
        MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&bounds), 2);
        POINT center{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
        for (const auto& card : g_cards)
            if (PtInRect(&card, center)) return reinterpret_cast<LRESULT>(g_cardBrush);
        return reinterpret_cast<LRESULT>(g_bgBrush);
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT client{};
        GetClientRect(hwnd, &client);
        if (client.right <= client.left || client.bottom <= client.top) {
            EndPaint(hwnd, &ps);
            return 0;
        }
        HDC memoryDc = CreateCompatibleDC(dc);
        if (!memoryDc) {
            FillRect(dc, &ps.rcPaint, g_bgBrush);
            paintDashboard(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        HBITMAP buffer = CreateCompatibleBitmap(dc, client.right - client.left, client.bottom - client.top);
        if (!buffer) {
            DeleteDC(memoryDc);
            FillRect(dc, &ps.rcPaint, g_bgBrush);
            paintDashboard(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        HGDIOBJ oldBuffer = SelectObject(memoryDc, buffer);
        FillRect(memoryDc, &client, g_bgBrush);
        paintDashboard(memoryDc);
        BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top,
            ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top,
            memoryDc, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
        SelectObject(memoryDc, oldBuffer);
        DeleteObject(buffer);
        DeleteDC(memoryDc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        tourEnd();
        layoutControls();
        return 0;
    case WM_MOVE:
        tourEnd();
        return 0;
    case WM_GETMINMAXINFO: {
        auto info = reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize = {px(740), px(440)};
        return 0;
    }
    case WM_DPICHANGED: {
        g_dpi = HIWORD(wp);
        tourEnd();
        rebuildFonts();
        auto bounds = reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd, nullptr, bounds->left, bounds->top, bounds->right - bounds->left,
            bounds->bottom - bounds->top, SWP_NOZORDER | SWP_NOACTIVATE);
        layoutControls();
        return 0;
    }
    case WM_VSCROLL: {
        if (lp) break;
        SCROLLINFO info{sizeof(info), SIF_ALL};
        GetScrollInfo(hwnd, SB_VERT, &info);
        int next = g_scroll;
        switch (LOWORD(wp)) {
        case SB_LINEUP: next -= px(40); break;
        case SB_LINEDOWN: next += px(40); break;
        case SB_PAGEUP: next -= info.nPage; break;
        case SB_PAGEDOWN: next += info.nPage; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: next = info.nTrackPos; break;
        case SB_TOP: next = 0; break;
        case SB_BOTTOM: next = info.nMax; break;
        }
        int previous = g_scroll;
        g_scroll = std::max(0, std::min(next, std::max(0, info.nMax - (int)info.nPage + 1)));
        tourEnd();
        if (g_scroll != previous) layoutControls();
        return 0;
    }
    case WM_MOUSEWHEEL: {
        static int delta = 0;
        delta += GET_WHEEL_DELTA_WPARAM(wp);
        int steps = delta / WHEEL_DELTA;
        delta %= WHEEL_DELTA;
        RECT client; GetClientRect(hwnd, &client);
        int previous = g_scroll;
        g_scroll = std::max(0, std::min(g_scroll - steps * px(80),
            std::max<int>(0, g_contentHeight - client.bottom)));
        tourEnd();
        if (g_scroll != previous) layoutControls();
        return 0;
    }
    case WM_HSCROLL:
        if ((HWND)lp == GetDlgItem(hwnd, ID_LEADBITS)) { updateLeadLabel(hwnd); }
        return 0;
    case WM_CLIPBOARDUPDATE: {
        DWORD sequence = GetClipboardSequenceNumber();
        if (checkClipboardAddress()) g_clipboardSequence = sequence;
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int event = HIWORD(wp);
        if (id == ID_WALLET_ADDRESS && event == EN_CHANGE) {
            validateAddress();
            updateConnection();
            return 0;
        }
        if (id == ID_GPU_DEVICE && event == CBN_SELCHANGE) {
            LRESULT selected = SendDlgItemMessageW(hwnd, id, CB_GETCURSEL, 0, 0);
            if (selected != CB_ERR && static_cast<size_t>(selected) < g_gpuDevices.size())
                setText(ID_GPU_NAME, g_gpuDevices[static_cast<size_t>(selected)].name);
            return 0;
        }
        if (id == ID_CPU_THREADS && event == CBN_SELCHANGE) {
            syncControls();
            return 0;
        }
        if (id == ID_HISTORY_RANGE && event == CBN_SELCHANGE) {
            updateHistoryGraph();
            return 0;
        }
        if (id >= ID_THREAD_FIRST && static_cast<size_t>(id - ID_THREAD_FIRST) < g_threadPresets.size()) {
            if (!g_soloSession && !g_m.running.load()) {
                SendDlgItemMessageW(hwnd, ID_CPU_THREADS, CB_SETCURSEL,
                    g_threadPresets[static_cast<size_t>(id - ID_THREAD_FIRST)], 0);
                syncControls();
            }
            return 0;
        }
        if (lp && event != BN_CLICKED && id != ID_WALLET_ADDRESS) return 0;
        if ((id == ID_START || id == ID_START_SOLO || id == ID_VERIFY || id == ID_RESET ||
             id == ID_CLEAR_STATS) && (g_soloSession || g_m.running.load())) return 0;
        switch (id) {
        case ID_MONITOR_TOGGLE:
            g_monitorExpanded = !g_monitorExpanded;
            setText(ID_MONITOR_TOGGLE, g_monitorExpanded ? L"Hide monitoring" : L"Monitor / history");
            layoutControls();
            if (g_monitorExpanded) ensureVisible(GetDlgItem(hwnd, ID_WORKERS_LIST));
            break;
        case ID_EXPORT_HISTORY: exportMonitoringHistory(); break;
        case ID_RIG_ADD: addRig(); break;
        case ID_RIG_REMOVE: removeRig(); break;
        case ID_LIBRE_TOGGLE: toggleLibreSensors(); break;
        case ID_START:  startMining(); break;
        case ID_START_SOLO: startSolo(); break;
        case ID_STOP:   stopMining(false); break;
        case ID_VERIFY: stopMining(true); verifyGenesis(); break;
        case ID_MENU_TOUR:      tourStart(); break;
        case ID_MENU_MINING101: showMining101(); break;
        case ID_MENU_ELECTRUM:  showAddressHelp(); break;
        case ID_MENU_EXIT:      PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
        case ID_MENU_ABOUT:
            MessageBoxW(hwnd,
                L"Bitcoin Miner\n\n"
                L"SHA-256d demos and opt-in Stratum V1 solo mining.\n"
                L"CKPool supplies real work and handles block submission.\n"
                L"No expected CPU earnings; accepted shares are not payouts.\n\n"
                L"Press F1 for the guided tour.",
                L"About Bitcoin Miner", MB_ICONINFORMATION);
            break;
        case ID_RESET:
            setText(ID_VERSION, L"1");
            setText(ID_TIME, L"1231006505");
            setText(ID_PREV, L"0000000000000000000000000000000000000000000000000000000000000000");
            setText(ID_MERKLE, L"4a5e1e4baab89f3a32518a88c31bc87f618f76673e2cc77ab2127b7afdeda33b");
            setText(ID_BITS, L"1d00ffff");
            setText(ID_STARTNONCE, L"0");
            SendDlgItemMessageW(hwnd, ID_MODE_LEAD, BM_SETCHECK, BST_CHECKED, 0);
            SendDlgItemMessageW(hwnd, ID_MODE_TARGET, BM_SETCHECK, BST_UNCHECKED, 0);
            SendDlgItemMessageW(hwnd, ID_LEADBITS, TBM_SETPOS, TRUE, 20);
            updateLeadLabel(hwnd);
            syncControls();
            appendLog(L"Demo fields reset. Your receiving address was not changed.");
            break;
        case ID_WALLET_PASTE:
            if (!g_soloSession) pasteFromClipboard();
            break;
        case ID_WALLET_COPY: {
            std::wstring address;
            if (getValidWalletAddress(address) && copyToClipboard(address))
                appendLog(L"Validated mainnet receive address copied to clipboard.");
            break;
        }
#if 0
        case ID_WALLET_OPEN: openElectrum(); break;
#endif
        case ID_CKPOOL_STATS: openCkpoolStats(); break;
        case ID_CLEAR_ADDRESS: clearAddress(); break;
        case ID_CHECK_ADDRESS:
            validateAddress(true);
            ensureVisible(GetDlgItem(hwnd, ID_WALLET_ADDRESS));
            break;
        case ID_CLIPBOARD_STATUS:
            if (event == STN_CLICKED) {
                if (!checkClipboardAddress()) {
                    MessageBoxW(hwnd, L"Windows could not read the clipboard. Try again.",
                        L"Clipboard address", MB_ICONERROR);
                    break;
                }
                if (!g_clipboardHasAddress) {
                    MessageBoxW(hwnd, L"Copy a valid Bitcoin receiving address first.",
                        L"Clipboard address", MB_ICONINFORMATION);
                    break;
                }
                if (g_soloSession) {
                    MessageBoxW(hwnd, L"Stop solo mining before replacing the receiving address.",
                        L"Clipboard address", MB_ICONWARNING);
                    break;
                }
                replaceAddress(g_clipboardAddress);
                validateAddress(true);
                ensureVisible(GetDlgItem(hwnd, ID_WALLET_ADDRESS));
                appendLog(L"Applied detected clipboard address to the receiving address field.");
            }
            break;
        case ID_SETUP: showAddressHelp(); break;
        case ID_GPU_ENABLE: syncControls(); break;
        case ID_SOLO_NONCE_RANDOM:
        case ID_SOLO_NONCE_FIXED:
        case ID_NONCE_GENESIS:
        case ID_NONCE_CLOCK:
            SendDlgItemMessageW(hwnd, ID_HISTORY_PARALLEL, BM_SETCHECK, BST_UNCHECKED, 0);
            syncControls();
            break;
        case ID_NONCE_HISTORY:
            syncControls();
            break;
        case ID_HISTORY_PARALLEL:
            if (SendDlgItemMessageW(hwnd, ID_HISTORY_PARALLEL, BM_GETCHECK, 0, 0) == BST_CHECKED &&
                SendDlgItemMessageW(hwnd, ID_NONCE_HISTORY, BM_GETCHECK, 0, 0) != BST_CHECKED)
                SendDlgItemMessageW(hwnd, ID_NONCE_HISTORY, BM_CLICK, 0, 0);
            else
                syncControls();
            break;
        case ID_HEADERS_SYNC: startWinningHistory(); break;
        case ID_HEADERS_IMPORT: importWinningHeaders(); break;
        case ID_HEADERS_CANCEL:
            g_winningCancel = true;
            appendLog(L"Historical header cancellation requested; an active HTTPS request may take up to its timeout to finish.");
            break;
        case ID_HEADERS_QUERY: queryWinningHeader(); break;
        case ID_HEADERS_AUTO:
            g_winningAuto = SendDlgItemMessageW(hwnd, ID_HEADERS_AUTO, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g_winningNextSync = std::chrono::steady_clock::now() + std::chrono::minutes(10);
            appendLog(g_winningAuto ? L"Historical headers auto-sync enabled (10-minute interval)."
                                   : L"Historical headers auto-sync disabled; use Sync headers when wanted.");
            break;
        case ID_NONCE_OPTIONS:
            g_nonceOptionsExpanded = !g_nonceOptionsExpanded;
            syncControls();
            layoutControls();
            break;
        case ID_DETAILS:
            tourEnd();
            g_detailsExpanded = !g_detailsExpanded;
            setText(ID_DETAILS, g_detailsExpanded ? L"Hide technical details" : L"Technical details");
            layoutControls();
            break;
        case ID_TRACK_BLOCKS:
            if (!g_trackBlocks) {
                if (MessageBoxW(hwnd,
                    L"Check possible block hashes using mempool.space every 60 seconds?\n\n"
                    L"This sends your public IP address and candidate block hashes to mempool.space. "
                    L"No wallet address, password or recovery words are sent. "
                    L"Explorer reports are not proof of payout. A check already in progress may finish after you turn this off.",
                    L"Enable chain checking", MB_OKCANCEL | MB_ICONINFORMATION | MB_DEFBUTTON2) != IDOK) break;
                g_trackBlocks = true;
                setText(ID_TRACK_BLOCKS, L"Chain check: on");
                pollChainChecks();
            } else {
                g_trackBlocks = false;
                setText(ID_TRACK_BLOCKS, L"Chain check: off");
            }
            updateFindsDisplay();
            break;
        case ID_CLEAR_STATS: clearStats(); break;
        case ID_DEMO_TOGGLE:
            tourEnd();
            g_demoExpanded = !g_demoExpanded;
            setText(ID_DEMO_TOGGLE, g_demoExpanded ? L"Hide offline demo" : L"Offline demo / advanced");
            layoutControls();
            ensureVisible(GetDlgItem(hwnd, ID_DEMO_TOGGLE));
            break;
        case ID_MODE_LEAD: case ID_MODE_TARGET: syncControls(); break;
        case ID_COPY_HASH: copyOutput(ID_BESTHASH, L"No hash to copy yet."); break;
        case ID_COPY_TARGET: copyOutput(ID_TARGETLINE, L"No target to copy yet."); break;
        case ID_COPY_LOG: copyOutput(ID_LOG, L"The activity log is empty."); break;
        case ID_CLEAR_LOG: setText(ID_LOG, L""); break;
        case IDCANCEL:
            tourEnd();
            if (g_soloSession || g_m.running.load()) stopMining(false);
            break;
        case IDOK:
            // Enter in an edit validates; it never starts mining or closes this window.
            if (GetFocus() == GetDlgItem(hwnd, ID_WALLET_ADDRESS)) validateAddress(true);
            break;
        }
        return 0;
    }

    case WM_TIMER:
#if 0
        if (wp == ID_ELECTRUM_BOOT) {
            KillTimer(hwnd, ID_ELECTRUM_BOOT);
            autoSyncElectrumOnLaunch();
            return 0;
        }
#endif
        if (wp == ID_USAGE_TIMER) {
            pollClipboardAddress();
            pollChainChecks();
            pollCkpoolStats();
            pollWinningHistory();
            pollRigs();
            pollLibre();
            if (!g_rigs.empty()) updateRigDisplay();
            if (g_sensorTime == std::chrono::steady_clock::time_point{} ||
                std::chrono::steady_clock::now() - g_sensorTime >= std::chrono::seconds(5)) {
                g_sensorTime = std::chrono::steady_clock::now();
                updateSensors();
            }
            if (!g_usage) return 0;
            auto usage = g_usage->sample();
            g_usageSample = usage;
            auto percent = [](double value) {
                std::wstringstream text;
                text << std::fixed << std::setprecision(1) << value << L"%";
                return text.str();
            };
            setText(ID_USAGE, L"App CPU (whole PC): " + (usage.cpuValid ? percent(usage.cpu) : usage.cpuStatus) +
                L" | App GPU busiest engine: " + (usage.gpuValid ? percent(usage.gpu) : usage.gpuStatus));
            setText(ID_CPU_USAGE, L"App CPU / " + (usage.cpuValid ? percent(usage.cpu) + L" of whole PC" :
                (usage.cpuStatus.size() > 25 ? L"unavailable - see details" : usage.cpuStatus)));
            setText(ID_GPU_USAGE, L"App GPU / " + (usage.gpuValid ? percent(usage.gpu) + L" busiest engine" :
                (usage.gpuStatus.size() > 25 ? L"unavailable - see details" : usage.gpuStatus)));
            InvalidateRect(hwnd, &g_cpuMeter, FALSE);
            InvalidateRect(hwnd, &g_gpuMeter, FALSE);
            return 0;
        }
        if (wp == ID_TIMER) {
            if (g_soloSession) {
                updateSolo();
                if (!g_solo.running()) stopSolo();
            } else onTimer();
        }
        return 0;

    case WM_CLOSE:
        if ((g_soloSession || g_m.running.load()) &&
            MessageBoxW(hwnd, L"Stop mining and close Bitcoin Miner?", L"Close Bitcoin Miner",
                MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return 0;
        stopMining(true);
        tourEnd();
        if (g_bubble) { DestroyWindow(g_bubble); g_bubble = nullptr; }
        if (g_ring) { DestroyWindow(g_ring); g_ring = nullptr; }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        g_winningCancel = true;
        if (g_winningThread.joinable()) g_winningThread.join();
        g_rigCancel.store(true);
        if (g_ckpoolThread.joinable()) g_ckpoolThread.join();
        if (g_rigThread.joinable()) g_rigThread.join();
        if (g_libreThread.joinable()) g_libreThread.join();
        g_sensors.reset();
        if (g_trayAdded) {
            NOTIFYICONDATAW icon{};
            icon.cbSize = sizeof(icon);
            icon.hWnd = hwnd;
            icon.uID = 1;
            Shell_NotifyIconW(NIM_DELETE, &icon);
            g_trayAdded = false;
        }
        g_trackBlocks = false;
        if (g_chainThread.joinable()) g_chainThread.join();
        RemoveClipboardFormatListener(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmd) {
    try {
        nonce_db::instance();
    } catch (const std::runtime_error& error) {
        std::string text = error.what();
        std::wstring message(text.begin(), text.end());
        MessageBoxW(nullptr, message.c_str(), L"Nonce registry startup failed", MB_ICONERROR);
        return 1;
    }
    using DpiAwareness = BOOL(WINAPI*)(HANDLE);
    auto dpiAware = reinterpret_cast<DpiAwareness>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
    if (dpiAware) dpiAware(reinterpret_cast<HANDLE>(-4));
    HDC screen = GetDC(nullptr);
    g_dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(nullptr, screen);
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    rebuildFonts();
    g_bgBrush = CreateSolidBrush(CLR_BG);
    g_cardBrush = CreateSolidBrush(CLR_CARD);

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"BitcoinMinerWnd";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = g_bgBrush;
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassW(&wc);

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int initialWidth = std::min<int>(px(1120), work.right - work.left);
    int initialHeight = std::min<int>(px(800), work.bottom - work.top);
    HWND hwnd = CreateWindowExW(WS_EX_COMPOSITED, wc.lpszClassName, L"Bitcoin Miner",
                                WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, initialWidth, initialHeight,
                                nullptr, nullptr, hInst, nullptr);
    if (!hwnd) return 1;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    g_usage = std::make_unique<ResourceUsage>();
    SetTimer(hwnd, ID_USAGE_TIMER, 1000, nullptr);
    if (!g_gpuDiscoveryError.empty()) appendLog(L"GPU discovery failed: " + g_gpuDiscoveryError);
    else if (g_gpuDevices.empty()) appendLog(L"No compatible DirectCompute GPU found. CPU mining remains available.");
    layoutControls();

    ShowWindow(hwnd, nCmd);
    UpdateWindow(hwnd);

    ACCEL accels[] = { { FVIRTKEY, VK_F1, ID_MENU_TOUR } };
    HACCEL hAccel = CreateAcceleratorTableW(accels, 1);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (hAccel && TranslateAcceleratorW(hwnd, hAccel, &m)) continue;
        if (g_bubble && IsWindowVisible(g_bubble) && IsDialogMessageW(g_bubble, &m)) continue;
        if (IsDialogMessageW(hwnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    if (hAccel) DestroyAcceleratorTable(hAccel);
    g_usage.reset();
    stopMining(true);
    tourEnd();
    if (g_font) DeleteObject(g_font);
    if (g_mono) DeleteObject(g_mono);
    if (g_titleFont) DeleteObject(g_titleFont);
    if (g_bubbleTitle) DeleteObject(g_bubbleTitle);
    if (g_bgBrush) DeleteObject(g_bgBrush);
    if (g_cardBrush) DeleteObject(g_cardBrush);
    return (int)m.wParam;
}
