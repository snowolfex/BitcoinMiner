// Native UI regression tests. All network sessions use localhost; never live mining.
// Build: cl /EHsc /O2 /std:c++17 test_ui.cpp /link /subsystem:console user32.lib gdi32.lib comctl32.lib shell32.lib advapi32.lib ws2_32.lib uxtheme.lib comdlg32.lib
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>
static unsigned testAlertSounds = 0, testAlertNotifications = 0;
static BOOL WINAPI testMessageBeep(UINT) { ++testAlertSounds; return TRUE; }
static BOOL WINAPI testShellNotifyIcon(DWORD message, PNOTIFYICONDATAW data) {
    if (message == NIM_MODIFY && (data->uFlags & NIF_INFO)) ++testAlertNotifications;
    return TRUE;
}
#define MessageBeep testMessageBeep
#define Shell_NotifyIconW testShellNotifyIcon
#include "main.cpp"
#undef MessageBeep
#undef Shell_NotifyIconW
#include <cstdio>
#include <functional>

static int failures = 0;
static const std::wstring fixtureAddress = L"bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4";

struct SoloMinerTestAccess {
    static void record(SoloMiner& miner, const SoloWork::Candidate& candidate) {
        miner.recordCandidate(candidate, "1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa", {});
    }
};

class ClipboardDialogGuard {
    std::atomic<bool> finished{false}, failed{false};
    std::thread watcher;
public:
    ClipboardDialogGuard() {
        DWORD ui = GetCurrentThreadId();
        watcher = std::thread([this, ui] {
            while (!finished.load()) {
                EnumThreadWindows(ui, [](HWND h, LPARAM parameter) -> BOOL {
                    if (!IsWindowVisible(h)) return TRUE;
                    wchar_t title[128]{}, name[32]{};
                    GetClassNameW(h, name, 32);
                    if (wcscmp(name, L"#32770") != 0) return TRUE;
                    DWORD_PTR result = 0;
                    if (!SendMessageTimeoutW(h, WM_GETTEXT, 128, reinterpret_cast<LPARAM>(title),
                        SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &result)) return TRUE;
                    if (wcscmp(title, L"Clipboard") == 0) {
                        reinterpret_cast<ClipboardDialogGuard*>(parameter)->failed.store(true);
                        PostMessageW(GetDlgItem(h, IDOK), BM_CLICK, 0, 0);
                    }
                    return TRUE;
                }, reinterpret_cast<LPARAM>(this));
                Sleep(20);
            }
        });
    }
    ~ClipboardDialogGuard() {
        finished.store(true);
        watcher.join();
        if (failed.load()) { printf("[FAIL] Clipboard contention interrupted UI tests\n"); ++failures; }
    }
};

class ClipboardTextBackup {
    bool hadText = false;
    std::wstring text;
public:
    ClipboardTextBackup() {
        if (!OpenClipboard(nullptr)) throw std::runtime_error("Cannot back up clipboard for UI tests");
        HANDLE memory = GetClipboardData(CF_UNICODETEXT);
        if (memory) {
            const wchar_t* data = static_cast<const wchar_t*>(GlobalLock(memory));
            if (!data) { CloseClipboard(); throw std::runtime_error("Cannot read clipboard backup"); }
            text = data;
            hadText = true;
            GlobalUnlock(memory);
        }
        CloseClipboard();
    }
    ~ClipboardTextBackup() {
        if (hadText) {
            if (!copyToClipboard(text)) fprintf(stderr, "Could not restore clipboard text after UI tests\n");
        } else if (OpenClipboard(nullptr)) {
            EmptyClipboard();
            CloseClipboard();
        } else fprintf(stderr, "Could not clear test clipboard after UI tests\n");
    }
};

static void check(const char* name, bool pass) {
    printf("[%s] %s\n", pass ? "PASS" : "FAIL", name);
    if (!pass) ++failures;
}

static double relativeLuminance(COLORREF color) {
    auto linear = [](BYTE channel) {
        double value = channel / 255.0;
        return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(GetRValue(color)) + 0.7152 * linear(GetGValue(color)) +
           0.0722 * linear(GetBValue(color));
}

static double contrastRatio(COLORREF a, COLORREF b) {
    double x = relativeLuminance(a), y = relativeLuminance(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

static void command(int id) { SendMessageW(g_main, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), 0); }

static LRESULT CALLBACK countLayoutMessages(HWND hwnd, UINT message, WPARAM wp, LPARAM lp,
                                            UINT_PTR id, DWORD_PTR data) {
    if (message == WM_WINDOWPOSCHANGING || message == WM_SHOWWINDOW)
        ++*reinterpret_cast<unsigned*>(data);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, countLayoutMessages, id);
    return DefSubclassProc(hwnd, message, wp, lp);
}

static LRESULT CALLBACK recordShowPosition(HWND hwnd, UINT message, WPARAM wp, LPARAM lp,
                                           UINT_PTR id, DWORD_PTR data) {
    if (message == WM_WINDOWPOSCHANGING && (reinterpret_cast<WINDOWPOS*>(lp)->flags & SWP_SHOWWINDOW))
        GetWindowRect(hwnd, reinterpret_cast<RECT*>(data));
    if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, recordShowPosition, id);
    return DefSubclassProc(hwnd, message, wp, lp);
}

struct DashboardPaintCounts {
    unsigned paints = 0;
    unsigned fullPaints = 0;
    unsigned erases = 0;
};

static LRESULT CALLBACK countDashboardPaints(HWND hwnd, UINT message, WPARAM wp, LPARAM lp,
                                             UINT_PTR id, DWORD_PTR data) {
    auto& counts = *reinterpret_cast<DashboardPaintCounts*>(data);
    if (message == WM_ERASEBKGND) ++counts.erases;
    if (message == WM_PAINT) {
        RECT update{}, client{};
        if (GetUpdateRect(hwnd, &update, FALSE) && GetClientRect(hwnd, &client)) {
            ++counts.paints;
            if (update.left <= client.left && update.top <= client.top &&
                update.right >= client.right && update.bottom >= client.bottom)
                ++counts.fullPaints;
        }
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, countDashboardPaints, id);
    return DefSubclassProc(hwnd, message, wp, lp);
}

static void redrawTests() {
    HWND button = GetDlgItem(g_main, ID_NONCE_OPTIONS);
    layoutControls();
    ValidateRect(g_main, nullptr);
    unsigned layoutMessages = 0;
    EnumChildWindows(g_main, [](HWND child, LPARAM data) -> BOOL {
        SetWindowSubclass(child, countLayoutMessages, 51, static_cast<DWORD_PTR>(data));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&layoutMessages));
    layoutControls();
    check("unchanged layout does not reposition controls or redraw the dashboard",
        layoutMessages == 0 && !GetUpdateRect(g_main, nullptr, FALSE));
    EnumChildWindows(g_main, [](HWND child, LPARAM) -> BOOL {
        RemoveWindowSubclass(child, countLayoutMessages, 51); return TRUE;
    }, 0);

    SendMessageW(g_main, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    check("scrolling past the top does not redraw the entire dashboard", !GetUpdateRect(g_main, nullptr, FALSE));

    HWND parallel = GetDlgItem(g_main, ID_HISTORY_PARALLEL);
    RECT shown{}, finalPosition{};
    SetWindowSubclass(parallel, recordShowPosition, 52, reinterpret_cast<DWORD_PTR>(&shown));
    command(ID_NONCE_OPTIONS);
    GetWindowRect(parallel, &finalPosition);
    check("expanded controls are positioned before they become visible",
        !IsRectEmpty(&shown) && EqualRect(&shown, &finalPosition));
    RemoveWindowSubclass(parallel, recordShowPosition, 52);
    command(ID_NONCE_OPTIONS);

    RedrawWindow(g_main, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
    ValidateRect(g_main, nullptr);
    DashboardPaintCounts counts;
    SetWindowSubclass(g_main, countDashboardPaints, 53, reinterpret_cast<DWORD_PTR>(&counts));
    for (unsigned i = 0; i < 10; ++i) {
        setText(ID_TOTAL, std::to_wstring(i * 1000));
        setText(ID_ELAPSED, std::to_wstring(i) + L".0s");
        InvalidateRect(g_main, &g_cpuMeter, FALSE);
        UpdateWindow(g_main);
    }
    check("repeated mining display updates paint only the affected dashboard area",
        counts.paints == 10 && counts.fullPaints == 0 && counts.erases == 0);
    RemoveWindowSubclass(g_main, countDashboardPaints, 53);

    SendMessageW(button, WM_MOUSELEAVE, 0, 0);
    ValidateRect(button, nullptr);
    SendMessageW(button, WM_MOUSEMOVE, 0, 0);
    bool entered = GetUpdateRect(button, nullptr, FALSE) != FALSE;
    ValidateRect(button, nullptr);
    SendMessageW(button, WM_MOUSEMOVE, 0, 0);
    check("hover redraws once on entry, not on every mouse movement",
        entered && !GetUpdateRect(button, nullptr, FALSE));
    SendMessageW(button, WM_MOUSELEAVE, 0, 0);
    check("leaving a button redraws its hover state", GetUpdateRect(button, nullptr, FALSE) != FALSE);
}

static void pump(int milliseconds) {
    auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    do {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message != WM_QUIT) {
                if (!IsDialogMessageW(g_main, &msg)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
        }
        Sleep(5);
    } while (std::chrono::steady_clock::now() < until);
}

static void withDialog(const wchar_t* expectedTitle, int answer, const std::function<void()>& action) {
    std::atomic<bool> answered{false}, finished{false}, rightTitle{false};
    DWORD uiThread = GetCurrentThreadId();
    struct Context { HWND dialog = nullptr; };
    std::thread responder([&] {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!finished.load() && std::chrono::steady_clock::now() < deadline) {
            Context context;
            EnumThreadWindows(uiThread, [](HWND h, LPARAM param) -> BOOL {
                wchar_t name[32];
                GetClassNameW(h, name, 32);
                if (wcscmp(name, L"#32770") == 0 && IsWindowVisible(h))
                    reinterpret_cast<Context*>(param)->dialog = h;
                return TRUE;
            }, reinterpret_cast<LPARAM>(&context));
            if (context.dialog) {
                wchar_t title[128];
                GetWindowTextW(context.dialog, title, 128);
                rightTitle.store(wcscmp(title, expectedTitle) == 0);
                HWND button = GetDlgItem(context.dialog, answer);
                if (button) PostMessageW(button, BM_CLICK, 0, 0);
                else PostMessageW(context.dialog, WM_CLOSE, 0, 0);
                answered.store(true);
                return;
            }
            Sleep(10);
        }
    });
    action();
    finished.store(true);
    responder.join();
    check("expected confirmation / error dialog was actionable", answered.load() && rightTitle.load());
    pump(10);
}

static bool fitsHorizontally() {
    RECT client; GetClientRect(g_main, &client);
    bool fits = true;
    EnumChildWindows(g_main, [](HWND h, LPARAM parameter) -> BOOL {
        if (!IsWindowVisible(h)) return TRUE;
        RECT r, client;
        GetWindowRect(h, &r);
        MapWindowPoints(nullptr, g_main, reinterpret_cast<POINT*>(&r), 2);
        GetClientRect(g_main, &client);
        if (r.left < 0 || r.right > client.right || r.right <= r.left)
            *reinterpret_cast<bool*>(parameter) = false;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&fits));
    return fits;
}

static bool visibleInside(HWND h) {
    RECT r, client;
    GetWindowRect(h, &r);
    MapWindowPoints(nullptr, g_main, reinterpret_cast<POINT*>(&r), 2);
    GetClientRect(g_main, &client);
    return r.top >= 0 && r.bottom <= client.bottom;
}

static bool addressButtonsSeparated() {
    const int ids[] = {ID_WALLET_PASTE, ID_WALLET_COPY, ID_CHECK_ADDRESS,
        ID_CLEAR_ADDRESS, ID_CKPOOL_STATS};
    RECT previous{};
    for (int id : ids) {
        RECT current{};
        if (!GetWindowRect(GetDlgItem(g_main, id), &current)) return false;
        if (previous.right && current.left - previous.right < px(6)) return false;
        previous = current;
    }
    return true;
}

static bool addressButtonCaptionsFit() {
    const int ids[] = {ID_WALLET_PASTE, ID_WALLET_COPY, ID_CHECK_ADDRESS,
        ID_CLEAR_ADDRESS, ID_CKPOOL_STATS};
    HDC dc = GetDC(g_main);
    if (!dc) return false;
    HGDIOBJ oldFont = SelectObject(dc, g_font);
    bool fits = true;
    for (int id : ids) {
        std::wstring caption = getText(id);
        caption.erase(std::remove(caption.begin(), caption.end(), L'&'), caption.end());
        SIZE textSize{};
        RECT bounds{};
        if (!GetTextExtentPoint32W(dc, caption.c_str(), static_cast<int>(caption.size()), &textSize) ||
            !GetClientRect(GetDlgItem(g_main, id), &bounds) ||
            textSize.cx + px(12) > bounds.right) {
            fits = false;
            break;
        }
    }
    SelectObject(dc, oldFont);
    ReleaseDC(g_main, dc);
    return fits;
}

static bool commsTextFits(int id, const std::wstring& text) {
    HDC dc = GetDC(g_main);
    if (!dc) return false;
    HGDIOBJ oldFont = SelectObject(dc, g_font);
    SIZE size{};
    RECT bounds{};
    bool fits = GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size) &&
        GetClientRect(GetDlgItem(g_main, id), &bounds) && size.cx <= bounds.right;
    if (!fits) printf("Communications label %d needs %ld pixels, has %ld\n", id, size.cx, bounds.right);
    SelectObject(dc, oldFont);
    ReleaseDC(g_main, dc);
    return fits;
}

static void resizeClient(int width, int height) {
    RECT bounds{0, 0, px(width), px(height)};
    if (GetWindowLongPtrW(g_main, GWL_STYLE) & WS_VSCROLL)
        bounds.right += GetSystemMetricsForDpi(SM_CXVSCROLL, GetDpiForWindow(g_main));
    AdjustWindowRectExForDpi(&bounds, static_cast<DWORD>(GetWindowLongPtrW(g_main, GWL_STYLE)),
        TRUE, 0, GetDpiForWindow(g_main));
    SetWindowPos(g_main, nullptr, 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top,
        SWP_NOMOVE | SWP_NOZORDER);
}

static void addressTests() {
    check("no startup mining", !g_soloSession && !g_m.running.load() && !g_solo.running());
    check("nonce registry uses executable directory",
        nonce_db::instance().path() == nonce_db::executableDirectory() / L"nonce_registry.db");
    check("Electrum import button is absent", GetDlgItem(g_main, ID_WALLET_OPEN) == nullptr);
    check("clipboard status is wallet-independent",
        getText(ID_CLIPBOARD_STATUS).find(L"Electrum") == std::wstring::npos);
    check("offline fields hidden by default", !IsWindowVisible(GetDlgItem(g_main, ID_PREV)));
    check("address is keyboard reachable", (GetWindowLongPtrW(GetDlgItem(g_main, ID_WALLET_ADDRESS), GWL_STYLE) & WS_TABSTOP) != 0);
    command(ID_START_SOLO);
    check("empty input fails inline without connecting", !g_soloSession &&
        getText(ID_ADDRESS_FEEDBACK).find(L"Paste") != std::wstring::npos);
    check("empty validation puts focus in address field", GetFocus() == GetDlgItem(g_main, ID_WALLET_ADDRESS));
    check("valid fixture copied to Windows clipboard", copyToClipboard(L" \r\nbitcoin:" + fixtureAddress + L"?amount=1&message=Mining \r\n"));
    command(ID_WALLET_PASTE);
    check("Paste accepts Electrum request and trims whitespace", getText(ID_WALLET_ADDRESS) == fixtureAddress && g_addressValid);
    check("URI extraction is explained", getText(ID_ADDRESS_FEEDBACK).find(L"ignored") != std::wstring::npos);
    command(ID_CLEAR_ADDRESS);
    check("Clear empties immediately without closing", getText(ID_WALLET_ADDRESS).empty() && IsWindow(g_main));
    SendDlgItemMessageW(g_main, ID_WALLET_ADDRESS, WM_UNDO, 0, 0);
    check("Undo restores accidentally cleared address", getText(ID_WALLET_ADDRESS) == fixtureAddress);
    command(ID_CLEAR_ADDRESS);
    copyToClipboard(fixtureAddress);
    SendDlgItemMessageW(g_main, ID_WALLET_ADDRESS, WM_PASTE, 0, 0);
    check("native Ctrl+V/context-menu paste shares normalization path", getText(ID_WALLET_ADDRESS) == fixtureAddress);
    check("monitor detects the initial clipboard address",
        checkClipboardAddress() && g_clipboardHasAddress && g_clipboardAddress == fixtureAddress);
    copyToClipboard(L"lightning:lnbc-not-an-address");
    SendDlgItemMessageW(g_main, ID_WALLET_ADDRESS, WM_PASTE, 0, 0);
    check("invalid paste preserves previous good address", getText(ID_WALLET_ADDRESS) == fixtureAddress &&
        getText(ID_ADDRESS_FEEDBACK).find(L"Lightning") != std::wstring::npos);
    check("Lightning clipboard clears previously detected address",
        checkClipboardAddress() && !g_clipboardHasAddress && g_clipboardAddress.empty());
    copyToClipboard(fixtureAddress);
    check("monitor detects a freshly copied address", checkClipboardAddress() &&
        g_clipboardHasAddress && g_clipboardAddress == fixtureAddress);
    const std::wstring otherAddress = L"1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa";
    copyToClipboard(L"bitcoin:" + otherAddress + L"?message=other");
    SendMessageW(g_main, WM_COMMAND, MAKEWPARAM(ID_CLIPBOARD_STATUS, STN_CLICKED), 0);
    check("clipboard indicator reads the current clipboard before applying",
        getText(ID_WALLET_ADDRESS) == otherAddress && g_clipboardAddress == otherAddress);
    copyToClipboard(L"bitcoin:" + fixtureAddress + L"?time=1&exp=60");
    command(ID_WALLET_PASTE);
    check("expired request does not replace the current address",
        getText(ID_WALLET_ADDRESS) == otherAddress &&
        getText(ID_ADDRESS_FEEDBACK).find(L"expired") != std::wstring::npos);
    check("expired request is not retained as a clipboard address",
        checkClipboardAddress() && !g_clipboardHasAddress);
    std::wstring extracted;
    check("loose extraction does not bypass expired request validation",
        !tryParseAddressLooseFromText(L"Request: bitcoin:" + fixtureAddress + L"?time=1&exp=60", extracted));
    command(ID_WALLET_OPEN);
    check("disabled Electrum command leaves the destination unchanged",
        getText(ID_WALLET_ADDRESS) == otherAddress);
    setText(ID_WALLET_ADDRESS, fixtureAddress);
    copyToClipboard(std::wstring(4097, L'x'));
    command(ID_WALLET_PASTE);
    check("oversized clipboard preserves address", getText(ID_WALLET_ADDRESS) == fixtureAddress &&
        getText(ID_ADDRESS_FEEDBACK).find(L"too large") != std::wstring::npos);
    setText(ID_WALLET_ADDRESS, L"bitcoin:" + fixtureAddress + L"?amount=1");
    command(ID_CHECK_ADDRESS);
    check("Check normalizes manually entered URI", getText(ID_WALLET_ADDRESS) == fixtureAddress);
    command(ID_WALLET_COPY);
    command(ID_CLEAR_ADDRESS);
    command(ID_WALLET_PASTE);
    check("Copy/Clear/Paste roundtrip", getText(ID_WALLET_ADDRESS) == fixtureAddress);
    setText(ID_WALLET_ADDRESS, L"wrong");
    command(ID_START_SOLO);
    check("invalid typed input never connects", !g_soloSession && !g_solo.running() &&
        getText(ID_ADDRESS_FEEDBACK).find(L"checksum") != std::wstring::npos);
    setText(ID_WALLET_ADDRESS, fixtureAddress);
    withDialog(L"Confirm real solo mining", IDNO, [] { command(ID_START_SOLO); });
    check("declining consent leaves controls usable and no connection",
        !g_soloSession && IsWindowEnabled(GetDlgItem(g_main, ID_START_SOLO)));
    command(IDOK);
    check("Enter does not start mining", !g_soloSession && !g_m.running.load());
    BYTE previous[256], keyboard[256]{};
    GetKeyboardState(previous);
    keyboard[VK_CONTROL] = 0x80;
    SetKeyboardState(keyboard);
    SendDlgItemMessageW(g_main, ID_WALLET_ADDRESS, WM_KEYDOWN, 'A', 0);
    SetKeyboardState(previous);
    DWORD first = 0, last = 0;
    SendDlgItemMessageW(g_main, ID_WALLET_ADDRESS, EM_GETSEL,
        reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
    check("Ctrl+A selects entire address", first == 0 && last == fixtureAddress.size());
    check("sensitive/invalid inputs not copied into logs", getText(ID_LOG).find(L"wrong") == std::wstring::npos &&
        getText(ID_LOG).find(L"lnbc") == std::wstring::npos);
}

static void layoutTests() {
    check("initial layout fits window width", fitsHorizontally());
    for (UINT dpi : {96u, 120u, 144u, 192u}) {
        g_dpi = dpi;
        rebuildFonts();
        resizeClient(880, 760);
        SendMessageW(g_main, WM_VSCROLL, SB_TOP, 0);
        layoutControls();
        RECT client;
        GetClientRect(g_main, &client);
        printf("Layout %u DPI narrow: client %ld x %ld, content %d, scroll %d\n",
            dpi, client.right, client.bottom, g_contentHeight, g_scroll);
        check("compact main view fits without page scrolling at 100-200% DPI",
            g_scroll == 0 && g_contentHeight <= client.bottom &&
            visibleInside(GetDlgItem(g_main, ID_LOG)) &&
            visibleInside(GetDlgItem(g_main, ID_FOUND_LIST)) &&
            visibleInside(GetDlgItem(g_main, ID_START_SOLO)) && fitsHorizontally());
        check("address buttons have six logical pixels of separation", addressButtonsSeparated());
        check("address button captions fit without truncation", addressButtonCaptionsFit());
        SoloMiner::Snapshot comms;
        comms.phase = SoloMiner::Phase::Mining;
        comms.bytesSent = 123456789;
        comms.bytesReceived = 234567890;
        comms.jobs = 123456;
        comms.lastReceive = std::chrono::steady_clock::now();
        g_commsLogError = true;
        check("communications values and history error fit at compact width",
            commsTextFits(ID_COMMS, formatComms(comms)) &&
            commsTextFits(ID_COMMS_DETAIL, formatCommsDetail(comms)));
        g_commsLogError = false;
        resizeClient(1100, 640);
        layoutControls();
        GetClientRect(g_main, &client);
        printf("Layout %u DPI wide: client %ld x %ld, content %d, scroll %d\n",
            dpi, client.right, client.bottom, g_contentHeight, g_scroll);
        check("wide default keeps address, mining activity and log visible without page scrolling",
            g_scroll == 0 && g_contentHeight <= client.bottom &&
            visibleInside(GetDlgItem(g_main, ID_LOG)) &&
            visibleInside(GetDlgItem(g_main, ID_FOUND_LIST)) &&
            visibleInside(GetDlgItem(g_main, ID_START_SOLO)) &&
            visibleInside(GetDlgItem(g_main, ID_GPU_DEVICE)) && fitsHorizontally());
        SoloMiner::Snapshot wideComms;
        wideComms.phase = SoloMiner::Phase::Mining;
        wideComms.bytesSent = 123456789;
        wideComms.bytesReceived = 234567890;
        wideComms.jobs = 123456;
        wideComms.lastReceive = std::chrono::steady_clock::now();
        g_commsLogError = true;
        check("side-by-side communications labels do not clip",
            commsTextFits(ID_COMMS, formatComms(wideComms)) &&
            commsTextFits(ID_COMMS_DETAIL, formatCommsDetail(wideComms)));
        g_commsLogError = false;
        check("both scrollable panels have usable height",
            [] {
                RECT log{}, finds{};
                return GetClientRect(GetDlgItem(g_main, ID_LOG), &log) &&
                    GetClientRect(GetDlgItem(g_main, ID_FOUND_LIST), &finds) &&
                    log.bottom >= px(32) && finds.bottom >= px(32);
            }());
        check("wide address buttons remain separated", addressButtonsSeparated());
        resizeClient(1100, 740);
        layoutControls();
        RECT largeFinds{};
        GetClientRect(GetDlgItem(g_main, ID_FOUND_LIST), &largeFinds);
        check("taller dashboard shows several findings without scrolling the page",
            g_scroll == 0 && visibleInside(GetDlgItem(g_main, ID_FOUND_LIST)) &&
            largeFinds.bottom >= px(100));
    }
    check("technical results are hidden from normal dashboard", !IsWindowVisible(GetDlgItem(g_main, ID_TARGETLINE)));
    command(ID_DETAILS);
    check("technical drawer reveals selectable hash target and nonce",
        IsWindowVisible(GetDlgItem(g_main, ID_TARGETLINE)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_BESTHASH)) && IsWindowVisible(GetDlgItem(g_main, ID_CURNONCE)));
    command(ID_DETAILS);
    check("technical drawer closes without losing results", !g_detailsExpanded);
    command(ID_DEMO_TOGGLE);
    check("demo fields expand", IsWindowVisible(GetDlgItem(g_main, ID_PREV)));
    for (UINT dpi : {96u, 120u, 144u, 192u}) {
        g_dpi = dpi;
        rebuildFonts();
        SetWindowPos(g_main, nullptr, 0, 0, px(740), px(560), SWP_NOMOVE | SWP_NOZORDER);
        layoutControls();
        check("DPI/minimum-width layout has no horizontal clipping", fitsHorizontally());
        SoloMiner::Snapshot comms;
        comms.phase = SoloMiner::Phase::Mining;
        comms.bytesSent = 123456789;
        comms.bytesReceived = 234567890;
        comms.jobs = 123456;
        comms.lastReceive = std::chrono::steady_clock::now();
        g_commsLogError = true;
        check("communications values and history error fit at minimum width",
            commsTextFits(ID_COMMS, formatComms(comms)) &&
            commsTextFits(ID_COMMS_DETAIL, formatCommsDetail(comms)));
        comms.phase = SoloMiner::Phase::Error;
        check("disconnected communications and history error fit at minimum width",
            commsTextFits(ID_COMMS, formatComms(comms)) &&
            commsTextFits(ID_COMMS_DETAIL, formatCommsDetail(comms)));
        g_commsLogError = false;
        SetFocus(GetDlgItem(g_main, ID_LOG));
        check("keyboard focus scrolls lower controls into view", visibleInside(GetDlgItem(g_main, ID_LOG)));
        SetFocus(GetDlgItem(g_main, ID_WALLET_ADDRESS));
        check("keyboard focus scrolls address back into view", visibleInside(GetDlgItem(g_main, ID_WALLET_ADDRESS)));
        SendMessageW(g_main, WM_VSCROLL, SB_BOTTOM, 0);
        check("scrollbar reaches end of activity log", visibleInside(GetDlgItem(g_main, ID_LOG)));
        SendMessageW(g_main, WM_VSCROLL, SB_TOP, 0);
        check("scrollbar returns to top", g_scroll == 0);
    }
    g_dpi = 96;
    rebuildFonts();
    SetWindowPos(g_main, nullptr, 0, 0, 980, 860, SWP_NOMOVE | SWP_NOZORDER);
    command(ID_DEMO_TOGGLE);
    check("demo fields collapse without deleting contents", !IsWindowVisible(GetDlgItem(g_main, ID_PREV)) &&
        getText(ID_VERSION) == L"1");
    SetFocus(GetDlgItem(g_main, ID_WALLET_ADDRESS));
    bool sawClear = false, sawStart = false, sawLog = false, sawFinds = false;
    for (int i = 0; i < 80; ++i) {
        MSG tab{};
        tab.hwnd = GetFocus(); tab.message = WM_KEYDOWN; tab.wParam = VK_TAB;
        IsDialogMessageW(g_main, &tab);
        int id = GetDlgCtrlID(GetFocus());
        sawClear |= id == ID_CLEAR_ADDRESS;
        sawStart |= id == ID_START_SOLO;
        sawLog |= id == ID_LOG;
        sawFinds |= id == ID_FOUND_LIST;
    }
    check("Tab reaches Clear, Start Solo, findings and read-only log",
        sawClear && sawStart && sawFinds && sawLog);
    check("Tab/Enter navigation did not start mining", !g_soloSession && !g_m.running.load());
}

static void demoTests() {
    if (!g_demoExpanded) command(ID_DEMO_TOGGLE);
    setText(ID_VERSION, L"-1");
    withDialog(L"Invalid input", IDOK, [] { command(ID_START); });
    check("malformed numeric input does not start demo", !g_m.running.load());
    command(ID_RESET);
    setText(ID_STARTNONCE, L"2083236893");
    SendDlgItemMessageW(g_main, ID_MODE_TARGET, BM_SETCHECK, BST_CHECKED, 0);
    SendDlgItemMessageW(g_main, ID_MODE_LEAD, BM_SETCHECK, BST_UNCHECKED, 0);
    command(ID_MODE_TARGET);
    check("target mode disables irrelevant slider", !IsWindowEnabled(GetDlgItem(g_main, ID_LEADBITS)));
    command(ID_START);
    command(ID_START);
    check("running demo disables other start/reset actions",
        !IsWindowEnabled(GetDlgItem(g_main, ID_START_SOLO)) && !IsWindowEnabled(GetDlgItem(g_main, ID_RESET)));
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (g_m.running.load() && std::chrono::steady_clock::now() < deadline) pump(30);
    check("known demo finishes without blocking result popup", !g_m.running.load() &&
        getText(ID_BESTHASH) == L"000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f");
    command(ID_COPY_HASH);
    command(ID_RESET);
    check("reset demo preserves payout address", getText(ID_WALLET_ADDRESS) == fixtureAddress);
    SendDlgItemMessageW(g_main, ID_LEADBITS, TBM_SETPOS, TRUE, 56);
    command(ID_START);
    pump(50);
    command(IDCANCEL);
    check("Escape stops demo and unlocks controls",
        !g_m.running.load() && IsWindowEnabled(GetDlgItem(g_main, ID_START_SOLO)));
    command(ID_CLEAR_STATS);
    check("Clear stats resets stale result without clearing address",
        getText(ID_BESTHASH).empty() && getText(ID_TOTAL) == L"0" &&
        getText(ID_WALLET_ADDRESS) == fixtureAddress);
    command(ID_CLEAR_LOG);
    check("Clear log empties log", getText(ID_LOG).empty());
    appendLog(L"Test log line");
    command(ID_COPY_LOG);
    check("Copy log does not mutate log", getText(ID_LOG).find(L"Copied") == std::wstring::npos);
}

static void hardwareTests() {
    unsigned maximum = std::max(1u, std::thread::hardware_concurrency());
    check("CPU selector includes zero through all logical processors",
        SendDlgItemMessageW(g_main, ID_CPU_THREADS, CB_GETCOUNT, 0, 0) == maximum + 1);
    command(ID_THREAD_FIRST);
    check("CPU preset bubble selects zero CPU threads",
        SendDlgItemMessageW(g_main, ID_CPU_THREADS, CB_GETCURSEL, 0, 0) == 0);
    SendDlgItemMessageW(g_main, ID_CPU_THREADS, CB_SETCURSEL, 0, 0);
    SendDlgItemMessageW(g_main, ID_GPU_ENABLE, BM_SETCHECK, BST_UNCHECKED, 0);
    command(ID_GPU_ENABLE);
    setText(ID_WALLET_ADDRESS, fixtureAddress);
    withDialog(L"Mining hardware", IDOK, [] { command(ID_START_SOLO); });
    check("zero CPU threads with GPU off is explicitly rejected", !g_soloSession);
    if (!g_gpuDevices.empty()) {
        SendDlgItemMessageW(g_main, ID_GPU_ENABLE, BM_SETCHECK, BST_CHECKED, 0);
        command(ID_GPU_ENABLE);
        check("GPU checkbox enables actual adapter selection", IsWindowEnabled(GetDlgItem(g_main, ID_GPU_DEVICE)));
        withDialog(L"Confirm real solo mining", IDNO, [] { command(ID_START_SOLO); });
        check("GPU-only consent can be cancelled without mining", !g_soloSession && !g_solo.running());
    }
    SendDlgItemMessageW(g_main, ID_GPU_ENABLE, BM_SETCHECK, BST_UNCHECKED, 0);
    command(ID_GPU_ENABLE);
    SendDlgItemMessageW(g_main, ID_CPU_THREADS, CB_SETCURSEL, 1, 0);
    check("GPU-off adapter selector is disabled", !IsWindowEnabled(GetDlgItem(g_main, ID_GPU_DEVICE)));
}

static void dashboardTests() {
    resetRates();
    auto start = g_rateTime;
    sampleRates(2000, 8000, start + std::chrono::seconds(2));
    check("dashboard separates CPU and GPU interval speeds",
        getText(ID_CPU_RATE) == L"1.00 kH/s" && getText(ID_GPU_RATE) == L"4.00 kH/s" &&
        getText(ID_HASHRATE) == L"5.00 kH/s");
    check("graph records actual combined interval throughput",
        g_rateHistory.size() == 1 && g_rateHistory.back() == 5000);
    for (int i = 3; i <= 70; ++i)
        sampleRates(2000 + (i - 2) * 1000, 8000 + (i - 2) * 4000, start + std::chrono::seconds(i));
    check("graph history is bounded to 60 real samples", g_rateHistory.size() == 60);
    sampleRates(0, 0, start + std::chrono::seconds(71));
    check("counter reset never produces negative or overflowing speeds",
        getText(ID_HASHRATE) == L"0.00 H/s");
    for (auto phase : {SoloMiner::Phase::Connecting, SoloMiner::Phase::Authorizing,
                      SoloMiner::Phase::Authorized, SoloMiner::Phase::Mining, SoloMiner::Phase::Error}) {
        g_phase = phase;
        updateConnection();
        check("connection stages have distinct visible labels", !getText(ID_CONNECTION).empty() &&
            getText(ID_CONNECTION).find(L"STOPPED") == std::wstring::npos);
    }
    command(ID_CLEAR_STATS);
    check("Clear stats resets graph and both device rates",
        g_rateHistory.empty() && getText(ID_CPU_RATE) == L"0 H/s" && getText(ID_GPU_RATE) == L"0 H/s");
    check("native accessible controls retain keyboard focus behavior",
        (GetWindowLongPtrW(GetDlgItem(g_main, ID_START_SOLO), GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW &&
        (GetWindowLongPtrW(GetDlgItem(g_main, ID_START_SOLO), GWL_STYLE) & WS_TABSTOP) != 0);
}

class LocalService {
    SOCKET listener = INVALID_SOCKET;
    std::thread server;
public:
    std::string port;
    explicit LocalService(bool reject, bool work = false) {
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (listener == INVALID_SOCKET ||
            bind(listener, reinterpret_cast<sockaddr*>(&local), sizeof(local)) || listen(listener, 1))
            throw std::runtime_error("Local UI-test service setup failed");
        int size = sizeof(local);
        getsockname(listener, reinterpret_cast<sockaddr*>(&local), &size);
        port = std::to_string(ntohs(local.sin_port));
        server = std::thread([this, reject, work] {
            fd_set read;
            FD_ZERO(&read); FD_SET(listener, &read);
            timeval timeout{5, 0};
            if (select(0, &read, nullptr, nullptr, &timeout) != 1) return;
            SOCKET peer = accept(listener, nullptr, nullptr);
            if (peer == INVALID_SOCKET) return;
            DWORD milliseconds = 5000;
            setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&milliseconds), sizeof(milliseconds));
            char bytes[4096];
            recv(peer, bytes, sizeof(bytes), 0);
            if (reject) {
                std::string reply = "{\"id\":2,\"result\":false,\"error\":[24,\"Unauthorized\",null]}\n";
                send(peer, reply.data(), static_cast<int>(reply.size()), 0);
            } else if (work) {
                std::string reply = "{\"id\":1,\"result\":[[[\"mining.notify\",\"session\"]],\"abcd\",4],\"error\":null}\n"
                    "{\"id\":2,\"result\":true,\"error\":null}\n"
                    "{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[1e30]}\n"
                    "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"test\","
                    "\"000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f\",\""
                    "01000000010000000000000000000000000000000000000000000000000000000000000000"
                    "ffffffff080101\",\"ffffffff0100e1f50500000000160014751e76e8199196d454941c45d1b3a323f1433bd600000000\","
                    "[],\"20000000\",\"1d00ffff\",\"65000000\",true]}\n";
                size_t sent = 0;
                while (sent < reply.size()) {
                    int count = send(peer, reply.data() + sent, static_cast<int>(reply.size() - sent), 0);
                    if (count <= 0) break;
                    sent += static_cast<size_t>(count);
                }
            }
            while (recv(peer, bytes, sizeof(bytes), 0) > 0) {}
            closesocket(peer);
        });
    }
    ~LocalService() {
        if (server.joinable()) server.join();
        if (listener != INVALID_SOCKET) closesocket(listener);
    }
};

static void soloRecoveryTests() {
    wchar_t tempDirectory[MAX_PATH]{}, tempFile[MAX_PATH]{};
    DWORD length = GetTempPathW(MAX_PATH, tempDirectory);
    if (!length || length >= MAX_PATH || !GetTempFileNameW(tempDirectory, L"bcm", 0, tempFile))
        throw std::runtime_error("Could not create temporary solo history test file");
    auto originalPath = g_commsLogPath;
    g_commsLogPath = tempFile;
    auto begin = [](const std::string& port) {
        std::string address;
        for (wchar_t c : fixtureAddress) address += static_cast<char>(c);
        g_solo.start(address, "127.0.0.1", port);
        activateSoloUi();
    };
    {
        LocalService service(false);
        begin(service.port);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (getText(ID_COMMS).find(L"sent 0 B") != std::wstring::npos &&
               std::chrono::steady_clock::now() < deadline) pump(30);
        check("dashboard displays actual outgoing bytes during the mock connection",
            getText(ID_COMMS).find(L"sent 0 B") == std::wstring::npos &&
            getText(ID_COMMS).find(L"received 0 B") != std::wstring::npos);
        check("solo address remains selectable but read-only",
            IsWindowEnabled(GetDlgItem(g_main, ID_WALLET_ADDRESS)) &&
            (GetWindowLongPtrW(GetDlgItem(g_main, ID_WALLET_ADDRESS), GWL_STYLE) & ES_READONLY));
        check("Clear remains available while connecting",
            IsWindowEnabled(GetDlgItem(g_main, ID_CLEAR_ADDRESS)) &&
            IsWindowEnabled(GetDlgItem(g_main, ID_STOP)));
        check("hardware settings are locked while solo session is active",
            !IsWindowEnabled(GetDlgItem(g_main, ID_CPU_THREADS)) &&
            !IsWindowEnabled(GetDlgItem(g_main, ID_GPU_ENABLE)) &&
            !IsWindowEnabled(GetDlgItem(g_main, ID_GPU_DEVICE)));
        check("hardware lock has visible explanation",
            getText(ID_HARDWARE_HINT).find(L"Stop to change") != std::wstring::npos);
        withDialog(L"Stop and clear address", IDNO, [] { command(ID_CLEAR_ADDRESS); });
        check("declining clear keeps session and destination unchanged",
            g_soloSession && getText(ID_WALLET_ADDRESS) == fixtureAddress);
        withDialog(L"Stop and clear address", IDYES, [] { command(ID_CLEAR_ADDRESS); });
        check("Stop and clear ends connection and empties address",
            !g_soloSession && !g_solo.running() && getText(ID_WALLET_ADDRESS).empty());
        check("field becomes editable without restarting app",
            !(GetWindowLongPtrW(GetDlgItem(g_main, ID_WALLET_ADDRESS), GWL_STYLE) & ES_READONLY));
    }
    setText(ID_WALLET_ADDRESS, fixtureAddress);
    {
        LocalService service(true);
        begin(service.port);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (g_soloSession && std::chrono::steady_clock::now() < deadline) pump(30);
        check("authorization failure automatically unlocks all inputs",
            !g_soloSession && IsWindowEnabled(GetDlgItem(g_main, ID_WALLET_PASTE)) &&
            IsWindowEnabled(GetDlgItem(g_main, ID_START_SOLO)));
        check("authorization failure is visible in status/log",
            getText(ID_STATUS).find(L"ERROR") != std::wstring::npos &&
            getText(ID_LOG).find(L"authorization rejected: code 24: Unauthorized") != std::wstring::npos);
        std::ifstream history(g_commsLogPath, std::ios::binary);
        std::string contents((std::istreambuf_iterator<char>(history)), std::istreambuf_iterator<char>());
        check("mock service rejection reaches the persistent history",
            contents.find("authorization rejected: code 24: Unauthorized") != std::string::npos);
        history.close();
        check("connection error offers explicit user-initiated retry",
            getText(ID_START_SOLO).find(L"Retry") != std::wstring::npos &&
            getText(ID_CONNECTION).find(L"ERROR") != std::wstring::npos);
        command(ID_CLEAR_ADDRESS);
        check("Clear works immediately after service error", getText(ID_WALLET_ADDRESS).empty());
    }
    g_commsLogPath = originalPath;
    if (!DeleteFileW(tempFile)) throw std::runtime_error("Could not remove temporary solo history test file");
}

static void communicationsTests() {
    SoloMiner::Snapshot state;
    state.phase = SoloMiner::Phase::Mining;
    state.bytesSent = 120;
    state.bytesReceived = 240;
    state.jobs = 2;
    state.lastReceive = std::chrono::steady_clock::now();
    auto label = formatComms(state) + L" | " + formatCommsDetail(state);
    check("communications indicator shows real byte counts, receive age and jobs",
        label.find(L"sent 120 B") != std::wstring::npos &&
        label.find(L"received 240 B") != std::wstring::npos &&
        label.find(L"Last RX: ") != std::wstring::npos &&
        label.find(L"s ago") != std::wstring::npos &&
        label.find(L"jobs: 2") != std::wstring::npos);
    state.phase = SoloMiner::Phase::Error;
    check("disconnected indicator does not show a stale live receive age",
        formatCommsDetail(state).find(L"before stop") != std::wstring::npos);
    state.blockCandidates = 1;
    state.finds.push_back({0, true, std::string(64, 'a'), SoloMiner::Find::Outcome::Detected, ""});
    check("detected candidate is visible before a pool submission",
        formatBlockWinStatus(state).find(L"not yet sent") != std::wstring::npos);
    state.finds.back().outcome = SoloMiner::Find::Outcome::SendUnknown;
    state.phase = SoloMiner::Phase::Error;
    check("failed candidate send is not reported as successfully sent",
        formatBlockWinStatus(state).find(L"delivery unknown") != std::wstring::npos);
    state.finds.clear();
    check("unanswered candidate remains visible after disconnect",
        formatBlockWinStatus(state).find(L"UNCONFIRMED") != std::wstring::npos);
    state.blockCandidateResponses = 1;
    check("rejected candidate is not shown as waiting",
        formatBlockWinStatus(state).find(L"REJECTED") != std::wstring::npos);
    state.blockCandidateAccepted = 1;
    check("service acceptance still requires independent confirmation",
        formatBlockWinStatus(state).find(L"not a confirmed payout") != std::wstring::npos);

    wchar_t tempDirectory[MAX_PATH]{}, tempFile[MAX_PATH]{};
    DWORD length = GetTempPathW(MAX_PATH, tempDirectory);
    if (!length || length >= MAX_PATH || !GetTempFileNameW(tempDirectory, L"bcm", 0, tempFile))
        throw std::runtime_error("Could not create temporary communications history test file");
    auto originalPath = g_commsLogPath;
    g_commsLogPath = tempFile;
    recordCommsMessage("Share #4 accepted by service.");
    std::ifstream history(g_commsLogPath, std::ios::binary);
    std::string contents((std::istreambuf_iterator<char>(history)), std::istreambuf_iterator<char>());
    check("communications history persists dated events",
        contents.size() > 22 && contents[0] == '[' && contents[5] == '-' &&
        contents.find("Share #4 accepted by service.") != std::string::npos);
    history.close();
    g_commsLogPath = std::filesystem::path(tempFile) / L"not-a-directory";
    recordCommsMessage("This event cannot be saved.");
    check("history write failure is visible",
        g_commsLogError && getText(ID_LOG).find(L"Communications history SAVE FAILED") != std::wstring::npos);
    g_commsLogPath = tempFile;
    recordCommsMessage("Saving resumed.");
    check("history saving recovers after a write failure",
        !g_commsLogError && getText(ID_LOG).find(L"history saving resumed") != std::wstring::npos);
    g_commsLogPath = originalPath;
    if (!DeleteFileW(tempFile)) throw std::runtime_error("Could not remove temporary communications history test file");
}

static void candidateAlertTests() {
    SoloWork::Candidate candidate{};
    auto hash = stratum::hex("000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f");
    std::copy(hash.begin(), hash.end(), candidate.hash.begin());
    SoloMinerTestAccess::record(g_solo, candidate);
    g_soloStart = std::chrono::steady_clock::now();
    unsigned sounds = testAlertSounds, notifications = testAlertNotifications;
    updateSolo();
    check("detected block reaches actual dashboard and Finds update",
        getText(ID_WIN_STATUS).find(L"POSSIBLE BLOCK FOUND") != std::wstring::npos &&
        getText(ID_FOUND_LIST).find(L"found - not yet sent") != std::wstring::npos &&
        getText(ID_FOUND_LIST).find(L"000000000019d6689c085ae165831e934ff763ae46a2a6c172b3f1b60a8ce26f") != std::wstring::npos);
    check("detected block requests sound and Windows notification",
        testAlertSounds == sounds + 1 && testAlertNotifications == notifications + 1 &&
        getText(ID_LOG).find(L"MONITOR ALERT: Possible block found") != std::wstring::npos);
    updateSolo();
    check("same detected block does not repeat the alert",
        testAlertSounds == sounds + 1 && testAlertNotifications == notifications + 1);
}

static void addressDisplayTests() {
    std::wstring originalAddress = getText(ID_WALLET_ADDRESS);
    std::wstring originalClipboardAddress = g_clipboardAddress;
    bool originalClipboardHasAddress = g_clipboardHasAddress;
    g_clipboardHasAddress = true;
    g_clipboardAddress = fixtureAddress;
    setText(ID_WALLET_ADDRESS, fixtureAddress);
    updateClipboardStatus();
    check("clipboard comparison displays the entire matching address",
        getText(ID_CLIPBOARD_STATUS).find(fixtureAddress) != std::wstring::npos &&
        getText(ID_CLIPBOARD_STATUS).find(L"MATCH") != std::wstring::npos);
    setText(ID_WALLET_ADDRESS, L"1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa");
    updateClipboardStatus();
    check("different clipboard address remains complete and clearly marked",
        getText(ID_CLIPBOARD_STATUS).find(fixtureAddress) != std::wstring::npos &&
        getText(ID_CLIPBOARD_STATUS).find(L"differs") != std::wstring::npos);

    g_clipboardAddress = std::wstring(74, L'w');
    for (UINT dpi : {96u, 120u, 144u, 192u}) {
        g_dpi = dpi;
        rebuildFonts();
        SetWindowPos(g_main, nullptr, 0, 0, px(740), px(560), SWP_NOMOVE | SWP_NOZORDER);
        layoutControls();
        for (int scenario = 0; scenario < 4; ++scenario) {
            g_soloSession = scenario == 1;
            if (scenario == 2) setText(ID_WALLET_ADDRESS, L"");
            else setText(ID_WALLET_ADDRESS, L"1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa");
            updateClipboardStatus(scenario == 3 ? g_clipboardAddress : L"");
            std::wstring text = getText(ID_CLIPBOARD_STATUS);
            HDC dc = GetDC(g_main);
            HGDIOBJ oldFont = SelectObject(dc, g_clipFont);
            SIZE size{};
            RECT bounds{};
            bool fits = GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size) &&
                GetClientRect(GetDlgItem(g_main, ID_CLIPBOARD_STATUS), &bounds) &&
                size.cx <= bounds.right;
            SelectObject(dc, oldFont);
            ReleaseDC(g_main, dc);
            const char* descriptions[] = {"full differing clipboard address fits at minimum width",
                "full clipboard address fits at minimum width while mining",
                "full clipboard address fits before pasting",
                "full matching clipboard address fits at minimum width"};
            check(descriptions[scenario],
                fits && text.find(g_clipboardAddress) != std::wstring::npos);
        }
        g_soloSession = false;
        HWND edit = GetDlgItem(g_main, ID_WALLET_ADDRESS);
        HDC dc = GetDC(g_main);
        HGDIOBJ oldFont = SelectObject(dc, g_mono);
        SIZE size{};
        RECT area{};
        SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&area));
        bool fits = GetTextExtentPoint32W(dc, g_clipboardAddress.c_str(),
            static_cast<int>(g_clipboardAddress.size()), &size) && size.cx <= area.right - area.left;
        SelectObject(dc, oldFont);
        ReleaseDC(g_main, dc);
        check("full longest supported receiving address fits in the address field", fits);
    }
    g_dpi = 96;
    g_clipboardHasAddress = originalClipboardHasAddress;
    g_clipboardAddress = originalClipboardAddress;
    setText(ID_WALLET_ADDRESS, originalAddress);
    rebuildFonts();
    SetWindowPos(g_main, nullptr, 0, 0, 980, 860, SWP_NOMOVE | SWP_NOZORDER);
    layoutControls();
    updateClipboardStatus();
}

static void ckpoolStatsTests() {
    const std::string rawStats = "{\"hashrate5m\":\"30M\",\"shares\":42,\"lastshare\":1700000000}";
    const std::wstring base = L"https://stats.ckpool.org/";
    check("CKPool button links a valid address to the graphical user page",
        ckpoolStatsUrl(parseReceiveAddress(fixtureAddress)) == base + L"users/" + fixtureAddress);
    check("CKPool link extracts the address without URI options",
        ckpoolStatsUrl(parseReceiveAddress(L"bitcoin:" + fixtureAddress + L"?message=test")) ==
        base + L"users/" + fixtureAddress);
    check("missing or invalid address opens general CKPool stats",
        ckpoolStatsUrl(parseReceiveAddress(L"")) == base &&
        ckpoolStatsUrl(parseReceiveAddress(L"not a bitcoin address")) == base);

    auto address = parseReceiveAddress(fixtureAddress);
    auto path = L"/users/" + fixtureAddress;
    unsigned calls = 0;
    auto available = chooseCkpoolStats(address, [&](const std::wstring& host, const std::wstring& requestPath, bool body) {
        ++calls;
        check("graphical check requests the selected address", host == L"stats.ckpool.org" && requestPath == path && body);
        return chain_lookup::Response{200, "<h1>Stats</h1><script>404 - Page Not Found</script>"};
    });
    check("available graphical page opens without requesting raw stats",
        calls == 1 && available.url == base + L"users/" + fixtureAddress && available.error.empty());

    for (const auto& graphical : {chain_lookup::Response{404, ""},
            chain_lookup::Response{200, "NEXT_HTTP_ERROR_FALLBACK;404"},
            chain_lookup::Response{200, "<h1 class=\"title\"> 404 - Page Not Found </h1>"}}) {
        calls = 0;
        auto fallback = chooseCkpoolStats(address, [&](const std::wstring& host, const std::wstring& requestPath, bool body) {
            ++calls;
            if (calls == 1) return graphical;
            check("raw check uses CKPool's current official raw host and validates the selected address", host == L"raw.stats.ckpool.org" && requestPath == path && body);
            return chain_lookup::Response{200, rawStats};
        });
        check("missing graphical page falls back to raw stats",
            calls == 2 && fallback.url == L"https://raw.stats.ckpool.org/users/" + fixtureAddress && fallback.error.empty());
    }
    auto missing = chooseCkpoolStats(address, [](const std::wstring&, const std::wstring&, bool) {
        return chain_lookup::Response{404, ""};
    });
    check("missing raw stats reports an error instead of opening a 404",
        missing.url.empty() && !missing.error.empty());
    auto graphicalError = chooseCkpoolStats(address, [&](const std::wstring& host, const std::wstring&, bool) {
        if (host == L"stats.ckpool.org") throw std::runtime_error("graphical network error");
        return chain_lookup::Response{200, rawStats};
    });
    check("graphical connection error is reported and falls back to raw stats",
        graphicalError.url == L"https://raw.stats.ckpool.org/users/" + fixtureAddress &&
        graphicalError.notice.find(L"graphical network error") != std::wstring::npos);
    auto rawError = chooseCkpoolStats(address, [](const std::wstring& host, const std::wstring&, bool) {
        if (host == L"raw.stats.ckpool.org") throw std::runtime_error("raw network error");
        return chain_lookup::Response{404, ""};
    });
    check("raw connection error is reported without opening a page",
        rawError.url.empty() && rawError.error.find(L"raw network error") != std::wstring::npos);
    auto fakeRaw = chooseCkpoolStats(address, [](const std::wstring& host, const std::wstring&, bool) {
        return chain_lookup::Response{host == L"stats.ckpool.org" ? 404u : 200u, "<h1>Not found</h1>"};
    });
    check("HTTP 200 raw error page cannot masquerade as available stats",
        fakeRaw.url.empty() && !fakeRaw.error.empty());

    std::wstring originalAddress = getText(ID_WALLET_ADDRESS);
    setText(ID_WALLET_ADDRESS, fixtureAddress);
    openCkpoolStats([&](const std::wstring& host, const std::wstring&, bool) {
        return chain_lookup::Response{host == L"stats.ckpool.org" ? 404u : 200u, rawStats};
    });
    while (!g_ckpoolDone.load()) Sleep(1);
    check("stats button asynchronously selects raw stats for the entered address",
        g_ckpoolOutput.address == fixtureAddress &&
        g_ckpoolOutput.url == L"https://raw.stats.ckpool.org/users/" + fixtureAddress &&
        !IsWindowEnabled(GetDlgItem(g_main, ID_CKPOOL_STATS)));
    setText(ID_WALLET_ADDRESS, L"");
    pollCkpoolStats();
    check("stale address result is discarded and the stats button is re-enabled",
        !g_ckpoolThread.joinable() && IsWindowEnabled(GetDlgItem(g_main, ID_CKPOOL_STATS)));
    setText(ID_WALLET_ADDRESS, originalAddress);
}

static void miningOptionsTests() {
    check("experimental options are initially collapsed",
        !IsWindowVisible(GetDlgItem(g_main, ID_NONCE_GENESIS)) &&
        !IsWindowVisible(GetDlgItem(g_main, ID_SOLO_NONCE_RANDOM)) &&
        !IsWindowVisible(GetDlgItem(g_main, ID_SOLO_NONCE_FIXED)));
    command(ID_NONCE_OPTIONS);
    check("mining options expose experimental and efficiency controls",
        IsWindowVisible(GetDlgItem(g_main, ID_NONCE_GENESIS)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_SOLO_NONCE_RANDOM)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_SOLO_NONCE_FIXED)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_SOLO_STARTNONCE)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_NONCE_CLOCK)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_NONCE_HISTORY)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_HEADERS_SYNC)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_HEADERS_QUERY)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_SOLVER_ENABLE)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_HISTORY_PARALLEL)) &&
        IsWindowEnabled(GetDlgItem(g_main, ID_HISTORY_PARALLEL)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_FULL_CYCLE)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_QUICK_WORK)) &&
        getText(ID_NONCE_EXPLANATION).find(L"no proven advantage") != std::wstring::npos);
    SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_CLICK, 0, 0);
    check("parallel comparison can be enabled directly from random mode",
        SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        SendDlgItemMessageW(g_main, ID_SOLO_NONCE_RANDOM, BM_GETCHECK, 0, 0) == BST_UNCHECKED);
    SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_CLICK, 0, 0);
    check("parallel comparison can be disabled directly",
        SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_GETCHECK, 0, 0) == BST_UNCHECKED &&
        SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_GETCHECK, 0, 0) == BST_CHECKED);
    SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_CLICK, 0, 0);
    SendDlgItemMessageW(g_main, ID_SOLO_NONCE_RANDOM, BM_CLICK, 0, 0);
    check("switching away from history clears the parallel selection",
        SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_GETCHECK, 0, 0) == BST_UNCHECKED &&
        IsWindowEnabled(GetDlgItem(g_main, ID_HISTORY_PARALLEL)) &&
        SendDlgItemMessageW(g_main, ID_SOLO_NONCE_RANDOM, BM_GETCHECK, 0, 0) == BST_CHECKED);
    SendDlgItemMessageW(g_main, ID_SOLO_NONCE_FIXED, BM_CLICK, 0, 0);
    SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_CLICK, 0, 0);
    check("parallel comparison also replaces fixed mode when selected directly",
        SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        SendDlgItemMessageW(g_main, ID_SOLO_NONCE_FIXED, BM_GETCHECK, 0, 0) == BST_UNCHECKED &&
        !IsWindowEnabled(GetDlgItem(g_main, ID_SOLO_STARTNONCE)));
    SendDlgItemMessageW(g_main, ID_SOLO_NONCE_RANDOM, BM_CLICK, 0, 0);
    SendDlgItemMessageW(g_main, ID_NONCE_GENESIS, BM_CLICK, 0, 0);
    check("historical selection replaces the ordinary random mode",
        SendDlgItemMessageW(g_main, ID_NONCE_GENESIS, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        SendDlgItemMessageW(g_main, ID_SOLO_NONCE_RANDOM, BM_GETCHECK, 0, 0) == BST_UNCHECKED &&
        !IsWindowEnabled(GetDlgItem(g_main, ID_SOLO_STARTNONCE)));
    SendDlgItemMessageW(g_main, ID_NONCE_CLOCK, BM_CLICK, 0, 0);
    check("clock and historical modes are mutually exclusive",
        SendDlgItemMessageW(g_main, ID_NONCE_CLOCK, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        SendDlgItemMessageW(g_main, ID_NONCE_GENESIS, BM_GETCHECK, 0, 0) == BST_UNCHECKED);
    SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_CLICK, 0, 0);
    check("history A/B is a separate mutually exclusive full-cycle mode",
        SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        SendDlgItemMessageW(g_main, ID_NONCE_CLOCK, BM_GETCHECK, 0, 0) == BST_UNCHECKED &&
        SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        !IsWindowEnabled(GetDlgItem(g_main, ID_FULL_CYCLE)));
    check("simultaneous comparison is available with history mode",
        IsWindowEnabled(GetDlgItem(g_main, ID_HISTORY_PARALLEL)));
    SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_CLICK, 0, 0);
    command(ID_NONCE_OPTIONS);
    check("collapsed options show the simultaneous comparison",
        getText(ID_NONCE_OPTIONS) == L"Options: parallel");
    command(ID_NONCE_OPTIONS);
    SendDlgItemMessageW(g_main, ID_HISTORY_PARALLEL, BM_CLICK, 0, 0);
    SendDlgItemMessageW(g_main, ID_SOLVER_ENABLE, BM_CLICK, 0, 0);
    check("solver experiment is separately selectable alongside history A/B",
        SendDlgItemMessageW(g_main, ID_SOLVER_ENABLE, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_GETCHECK, 0, 0) == BST_CHECKED);
    command(ID_NONCE_OPTIONS);
    check("collapsed options show the selected solver experiment", getText(ID_NONCE_OPTIONS) == L"Options: solver");
    command(ID_NONCE_OPTIONS);
    SendDlgItemMessageW(g_main, ID_SOLVER_ENABLE, BM_CLICK, 0, 0);
    {
        HWND button = GetDlgItem(g_main, ID_NONCE_HISTORY);
        HDC screen = GetDC(button);
        HDC dc = CreateCompatibleDC(screen);
        RECT bounds{}; GetClientRect(button, &bounds);
        HBITMAP image = CreateCompatibleBitmap(screen, bounds.right, bounds.bottom);
        auto old = SelectObject(dc, image);
        NMCUSTOMDRAW draw{};
        draw.hdr.hwndFrom = button;
        draw.hdr.idFrom = ID_NONCE_HISTORY;
        draw.hdr.code = NM_CUSTOMDRAW;
        draw.dwDrawStage = CDDS_PREPAINT;
        draw.hdc = dc;
        draw.rc = bounds;
        auto result = SendMessageW(g_main, WM_NOTIFY, ID_NONCE_HISTORY, reinterpret_cast<LPARAM>(&draw));
        COLORREF checked = GetPixel(dc, px(10), px(10));
        SendDlgItemMessageW(g_main, ID_NONCE_CLOCK, BM_CLICK, 0, 0);
        check("leaving history mode restores the ordinary full-cycle preference",
            SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_GETCHECK, 0, 0) == BST_UNCHECKED);
        SendMessageW(g_main, WM_NOTIFY, ID_NONCE_HISTORY, reinterpret_cast<LPARAM>(&draw));
        COLORREF unchecked = GetPixel(dc, px(10), px(10));
        EnableWindow(button, FALSE);
        SendMessageW(g_main, WM_NOTIFY, ID_NONCE_HISTORY, reinterpret_cast<LPARAM>(&draw));
        COLORREF disabled = GetPixel(dc, px(10), px(10));
        EnableWindow(button, TRUE);
        SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_CLICK, 0, 0);
        EnableWindow(button, FALSE);
        SendMessageW(g_main, WM_NOTIFY, ID_NONCE_HISTORY, reinterpret_cast<LPARAM>(&draw));
        COLORREF disabledChecked = GetPixel(dc, px(10), px(10));
        double brightestCaption = 0;
        for (int y = px(2); y < bounds.bottom - px(2); ++y)
            for (int x = px(2); x < bounds.right - px(2); ++x)
                brightestCaption = std::max(brightestCaption, relativeLuminance(GetPixel(dc, x, y)));
        check("native radio semantics retain modern checked, unchecked and disabled rendering",
            result == CDRF_SKIPDEFAULT && checked != unchecked && unchecked != disabled &&
            disabled != disabledChecked &&
            (GetWindowLongPtrW(button, GWL_STYLE) & BS_TYPEMASK) == BS_AUTORADIOBUTTON);
        check("locked selected option remains distinct and its caption stays readable",
            contrastRatio(disabledChecked, disabled) >= 3.0 &&
            (brightestCaption + 0.05) / (relativeLuminance(disabledChecked) + 0.05) >= 4.5);
        HWND gpu = GetDlgItem(g_main, ID_GPU_ENABLE);
        bool gpuEnabled = IsWindowEnabled(gpu) != FALSE;
        LRESULT gpuChecked = SendMessageW(gpu, BM_GETCHECK, 0, 0);
        SendMessageW(gpu, BM_SETCHECK, BST_CHECKED, 0);
        EnableWindow(gpu, FALSE);
        drawBubble(dc, gpu, bounds, false, false);
        COLORREF disabledGpu = GetPixel(dc, px(10), px(10));
        SendMessageW(gpu, BM_SETCHECK, gpuChecked, 0);
        EnableWindow(gpu, gpuEnabled);
        HWND preset = GetDlgItem(g_main, ID_THREAD_FIRST);
        LRESULT cpuSelection = SendDlgItemMessageW(g_main, ID_CPU_THREADS, CB_GETCURSEL, 0, 0);
        bool presetEnabled = IsWindowEnabled(preset) != FALSE;
        SendDlgItemMessageW(g_main, ID_CPU_THREADS, CB_SETCURSEL, g_threadPresets[0], 0);
        EnableWindow(preset, FALSE);
        drawBubble(dc, preset, bounds, false, false);
        COLORREF disabledPreset = GetPixel(dc, px(10), px(10));
        SendDlgItemMessageW(g_main, ID_CPU_THREADS, CB_SETCURSEL, cpuSelection, 0);
        EnableWindow(preset, presetEnabled);
        check("locked GPU and CPU selections retain the same visible selected state",
            disabledGpu == disabledChecked && disabledPreset == disabledChecked);
        EnableWindow(button, TRUE);
        SendDlgItemMessageW(g_main, ID_NONCE_CLOCK, BM_CLICK, 0, 0);
        SelectObject(dc, old);
        DeleteObject(image);
        DeleteDC(dc);
        ReleaseDC(button, screen);
    }
    SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_CLICK, 0, 0);
    SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_CLICK, 0, 0);
    SendDlgItemMessageW(g_main, ID_NONCE_CLOCK, BM_CLICK, 0, 0);
    check("history mode also preserves an enabled ordinary full-cycle preference",
        SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_GETCHECK, 0, 0) == BST_CHECKED);
    SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_CLICK, 0, 0);
    {
        auto savedModel = g_winningModel;
        auto savedAddress = getText(ID_WALLET_ADDRESS);
        g_winningModel.reset();
        setText(ID_WALLET_ADDRESS, fixtureAddress);
        SendDlgItemMessageW(g_main, ID_NONCE_HISTORY, BM_CLICK, 0, 0);
        withDialog(L"Historical model unavailable", IDOK, [] { startSolo(); });
        check("history selection without data refuses to start any fallback mining",
            !g_soloSession && !g_solo.running());
        setText(ID_WALLET_ADDRESS, savedAddress);
        g_winningModel = std::move(savedModel);
        SendDlgItemMessageW(g_main, ID_NONCE_CLOCK, BM_CLICK, 0, 0);
    }
    SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_CLICK, 0, 0);
    SendDlgItemMessageW(g_main, ID_QUICK_WORK, BM_CLICK, 0, 0);
    check("efficiency options can be enabled independently",
        SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        SendDlgItemMessageW(g_main, ID_QUICK_WORK, BM_GETCHECK, 0, 0) == BST_CHECKED);
    for (UINT dpi : {96u, 120u, 144u, 192u}) {
        g_dpi = dpi;
        rebuildFonts();
        SetWindowPos(g_main, nullptr, 0, 0, px(740), px(560), SWP_NOMOVE | SWP_NOZORDER);
        layoutControls();
        check("expanded mining options fit at minimum width", fitsHorizontally());
        HDC dc = GetDC(g_main);
        HGDIOBJ oldFont = SelectObject(dc, g_font);
        bool captionsFit = true;
        for (int id : {ID_NONCE_EXPLANATION, ID_EFFICIENCY_EXPLANATION,
                       ID_SOLO_NONCE_RANDOM, ID_SOLO_NONCE_FIXED, ID_NONCE_GENESIS, ID_NONCE_CLOCK, ID_NONCE_HISTORY, ID_HEADERS_SYNC,
                       ID_HEADERS_IMPORT, ID_HEADERS_CANCEL, ID_HEADERS_QUERY, ID_HEADERS_AUTO, ID_SOLVER_ENABLE,
                       ID_FULL_CYCLE, ID_QUICK_WORK, ID_HISTORY_PARALLEL}) {
            std::wstring text = getText(id);
            SIZE size{};
            RECT bounds{};
            if (!GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size) ||
                !GetClientRect(GetDlgItem(g_main, id), &bounds) || size.cx + px(12) > bounds.right)
                captionsFit = false;
        }
        SelectObject(dc, oldFont);
        ReleaseDC(g_main, dc);
        check("mining option captions fit at minimum width", captionsFit);
    }
    g_dpi = 96;
    rebuildFonts();
    SetWindowPos(g_main, nullptr, 0, 0, 980, 860, SWP_NOMOVE | SWP_NOZORDER);
    layoutControls();
    command(ID_NONCE_OPTIONS);
    check("collapsed options still show the selected experimental mode",
        getText(ID_NONCE_OPTIONS) == L"Options: clock");
    g_soloSession = true;
    syncControls();
    check("mining locks the new settings",
        !IsWindowEnabled(GetDlgItem(g_main, ID_NONCE_CLOCK)) &&
        !IsWindowEnabled(GetDlgItem(g_main, ID_NONCE_HISTORY)) &&
        !IsWindowEnabled(GetDlgItem(g_main, ID_FULL_CYCLE)) &&
        !IsWindowEnabled(GetDlgItem(g_main, ID_QUICK_WORK)) &&
        !IsWindowEnabled(GetDlgItem(g_main, ID_SOLVER_ENABLE)) &&
        !IsWindowEnabled(GetDlgItem(g_main, ID_HISTORY_PARALLEL)));
    g_soloSession = false;
    syncControls();
    SendDlgItemMessageW(g_main, ID_SOLO_NONCE_RANDOM, BM_CLICK, 0, 0);
    SendDlgItemMessageW(g_main, ID_FULL_CYCLE, BM_SETCHECK, BST_UNCHECKED, 0);
    SendDlgItemMessageW(g_main, ID_QUICK_WORK, BM_SETCHECK, BST_UNCHECKED, 0);
}

static void difficultyTests() {
    if (g_demoExpanded) command(ID_DEMO_TOGGLE);
    SendMessageW(g_main, WM_VSCROLL, SB_TOP, 0);
    HWND slider = GetDlgItem(g_main, ID_LEADBITS);
    check("offline difficulty slider remains visible with demo fields collapsed",
        !g_demoExpanded && IsWindowVisible(slider) && visibleInside(slider) &&
        getText(UI_DIFFICULTY_LABEL) == L"Demo difficulty:");
    for (UINT dpi : {96u, 120u, 144u, 192u}) {
        g_dpi = dpi;
        rebuildFonts();
        for (int width : {740, 880, 1100}) {
            resizeClient(width, 760);
            SendMessageW(g_main, WM_VSCROLL, SB_TOP, 0);
            layoutControls();
            for (int bits : {8, 56}) {
                SendMessageW(slider, TBM_SETPOS, TRUE, bits);
                SendMessageW(g_main, WM_HSCROLL, TB_THUMBPOSITION, reinterpret_cast<LPARAM>(slider));
                RECT label{}, track{}, value{}, button{};
                GetWindowRect(GetDlgItem(g_main, UI_DIFFICULTY_LABEL), &label);
                GetWindowRect(slider, &track);
                GetWindowRect(GetDlgItem(g_main, ID_DIFFICULTY_TEXT), &value);
                GetWindowRect(GetDlgItem(g_main, ID_DETAILS), &button);
                HDC dc = GetDC(g_main);
                HGDIOBJ oldFont = SelectObject(dc, g_font);
                SIZE size{};
                std::wstring text = getText(ID_DIFFICULTY_TEXT);
                bool measured = GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
                SIZE labelSize{};
                std::wstring labelText = getText(UI_DIFFICULTY_LABEL);
                bool measuredLabel = GetTextExtentPoint32W(dc, labelText.c_str(),
                    static_cast<int>(labelText.size()), &labelSize);
                SelectObject(dc, oldFont);
                ReleaseDC(g_main, dc);
                check("difficulty value updates and fits without control overlap",
                    measured && measuredLabel && labelSize.cx <= label.right - label.left &&
                    text.find(std::to_wstring(bits) + L" bits") == 0 &&
                    size.cx <= value.right - value.left && label.right <= track.left &&
                    track.right <= value.left && track.bottom <= button.top && fitsHorizontally());
            }
        }
    }
    g_dpi = 96;
    rebuildFonts();
    resizeClient(980, 860);
    layoutControls();
    command(ID_DEMO_TOGGLE);
    check("expanding demo fields leaves the same slider visible", IsWindowVisible(slider));
    SendDlgItemMessageW(g_main, ID_MODE_TARGET, BM_SETCHECK, BST_CHECKED, 0);
    SendDlgItemMessageW(g_main, ID_MODE_LEAD, BM_SETCHECK, BST_UNCHECKED, 0);
    command(ID_MODE_TARGET);
    check("nBits demo mode disables the slider", !IsWindowEnabled(slider));
    SendDlgItemMessageW(g_main, ID_MODE_TARGET, BM_SETCHECK, BST_UNCHECKED, 0);
    SendDlgItemMessageW(g_main, ID_MODE_LEAD, BM_SETCHECK, BST_CHECKED, 0);
    command(ID_MODE_LEAD);
    SendMessageW(slider, TBM_SETPOS, TRUE, 56);
    command(ID_START);
    check("demo starts with the selected leading-zero difficulty", g_m.running.load() &&
        g_m.mode == 0 && g_m.leadBits == 56 && !IsWindowEnabled(slider));
    stopMining(true);
    g_soloSession = true;
    syncControls();
    check("solo session locks the demo-only slider", !IsWindowEnabled(slider));
    g_soloSession = false;
    syncControls();
    command(ID_DEMO_TOGGLE);
    check("collapsing demo fields keeps slider visible", IsWindowVisible(slider));
}

static void findsTests() {
    check("finds panel and optional chain check are visible without opening details",
        !g_detailsExpanded &&
        IsWindowVisible(GetDlgItem(g_main, ID_FOUND_LIST)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_TRACK_BLOCKS)));
    for (UINT dpi : {96u, 120u, 144u, 192u}) {
        g_dpi = dpi;
        rebuildFonts();
        SetWindowPos(g_main, nullptr, 0, 0, px(740), px(560), SWP_NOMOVE | SWP_NOZORDER);
        layoutControls();
        check("finds panel fits minimum width at each DPI", fitsHorizontally());
        RECT log{}, finds{}, hint{}, button{};
        GetWindowRect(GetDlgItem(g_main, ID_LOG), &log);
        GetWindowRect(GetDlgItem(g_main, ID_FOUND_LIST), &finds);
        GetWindowRect(GetDlgItem(g_main, ID_FOUND_HINT), &hint);
        GetWindowRect(GetDlgItem(g_main, ID_TRACK_BLOCKS), &button);
        check("finds and log do not overlap and heading clears chain button",
            log.right <= finds.left && hint.right <= button.left);
        HDC dc = GetDC(g_main);
        HGDIOBJ original = SelectObject(dc, g_bubbleTitle);
        SIZE caption{};
        std::wstring title = getText(ID_FOUND_HINT);
        bool titleFits = GetTextExtentPoint32W(dc, title.c_str(), static_cast<int>(title.size()), &caption) &&
            caption.cx <= hint.right - hint.left;
        SelectObject(dc, g_font);
        std::wstring chainCaption = getText(ID_TRACK_BLOCKS);
        bool buttonFits = GetTextExtentPoint32W(dc, chainCaption.c_str(), static_cast<int>(chainCaption.size()), &caption) &&
            caption.cx + px(12) <= button.right - button.left;
        SelectObject(dc, original);
        ReleaseDC(g_main, dc);
        check("finds title and chain control text fit", titleFits && buttonFits);
    }
    g_dpi = 96;
    rebuildFonts();
    SetWindowPos(g_main, nullptr, 0, 0, 980, 860, SWP_NOMOVE | SWP_NOZORDER);
    layoutControls();
    withDialog(L"Enable chain checking", IDCANCEL, [] { command(ID_TRACK_BLOCKS); });
    check("declining explorer consent leaves checks off", !g_trackBlocks);

    const std::string hash(64, 'a');
    g_recentFinds = {
        {4, false, std::string(64, 'b'), SoloMiner::Find::Outcome::Pending, ""},
        {5, false, std::string(64, 'c'), SoloMiner::Find::Outcome::Rejected, "Low difficulty"},
        {6, true, hash, SoloMiner::Find::Outcome::Accepted, ""},
        {0, true, std::string(64, 'd'), SoloMiner::Find::Outcome::Detected, ""},
        {7, true, std::string(64, 'e'), SoloMiner::Find::Outcome::SendUnknown, ""}
    };
    g_chainWatch.emplace(hash, ChainWatch{});
    g_soloSession = true;
    updateFindsDisplay();
    auto text = getText(ID_FOUND_LIST);
    check("finds list distinguishes pool responses and possible block",
        text.find(L"Share #4: waiting for pool response") != std::wstring::npos &&
        text.find(L"Share #5: rejected by pool - Low difficulty") != std::wstring::npos &&
        text.find(L"Possible block #6: accepted by pool") != std::wstring::npos &&
        text.find(L"Possible block: found - not yet sent to pool") != std::wstring::npos &&
        text.find(L"Possible block #7: sending - delivery not yet confirmed") != std::wstring::npos &&
        text.find(std::wstring(hash.begin(), hash.end())) != std::wstring::npos);
    g_soloSession = false;
    updateFindsDisplay();
    check("pending share becomes unconfirmed after stop",
        getText(ID_FOUND_LIST).find(L"Share #4: unconfirmed - no pool response") != std::wstring::npos);

    g_chainOutput = {hash, L"", L"Explorer reports block in best chain. Later blocks: 99 (maturity wait: 99/100)."};
    g_chainDone.store(true);
    g_chainThread = std::thread([] {});
    pollChainChecks();
    text = getText(ID_FOUND_LIST);
    check("chain result shows progress and the local check timestamp",
        text.find(L"99/100") != std::wstring::npos && text.find(L"Checked locally at") != std::wstring::npos &&
        text.find(L"Explorer checking is OFF") != std::wstring::npos);
    wchar_t tempDirectory[MAX_PATH]{}, tempFile[MAX_PATH]{};
    DWORD length = GetTempPathW(MAX_PATH, tempDirectory);
    if (!length || length >= MAX_PATH || !GetTempFileNameW(tempDirectory, L"bcm", 0, tempFile))
        throw std::runtime_error("Could not create temporary candidate history test file");
    auto originalPath = g_commsLogPath;
    g_commsLogPath = tempFile;
    recordCommsMessage("Candidate block hash: " + hash);
    g_chainWatch.clear();
    loadCandidateHistory();
    check("old candidate hash is recovered without inventing an address",
        g_chainWatch.count(hash) == 1 && g_chainWatch.at(hash).rewardAddress.empty());
    const std::string address = "1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa";
    recordCommsMessage("Candidate reward association: " + hash + " " + address);
    recordCommsMessage("Candidate reward association: " + std::string(64, 'b') + " invalid-address");
    g_chainWatch.clear();
    loadCandidateHistory();
    check("candidate reward address survives restart and invalid records are ignored",
        g_chainWatch.count(hash) == 1 &&
        g_chainWatch.at(hash).rewardAddress == std::wstring(address.begin(), address.end()) &&
        g_chainWatch.count(std::string(64, 'b')) == 0);
    g_chainOutput = {hash, L"", L"Stale chain-only result"};
    g_chainDone.store(true);
    g_chainThread = std::thread([] {});
    pollChainChecks();
    check("stale chain result cannot replace the recorded-address check",
        g_chainWatch.at(hash).status.find(L"Stale chain-only result") == std::wstring::npos);
    g_commsLogPath = originalPath;
    if (!DeleteFileW(tempFile)) throw std::runtime_error("Could not remove temporary candidate history test file");
    g_chainWatch.clear();
    g_recentFinds.clear();
    for (uint32_t id = 1; id <= 50; ++id)
        g_recentFinds.push_back({id, false, hash, SoloMiner::Find::Outcome::Accepted, ""});
    updateFindsDisplay();
    HWND list = GetDlgItem(g_main, ID_FOUND_LIST);
    SendMessageW(list, EM_LINESCROLL, 0, 20);
    int beforeLine = static_cast<int>(SendMessageW(list, EM_GETFIRSTVISIBLELINE, 0, 0));
    int beforeIndex = static_cast<int>(SendMessageW(list, EM_LINEINDEX, beforeLine, 0));
    std::wstring before = getText(ID_FOUND_LIST);
    std::wstring anchor = before.substr(beforeIndex, before.find(L"\r\n", beforeIndex) - beforeIndex);
    size_t selected = before.find(L"Share #15: accepted by pool");
    SendMessageW(list, EM_SETSEL, selected, selected + 27);
    g_recentFinds.push_back({51, false, hash, SoloMiner::Find::Outcome::Pending, ""});
    updateFindsDisplay();
    std::wstring after = getText(ID_FOUND_LIST);
    int afterLine = static_cast<int>(SendMessageW(list, EM_GETFIRSTVISIBLELINE, 0, 0));
    int afterIndex = static_cast<int>(SendMessageW(list, EM_LINEINDEX, afterLine, 0));
    DWORD selectionStart = 0, selectionEnd = 0;
    SendMessageW(list, EM_GETSEL, reinterpret_cast<WPARAM>(&selectionStart), reinterpret_cast<LPARAM>(&selectionEnd));
    check("refresh keeps the user's scroll position and selection on existing results",
        beforeLine > 0 && after.compare(afterIndex, anchor.size(), anchor) == 0 &&
        after.substr(selectionStart, selectionEnd - selectionStart) == L"Share #15: accepted by pool");
    g_recentFinds.clear();
    updateFindsDisplay();
}

static void monitoringTests() {
    check("local monitoring history initialized", g_monitorHistory != nullptr);
    if (!g_monitorHistory) return;
    command(ID_MONITOR_TOGGLE);
    check("monitoring opens without hiding finds", g_monitorExpanded &&
        IsWindowVisible(GetDlgItem(g_main, ID_WORKERS_LIST)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_FOUND_LIST)));
    for (UINT dpi : {96u, 120u, 144u, 192u}) {
        g_dpi = dpi;
        resizeClient(740, 650);
        layoutControls();
        RECT workers{}, label{}, graph = g_historyGraph;
        GetWindowRect(GetDlgItem(g_main, ID_WORKERS_LIST), &workers);
        GetWindowRect(GetDlgItem(g_main, ID_HISTORY_LABEL), &label);
        check("worker and history controls fit at minimum width", workers.right > workers.left &&
            label.right > label.left && graph.right > graph.left &&
            graph.right <= px(740));
    }
    g_dpi = 96;
    resizeClient(980, 860);
    g_monitoredWorkers.reset();
    g_workerSampleTime = {};
    g_historySampleTime = {};
    g_historyFirstSample = true;
    g_monitorUseGpu = false;
    SoloMiner::Snapshot sample;
    sample.phase = SoloMiner::Phase::Mining;
    sample.workerHashes = {100};
    sample.cpuHashes = 100;
    size_t before = g_monitorHistory->data().size();
    updateMonitoring(sample, false);
    g_historySampleTime -= std::chrono::seconds(2);
    g_workerSampleTime -= std::chrono::seconds(2);
    sample.cpuHashes = 300;
    sample.workerHashes = {300};
    sample.accepted = 3;
    updateMonitoring(sample, false);
    check("actual snapshot sampling persists CPU rate and share counts",
        g_monitorHistory->data().size() == before + 1 &&
        g_monitorHistory->data().back().cpuRate > 0 &&
        g_monitorHistory->data().back().accepted == 3);
    SendDlgItemMessageW(g_main, ID_HISTORY_RANGE, CB_SETCURSEL, 2, 0);
    SendMessageW(g_main, WM_COMMAND, MAKEWPARAM(ID_HISTORY_RANGE, CBN_SELCHANGE),
        reinterpret_cast<LPARAM>(GetDlgItem(g_main, ID_HISTORY_RANGE)));
    check("history range updates chart", !g_historyBuckets.empty() &&
        getText(ID_HISTORY_LABEL).find(L"peak") != std::wstring::npos);
    sample.phase = SoloMiner::Phase::Stopped;
    updateMonitoring(sample, true);
    check("stopped workers are not displayed as running",
        getText(ID_WORKERS_LIST).find(L"stopped") != std::wstring::npos);
    {
        LocalService service(false, true);
        std::string address;
        for (wchar_t c : fixtureAddress) address += static_cast<char>(c);
        SendDlgItemMessageW(g_main, ID_GPU_ENABLE, BM_SETCHECK, BST_UNCHECKED, 0);
        size_t previous = g_monitorHistory->data().size();
        g_solo.start(address, "127.0.0.1", service.port, MiningOptions{1, false});
        activateSoloUi();
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (std::chrono::steady_clock::now() < deadline &&
               g_monitorHistory->data().size() == previous && g_solo.running()) pump(100);
        check("mock-pool mining produces a real persisted CPU history sample",
            g_monitorHistory->data().size() > previous &&
            g_monitorHistory->data().back().cpuRate > 0 &&
            g_monitorHistory->data().back().cpuWorkers == 1);
        stopSolo();
        check("mock-pool stop leaves workers stopped and history available",
            !g_solo.running() && getText(ID_WORKERS_LIST).find(L"stopped") != std::wstring::npos);
    }
    command(ID_MONITOR_TOGGLE);
    check("monitoring can collapse without hiding finds", !g_monitorExpanded &&
        !IsWindowVisible(GetDlgItem(g_main, ID_WORKERS_LIST)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_FOUND_LIST)));
}

static void rigMonitoringTests() {
    check("rig settings can be configured later", g_rigConfigAvailable && g_monitorHistory != nullptr);
    if (!g_rigConfigAvailable || !g_monitorHistory) return;
    command(ID_MONITOR_TOGGLE);
    check("rig and sensor controls are visible", IsWindowVisible(GetDlgItem(g_main, ID_RIG_ADD)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_LIBRE_TOGGLE)) &&
        IsWindowVisible(GetDlgItem(g_main, ID_SENSOR_STATUS)));
    for (UINT dpi : {96u, 120u, 144u, 192u}) {
        g_dpi = dpi;
        resizeClient(740, 650);
        layoutControls();
        check("expanded remote controls fit at minimum width", fitsHorizontally());
    }
    g_dpi = 96;
    resizeClient(980, 860);
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (listener == INVALID_SOCKET || bind(listener, reinterpret_cast<sockaddr*>(&local), sizeof(local)) || listen(listener, 2))
        throw std::runtime_error("Cannot start mock rig");
    int addressSize = sizeof(local);
    if (getsockname(listener, reinterpret_cast<sockaddr*>(&local), &addressSize))
        throw std::runtime_error("Cannot read mock rig port");
    std::thread server([&] {
        for (const char* response : {
            R"({"STATUS":[{"STATUS":"S"}],"SUMMARY":[{"GHS 5s":20,"Accepted":7,"Rejected":1}]})",
            R"({"STATUS":[{"STATUS":"S"}],"DEVS":[{"Name":"mock ASIC","Temperature":61,"Power":120}]})"}) {
            fd_set ready;
            FD_ZERO(&ready); FD_SET(listener, &ready);
            timeval timeout{5, 0};
            if (select(0, &ready, nullptr, nullptr, &timeout) != 1) break;
            SOCKET peer = accept(listener, nullptr, nullptr);
            if (peer == INVALID_SOCKET) break;
            char buffer[1024];
            recv(peer, buffer, sizeof(buffer), 0);
            send(peer, response, static_cast<int>(strlen(response)), 0);
            closesocket(peer);
        }
    });
    setText(ID_RIG_ADDRESS, L"127.0.0.1");
    setText(ID_RIG_PORT, std::to_wstring(ntohs(local.sin_port)));
    size_t before = g_rigs.size();
    command(ID_RIG_ADD);
    check("adding a rig persists its endpoint", g_rigs.size() == before + 1 &&
        rig_monitor::load(g_monitorHistory->path() / L"rigs.csv") == g_rigs);
    pollRigs();
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!g_rigDone.load() && std::chrono::steady_clock::now() < deadline) pump(25);
    pollRigs();
    server.join();
    closesocket(listener);
    auto text = getText(ID_RIG_STATUS);
    check("actual mock rig response appears in monitoring UI", text.find(L"online") != std::wstring::npos &&
        text.find(L"mock ASIC") != std::wstring::npos && text.find(L"61 C") != std::wstring::npos &&
        text.find(L"accepted 7") != std::wstring::npos);
    SendDlgItemMessageW(g_main, ID_RIG_SELECT, CB_SETCURSEL, static_cast<WPARAM>(before), 0);
    withDialog(L"Remote rigs", IDYES, [] { command(ID_RIG_REMOVE); });
    check("removing a rig persists without contacting or changing it", g_rigs.size() == before &&
        rig_monitor::load(g_monitorHistory->path() / L"rigs.csv") == g_rigs);
    withDialog(L"Libre sensors", IDCANCEL, [] { command(ID_LIBRE_TOGGLE); });
    check("declining optional Libre setup sends no request", !g_libreEnabled && !g_libreThread.joinable());
    withDialog(L"Libre sensors", IDOK, [] { command(ID_LIBRE_TOGGLE); });
    check("optional Libre setting can be enabled later", g_libreEnabled &&
        std::filesystem::exists(g_monitorHistory->path() / L"libre-sensors.txt"));
    command(ID_LIBRE_TOGGLE);
    check("Libre sensors can be disabled again without a request", !g_libreEnabled && !g_libreThread.joinable());
    command(ID_MONITOR_TOGGLE);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc == 3 && std::string(argv[1]) == "--ckpool-live") {
        auto address = parseReceiveAddress(widenMonitor(argv[2]));
        if (!address.valid) {
            fprintf(stderr, "Live stats check requires a valid public receiving address.\n");
            return 1;
        }
        try {
            auto choice = chooseCkpoolStats(address, ckpoolRequest);
            check("native WinHTTP finds current address-specific CKPool stats",
                choice.error.empty() && !choice.url.empty());
            if (!choice.error.empty()) fwprintf(stderr, L"%ls\n", choice.error.c_str());
            if (choice.url == L"https://raw.stats.ckpool.org/users/" + address.address) {
                auto response = ckpoolRequest(L"raw.stats.ckpool.org", L"/users/" + address.address, true);
                auto stats = stratum::parse(response.body);
                printf("Live pool statistics: shares=%.0f; lastshare=%.0f; 5m hashrate=%s\n",
                    stats.at("shares").numeric(), stats.at("lastshare").numeric(),
                    stats.at("hashrate5m").string().c_str());
            }
        } catch (const std::exception& error) {
            fprintf(stderr, "Live stats diagnostic failed: %s\n", error.what());
            return 1;
        }
        return failures ? 1 : 0;
    }
    bool communicationsOnly = argc == 2 && std::string(argv[1]) == "--communications";
    bool addressDisplayOnly = argc == 2 && std::string(argv[1]) == "--address-display";
    bool ckpoolOnly = argc == 2 && std::string(argv[1]) == "--ckpool";
    bool miningOptionsOnly = argc == 2 && std::string(argv[1]) == "--mining-options";
    bool difficultyOnly = argc == 2 && std::string(argv[1]) == "--difficulty";
    bool findsOnly = argc == 2 && std::string(argv[1]) == "--finds";
    bool monitoringOnly = argc == 2 && std::string(argv[1]) == "--monitoring";
    bool rigsOnly = argc == 2 && std::string(argv[1]) == "--rigs";
    bool redrawOnly = argc == 2 && std::string(argv[1]) == "--redraw";
    bool candidateAlertOnly = argc == 2 && std::string(argv[1]) == "--candidate-alert";
    if (argc > 1 && !communicationsOnly && !addressDisplayOnly && !ckpoolOnly && !miningOptionsOnly && !difficultyOnly && !findsOnly && !monitoringOnly && !rigsOnly && !redrawOnly && !candidateAlertOnly) {
        fprintf(stderr, "Usage: test_ui [--communications|--address-display|--ckpool|--mining-options|--difficulty|--finds|--monitoring|--rigs|--redraw|--candidate-alert]\n");
        return 1;
    }
    using DpiAwareness = BOOL(WINAPI*)(HANDLE);
    auto dpiAware = reinterpret_cast<DpiAwareness>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
    if (dpiAware) dpiAware(reinterpret_cast<HANDLE>(-4));
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) return 1;
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    g_dpi = 96;
    rebuildFonts();
    g_bgBrush = CreateSolidBrush(CLR_BG);
    g_cardBrush = CreateSolidBrush(CLR_CARD);
    WNDCLASSW cls{};
    cls.lpfnWndProc = WndProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"BitcoinMinerUiTests";
    cls.hbrBackground = g_bgBrush;
    RegisterClassW(&cls);
    bool offscreen = redrawOnly || miningOptionsOnly || candidateAlertOnly;
    HWND window = CreateWindowExW(WS_EX_COMPOSITED, cls.lpszClassName, L"Bitcoin Miner - local UI tests",
        WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN,
        offscreen ? -30000 : 0, offscreen ? -30000 : 0, 980, 860, nullptr, nullptr, cls.hInstance, nullptr);
    if (!window) return 1;
    ShowWindow(window, SW_SHOWNOACTIVATE);
    try {
        pump(50);
        if (candidateAlertOnly) {
            candidateAlertTests();
        } else if (redrawOnly) {
            redrawTests();
            layoutTests();
            dashboardTests();
        } else if (rigsOnly) {
            rigMonitoringTests();
        } else if (monitoringOnly) {
            monitoringTests();
        } else if (findsOnly) {
            layoutTests();
            findsTests();
        } else if (difficultyOnly) {
            layoutTests();
            difficultyTests();
        } else if (miningOptionsOnly) {
            miningOptionsTests();
            difficultyTests();
        } else if (ckpoolOnly) {
            ckpoolStatsTests();
        } else if (addressDisplayOnly) {
            layoutTests();
            addressDisplayTests();
        } else if (communicationsOnly) {
            layoutTests();
            communicationsTests();
            setText(ID_WALLET_ADDRESS, fixtureAddress);
            soloRecoveryTests();
        } else {
            ClipboardDialogGuard clipboardDialogs;
            ClipboardTextBackup clipboardBackup;
            addressTests();
            layoutTests();
            addressDisplayTests();
            ckpoolStatsTests();
            demoTests();
            hardwareTests();
            miningOptionsTests();
            dashboardTests();
            communicationsTests();
            soloRecoveryTests();
            findsTests();
            monitoringTests();
            rigMonitoringTests();
        }
    } catch (const std::exception& error) {
        printf("[FAIL] UI test exception: %s\n", error.what());
        ++failures;
    }
    stopMining(true);
    DestroyWindow(window);
    for (HFONT font : {g_font, g_mono, g_clipFont, g_titleFont, g_bubbleTitle}) if (font) DeleteObject(font);
    DeleteObject(g_bgBrush);
    DeleteObject(g_cardBrush);
    WSACleanup();
    printf("\n=== %s ===\n", failures ? "SOME UI TESTS FAILED" : "ALL UI TESTS PASSED");
    return failures ? 1 : 0;
}
