// ui_preview: draws VI:MP's in-game interface (ui_kit.h) on a picture, without the game.
//
//   ui_preview <background.jpg> <out.png> [width height] [scene]
//
// It stands in for ViceHook's overlay: rectangles, Segoe UI text and images, painted with GDI+ in the same
// order. Scenes: 0 everything (every part with sample players), 1 joining, 2 no answer, 4 the settings menu,
// 5 voice (we talk, two others talk), 6 the menu's voice rows, 7 voice problems (no reply, silent microphone).
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

void drawRect(float x, float y, float w, float h, uint32_t rgba);
void drawText(const char* utf8, float x, float y, float size, uint32_t rgba, int align);
int createTexture(const char* utf8Path);
void drawImage(int texture, float x, float y, float w, float h, float opacity);

#include "ui_kit.h"

namespace {
Gdiplus::Graphics* g_out = nullptr;
int g_w = 1920, g_h = 1080;
std::vector<Gdiplus::Bitmap*> g_tex;
Gdiplus::Color colour(uint32_t c) { return Gdiplus::Color(c & 0xFF, (c >> 24) & 0xFF, (c >> 16) & 0xFF, (c >> 8) & 0xFF); }
}  // namespace

void drawRect(float x, float y, float w, float h, uint32_t rgba) {
    Gdiplus::SolidBrush b(colour(rgba));
    g_out->FillRectangle(&b, x * g_w, y * g_h, w * g_w, h * g_h);
}
void drawText(const char* utf8, float x, float y, float size, uint32_t rgba, int) {
    Gdiplus::Font f(L"Segoe UI", size * g_h, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush b(colour(rgba));
    std::wstring w = kit::wide(utf8);
    g_out->DrawString(w.c_str(), -1, &f, Gdiplus::PointF(x * g_w, y * g_h), &b);
}
int createTexture(const char* utf8Path) {
    g_tex.push_back(Gdiplus::Bitmap::FromFile(kit::wide(utf8Path).c_str()));
    return static_cast<int>(g_tex.size()) - 1;
}
void drawImage(int t, float x, float y, float w, float h, float opacity) {
    if (t < 0 || t >= static_cast<int>(g_tex.size())) return;
    Gdiplus::ColorMatrix m = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, opacity, 0}, {0, 0, 0, 0, 1}}};
    Gdiplus::ImageAttributes at;
    at.SetColorMatrix(&m);
    Gdiplus::Bitmap* b = g_tex[t];
    g_out->DrawImage(b, Gdiplus::RectF(x * g_w, y * g_h, w * g_w, h * g_h), 0, 0, static_cast<Gdiplus::REAL>(b->GetWidth()),
                     static_cast<Gdiplus::REAL>(b->GetHeight()), Gdiplus::UnitPixel, &at);
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) { fwprintf(stderr, L"ui_preview <background> <out.png> [width height] [scene]\n"); return 2; }
    if (argc >= 5) { g_w = _wtoi(argv[3]); g_h = _wtoi(argv[4]); }
    int scene = argc >= 6 ? _wtoi(argv[5]) : 0;
    kit::g_log = [](const char* s) { fprintf(stderr, "%s\n", s); };
    if (!kit::init()) return 1;
    Gdiplus::Bitmap canvas(g_w, g_h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&canvas);
    g_out = &g;
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    {
        Gdiplus::Bitmap back(argv[1]);
        if (back.GetLastStatus() == Gdiplus::Ok) g.DrawImage(&back, 0, 0, g_w, g_h);
        else g.Clear(Gdiplus::Color(255, 60, 90, 120));
    }
    g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    using namespace kit;
    // Two passes: the first one renders the textures (a few per frame), as the first frames of a game would.
    for (int pass = 0; pass < 12; ++pass) {
        if (pass) {
            Gdiplus::Bitmap back(argv[1]);
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            if (back.GetLastStatus() == Gdiplus::Ok) g.DrawImage(&back, 0, 0, g_w, g_h);
            else g.Clear(Gdiplus::Color(255, 60, 90, 120));
            g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
        }
        begin(g_w, g_h, 1.0f, 100000);
        float sx = g_w / 1920.f, sy = g_h / 1080.f;
        if (scene == 0) {
            TagView c{"Sofia", "down", kDanger, true, 0, 62, 1240 * sx, 545 * sy, 0.78f, 0.85f};
            TagView a{"Lucia", "", kSand, false, 0.82f, 4, 606 * sx, 262 * sy, 1, 1};
            TagView b{"Mateo", "armed", kSunset, false, 0.46f, 5, 700 * sx, 156 * sy, 1, 1};
            tag(c); tag(a); tag(b);
            std::vector<RowView> rows = {
                {"Alex", "you", kSun, false, true, 1.0f, -1}, {"Lucia", "", kOk, false, false, 0.82f, 4},
                {"Mateo", "armed", kSunset, false, false, 0.46f, 5}, {"Tomas R.", "driving", kOk, false, false, 1.0f, 38},
                {"Sofia", "down", kDanger, true, false, 0, 62}, {"TheLongestPlayerNameInLeonida", "passenger", kOk, false, false, 0.64f, 1200}};
            playerList(rows, 42, "PLAYERS", "5 near", "F3");
            if (pass == 0) {
                g_notices.clear(); g_chat.clear();
                notify("Vale", "left", kMist);
                notify("", "Unstable connection · 212 ms", kWarn);
                notify("Tomas R.", "is near", kAqua);
                for (auto& n : g_notices) n.born = g_now - 1000;
                chatLine("", "Tomas R. joined the server", kMist);
                chatLine("Lucia", "heading to the port, race at 10", kAqua);
                chatLine("Mateo", "coming, can someone pick me up", kSunset);
                chatLine("Tomas R.", "on my way, I am in Ocean Beach", kFlamingo);
            }
            notices();
            chat(true, "give me 2 min");
            badge({1, "Leonida Roleplay", "Alex", "", 38});
        } else if (scene == 8 || scene == 9) {  // robberies: asked (8), police (9)
            badge({1, "Leonida Roleplay", "Alex", "", 38});
            HeistView v;
            v.head = scene == 8 ? "ROBBERY IN PROGRESS" : "POLICE";
            v.line = scene == 8 ? "Corner shop" : "Rosa is on the run: catch them";
            v.right = scene == 8 ? "$1,240" : "$12,500";
            v.colour = scene == 8 ? kWarn : 0x5AA2FFu;
            v.bar = scene == 8 ? -1.0f : 0.3f;
            heistPanel(v);
            heistMark(0.7f, 0.4f, scene == 8 ? 0 : 1, "320 m", v.colour);
            float used = heistPrompt(0, "HOLD D-PAD RIGHT", "HELP THEM ROB", 0.5f, kFlamingo);
            heistPrompt(used, "HOLD D-PAD LEFT", "RESPOND AS POLICE", 0, 0x5AA2FFu);
        } else if (scene == 4 || scene == 10) {  // 10: being moved, at the left
            // Leonida Deck F2 mod menu preview (Session + HUD + Voice).
            playerList({{"Alex", "you", kSun, false, true, 1.0f, -1}, {"SoloKing", "driving", kOk, false, false, 0.92f, 48}}, 0, "PLAYERS", "1 near", "F3");
            badge({1, "Leonida Online", "Alex", "", 18});
            MenuView v;
            v.keyName = "F2";
            v.tab = 0;
            v.sel = 0;
            if (scene == 10) v.px = 0, v.py = 0.2f, v.moving = true;
            v.telem = {true, true, "mods-and-perf:7788", 18, 2, 40, "ON", "OUTFIT + PAINT"};
            v.tabs = {{"Session", 0, 6}, {"Streets", 1, 5}, {"Combat", 2, 6}, {"HUD", 3, 9}, {"Voice", 4, 9}};
            v.rows = {{"Session", "Multiplayer session", "Leave server", "Connect to your multiplayer server or return smoothly to single-player story without restarting the game.", -1, -1, -1, -1, true, true},
                      {"Session", "Auto-join on startup", "", "When Off, the game opens in single player until you press Join Server here.", 1},
                      {"Session", "Spawn a vehicle", "Spawn car", "Spawns a clean ride right in front of you and puts you at the wheel (same as typing /car).", -1, -1, -1, -1, true, false},
                      {"Session", "Ride with friend", "Hop in", "Seats you in the passenger seat of your nearest friend's car without pulling them out.", -1, -1, -1, -1, true, false},
                      {"Session", "Teleport to friend", "Go to friend", "Warps you directly to your friend's location (same as typing /tp).", -1, -1, -1, -1, true, false},
                      {"Session", "Bring friend here", "Bring friend", "Brings your friend straight to your spot (same as typing /bring).", -1, -1, -1, -1, true, false}};
            menu(v);
        } else if (scene == 5 || scene == 7) {
            TagView a{"Lucia", "", kSand, false, 0.82f, 4, 606 * sx, 262 * sy, 1, 1};
            a.talking = scene == 5;
            TagView b{"Mateo", "armed", kSunset, false, 0.46f, 9, 1100 * sx, 300 * sy, 0.9f, 1};
            b.talking = scene == 5;
            tag(a); tag(b);
            std::vector<RowView> rows = {{"Alex", "you", kSun, false, true, 1.0f, -1}, {"Lucia", "", kOk, false, false, 0.82f, 4},
                                         {"Mateo", "armed", kSunset, false, false, 0.46f, 9}};
            rows[0].talking = true;
            rows[1].talking = rows[2].talking = scene == 5;
            playerList(rows, 0, "PLAYERS", "2 near", "F3");
            badge({1, "Leonida Roleplay", "Alex", "", 38});
            VoiceView v;
            v.talking = true;
            v.level = scene == 5 ? 0.12f : 0.0f;
            if (scene == 5) {
                v.status = "HEARD BY 2 PLAYERS";
                v.talkers = {"Lucia", "Mateo"};
            } else {
                v.status = "NO REPLY FROM THE SERVER";
                v.statusColour = kDanger;
                v.warn = "THE MICROPHONE HEARS NOTHING";
            }
            voiceHud(v);
        } else if (scene == 6) {
            badge({1, "Leonida Roleplay", "Alex", "", 38});
            VoiceView idle;
            idle.idle = "PUSH N TO TALK";
            idle.warn = "YOU HEAR YOURSELF (SETTINGS)";
            voiceHud(idle);
            MenuView v;
            v.keyName = "F2";
            v.tab = 4;
            v.sel = 6;
            v.telem = {true, true, "mods-and-perf:7788", 18, 2, 40, "ON", "OUTFIT + PAINT"};
            v.tabs = {{"Session", 0, 6}, {"Streets", 1, 5}, {"Combat", 2, 6}, {"HUD", 3, 9}, {"Voice", 4, 9}};
            v.rows = {{"Voice", "Voice chat", "", "Turns proximity voice chat on or off.", 1},
                      {"Voice", "Talk mode", "Push to talk", "Push to talk: hold N. Open mic transmits automatically above threshold."},
                      {"Voice", "Voice volume", "100%", "Controls how loud other players' voices are.", -1, 4 / 7.f},
                      {"Voice", "Microphone gain", "100%", "Boosts or lowers your voice volume for other players.", -1, 0.4f},
                      {"Voice", "Microphone", "DualSense Wireless Controller", "Where your voice comes from."},
                      {"Voice", "Speakers or headphones", "G435 Wireless Gaming Headset", "Where the others' voices play."},
                      {"Voice", "Live microphone level", "", "Speak to test your mic. The white marker shows where open microphone triggers.", -1, -1, 0.62f, 0.45f},
                      {"Voice", "Hear yourself", "", "Play your microphone back into your headset.", 1},
                      {"Voice", "Test speakers", "Play chime", "Plays a quick two-note chime.", -1, -1, -1, -1, true}};
            menu(v);
        } else {
            playerList({}, 0, "PLAYERS", "0 near", "F3");
            badge({scene == 1 ? 0 : (scene == 2 ? 2 : 3), "190.12.44.7:7788", "Alex", "server full", 0});
        }
    }
    CLSID png = kit::g_png;
    bool ok = canvas.Save(argv[2], &png, nullptr) == Gdiplus::Ok;
    printf("%s: %d textures\n", ok ? "saved" : "could not save", kit::g_textures);
    return ok ? 0 : 1;
}
