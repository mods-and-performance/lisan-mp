// settings.h: the in-game settings menu, and settings that change while playing.
//
// menu_key (F2 by default; Esc is the game's own menu) opens it: up and down choose a row, left and right
// (or Enter) change it, Esc or menu_key close it. A pad works too: the D-pad, A and B. A change shows at
// once and is written to vimp.ini.
//
// The voice rows pick the microphone and the speakers (Windows' list, read again each time the menu opens),
// show the microphone's level live, let you hear yourself and play a test chime: no server needed.
//
// vimp.ini is also watched: when another program changes it (the launcher's Settings, or an editor), the
// rows' keys that changed are applied while playing.
//
// Included by vimp.cpp inside its anonymous namespace, after ui.h (it uses g_cfg, g_voice, voiceStart, ui::).
#pragma once

#ifndef VH_BLOCK_PAD_ALL
#define VH_BLOCK_PAD_ALL 16  // older ViceHook SDK headers (the repo build of ViceHook.dll has it)
#endif

#include "menu_game.h"
#include "autoplace.h"

namespace settings {

struct Choice { std::string value, label; };

struct Opt {
    const char* key;
    const char* group;
    const char* label;
    const char* hint;
    std::vector<Choice> choices;
    bool toggle = false;  // choices are {"1", "0"}: drawn as a switch
    bool level = false;   // choices are numbers in order: drawn with a bar
    std::function<std::string()> get;
    std::function<void(const std::string&)> set;
    bool transient = false;                // not kept in vimp.ini (a test or action)
    bool button = false;                   // choices[0].label on a button; Enter or a side presses it
    bool accentButton = false;             // hero flamingo-sunset button
    bool emptyIsValue = false;             // "" is a value ("Windows default"), not "not in vimp.ini"
    std::function<float()> meter, mark;    // a live meter instead of the value, and its tick
    std::function<void(Opt&)> refresh;     // fills `choices` again when the menu opens
    std::function<std::string()> statusMsg;// optional toast text on button press
};

std::string num(float v) {
    char b[32];
    snprintf(b, sizeof b, "%g", v);
    return b;
}

// Numbers as choices: `label` makes each one's label ("50 m", "125%").
std::vector<Choice> numbers(std::initializer_list<float> vs, const std::function<std::string(float)>& label) {
    std::vector<Choice> out;
    for (float v : vs) out.push_back({num(v), label(v)});
    return out;
}

std::string percent(float v) { return std::to_string(static_cast<int>(std::lround(v * 100))) + "%"; }
std::string metresLabel(float v) { return std::to_string(static_cast<int>(v)) + " m"; }
std::string msLabel(float v) {
    int ms = static_cast<int>(std::lround(v));
    return ms == 0 ? "0 ms (as reported)" : (ms > 0 ? "+" : "") + std::to_string(ms) + " ms";
}

Opt toggle(const char* key, const char* group, const char* label, const char* hint, bool* flag,
           std::function<void(bool)> after = nullptr) {
    Opt o{key, group, label, hint, {{"1", "On"}, {"0", "Off"}}, true, false};
    o.get = [flag] { return std::string(*flag ? "1" : "0"); };
    o.set = [flag, after](const std::string& v) {
        *flag = v != "0";
        if (after) after(*flag);
    };
    return o;
}

Opt number(const char* key, const char* group, const char* label, const char* hint, float* value, std::vector<Choice> choices,
           std::function<void(float)> after = nullptr) {
    Opt o{key, group, label, hint, std::move(choices), false, true};
    o.get = [value] { return num(*value); };
    o.set = [value, after](const std::string& v) {
        *value = static_cast<float>(std::atof(v.c_str()));
        if (after) after(*value);
    };
    return o;
}

std::string keyName(int vk) {
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::string(1, static_cast<char>(vk));
    if (vk == VK_CAPITAL) return "CAPS LOCK";
    if (vk == VK_LMENU) return "LEFT ALT";
    return "key " + std::to_string(vk);
}

// A device's name, short enough for the menu.
std::string shortName(const std::string& n, size_t max = 34) {
    std::wstring w = kit::wide(n);
    if (w.size() <= max) return n;
    return kit::narrow(w.substr(0, max - 1)) + "…";
}

// Microphone or speakers: "" is Windows' default; a device no longer there stays a choice until changed.
Opt device(const char* key, const char* label, const char* hint, bool mic) {
    Opt o{key, "Voice", label, hint, {{"", "Windows default"}}, false, false};
    o.emptyIsValue = true;
    o.get = [mic] { return mic ? g_cfg.voiceIn : g_cfg.voiceOut; };
    o.set = [mic](const std::string& v) {
        (mic ? g_cfg.voiceIn : g_cfg.voiceOut) = v;
        g_voice.setDevices(g_cfg.voiceIn, g_cfg.voiceOut);
        if (g_voiceOn) voice::restartDevices();
    };
    o.refresh = [mic](Opt& self) {
        std::vector<voice::Device> list = voice::devices(mic);
        std::string def = "Windows default";
        for (auto& d : list)
            if (d.isDefault) def = "Default: " + d.name;
        self.choices = {{"", shortName(def)}};
        bool have = false;
        std::string cur = self.get();
        for (auto& d : list) {
            self.choices.push_back({d.id, shortName(d.name)});
            have = have || d.id == cur;
        }
        if (!cur.empty() && !have) self.choices.push_back({cur, "Not connected"});
    };
    return o;
}

void voiceRows(std::vector<Opt>& o) {
    o.push_back(device("voice_input_device", "Microphone", "Where your voice comes from. Default follows Windows.", true));
    o.push_back(device("voice_output_device", "Speakers or headphones", "Where the others' voices play. Default follows Windows.", false));
    {
        Opt m{"mic_level", "Voice", "Live microphone level", "Speak to test your mic. The white marker shows where open microphone triggers.", {{"", ""}}, false, false};
        m.transient = true;
        m.get = [] { return std::string(); };
        m.set = [](const std::string&) {};
        m.meter = [] { return g_voiceOn ? kit::micMeter(g_voice.micLevel.load()) : 0.0f; };
        m.mark = [] { return g_cfg.voiceOpen ? kit::micMeter(g_cfg.vadLevel) : -1.0f; };
        o.push_back(m);
    }
    {
        Opt h{"hear_myself", "Voice", "Hear yourself", "Play your microphone back into your headset so you can tune gain. Turns off automatically when the menu closes.",
              {{"1", "On"}, {"0", "Off"}}, true, false};
        h.transient = true;
        h.get = [] { return std::string(g_voice.monitor.load() ? "1" : "0"); };
        h.set = [](const std::string& v) { g_voice.monitor = v != "0"; };
        o.push_back(h);
    }
    {
        Opt t{"test_sound", "Voice", "Test speakers", "Plays a quick two-note chime through your chosen output device.", {{"play", "Play chime"}}, false, false};
        t.transient = true;
        t.button = true;
        t.get = [] { return std::string("play"); };
        t.set = [](const std::string&) { g_voice.testSound(); };
        t.statusMsg = [] { return std::string("Playing chime"); };
        o.push_back(t);
    }
}

Opt actionBtn(const char* key, const char* group, const char* label, const char* btnLabel, const char* hint,
              std::function<void()> run, std::function<std::string()> toast = nullptr, bool accent = false) {
    Opt o{key, group, label, hint, {{"go", btnLabel}}, false, false};
    o.transient = true;
    o.button = true;
    o.accentButton = accent;
    o.get = [] { return std::string("go"); };
    o.set = [run](const std::string&) { run(); };
    o.statusMsg = std::move(toast);
    return o;
}

void startMoving();

std::vector<Opt>& opts() {
    static std::vector<Opt> o;
    if (!o.empty()) return o;

    // ---- TAB 0: SESSION ----
    {
        Opt j = actionBtn(
            "online", "Session", "Multiplayer session", "Join server",
            "Connect to your multiplayer server or return smoothly to single-player story without restarting the game.",
            [] {
                // Leaving takes a second press: this is the first row, and one press too many left the server.
                static uint64_t armed = 0;
                uint64_t t = nowMs();
                if (g_online && t - armed > 4000) return void(armed = t);
                armed = 0;
                g_onlineAsk = g_online ? 0 : 1;
            },
            [] { return std::string(g_onlineAsk == 1 ? "Joining server" : g_onlineAsk == 0 ? "Leaving server" : "Press again to leave"); }, true);
        o.push_back(j);
    }
    if (g_cfg.dev) o.push_back(actionBtn(
        "resmon", "HUD", "Resource monitor", "Toggle",
        "Show the five busiest Lua resources and their average and peak frame times (/resmon).",
        [] { menuChatCmd("/resmon"); }, [] { return std::string("Resource monitor toggled"); }));
    o.push_back(toggle("autojoin", "Session", "Auto-join on startup",
                       "When Off, the game opens in single player until you press Join Server here.", &g_autojoin));
    o.push_back(actionBtn(
        "quick_car", "Session", "Spawn a vehicle", "Spawn car",
        "Spawns a clean ride right in front of you and puts you at the wheel (same as typing /car).",
        [] { menuSpawnCar(); }, [] { return std::string("Spawning car"); }));
    o.push_back(actionBtn(
        "quick_ride", "Session", "Ride with friend", "Hop in",
        "Seats you in the passenger seat of your nearest friend's car without pulling them out (same as /ride).",
        [] { menuRideAlong(); }, [] { return std::string("Joining ride"); }));
    o.push_back(actionBtn(
        "quick_tp", "Session", "Teleport to friend", "Go to friend",
        "Warps you directly to your friend's location (same as typing /tp <name>).",
        [] {
            std::string who = menuNearestFriend();
            if (!who.empty()) menuChatCmd("/tp " + who);
        },
        [] { return menuNearestFriend().empty() ? std::string("No friend online") : std::string("Teleporting"); }));
    o.push_back(actionBtn(
        "quick_bring", "Session", "Bring friend here", "Bring friend",
        "Brings your friend straight to your spot (same as typing /bring).",
        [] { menuChatCmd("/bring"); }, [] { return std::string(g_myId >= 0 ? "Bring sent" : "Not connected: join the server first"); }));

    o.push_back(actionBtn(
        "rosa_drive", "Session", "Rosa drives", "Take the wheel",
        "Test player Rosa takes the wheel of your car once you get out. Then get in beside her. Set a marker on the map to say where.",
        [] { menuChatCmd("rosa drive"); }, [] { return std::string(g_myId >= 0 ? "Asked Rosa" : "Not connected: join the server first"); }));
    o.push_back(actionBtn(
        "rosa_stop", "Session", "Rosa stops", "Stop the car",
        "Rosa brakes and waits until you ask her to drive again.",
        [] { menuChatCmd("rosa stop"); }, [] { return std::string(g_myId >= 0 ? "Asked Rosa" : "Not connected: join the server first"); }));

    o.push_back(actionBtn(
        "rosa_out", "Session", "Rosa gets out", "Give me the wheel",
        "Rosa leaves the driver's seat, so you can drive the car yourself again.",
        [] { menuChatCmd("rosa out"); }, [] { return std::string(g_myId >= 0 ? "Asked Rosa" : "Not connected: join the server first"); }));

    // ---- TAB 1: STREETS ----
    {
        Opt l{"crowd_traffic", "Streets", "Traffic density",
              "Sets road traffic for everyone. Lowering traffic to 20-40% helps keep framerates smooth on lower-end PCs.",
              {{"0", "None"}, {"20", "20%"}, {"40", "40%"}, {"60", "60%"}, {"80", "80%"}, {"100", "100%"}}, false, true};
        l.transient = true;
        l.get = [] { return std::to_string(crowd::level(0)); };
        l.set = [](const std::string& v) { crowd::askLevel(0, std::atoi(v.c_str())); };
        o.push_back(l);
    }
    o.push_back(actionBtn(
        "quick_cop", "Streets", "Police duty", "Go on duty",
        "Join the police force to chase robbers in progress (same as /cop or holding D-pad Left).",
        [] { menuChatCmd("/cop"); }, [] { return std::string("Police duty"); }));
    o.push_back(actionBtn(
        "quick_patrol", "Streets", "Call patrol car", "Request cruiser",
        "Spawns a police cruiser on the nearest road while you are on police duty (same as /patrol).",
        [] { menuChatCmd("/patrol"); }, [] { return std::string("Cruiser requested"); }));
    o.push_back(actionBtn(
        "quick_quit_heist", "Streets", "Leave robbery / duty", "Stand down",
        "Leaves your current robbery crew or goes off police duty (same as /quit).",
        [] { menuChatCmd("/quit"); }, [] { return std::string("Stood down"); }));
    o.push_back(actionBtn(
        "quick_cash", "Streets", "Robbery earnings", "Check cash",
        "Shows your shared robbery cash balance in chat (same as /cash).",
        [] { menuChatCmd("/cash"); }, [] { return std::string("Checked cash"); }));

    o.push_back(toggle("share_stars", "Streets", "Shared wanted level",
                       "In a robbery, police after one of the crew come for you too when you are near them.", &g_cfg.shareStars));
    o.push_back(toggle("shared_police", "Streets", "Shared police (test)",
                       "Everyone in a robbery fights the same police. New: turn it on for every player, or leave it off.", &g_cfg.sharedPolice));

    // ---- TAB 2: COMBAT ----
    o.push_back(actionBtn(
        "pvp_passive", "Combat", "Passive mode", "Go passive",
        "Turns on passive protection so other players cannot hurt you and you cannot hurt them (same as /passive).",
        [] { menuChatCmd("/passive"); }, [] { return std::string("Passive requested"); }));
    o.push_back(actionBtn(
        "pvp_enable", "Combat", "Enable PvP", "Turn PvP on",
        "Leaves passive mode so you can fight other players again (same as /pvp).",
        [] { menuChatCmd("/pvp"); }, [] { return std::string("PvP requested"); }));
    o.push_back(toggle("damage_sync", "Combat", "Player damage sync",
                       "Reports your shots, punches and car rams on other players and applies incoming hits to you.",
                       &g_cfg.damageSync));
    o.push_back(toggle("death_sync", "Combat", "Death & respawn sync",
                       "Dead players fall and stay down until they respawn, then their copy comes back automatically.",
                       &g_cfg.deathSync));
    o.push_back(toggle("copy_target", "Combat", "Targetable players",
                       "Allows aiming and locking onto other players when server PvP is enabled.",
                       &g_cfg.copyTarget));
    {
        Opt mr{"melee_react", "Combat", "Melee hit feedback",
               "Adds a pain reaction and small knockback push when another player punches or strikes you.",
               {{"1", "On"}, {"0", "Off"}}, true, false};
        mr.get = [] { return std::string(g_cfg.meleeReact > 0 ? "1" : "0"); };
        mr.set = [](const std::string& v) { g_cfg.meleeReact = v != "0" ? 1 : 0; };
        o.push_back(mr);
    }

    // ---- TAB 3: HUD ----
    o.push_back(toggle("tags", "HUD", "Name tags", "Shows player names, health bars and distance over their heads.", &g_cfg.tags));
    o.push_back(toggle("map_friends", "HUD", "Friends on the map", "Marks online players on the minimap and pause map.", &g_cfg.mapFriends));
    o.push_back(toggle("share_marker", "HUD", "Share map marker", "Friends see the marker you set on the map, and you see theirs.",
                       &g_cfg.shareMarker));
    o.push_back(number("tag_range", "HUD", "Name tag distance", "Hides name tags for players beyond this distance.", &ui::s.tagRange,
                       numbers({50, 100, 150, 250, 500}, metresLabel)));
    o.push_back(number("tag_lead_ms", "HUD", "Name tag timing",
                       "Compensates camera lag: raise if tags trail behind players when turning, lower if they run ahead.",
                       &ui::s.leadMs, numbers({-100, -67, -33, 0, 17, 33, 50, 67, 100, 133}, msLabel)));
    o.push_back(toggle("players_list", "HUD", "Player list", "Shows the roster card at the top right (toggle anytime with F3).", &ui::s.list,
                       [](bool on) { if (on) ui::g_listShown = true; }));
    o.push_back(toggle("notices", "HUD", "Event notices", "Shows toast notifications when players join, arrive nearby or disconnect.",
                       &ui::s.notices));
    o.push_back(toggle("chat", "HUD", "Text chat", "Shows chat lines and enables pressing T to send messages and commands.", &ui::g_chatOn));
    o.push_back(number("ui_scale", "HUD", "Interface scale", "Scales the entire LISAN // VI:MP HUD and mod menu up or down.", &ui::s.scale,
                       numbers({0.75f, 0.9f, 1, 1.1f, 1.25f, 1.5f}, percent)));
    o.push_back(toggle("debug", "HUD", "Debug overlay", "Shows network diagnostics, entity positions and world markers (F11).",
                       &g_cfg.debug, [](bool on) { if (on) g_debugShown = true; }));

    o.push_back(actionBtn("move_menu", "HUD", "Menu position", "Move menu",
                          "Slide this menu to wherever you like. It stays there next time. Triangle or M does the same.", [] { startMoving(); },
                          [] { return std::string(); }));

    // ---- TAB 4: VOICE ----
    {
        Opt mode{"my_music", "Voice", "Car audio", "Game radio pauses your song. For My music, turn the car radio off and choose a music source.",
                 {{"0", "Game radio"}, {"1", "My music"}}};
        mode.get = [] { return std::string(g_cfg.myMusic ? "1" : "0"); };
        mode.set = [](const std::string& v) {
            g_cfg.myMusic = v == "1";
            if (g_cfg.myMusic && !g_cfg.musicFrom) ui::notice("My music", "Choose a music source below", kit::kIce);
        };
        o.push_back(mode);
    }
    {
        Opt m{"car_music", "Voice", "Music source",
              "Friends nearby hear your music. With a browser they hear every tab, including calls.",
              {{"0", "Off"}, {"1", "My phone"}, {"2", "Music app on this PC"}, {"3", "Music app or browser"}}, false, false};
        m.get = [] { return std::to_string(g_cfg.musicFrom); };
        m.set = [](const std::string& v) {
            int was = g_cfg.musicFrom;
            g_cfg.musicFrom = std::clamp(std::atoi(v.c_str()), 0, 3);
            if (g_cfg.musicFrom == phone::PC_BROWSER && was != phone::PC_BROWSER)
                ui::notice("Browser sound", "Friends nearby hear every tab, including calls", kit::kDanger);
        };
        o.push_back(m);
    }
    auto songButton = [&](const char* key, const char* label, const char* button, phone::Command cmd) {
        o.push_back(actionBtn(key, "Voice", label, button, "Controls the current PC music app or browser in the car.",
                              [] {}, [cmd] { return music::command(cmd); }));
    };
    songButton("music_toggle", "Playback", "Play / pause", phone::Command::Toggle);
    songButton("music_next", "Next song", "Next", phone::Command::Next);
    songButton("music_previous", "Previous song", "Previous", phone::Command::Previous);
    o.push_back(toggle("voice", "Voice", "Voice chat", "Turns proximity voice chat on or off.", &g_cfg.voice, [](bool on) {
        if (on && !g_voiceOn) voiceStart();
    }));
    {
        Opt m{"voice_mode", "Voice", "Talk mode", "", {{"ptt", "Push to talk"}, {"open", "Open microphone"}}, false, false};
        static std::string hint = "Push to talk: hold " + keyName(g_cfg.voiceKey) + ". Open mic transmits automatically above threshold.";
        m.hint = hint.c_str();
        m.get = [] { return std::string(g_cfg.voiceOpen ? "open" : "ptt"); };
        m.set = [](const std::string& v) { g_cfg.voiceOpen = v == "open"; };
        o.push_back(m);
    }
    o.push_back(number("voice_volume", "Voice", "Voice volume", "Controls how loud other players' voices are.", &g_cfg.voiceVolume,
                       numbers({0, 0.25f, 0.5f, 0.75f, 1, 1.25f, 1.5f, 2}, percent)));
    o.push_back(number("mic_gain", "Voice", "Microphone gain", "Boosts or lowers your voice volume for other players.", &g_cfg.micGain,
                       numbers({0.5f, 0.75f, 1, 1.5f, 2, 3}, percent)));
    o.push_back(number("music_volume", "Voice", "Friends' car music", "How loud other players' own music is.", &g_cfg.musicVolume,
                       numbers({0, 0.25f, 0.5f, 0.75f, 1, 1.5f}, percent)));
    voiceRows(o);
    o.push_back(actionBtn(
        "autoplace_sweep", "Session", "Autoplace world sweep", "Run sweep",
        "Dev only (dev=1): teleports an Ambrosia grid, collects door-like objects and map blips into autoplace_candidates.json beside vimp.asi.",
        [] { autoplace::requestSweep(); },
        [] { return std::string("Autoplace sweep queued — see vimp.log"); }));
    return o;
}

// The choice a value is: the same one, else the nearest number.
int indexOf(const Opt& o, const std::string& v) {
    for (size_t i = 0; i < o.choices.size(); ++i)
        if (o.choices[i].value == v) return static_cast<int>(i);
    if (!o.level) return 0;
    double x = std::atof(v.c_str()), best = 1e30;
    int at = 0;
    for (size_t i = 0; i < o.choices.size(); ++i) {
        double d = std::fabs(std::atof(o.choices[i].value.c_str()) - x);
        if (d < best) { best = d; at = static_cast<int>(i); }
    }
    return at;
}

// ---- vimp.ini ------------------------------------------------------------------------------------------
std::string iniPath() { return g_dir + "vimp.ini"; }
FILETIME g_seen{};                       // the file's time when we last read or wrote it
std::map<std::string, std::string> g_ini;  // what vimp.ini said for each row's key then
uint64_t g_lastCheck = 0;

bool fileTime(FILETIME& t) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExA(iniPath().c_str(), GetFileExInfoStandard, &d)) return false;
    t = d.ftLastWriteTime;
    return true;
}

// The file's own value (no VIMP_* here: this is what someone wrote in it); "" when the key is not there.
std::string fromFile(const char* key) {
    char buf[256];
    GetPrivateProfileStringA("vimp", key, "", buf, sizeof buf, iniPath().c_str());
    return buf;
}

void readAll() {
    fileTime(g_seen);
    for (auto& o : opts())
        if (!o.transient) g_ini[o.key] = fromFile(o.key);
}

// Sets key=value in the [vimp] section, keeping every other line (comments, order, and UTF-8 names as they are:
// WritePrivateProfileString would rewrite the file in the ANSI code page).
bool setKey(const std::string& path, const char* key, const std::string& value) {
    std::string text;
    if (FILE* f = _fsopen(path.c_str(), "rb", _SH_DENYNO)) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
        fclose(f);
    }
    std::vector<std::string> lines;
    for (size_t at = 0; at <= text.size();) {
        size_t nl = text.find('\n', at);
        std::string l = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
        if (nl == std::string::npos) break;
        at = nl + 1;
    }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    auto trim = [](std::string s) {
        size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    auto lower = [](std::string s) {
        for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    std::string line = std::string(key) + "=" + value;
    int start = -1, end = static_cast<int>(lines.size());
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        std::string t = trim(lines[i]);
        if (t.size() > 1 && t.front() == '[' && t.back() == ']') {
            if (start >= 0) { end = i; break; }
            if (lower(trim(t.substr(1, t.size() - 2))) == "vimp") start = i + 1;
        }
    }
    if (start < 0) {
        if (!lines.empty()) lines.push_back("");
        lines.push_back("[vimp]");
        lines.push_back(line);
    } else {
        int found = -1;
        for (int i = start; i < end; ++i) {
            std::string t = trim(lines[i]);
            if (t.empty() || t[0] == ';' || t[0] == '#') continue;
            size_t eq = t.find('=');
            if (eq != std::string::npos && lower(trim(t.substr(0, eq))) == lower(key)) { found = i; break; }
        }
        if (found >= 0) lines[found] = line;
        else {
            int at = end;
            while (at > start && trim(lines[at - 1]).empty()) --at;
            lines.insert(lines.begin() + at, line);
        }
    }
    std::string out;
    for (auto& l : lines) out += l + "\r\n";
    FILE* f = _fsopen(path.c_str(), "wb", _SH_DENYWR);
    if (!f) return false;
    bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
}

void write(const Opt& o, const std::string& v) {
    if (!strcmp(o.key, "car_music") || !strcmp(o.key, "my_music")) {
        if (!WritePrivateProfileStringA("vimp", o.key, v.c_str(), musicPrefs().c_str()))
            ui::notice("Music", "Could not save for next launch", kit::kDanger);
    }
    if (!setKey(iniPath(), o.key, v)) logf("settings: cannot write %s", iniPath().c_str());
    g_ini[o.key] = v;
    fileTime(g_seen);
}

std::string g_status;
uint64_t g_statusAt = 0;

// Once a second: if someone else changed vimp.ini, apply the keys that changed.
void watch(uint64_t now) {
    if (now - g_lastCheck < 1000) return;
    g_lastCheck = now;
    FILETIME t;
    if (!fileTime(t) || CompareFileTime(&t, &g_seen) == 0) return;
    g_seen = t;
    std::string changed;
    for (auto& o : opts()) {
        if (o.transient) continue;
        std::string v = fromFile(o.key);
        if (v == g_ini[o.key]) continue;
        g_ini[o.key] = v;
        if ((v.empty() && !o.emptyIsValue) || v == o.get()) continue;
        o.set(v);
        changed += std::string(changed.empty() ? "" : ", ") + o.key + "=" + v;
    }
    if (changed.empty()) return;
    logf("settings: vimp.ini changed: %s", changed.c_str());
    g_status = "Updated from vimp.ini";
    g_statusAt = now;
    ui::notice("Settings", "updated from the launcher", kit::kIce);
}

// ---- the menu (Leonida Deck: settings tabs + server Actions) --------------------------------------------
constexpr int kTabCount = 6;
const char* const kTabNames[kTabCount] = {"Session", "Streets", "Combat", "HUD", "Voice", "Actions"};
constexpr int kActionsTab = 5;

bool g_open = false;
int g_tab = 0;
int g_tabSel[kTabCount] = {};
int g_menuKey = VK_F2;
uint64_t g_now = 0;

// Indices into opts() belonging to tab `t`.
std::vector<int> tabIndices(int t) {
    std::vector<int> out;
    const char* want = kTabNames[std::clamp(t, 0, kTabCount - 1)];
    auto& all = opts();
    for (int i = 0; i < static_cast<int>(all.size()); ++i)
        if (!std::strcmp(all[i].group, want)) out.push_back(i);
    return out;
}

// The key that closed the menu: the game still gets no keys until it is released and a few frames more, or the
// game sees the end of an Esc and opens its own menu.
DWORD g_closingKey = 0;
int g_holdFrames = 0;

// Where the menu stands (menu_x, menu_y in vimp.ini: 0 left or top, 1 right or bottom), and moving it: while g_moving,
// the arrows held down push it.
constexpr float kMenuX = 1, kMenuY = 0.5f;
float g_menuX = kMenuX, g_menuY = kMenuY;
bool g_moving = false;
bool g_push[4] = {};  // left, right, up, down held
uint64_t g_pushAt = 0;

void startMoving() {
    g_moving = true;
    for (bool& p : g_push) p = false;
    g_pushAt = g_now;
}
void stopMoving() {
    if (!g_moving) return;
    g_moving = false;
    char x[16], y[16];
    snprintf(x, sizeof x, "%.3f", g_menuX), snprintf(y, sizeof y, "%.3f", g_menuY);
    bool ok = setKey(iniPath(), "menu_x", x) && setKey(iniPath(), "menu_y", y);
    fileTime(g_seen);
    logf("settings: menu at %s %s%s", x, y, ok ? "" : " (vimp.ini cannot be written)");
    g_status = ok ? "Menu position saved" : "Could not save the position";
    g_statusAt = g_now;
}
// Which way a key pushes; -1: none.
int pushOf(DWORD key) {
    switch (key) {
    case VK_LEFT: case VK_GAMEPAD_DPAD_LEFT: return 0;
    case VK_RIGHT: case VK_GAMEPAD_DPAD_RIGHT: return 1;
    case VK_UP: case VK_GAMEPAD_DPAD_UP: return 2;
    case VK_DOWN: case VK_GAMEPAD_DPAD_DOWN: return 3;
    default: return -1;
    }
}
void push(uint64_t now) {
    float dt = std::min<uint64_t>(now - g_pushAt, 100) / 1000.0f;
    g_pushAt = now;
    kit::MenuPlace far_ = kit::menuPlace(1, 1), near_ = kit::menuPlace(0, 0);
    float step = kit::u(700) * dt;  // pixels: as fast up as across
    float roomX = std::max(1.0f, far_.x - near_.x), roomY = std::max(1.0f, far_.y - near_.y);
    g_menuX = std::clamp(g_menuX + (g_push[1] - g_push[0]) * step / roomX, 0.0f, 1.0f);
    g_menuY = std::clamp(g_menuY + (g_push[3] - g_push[2]) * step / roomY, 0.0f, 1.0f);
}

void close(DWORD key) {
    stopMoving();
    g_open = false;
    g_closingKey = key;
    g_voice.monitor = false;  // hearing yourself is a test: it ends with the menu
}

void change(int dir) {
    auto idxs = tabIndices(g_tab);
    if (idxs.empty()) return;
    int& sel = g_tabSel[g_tab];
    sel = std::clamp(sel, 0, static_cast<int>(idxs.size()) - 1);
    Opt& o = opts()[idxs[sel]];
    if (o.button) {
        o.set(o.choices[0].value);
        logf("settings: %s", o.key);
        g_status = o.statusMsg ? o.statusMsg() : std::string("Done");
        g_statusAt = g_now;
        return;
    }
    if (o.meter) return;
    int n = static_cast<int>(o.choices.size());
    int i = (indexOf(o, o.get()) + dir + n) % n;
    o.set(o.choices[i].value);
    if (o.transient) {
        g_status = o.choices[i].label;
        g_statusAt = g_now;
        return;
    }
    write(o, o.choices[i].value);
    logf("settings: %s=%s", o.key, o.choices[i].value.c_str());
    g_status = "Saved";
    g_statusAt = g_now;
}

void onKey(DWORD key, WORD, BYTE, BOOL, BOOL, BOOL wasDown, BOOL isUp) {
    if (int p = pushOf(key); p >= 0 && g_moving) {
        g_push[p] = !isUp;
        return;
    }
    if (isUp) {
        if (g_closingKey && key == g_closingKey) { g_closingKey = 0; g_holdFrames = 20; }
        return;
    }
    if (g_closingKey) return;
    if (!g_open) {
        if (static_cast<int>(key) == g_menuKey && !wasDown && !ui::g_typing) {
            g_open = true;
            ui::g_menuOpen = true;
            g_status.clear();
            actionmenu::nav().reset();
            for (auto& o : opts())
                if (o.refresh) o.refresh(o);
        }
        return;
    }
    if (g_moving && (key == VK_ESCAPE || key == VK_GAMEPAD_B)) return stopMoving();
    if ((static_cast<int>(key) == g_menuKey && !wasDown) || key == VK_ESCAPE || key == VK_GAMEPAD_B) {
        close(key);
        return;
    }
    if (key == 'M' || key == VK_GAMEPAD_Y) {
        if (!wasDown) g_moving ? stopMoving() : startMoving();
        return;
    }
    if (g_moving) {
        if (key == VK_RETURN || key == VK_SPACE || key == VK_GAMEPAD_A) stopMoving();
        else if (key == 'R' || key == VK_GAMEPAD_LEFT_SHOULDER) g_menuX = kMenuX, g_menuY = kMenuY;
        return;
    }
    // L1 / R1 (Q / E, Tab) always change tab, the Actions tab too; its categories: L2 / R2, [ and ], or the
    // D-pad's left and right at the top of a category.
    if (key == 'Q' || key == VK_PRIOR || key == VK_GAMEPAD_LEFT_SHOULDER) {
        g_tab = (g_tab + kTabCount - 1) % kTabCount;
        return;
    }
    if (key == 'E' || key == VK_NEXT || key == VK_TAB || key == VK_GAMEPAD_RIGHT_SHOULDER) {
        g_tab = (g_tab + 1) % kTabCount;
        return;
    }
    if (g_tab == kActionsTab && (key == VK_GAMEPAD_LEFT_TRIGGER || key == VK_OEM_4)) {
        actionmenu::nav().reset();
        actionmenu::categoryStep(-1);
        g_tabSel[g_tab] = 0;
        return;
    }
    if (g_tab == kActionsTab && (key == VK_GAMEPAD_RIGHT_TRIGGER || key == VK_OEM_6)) {
        actionmenu::nav().reset();
        actionmenu::categoryStep(1);
        g_tabSel[g_tab] = 0;
        return;
    }
    if (g_tab == kActionsTab && (key == VK_BACK || key == VK_DELETE)) {
        if (actionmenu::nav().back()) return;
    }
    if (g_tab == kActionsTab) {
        auto rows = actionmenu::visible();
        int n = static_cast<int>(rows.size());
        if (n <= 0) return;
        int& sel = g_tabSel[g_tab];
        sel = std::clamp(sel, 0, n - 1);
        if (key == VK_UP || key == VK_GAMEPAD_DPAD_UP) sel = (sel + n - 1) % n;
        else if (key == VK_DOWN || key == VK_GAMEPAD_DPAD_DOWN) sel = (sel + 1) % n;
        else if (key == VK_LEFT || key == VK_GAMEPAD_DPAD_LEFT) {
            if (!actionmenu::nav().back()) { actionmenu::categoryStep(-1); sel = 0; }
        } else if ((key == VK_RIGHT || key == VK_GAMEPAD_DPAD_RIGHT) && actionmenu::nav().parent().empty() &&
                   !(rows[sel] && gamemenu::hasChildren(actionmenu::cat(), rows[sel]->id))) {
            actionmenu::categoryStep(1);
            sel = 0;
        } else if (key == VK_RIGHT || key == VK_GAMEPAD_DPAD_RIGHT || key == VK_RETURN || key == VK_SPACE || key == VK_GAMEPAD_A) {
            if (rows[sel]) {
                actionmenu::activate(*rows[sel]);
                g_status = rows[sel]->label;
                g_statusAt = g_now;
            }
        }
        return;
    }
    auto idxs = tabIndices(g_tab);
    int n = static_cast<int>(idxs.size());
    if (n <= 0) return;
    int& sel = g_tabSel[g_tab];
    if (key == VK_UP || key == VK_GAMEPAD_DPAD_UP) sel = (sel + n - 1) % n;
    else if (key == VK_DOWN || key == VK_GAMEPAD_DPAD_DOWN) sel = (sel + 1) % n;
    else if (key == VK_LEFT || key == VK_GAMEPAD_DPAD_LEFT) change(-1);
    else if (key == VK_RIGHT || key == VK_GAMEPAD_DPAD_RIGHT || key == VK_RETURN || key == VK_SPACE || key == VK_GAMEPAD_A) change(1);
}

void load() {
    std::string k = iniString("menu_key", "F2");
    int fnum = (k.size() > 1 && (k[0] == 'F' || k[0] == 'f')) ? std::atoi(k.c_str() + 1) : 0;
    if (fnum >= 1 && fnum <= 24) g_menuKey = VK_F1 + fnum - 1;
    else if (k.size() == 1 && std::isalnum(static_cast<unsigned char>(k[0]))) g_menuKey = std::toupper(static_cast<unsigned char>(k[0]));
    auto place = [](const char* at, float def) {
        std::string v = iniString(at, "");
        return v.empty() ? def : std::clamp(static_cast<float>(std::atof(v.c_str())), 0.0f, 1.0f);
    };
    g_menuX = place("menu_x", kMenuX), g_menuY = place("menu_y", kMenuY);
    readAll();
    keyboardHandlerRegister(onKey);
    logf("settings: Leonida Deck menu on %s, %zu controls across %d tabs, watching %s", keyName(g_menuKey).c_str(), opts().size(),
         kTabCount, iniPath().c_str());
}

// Every frame, after ui::draw (which starts the kit's frame).
void frame(uint64_t now) {
    static bool loaded = false;
    if (!loaded) { load(); loaded = true; }
    g_now = now;
    actionmenu::env().myId = g_myId;
    watch(now);
    if (!g_open) {
        if (g_closingKey || g_holdFrames > 0) {
            // Everything, pad included: the closing Escape / Circle must not reach the game (its pause menu).
            blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_NAV | VH_BLOCK_PAD_ENTER | VH_BLOCK_PAD_ALL);
            // Missed the release (the window lost focus): let go once the key is up.
            if (g_closingKey && !(GetAsyncKeyState(static_cast<int>(g_closingKey)) & 0x8000) && g_closingKey < 0xC0) { g_closingKey = 0; g_holdFrames = 20; }
            if (!g_closingKey && --g_holdFrames <= 0) ui::g_menuOpen = false;
        }
        return;
    }
    blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_NAV | VH_BLOCK_PAD_ENTER);
    if (g_moving) push(now);
    kit::MenuView v;
    v.px = g_menuX, v.py = g_menuY, v.moving = g_moving;
    v.keyName = keyName(g_menuKey);
    v.tab = g_tab;
    if (!g_status.empty() && now - g_statusAt < 2500) v.status = g_status;

    // Live telemetry card.
    v.telem.online = g_online.load();
    v.telem.joined = g_myId >= 0;
    v.telem.server = g_cfg.server;
    v.telem.ping = (g_myId >= 0 && g_clock.rttMs >= 0) ? g_clock.rttMs : -1;
    v.telem.players = menuOnlinePlayers();
    v.telem.traffic = crowd::level(0);
    v.telem.pvpRule = csync::serverReady() ? kit::upper(csync::ruleName(csync::pvpRule())) : "WAITING";
    v.telem.lookSync = (clothes::g_people && clothes::g_cars) ? (clothes::g_colours ? "OUTFIT + PAINT" : "OUTFIT + PRESET")
                     : clothes::g_people ? "OUTFITS ONLY" : "OFF";

    for (int t = 0; t < kTabCount; ++t) {
        v.tabs.push_back({kTabNames[t], t, static_cast<int>(tabIndices(t).size())});
    }
    auto idxs = tabIndices(g_tab);
    int& sel = g_tabSel[g_tab];
    if (g_tab == kActionsTab) {
        auto rows = actionmenu::visible();
        if (!rows.empty()) sel = std::clamp(sel, 0, static_cast<int>(rows.size()) - 1);
        v.sel = sel;
        static std::string actionGroup, actionHint;
        actionGroup = actionmenu::categoryName();
        if (!actionmenu::nav().parent().empty()) actionGroup += " > " + actionmenu::nav().parent();
        for (const auto* r : rows) {
            kit::MenuRow row;
            row.group = actionGroup.c_str();
            row.label = r->label.c_str();
            actionHint = r->hint.empty() ? "✕ runs it. D-pad ← → or L2 R2: other categories. L1 R1: other tabs." : r->hint;
            row.hint = actionHint.c_str();
            row.value = gamemenu::hasChildren(actionmenu::cat(), r->id) ? "Open" : "Run";
            row.button = true;
            v.rows.push_back(row);
        }
        kit::menu(v);
        return;
    }
    if (!idxs.empty()) sel = std::clamp(sel, 0, static_cast<int>(idxs.size()) - 1);
    v.sel = sel;

    auto& all = opts();
    for (int idx : idxs) {
        Opt& o = all[idx];
        if (!std::strcmp(o.key, "online")) o.choices[0].label = g_online ? "Leave server" : "Join server";
        kit::MenuRow r;
        r.group = o.group;
        r.label = o.label;
        r.hint = o.hint;
        std::string cur = o.get();
        int i = indexOf(o, cur);
        r.value = o.choices[i].label;
        if (o.toggle) r.toggle = cur != "0";
        if (o.level && o.choices.size() > 1) r.level = static_cast<float>(i) / static_cast<float>(o.choices.size() - 1);
        if (o.meter) r.meter = o.meter();
        if (o.mark) r.mark = o.mark();
        r.button = o.button;
        r.accentButton = o.accentButton;
        v.rows.push_back(r);
    }
    kit::menu(v);
}

}  // namespace settings
