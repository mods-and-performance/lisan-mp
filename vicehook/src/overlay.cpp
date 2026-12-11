// The 2D overlay plugins draw with (drawRect / drawText / drawImage) and the
// notifications (showNotification).
//
// GTA VI's scripts have no drawing natives (its UI is data-bound), so ViceHook
// draws on its own: a click-through, layered, topmost window owned by the
// window the player is looking at, painted with Direct2D/DirectWrite into a
// premultiplied DIB and shown with UpdateLayeredWindow. VIctory and larp run
// borderless (never exclusive full screen), so the window shows above the game.
// It is hidden whenever the draw list is empty, so it costs nothing while no
// menu is open.
//
// Which window it covers is decided every time, not once: the foreground
// window, when it belongs to this process. (It used to pick the biggest window
// once at start and show only while that one stayed in front, so a game that
// swaps its window, or has a second big one, in full screen never showed it.)
// When another program is in front (alt-tab, a second monitor) it keeps
// covering the game's window, no longer topmost but just above the game, so
// what plugins draw stays on the game and under whatever covers it. A file
// named overlay-focus-only.txt beside ViceHook.dll brings back hiding it then.
//
// A repaint touches only the part of the picture that changed (the boxes of
// what was drawn before and of what is drawn now), and hands Windows only that
// part, so a name tag that follows the camera costs a few small rectangles a
// frame instead of the whole window; text formats are made once per size.
// It works in physical pixels (per-monitor DPI), so it lines up on any monitor,
// and it logs what it picked, where it was placed and, while hidden, why.
#define VICEHOOK_BUILDING
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core.h"
#include "../sdk/inc/main.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace {

enum Kind { RECT_, TEXT_, IMAGE_ };
struct Item {
    Kind kind;
    float x, y, w, h;  // text: x, y, -, size
    uint32_t rgba;     // image: opacity in the low byte
    int align;         // image: texture id
    std::wstring str;
    bool operator==(const Item& o) const {
        return kind == o.kind && x == o.x && y == o.y && w == o.w && h == o.h && rgba == o.rgba && align == o.align &&
               str == o.str;
    }
};

std::mutex g_lock;
std::vector<Item> g_building;   // script thread
std::vector<Item> g_published;  // read by the overlay thread
bool g_dirty;
HANDLE g_wake;

// Textures: paths from createTexture (any thread), decoded on the overlay thread.
struct Texture {
    std::wstring path;
    ID2D1Bitmap* bitmap = nullptr;
    bool failed = false;
};
std::mutex g_texLock;
std::vector<Texture> g_textures;

struct Toast {
    std::wstring text;
    ULONGLONG until;
};
std::mutex g_toastLock;
std::vector<Toast> g_toasts;
constexpr ULONGLONG kToastMs = 4500, kFadeMs = 400;

std::wstring wide(const char* utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    std::wstring s(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, utf8, -1, s.data(), n);
    return s;
}

// ---- Which window to cover -------------------------------------------------------------------------

enum class Why { Ok, NothingToDraw, NoForeground, OtherProcess, OwnWindow, Hidden, Minimized, Small };

bool ownClass(HWND h) {
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    return wcscmp(cls, L"ConsoleWindowClass") == 0 || wcscmp(cls, L"ViceHookOverlay") == 0;
}

// A window of this process the overlay can cover: there, shown, not minimized, big enough to be the game.
bool coverable(HWND h) {
    if (!h || !IsWindow(h) || !IsWindowVisible(h) || IsIconic(h) || ownClass(h)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) return false;
    RECT cr{};
    GetClientRect(h, &cr);
    return cr.right >= 320 && cr.bottom >= 180;
}

BOOL CALLBACK biggestOwn(HWND h, LPARAM best) {
    auto* b = reinterpret_cast<std::pair<HWND, long long>*>(best);
    if (!coverable(h)) return TRUE;
    RECT cr{};
    GetClientRect(h, &cr);
    long long area = static_cast<long long>(cr.right) * cr.bottom;
    if (area > b->second) *b = {h, area};
    return TRUE;
}

bool focusOnly() {
    static const bool on =
        GetFileAttributesW((vhDir() + L"\\overlay-focus-only.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
    return on;
}

// The window to draw over right now: the one in front, if it is one of this process's (`front` true). While a
// small window of ours (a dialog) is in front, the last one stays. While another program is in front, the game's
// window still (the last one, else this process's biggest), with `front` false: the overlay then sits just above
// it instead of above everything. Null, with the reason, when there is nothing of ours to cover.
HWND pickTarget(HWND last, Why* why, bool* front) {
    *front = false;
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    const bool ours = fg && pid == GetCurrentProcessId();
    if (!fg) *why = Why::NoForeground;
    else if (!ours) *why = Why::OtherProcess;
    else if (ownClass(fg)) *why = Why::OwnWindow;
    else if (!IsWindowVisible(fg)) *why = Why::Hidden;
    else if (IsIconic(fg)) *why = Why::Minimized;
    else if (!coverable(fg)) *why = Why::Small;
    else { *why = Why::Ok; *front = true; return fg; }
    if (ours && *why == Why::Small && coverable(last)) { *why = Why::Ok; *front = true; return last; }
    if (focusOnly()) return nullptr;
    HWND keep = coverable(last) ? last : nullptr;
    if (!keep) {
        std::pair<HWND, long long> best{nullptr, 0};
        EnumWindows(biggestOwn, reinterpret_cast<LPARAM>(&best));
        keep = best.first;
    }
    if (!keep) return nullptr;
    *front = ours;  // a window of ours we do not cover is in front (the console): still ours, stay on top
    *why = Why::Ok;
    return keep;
}

// Where the overlay goes in the window order: above everything while the game is in front; otherwise just above
// the game's window, so a program in front of the game covers it too.
void stack(HWND overlay, HWND target, bool front) {
    const UINT f = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (front || (GetWindowLongW(target, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
        SetWindowPos(overlay, HWND_TOPMOST, 0, 0, 0, 0, f);
        return;
    }
    if (GetWindowLongW(overlay, GWL_EXSTYLE) & WS_EX_TOPMOST) SetWindowPos(overlay, HWND_NOTOPMOST, 0, 0, 0, 0, f);
    HWND above = GetWindow(target, GW_HWNDPREV);
    if (above == overlay) return;  // already right above it
    SetWindowPos(overlay, above ? above : HWND_TOP, 0, 0, 0, 0, f);
}

UINT dpiOf(HWND h) {
    using Fn = UINT(WINAPI*)(HWND);
    static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    return fn && h ? fn(h) : 0;
}

// What is in front, for the log: window, class, size, and the program it belongs to.
void describeForeground(char* out, size_t n) {
    HWND fg = GetForegroundWindow();
    if (!fg) { snprintf(out, n, "no window"); return; }
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    wchar_t cls[64] = {}, exe[MAX_PATH] = {};
    GetClassNameW(fg, cls, 64);
    if (HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        DWORD len = MAX_PATH;
        if (QueryFullProcessImageNameW(ph, 0, exe, &len)) {
            wchar_t* slash = wcsrchr(exe, L'\\');
            if (slash) wmemmove(exe, slash + 1, wcslen(slash));
        }
        CloseHandle(ph);
    }
    RECT wr{};
    GetWindowRect(fg, &wr);
    snprintf(out, n, "window %p, class %ls, %ldx%ld, process %lu %ls (this game is %lu)", static_cast<void*>(fg), cls,
             wr.right - wr.left, wr.bottom - wr.top, static_cast<unsigned long>(pid), exe,
             static_cast<unsigned long>(GetCurrentProcessId()));
}

const char* whyText(Why w) {
    switch (w) {
        case Why::NoForeground: return "no window is in front";
        case Why::OtherProcess: return "another program's window is in front";
        case Why::OwnWindow: return "ViceHook's own console or overlay window is in front";
        case Why::Hidden: return "the window in front is not visible";
        case Why::Minimized: return "the window in front is minimized";
        case Why::Small: return "the window in front is too small to be the game";
        default: return "";
    }
}

// Physical pixels, so the overlay covers the window exactly on any monitor and at any scaling: coordinates the
// window reports to a DPI-unaware thread are scaled by the main monitor's setting, and on a second monitor with
// another scaling they land somewhere else. A file named overlay-legacy-dpi.txt beside ViceHook.dll turns this off.
bool setPerMonitorDpi() {
    if (GetFileAttributesW((vhDir() + L"\\overlay-legacy-dpi.txt").c_str()) != INVALID_FILE_ATTRIBUTES) {
        vhLog("overlay: overlay-legacy-dpi.txt found, the overlay keeps the old DPI handling");
        return false;
    }
    using Fn = HANDLE(WINAPI*)(HANDLE);
    auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext"));
    // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    return fn && fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4))) != nullptr;
}

HWND makeOverlay(HWND owner, HINSTANCE inst) {
    const DWORD ex = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    HWND w = CreateWindowExW(ex, L"ViceHookOverlay", L"ViceHook", WS_POPUP, 0, 0, 1, 1, owner, nullptr, inst, nullptr);
    if (!w && owner) {
        vhLog("overlay: could not create the window over %p (error %lu), trying without an owner", static_cast<void*>(owner),
              static_cast<unsigned long>(GetLastError()));
        w = CreateWindowExW(ex, L"ViceHookOverlay", L"ViceHook", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
    }
    if (!w) vhLog("overlay: could not create the window (error %lu)", static_cast<unsigned long>(GetLastError()));
    return w;
}

// One line about where the overlay went: the window it covers, its monitor, and where Windows really put it.
void logPlacement(const char* what, HWND target, HWND overlay, POINT org, int w, int h) {
    wchar_t cls[64] = {};
    GetClassNameW(target, cls, 64);
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST), &mi);
    RECT ow{};
    GetWindowRect(overlay, &ow);
    const bool off = ow.left != org.x || ow.top != org.y || ow.right - ow.left != w || ow.bottom - ow.top != h;
    vhLog("overlay: %s window %p (class %ls, %dx%d at %ld,%ld, monitor %ldx%ld at %ld,%ld, dpi %u, style 0x%08lX); overlay "
          "%ldx%ld at %ld,%ld, %s%s",
          what, static_cast<void*>(target), cls, w, h, org.x, org.y, mi.rcMonitor.right - mi.rcMonitor.left,
          mi.rcMonitor.bottom - mi.rcMonitor.top, mi.rcMonitor.left, mi.rcMonitor.top, dpiOf(target),
          static_cast<unsigned long>(GetWindowLongW(target, GWL_STYLE)), ow.right - ow.left, ow.bottom - ow.top, ow.left,
          ow.top, IsWindowVisible(overlay) ? "visible" : "NOT visible", off ? ", NOT where it was asked to go" : "");
}

D2D1_COLOR_F colour(uint32_t rgba) {
    return D2D1::ColorF(((rgba >> 24) & 0xFF) / 255.f, ((rgba >> 16) & 0xFF) / 255.f, ((rgba >> 8) & 0xFF) / 255.f,
                        (rgba & 0xFF) / 255.f);
}

ID2D1Bitmap* decode(ID2D1RenderTarget* rt, IWICImagingFactory* wic, const std::wstring& path) {
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    ID2D1Bitmap* bmp = nullptr;
    if (wic && SUCCEEDED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                        WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeMedianCut)))
        rt->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    return bmp;
}

ID2D1Bitmap* texture(ID2D1RenderTarget* rt, IWICImagingFactory* wic, int id) {
    std::wstring path;
    {
        std::lock_guard<std::mutex> lock(g_texLock);
        if (id < 0 || id >= static_cast<int>(g_textures.size())) return nullptr;
        auto& t = g_textures[id];
        if (t.bitmap || t.failed) return t.bitmap;
        path = t.path;
    }
    ID2D1Bitmap* bmp = decode(rt, wic, path);
    if (!bmp) vhLog("overlay: could not decode texture %d", id);
    std::lock_guard<std::mutex> lock(g_texLock);
    g_textures[id].bitmap = bmp;
    g_textures[id].failed = !bmp;
    return bmp;
}

// Text formats, made once per size and alignment (making one for each text of each repaint cost more than
// drawing it).
std::map<std::pair<int, int>, IDWriteTextFormat*> g_formats;

IDWriteTextFormat* format(IDWriteFactory* dw, float px, int align) {
    auto key = std::make_pair(static_cast<int>(px * 8.f + 0.5f), align);
    auto it = g_formats.find(key);
    if (it != g_formats.end()) return it->second;
    if (g_formats.size() > 96) {
        for (auto& f : g_formats) f.second->Release();
        g_formats.clear();
    }
    IDWriteTextFormat* fmt = nullptr;
    if (FAILED(dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                    DWRITE_FONT_STRETCH_NORMAL, key.first / 8.f, L"en-us", &fmt)))
        return nullptr;
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    fmt->SetTextAlignment(align == 1   ? DWRITE_TEXT_ALIGNMENT_CENTER
                          : align == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                       : DWRITE_TEXT_ALIGNMENT_LEADING);
    g_formats[key] = fmt;
    return fmt;
}

// The pixels an item can touch on a w x h picture, with a margin. Text is measured generously (a full em per
// character), images without a height take their bitmap's shape, or the rest of the picture if not decoded yet.
RECT boundsOf(const Item& it, int w, int h) {
    float l = it.x * w, t = it.y * h, r = l, b = t;
    if (it.kind == RECT_) {
        r = (it.x + it.w) * w;
        b = (it.y + it.h) * h;
    } else if (it.kind == IMAGE_) {
        r = l + it.w * w;
        if (it.h > 0) {
            b = t + it.h * h;
        } else {
            b = static_cast<float>(h);
            std::lock_guard<std::mutex> lock(g_texLock);
            if (it.align >= 0 && it.align < static_cast<int>(g_textures.size()) && g_textures[it.align].bitmap) {
                D2D1_SIZE_F sz = g_textures[it.align].bitmap->GetSize();
                if (sz.width > 0) b = t + it.w * w * sz.height / sz.width;
            }
        }
    } else {
        float px = std::max(6.f, it.h * h);
        float span = px * (static_cast<float>(it.str.size()) + 2.f);
        if (it.align == 1) { l -= span * 0.5f; r = l + span; }
        else if (it.align == 2) { l -= span; }
        else { r = l + span; }
        b = t + px * 2.f;
    }
    if (r < l) std::swap(l, r);
    if (b < t) std::swap(t, b);
    RECT out{static_cast<LONG>(std::floor(l)) - 4, static_cast<LONG>(std::floor(t)) - 4,
             static_cast<LONG>(std::ceil(r)) + 4, static_cast<LONG>(std::ceil(b)) + 4};
    return out;
}

// The part of a w x h picture that two draw lists can differ in. `full` when it is most of the picture anyway.
RECT changedPart(const std::vector<Item>& before, const std::vector<Item>& now, int w, int h, bool* full) {
    RECT u{w, h, 0, 0};
    auto add = [&](const std::vector<Item>& list) {
        for (auto& it : list) {
            RECT r = boundsOf(it, w, h);
            u.left = std::min(u.left, r.left);
            u.top = std::min(u.top, r.top);
            u.right = std::max(u.right, r.right);
            u.bottom = std::max(u.bottom, r.bottom);
        }
    };
    add(before);
    add(now);
    u.left = std::max<LONG>(u.left, 0);
    u.top = std::max<LONG>(u.top, 0);
    u.right = std::min<LONG>(u.right, w);
    u.bottom = std::min<LONG>(u.bottom, h);
    if (u.right <= u.left || u.bottom <= u.top) u = RECT{0, 0, std::min(w, 8), std::min(h, 8)};
    long long area = static_cast<long long>(u.right - u.left) * (u.bottom - u.top);
    *full = area * 10 > static_cast<long long>(w) * h * 6;
    if (*full) u = RECT{0, 0, w, h};
    return u;
}

// Paints a draw list for a w x h picture (between BeginDraw and EndDraw) on a target that holds the part of it
// starting at (ox, oy).
void paint(ID2D1RenderTarget* rt, IDWriteFactory* dw, IWICImagingFactory* wic, const std::vector<Item>& items, int w,
           int h, int ox, int oy) {
    rt->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(-ox), static_cast<float>(-oy)));
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    ID2D1SolidColorBrush* brush = nullptr;
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
    if (!brush) return;
    for (auto& it : items) {
        if (it.kind == IMAGE_) {
            ID2D1Bitmap* bmp = texture(rt, wic, it.align);
            if (!bmp) continue;
            D2D1_SIZE_F sz = bmp->GetSize();
            float x = it.x * w, y = it.y * h, bw = it.w * w;
            float bh = it.h > 0 ? it.h * h : sz.width > 0 ? bw * sz.height / sz.width : 0;
            rt->DrawBitmap(bmp, D2D1::RectF(x, y, x + bw, y + bh), (it.rgba & 0xFF) / 255.f,
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            continue;
        }
        brush->SetColor(colour(it.rgba));
        if (it.kind == RECT_) {
            rt->FillRectangle(D2D1::RectF(it.x * w, it.y * h, (it.x + it.w) * w, (it.y + it.h) * h), brush);
            continue;
        }
        float px = std::max(6.f, it.h * h);
        IDWriteTextFormat* fmt = format(dw, px, it.align);
        if (!fmt) continue;
        float x = it.x * w, y = it.y * h, span = static_cast<float>(w);
        D2D1_RECT_F box = it.align == 1   ? D2D1::RectF(x - span, y, x + span, y + px * 2)
                          : it.align == 2 ? D2D1::RectF(x - span, y, x, y + px * 2)
                                          : D2D1::RectF(x, y, x + span, y + px * 2);
        rt->DrawText(it.str.c_str(), static_cast<UINT32>(it.str.size()), fmt, box, brush);
    }
    brush->Release();
}

DWORD WINAPI overlayThread(void*) {
    const bool perMonitor = setPerMonitorDpi();
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ViceHookOverlay";
    RegisterClassW(&wc);

    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* dw = nullptr;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&dw)))) {
        vhLog("overlay: Direct2D unavailable, drawing is off");
        return 0;
    }
    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        vhLog("overlay: no Windows Imaging Component, images are off");
    // Software: the picture ends up in a DIB in memory anyway, and a hardware target would render on the GPU and
    // read every repaint back (a 4K frame is 33 MB), competing with the layer's own GPU work for nothing.
    // 96 dpi: one unit is one pixel whatever this thread's DPI awareness (the layout below is in pixels).
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                              96.f, 96.f);
    ID2D1DCRenderTarget* rt = nullptr;
    if (FAILED(d2d->CreateDCRenderTarget(&props, &rt))) {
        props.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
        rt = nullptr;
    }
    if (!rt && FAILED(d2d->CreateDCRenderTarget(&props, &rt))) {
        vhLog("overlay: no Direct2D DC target, drawing is off");
        return 0;
    }
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    HWND overlay = nullptr, target = nullptr;
    HDC mem = CreateCompatibleDC(nullptr);
    HBITMAP dib = nullptr;
    int dibW = 0, dibH = 0;
    bool shown = false, front = false;
    std::vector<Item> items, onScreen;  // the list to show, and the one the picture holds now
    Why lastWhy = Why::Ok;
    HWND lastFg = nullptr, placedOn = nullptr;
    POINT placedAt{-32768, -32768};
    int placedW = 0, placedH = 0, placedLogs = 0, routineLogs = 0, oddLogs = 0, failures = 0;
    ULONGLONG raisedAt = 0;
    POINT lastOrg{-32768, -32768};
    vhLog("overlay: ready, covering the window in front (per-monitor DPI %s)", perMonitor ? "on" : "off");

    for (;;) {
        WaitForSingleObject(g_wake, 250);
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        bool dirty;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            dirty = g_dirty;
            g_dirty = false;
            if (dirty) items = g_published;
        }
        const ULONGLONG now = GetTickCount64();
        if (items.empty()) lastWhy = Why::Ok;  // the next time a menu can't be seen, say why again

        // Which window to cover, decided every time.
        Why why = Why::NothingToDraw;
        bool wantFront = false;
        HWND want = items.empty() ? nullptr : pickTarget(target, &why, &wantFront);
        if (!want) {
            if (shown) ShowWindow(overlay, SW_HIDE);
            shown = false;
            // Say why the menu can't be seen, once per reason and window in front. Another program being in front is
            // routine (alt-tab), so that is logged a few times only; anything else a few more.
            HWND fgNow = GetForegroundWindow();
            const bool routine = why == Why::OtherProcess || why == Why::NoForeground;
            int& logged = routine ? routineLogs : oddLogs;
            if (!items.empty() && (why != lastWhy || fgNow != lastFg) && logged < (routine ? 5 : 10)) {
                lastWhy = why;
                lastFg = fgNow;
                logged++;
                char fg[320];
                describeForeground(fg, sizeof fg);
                vhLog("overlay: a menu is drawn but not shown: %s (in front: %s)", whyText(why), fg);
            }
            continue;
        }
        if (want != target || !overlay || !IsWindow(overlay)) {
            if (overlay) DestroyWindow(overlay);
            // After three failures in a row the window is made without an owner.
            overlay = makeOverlay(failures >= 3 ? nullptr : want, wc.hInstance);
            shown = false;
            if (!overlay) { target = nullptr; continue; }
            target = want;
        }
        if (shown && wantFront != front) {
            stack(overlay, target, wantFront);
            raisedAt = now;
            vhLog("overlay: the game is %s, the overlay %s", wantFront ? "in front again" : "no longer in front",
                  wantFront ? "is on top again" : "stays on it, under the window in front");
        }
        front = wantFront;

        RECT cr;
        if (!GetClientRect(target, &cr)) continue;
        POINT org{0, 0};
        ClientToScreen(target, &org);
        int w = std::min<LONG>(cr.right, 16384), h = std::min<LONG>(cr.bottom, 16384);
        if (w <= 0 || h <= 0) continue;
        // Repaint on a new list, on coming back into view, or when the window moved or resized.
        bool moved = org.x != lastOrg.x || org.y != lastOrg.y || w != dibW || h != dibH;
        lastOrg = org;
        if (!dirty && shown && !moved) {
            // Keep it above the game: a window made topmost after this one would otherwise cover it (and, with the
            // game behind another program, keep it right above the game as windows come and go).
            if (now - raisedAt >= 500) {
                stack(overlay, target, front);
                raisedAt = now;
            }
            continue;
        }
        if (w != dibW || h != dibH) {
            if (dib) DeleteObject(dib);
            BITMAPINFO bi{};
            bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
            void* bits = nullptr;
            dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!dib) {
                vhLog("overlay: could not make a %dx%d picture (error %lu)", w, h, static_cast<unsigned long>(GetLastError()));
                dibW = dibH = 0;
                continue;
            }
            SelectObject(mem, dib);
            dibW = w;
            dibH = h;
        }
        // Only the part that changed, unless the picture is new, moved, or was not on screen.
        bool full = moved || !shown || !dirty;
        RECT part = full ? RECT{0, 0, w, h} : changedPart(onScreen, items, w, h, &full);
        if (full) part = RECT{0, 0, w, h};
        rt->BindDC(mem, &part);
        rt->BeginDraw();
        paint(rt, dw, wic, items, w, h, part.left, part.top);
        rt->EndDraw();
        onScreen = items;

        POINT src{0, 0};
        SIZE size{w, h};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UPDATELAYEREDWINDOWINFO info{};
        info.cbSize = sizeof info;
        info.pptDst = &org;
        info.psize = &size;
        info.hdcSrc = mem;
        info.pptSrc = &src;
        info.pblend = &blend;
        info.dwFlags = ULW_ALPHA;
        info.prcDirty = full ? nullptr : &part;
        if (!UpdateLayeredWindowIndirect(overlay, &info)) {
            vhLog("overlay: UpdateLayeredWindow failed (error %lu), making the window again", static_cast<unsigned long>(GetLastError()));
            failures++;
            DestroyWindow(overlay);
            overlay = nullptr;
            target = nullptr;
            shown = false;
            continue;
        }
        failures = 0;
        if (!shown) {
            ShowWindow(overlay, SW_SHOWNOACTIVATE);
            stack(overlay, target, front);
            raisedAt = now;
            shown = true;
            lastWhy = Why::Ok;
        }
        // One line each time it lands somewhere new (another window, a move, a resize), 20 at most.
        if ((target != placedOn || org.x != placedAt.x || org.y != placedAt.y || w != placedW || h != placedH) &&
            placedLogs++ < 20)
            logPlacement("covering", target, overlay, org, w, h);
        placedOn = target;
        placedAt = org;
        placedW = w;
        placedH = h;
    }
}

}  // namespace

void overlayStart() {
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (HANDLE t = CreateThread(nullptr, 0, overlayThread, nullptr, 0, nullptr)) CloseHandle(t);
}

void overlayBeginFrame() { g_building.clear(); }

// Bottom left, newest at the bottom; each fades out at the end.
void overlayToasts() {
    std::lock_guard<std::mutex> lock(g_toastLock);
    ULONGLONG now = GetTickCount64();
    g_toasts.erase(std::remove_if(g_toasts.begin(), g_toasts.end(), [&](const Toast& t) { return now >= t.until; }),
                   g_toasts.end());
    float y = 0.86f;
    for (auto it = g_toasts.rbegin(); it != g_toasts.rend(); ++it, y -= 0.046f) {
        ULONGLONG left = it->until - now;
        float fade = left < kFadeMs ? static_cast<float>(left) / kFadeMs : 1.f;
        auto alpha = [&](uint32_t rgba) { return (rgba & 0xFFFFFF00) | static_cast<uint32_t>((rgba & 0xFF) * fade); };
        g_building.push_back({RECT_, 0.015f, y, 0.30f, 0.040f, alpha(0x0E1118E8), 0, {}});
        g_building.push_back({RECT_, 0.015f, y, 0.004f, 0.040f, alpha(0xFF3E9AFF), 0, {}});
        g_building.push_back({TEXT_, 0.026f, y + 0.009f, 0, 0.019f, alpha(0xF2F2F7FF), 0, it->text});
    }
}

void overlayEndFrame() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_building == g_published) return;  // nothing changed: no repaint
    g_published.swap(g_building);
    g_dirty = true;
    SetEvent(g_wake);
}

VH_API void drawRect(float x, float y, float w, float h, uint32_t rgba) {
    if ((rgba & 0xFF) == 0) return;
    g_building.push_back({RECT_, x, y, w, h, rgba, 0, {}});
}

VH_API void drawText(const char* utf8, float x, float y, float size, uint32_t rgba, int align) {
    if (!utf8 || (rgba & 0xFF) == 0) return;
    g_building.push_back({TEXT_, x, y, 0, size, rgba, align, wide(utf8)});
}

VH_API int createTexture(const char* utf8Path) {
    if (!utf8Path) return -1;
    std::wstring p = wide(utf8Path);
    bool relative = p.size() < 2 || (p[1] != L':' && p[0] != L'\\' && p[0] != L'/');
    if (relative) p = vhDir() + L"\\" + p;
    if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) {
        vhLog("createTexture: no file %s", utf8Path);
        return -1;
    }
    std::lock_guard<std::mutex> lock(g_texLock);
    g_textures.push_back({p});
    return static_cast<int>(g_textures.size() - 1);
}

VH_API void drawImage(int texture, float x, float y, float w, float h, float opacity) {
    auto a = static_cast<uint32_t>(std::clamp(opacity, 0.f, 1.f) * 255.f + 0.5f);
    if (texture < 0 || a == 0) return;
    g_building.push_back({IMAGE_, x, y, w, h, a, texture, {}});
}

VH_API void showNotification(const char* utf8) {
    if (!utf8 || !*utf8) return;
    std::lock_guard<std::mutex> lock(g_toastLock);
    if (g_toasts.size() >= 5) g_toasts.erase(g_toasts.begin());
    g_toasts.push_back({wide(utf8), GetTickCount64() + kToastMs});
}
