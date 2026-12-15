// NUI, vimp.asi's end (see nui.h). One thread of our own owns the pipes and the helper program; the
// game's script thread only queues frames and takes callbacks, under one lock.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "nui.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

#include "main.h"  // blockGameInput

// Every pad button, both sticks and the triggers. ViceHook builds older than this flag ignore it (the
// d-pad, A, B, Y and the shoulders are still held by the flags they know).
#ifndef VH_BLOCK_PAD_ALL
#define VH_BLOCK_PAD_ALL 16
#endif

namespace nui {

constexpr uint32_t kVersion = 1;  // proto.rs VERSION

namespace frames {
namespace {
// D_* of proto.rs
enum : uint8_t { HELLO = 1, WINDOW = 2, FILE_ = 3, PAGE = 4, DROP = 5, MESSAGE = 6, FOCUS = 7, REPLY = 8, QUIT = 9, FOCUS_RES = 10 };

struct W {
    std::string b;
    explicit W(uint8_t ty) : b(4, '\0') { b.push_back(static_cast<char>(ty)); }
    W& u8(uint8_t v) {
        b.push_back(static_cast<char>(v));
        return *this;
    }
    W& u32(uint32_t v) {
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
        return *this;
    }
    W& u64(uint64_t v) {
        for (int i = 0; i < 8; ++i) b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
        return *this;
    }
    W& str(const std::string& s) {
        u32(static_cast<uint32_t>(s.size()));
        b += s;
        return *this;
    }
    std::string done() {
        uint32_t n = static_cast<uint32_t>(b.size() - 4);
        for (int i = 0; i < 4; ++i) b[i] = static_cast<char>((n >> (8 * i)) & 0xFF);
        return std::move(b);
    }
};
}  // namespace

std::string hello(uint32_t version, uint64_t hwnd, uint32_t pid) { return W(HELLO).u32(version).u64(hwnd).u32(pid).done(); }
std::string window(uint64_t hwnd) { return W(WINDOW).u64(hwnd).done(); }
std::string file(const std::string& res, const std::string& path, const std::string& data) { return W(FILE_).str(res).str(path).str(data).done(); }
std::string page(const std::string& res, const std::string& path) { return W(PAGE).str(res).str(path).done(); }
std::string drop(const std::string& res) { return W(DROP).str(res).done(); }
std::string message(const std::string& res, const std::string& json) { return W(MESSAGE).str(res).str(json).done(); }
std::string focus(bool f, bool cursor) { return W(FOCUS).u8(f ? 1 : 0).u8(cursor ? 1 : 0).done(); }
std::string reply(uint32_t id, bool ok, const std::string& body) { return W(REPLY).u32(id).u8(ok ? 1 : 0).str(body).done(); }
std::string quit() { return W(QUIT).done(); }
std::string focusRes(const std::string& res) { return W(FOCUS_RES).str(res).done(); }
}  // namespace frames

namespace {

// U_* of proto.rs
enum : uint8_t { U_READY = 1, U_CALLBACK = 2, U_LOG = 3, U_WINDOW = 4 };
constexpr size_t kMaxFrame = 64u << 20;
constexpr size_t kMaxQueued = 2000;  // messages kept while the helper is not there

struct Page {
    std::string path;
    std::map<std::string, std::string> files;
};

void (*g_log)(const char*) = nullptr;
std::string g_dataDir;
std::wstring g_exe;
bool g_off = false;

std::mutex g_m;
std::map<std::string, Page> g_pages;
std::map<std::string, std::pair<bool, bool>> g_focusBy;  // resource -> (focus, cursor)
std::set<std::string> g_keepBy;
std::pair<bool, bool> g_focusSent{false, false};
std::string g_focusRes, g_focusResSent;  // the resource that gave the focus last
std::deque<std::string> g_out;
bool g_connected = false;
std::vector<Callback> g_in;
std::vector<std::string> g_logs;  // the helper's lines and ours from the pipe thread, for the game thread

HANDLE g_wake = nullptr;
std::atomic<DWORD> g_helperPid{0};
std::atomic<uint64_t> g_helperHwnd{0};  // the page window (U_WINDOW)
std::atomic<bool> g_focused{false}, g_keep{false}, g_cursor{false};
bool g_threadUp = false;

void logNow(const std::string& s) {
    if (g_log) g_log(s.c_str());
}
// From the pipe thread: the game thread writes it out (frame()).
void logLater(const std::string& s) {
    std::lock_guard<std::mutex> l(g_m);
    if (g_logs.size() < 200) g_logs.push_back(s);
}

std::string setting(const char* key, const char* def) {
    char buf[1024];
    std::string env = "VIMP_";
    for (const char* c = key; *c; ++c) env += static_cast<char>(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
    DWORD got = GetEnvironmentVariableA(env.c_str(), buf, sizeof buf);
    if (got > 0 && got < sizeof buf) return buf;
    GetPrivateProfileStringA("vimp", key, def, buf, sizeof buf, (g_dataDir + "vimp.ini").c_str());
    return buf;
}

std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

// The game's window: the largest visible top-level window of this process.
struct Find {
    DWORD pid;
    HWND best;
    long area;
};
BOOL CALLBACK findWindow(HWND h, LPARAM p) {
    auto* f = reinterpret_cast<Find*>(p);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != f->pid || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT r;
    if (!GetClientRect(h, &r)) return TRUE;
    long a = (r.right - r.left) * (r.bottom - r.top);
    if (a > f->area) {
        f->area = a;
        f->best = h;
    }
    return TRUE;
}
HWND gameWindow() {
    Find f{GetCurrentProcessId(), nullptr, 0};
    EnumWindows(findWindow, reinterpret_cast<LPARAM>(&f));
    return f.best;
}

// Queues a frame for the helper (under g_m).
void push(std::string f) {
    g_out.push_back(std::move(f));
    if (g_wake) SetEvent(g_wake);
}

void pushPage(const std::string& res, const Page& p) {
    for (auto& [path, data] : p.files) push(frames::file(res, path, data));
    push(frames::page(res, p.path));
}

std::pair<bool, bool> focusNow() {
    std::pair<bool, bool> f{false, false};
    for (auto& [res, v] : g_focusBy) {
        f.first |= v.first;
        f.second |= v.first && v.second;
    }
    return f;
}

// After a focus change (under g_m): tell the helper, if it changed.
void focusChanged() {
    auto f = focusNow();
    bool keep = false;
    for (auto& r : g_keepBy)
        if (g_focusBy.count(r) && g_focusBy[r].first) keep = true;
    g_focused = f.first;
    g_cursor = f.second;
    g_keep = keep;
    // The page in front: the resource that gave the focus last, while it still has it; else any that has.
    if (!g_focusBy.count(g_focusRes) || !g_focusBy[g_focusRes].first) {
        g_focusRes.clear();
        for (auto& [res, v] : g_focusBy)
            if (v.first) g_focusRes = res;
    }
    if (g_connected && f.first && !g_focusRes.empty() && g_focusRes != g_focusResSent) {
        g_focusResSent = g_focusRes;
        push(frames::focusRes(g_focusRes));
    }
    if (f == g_focusSent) return;
    g_focusSent = f;
    if (g_connected) push(frames::focus(f.first, f.second));
}

// ---- the pipe thread ------------------------------------------------------------------------------

struct Ov {
    OVERLAPPED o{};
    Ov() { o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); }
    ~Ov() { CloseHandle(o.hEvent); }
    void reset() {
        HANDLE e = o.hEvent;
        o = OVERLAPPED{};
        o.hEvent = e;
        ResetEvent(e);
    }
};

// Waits for an overlapped call: true when it completed. Gives up when `proc` ends or after `ms`.
bool finish(HANDLE h, Ov& ov, BOOL started, HANDLE proc, DWORD ms, DWORD* n = nullptr) {
    DWORD got = 0;
    if (!started) {
        DWORD e = GetLastError();
        if (e == ERROR_PIPE_CONNECTED) return true;  // ConnectNamedPipe: it was quicker than us
        if (e != ERROR_IO_PENDING) return false;
        HANDLE w[2] = {ov.o.hEvent, proc};
        DWORD r = WaitForMultipleObjects(proc ? 2 : 1, w, FALSE, ms);
        if (r != WAIT_OBJECT_0) {
            CancelIoEx(h, &ov.o);
            GetOverlappedResult(h, &ov.o, &got, TRUE);
            return false;
        }
    }
    if (!GetOverlappedResult(h, &ov.o, &got, FALSE)) return false;
    if (n) *n = got;
    return true;
}

bool writeAll(HANDLE h, const std::string& s, HANDLE proc) {
    size_t at = 0;
    Ov ov;
    while (at < s.size()) {
        ov.reset();
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(s.size() - at, 1u << 20)), n = 0;
        BOOL ok = WriteFile(h, s.data() + at, chunk, nullptr, &ov.o);
        if (!finish(h, ov, ok, proc, 30000, &n) || n == 0) return false;
        at += n;
    }
    return true;
}

uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }

bool takeStr(const uint8_t*& p, size_t& n, std::string& out) {
    if (n < 4) return false;
    size_t len = rd32(p);
    if (n < 4 + len) return false;
    out.assign(reinterpret_cast<const char*>(p + 4), len);
    p += 4 + len;
    n -= 4 + len;
    return true;
}

// One frame from the helper (its type and fields).
void onFrame(const uint8_t* p, size_t n, bool& ready) {
    if (!n) return;
    uint8_t ty = *p++;
    --n;
    if (ty == U_READY) {
        ready = true;
        logLater("nui: page window ready");
    } else if (ty == U_CALLBACK && n >= 4) {
        Callback c;
        c.id = rd32(p);
        p += 4;
        n -= 4;
        if (takeStr(p, n, c.res) && takeStr(p, n, c.name) && takeStr(p, n, c.body) && n == 0) {
            std::lock_guard<std::mutex> l(g_m);
            g_in.push_back(std::move(c));
        }
    } else if (ty == U_LOG) {
        std::string line;
        if (takeStr(p, n, line)) logLater(line);
    } else if (ty == U_WINDOW && n == 8) {
        uint64_t h = 0;
        for (int i = 0; i < 8; ++i) h |= static_cast<uint64_t>(p[i]) << (8 * i);
        g_helperHwnd = h;
    }
}

std::wstring quoted(const std::wstring& s) { return L"\"" + s + L"\""; }

// One run of the helper: start it, connect, feed it until it or the pages end. True if it got going.
bool session(int run) {
    std::string name = "vimp-nui-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(run);
    std::string base = "\\\\.\\pipe\\" + name;
    DWORD mode = PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
    HANDLE down = CreateNamedPipeA((base + "-down").c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                   mode, 1, 1 << 16, 1 << 16, 0, nullptr);
    HANDLE up = CreateNamedPipeA((base + "-up").c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE, mode,
                                 1, 1 << 16, 1 << 16, 0, nullptr);
    if (down == INVALID_HANDLE_VALUE || up == INVALID_HANDLE_VALUE) {
        logLater("nui: cannot make the pipes (" + std::to_string(GetLastError()) + ")");
        if (down != INVALID_HANDLE_VALUE) CloseHandle(down);
        if (up != INVALID_HANDLE_VALUE) CloseHandle(up);
        return false;
    }
    std::wstring cmd = quoted(g_exe) + L" nui --pipe " + wide(name);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(g_exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        logLater("nui: cannot start the page window (" + std::to_string(GetLastError()) + "): check nui_exe");
        CloseHandle(down);
        CloseHandle(up);
        return false;
    }
    CloseHandle(pi.hThread);
    HANDLE proc = pi.hProcess;
    logLater("nui: page window started (pid " + std::to_string(pi.dwProcessId) + ")");

    bool got = false;
    {
        Ov a, b;
        bool ok = finish(down, a, ConnectNamedPipe(down, &a.o), proc, 20000) && finish(up, b, ConnectNamedPipe(up, &b.o), proc, 20000);
        if (!ok) logLater("nui: the page window did not connect");
        else {
            g_helperPid = pi.dwProcessId;
            // nui_window=none: no game window (scripts_test): the page window is an ordinary one.
            HWND game = setting("nui_window", "") == "none" ? nullptr : gameWindow();
            {
                // HELLO, every page, the focus, then what was sent while it was not there.
                std::lock_guard<std::mutex> l(g_m);
                std::deque<std::string> waiting;
                waiting.swap(g_out);
                push(frames::hello(kVersion, reinterpret_cast<uint64_t>(game), GetCurrentProcessId()));
                for (auto& [res, p] : g_pages) pushPage(res, p);
                g_focusSent = focusNow();
                g_focusResSent = g_focusRes;
                if (!g_focusRes.empty()) push(frames::focusRes(g_focusRes));
                push(frames::focus(g_focusSent.first, g_focusSent.second));
                for (auto& f : waiting)
                    if (f.size() > 4 && f[4] == 6) push(std::move(f));  // MESSAGE
                g_connected = true;
            }
            uint64_t lastLook = GetTickCount64();
            Ov rd;
            std::vector<uint8_t> buf(64 * 1024), acc;
            bool reading = false, alive = true;
            while (alive) {
                if (!reading) {
                    rd.reset();
                    BOOL r = ReadFile(up, buf.data(), static_cast<DWORD>(buf.size()), nullptr, &rd.o);
                    if (!r && GetLastError() != ERROR_IO_PENDING) break;
                    reading = true;
                }
                HANDLE w[3] = {rd.o.hEvent, g_wake, proc};
                DWORD r = WaitForMultipleObjects(3, w, FALSE, 1000);
                if (r == WAIT_OBJECT_0) {
                    DWORD n = 0;
                    reading = false;
                    if (!GetOverlappedResult(up, &rd.o, &n, FALSE) || n == 0) break;
                    acc.insert(acc.end(), buf.begin(), buf.begin() + n);
                    size_t at = 0;
                    while (acc.size() - at >= 4) {
                        size_t len = rd32(acc.data() + at);
                        if (len == 0 || len > kMaxFrame) {
                            alive = false;
                            break;
                        }
                        if (acc.size() - at < 4 + len) break;
                        onFrame(acc.data() + at + 4, len, got);
                        at += 4 + len;
                    }
                    acc.erase(acc.begin(), acc.begin() + at);
                } else if (r == WAIT_OBJECT_0 + 2) {
                    break;  // it ended
                }
                // Our frames (on a wake, or any turn: a wake may have come while we were writing).
                for (;;) {
                    std::string f;
                    bool none;
                    {
                        std::lock_guard<std::mutex> l(g_m);
                        none = g_pages.empty();
                        if (!g_out.empty()) {
                            f = std::move(g_out.front());
                            g_out.pop_front();
                        }
                    }
                    if (f.empty()) {
                        if (none) {
                            writeAll(down, frames::quit(), proc);
                            alive = false;
                        }
                        break;
                    }
                    if (!writeAll(down, f, proc)) {
                        alive = false;
                        break;
                    }
                }
                // The game's window may be made again (a resolution change): say so.
                if (alive && game && GetTickCount64() - lastLook > 2000) {
                    lastLook = GetTickCount64();
                    HWND now = gameWindow();
                    if (now && now != game) {
                        game = now;
                        std::lock_guard<std::mutex> l(g_m);
                        push(frames::window(reinterpret_cast<uint64_t>(game)));
                    }
                }
            }
            if (reading) {
                CancelIoEx(up, &rd.o);
                DWORD n;
                GetOverlappedResult(up, &rd.o, &n, TRUE);
            }
        }
    }
    {
        std::lock_guard<std::mutex> l(g_m);
        g_connected = false;
        g_out.clear();
        g_focusSent = {false, false};
        g_focusResSent.clear();
    }
    g_helperPid = 0;
    g_helperHwnd = 0;
    CloseHandle(down);
    CloseHandle(up);
    // It ends on QUIT or with its pipes; one we started that hangs is stopped.
    if (WaitForSingleObject(proc, 3000) == WAIT_TIMEOUT) TerminateProcess(proc, 1);
    DWORD code = 0;
    GetExitCodeProcess(proc, &code);
    CloseHandle(proc);
    logLater("nui: page window ended (" + std::to_string(code) + ")");
    return got;
}

void pipeThread() {
    int n = 0, fails = 0;
    for (;;) {
        bool want;
        {
            std::lock_guard<std::mutex> l(g_m);
            want = !g_pages.empty();
        }
        if (!want) fails = 0;  // the next pages get new tries
        if (!want || fails >= 3) {
            WaitForSingleObject(g_wake, 1000);
            continue;
        }
        uint64_t t0 = GetTickCount64();
        bool ok = session(++n);
        // A run that never got going, or died at once, counts; three in a row and we stop trying until
        // every page is gone (the next server).
        if (!ok || GetTickCount64() - t0 < 5000) {
            if (++fails >= 3) logLater("nui: the page window keeps failing; resources' pages are off until the next server");
            else Sleep(1000);
        } else {
            fails = 0;
        }
    }
}

void startThread() {
    if (g_threadUp) return;
    g_threadUp = true;
    std::thread(pipeThread).detach();
}

}  // namespace

void init(void (*log)(const char*), const std::string& dataDir) {
    g_log = log;
    g_dataDir = dataDir;
    if (!g_wake) g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_off = setting("nui", "1") == "0";
    std::string exe = setting("nui_exe", "");
    g_exe = wide(exe);
    if (g_off) logNow("nui: off (nui=0)");
    else if (exe.empty()) logNow("nui: no nui_exe (vimp play sets it): resources' pages are off");
    else if (GetFileAttributesW(g_exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        logNow(("nui: " + exe + " is not there: resources' pages are off").c_str());
        g_exe.clear();
    }
}

bool enabled() { return !g_off && !g_exe.empty(); }

void addPage(const std::string& res, const std::string& page, const std::map<std::string, std::string>& files) {
    if (!enabled()) return;
    Page p;
    p.path = page;
    for (auto& [path, data] : files) {
        size_t n = path.size();
        if (n >= 4 && _stricmp(path.c_str() + n - 4, ".lua") == 0) continue;  // the scripts are not the page's
        p.files[path] = data;
    }
    {
        std::lock_guard<std::mutex> l(g_m);
        if (g_connected) pushPage(res, p);
        g_pages[res] = std::move(p);
        if (g_wake) SetEvent(g_wake);
    }
    logNow(("nui: " + res + ": page " + page).c_str());
    startThread();
}

void dropPage(const std::string& res) {
    std::lock_guard<std::mutex> l(g_m);
    g_focusBy.erase(res);
    g_keepBy.erase(res);
    focusChanged();
    if (!g_pages.erase(res)) return;
    if (g_connected) push(frames::drop(res));
    if (g_wake) SetEvent(g_wake);
}

void dropAll() {
    std::lock_guard<std::mutex> l(g_m);
    g_focusBy.clear();
    g_keepBy.clear();
    focusChanged();
    if (g_connected)
        for (auto& [res, p] : g_pages) push(frames::drop(res));
    g_pages.clear();
    if (g_wake) SetEvent(g_wake);
}

void send(const std::string& res, const std::string& json) {
    std::lock_guard<std::mutex> l(g_m);
    if (!g_pages.count(res)) return;
    if (!g_connected) {
        // Kept for the page window that is starting; the oldest go first past the cap.
        if (g_out.size() >= kMaxQueued) g_out.pop_front();
        g_out.push_back(frames::message(res, json));
        return;
    }
    push(frames::message(res, json));
}

void setFocus(const std::string& res, bool focus, bool cursor) {
    std::lock_guard<std::mutex> l(g_m);
    if (focus || cursor) g_focusBy[res] = {focus, cursor};
    else g_focusBy.erase(res);
    if (focus) g_focusRes = res;
    focusChanged();
}

void setKeepInput(const std::string& res, bool keep) {
    std::lock_guard<std::mutex> l(g_m);
    if (keep) g_keepBy.insert(res);
    else g_keepBy.erase(res);
    focusChanged();
}

void requestGameClose() {
    if (HWND game = gameWindow()) PostMessageW(game, WM_CLOSE, 0, 0);
}

bool focused() { return g_focused; }

bool selftestPageInFront() {
    HWND page = reinterpret_cast<HWND>(g_helperHwnd.load());
    return focused() && page && IsWindowVisible(page) && GetForegroundWindow() == page;
}

void requestSelftestForeground() {
    if (HWND game = gameWindow()) {
        if (IsIconic(game)) ShowWindowAsync(game, SW_RESTORE);
        SetForegroundWindow(game);
    }
}

// Match the NUI pad host's virtual key, scan code and input tag. Always
// release after a successful down, even when focus has returned to the game.
bool sendSelftestEscape(bool down) {
    if (down && !selftestPageInFront()) return false;
    INPUT key{};
    key.type = INPUT_KEYBOARD;
    key.ki.wVk = VK_ESCAPE;
    key.ki.wScan = static_cast<WORD>(MapVirtualKeyW(VK_ESCAPE, MAPVK_VK_TO_VSC));
    key.ki.dwExtraInfo = 0x56494D50;
    key.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    return SendInput(1, &key, sizeof(INPUT)) == 1;
}
bool keepingInput() { return g_keep; }

std::vector<Callback> takeCallbacks() {
    std::lock_guard<std::mutex> l(g_m);
    std::vector<Callback> v;
    v.swap(g_in);
    return v;
}

void reply(uint32_t id, bool ok, const std::string& body) {
    std::lock_guard<std::mutex> l(g_m);
    if (g_connected) push(frames::reply(id, ok, body));
}

namespace {
std::string hex(const void* p) {
    char b[32];
    snprintf(b, sizeof b, "%p", p);
    return b;
}

std::string rectText(const RECT& r) {
    return std::to_string(r.left) + "," + std::to_string(r.top) + " " + std::to_string(r.right - r.left) + "x" +
           std::to_string(r.bottom - r.top);
}

// The cursor's clip, if it is held in less than the whole desktop.
bool clipped(RECT* out) {
    RECT r{}, d{GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), 0, 0};
    d.right = d.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    d.bottom = d.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (!GetClipCursor(&r)) return false;
    if (out) *out = r;
    return r.left > d.left || r.top > d.top || r.right < d.right || r.bottom < d.bottom;
}

std::string windowText(HWND h, HWND page) {
    if (!h) return "no window";
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    char cls[64] = {};
    GetClassNameA(h, cls, sizeof cls);
    std::string who = h == page ? "the page window" : pid == GetCurrentProcessId() ? "the game's" : "process " + std::to_string(pid);
    return hex(h) + " " + cls + " (" + who + ")";
}

// What the game's side sees, for the log on each focus change.
std::string gameView(HWND page) {
    HWND fg = GetForegroundWindow();
    HWND game = gameWindow();
    std::string s = "in front: " + windowText(fg, page);
    if (game) {
        RECT wr{};
        GetWindowRect(game, &wr);
        MONITORINFO mi{sizeof mi};
        GetMonitorInfoW(MonitorFromWindow(game, MONITOR_DEFAULTTONEAREST), &mi);
        LONG st = GetWindowLongW(game, GWL_STYLE);
        bool full = EqualRect(&wr, &mi.rcMonitor);
        s += "; game window " + hex(game) + " " + rectText(wr) + (full ? " (covers its monitor" : " (windowed") +
             ((st & WS_CAPTION) == WS_CAPTION ? ", with a frame)" : ", borderless)");
    }
    RECT c{};
    s += clipped(&c) ? "; cursor clipped to " + rectText(c) : "; cursor not clipped";
    CURSORINFO ci{sizeof ci};
    if (GetCursorInfo(&ci))
        s += std::string(ci.flags & CURSOR_SHOWING ? ", shown" : ", hidden") + " at " + std::to_string(ci.ptScreenPos.x) + "," +
             std::to_string(ci.ptScreenPos.y);
    if (page) {
        LONG_PTR ex = GetWindowLongPtrW(page, GWL_EXSTYLE);
        s += std::string("; page window ") + (IsWindowVisible(page) ? "shown" : "hidden") + (ex & WS_EX_TOPMOST ? ", topmost" : "") +
             (ex & WS_EX_TRANSPARENT ? ", click-through" : "") + (ex & WS_EX_NOACTIVATE ? ", no-activate" : "");
    } else {
        s += "; the page window has not said which window it is";
    }
    return s;
}
}  // namespace

void frame() {
    std::vector<std::string> logs;
    {
        std::lock_guard<std::mutex> l(g_m);
        logs.swap(g_logs);
    }
    for (auto& s : logs) logNow(s);

    static bool was = false;
    static RECT savedClip{};
    static bool hadClip = false;
    static uint64_t lastGive = 0;
    static int gives = 0;
    static uint64_t offUntil = 0;  // after the page lets go: keep the closing key (Circle -> Escape) from the game
    const bool on = g_focused;
    HWND page = reinterpret_cast<HWND>(g_helperHwnd.load());
    if (on != was) {
        was = on;
        std::string res;
        {
            std::lock_guard<std::mutex> l(g_m);
            res = g_focusRes;
        }
        if (on) {
            hadClip = clipped(&savedClip);
            gives = 0;
            logNow(("nui: focus on (" + res + ", cursor " + (g_cursor ? "on" : "off") + "); " + gameView(page)).c_str());
        } else {
            // The game may hold the cursor in its window again, as it did (it does so itself when it gets the front back).
            HWND fg = GetForegroundWindow();
            DWORD pid = 0;
            GetWindowThreadProcessId(fg, &pid);
            if (hadClip && pid == GetCurrentProcessId() && !clipped(nullptr)) ClipCursor(&savedClip);
            logNow(("nui: focus off; " + gameView(page)).c_str());
            offUntil = GetTickCount64() + 500;
        }
    }
    if (!on) {
        // The page window sends the pad's Circle as Escape (SendInput): its key-up, or the press itself, can land
        // after the game has the front back and open the pause menu. Hold the game's input until it is let go.
        bool escHeld = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0 || (GetAsyncKeyState(VK_BACK) & 0x8000) != 0;
        if (offUntil && (GetTickCount64() < offUntil || escHeld))
            blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_NAV | VH_BLOCK_PAD_ENTER | VH_BLOCK_PAD_ALL);
        else
            offUntil = 0;
        return;
    }
    // The page has the keys: the game gets none of them, nor the pad, while it does (the page window reads
    // the pad itself), unless the resource keeps the game's input (SetNuiFocusKeepInput).
    if (!g_keep) blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_NAV | VH_BLOCK_PAD_ENTER | VH_BLOCK_PAD_ALL);
    DWORD pid = g_helperPid;
    uint64_t now = GetTickCount64();
    if (!pid || now - lastGive < 100) return;
    lastGive = now;
    // The front is ours to give while the game is in front: hand it to the page window ourselves (a program
    // in front may), and let it take it too.
    AllowSetForegroundWindow(pid);
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    GetWindowThreadProcessId(fg, &fgPid);
    if (page && fg != page && fgPid == GetCurrentProcessId() && IsWindowVisible(page)) {
        BOOL ok = SetForegroundWindow(page);
        if (++gives <= 3 || gives % 100 == 0)
            logNow(("nui: focus: the game handed the front to the page window (" + std::to_string(gives) + "): " +
                    (ok ? "done" : "refused") + "; " + gameView(page))
                       .c_str());
    }
    // A game holds the cursor in its window: not while a page has the mouse.
    if (g_cursor && fg == page && clipped(nullptr)) ClipCursor(nullptr);
}

}  // namespace nui
