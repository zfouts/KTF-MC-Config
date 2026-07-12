// KTF-MC-Config - plain Win32 API version (no MFC), for GCC/MinGW-w64.
//
// Build: see Makefile in this folder. Requires MinGW-w64 (not the older
// 32-bit-only "mingw.org" toolchain) so the full modern Win32/commctrl
// headers are available.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>
#include <utility>

#include "resource.h"
#include "SerialPort.h"
#include "CommandTable.h"

// The startup batch doesn't advance on a fixed per-command delay - MeshCore's
// response time varies, and it also echoes the typed command back before
// printing the real reply, which a fixed timer can't account for. Instead:
//   - TIMER_ID_TIMEOUT: safety net - if NOTHING (not even an echo) comes
//     back within this long, give up on the command and move on.
//   - TIMER_ID_SETTLE: restarted on every line received; once it fires
//     (meaning nothing new arrived for that long), the reply is considered
//     finished and the next queued command (or the single manual command)
//     is considered done.
#define TIMER_ID_SETTLE      1
#define TIMER_ID_TIMEOUT     2
#define SETTLE_MS            200   // quiet period that ends a reply
#define COMMAND_TIMEOUT_MS   800   // max wait if a command gets no reply at all

// Category names, in the same order CommandTable.h groups them in. Each has
// its own combo/param/send row in the dialog (IDC_CAT_*_BASE + index).
static const wchar_t* kCategories[NUM_CATEGORIES] = {
    L"Operational", L"Neighbors", L"Statistics", L"Logging", L"Info",
    L"Radio", L"System", L"Routing", L"ACL", L"Region", L"GPS", L"Sensors", L"Bridge"
};

// Shared GUI resources, created once in wWinMain before the dialog exists -
// deliberately NOT stored on AppState, because WM_CTLCOLORDLG and similar
// messages can arrive while the dialog's controls are still being created,
// before WM_INITDIALOG (and therefore before AppState) exists.
static HBRUSH g_hBackgroundBrush = nullptr; // #95B5FF main window background
static HBRUSH g_hWhiteBrush      = nullptr; // results panel background
static HFONT  g_hFont            = nullptr; // Arial Bold 12, applied to all controls
static FILE*  g_logFile          = nullptr; // KTF-MC-Config.log, opened once, appended forever

// Per-dialog state. A pointer to this is stashed in GWLP_USERDATA so every
// message handler can get at it without using globals.
struct AppState
{
    CSerialPort  serial;

    // Which command's reply we're currently expecting, and whether the next
    // (non-echo) line received is the first line of that reply.
    std::wstring pendingLabel;
    bool         freshLabel = false;

    // The exact text of the last command sent, so we can recognize and
    // skip the device echoing it back before its real reply arrives, and
    // so we know which static grid field (if any) a reply belongs to.
    std::string  lastSentCommand;

    // Startup batch: every "get ..." command, "neighbors", "ver" and
    // "board", sent one at a time and advanced by the settle/timeout timers.
    std::vector<std::pair<std::wstring, std::string>> queue;
    size_t queuePos     = 0;
    bool   queueRunning = false;

    // A single manual command sent from one of the category rows, tracked
    // the same way so its Send button can turn red while awaiting a reply.
    bool manualPending       = false;
    int  manualCategoryIndex = -1;

    // Commands available in each category's combo box, built once at startup.
    std::vector<CommandDef> categoryCommands[NUM_CATEGORIES];

    // Original (client-relative) positions of the resizable controls,
    // captured once at WM_INITDIALOG, used by WM_SIZE to reposition things.
    RECT resultsRect;
    RECT catRowRect[NUM_CATEGORIES][3]; // [i][0]=combo [1]=param [2]=send
    int  designWidth  = 0;
    int  designHeight = 0;
};

// ---------------------------------------------------------------------------
// Logging (to file - there is no on-screen log panel anymore)
// ---------------------------------------------------------------------------

static std::wstring GetExeDirectory()
{
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return L"";

    wchar_t* lastSlash = wcsrchr(path, L'\\');
    if (lastSlash)
        *(lastSlash + 1) = L'\0';
    else
        path[0] = L'\0';

    return std::wstring(path);
}

static void OpenLogFile()
{
    std::wstring logPath = GetExeDirectory() + L"KTF-MC-Config.log";
    g_logFile = _wfopen(logPath.c_str(), L"a");
}

static void AppendLog(const std::wstring& line)
{
    if (!g_logFile) return;

    SYSTEMTIME st;
    GetLocalTime(&st);

    char narrow[512];
    WideCharToMultiByte(CP_ACP, 0, line.c_str(), -1, narrow, sizeof(narrow), nullptr, nullptr);

    fprintf(g_logFile, "[%04d-%02d-%02d %02d:%02d:%02d] %s\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, narrow);
    fflush(g_logFile);
}

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static void SetStatusText(HWND hDlg, const std::wstring& text)
{
    SetDlgItemTextW(hDlg, IDC_STATIC_STATUS, text.c_str());
}

// Strips a leading "Get " from a command's display name, so "Get Node Name"
// becomes "Node Name" for the results panel.
static std::wstring CleanCommandLabel(const std::wstring& displayName)
{
    const std::wstring prefix = L"Get ";
    if (displayName.rfind(prefix, 0) == 0)
        return displayName.substr(prefix.size());
    return displayName;
}

// MeshCore prefixes some reply lines with "->" or "-> >" - strips any
// leading run of that (and the whitespace around it) for display.
static std::wstring CleanResponseLine(const std::wstring& raw)
{
    std::wstring s = raw;

    auto trimLeft = [&s]() {
        size_t p = s.find_first_not_of(L" \t");
        s = (p == std::wstring::npos) ? L"" : s.substr(p);
    };
    auto trimRight = [&s]() {
        size_t p = s.find_last_not_of(L" \t");
        s = (p == std::wstring::npos) ? L"" : s.substr(0, p + 1);
    };

    trimLeft();
    trimRight();
    bool changed = true;
    while (changed)
    {
        changed = false;

        // Leading "->" or ">".
        if (s.rfind(L"->", 0) == 0) { s = s.substr(2); changed = true; }
        else if (!s.empty() && s[0] == L'>') { s = s.substr(1); changed = true; }
        if (changed) trimLeft();

        // Trailing "->" or ">" (MeshCore sometimes appends this instead of,
        // or in addition to, a leading one).
        if (s.size() >= 2 && s.compare(s.size() - 2, 2, L"->") == 0) { s = s.substr(0, s.size() - 2); changed = true; }
        else if (!s.empty() && s.back() == L'>') { s.pop_back(); changed = true; }
        if (changed) trimRight();
    }
    return s;
}

// Maps the small set of commands that feed the static info grid at the top
// of the window to their control ID - everything else goes to the results
// panel instead. "ver" and "board" are included even though they don't
// start with "get " (MeshCore doesn't prefix them that way).
static int GetStaticFieldControlId(const std::string& command)
{
    if (command == "get name")        return IDC_STATIC_VAL_NAME;
    if (command == "board")           return IDC_STATIC_VAL_BOARD;
    if (command == "ver")             return IDC_STATIC_VAL_VER;
    if (command == "get owner.info")  return IDC_STATIC_VAL_OWNER;
    if (command == "get public.key")  return IDC_STATIC_VAL_PUBKEY;
    if (command == "get lat")         return IDC_STATIC_VAL_LAT;
    if (command == "get lon")         return IDC_STATIC_VAL_LON;
    if (command == "get role")        return IDC_STATIC_VAL_ROLE;
    if (command == "get repeat")      return IDC_STATIC_VAL_REPEAT;
    if (command == "get freq")        return IDC_STATIC_VAL_FREQ;
    if (command == "get tx")          return IDC_STATIC_VAL_TXPOWER;
    return 0;
}

// pwrmgt.bootmv is reported in millivolts; shown here as volts (divide by 100).
// pwrmgt.bootmv is reported in true millivolts; shown here as volts (divide by 1000).
static std::wstring ConvertBootVoltage(const std::wstring& raw)
{
    double mv = wcstod(raw.c_str(), nullptr);
    wchar_t buf[64];
    swprintf(buf, 64, L"%.3fV", mv / 1000.0);
    return std::wstring(buf);
}

// Appends one line of a command's reply to the results panel (for anything
// NOT routed to the static grid). If this is the first (non-echo) line
// since the command was sent, prints "Label : value" on one line; for
// "neighbors" specifically, the label gets its own line first so every
// neighbor entry lines up underneath it instead of the first one sharing
// the header line. No blank line is inserted between groups.
static void AppendResultLine(HWND hDlg, AppState* state, const std::wstring& line)
{
    HWND hEdit = GetDlgItem(hDlg, IDC_EDIT_RESULTS);
    std::wstring cleanLine = CleanResponseLine(line);

    if (state->lastSentCommand == "get pwrmgt.bootmv")
        cleanLine = ConvertBootVoltage(cleanLine);

    std::wstring text;

    bool isNeighbors = (state->lastSentCommand == "neighbors");

    if (state->freshLabel)
    {
        if (isNeighbors)
            text = state->pendingLabel + L":\r\n    " + cleanLine + L"\r\n";
        else
            text = state->pendingLabel + L" : " + cleanLine + L"\r\n";
        state->freshLabel = false;
    }
    else
    {
        text = L"    " + cleanLine + L"\r\n";
    }

    int len = GetWindowTextLengthW(hEdit);
    SendMessageW(hEdit, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(hEdit, EM_REPLACESEL, FALSE, (LPARAM)text.c_str());
    SendMessageW(hEdit, EM_SCROLLCARET, 0, 0);
}

static void RefreshPortList(HWND hDlg)
{
    HWND hCombo = GetDlgItem(hDlg, IDC_COMBO_PORT);
    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
    for (const auto& port : CSerialPort::EnumeratePorts())
        SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)port.c_str());
    if (SendMessageW(hCombo, CB_GETCOUNT, 0, 0) > 0)
        SendMessageW(hCombo, CB_SETCURSEL, 0, 0);
}

// Fills each category's combo with that category's commands, plus the
// category name itself as a placeholder first entry (index 0) so nothing
// is accidentally "selected" until the user actually picks a command.
static void PopulateCategoryCombos(HWND hDlg, AppState* state)
{
    for (int i = 0; i < NUM_CATEGORIES; i++)
    {
        state->categoryCommands[i].clear();
        for (const auto& cmd : GetCommandTable())
            if (cmd.category == kCategories[i])
                state->categoryCommands[i].push_back(cmd);

        HWND hCombo = GetDlgItem(hDlg, IDC_CAT_COMBO_BASE + i);
        SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)kCategories[i]);
        for (const auto& cmd : state->categoryCommands[i])
            SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)cmd.displayName.c_str());
        SendMessageW(hCombo, CB_SETCURSEL, 0, 0);
    }
}

static void SetAllRowsEnabled(HWND hDlg, bool enabled)
{
    for (int i = 0; i < NUM_CATEGORIES; i++)
    {
        EnableWindow(GetDlgItem(hDlg, IDC_CAT_COMBO_BASE + i), enabled);
        EnableWindow(GetDlgItem(hDlg, IDC_CAT_PARAM_BASE + i), enabled);
        EnableWindow(GetDlgItem(hDlg, IDC_CAT_SEND_BASE + i), enabled);
    }
}

static void SetConnectedUI(HWND hDlg, bool connected)
{
    EnableWindow(GetDlgItem(hDlg, IDC_COMBO_PORT), !connected);
    SetDlgItemTextW(hDlg, IDC_BUTTON_CONNECT, connected ? L"Disconnect" : L"Connect");
    InvalidateRect(GetDlgItem(hDlg, IDC_BUTTON_CONNECT), nullptr, TRUE);
    if (!connected)
        SetAllRowsEnabled(hDlg, false); // re-enabled once the startup batch finishes

    HMENU hMenu = GetMenu(hDlg);
    if (hMenu)
    {
        EnableMenuItem(hMenu, ID_FILE_CONNECT,    MF_BYCOMMAND | (connected ? MF_GRAYED : MF_ENABLED));
        EnableMenuItem(hMenu, ID_FILE_DISCONNECT, MF_BYCOMMAND | (connected ? MF_ENABLED : MF_GRAYED));
    }
}

static RECT GetClientRelativeRect(HWND hDlg, int ctrlId)
{
    RECT rc = { 0, 0, 0, 0 };
    HWND h = GetDlgItem(hDlg, ctrlId);
    if (h)
    {
        GetWindowRect(h, &rc);
        MapWindowPoints(nullptr, hDlg, (LPPOINT)&rc, 2);
    }
    return rc;
}

static BOOL CALLBACK SetFontEnumProc(HWND hwnd, LPARAM lParam)
{
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)lParam, TRUE);
    return TRUE;
}

// ---------------------------------------------------------------------------
// Startup query batch (runs automatically after Connect)
// ---------------------------------------------------------------------------

// Every "get ..." command, plus "neighbors", "ver" and "board" (which feed
// the static grid but don't start with "get ").
static void BuildStartupQueue(AppState* state)
{
    state->queue.clear();
    for (const auto& cmd : GetCommandTable())
    {
        bool isGet = cmd.command.rfind("get ", 0) == 0;
        bool isNeighbors = (cmd.command == "neighbors");
        bool isSpecialInfo = (cmd.command == "ver" || cmd.command == "board");
        if (isGet || isNeighbors || isSpecialInfo)
            state->queue.push_back({ CleanCommandLabel(cmd.displayName), cmd.command });
    }
    state->queuePos = 0;
}

// Sends the next queued command, or wraps up the batch if none remain.
static void SendNextQueued(HWND hDlg, AppState* state)
{
    KillTimer(hDlg, TIMER_ID_SETTLE);
    KillTimer(hDlg, TIMER_ID_TIMEOUT);

    if (!state->serial.IsOpen())
    {
        state->queueRunning = false;
        return;
    }

    if (state->queuePos >= state->queue.size())
    {
        state->queueRunning = false;
        SetAllRowsEnabled(hDlg, true);
        SetStatusText(hDlg, L"Ready.");
        AppendLog(L"Startup queries complete.");
        return;
    }

    const auto& entry = state->queue[state->queuePos];
    state->queuePos++;

    state->lastSentCommand = entry.second;
    state->serial.WriteLine(entry.second);
    AppendLog(L"> " + std::wstring(entry.second.begin(), entry.second.end()));

    state->pendingLabel = entry.first;
    state->freshLabel = true;

    wchar_t status[128];
    wsprintfW(status, L"Querying device... (%d of %d)", (int)state->queuePos, (int)state->queue.size());
    SetStatusText(hDlg, status);

    SetTimer(hDlg, TIMER_ID_TIMEOUT, COMMAND_TIMEOUT_MS, nullptr);
}

// ---------------------------------------------------------------------------
// Button handlers
// ---------------------------------------------------------------------------

static void OnConnectClicked(HWND hDlg, AppState* state)
{
    if (state->serial.IsOpen())
    {
        KillTimer(hDlg, TIMER_ID_SETTLE);
        KillTimer(hDlg, TIMER_ID_TIMEOUT);
        state->queueRunning = false;
        state->manualPending = false;
        state->serial.Close();
        SetConnectedUI(hDlg, false);
        SetStatusText(hDlg, L"");
        AppendLog(L"Disconnected.");
        return;
    }

    HWND hCombo = GetDlgItem(hDlg, IDC_COMBO_PORT);
    int sel = (int)SendMessageW(hCombo, CB_GETCURSEL, 0, 0);
    if (sel == CB_ERR)
    {
        MessageBoxW(hDlg, L"Select a COM port first.", L"KTF-MC-Config", MB_OK | MB_ICONWARNING);
        return;
    }

    wchar_t portName[64] = { 0 };
    SendMessageW(hCombo, CB_GETLBTEXT, sel, (LPARAM)portName);

    if (!state->serial.Open(hDlg, portName, 115200))
    {
        std::wstring msg = std::wstring(L"Could not open ") + portName + L".";
        MessageBoxW(hDlg, msg.c_str(), L"KTF-MC-Config", MB_OK | MB_ICONERROR);
        return;
    }

    SetConnectedUI(hDlg, true);
    AppendLog(std::wstring(L"Connected to ") + portName + L".");

    SetDlgItemTextW(hDlg, IDC_EDIT_RESULTS, L"");
    static const int staticIds[] = {
        IDC_STATIC_VAL_NAME, IDC_STATIC_VAL_BOARD, IDC_STATIC_VAL_VER,
        IDC_STATIC_VAL_OWNER, IDC_STATIC_VAL_LAT, IDC_STATIC_VAL_LON,
        IDC_STATIC_VAL_ROLE, IDC_STATIC_VAL_REPEAT, IDC_STATIC_VAL_FREQ, IDC_STATIC_VAL_TXPOWER
    };
    for (int id : staticIds)
        SetDlgItemTextW(hDlg, id, L"");

    BuildStartupQueue(state);
    state->queueRunning = true;
    SetAllRowsEnabled(hDlg, false);
    SendNextQueued(hDlg, state);
}

static void OnSendClicked(HWND hDlg, AppState* state, int categoryIndex)
{
    if (state->queueRunning || state->manualPending) return;

    HWND hCombo = GetDlgItem(hDlg, IDC_CAT_COMBO_BASE + categoryIndex);
    int sel = (int)SendMessageW(hCombo, CB_GETCURSEL, 0, 0);
    if (sel <= 0) return; // index 0 is the category-name placeholder, not a command

    const auto& cmdList = state->categoryCommands[categoryIndex];
    size_t cmdIdx = (size_t)(sel - 1);
    if (cmdIdx >= cmdList.size()) return;
    const auto& cmd = cmdList[cmdIdx];

    std::string toSend = cmd.command;
    if (cmd.takesParam)
    {
        wchar_t param[256] = { 0 };
        GetDlgItemTextW(hDlg, IDC_CAT_PARAM_BASE + categoryIndex, param, 256);
        char narrow[256] = { 0 };
        WideCharToMultiByte(CP_ACP, 0, param, -1, narrow, sizeof(narrow), nullptr, nullptr);
        toSend += " ";
        toSend += narrow;
    }

    state->lastSentCommand = toSend;
    state->serial.WriteLine(toSend);
    AppendLog(L"> " + std::wstring(toSend.begin(), toSend.end()));

    state->pendingLabel = CleanCommandLabel(cmd.displayName);
    state->freshLabel = true;

    state->manualPending = true;
    state->manualCategoryIndex = categoryIndex;
    SetAllRowsEnabled(hDlg, false);
    InvalidateRect(GetDlgItem(hDlg, IDC_CAT_SEND_BASE + categoryIndex), nullptr, TRUE);

    SetTimer(hDlg, TIMER_ID_TIMEOUT, COMMAND_TIMEOUT_MS, nullptr);
}

static void OnSerialLine(HWND hDlg, AppState* state, LPARAM lParam)
{
    std::string* pLine = reinterpret_cast<std::string*>(lParam);
    std::string line = *pLine;
    delete pLine;

    AppendLog(L"< " + std::wstring(line.begin(), line.end()));

    bool isEcho = (!state->lastSentCommand.empty() && line == state->lastSentCommand);

    if (!isEcho && !state->pendingLabel.empty())
    {
        int staticId = GetStaticFieldControlId(state->lastSentCommand);
        if (staticId != 0)
        {
            // Only the FIRST real line sets the field - MeshCore sometimes
            // follows the actual value with a trailing prompt/echo-like
            // line (e.g. a stray "-> >"), which would otherwise overwrite
            // the correct value right after it's set.
            if (state->freshLabel)
            {
                std::wstring cleanVal = CleanResponseLine(std::wstring(line.begin(), line.end()));
                if (state->lastSentCommand == "get repeat")
                    cleanVal = L"Repeat:" + cleanVal;
                else if (state->lastSentCommand == "get tx")
                    cleanVal = L"Power:" + cleanVal;
                else if (state->lastSentCommand == "ver")
                    cleanVal = L"Ver: " + cleanVal;
                else if (state->lastSentCommand == "get owner.info")
                    cleanVal = L"Owner: " + cleanVal;
                else if (state->lastSentCommand == "get public.key")
                    cleanVal = cleanVal.substr(0, (size_t)8 < cleanVal.size() ? 8 : cleanVal.size());
                SetDlgItemTextW(hDlg, staticId, cleanVal.c_str());
                state->freshLabel = false;
            }
        }
        else
        {
            AppendResultLine(hDlg, state, std::wstring(line.begin(), line.end()));
        }
    }

    if (state->queueRunning || state->manualPending)
    {
        KillTimer(hDlg, TIMER_ID_TIMEOUT);
        KillTimer(hDlg, TIMER_ID_SETTLE);
        SetTimer(hDlg, TIMER_ID_SETTLE, SETTLE_MS, nullptr);
    }
}

// ---------------------------------------------------------------------------
// Dialog procedure
// ---------------------------------------------------------------------------

#define APP_VERSION L"1.0.0"

static void ShowAboutBox(HWND hDlg)
{
    wchar_t msg[512];
    wsprintfW(msg,
        L"KTF-MC-Config\r\n\r\nVersion: %s\r\nBuilt: %hs %hs\r\n\r\n"
        L"A MeshCore serial configuration and monitoring tool.\r\n\r\n"
        L"Written by Jim K5KTF\r\nJim@k5ktf.com",
        APP_VERSION, __DATE__, __TIME__);
    MessageBoxW(hDlg, msg, L"About KTF-MC-Config", MB_OK | MB_ICONINFORMATION);
}

static void OpenHelpFile(HWND hDlg)
{
    std::wstring helpPath = GetExeDirectory() + L"KTF-MC-Config-Help.html";
    HINSTANCE result = ShellExecuteW(hDlg, L"open", helpPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if ((INT_PTR)result <= 32)
    {
        MessageBoxW(hDlg,
            L"Could not open the help file. Make sure KTF-MC-Config-Help.html "
            L"is in the same folder as the .exe.",
            L"Help", MB_OK | MB_ICONWARNING);
    }
}

// Menu item IDs for individual commands are IDM_CMD_BASE + categoryIndex*100
// + positionWithinCategory (see the Commands POPUP in app.rc). Picking one
// just selects it in that category's combo box - it doesn't send it, so
// parameterized commands still get a chance to have their value filled in.
static void SelectCommandFromMenu(HWND hDlg, AppState* state, int menuId)
{
    int offset = menuId - IDM_CMD_BASE;
    int categoryIndex = offset / 100;
    int position = offset % 100;

    if (categoryIndex < 0 || categoryIndex >= NUM_CATEGORIES) return;
    if (position < 0 || (size_t)position >= state->categoryCommands[categoryIndex].size()) return;

    HWND hCombo = GetDlgItem(hDlg, IDC_CAT_COMBO_BASE + categoryIndex);
    SendMessageW(hCombo, CB_SETCURSEL, position + 1, 0); // +1: index 0 is the placeholder
    SetFocus(hCombo);
}

static INT_PTR CALLBACK DialogProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    AppState* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(hDlg, GWLP_USERDATA));

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        state = new AppState();
        SetWindowLongPtrW(hDlg, GWLP_USERDATA, (LONG_PTR)state);

        HICON hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APPICON),
                                         IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        if (hIcon)
        {
            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
        }

        if (g_hFont)
            EnumChildWindows(hDlg, SetFontEnumProc, (LPARAM)g_hFont);

        RefreshPortList(hDlg);
        PopulateCategoryCombos(hDlg, state);
        SetConnectedUI(hDlg, false);

        state->resultsRect = GetClientRelativeRect(hDlg, IDC_EDIT_RESULTS);
        for (int i = 0; i < NUM_CATEGORIES; i++)
        {
            state->catRowRect[i][0] = GetClientRelativeRect(hDlg, IDC_CAT_COMBO_BASE + i);
            state->catRowRect[i][1] = GetClientRelativeRect(hDlg, IDC_CAT_PARAM_BASE + i);
            state->catRowRect[i][2] = GetClientRelativeRect(hDlg, IDC_CAT_SEND_BASE + i);
        }
        RECT rcClient;
        GetClientRect(hDlg, &rcClient);
        state->designWidth = rcClient.right;
        state->designHeight = rcClient.bottom;

        return TRUE;
    }

    case WM_COMMAND:
        if (!state) break;
        {
            int id = LOWORD(wParam);
            if (id == IDC_BUTTON_CONNECT)
            {
                OnConnectClicked(hDlg, state);
                return TRUE;
            }
            if (id >= IDC_CAT_SEND_BASE && id < IDC_CAT_SEND_BASE + NUM_CATEGORIES)
            {
                OnSendClicked(hDlg, state, id - IDC_CAT_SEND_BASE);
                return TRUE;
            }
            if (id == ID_FILE_CONNECT)
            {
                if (!state->serial.IsOpen()) OnConnectClicked(hDlg, state);
                return TRUE;
            }
            if (id == ID_FILE_DISCONNECT)
            {
                if (state->serial.IsOpen()) OnConnectClicked(hDlg, state);
                return TRUE;
            }
            if (id == ID_FILE_EXIT)
            {
                PostMessageW(hDlg, WM_CLOSE, 0, 0);
                return TRUE;
            }
            if (id == ID_HELP_ABOUT)
            {
                ShowAboutBox(hDlg);
                return TRUE;
            }
            if (id == ID_HELP_DOCS)
            {
                OpenHelpFile(hDlg);
                return TRUE;
            }
            if (id >= IDM_CMD_BASE && id < IDM_CMD_BASE + NUM_CATEGORIES * 100)
            {
                SelectCommandFromMenu(hDlg, state, id);
                return TRUE;
            }
        }
        break;

    case WM_TIMER:
        if (!state) break;
        if (wParam == TIMER_ID_SETTLE)
        {
            if (state->queueRunning)
            {
                SendNextQueued(hDlg, state);
            }
            else if (state->manualPending)
            {
                int idx = state->manualCategoryIndex;
                state->manualPending = false;
                state->manualCategoryIndex = -1;
                SetAllRowsEnabled(hDlg, true);
                if (idx >= 0) InvalidateRect(GetDlgItem(hDlg, IDC_CAT_SEND_BASE + idx), nullptr, TRUE);
            }
            return TRUE;
        }
        if (wParam == TIMER_ID_TIMEOUT)
        {
            if (state->queueRunning)
            {
                if (state->freshLabel)
                {
                    int staticId = GetStaticFieldControlId(state->lastSentCommand);
                    if (staticId != 0) SetDlgItemTextW(hDlg, staticId, L"(no reply)");
                    else AppendResultLine(hDlg, state, L"(no reply)");
                }
                AppendLog(L"(no reply, moving on)");
                SendNextQueued(hDlg, state);
            }
            else if (state->manualPending)
            {
                if (state->freshLabel)
                    AppendResultLine(hDlg, state, L"(no reply)");
                AppendLog(L"(no reply)");
                int idx = state->manualCategoryIndex;
                state->manualPending = false;
                state->manualCategoryIndex = -1;
                SetAllRowsEnabled(hDlg, true);
                if (idx >= 0) InvalidateRect(GetDlgItem(hDlg, IDC_CAT_SEND_BASE + idx), nullptr, TRUE);
            }
            return TRUE;
        }
        break;

    case WM_SERIAL_LINE:
        if (state) OnSerialLine(hDlg, state, lParam);
        return TRUE;

    case WM_SERIAL_ERROR:
        if (state)
        {
            KillTimer(hDlg, TIMER_ID_SETTLE);
            KillTimer(hDlg, TIMER_ID_TIMEOUT);
            state->queueRunning = false;
            state->manualPending = false;
            AppendLog(L"Serial error, port closed unexpectedly.");
            state->serial.Close();
            SetConnectedUI(hDlg, false);
            SetStatusText(hDlg, L"");
        }
        return TRUE;

    case WM_SIZE:
        if (state && state->designWidth > 0 && wParam != SIZE_MINIMIZED)
        {
            int newW = LOWORD(lParam);
            int newH = HIWORD(lParam);
            int dx = newW - state->designWidth;  if (dx < 0) dx = 0;
            int dy = newH - state->designHeight; if (dy < 0) dy = 0;

            RECT& rr = state->resultsRect;
            SetWindowPos(GetDlgItem(hDlg, IDC_EDIT_RESULTS), nullptr,
                         rr.left, rr.top, (rr.right - rr.left) + dx, (rr.bottom - rr.top) + dy,
                         SWP_NOZORDER);

            static const int rowBase[3] = { IDC_CAT_COMBO_BASE, IDC_CAT_PARAM_BASE, IDC_CAT_SEND_BASE };
            for (int i = 0; i < NUM_CATEGORIES; i++)
            {
                for (int c = 0; c < 3; c++)
                {
                    RECT& r = state->catRowRect[i][c];
                    SetWindowPos(GetDlgItem(hDlg, rowBase[c] + i), nullptr,
                                 r.left, r.top + dy, r.right - r.left, r.bottom - r.top,
                                 SWP_NOZORDER);
                }
            }
        }
        break;

    case WM_GETMINMAXINFO:
        if (state && state->designWidth > 0)
        {
            MINMAXINFO* mmi = (MINMAXINFO*)lParam;
            RECT rc = { 0, 0, state->designWidth, state->designHeight };
            AdjustWindowRectEx(&rc, (DWORD)GetWindowLongW(hDlg, GWL_STYLE), FALSE,
                               (DWORD)GetWindowLongW(hDlg, GWL_EXSTYLE));
            mmi->ptMinTrackSize.x = rc.right - rc.left;
            mmi->ptMinTrackSize.y = rc.bottom - rc.top;
            return 0;
        }
        break;

    case WM_CTLCOLORDLG:
        return (INT_PTR)g_hBackgroundBrush;

    case WM_CTLCOLORSTATIC:
    {
        HDC hdc = (HDC)wParam;
        HWND hCtl = (HWND)lParam;
        wchar_t className[32];
        GetClassNameW(hCtl, className, 32);

        if (_wcsicmp(className, L"STATIC") == 0)
        {
            SetTextColor(hdc, RGB(0, 0, 0));
            SetBkColor(hdc, RGB(149, 181, 255));
            return (INT_PTR)g_hBackgroundBrush;
        }
        if (GetDlgCtrlID(hCtl) == IDC_EDIT_RESULTS)
        {
            SetTextColor(hdc, RGB(0, 0, 0));
            SetBkColor(hdc, RGB(255, 255, 255));
            return (INT_PTR)g_hWhiteBrush;
        }
        break; // anything unexpected falls back to default handling
    }

    case WM_DRAWITEM:
    {
        LPDRAWITEMSTRUCT dis = (LPDRAWITEMSTRUCT)lParam;
        COLORREF bg;
        bool recognized = true;

        if ((int)dis->CtlID == IDC_BUTTON_CONNECT)
        {
            bg = (state && state->serial.IsOpen()) ? RGB(0, 198, 19) : RGB(255, 255, 0);
        }
        else if ((int)dis->CtlID >= IDC_CAT_SEND_BASE && (int)dis->CtlID < IDC_CAT_SEND_BASE + NUM_CATEGORIES)
        {
            int idx = (int)dis->CtlID - IDC_CAT_SEND_BASE;
            bg = (state && state->manualPending && state->manualCategoryIndex == idx)
                     ? RGB(255, 0, 0) : RGB(255, 255, 0);
        }
        else
        {
            recognized = false;
        }

        if (!recognized) break;

        if (dis->itemState & ODS_DISABLED)
            bg = RGB(200, 200, 200);

        HBRUSH br = CreateSolidBrush(bg);
        FillRect(dis->hDC, &dis->rcItem, br);
        DeleteObject(br);

        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, RGB(0, 0, 0));
        HFONT oldFont = g_hFont ? (HFONT)SelectObject(dis->hDC, g_hFont) : nullptr;

        wchar_t text[64];
        GetWindowTextW(dis->hwndItem, text, 64);
        DrawTextW(dis->hDC, text, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        if (oldFont) SelectObject(dis->hDC, oldFont);

        DrawEdge(dis->hDC, &dis->rcItem, (dis->itemState & ODS_SELECTED) ? EDGE_SUNKEN : EDGE_RAISED, BF_RECT);
        return TRUE;
    }

    case WM_CLOSE:
        if (state)
        {
            KillTimer(hDlg, TIMER_ID_SETTLE);
            KillTimer(hDlg, TIMER_ID_TIMEOUT);
            state->serial.Close();
            delete state;
            SetWindowLongPtrW(hDlg, GWLP_USERDATA, 0);
        }
        EndDialog(hDlg, 0);
        return TRUE;
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int)
{
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    g_hBackgroundBrush = CreateSolidBrush(RGB(149, 181, 255));
    g_hWhiteBrush      = CreateSolidBrush(RGB(255, 255, 255));

    HDC hdcScreen = GetDC(nullptr);
    int fontHeight = -MulDiv(12, GetDeviceCaps(hdcScreen, LOGPIXELSY), 72);
    ReleaseDC(nullptr, hdcScreen);
    g_hFont = CreateFontW(fontHeight, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Arial");

    OpenLogFile();
    AppendLog(L"KTF-MC-Config started.");

    DialogBoxParamW(hInstance, MAKEINTRESOURCEW(IDD_MAIN), nullptr, DialogProc, 0);

    if (g_logFile) fclose(g_logFile);
    if (g_hFont) DeleteObject(g_hFont);
    if (g_hBackgroundBrush) DeleteObject(g_hBackgroundBrush);
    if (g_hWhiteBrush) DeleteObject(g_hWhiteBrush);
    return 0;
}
