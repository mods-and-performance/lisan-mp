// ui_kit.h: how VI:MP's in-game interface looks (the identity in docs/IDENTITY.md, design/brand.html).
//
// ViceHook's overlay draws rectangles, Segoe UI text and PNG images, nothing else. The identity needs its own
// typeface (Barlow Condensed) and slanted shapes, so this file renders each string and each shape once with
// GDI+ into a small PNG in %TEMP%\vimp-ui and hands it to ViceHook as a texture (createTexture / drawImage).
// A string is rendered the first time it is drawn; until its texture exists (a few per frame at most) it is
// drawn with ViceHook's own text. The fonts are inside the module (ui_fonts.rc), nothing to install.
//
// It knows nothing about the game: ui.h turns players into the plain *View structs below, and
// ui_preview.cpp draws the same structs on a picture, without the game.
//
// Include at file scope, after the declarations of drawRect, drawText, drawImage and createTexture.
// Everything is in pixels of the game window; `U` is one pixel of the 1080p design.
#pragma once
#include <objidl.h>
namespace Gdiplus { using std::max; using std::min; }
#pragma warning(push)
#pragma warning(disable : 4458)
#include <gdiplus.h>
#pragma warning(pop)
#pragma comment(lib, "gdiplus.lib")

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace kit {

// ---- the palette (design/vimp.css), 0xRRGGBB ---------------------------------------------------------
constexpr uint32_t kNight0 = 0x0B0914, kNight2 = 0x1C1730, kFlamingo = 0xFF4F8B, kSunset = 0xFF9A4D,
                   kAqua = 0x27D3C3, kSun = 0xFFD166, kSand = 0xFFF3E4, kMist = 0xA99FC2, kMist2 = 0x6F668C,
                   kOk = 0x3EE0A1, kWarn = 0xFFC247, kDanger = 0xFF5A3C;

inline uint32_t rgba(uint32_t rgb, float a) {
    return (rgb << 8) | static_cast<uint32_t>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f);
}
inline uint32_t healthColour(float f) { return f > 0.6f ? kOk : (f > 0.3f ? kWarn : kDanger); }
inline uint32_t pingColour(int ms) { return ms < 80 ? kOk : (ms < 160 ? kWarn : kDanger); }

enum Font { SEMI, BOLD, XBOLD, BLACK_IT, kFonts };

// ---- the frame --------------------------------------------------------------------------------------
inline int W = 1920, H = 1080;
inline float U = 1.0f;       // one design pixel (1080p) in window pixels, times ui_scale
inline int g_made = 0;       // textures rendered this frame
inline uint64_t g_now = 0;
constexpr int kPerFrame = 24, kMaxTextures = 6000;

inline float u(float v) { return std::round(v * U); }

inline void rect(float x, float y, float w, float h, uint32_t rgb, float a = 1.0f) {
    if (w <= 0 || h <= 0 || a <= 0.003f) return;
    drawRect(x / W, y / H, w / W, h / H, rgba(rgb, a));
}

// ---- GDI+ and the fonts -------------------------------------------------------------------------------
inline bool g_ready = false, g_failed = false;
inline Gdiplus::PrivateFontCollection* g_fonts = nullptr;
inline Gdiplus::FontFamily* g_family[kFonts] = {};
inline int g_style[kFonts] = {};
inline Gdiplus::Bitmap* g_scratch = nullptr;
inline Gdiplus::Graphics* g_measure = nullptr;
inline std::wstring g_tmp;
inline CLSID g_png{};
inline int g_textures = 0;
inline void (*g_log)(const char*) = nullptr;  // optional: one line per problem

inline void say(const std::string& s) { if (g_log) g_log(s.c_str()); }

inline std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
inline std::string narrow(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
inline std::string upper(const std::string& s) {
    std::wstring w = wide(s);
    if (!w.empty()) CharUpperBuffW(w.data(), static_cast<DWORD>(w.size()));
    return narrow(w);
}

// The fonts are RCDATA 101.. in this module (ui_fonts.rc), in this order.
inline bool init() {
    if (g_ready || g_failed) return g_ready;
    g_failed = true;
    Gdiplus::GdiplusStartupInput in;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &in, nullptr) != Gdiplus::Ok) { say("ui: GDI+ did not start"); return false; }
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&init), &self);
    g_fonts = new Gdiplus::PrivateFontCollection();
    for (int id = 101; id <= 104; ++id) {
        HRSRC r = FindResourceW(self, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
        HGLOBAL g = r ? LoadResource(self, r) : nullptr;
        if (!g) { say("ui: font resource missing"); return false; }
        g_fonts->AddMemoryFont(LockResource(g), static_cast<INT>(SizeofResource(self, r)));
    }
    // GDI+ names a family by the font's own family name: each weight is a family, except Bold and Italic.
    struct Want { const wchar_t* family; int style; } want[kFonts] = {
        {L"Barlow Condensed SemiBold", Gdiplus::FontStyleRegular},
        {L"Barlow Condensed", Gdiplus::FontStyleBold},
        {L"Barlow Condensed ExtraBold", Gdiplus::FontStyleRegular},
        {L"Barlow Condensed Black", Gdiplus::FontStyleItalic},
    };
    for (int i = 0; i < kFonts; ++i) {
        auto* f = new Gdiplus::FontFamily(want[i].family, g_fonts);
        if (f->GetLastStatus() != Gdiplus::Ok || !f->IsStyleAvailable(want[i].style)) {
            say("ui: font family not found: " + narrow(want[i].family));
            return false;
        }
        g_family[i] = f;
        g_style[i] = want[i].style;
    }
    UINT n = 0, bytes = 0;
    Gdiplus::GetImageEncodersSize(&n, &bytes);
    std::vector<BYTE> buf(bytes);
    auto* enc = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    Gdiplus::GetImageEncoders(n, bytes, enc);
    for (UINT i = 0; i < n; ++i)
        if (wcscmp(enc[i].MimeType, L"image/png") == 0) g_png = enc[i].Clsid;
    // A folder of our own for the textures; what an earlier game left there goes away.
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    g_tmp = std::wstring(tmp) + L"vimp-ui";
    CreateDirectoryW(g_tmp.c_str(), nullptr);
    g_tmp += L"\\" + std::to_wstring(GetCurrentProcessId());
    WIN32_FIND_DATAW fd;
    std::wstring root = std::wstring(tmp) + L"vimp-ui\\";
    HANDLE h = FindFirstFileW((root + L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
            std::wstring dir = root + fd.cFileName;
            WIN32_FIND_DATAW f2;
            HANDLE h2 = FindFirstFileW((dir + L"\\*.png").c_str(), &f2);
            if (h2 != INVALID_HANDLE_VALUE) {
                do DeleteFileW((dir + L"\\" + f2.cFileName).c_str()); while (FindNextFileW(h2, &f2));
                FindClose(h2);
            }
            RemoveDirectoryW(dir.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    CreateDirectoryW(g_tmp.c_str(), nullptr);
    g_scratch = new Gdiplus::Bitmap(8, 8, PixelFormat32bppPARGB);
    g_measure = new Gdiplus::Graphics(g_scratch);
    g_failed = false;
    g_ready = true;
    return true;
}

struct Tex { int id = -1, w = 0, h = 0, pad = 0; float adv = 0; };

// Saves `bmp` and makes it a ViceHook texture.
inline int publish(Gdiplus::Bitmap& bmp) {
    std::wstring path = g_tmp + L"\\" + std::to_wstring(g_textures) + L".png";
    if (bmp.Save(path.c_str(), &g_png, nullptr) != Gdiplus::Ok) return -1;
    ++g_textures;
    ++g_made;
    return createTexture(narrow(path).c_str());
}

inline bool mayRender() { return g_made < kPerFrame && g_textures < kMaxTextures; }

// ---- text ---------------------------------------------------------------------------------------------
// The advance of each character (with `track`, extra space after each, in thousandths of the size).
inline float layout(const std::wstring& w, Font f, int px, int track, std::vector<float>* xs) {
    Gdiplus::Font font(g_family[f], static_cast<Gdiplus::REAL>(px), g_style[f], Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
    fmt.SetFormatFlags(fmt.GetFormatFlags() | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
    Gdiplus::RectF box;
    if (!track) {
        g_measure->MeasureString(w.c_str(), static_cast<INT>(w.size()), &font, Gdiplus::PointF(0, 0), &fmt, &box);
        return box.Width;
    }
    float x = 0, extra = px * track / 1000.0f;
    for (wchar_t c : w) {
        if (xs) xs->push_back(x);
        g_measure->MeasureString(&c, 1, &font, Gdiplus::PointF(0, 0), &fmt, &box);
        x += box.Width + extra;
    }
    return w.empty() ? 0 : x - extra;
}

inline std::map<std::string, float> g_adv;
inline std::map<std::string, Tex> g_tex;

inline std::string key(const std::string& s, Font f, int px, int track) {
    return s + '\x1f' + std::to_string(f) + '.' + std::to_string(px) + '.' + std::to_string(track);
}

// The width of `s` at `size` pixels.
inline float measure(const std::string& s, float size, Font f, int track = 0) {
    int px = std::max(6, static_cast<int>(size + 0.5f));
    if (s.empty()) return 0;
    if (!init()) return 0.46f * px * static_cast<float>(wide(s).size());
    std::string k = key(s, f, px, track);
    auto it = g_adv.find(k);
    if (it != g_adv.end()) return it->second;
    if (g_adv.size() > 20000) g_adv.clear();
    float a = std::ceil(layout(wide(s), f, px, track, nullptr));
    g_adv[k] = a;
    return a;
}

inline const Tex* textTex(const std::string& s, Font f, int px, int track, uint32_t rgb, bool shadow) {
    std::string k = key(s, f, px, track) + '.' + std::to_string(rgb) + (shadow ? 's' : 'n');
    auto it = g_tex.find(k);
    if (it != g_tex.end()) return &it->second;
    if (!mayRender()) return nullptr;
    std::wstring w = wide(s);
    std::vector<float> xs;
    Tex t;
    t.adv = std::ceil(layout(w, f, px, track, &xs));
    t.pad = px / 4 + 2;
    t.w = static_cast<int>(t.adv) + 2 * t.pad;
    t.h = static_cast<int>(std::ceil(px * 1.2f)) + t.pad;
    Gdiplus::Bitmap bmp(t.w, t.h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
    Gdiplus::GraphicsPath path;
    auto em = static_cast<Gdiplus::REAL>(px);
    if (!track) {
        path.AddString(w.c_str(), static_cast<INT>(w.size()), g_family[f], g_style[f], em,
                       Gdiplus::PointF(static_cast<Gdiplus::REAL>(t.pad), 0), &fmt);
    } else {
        for (size_t i = 0; i < w.size(); ++i)
            path.AddString(&w[i], 1, g_family[f], g_style[f], em, Gdiplus::PointF(t.pad + xs[i], 0), &fmt);
    }
    if (shadow) {
        // A hard edge one step down and a soft halo, as in the design's text-shadow.
        float o = std::max(1.0f, px / 18.0f);
        Gdiplus::Pen halo(Gdiplus::Color(70, 0, 0, 0), o * 3.0f);
        halo.SetLineJoin(Gdiplus::LineJoinRound);
        g.DrawPath(&halo, &path);
        Gdiplus::Matrix m;
        m.Translate(0, o);
        Gdiplus::GraphicsPath* low = path.Clone();
        low->Transform(&m);
        Gdiplus::SolidBrush dark(Gdiplus::Color(190, 0, 0, 0));
        g.FillPath(&dark, low);
        delete low;
    }
    Gdiplus::SolidBrush ink(Gdiplus::Color(255, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF));
    g.FillPath(&ink, &path);
    t.id = publish(bmp);
    return &(g_tex[k] = t);
}

// Draws `s` with its line box's top left at (x, y) (align 1: centred on x; 2: ending at x). Returns its width.
inline float text(const std::string& s, float x, float y, float size, Font f, uint32_t rgb, float a = 1.0f, int align = 0,
                  bool shadow = true, int track = 0) {
    if (s.empty()) return 0;
    int px = std::max(6, static_cast<int>(size + 0.5f));
    float adv = measure(s, static_cast<float>(px), f, track);
    float left = align == 1 ? x - adv / 2 : (align == 2 ? x - adv : x);
    left = std::round(left);
    y = std::round(y);
    const Tex* t = g_ready ? textTex(s, f, px, track, rgb, shadow) : nullptr;
    if (t && t->id >= 0) {
        drawImage(t->id, (left - t->pad) / W, y / H, static_cast<float>(t->w) / W, static_cast<float>(t->h) / H, a);
    } else {
        // Not rendered yet (or GDI+ is missing): ViceHook's own text, about the same size.
        drawText(s.c_str(), left / W, (y + px * 0.08f) / H, px * 0.82f / H, rgba(rgb, a), 0);
    }
    return adv;
}

// ---- shapes ---------------------------------------------------------------------------------------------
// Every slanted edge leans 12 degrees, like the italic of the wordmark.
inline float lean(float h) { return std::round(h * 0.2126f); }

inline std::map<uint64_t, int> g_shapes;

// kind 0: a parallelogram w x h. kind 1: the slanted right end of a plate (a triangle lean(h) wide).
inline int shapeTex(int kind, int w, int h, uint32_t rgb) {
    uint64_t k = (static_cast<uint64_t>(kind) << 60) | (static_cast<uint64_t>(w & 0xFFFF) << 40) |
                 (static_cast<uint64_t>(h & 0xFFFF) << 24) | rgb;
    auto it = g_shapes.find(k);
    if (it != g_shapes.end()) return it->second;
    if (!init() || !mayRender() || w <= 0 || h <= 0) return -1;
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::SolidBrush ink(Gdiplus::Color(255, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF));
    auto l = static_cast<Gdiplus::REAL>(lean(static_cast<float>(h)));
    auto fw = static_cast<Gdiplus::REAL>(w), fh = static_cast<Gdiplus::REAL>(h);
    if (kind == 0) {
        Gdiplus::PointF p[4] = {{l, 0}, {fw, 0}, {fw - l, fh}, {0, fh}};
        g.FillPolygon(&ink, p, 4);
    } else {
        Gdiplus::PointF p[3] = {{0, 0}, {fw, 0}, {0, fh}};
        g.FillPolygon(&ink, p, 3);
    }
    return g_shapes[k] = publish(bmp);
}

// A parallelogram whose box is (x, y, w, h).
inline void slant(float x, float y, float w, float h, uint32_t rgb, float a = 1.0f) {
    int iw = static_cast<int>(std::round(w)), ih = static_cast<int>(std::round(h));
    int id = shapeTex(0, iw, ih, rgb);
    x = std::round(x); y = std::round(y);
    if (id >= 0) drawImage(id, x / W, y / H, static_cast<float>(iw) / W, static_cast<float>(ih) / H, a);
    else rect(x, y, static_cast<float>(iw), static_cast<float>(ih), rgb, a);
}

// A dark plate whose right end is slanted; `w` includes the slant.
inline void plate(float x, float y, float w, float h, uint32_t rgb, float a) {
    x = std::round(x); y = std::round(y); w = std::round(w); h = std::round(h);
    float l = lean(h);
    int id = shapeTex(1, static_cast<int>(l), static_cast<int>(h), rgb);
    if (id < 0) { rect(x, y, w, h, rgb, a); return; }
    rect(x, y, w - l, h, rgb, a);
    drawImage(id, (x + w - l) / W, y / H, l / W, h / H, a);
}

// The brand's stripe: three slanted bands, flamingo, sunset and aqua (5 : 2 : 1).
inline void stripe(float x, float y, float w, float h, float a = 1.0f) {
    float gap = u(3), unit = (w - 2 * gap) / 8.0f;
    float w1 = std::round(unit * 5), w2 = std::round(unit * 2), w3 = w - w1 - w2 - 2 * gap;
    slant(x, y, w1, h, kFlamingo, a);
    slant(x + w1 + gap, y, w2, h, kSunset, a);
    slant(x + w1 + w2 + 2 * gap, y, w3, h, kAqua, a);
}

// A small slanted square: the dot of a state.
inline void dot(float cx, float cy, float d, uint32_t rgb, float a = 1.0f) {
    slant(cx - d / 2 - lean(d) / 2, cy - d / 2, d + lean(d), d, rgb, a);
}

// ---- the wordmark: VI:MP ----------------------------------------------------------------------------------
inline std::map<uint64_t, Tex> g_logos;

// `size` is the type size; returns the width drawn. The colon is flamingo over aqua unless `mono`.
inline float logo(float x, float y, float size, uint32_t rgb, bool mono, float a = 1.0f) {
    int px = std::max(8, static_cast<int>(size + 0.5f));
    if (!init()) return text("VI:MP", x, y, size, BLACK_IT, rgb, a, 0, false);
    uint64_t k = (static_cast<uint64_t>(px) << 32) | (rgb << 1) | (mono ? 1 : 0);
    auto it = g_logos.find(k);
    if (it == g_logos.end()) {
        if (!mayRender()) return px * 1.9f;
        float vi = layout(L"VI", BLACK_IT, px, 0, nullptr), mp = layout(L"MP", BLACK_IT, px, 0, nullptr);
        float d = std::round(px * 0.17f), gapL = px * 0.07f, gapR = px * 0.09f, sk = lean(d);
        Tex t;
        t.pad = px / 4 + 2;
        t.adv = std::ceil(vi + gapL + d + sk + gapR + mp);
        t.w = static_cast<int>(t.adv) + 2 * t.pad;
        t.h = static_cast<int>(std::ceil(px * 1.2f)) + 2;
        Gdiplus::Bitmap bmp(t.w, t.h, PixelFormat32bppARGB);
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
        Gdiplus::GraphicsPath path;
        auto em = static_cast<Gdiplus::REAL>(px);
        float ox = static_cast<float>(t.pad);
        path.AddString(L"VI", 2, g_family[BLACK_IT], g_style[BLACK_IT], em, Gdiplus::PointF(ox, 0), &fmt);
        float dx = ox + vi + gapL;
        path.AddString(L"MP", 2, g_family[BLACK_IT], g_style[BLACK_IT], em, Gdiplus::PointF(dx + d + sk + gapR, 0), &fmt);
        auto col = [](uint32_t c) { return Gdiplus::Color(255, (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF); };
        Gdiplus::SolidBrush ink(col(rgb)), top(col(mono ? rgb : kFlamingo)), low(col(mono ? rgb : kAqua));
        g.FillPath(&ink, &path);
        // The capitals sit between about 0.26 and 0.96 of the size; the two squares are centred there.
        float mid = px * 0.61f, gap = px * 0.15f;
        float y1 = std::round(mid - gap / 2 - d), y2 = std::round(mid + gap / 2);
        Gdiplus::PointF a1[4] = {{dx + sk + sk * 0.6f, y1}, {dx + sk + sk * 0.6f + d, y1}, {dx + sk * 0.6f + d, y1 + d}, {dx + sk * 0.6f, y1 + d}};
        Gdiplus::PointF a2[4] = {{dx + sk, y2}, {dx + sk + d, y2}, {dx + d, y2 + d}, {dx, y2 + d}};
        g.FillPolygon(&top, a1, 4);
        g.FillPolygon(&low, a2, 4);
        t.id = publish(bmp);
        it = g_logos.emplace(k, t).first;
    }
    const Tex& t = it->second;
    if (t.id >= 0) drawImage(t.id, (std::round(x) - t.pad) / W, std::round(y) / H, static_cast<float>(t.w) / W, static_cast<float>(t.h) / H, a);
    return t.adv;
}

inline float logoWidth(float size) {
    int px = std::max(8, static_cast<int>(size + 0.5f));
    if (!init()) return measure("VI:MP", size, BLACK_IT);
    return std::ceil(measure("VI", static_cast<float>(px), BLACK_IT) + measure("MP", static_cast<float>(px), BLACK_IT) + px * 0.37f);
}

// ---- what the interface shows -------------------------------------------------------------------------------
constexpr float kPlateA = 0.78f;

inline void begin(int w, int h, float scale, uint64_t now) {
    W = std::max(320, w);
    H = std::max(200, h);
    U = static_cast<float>(H) / 1080.0f * scale;
    g_made = 0;
    g_now = now;
}

inline std::string metres(float m) {
    char b[32];
    if (m < 1000) snprintf(b, sizeof b, "%.0f m", m);
    else snprintf(b, sizeof b, "%.1f km", m / 1000);
    return b;
}

// A name tag: the plate's bottom centre goes at (sx, sy).
struct TagView {
    std::string name, state;     // state: "" or a word ("armed")
    uint32_t accent = kSand;    // the slanted edge and the state's colour
    bool down = false;           // without life: the name in red
    float health = -1;           // 0..1, or -1 unknown
    float dist = 0;
    float sx = 0, sy = 0;
    float k = 1, fade = 1;       // size (near 1, far 0.75) and opacity
    bool talking = false;        // their voice is coming in: an aqua edge and moving bars
};

// Three bars that move while someone talks, `h` tall with their middle at cy, from x. Returns the width.
inline float voiceBars(float x, float cy, float h, uint32_t rgb, float a, uint32_t seed) {
    float bw = std::max(2.0f, std::round(h * 0.2f)), gap = std::max(1.0f, std::round(h * 0.13f));
    for (int i = 0; i < 3; ++i) {
        float ph = static_cast<float>((g_now + seed * 97 + i * 211) % 700) / 700.0f * 6.2831853f;
        float bh = std::round(h * (0.35f + 0.65f * std::fabs(std::sin(ph + i))));
        rect(x + i * (bw + gap), std::round(cy - bh / 2), bw, bh, rgb, a);
    }
    return 3 * bw + 2 * gap;
}

inline void tag(const TagView& v) {
    float k = v.k, a = v.fade;
    // Sizes go in steps of two pixels, so a player walking away does not need a texture per pixel.
    auto step = [](float s) { return std::max(8.0f, std::round(s / 2.0f) * 2.0f); };
    float nameSize = step(25 * U * k), subSize = step(15 * U * k);
    float ph = std::round(nameSize * 1.36f), padX = std::round(nameSize * 0.56f), edge = std::max(3.0f, std::round(nameSize * 0.24f));
    float nameW = measure(v.name, nameSize, BOLD);
    float pw = nameW + 2 * padX + lean(ph);
    float barH = v.health >= 0 ? std::max(2.0f, std::round(4 * U * k)) : 0, gap = std::max(1.0f, std::round(2 * U * k));
    std::string st = upper(v.state), d = metres(v.dist);
    int track = 110;
    float stW = st.empty() ? 0 : measure(st, subSize, BOLD, track), sepW = st.empty() ? 0 : measure(" · ", subSize, BOLD);
    float dW = measure(d, subSize, BOLD, 40);
    float subPad = std::round(subSize * 0.5f), subH = std::round(subSize * 1.3f), subW = stW + sepW + dW + 2 * subPad;
    float total = ph + (barH > 0 ? gap + barH : 0) + gap + subH;
    float x = std::round(v.sx - pw / 2), y = std::round(v.sy - total);

    plate(x + edge * 0.5f, y, pw - edge * 0.5f, ph, kNight0, kPlateA * a);
    slant(x - lean(ph) * 0.5f, y, edge + lean(ph), ph, v.talking ? kAqua : v.accent, a);
    if (v.talking) {
        // Bars before the plate, as a speaker would show them.
        float bh = std::round(ph * 0.62f), bw = 3 * std::max(2.0f, std::round(bh * 0.2f)) + 2 * std::max(1.0f, std::round(bh * 0.13f));
        voiceBars(x - lean(ph) * 0.5f - u(8) * k - bw, y + ph / 2, bh, kAqua, a, static_cast<uint32_t>(v.name.size()));
    }
    text(v.name, x + edge + padX, y + (ph - nameSize * 1.2f) / 2, nameSize, BOLD, v.down ? kDanger : kSand, a, 0, true);
    float yy = y + ph;
    if (barH > 0) {
        yy += gap;
        float bw = pw - lean(ph);
        rect(x, yy, bw, barH, 0xFFFFFF, 0.24f * a);
        rect(x, yy, std::round(bw * std::clamp(v.health, 0.0f, 1.0f)), barH, healthColour(v.health), a);
        yy += barH;
    }
    yy += gap;
    float sx0 = std::round(v.sx - subW / 2);
    rect(sx0, yy, subW, subH, kNight0, 0.62f * a);
    float tx = sx0 + subPad, ty = yy + (subH - subSize * 1.2f) / 2;
    if (!st.empty()) {
        tx += text(st, tx, ty, subSize, BOLD, v.accent == kSand ? kSand : v.accent, a, 0, false, track);
        tx += text(" · ", tx, ty, subSize, BOLD, kMist, a, 0, false);
    }
    text(d, tx, ty, subSize, BOLD, kSand, a, 0, false, 40);
}

// The player list, top right.
struct RowView {
    std::string name, state;
    uint32_t colour = kOk;       // the dot; the state takes it too unless it is the plain one
    bool down = false, me = false;
    float health = -1, dist = -1;
    bool talking = false;        // moving bars instead of the dot
};

inline void playerList(const std::vector<RowView>& rows, size_t more, const std::string& title, const std::string& summary,
                       const std::string& keyName) {
    float w = u(430), pad = u(14), rowH = u(31), x = W - u(24) - w, y = u(40);
    float band = u(4), headH = u(46);
    float footH = more ? u(30) : u(8);
    float h = band + headH + (rows.empty() ? rowH : rows.size() * rowH) + footH;
    rect(x, y, w, h, kNight0, kPlateA);
    stripe(x, y, w, band);
    float ty = y + band;
    text(title, x + pad, ty + u(7), u(26), BLACK_IT, kSand, 1, 0, false);
    // The key, as a small chip at the right end, and the count before it.
    float right = x + w - pad;
    if (!keyName.empty()) {
        float kw = measure(keyName, u(15), BOLD, 60) + u(10);
        rect(right - kw, ty + u(14), kw, u(19), kMist, 1);
        text(keyName, right - kw / 2, ty + u(14), u(15), BOLD, kNight0, 1, 1, false, 60);
        right -= kw + u(8);
    }
    text(upper(summary), right, ty + u(13), u(16), SEMI, kMist, 1, 2, false, 80);
    float ry = ty + headH;
    if (rows.empty()) {
        text("Nobody near yet", x + pad, ry + u(4), u(18), SEMI, kMist, 1, 0, false);
    }
    for (size_t i = 0; i < rows.size(); ++i) {
        const RowView& r = rows[i];
        if (i % 2 == 1) rect(x, ry, w, rowH, 0xFFFFFF, 0.04f);
        float cy = ry + rowH / 2;
        if (r.talking) voiceBars(x + pad - u(1), cy, u(14), kAqua, 1, static_cast<uint32_t>(i));
        else dot(x + pad + u(4), cy, u(8), r.colour);
        float colDist = u(58), colBar = u(62), g = u(10);
        float rx = x + w - pad;
        if (r.dist >= 0) text(metres(r.dist), rx, cy - u(17) * 0.62f, u(17), SEMI, kMist, 1, 2, false, 20);
        rx -= colDist;
        if (r.health >= 0) {
            rect(rx - colBar, cy - u(2), colBar, u(4), 0xFFFFFF, 0.18f);
            rect(rx - colBar, cy - u(2), std::round(colBar * std::clamp(r.health, 0.0f, 1.0f)), u(4), healthColour(r.health), 1);
        }
        rx -= colBar + g;
        float stW = 0;
        if (!r.state.empty()) {
            std::string st = upper(r.state);
            uint32_t c = (r.colour == kOk || r.colour == kSun) ? kMist : r.colour;
            stW = text(st, rx, cy - u(14) * 0.62f, u(14), BOLD, c, 1, 2, false, 100) + g;
        }
        // The name, cut to what is left.
        float nx = x + pad + u(24), maxW = rx - stW - nx;
        std::wstring name = wide(r.name);
        bool cut = false;
        while (name.size() > 2 && measure(narrow(name) + (cut ? "…" : ""), u(20), SEMI) > maxW) { name.pop_back(); cut = true; }
        text(narrow(name) + (cut ? "…" : ""), nx, cy - u(20) * 0.62f, u(20), SEMI, r.down ? kDanger : (r.me ? kSun : kSand), 1, 0, false);
        ry += rowH;
    }
    if (more) {
        char b[48];
        snprintf(b, sizeof b, "AND %zu MORE", more);
        text(b, x + pad, ry + u(5), u(15), SEMI, kMist2, 1, 0, false, 80);
    }
}

// The connection badge, bottom left: the wordmark on a light block, then the server.
struct BadgeView {
    int link = 1;                // 0 joining, 1 connected, 2 no answer, 3 refused, 4 not in multiplayer (reason: what to press)
    std::string server, name, reason;
    int ping = 0;
};

inline void badge(const BadgeView& v) {
    float h = u(40), x = u(24), y = H - u(24) - h, size = u(19);
    float lw = logoWidth(u(26));
    float logoBox = u(11) + lw + u(10) + lean(h);
    uint32_t c = v.link == 1 ? kOk : (v.link == 0 ? kWarn : v.link == 4 ? kMist : kDanger);
    float pulse = v.link == 1 || v.link == 4 ? 1.0f : 0.5f + 0.5f * std::fabs(std::sin(static_cast<float>(g_now % 1600) / 1600.f * 3.14159f));
    std::string main, extra, ping;
    switch (v.link) {
        case 0: main = "Connecting to " + v.server; break;
        case 2: main = "No answer from " + v.server; break;
        case 3: main = "Refused: " + v.reason; break;
        case 4: main = v.reason; break;
        default: main = v.server; extra = v.name; ping = std::to_string(v.ping) + " ms";
    }
    float g = u(14), dotD = u(9);
    float wMain = measure(main, size, SEMI, 20), wExtra = extra.empty() ? 0 : measure(extra, size, SEMI, 20) + g;
    float wPing = ping.empty() ? 0 : measure(ping, size, BOLD, 20) + g;
    float datW = lean(h) + u(12) + dotD + g + wMain + wExtra + wPing + u(16);
    rect(x + logoBox - lean(h), y, datW, h, kNight0, 0.86f);
    plate(x, y, logoBox, h, kSand, 1);
    logo(x + u(11), y + (h - u(26) * 1.2f) / 2, u(26), kNight0, true);
    float tx = x + logoBox + u(12), ty = y + (h - size * 1.2f) / 2;
    dot(tx + dotD / 2, y + h / 2, dotD, c, pulse);
    tx += dotD + g;
    tx += text(main, tx, ty, size, SEMI, kSand, 1, 0, false, 20);
    if (!extra.empty()) tx += g + text(extra, tx + g, ty, size, SEMI, kMist, 1, 0, false, 20);
    if (!ping.empty()) text(ping, tx + g, ty, size, BOLD, pingColour(v.ping), 1, 0, false, 20);
}

// Notices, top left: a slanted coloured edge and a dark plate. `strong` (a name) goes first, heavier.
inline float plainMeasure(const std::string& s, float size);
inline float plain(const std::string& s, float x, float y, float size, uint32_t rgb, float a = 1.0f);
struct Notice { std::string strong, rest; uint32_t colour; uint64_t born; };
inline std::deque<Notice> g_notices;
constexpr uint64_t kNoticeMs = 5000, kNoticeFade = 400;

inline void notify(const std::string& strong, const std::string& rest, uint32_t colour) {
    if (g_notices.size() >= 5) g_notices.pop_front();
    g_notices.push_back({strong, rest, colour, g_now});
}

inline void notices() {
    while (!g_notices.empty() && g_now - g_notices.front().born > kNoticeMs) g_notices.pop_front();
    float x = u(24), y = u(40), h = u(38), size = u(21), edge = u(7);
    for (auto it = g_notices.rbegin(); it != g_notices.rend(); ++it) {  // the newest on top
        uint64_t age = g_now - it->born;
        float a = age < 150 ? age / 150.0f : (age > kNoticeMs - kNoticeFade ? (kNoticeMs - age) / static_cast<float>(kNoticeFade) : 1.0f);
        if (it != g_notices.rbegin()) a *= 0.8f;
        float wS = it->strong.empty() ? 0 : measure(it->strong, size, XBOLD, 15) + measure(" ", size, SEMI);
        float wR = measure(it->rest, size, SEMI, 15);
        float w = edge + u(13) + wS + wR + u(16) + lean(h);
        plate(x + edge * 0.5f, y, w - edge * 0.5f, h, kNight0, 0.84f * a);
        slant(x - lean(h) * 0.5f, y, edge + lean(h), h, it->colour, a);
        float tx = x + edge + u(13), ty = y + (h - size * 1.2f) / 2;
        if (!it->strong.empty()) { text(it->strong, tx, ty, size, XBOLD, kSand, a, 0, false, 15); tx += wS; }
        text(it->rest, tx, ty, size, SEMI, kSand, a, 0, false, 15);
        y += h + u(6);
    }
}

// ---- robberies and the police (heist.h) ---------------------------------------------------------------
// The panel, top centre: what goes on (`head`, one of a few fixed texts), one line about it, money, a bar (0..1).
struct HeistView { std::string head, line, right; uint32_t colour = kFlamingo; float bar = -1; };

inline void heistPanel(const HeistView& v) {
    float size = u(24), lineSize = u(19), edge = u(8), pad = u(16);
    float wHead = measure(v.head, size, BLACK_IT, 40), wRight = v.right.empty() ? 0 : plainMeasure(v.right, size) + u(30);
    float wLine = v.line.empty() ? 0 : plainMeasure(v.line, lineSize);
    float w = std::max({u(400), wHead + wRight, wLine}) + 2 * pad + edge;
    float h = u(44) + (v.line.empty() ? 0 : u(28)) + (v.bar >= 0 ? u(16) : 0);
    float x = std::round((W - w) / 2), y = u(40);
    rect(x, y, w, h, kNight0, 0.84f);
    rect(x, y, edge, h, v.colour, 1);
    float tx = x + edge + pad, ty = y + u(8);
    text(v.head, tx, ty, size, BLACK_IT, v.colour, 1, 0, false, 40);
    if (!v.right.empty()) plain(v.right, x + w - pad - plainMeasure(v.right, size), ty, size, kSand);
    ty += u(34);
    if (!v.line.empty()) { plain(v.line, tx, ty, lineSize, kSand); ty += u(28); }
    if (v.bar >= 0) {
        float bw = w - edge - 2 * pad, bh = u(7);
        rect(tx, ty + u(2), bw, bh, kMist2, 0.5f);
        rect(tx, ty + u(2), std::round(bw * std::clamp(v.bar, 0.0f, 1.0f)), bh, v.colour, 1);
    }
}

// The place to go, at (sx, sy) of the window (0..1); side -1 or 1: out of view, on that side.
inline void heistMark(float sx, float sy, int side, const std::string& dist, uint32_t colour) {
    float size = u(19), wD = plainMeasure(dist, size), h = u(28), w = wD + u(20);
    float x = side ? (side < 0 ? u(60) : W - u(60) - w) : std::clamp(sx * W - w / 2, u(20), W - w - u(20));
    float y = side ? H * 0.45f : std::clamp(sy * H - h - u(18), u(20), H - h - u(60));
    rect(x, y, w, h, kNight0, 0.8f);
    plain(dist, x + u(10), y + (h - size * 1.2f) / 2, size, kSand);
    if (side) {
        for (int i = 0; i < 2; ++i) slant(side < 0 ? x - u(16.0f + 13.0f * i) : x + w + u(6.0f + 13.0f * i), y, u(10), h, colour, 1.0f - 0.35f * i);
    } else {
        rect(x, y + h, w, u(3), colour, 1);
        dot(x + w / 2, y + h + u(13), u(11), colour, 1);
    }
}

// A button to hold, bottom centre; the next one goes above it. Gives the height used so far.
inline float heistPrompt(float used, const std::string& key, const std::string& what, float held, uint32_t colour) {
    float size = u(20), h = u(40), pad = u(14);
    float wK = measure(key, u(16), XBOLD, 80) + 2 * pad, wT = measure(what, size, BOLD, 40) + 2 * pad, w = wK + wT;
    float x = std::round((W - w) / 2), y = H - u(150) - used - h;
    rect(x, y, w, h, kNight0, 0.86f);
    rect(x, y, wK, h, colour, 1);
    text(key, x + pad, y + (h - u(16) * 1.2f) / 2, u(16), XBOLD, kNight0, 1, 0, false, 80);
    text(what, x + wK + pad, y + (h - size * 1.2f) / 2, size, BOLD, kSand, 1, 0, false, 40);
    if (held > 0) rect(x, y + h - u(4), std::round(w * std::min(held, 1.0f)), u(4), kSun, 1);
    return used + h + u(8);
}

// The chat, bottom left above the badge: the last lines, each on a faint plate. With `typing`, the entry line.
struct ChatLine { std::string name, body; uint32_t colour; uint64_t born; };  // name "": a system line
inline std::deque<ChatLine> g_chat;
constexpr uint64_t kChatMs = 14000;

inline uint32_t nameColour(uint32_t id) {
    static const uint32_t c[] = {kAqua, kSunset, kFlamingo, kSun};
    return c[id % 4];
}

inline void chatLine(const std::string& name, const std::string& body, uint32_t colour) {
    if (g_chat.size() >= 40) g_chat.pop_front();
    g_chat.push_back({name, body, colour, g_now});
}

// Text in ViceHook's own face (Segoe UI SemiBold), for what players type: every new string drawn with `text`
// costs a texture that is never freed, and a chat or its entry line makes new strings all the time.
inline std::map<std::string, float> g_plainAdv;
inline Gdiplus::FontFamily* g_segoe = nullptr;

inline float plainMeasure(const std::string& s, float size) {
    if (s.empty()) return 0;
    int px = std::max(6, static_cast<int>(size + 0.5f));
    std::string k = s + '\x1f' + std::to_string(px);
    auto it = g_plainAdv.find(k);
    if (it != g_plainAdv.end()) return it->second;
    float a = 0.5f * px * static_cast<float>(wide(s).size());
    if (init()) {
        if (!g_segoe) g_segoe = new Gdiplus::FontFamily(L"Segoe UI Semibold");
        if (g_segoe->IsAvailable()) {
            Gdiplus::Font font(g_segoe, static_cast<Gdiplus::REAL>(px), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
            fmt.SetFormatFlags(fmt.GetFormatFlags() | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
            Gdiplus::RectF box;
            std::wstring w = wide(s);
            g_measure->MeasureString(w.c_str(), static_cast<INT>(w.size()), &font, Gdiplus::PointF(0, 0), &fmt, &box);
            a = std::ceil(box.Width);
        }
    }
    if (g_plainAdv.size() > 4000) g_plainAdv.clear();
    g_plainAdv[k] = a;
    return a;
}

// Draws `s` with its line box's top left at (x, y), with a dark edge one pixel down. Returns its width.
inline float plain(const std::string& s, float x, float y, float size, uint32_t rgb, float a) {
    if (s.empty()) return 0;
    float px = std::max(6.0f, std::round(size));
    drawText(s.c_str(), (x + 1) / W, (y + 1) / H, px / H, rgba(0x000000, 0.75f * a), 0);
    drawText(s.c_str(), x / W, y / H, px / H, rgba(rgb, a), 0);
    return plainMeasure(s, px);
}

inline void chat(bool typing, const std::string& entry) {
    float x = u(24), size = u(21), lineH = u(29), bottom = H - u(24) - u(40) - u(20);
    float w = u(560);
    if (typing) {
        float h = u(38), y = bottom - h;
        rect(x, y, w, h, kNight0, 0.84f);
        rect(x, y + h - u(3), w, u(3), kFlamingo, 1);
        float tx = x + u(12), ty = y + (h - u(3) - size * 1.2f) / 2;
        tx += text("SAY", tx, ty + u(3), u(16), XBOLD, kFlamingo, 1, 0, false, 100) + u(10);
        tx += plain(entry, tx, ty + u(1), std::round(size * 0.86f), kSand, 1);
        if ((g_now / 500) % 2 == 0) rect(tx + u(5), y + u(8), u(2), u(20), kSand, 1);
        text("ENTER SEND · ESC CLOSE", x + w - u(12), ty + u(4), u(14), SEMI, kMist2, 1, 2, false, 100);
        bottom = y - u(8);
    }
    int shown = 0;
    float y = bottom - lineH;
    for (auto it = g_chat.rbegin(); it != g_chat.rend() && shown < 7; ++it, ++shown) {
        uint64_t age = g_now - it->born;
        if (!typing && age > kChatMs) break;
        float a = typing || age < kChatMs - 1000 ? 1.0f : (kChatMs - age) / 1000.0f;
        bool sys = it->name.empty();
        float wN = sys ? 0 : measure(it->name, size, XBOLD, 15) + measure(" ", size, SEMI);
        float bodySize = std::round(size * 0.86f);
        float wB = sys ? measure(it->body, size, BLACK_IT, 0) : plainMeasure(it->body, bodySize);
        rect(x, y, u(10) + wN + wB + u(10), lineH - u(2), kNight0, 0.5f * a);
        float tx = x + u(10), ty = y + (lineH - u(2) - size * 1.2f) / 2;
        if (!sys) { text(it->name, tx, ty, size, XBOLD, it->colour, a, 0, true, 15); tx += wN; }
        if (sys) text(it->body, tx, ty, size, BLACK_IT, kMist, a, 0, true, 0);
        else plain(it->body, tx, ty + u(1), bodySize, kSand, a);
        y -= lineH;
    }
}

// A level meter, segments lit from the left: green, then amber, then red; `mark` is a tick (-1: none).
inline void meterBar(float x, float y, float w, float h, float level, float mark = -1, float a = 1) {
    int n = std::max(6, static_cast<int>(w / std::max(1.0f, u(9))));
    float gap = std::max(1.0f, u(2)), sw = (w - gap * (n - 1)) / n;
    int lit = static_cast<int>(std::round(std::clamp(level, 0.0f, 1.0f) * n));
    for (int i = 0; i < n; ++i) {
        float f = static_cast<float>(i) / n;
        uint32_t c = f < 0.65f ? kOk : (f < 0.85f ? kWarn : kDanger);
        float sx = x + i * (sw + gap);
        if (i < lit) rect(sx, y, sw, h, c, a);
        else rect(sx, y, sw, h, 0xFFFFFF, 0.14f * a);
    }
    if (mark >= 0) rect(std::round(x + w * std::clamp(mark, 0.0f, 1.0f)) - u(1), y - u(4), u(2), h + u(8), kSand, a);
}

// The microphone's loudness (RMS 0..1) as a meter's 0..1: -54 dB (nothing) to -6 dB (shouting).
inline float micMeter(float rms) {
    if (rms <= 0.0f) return 0;
    return std::clamp((20.0f * std::log10(rms) + 54.0f) / 48.0f, 0.0f, 1.0f);
}

// A small microphone: its body centred on (cx, cy), `s` tall.
inline void micIcon(float cx, float cy, float s, uint32_t rgb, float a = 1) {
    float bw = std::round(s * 0.36f), bh = std::round(s * 0.56f), t = std::max(1.0f, std::round(s * 0.09f));
    float top = std::round(cy - s / 2);
    rect(std::round(cx - bw / 2), top, bw, bh, rgb, a);
    float cw = std::round(s * 0.62f), cl = std::round(cx - cw / 2), cTop = top + std::round(bh * 0.55f), cBot = top + std::round(s * 0.74f);
    rect(cl, cTop, t, cBot - cTop, rgb, a);
    rect(cl + cw - t, cTop, t, cBot - cTop, rgb, a);
    rect(cl, cBot - t, cw, t, rgb, a);
    rect(std::round(cx - t / 2), cBot, t, std::round(s * 0.16f), rgb, a);
    rect(std::round(cx - bw / 2), top + std::round(s * 0.9f), bw, t, rgb, a);
}

// Voice chat, bottom right: whether we talk and whether the server passes our voice on, and above it who
// else is talking.
struct VoiceView {
    int mic = 1;                     // 1 open, -1 no microphone, 0 not yet
    bool talking = false;            // our voice is going out now
    float level = 0;                 // our microphone, RMS 0..1
    std::string idle;                // what the chip says while we are quiet ("PUSH N TO TALK")
    std::string status;              // under it, while talking ("HEARD BY 2")
    uint32_t statusColour = kOk;
    std::string warn;                // a problem, in amber ("THE MICROPHONE HEARS NOTHING")
    std::vector<std::string> talkers;  // the others talking now
};

inline void voiceHud(const VoiceView& v) {
    float right = W - u(24), bottom = H - u(24);
    // Ourselves.
    bool problem = v.mic < 0;
    float h = v.talking ? u(58) : u(36), edge = u(6);
    float y = bottom - h;
    std::string head = problem ? "NO MICROPHONE" : (v.talking ? "TALKING" : v.idle);
    uint32_t c = problem ? kDanger : (v.talking ? kAqua : kMist);
    float headSize = v.talking ? u(22) : u(16);
    float wHead = measure(head, headSize, v.talking ? XBOLD : BOLD, v.talking ? 60 : 100);
    float meterW = u(120);
    float wStatus = v.talking && !v.status.empty() ? measure(v.status, u(14), BOLD, 100) : 0;
    float wWarn = !v.warn.empty() ? measure(v.warn, u(14), BOLD, 100) : 0;
    float inner = v.talking ? std::max(wHead + u(14) + meterW, std::max(wStatus, wWarn)) : std::max(wHead, wWarn);
    float w = edge + u(12) + u(22) + u(10) + inner + u(16);
    if (!v.warn.empty()) h += u(20), y -= u(20);
    float x = right - w;
    rect(x, y, w, h, kNight0, v.talking || problem ? 0.86f : 0.6f);
    slant(x - lean(h) * 0.5f, y, edge + lean(h), h, c, v.talking || problem ? 1 : 0.7f);
    float ix = x + edge + u(12);
    float rowY = y + (v.talking ? u(19) : h / 2);
    if (!v.warn.empty() && !v.talking) rowY = y + u(18);
    micIcon(ix + u(11), rowY, u(22), c, problem ? 1 : (v.talking ? 1 : 0.8f));
    float tx = ix + u(32);
    text(head, tx, rowY - headSize * 0.62f, headSize, v.talking ? XBOLD : BOLD, v.talking ? kSand : c, 1, 0, false, v.talking ? 60 : 100);
    if (v.talking) {
        meterBar(tx + wHead + u(14), rowY - u(6), meterW, u(12), micMeter(v.level));
        if (!v.status.empty()) text(v.status, tx, y + u(34), u(14), BOLD, v.statusColour, 1, 0, false, 100);
    }
    if (!v.warn.empty()) text(v.warn, tx, y + h - u(22), u(14), BOLD, kWarn, 1, 0, false, 100);

    // The others, newest at the bottom, just above.
    float ry = y - u(8);
    size_t n = std::min<size_t>(v.talkers.size(), 6);
    for (size_t i = 0; i < n; ++i) {
        const std::string& name = v.talkers[i];
        float rh = u(30), size = u(19);
        float wn = measure(name, size, BOLD, 15);
        float rw = edge + u(10) + u(20) + u(8) + wn + u(14);
        ry -= rh;
        float rx = right - rw;
        rect(rx, ry, rw, rh, kNight0, 0.78f);
        slant(rx - lean(rh) * 0.5f, ry, edge + lean(rh), rh, kAqua, 1);
        voiceBars(rx + edge + u(10), ry + rh / 2, u(16), kAqua, 1, static_cast<uint32_t>(i * 7 + name.size()));
        text(name, rx + edge + u(38), ry + (rh - size * 1.2f) / 2, size, BOLD, kSand, 1, 0, false, 15);
        ry -= u(4);
    }
}

// ---- Leonida Deck: standout tabbed F2 mod menu -------------------------------------------------------
struct MenuTab {
    std::string label;
    int icon = 0;       // 0 session, 1 streets, 2 combat, 3 hud, 4 voice
    int count = 0;      // number of controls in this tab
};
struct MenuTelemetry {
    bool online = false;
    bool joined = false;
    std::string server;
    int ping = -1;
    int players = 0;
    int traffic = 40;
    std::string pvpRule = "ON";
    std::string lookSync = "ON";
};
struct MenuRow {
    std::string group;           // tab / category name
    std::string label, value, hint;
    int toggle = -1;             // -1: choice; 0 off, 1 on: neon pill switch
    float level = -1;            // 0..1: neon gradient slider bar
    float meter = -1;            // 0..1: live VU meter
    float mark = -1;             // 0..1: threshold tick on meter
    bool button = false;         // slanted glowing action button
    bool accentButton = false;   // primary flamingo-sunset hero button
};
struct MenuView {
    std::string title = "LISAN // VI:MP", keyName, status;
    std::vector<MenuTab> tabs;
    int tab = 0;                 // active tab index (0..tabs.size()-1)
    std::vector<MenuRow> rows;   // rows in the active tab (or all rows if tabs is empty)
    int sel = 0;
    MenuTelemetry telem;
};

// Cached bespoke GDI+ surfaces for the Leonida Deck (rendered once per size/state, zero per-frame GDI+ cost).
inline std::map<uint64_t, int> g_deckTex;

inline int deckBackdropTex(int w, int h) {
    uint64_t k = (1ull << 60) | (static_cast<uint64_t>(w & 0xFFFF) << 20) | static_cast<uint64_t>(h & 0xFFFF);
    auto it = g_deckTex.find(k);
    if (it != g_deckTex.end()) return it->second;
    if (!init() || !mayRender() || w < 16 || h < 16) return -1;
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    auto fw = static_cast<Gdiplus::REAL>(w), fh = static_cast<Gdiplus::REAL>(h);
    float ch = std::max(10.0f, fh * 0.032f);
    // Chamfered octagon-like deck silhouette (top-right and bottom-left architectural cut).
    Gdiplus::PointF hull[6] = {{0, 0}, {fw - ch, 0}, {fw, ch}, {fw, fh}, {ch, fh}, {0, fh - ch}};
    Gdiplus::GraphicsPath path;
    path.AddPolygon(hull, 6);
    g.SetClip(&path);
    // Deep Leonida midnight-obsidian diagonal gradient.
    Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(0, 0), Gdiplus::PointF(fw, fh),
                                    Gdiplus::Color(242, 11, 8, 22), Gdiplus::Color(246, 17, 13, 36));
    Gdiplus::Color stops[3] = {Gdiplus::Color(244, 12, 9, 25), Gdiplus::Color(242, 20, 14, 40), Gdiplus::Color(246, 9, 13, 28)};
    Gdiplus::REAL pos[3] = {0.0f, 0.52f, 1.0f};
    bg.SetInterpolationColors(stops, pos, 3);
    g.FillPath(&bg, &path);
    // Subtle corner neon light blooms (flamingo top-left, aqua bottom-right).
    {
        Gdiplus::GraphicsPath p1;
        p1.AddEllipse(-fw * 0.12f, -fh * 0.22f, fw * 0.52f, fh * 0.62f);
        Gdiplus::PathGradientBrush glow1(&p1);
        glow1.SetCenterColor(Gdiplus::Color(46, 255, 79, 139));
        Gdiplus::Color sur1[1] = {Gdiplus::Color(0, 255, 79, 139)};
        INT c1 = 1;
        glow1.SetSurroundColors(sur1, &c1);
        g.FillPath(&glow1, &p1);
    }
    {
        Gdiplus::GraphicsPath p2;
        p2.AddEllipse(fw * 0.58f, fh * 0.56f, fw * 0.55f, fh * 0.65f);
        Gdiplus::PathGradientBrush glow2(&p2);
        glow2.SetCenterColor(Gdiplus::Color(36, 39, 211, 195));
        Gdiplus::Color sur2[1] = {Gdiplus::Color(0, 39, 211, 195)};
        INT c2 = 1;
        glow2.SetSurroundColors(sur2, &c2);
        g.FillPath(&glow2, &p2);
    }
    // Delicate diagonal architectural pinstripes across the header strip.
    Gdiplus::Pen hatch(Gdiplus::Color(12, 255, 243, 228), 1.0f);
    float headH = fh * 0.125f;
    for (float sx = -headH; sx < fw + headH; sx += std::max(12.0f, fh * 0.025f))
        g.DrawLine(&hatch, sx, headH, sx + headH * 0.45f, 0.0f);
    g.ResetClip();
    // Glowing neon spectrum rim along the outer chamfered border.
    Gdiplus::LinearGradientBrush rimBrush(Gdiplus::PointF(0, 0), Gdiplus::PointF(fw, fh),
                                          Gdiplus::Color(210, 255, 79, 139), Gdiplus::Color(190, 39, 211, 195));
    Gdiplus::Color rStops[3] = {Gdiplus::Color(210, 255, 79, 139), Gdiplus::Color(170, 255, 154, 77), Gdiplus::Color(200, 39, 211, 195)};
    rimBrush.SetInterpolationColors(rStops, pos, 3);
    Gdiplus::Pen rim(&rimBrush, std::max(1.5f, fh * 0.003f));
    g.DrawPath(&rim, &path);
    return g_deckTex[k] = publish(bmp);
}

// Active category pill (kind=2), focused row wash (kind=3), hero button (kind=4), slider fill (kind=5).
inline int deckGradientTex(int kind, int w, int h) {
    uint64_t k = (static_cast<uint64_t>(kind) << 60) | (static_cast<uint64_t>(w & 0xFFFF) << 20) | static_cast<uint64_t>(h & 0xFFFF);
    auto it = g_deckTex.find(k);
    if (it != g_deckTex.end()) return it->second;
    if (!init() || !mayRender() || w < 4 || h < 4) return -1;
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    auto fw = static_cast<Gdiplus::REAL>(w), fh = static_cast<Gdiplus::REAL>(h);
    float cut = std::min(fh * 0.34f, fw * 0.18f);
    if (kind == 2) {
        Gdiplus::PointF p[5] = {{0, 0}, {fw - cut, 0}, {fw, cut}, {fw, fh}, {0, fh}};
        Gdiplus::LinearGradientBrush br(Gdiplus::PointF(0, 0), Gdiplus::PointF(fw, fh),
                                        Gdiplus::Color(238, 255, 79, 139), Gdiplus::Color(225, 255, 140, 74));
        g.FillPolygon(&br, p, 5);
        Gdiplus::SolidBrush edge(Gdiplus::Color(255, 255, 243, 228));
        g.FillRectangle(&edge, 0.0f, 0.0f, std::max(3.0f, fw * 0.022f), fh);
    } else if (kind == 3) {
        Gdiplus::PointF p[5] = {{0, 0}, {fw - cut * 0.7f, 0}, {fw, cut * 0.7f}, {fw, fh}, {0, fh}};
        Gdiplus::LinearGradientBrush br(Gdiplus::PointF(0, 0), Gdiplus::PointF(fw, 0),
                                        Gdiplus::Color(58, 255, 79, 139), Gdiplus::Color(22, 39, 211, 195));
        g.FillPolygon(&br, p, 5);
        Gdiplus::LinearGradientBrush bd(Gdiplus::PointF(0, 0), Gdiplus::PointF(fw, 0),
                                        Gdiplus::Color(200, 255, 79, 139), Gdiplus::Color(110, 39, 211, 195));
        Gdiplus::Pen pen(&bd, 1.2f);
        g.DrawPolygon(&pen, p, 5);
        Gdiplus::LinearGradientBrush bar(Gdiplus::PointF(0, 0), Gdiplus::PointF(0, fh),
                                         Gdiplus::Color(255, 255, 79, 139), Gdiplus::Color(255, 255, 154, 77));
        g.FillRectangle(&bar, 0.0f, 0.0f, std::max(4.0f, fh * 0.1f), fh);
    } else if (kind == 4) {
        float l = lean(fh);
        Gdiplus::PointF p[4] = {{l, 0}, {fw, 0}, {fw - l, fh}, {0, fh}};
        Gdiplus::LinearGradientBrush br(Gdiplus::PointF(0, 0), Gdiplus::PointF(fw, fh),
                                        Gdiplus::Color(250, 255, 79, 139), Gdiplus::Color(245, 255, 154, 77));
        g.FillPolygon(&br, p, 4);
    } else if (kind == 5) {
        Gdiplus::LinearGradientBrush br(Gdiplus::PointF(0, 0), Gdiplus::PointF(fw, 0),
                                        Gdiplus::Color(255, 255, 79, 139), Gdiplus::Color(255, 39, 211, 195));
        Gdiplus::Color st[3] = {Gdiplus::Color(255, 255, 79, 139), Gdiplus::Color(255, 255, 154, 77), Gdiplus::Color(255, 39, 211, 195)};
        Gdiplus::REAL ps[3] = {0.0f, 0.5f, 1.0f};
        br.SetInterpolationColors(st, ps, 3);
        g.FillRectangle(&br, 0.0f, 0.0f, fw, fh);
    }
    return g_deckTex[k] = publish(bmp);
}

// Capsule pill toggle switch (on/off, focused).
inline int deckSwitchTex(int w, int h, bool on, bool focused) {
    uint64_t k = (6ull << 60) | (static_cast<uint64_t>(w & 0xFFFF) << 24) | (static_cast<uint64_t>(h & 0xFFFF) << 8) |
                 (on ? 2u : 0u) | (focused ? 1u : 0u);
    auto it = g_deckTex.find(k);
    if (it != g_deckTex.end()) return it->second;
    if (!init() || !mayRender() || w < 10 || h < 6) return -1;
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    auto fw = static_cast<Gdiplus::REAL>(w - 2), fh = static_cast<Gdiplus::REAL>(h - 2);
    Gdiplus::GraphicsPath pill;
    pill.AddArc(1.0f, 1.0f, fh, fh, 90, 180);
    pill.AddArc(1.0f + fw - fh, 1.0f, fh, fh, 270, 180);
    pill.CloseFigure();
    if (on) {
        Gdiplus::LinearGradientBrush br(Gdiplus::PointF(0, 0), Gdiplus::PointF(fw, fh),
                                        Gdiplus::Color(245, 39, 211, 195), Gdiplus::Color(250, 62, 224, 161));
        g.FillPath(&br, &pill);
    } else {
        Gdiplus::SolidBrush br(Gdiplus::Color(210, 38, 33, 58));
        g.FillPath(&br, &pill);
        Gdiplus::Pen rim(Gdiplus::Color(focused ? 190 : 110, 169, 159, 194), 1.3f);
        g.DrawPath(&rim, &pill);
    }
    float pad = std::max(2.5f, fh * 0.16f), d = fh - 2.0f * pad;
    float kx = on ? (1.0f + fw - pad - d) : (1.0f + pad);
    Gdiplus::SolidBrush knob(on ? Gdiplus::Color(255, 11, 9, 20) : Gdiplus::Color(255, 228, 222, 244));
    g.FillEllipse(&knob, kx, 1.0f + pad, d, d);
    return g_deckTex[k] = publish(bmp);
}

// Bespoke vector category icons (0 session, 1 streets, 2 combat, 3 hud, 4 voice).
inline int deckIconTex(int icon, int s, uint32_t rgb) {
    uint64_t k = (7ull << 60) | (static_cast<uint64_t>(icon & 0xF) << 44) | (static_cast<uint64_t>(s & 0xFFF) << 28) | rgb;
    auto it = g_deckTex.find(k);
    if (it != g_deckTex.end()) return it->second;
    if (!init() || !mayRender() || s < 8) return -1;
    Gdiplus::Bitmap bmp(s, s, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::Color col(255, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
    float f = static_cast<float>(s), lw = std::max(1.6f, f * 0.095f);
    Gdiplus::Pen pen(col, lw);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    Gdiplus::SolidBrush br(col);
    if (icon == 0) {  // SESSION: network globe / signal nodes
        g.DrawEllipse(&pen, f * 0.16f, f * 0.16f, f * 0.68f, f * 0.68f);
        g.DrawEllipse(&pen, f * 0.34f, f * 0.16f, f * 0.32f, f * 0.68f);
        g.DrawLine(&pen, f * 0.16f, f * 0.50f, f * 0.84f, f * 0.50f);
    } else if (icon == 1) {  // STREETS: road chevrons / speedway
        Gdiplus::PointF car[6] = {{f * 0.14f, f * 0.66f}, {f * 0.22f, f * 0.42f}, {f * 0.36f, f * 0.30f},
                                  {f * 0.66f, f * 0.30f}, {f * 0.80f, f * 0.44f}, {f * 0.86f, f * 0.66f}};
        g.DrawLines(&pen, car, 6);
        g.DrawLine(&pen, f * 0.14f, f * 0.66f, f * 0.86f, f * 0.66f);
        g.FillEllipse(&br, f * 0.22f, f * 0.62f, f * 0.16f, f * 0.16f);
        g.FillEllipse(&br, f * 0.62f, f * 0.62f, f * 0.16f, f * 0.16f);
    } else if (icon == 2) {  // COMBAT: tactical crosshair
        g.DrawEllipse(&pen, f * 0.22f, f * 0.22f, f * 0.56f, f * 0.56f);
        g.DrawLine(&pen, f * 0.50f, f * 0.08f, f * 0.50f, f * 0.32f);
        g.DrawLine(&pen, f * 0.50f, f * 0.68f, f * 0.50f, f * 0.92f);
        g.DrawLine(&pen, f * 0.08f, f * 0.50f, f * 0.32f, f * 0.50f);
        g.DrawLine(&pen, f * 0.68f, f * 0.50f, f * 0.92f, f * 0.50f);
        g.FillEllipse(&br, f * 0.44f, f * 0.44f, f * 0.12f, f * 0.12f);
    } else if (icon == 3) {  // HUD: visor / eye
        g.DrawArc(&pen, f * 0.10f, f * 0.22f, f * 0.80f, f * 0.56f, 200, 140);
        g.DrawArc(&pen, f * 0.10f, f * 0.22f, f * 0.80f, f * 0.56f, 20, 140);
        g.FillEllipse(&br, f * 0.38f, f * 0.38f, f * 0.24f, f * 0.24f);
    } else {  // VOICE: mic + wave
        g.FillRectangle(&br, f * 0.38f, f * 0.16f, f * 0.24f, f * 0.40f);
        g.DrawArc(&pen, f * 0.26f, f * 0.28f, f * 0.48f, f * 0.40f, 0, 180);
        g.DrawLine(&pen, f * 0.50f, f * 0.68f, f * 0.50f, f * 0.84f);
        g.DrawLine(&pen, f * 0.34f, f * 0.84f, f * 0.66f, f * 0.84f);
    }
    return g_deckTex[k] = publish(bmp);
}

// Word-wraps `s` into lines fitting `maxW` pixels at `size`.
inline std::vector<std::string> wrapPlain(const std::string& s, float size, float maxW, int maxLines = 5) {
    std::vector<std::string> out;
    std::string cur, word;
    auto pushWord = [&] {
        if (word.empty()) return;
        std::string cand = cur.empty() ? word : cur + " " + word;
        if (!cur.empty() && plainMeasure(cand, size) > maxW) {
            out.push_back(cur);
            cur = word;
        } else {
            cur = cand;
        }
        word.clear();
    };
    for (char c : s) {
        if (c == ' ' || c == '\n') pushWord();
        else word.push_back(c);
        if (static_cast<int>(out.size()) >= maxLines) break;
    }
    if (static_cast<int>(out.size()) < maxLines) pushWord();
    if (!cur.empty() && static_cast<int>(out.size()) < maxLines) out.push_back(cur);
    return out;
}

inline void menu(const MenuView& v) {
    // Soft cinematic backdrop vignette behind the deck.
    rect(0, 0, static_cast<float>(W), static_cast<float>(H), 0x05030C, 0.46f);

    float w = std::min(u(1080), W * 0.94f);
    float h = std::min(u(648), H * 0.88f);
    float x = std::round((W - w) / 2.0f), y = std::round((H - h) / 2.0f);
    int iw = static_cast<int>(std::round(w)), ih = static_cast<int>(std::round(h));

    // Main Leonida Deck chassis.
    int bgId = deckBackdropTex(iw, ih);
    if (bgId >= 0) drawImage(bgId, x / W, y / H, static_cast<float>(iw) / W, static_cast<float>(ih) / H, 1.0f);
    else rect(x, y, w, h, kNight0, 0.94f);

    // Top spectrum ribbon (kisses the top-right chamfer seamlessly).
    float band = u(4);
    stripe(x + u(2), y + u(2), w - u(23), band);

    // ---- HEADER (74 px) ----
    float headH = u(74), pad = u(24);
    float hy = y + band + u(4);
    float lx = x + pad;
    lx += text("LISAN", lx, hy + u(10), u(36), BLACK_IT, kFlamingo, 1, 0, true, 40);
    lx += text(" // ", lx + u(4), hy + u(13), u(28), BLACK_IT, kAqua, 1, 0, false, 20);
    logo(lx + u(4), hy + u(13), u(33), kSand, false);
    text("LEONIDA MULTIPLAYER COMMAND DECK", x + pad + u(2), hy + u(48), u(13), BOLD, kMist, 0.85f, 0, false, 180);

    // Right side of header: F2 keycap + Live Connection Capsule.
    float rx = x + w - pad;
    if (!v.keyName.empty()) {
        float kw = measure(v.keyName, u(15), XBOLD, 60) + u(18);
        float kh = u(26);
        slant(rx - kw, hy + u(22), kw, kh, kMist2, 0.45f);
        text(v.keyName, rx - kw / 2.0f, hy + u(26), u(15), XBOLD, kSand, 1, 1, false, 60);
        rx -= kw + u(14);
    }
    {
        bool live = v.telem.online && v.telem.joined;
        bool trying = v.telem.online && !v.telem.joined;
        uint32_t stCol = live ? kOk : (trying ? kWarn : kMist);
        std::string stText = live ? ("ONLINE · " + std::to_string(std::max(0, v.telem.ping)) + " MS")
                           : trying ? "CONNECTING..." : "STORY / OFFLINE";
        float sw = measure(stText, u(15), XBOLD, 80) + u(38);
        float sh = u(28);
        rect(rx - sw, hy + u(21), sw, sh, kNight2, 0.92f);
        rect(rx - sw, hy + u(21), u(4), sh, stCol, 1.0f);
        float pulse = live ? 1.0f : (0.45f + 0.55f * std::fabs(std::sin(static_cast<float>(g_now % 1400) / 1400.f * 3.14159f)));
        dot(rx - sw + u(16), hy + u(35), u(8), stCol, pulse);
        text(stText, rx - u(12), hy + u(26), u(15), XBOLD, stCol, 1, 2, false, 80);
    }

    // Header divider.
    float bodyY = hy + headH;
    float footH = u(44);
    float bodyH = (y + h) - footH - bodyY;
    rect(x + u(16), bodyY, w - u(32), u(1), kMist2, 0.32f);

    // ---- 3-COLUMN BODY: LEFT RAIL | CENTER CONTROLS | RIGHT INSPECTOR ----
    bool hasTabs = !v.tabs.empty();
    float railW = hasTabs ? u(210) : 0.0f;
    float inspW = u(256);
    float gap = u(16);
    float railX = x + u(18);
    float mainX = railX + (hasTabs ? railW + gap : 0.0f);
    float mainW = w - u(36) - (hasTabs ? railW + gap : 0.0f) - inspW - gap;
    float inspX = mainX + mainW + gap;
    float colTop = bodyY + u(14);
    float colH = bodyH - u(24);

    // ---- LEFT CATEGORY RAIL ----
    if (hasTabs) {
        rect(railX, colTop, railW, colH, 0x070512, 0.50f);
        rect(railX + railW - u(1), colTop, u(1), colH, kMist2, 0.22f);
        text("MODULES", railX + u(14), colTop + u(10), u(13), BOLD, kMist2, 1, 0, false, 180);
        float ty = colTop + u(34);
        float tabH = u(54), tabGap = u(8);
        for (size_t i = 0; i < v.tabs.size(); ++i) {
            const MenuTab& t = v.tabs[i];
            bool act = static_cast<int>(i) == v.tab;
            float tx = railX + u(8), tw = railW - u(16);
            if (act) {
                int pid = deckGradientTex(2, static_cast<int>(std::round(tw)), static_cast<int>(std::round(tabH)));
                if (pid >= 0) drawImage(pid, tx / W, ty / H, tw / W, tabH / H, 1.0f);
                else rect(tx, ty, tw, tabH, kFlamingo, 0.9f);
            } else {
                rect(tx, ty, tw, tabH, kNight2, 0.48f);
                rect(tx, ty, u(3), tabH, kMist2, 0.35f);
            }
            int iconSz = static_cast<int>(std::round(u(22)));
            int ic = deckIconTex(t.icon, iconSz, act ? kSand : kMist);
            if (ic >= 0) drawImage(ic, (tx + u(14)) / W, (ty + (tabH - iconSz) / 2.0f) / H,
                                   static_cast<float>(iconSz) / W, static_cast<float>(iconSz) / H, 1.0f);
            text(upper(t.label), tx + u(46), ty + u(13), u(19), act ? BLACK_IT : BOLD, act ? kSand : 0xD4CCE6, 1, 0, act, 50);
            char cnt[16];
            snprintf(cnt, sizeof cnt, "%02d ITEMS", t.count);
            text(cnt, tx + u(46), ty + u(34), u(11), SEMI, act ? kNight0 : kMist2, act ? 0.85f : 0.9f, 0, false, 100);
            ty += tabH + tabGap;
        }
        // Bottom tab switcher badge.
        float hintY = colTop + colH - u(44);
        rect(railX + u(10), hintY, railW - u(20), u(34), kNight2, 0.55f);
        rect(railX + u(10), hintY, u(3), u(34), kAqua, 0.9f);
        text("L1 / R1  OR  Q / E", railX + u(22), hintY + u(5), u(13), XBOLD, kAqua, 1, 0, false, 80);
        text("SWITCH MODULE", railX + u(22), hintY + u(19), u(11), SEMI, kMist, 1, 0, false, 120);
    }

    // ---- CENTER CONTROLS CANVAS ----
    {
        std::string catTitle = hasTabs && v.tab >= 0 && v.tab < static_cast<int>(v.tabs.size())
                                   ? upper(v.tabs[v.tab].label) : upper(v.title);
        text(catTitle, mainX + u(4), colTop + u(2), u(28), BLACK_IT, kSand, 1, 0, false, 40);
        char counter[32];
        snprintf(counter, sizeof counter, "%02d / %02d", v.rows.empty() ? 0 : v.sel + 1, static_cast<int>(v.rows.size()));
        text(counter, mainX + mainW - u(6), colTop + u(10), u(16), XBOLD, kAqua, 1, 2, false, 100);
        // Thin accent rule under category header.
        rect(mainX + u(4), colTop + u(38), u(56), u(3), kFlamingo, 1.0f);
        rect(mainX + u(64), colTop + u(38), mainW - u(68), u(1), kMist2, 0.28f);

        float listY = colTop + u(50);
        float listH = colH - u(54);
        float rowH = u(50), rowGap = u(6);
        int maxVis = std::max(1, static_cast<int>((listH + rowGap) / (rowH + rowGap)));
        int total = static_cast<int>(v.rows.size());
        int start = 0;
        if (total > maxVis) {
            start = std::clamp(v.sel - maxVis / 2, 0, total - maxVis);
        }
        int end = std::min(total, start + maxVis);

        float ry = listY;
        for (int i = start; i < end; ++i) {
            const MenuRow& r = v.rows[i];
            bool on = i == v.sel;
            float cy = ry + rowH / 2.0f;
            if (on) {
                int fid = deckGradientTex(3, static_cast<int>(std::round(mainW)), static_cast<int>(std::round(rowH)));
                if (fid >= 0) drawImage(fid, mainX / W, ry / H, mainW / W, rowH / H, 1.0f);
                else {
                    rect(mainX, ry, mainW, rowH, kFlamingo, 0.22f);
                    rect(mainX, ry, u(4), rowH, kFlamingo, 1.0f);
                }
            } else {
                rect(mainX, ry, mainW, rowH, kNight2, (i % 2 == 0) ? 0.42f : 0.28f);
            }

            // Control label.
            text(r.label, mainX + u(18), cy - u(20) * 0.62f, u(20), on ? BOLD : SEMI, on ? kSand : 0xD6CFE8, 1, 0, on);

            // Control value / interactive widget (right-aligned).
            float vx = mainX + mainW - u(16);
            if (r.meter >= 0) {
                float mw = u(230), mh = u(14);
                meterBar(vx - mw, cy - mh / 2.0f, mw, mh, r.meter, r.mark);
            } else if (r.button) {
                std::string lbl = upper(r.value);
                float bw = std::max(u(126), measure(lbl, u(15), XBOLD, 80) + u(34));
                float bh = u(30);
                if (on || r.accentButton) {
                    int bid = deckGradientTex(4, static_cast<int>(std::round(bw)), static_cast<int>(std::round(bh)));
                    if (bid >= 0) drawImage(bid, (vx - bw) / W, (cy - bh / 2.0f) / H, bw / W, bh / H, on ? 1.0f : 0.82f);
                    else slant(vx - bw, cy - bh / 2.0f, bw, bh, kFlamingo, on ? 1.0f : 0.8f);
                } else {
                    slant(vx - bw, cy - bh / 2.0f, bw, bh, kNight2, 0.95f);
                    rect(vx - bw + u(6), cy + bh / 2.0f - u(2), bw - u(12), u(2), kAqua, 0.7f);
                }
                text(lbl, vx - bw / 2.0f, cy - u(15) * 0.62f, u(15), XBOLD, kSand, 1, 1, false, 80);
            } else if (r.toggle >= 0) {
                float tw = u(50), th = u(24);
                int sid = deckSwitchTex(static_cast<int>(std::round(tw)), static_cast<int>(std::round(th)), r.toggle != 0, on);
                if (sid >= 0) drawImage(sid, (vx - tw) / W, (cy - th / 2.0f) / H, tw / W, th / H, 1.0f);
                else rect(vx - tw, cy - th / 2.0f, tw, th, r.toggle ? kOk : kMist2, 0.9f);
                text(r.toggle ? "ON" : "OFF", vx - tw - u(12), cy - u(15) * 0.62f, u(15), XBOLD, r.toggle ? kOk : kMist, 1, 2, false, 90);
            } else if (r.level >= 0) {
                // Neon gradient slider bar + crisp value readout.
                float barW = u(132), barH = u(7);
                float valW = measure(r.value, u(18), XBOLD, 20);
                if (on) {
                    text("›", vx, cy - u(21) * 0.66f, u(21), BOLD, kFlamingo, 1, 2, false);
                    vx -= u(14);
                }
                text(r.value, vx, cy - u(18) * 0.62f, u(18), XBOLD, on ? kSun : kSand, 1, 2, false, 20);
                float bx = vx - std::max(valW, u(56)) - u(14) - barW;
                rect(bx, cy - barH / 2.0f, barW, barH, 0xFFFFFF, 0.14f);
                float fillW = std::round(barW * std::clamp(r.level, 0.0f, 1.0f));
                if (fillW >= 2.0f) {
                    int gid = deckGradientTex(5, static_cast<int>(std::round(fillW)), static_cast<int>(std::round(barH)));
                    if (gid >= 0) drawImage(gid, bx / W, (cy - barH / 2.0f) / H, fillW / W, barH / H, 1.0f);
                    else rect(bx, cy - barH / 2.0f, fillW, barH, on ? kFlamingo : kAqua, 1.0f);
                }
                // Bright thumb pip.
                rect(bx + fillW - u(2), cy - barH / 2.0f - u(3), u(4), barH + u(6), on ? kSand : kAqua, 1.0f);
                if (on) text("‹", bx - u(8), cy - u(21) * 0.66f, u(21), BOLD, kFlamingo, 1, 2, false);
            } else {
                // Choice carousel.
                float vw = measure(r.value, u(18), BOLD, 20);
                if (on) {
                    text("›", vx, cy - u(21) * 0.66f, u(21), BOLD, kFlamingo, 1, 2, false);
                    vx -= u(16);
                }
                text(r.value, vx, cy - u(18) * 0.62f, u(18), BOLD, on ? kSun : kSand, 1, 2, false, 20);
                if (on) text("‹", vx - vw - u(10), cy - u(21) * 0.66f, u(21), BOLD, kFlamingo, 1, 2, false);
            }
            ry += rowH + rowGap;
        }
        // Subtle scroll indicator aligned exactly to the visible rows.
        if (total > maxVis) {
            float visH = maxVis * (rowH + rowGap) - rowGap;
            float barX = mainX + mainW + u(6);
            rect(barX, listY, u(3), visH, 0xFFFFFF, 0.10f);
            float thumbH = std::max(u(28), visH * static_cast<float>(maxVis) / static_cast<float>(total));
            float thumbY = listY + (visH - thumbH) * static_cast<float>(start) / static_cast<float>(std::max(1, total - maxVis));
            rect(barX, thumbY, u(3), thumbH, kFlamingo, 0.9f);
        }
    }

    // ---- RIGHT LIVE INSPECTOR & TELEMETRY COLUMN ----
    {
        // Card 1: Live Session Telemetry.
        float c1H = u(232);
        rect(inspX, colTop, inspW, c1H, 0x070512, 0.62f);
        rect(inspX, colTop, inspW, u(2), kAqua, 0.9f);
        text("LIVE TELEMETRY", inspX + u(14), colTop + u(10), u(14), XBOLD, kAqua, 1, 0, false, 150);

        auto kv = [&](float rowY, const char* k, const std::string& val, uint32_t vc) {
            text(k, inspX + u(14), rowY, u(14), SEMI, kMist, 1, 0, false, 80);
            std::string trimmed = val;
            while (trimmed.size() > 4 && plainMeasure(trimmed, u(14)) > inspW - u(105)) trimmed.pop_back();
            text(trimmed, inspX + inspW - u(14), rowY, u(15), BOLD, vc, 1, 2, false, 30);
        };
        float ky = colTop + u(40), kstep = u(30);
        kv(ky, "SERVER", v.telem.server.empty() ? "LOCAL" : v.telem.server, kSand); ky += kstep;
        kv(ky, "PLAYERS", std::to_string(v.telem.players) + (v.telem.players == 1 ? " NEAR" : " ONLINE"), kAqua); ky += kstep;
        kv(ky, "PING", v.telem.ping >= 0 ? (std::to_string(v.telem.ping) + " MS") : "—",
           v.telem.ping >= 0 ? pingColour(v.telem.ping) : kMist2); ky += kstep;
        kv(ky, "TRAFFIC", std::to_string(v.telem.traffic) + "%", kSun); ky += kstep;
        kv(ky, "PVP RULE", upper(v.telem.pvpRule), v.telem.pvpRule == "OFF" ? kMist : kFlamingo); ky += kstep;
        kv(ky, "SYNC LOOKS", upper(v.telem.lookSync), kOk);

        // Card 2: Selected Control Detail Inspector.
        float c2Y = colTop + c1H + u(14);
        float c2H = colH - c1H - u(14);
        rect(inspX, c2Y, inspW, c2H, 0x070512, 0.62f);
        rect(inspX, c2Y, inspW, u(2), kFlamingo, 0.9f);
        text("INSPECTOR", inspX + u(14), c2Y + u(10), u(14), XBOLD, kFlamingo, 1, 0, false, 150);
        if (v.sel >= 0 && v.sel < static_cast<int>(v.rows.size())) {
            const MenuRow& sr = v.rows[v.sel];
            text(upper(sr.label), inspX + u(14), c2Y + u(38), u(21), BLACK_IT, kSand, 1, 0, false, 30);
            std::string curVal = sr.toggle >= 0 ? (sr.toggle ? "ENABLED" : "DISABLED")
                               : sr.meter >= 0 ? "LIVE INPUT"
                               : upper(sr.value);
            if (!curVal.empty()) {
                float cw = measure(curVal, u(13), XBOLD, 80) + u(16);
                rect(inspX + u(14), c2Y + u(68), cw, u(22), kNight2, 0.95f);
                rect(inspX + u(14), c2Y + u(68), u(3), u(22), kSun, 1.0f);
                text(curVal, inspX + u(22), c2Y + u(71), u(13), XBOLD, kSun, 1, 0, false, 80);
            }
            if (!sr.hint.empty()) {
                auto lines = wrapPlain(sr.hint, u(15), inspW - u(28), 6);
                float dy = c2Y + u(104);
                for (auto& ln : lines) {
                    plain(ln, inspX + u(14), dy, u(15), kMist, 0.95f);
                    dy += u(21);
                }
            }
        }
    }

    // ---- FOOTER BAR ----
    float fy = y + h - footH;
    rect(x + u(16), fy, w - u(32), u(1), kMist2, 0.30f);
    float fx = x + pad;
    auto keyChip = [&](const char* k, const char* desc) {
        float kw = measure(k, u(12), XBOLD, 50) + u(12);
        rect(fx, fy + u(12), kw, u(20), kNight2, 0.95f);
        rect(fx, fy + u(12), kw, u(2), kAqua, 0.8f);
        text(k, fx + kw / 2.0f, fy + u(15), u(12), XBOLD, kSand, 1, 1, false, 50);
        fx += kw + u(7);
        fx += text(desc, fx, fy + u(15), u(13), SEMI, kMist, 1, 0, false, 80) + u(18);
    };
    keyChip("L1/R1 · Q/E", "TABS");
    keyChip("D-PAD · ↑↓", "MOVE");
    keyChip("←→ · ✕", "ADJUST");
    keyChip("○ · ESC", "CLOSE");

    if (!v.status.empty()) {
        std::string st = upper(v.status);
        float sw = measure(st, u(14), XBOLD, 100) + u(24);
        slant(x + w - pad - sw, fy + u(10), sw, u(24), kOk, 0.92f);
        text(st, x + w - pad - sw / 2.0f, fy + u(13), u(14), XBOLD, kNight0, 1, 1, false, 100);
    }
}

}  // namespace kit
