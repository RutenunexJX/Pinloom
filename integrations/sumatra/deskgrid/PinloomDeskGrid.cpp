/* Pinloom paired reader integration. License: GPLv3 (see COPYING). */
#include "utils/BaseUtil.h"
#include "utils/FileUtil.h"
#include "utils/JsonParser.h"
#include "utils/WinUtil.h"
#include "wingui/UIModels.h"
#include "Settings.h"
#include "AppTools.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "WindowTab.h"
#include "Selection.h"
#include "PinloomCapture.h"
#include "PinloomDeskGrid.h"
#include <shellapi.h>
#include <algorithm>
#include <charconv>
#include <string>
#include <vector>

namespace {
constexpr size_t frameLimit = 8192;
enum class Phase { Waiting, Suspended, Active, Released, Closed };
struct Session {
    HANDLE pipe = INVALID_HANDLE_VALUE;
    HANDLE profileLock = INVALID_HANDLE_VALUE;
    ULONG hostPid = 0;
    HWND parent = nullptr;
    MainWindow* window = nullptr;
    LONG_PTR originalStyle = 0;
    UINT_PTR timer = 0;
    std::string input, target, locator, position, library;
    std::wstring profileSlot, profileGroup;
    std::vector<HWND> dialogs;
    DeskGridPdfPosition initial;
    ScrollState scroll;
    float zoom = 0;
    HWND focus = nullptr;
    Phase phase = Phase::Waiting;
    bool closing = false;
    bool positionPending = true;
} session;

DWORD owner(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid;
}
bool transmit(const std::string& json) {
    if (session.pipe == INVALID_HANDLE_VALUE) return false;
    const std::string line = json + '\n';
    DWORD wrote = 0;
    return WriteFile(session.pipe, line.data(), (DWORD)line.size(), &wrote, nullptr) && wrote == line.size();
}
void event(const char* name) { transmit("{\"event\":\"" + std::string(name) + "\"}"); }
void failure(const std::string& why) {
    transmit("{\"event\":\"error\",\"message\":" + QuotePinloomJson(why) + "}");
}
struct Command : json::ValueVisitor {
    std::string op, parent, parentPid;
    bool Visit(const char* key, const char* value, json::Type type) override {
        std::string* dest = nullptr;
        if (str::Eq(key, "/op")) dest = &op;
        if (str::Eq(key, "/parent")) dest = &parent;
        if (str::Eq(key, "/parentPid")) dest = &parentPid;
        if (dest) {
            if (!dest->empty() || type != json::Type::String) return false;
            *dest = value;
        }
        return true;
    }
};
template <class T> T decimal(const std::string& s) {
    T value = 0;
    const auto end = s.data() + s.size();
    const auto parsed = std::from_chars(s.data(), end, value);
    return parsed.ec == std::errc() && parsed.ptr == end ? value : 0;
}
enum class ReadResult { None, Message, Invalid, Disconnected };
ReadResult readCommand(Command& cmd) {
    auto& buffer = session.input;
    size_t newline = buffer.find('\n');
    if (newline == std::string::npos) {
        DWORD available = 0;
        if (!PeekNamedPipe(session.pipe, nullptr, 0, nullptr, &available, nullptr)) return ReadResult::Disconnected;
        if (!available) return ReadResult::None;
        char chunk[4096];
        DWORD read = 0;
        if (!ReadFile(session.pipe, chunk, (std::min)(available, (DWORD)sizeof(chunk)), &read, nullptr) || !read)
            return ReadResult::Disconnected;
        buffer.append(chunk, read);
        newline = buffer.find('\n');
        if (newline == std::string::npos) return buffer.size() >= frameLimit ? ReadResult::Invalid : ReadResult::None;
    }
    if (newline >= frameLimit) return ReadResult::Invalid;
    const auto line = buffer.substr(0, newline);
    buffer.erase(0, newline + 1);
    if (line.find('\0') != std::string::npos || !json::Parse(line.c_str(), &cmd) || cmd.op.empty())
        return ReadResult::Invalid;
    return ReadResult::Message;
}
bool acceptParent() {
    const auto deadline = GetTickCount64() + 12000;
    while (GetTickCount64() < deadline) {
        Command cmd;
        const auto result = readCommand(cmd);
        if (result == ReadResult::None) { Sleep(10); continue; }
        if (result == ReadResult::Disconnected) return false;
        if (result == ReadResult::Message && (cmd.op == "release" || cmd.op == "close")) {
            event(cmd.op == "release" ? "released" : "closed"); return false;
        }
        if (result == ReadResult::Message && cmd.op == "attach") {
            const auto parent = reinterpret_cast<HWND>(decimal<UINT_PTR>(cmd.parent));
            const DWORD pid = decimal<DWORD>(cmd.parentPid);
            if (parent && IsWindow(parent) && pid && pid != GetCurrentProcessId() && owner(parent) == pid
                && GetNamedPipeServerProcessId(session.pipe, &session.hostPid) && session.hostPid == pid) {
                session.parent = parent;
                return true;
            }
        }
        failure("The DeskGrid surface does not belong to the connected host.");
        return false;
    }
    failure("DeskGrid did not attach its PDF surface in time.");
    return false;
}
bool reserveProfile(const std::string& base) {
    for (int slot = 0; slot < 64; ++slot) {
        const auto path = base + "\\slot-" + std::to_string(slot);
        if (!dir::Exists(path.c_str()) && !dir::CreateAll(path.c_str())) return false;
        const auto lock = path + "\\session.lock";
        session.profileLock = CreateFileW(ToWStrTemp(lock.c_str()), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                          FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (session.profileLock != INVALID_HANDLE_VALUE) {
            session.profileSlot = ToWStrTemp(path.c_str());
            session.profileGroup = ToWStrTemp(base.c_str());
            SetAppDataDir(path.c_str());
            return true;
        }
        if (GetLastError() != ERROR_SHARING_VIOLATION) return false;
    }
    return false;
}
bool startupStillWanted() {
    Command cmd;
    const auto status = readCommand(cmd);
    if (status == ReadResult::None) return true;
    if (status == ReadResult::Message && (cmd.op == "release" || cmd.op == "close"))
        event(cmd.op == "release" ? "released" : "closed");
    else if (status != ReadResult::Disconnected) failure("Unexpected command before the PDF reader was ready.");
    return false;
}
void layout() {
    RECT rc{};
    if (session.window && GetClientRect(session.parent, &rc) && rc.right > 0 && rc.bottom > 0)
        SetWindowPos(session.window->hwndFrame, nullptr, 0, 0, rc.right, rc.bottom, SWP_NOACTIVATE | SWP_NOZORDER);
}
bool dirty() {
    if (!session.window) return false;
    for (auto* tab : session.window->Tabs()) {
        if (tab->GetEngine() && EngineHasUnsavedAnnotations(tab->GetEngine())) return true;
    }
    return false;
}
void sendState(const char* name) {
    auto* win = session.window;
    auto* dm = win ? win->AsFixed() : nullptr;
    if (!dm) { event(name); return; }
    const auto scroll = dm->GetScrollState();
    const auto* tab = win->CurrentTab();
    const auto* selection = tab ? tab->selectionOnPage : nullptr;
    const auto page = dm->CurrentPageNo();
    const auto bounds = dm->CvtToScreen(page, dm->GetEngine()->PageMediabox(page));
    std::string fields = ",\"pageBounds\":[" + std::to_string(bounds.x) + "," + std::to_string(bounds.y) +
        "," + std::to_string(bounds.dx) + "," + std::to_string(bounds.dy) + "],\"textSelected\":" +
        (PinloomHasText(win) ? "true" : "false") + ",\"selectionCount\":" + std::to_string(selection ? selection->Size() : 0);
    if (selection && selection->Size()) {
        auto first = selection->at(0);
        const auto r = first.rect;
        fields += ",\"selectionPage\":" + std::to_string(first.pageNo) + ",\"rect\":[" +
            std::to_string(r.x) + "," + std::to_string(r.y) + "," + std::to_string(r.x+r.dx) + "," +
            std::to_string(r.y+r.dy) + "]";
    }
    transmit("{\"event\":\"" + std::string(name) + "\",\"page\":" + std::to_string(dm->CurrentPageNo()) +
             ",\"pages\":" + std::to_string(dm->PageCount()) + ",\"zoom\":" + std::to_string(dm->GetZoomVirtual()) +
             ",\"scrollPage\":" + std::to_string(scroll.page) + ",\"x\":" + std::to_string(scroll.x) +
             ",\"y\":" + std::to_string(scroll.y) + ",\"dirty\":" + (dirty() ? "true" : "false") +
             ",\"draft\":" + (PinloomCaptureIsActive(win) ? "true" : "false") + fields + "}");
}
BOOL CALLBACK collectDialogs(HWND hwnd, LPARAM) {
    if (owner(hwnd) == GetCurrentProcessId() && IsWindowVisible(hwnd) && session.window
        && GetAncestor(hwnd, GA_ROOTOWNER) != hwnd && hwnd != session.window->hwndFrame)
        session.dialogs.push_back(hwnd);
    return TRUE;
}
void restoreDialogs() {
    for (auto it = session.dialogs.rbegin(); it != session.dialogs.rend(); ++it)
        if (IsWindow(*it) && owner(*it) == GetCurrentProcessId()) ShowWindow(*it, SW_SHOWNA);
    session.dialogs.clear();
}
void release();
bool hasVisibleCanvas() {
    RECT rc{};
    const HWND canvas = session.window->hwndCanvas;
    return IsWindowVisible(canvas) && GetClientRect(canvas, &rc) && rc.right > 0 && rc.bottom > 0;
}
void navigateToInitialPosition(MainWindow* win) {
    auto* dm = win->AsFixed();
    if (session.initial.zoom > 0) dm->SetZoomVirtual(session.initial.zoom, nullptr);
    const auto* selection = win->CurrentTab()->selectionOnPage;
    if (selection && selection->Size()) {
        const auto& first = selection->at(0);
        dm->ScrollTo(first.pageNo, first.rect, 0);
    } else {
        dm->GoToPage(session.initial.page, false);
    }
    ScheduleRepaint(win, 0);
}
void suspend() {
    auto* win = session.window;
    if (session.phase == Phase::Active) {
        session.phase = Phase::Suspended;
        if (!session.positionPending) {
            if (auto* dm = win->AsFixed()) {
                session.scroll = dm->GetScrollState();
                session.zoom = dm->GetZoomVirtual();
            }
            session.focus = GetFocus();
            EnumThreadWindows(GetCurrentThreadId(), collectDialogs, 0);
            for (auto hwnd : session.dialogs) ShowWindow(hwnd, SW_HIDE);
            session.positionPending = true;
        }
        ShowWindow(win->hwndFrame, SW_HIDE);
    }
    sendState("suspended");
}
void activate() {
    auto* win = session.window;
    const bool resume = session.phase == Phase::Suspended;
    if (resume && !session.initial.page && !session.locator.empty()) {
        std::string current, library, profile, error;
        if (!ResolvePinloomDeskGridPdf(session.target, session.locator, current, library, profile, error)
            || current != session.position) {
            failure(error.empty() ? "The PDF anchor changed while this node was suspended. Reopen it." : error);
            release();
            return;
        }
    }
    session.phase = Phase::Active;
    layout();
    ShowWindow(win->hwndFrame, SW_SHOWNA);
    if (session.positionPending) {
        // DeskGrid's hidden stack page can be smaller than the reader toolbar until ready.
        if (!hasVisibleCanvas()) return;
        if (session.initial.page) {
            navigateToInitialPosition(win);
            session.initial = {};
        } else if (auto* dm = win->AsFixed(); dm && session.scroll.page > 0) {
            if (dm->GetZoomVirtual() != session.zoom) dm->SetZoomVirtual(session.zoom, nullptr);
            if (!(dm->GetScrollState() == session.scroll)) dm->SetScrollState(session.scroll);
            // The first partly visible page in ScrollState can precede the displayed page.
            const int page = dm->CurrentPageNo();
            if (dm->ValidPageNo(page) && win->currPageNo != page) dm->cb->PageNoChanged(dm, page);
        }
        session.positionPending = false;
        restoreDialogs();
    }
    if (IsWindowEnabled(win->hwndFrame)) {
        if (IsWindow(session.focus) && IsChild(win->hwndFrame, session.focus)) SetFocus(session.focus);
        else SetFocus(win->hwndCanvas);
    } else {
        const auto popup = GetLastActivePopup(win->hwndFrame);
        if (popup && owner(popup) == GetCurrentProcessId()) SetActiveWindow(popup);
    }
    sendState("activated");
}
void closeReader() {
    if (session.closing || !session.window) return;
    auto* win = session.window;
    if (!IsWindowEnabled(win->hwndFrame) || PinloomCaptureIsActive(win)) {
        transmit("{\"event\":\"closeCanceled\",\"message\":\"Finish or cancel the open PDF dialog or capture first.\"}");
        return;
    }
    if (session.phase == Phase::Suspended) activate();
    if (session.phase != Phase::Active) return;
    session.closing = true;
    if (CanCloseWindow(win)) CloseWindow(win, true, false);
    session.closing = false;
    if (session.window && session.phase != Phase::Released) event("closeCanceled");
}
void release() {
    auto* win = session.window;
    if (!win || session.phase == Phase::Released || session.phase == Phase::Closed) return;
    session.phase = Phase::Released;
    KillTimer(nullptr, session.timer);
    const HWND frame = win->hwndFrame;
    const bool keep = session.closing || !IsWindowEnabled(frame) || PinloomCaptureIsActive(win) || dirty();
    ShowWindow(frame, SW_HIDE);
    SetParent(frame, nullptr);
    SetWindowLongPtrW(frame, GWL_STYLE, session.originalStyle);
    SetWindowPos(frame, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
    session.parent = nullptr;
    event("released");
    if (keep) {
        ShowWindow(frame, SW_SHOWNORMAL);
        restoreDialogs();
        if (IsWindowEnabled(frame)) SetFocus(win->hwndCanvas);
    } else {
        PostMessageW(frame, WM_CLOSE, 0, 0);
    }
}
LRESULT CALLBACK frameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (msg == WM_CLOSE && (session.phase == Phase::Active || session.phase == Phase::Suspended)) {
        closeReader();
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        if (session.phase != Phase::Released) event("closed");
        session.phase = Phase::Closed;
        session.window = nullptr;
        if (session.timer) KillTimer(nullptr, session.timer);
        RemoveWindowSubclass(hwnd, frameProc, id);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}
void CALLBACK pump(HWND, UINT, UINT_PTR, DWORD) {
    if (session.phase == Phase::Active && session.positionPending && hasVisibleCanvas()) activate();
    for (int i = 0; i < 32 && (session.phase == Phase::Active || session.phase == Phase::Suspended); ++i) {
        Command cmd;
        const auto result = readCommand(cmd);
        if (result == ReadResult::None) return;
        if (result == ReadResult::Invalid) failure("Invalid DeskGrid PDF session frame.");
        if (result != ReadResult::Message) { release(); return; }
        if (cmd.op == "activate") activate();
        else if (cmd.op == "suspend") suspend();
        else if (cmd.op == "layout") { if (session.phase == Phase::Active) layout(); }
        else if (cmd.op == "state") sendState("state");
        else if (cmd.op == "close") closeReader();
        else if (cmd.op == "release") release();
        else { failure("Unknown DeskGrid PDF session operation."); release(); }
    }
}
}

const std::string& PinloomDeskGridLibrary() { return session.library; }
bool PinloomDeskGridOpening() { return session.phase == Phase::Waiting && !session.library.empty(); }

DeskGridStartup ConfigurePinloomDeskGrid() {
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    struct FreeArgs { wchar_t** ptr; ~FreeArgs() { LocalFree(ptr); } } args{argv};
    if (!argv || argc < 2 || wcscmp(argv[1], L"--deskgrid-session") != 0) return DeskGridStartup::Ordinary;
    if (argc < 3) return DeskGridStartup::Failed;
    const std::wstring endpoint(argv[2]);
    if (endpoint.empty() || endpoint.size() > 220 || endpoint.find_first_of(L"/\\") != std::wstring::npos)
        return DeskGridStartup::Failed;
    const auto pipePath = L"\\\\.\\pipe\\" + endpoint;
    session.pipe = CreateFileW(pipePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                               SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (session.pipe == INVALID_HANDLE_VALUE) return DeskGridStartup::Failed;
    if (!transmit("{\"event\":\"hello\",\"contract\":\"deskgrid.pinloom/v1\",\"pid\":\"" +
                  std::to_string(GetCurrentProcessId()) + "\"}")) return DeskGridStartup::Failed;
    if ((argc != 4 && argc != 6) || (argc == 6 && (wcscmp(argv[4], L"--deskgrid-locator") || !*argv[5]))) {
        failure("Expected a PDF target and optional --deskgrid-locator JSON.");
        return DeskGridStartup::Failed;
    }
    if (!acceptParent()) return DeskGridStartup::Failed;
    session.target = ToUtf8Temp(argv[3]);
    std::string profile, error;
    if (argc == 6) session.locator = ToUtf8Temp(argv[5]);
    if (!ResolvePinloomDeskGridPdf(session.target, session.locator, session.position,
                                  session.library, profile, error)) {
        failure(error);
        return DeskGridStartup::Failed;
    }
    if (!reserveProfile(profile)) {
        failure("Cannot reserve a private PDF reader profile for this node.");
        return DeskGridStartup::Failed;
    }
    return DeskGridStartup::Prepared;
}

bool OpenPinloomDeskGridDocument() {
    if (!startupStillWanted()) return false;
    if (!IsWindow(session.parent) || owner(session.parent) != session.hostPid) {
        failure("DeskGrid closed or replaced its PDF surface before the reader was ready.");
        return false;
    }
    auto* win = CreateMainWindow();
    if (!win) { failure("Could not create the PDF reader window."); return false; }
    session.window = win;
    HWND frame = win->hwndFrame;
    session.originalStyle = GetWindowLongPtrW(frame, GWL_STYLE);
    SetWindowLongPtrW(frame, GWL_STYLE, (session.originalStyle & ~(WS_OVERLAPPEDWINDOW | WS_POPUP)) | WS_CHILD);
    SetParent(frame, session.parent);
    if (GetParent(frame) != session.parent || !(GetWindowLongPtrW(frame, GWL_STYLE) & WS_CHILD)) {
        failure("Windows could not attach this PDF reader to DeskGrid.");
        return false;
    }
    SetWindowPos(frame, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    layout();
    LoadArgs args(session.target.c_str(), win);
    args.forceReuse = true;
    args.showWin = false;
    args.noPlaceWindow = true;
    args.noSavePrefs = true;
    if (LoadDocument(&args) != win || !win->AsFixed()) {
        failure("The PDF could not be opened. Check whether it is damaged or requires a password.");
        return false;
    }
    if (!PreparePinloomDeskGridPosition(win, session.position, session.initial)) {
        failure("The saved PDF page or selection no longer matches this document. Reopen the PDF or recapture the anchor.");
        return false;
    }
    if (!startupStillWanted()) return false;
    session.phase = Phase::Suspended;
    ShowWindow(frame, SW_HIDE);
    session.timer = SetTimer(nullptr, 0, 35, pump);
    if (!session.timer || !SetWindowSubclass(frame, frameProc, 1, 0)) {
        failure("Could not monitor the PDF session.");
        return false;
    }
    return transmit("{\"event\":\"ready\",\"hwnd\":\"" + std::to_string(reinterpret_cast<UINT_PTR>(frame)) + "\"}");
}

void FinishPinloomDeskGrid() {
    if (session.timer) KillTimer(nullptr, session.timer);
    if (session.pipe != INVALID_HANDLE_VALUE) CloseHandle(session.pipe);
    if (session.profileLock != INVALID_HANDLE_VALUE) {
        CloseHandle(session.profileLock);
        // RemoveDirectory only removes an empty directory. Recoverable captures keep their profile.
        RemoveDirectoryW((session.profileSlot + L"\\PinloomPendingCaptures").c_str());
        RemoveDirectoryW(session.profileSlot.c_str());
        RemoveDirectoryW(session.profileGroup.c_str());
    }
}
