// vimp.asi: the VI:MP client, a ViceHook plugin.
//
// Connects to a vimp-server over UDP, sends the local player's pose 20 times a
// second, and shows every other player the server reports as a ped of its own
// in this game (a "remote"): created with ViceHook's spawnPed, made passive,
// and moved towards the interpolated pose. A name tag is drawn over each one,
// and a status line in the corner.
//
// Settings: vimp.ini beside this file (see vimp.ini.example). Log: vimp.log beside it.
// Protocol: docs/PROTOCOL.md (the Rust side is proto/src/lib.rs).
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <map>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "natives.h"
#include "ride.h"
#include "wire.h"
#include "follow.h"
#include "aim_order.h"
#include "held.h"
#include "pedals.h"
#include "parking.h"
#include "look.h"
#include "combat.h"
#include "ui_kit.h"
#include "perfspan.h"
#include "scripts.h"
#include "target.h"
#include "voice.h"
#include "phone.h"
#include "radio_gate.h"
#include "world_sync.h"
#include "menu_game.h"
#include "moved.h"
#include "prompts_bridge.h"
#include "interiors.h"
#include "nui.h"
#include "radar.h"
#include "selftest.h"

#pragma comment(lib, "ws2_32.lib")

namespace {

using namespace wire;

// ---- settings and log ---------------------------------------------------------------------------
HMODULE g_self = nullptr;
std::string g_dir;  // this plugin's folder, with a trailing backslash

struct Settings {
    std::string server = "127.0.0.1:7788";
    std::string password;                    // password (or VIMP_PASSWORD): the server's sv_password, sent in HELLO
    std::string name;
    uint64_t model = 0x32EDCFD0174003E8ull;  // a_m_m_aa_bigshot_beachpop_mixed_high_00
    follow::Mode move = follow::LEAD;        // move=lead (default, best in the autotest), blend, task, set
    bool tags = true;
    float tagHeight = 1.0f;
    int delayMs = 120;                       // interpolation delay
    float teleportM = 50.0f;
    bool sendRealModel = true;               // model=auto (default): the others are asked for our own ped's model
    bool probe = false;                      // probe=1: natives probe in the log (tests)
    bool pillarProbes = false;               // pillar_probes=1 (dev): on-demand native probes (F12 on foot)
    bool pillarProbesModel = false;          // pillar_probes_model=1 (dev): also run SET_PLAYER_MODEL probe
    bool autoplace = false;                  // autoplace=1 (dev): unattended Ambrosia sweep -> autoplace_candidates.json
    float autotestAt[4] = {-2283.9f, -5936.5f, 2.9f, 0.0f};  // autotest_at=x,y,z,heading: the route starts here (open ground; "here": where we are)
    bool autotestTeleport = true;
    int jumpRun = 14;                        // jump_run=14: a sender that jumps running gets the game's own jump (TASK_JUMP, its run kept); 0 off
    int jumpPlace = 2;                       // jump_place=clear (2, default: clear its walk order, then SET_ENTITY_COORDS), nooffset (1), coords (0)
    bool noCollide = false;                  // no_collide=1: remote peds and we pass through each other
    bool vista = false;                      // vista=1: the top-view test (kVistaParts, fixed camera, track file)
    float topCam = 0;                        // top_cam=<m>: tests only, a camera this high above us and the copy
    bool autotestSweep = false;              // autotest_sweep=1: look for a car around Jason's house (vehicle model key)
    bool sweepNode = true;                   // sweep_node=0: the ring points as they are, no closest road node
    bool autotestTp = false;                 // autotest_tp=1: teleports while walking (placings from far)
    bool autotestWeapon = false;             // autotest_weapon=1: weapon wheel, aim and shoot with larp's keys
    int carRayFlags = 2;                     // car_ray_flags: what the sweeps hit (2 vehicles; -1 all, to check the results come back)
    std::string carTry = "last";             // car_try: last | lastb | pool | ray | model (makes /car's first model), how the car parts get a car
    bool autotestCar = false;                // autotest_car=1: the route gets in a parked car, drives and gets out
    bool autotestBump = false;               // autotest_bump=1: the route runs into the copy over and over
    std::string remoteModel;                 // remote_model: nearby (an ambient ped's model) or a key: every remote shown as it (test)
    bool collisionFix = false;               // collision_fix=1: collision on and load-collision flag on remote peds (test)
    bool floorGuard = true;                  // floor_guard=0: let a remote ped fall where our game has no floor loaded
    bool ragdoll = false;                    // ragdoll=1: remote peds may ragdoll (a crash suspect: off)
    // Vehicles between players.
    uint64_t carFallback = 0xAB8A9425D879B1C4ull;  // car_fallback: the model made when a remote's own will not load (0: none)
    float carClear = 4.0f;                   // car_clear: metres of the game's own cars cleared where a remote's copy appears (0: off)
    bool carCommand = true;                  // car_command=0: no /car in the chat
    float carSnap = 10.0f;                    // car_snap: metres off its pose (across) before a remote car is put back at once
    bool carPedals = true;                   // car_pedals=0: the game's stand-in driver has a remote car's pedals
    bool carLoud = true;                     // car_loud=0: a remote car's engine as loud as its model has it, no louder
    float carPull = 3.0f;                    // car_pull: how hard a remote car is steered toward its pose (1/s)
    // players_only=1 (default): no people or traffic of the game's own, so what moves is players (population.h).
    bool playersOnly = true;
    // Voice chat (docs/VOICE.md).
    bool voice = true;                       // voice=0: no microphone, no speakers, no voice
    int voiceKey = 'N';                      // voice_key: push to talk (a letter, F1..F12, or a VK number)
    bool voiceOpen = false;                  // voice_mode=open: talk whenever the microphone is loud enough
    float voiceRange = 15.f;                 // voice_range: metres we are heard at, until a script says
    float voiceVolume = 1.f, micGain = 1.f;  // voice_volume, mic_gain
    float vadLevel = 0.02f;                  // voice_vad: the loudness that opens the microphone (RMS 0..1)
    std::string voiceIn, voiceOut;           // voice_input_device, voice_output_device: Windows endpoint ids ("": default)
    bool voiceHud = false;                   // voice_hud=1: the voice chip and the talkers, bottom right
    bool heistPanel = false;                 // heist_panel=1: the robbery panel at the top (the money, what to do)
    bool voiceTestTone = false;              // voice_test_tone=1 (dev): a tone instead of the microphone, talking 3 s of 5
    bool scripts = true;                     // scripts=0: do not run the server's resources (no HELLO_SCRIPTS)
    bool observe = false;                    // observe=1: measure remote players as the mirror is measured, and go near them
    bool mirror = false;                     // mirror=1: a copy of us, behind us in time, to measure the sync
    int mirrorDelayMs = 1500;
    float mirrorOffset[2] = {2.0f, 0.0f};
    float mirrorVehOffset[2] = {5.0f, 0.0f};  // the mirror's copy of our car: further aside
    bool record = false;                     // record=1: our state at 20 Hz into vimp-rec-<name>.csv
    int jumpMode = 5;                        // jump_mode=5 (follow the sender's height: 3 of 3 in game), test, or 0..5
    bool placeClear = false;                 // place_clear=1: clear the walk order before placing from far
    int noJack = 3;                          // no_jack: 0 off; 1 doors locked + put beside; 2 GTA V ped flags; 3 block
                                             // Triangle/F near a friend's car and seat beside them (+ slide/seat guards)
    int aimWay = 0;                          // aim_way: auto (0), 1 or 2 (guardedAimStand), test (-1): both in turn
    bool mapFriends = true;                  // map_friends=0: no marker for other players on the minimap and the map
    bool shareMarker = true;                 // share_marker=0: our map marker is not told, nor others' shown
    bool shareStars = true;                  // share_stars=0: the crew's stars do not come to us
    bool sharedPolice = false;               // shared_police=1: the same police after everyone in a robbery (police.h)
    int musicFrom = 0;                       // car_music: the car's we sit in: 1 our phone (Bluetooth), 2 a music program, 3 or a browser
    bool myMusic = true;
    float musicVolume = 1.f;                 // music_volume: how loud others' music is
    bool copyTarget = true;                  // copy_target=1: player copies can be aimed at and hurt when PvP is on
    bool damageSync = true;                  // damage_sync=1: report hits on player copies and take server HURTs
    bool deathSync = true;                   // death_sync=1: dead players' copies fall and respawn with their player
    int damageByMe = 1;                      // damage_by_me: 1 damage record + shot line + melee (default), 2 record only, 0 any
    bool meleeBlame = true;                  // melee_blame=1: punches in reach count even if damage record misses them
    int meleeReact = 1;                      // melee_react=1: cry + push on incoming melee hit
    int hurtApply = 1;                       // hurt_apply=1: APPLY_DAMAGE_TO_PED with SET_ENTITY_HEALTH fallback
    bool copyHitGuard = true;                // copy_hit_guard=1: undo incidental local damage from player copies
    int hitGuardWaitMs = 600;                // hit_guard_wait: ms a server hurt may take to show in our health (0: the frame it came)
    int aimPointM = 300;                     // aim_point_m: the aim point this far along the camera's line (was 60)
    bool copyMaxHealth = true;               // copy_max_health=1: a player copy's top health is its player's (164+ holds)
    int copyHealthFloor = 100;               // copy_health_floor: living player copy keeps at least this much health
    int respawnMs = 400;                     // respawn_ms: how soon a dead copy respawns once its player is alive again
    bool aimFace = true;                     // aim_face=0: the copy does not turn to the aim point
    bool shotFx = true;                      // shot_fx=0: another player's shots are not shown
    bool aimPose = true;                     // aim_pose=0: an aiming copy keeps its gun lowered
    int shotDamage = 0;                      // shot_damage: what a shown shot does to what it hits (0: nothing)
    int taskCheck = 0;                       // task_check: 1 log the walk order's status, 2 also redo it when gone
    // TASK_GO_TO_COORD_ANY_MEANS's last float is maxRangeToShootTargets (GTA V's name, the same slot in this build's
    // _EXTRA_PARAMS form), not an arrival radius. Over 0 the task looks for targets every so often, and that check
    // reads through a null pointer when the task has no sub-task yet (larp-image+0x57CBE40, the crash at +0x57CBEE1:
    // it bails out at once when the range is 0). anymeans_range: 0 by default; the old values were 0.2-2.0.
    float anyMeansRange = 0.0f;
    bool aheadAdapt = false;                 // ahead_adapt=1: less ahead where the recorded path turns (corners, tight turns)
    bool keepForTaker = true;                // keep_for_taker=1: a street car someone else takes stays for its new driver
    bool aheadTrueErr = true;                // ahead_true_err=1: with ahead_ms, judge how far off a copy is by its real pose
    int aheadMs = 500;                       // ahead_ms: the ped follows the pose this much later (0 off; 400-700 halve the error)
    bool noRate = false;                     // no_rate=1: never SET_PED_MOVE_RATE_OVERRIDE (crash suspect)
    int taskMs = 0;                          // task_ms: a new walk order this often (0: follow.h's 200 ms)
    float minRate = 0.8f;                    // min_rate: lead's slowest walk animation while ahead
    float retaskDeg = 0.0f;                  // retask_deg: lead gives a new walk order only past this turn (0: every 200 ms)
    float nudge = 0.0f;                      // nudge: lead slides the ped this part of its gap per second (0 off)
    float farSlide = 2.5f;                   // far_slide: lead, over 3 m behind: pushed, m/s more per m behind (0: orders only)
    float farSlideFrom = 1.2f;               // far_slide_from: with ahead_true_err, pushed from this far off (was 2)
    float behindBias = 0.25f;                // behind_bias: with ahead_true_err, s of speed counted as behind (0 off)
    float stopM = 0.3f;                      // stop_m: lead, stands once this close (was 0.6)
    float farGlide = 0.0f;                   // far_glide: lead, further off than this, slid along, height kept (0 off)
    bool aheadLive = true;                   // ahead_live=1: a live sender's ahead pose at its full speed (no fade)
    bool tagCalibrate = false;               // tag_calibrate=1: work out the camera's reading even on 1.0.2.1
    float maxRate = 1.4f;                    // max_rate: lead's fastest walk animation while catching up (1.6 crashed the game while sprinting)
    bool blendAsSpeed = false;               // blend_as=speed (see drive)
    bool forceGait = true;                   // force_gait: lead holds the sender's gait every frame
    int leadMs = 700;                        // lead_ms: lead aims at the timeline this far ahead
    bool autotest = false;                   // autotest=1 (or VIMP_AUTOTEST=1): walk ourselves through a fixed route, measure
    bool dev = false;                        // dev=1 (or VIMP_DEV=1): the test bench above may run; without it it is off
    bool debug = false;                      // debug=1: the panel and world marks
    int debugKey = VK_F11;                   // debug_key=F11 shows and hides them (larp has F5-F10; ViceHook F4)
} g_cfg;

FILE* g_log = nullptr;
const char* g_step = "";   // what tick() is doing now, for the "pause:" line
// vimp.log, or VIMP_LOG / log= (several games of one folder each keep their own, e.g. vimp-Larp 2.log).
std::string g_logName = "vimp.log";

// The server's clock now (ms), shared by every game, to line two games' logs up; false before it is known.
bool logServerTime(uint32_t& ms);

void logf(const char* fmt, ...) {
    char line[1024];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    if (!g_log) {
        std::string cur = g_dir + g_logName;
        // Preserve up to two prior logs so an accidental reload or restart never wipes an earlier session's log.
        WIN32_FILE_ATTRIBUTE_DATA attr;
        if (GetFileAttributesExA(cur.c_str(), GetFileExInfoStandard, &attr) &&
            (attr.nFileSizeLow > 0 || attr.nFileSizeHigh > 0)) {
            auto prevName = [&](const char* suffix) {
                size_t dot = g_logName.rfind('.');
                return g_dir + (dot == std::string::npos ? g_logName + suffix : g_logName.substr(0, dot) + suffix + g_logName.substr(dot));
            };
            std::string p1 = prevName(".prev"), p2 = prevName(".prev2");
            MoveFileExA(p1.c_str(), p2.c_str(), MOVEFILE_REPLACE_EXISTING);
            MoveFileExA(cur.c_str(), p1.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
        g_log = _fsopen(cur.c_str(), "w", _SH_DENYNO);
    }
    if (g_log) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        uint32_t srv = 0;
        if (logServerTime(srv))
            fprintf(g_log, "[%02d:%02d:%02d.%03d s%u.%03u] %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, srv / 1000,
                    srv % 1000, line);
        else
            fprintf(g_log, "[%02d:%02d:%02d.%03d] %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line);
        fflush(g_log);
    }
}

std::string iniString(const char* key, const std::string& def) {
    char buf[256];
    // VIMP_<KEY> (VIMP_NAME, VIMP_SERVER...) wins over vimp.ini.
    std::string env = "VIMP_";
    for (const char* c = key; *c; ++c) env += static_cast<char>(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
    DWORD got = GetEnvironmentVariableA(env.c_str(), buf, sizeof buf);
    if (got > 0 && got < sizeof buf) return buf;
    GetPrivateProfileStringA("vimp", key, def.c_str(), buf, sizeof buf, (g_dir + "vimp.ini").c_str());
    return buf;
}

// The launchers replace mods/vimp.ini. Keep menu choices beside the install
// key, using them as defaults only when this launch has no explicit value.
std::string musicPrefs() {
    char path[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", path, sizeof path);
    if (!n || n >= sizeof path) return g_dir + "music.ini";
    std::string dir = std::string(path) + "\\VIMP";
    CreateDirectoryA(dir.c_str(), nullptr);
    return dir + "\\music.ini";
}

int musicSetting(const char* key, int fallback) {
    int saved = GetPrivateProfileIntA("vimp", key, fallback, musicPrefs().c_str());
    return std::atoi(iniString(key, std::to_string(saved)).c_str());
}

// The install's key, said in HELLO: the server makes this player's `license:` identifier of it (FiveM
// scripts save and ban by that). Made once and kept in %LOCALAPPDATA%\VIMP\license.key, so that it
// outlives a reinstall of the mod; VIMP_LICENSE_KEY sets another one (tests). Empty: none is sent.
extern "C" BOOLEAN NTAPI SystemFunction036(PVOID buf, ULONG len);  // RtlGenRandom, advapi32
std::string g_installKey;

bool goodKey(const std::string& k) {
    if (k.size() < 16 || k.size() > 64) return false;
    for (char c : k)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return false;
    return true;
}

void loadInstallKey() {
    char buf[MAX_PATH] = {};
    DWORD got = GetEnvironmentVariableA("VIMP_LICENSE_KEY", buf, sizeof buf);
    if (got > 0 && got < sizeof buf && goodKey(buf)) {
        g_installKey = buf;
        return;
    }
    got = GetEnvironmentVariableA("LOCALAPPDATA", buf, sizeof buf);
    std::string dir = got > 0 && got < sizeof buf ? std::string(buf) + "\\VIMP\\" : g_dir;
    CreateDirectoryA(dir.c_str(), nullptr);
    std::string file = dir + "license.key";
    if (FILE* f = std::fopen(file.c_str(), "rb")) {
        char k[80] = {};
        size_t n = std::fread(k, 1, sizeof k - 1, f);
        std::fclose(f);
        std::string key(k, n);
        while (!key.empty() && (key.back() == '\n' || key.back() == '\r' || key.back() == ' ')) key.pop_back();
        if (goodKey(key)) {
            g_installKey = key;
            return;
        }
    }
    unsigned char rnd[20];
    if (!SystemFunction036(rnd, sizeof rnd)) return;
    std::string key;
    for (unsigned char c : rnd) {
        char h[3];
        std::snprintf(h, sizeof h, "%02x", c);
        key += h;
    }
    if (FILE* f = std::fopen(file.c_str(), "wb")) {
        std::fwrite(key.data(), 1, key.size(), f);
        std::fclose(f);
        g_installKey = key;  // only a key that was kept: one that changes every run identifies nobody
    }
}

void loadSettings() {
    char path[MAX_PATH] = {};
    GetModuleFileNameA(g_self, path, MAX_PATH);
    g_dir = path;
    g_dir = g_dir.substr(0, g_dir.find_last_of("\\/") + 1);
    loadInstallKey();

    char pc[64] = "player";
    DWORD n = sizeof pc;
    GetComputerNameA(pc, &n);
    g_cfg.server = iniString("server", g_cfg.server);
    g_cfg.name = iniString("name", pc);
    // Each player's own log unless log= says otherwise: two games of one folder no longer share vimp.log.
    {
        std::string who;
        for (char c : g_cfg.name)
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') who += c;
        g_logName = iniString("log", who.empty() ? "vimp.log" : "vimp-" + who + ".log");
    }
    g_cfg.password = iniString("password", "");
    // model = auto (our own ped's model, the default) or a key; fallback_model = what to show when a model can't be made.
    std::string model = iniString("model", "auto");
    g_cfg.sendRealModel = model == "auto" || model.empty();
    if (!g_cfg.sendRealModel) g_cfg.model = std::strtoull(model.c_str(), nullptr, 16);
    std::string fallback = iniString("fallback_model", "");
    if (!fallback.empty()) g_cfg.model = std::strtoull(fallback.c_str(), nullptr, 16);
    g_cfg.probe = iniString("probe", "0") == "1";
    g_cfg.pillarProbes = iniString("pillar_probes", "0") == "1";
    g_cfg.pillarProbesModel = iniString("pillar_probes_model", "0") == "1";
    g_cfg.autoplace = iniString("autoplace", "0") == "1";
    g_cfg.mirror = iniString("mirror", "0") == "1";
    g_cfg.mirrorDelayMs = std::atoi(iniString("mirror_delay_ms", "1500").c_str());
    std::sscanf(iniString("mirror_offset", "2,0").c_str(), "%f,%f", &g_cfg.mirrorOffset[0], &g_cfg.mirrorOffset[1]);
    std::sscanf(iniString("mirror_vehicle_offset", "5,0").c_str(), "%f,%f", &g_cfg.mirrorVehOffset[0],
                &g_cfg.mirrorVehOffset[1]);
    g_cfg.record = iniString("record", "0") == "1";
    std::string jm = iniString("jump_mode", "5");
    g_cfg.jumpMode = jm == "test" ? -1 : (jm == "off" ? -2 : std::atoi(jm.c_str()) % 15);  // 0-12, see kJumpWayCount
    g_cfg.debug = iniString("debug", "0") == "1";
    g_cfg.scripts = iniString("scripts", "1") != "0";
    g_cfg.voice = iniString("voice", "1") != "0";
    {
        std::string k = iniString("voice_key", "N");
        for (auto& c : k) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        if (k.size() == 1) g_cfg.voiceKey = static_cast<unsigned char>(k[0]);
        else if (k.size() >= 2 && k[0] == 'F' && atoi(k.c_str() + 1) >= 1 && atoi(k.c_str() + 1) <= 12) g_cfg.voiceKey = VK_F1 + atoi(k.c_str() + 1) - 1;
        else if (k == "CAPSLOCK") g_cfg.voiceKey = VK_CAPITAL;
        else if (k == "LALT" || k == "ALT") g_cfg.voiceKey = VK_LMENU;
        else if (atoi(k.c_str()) > 0) g_cfg.voiceKey = atoi(k.c_str());
    }
    g_cfg.voiceOpen = iniString("voice_mode", "ptt") == "open";
    g_cfg.voiceRange = static_cast<float>(atof(iniString("voice_range", "15").c_str()));
    g_cfg.voiceVolume = static_cast<float>(atof(iniString("voice_volume", "1").c_str()));
    g_cfg.micGain = static_cast<float>(atof(iniString("mic_gain", "1").c_str()));
    g_cfg.vadLevel = static_cast<float>(atof(iniString("voice_vad", "0.02").c_str()));
    g_cfg.voiceIn = iniString("voice_input_device", "");
    g_cfg.voiceOut = iniString("voice_output_device", "");
    g_cfg.voiceHud = iniString("voice_hud", "0") == "1";
    g_cfg.heistPanel = iniString("heist_panel", "0") == "1";
    g_cfg.voiceTestTone = iniString("voice_test_tone", "0") == "1";
    g_cfg.autotest = iniString("autotest", "0") == "1";
    g_cfg.observe = iniString("observe", "0") == "1";
    g_cfg.ragdoll = iniString("ragdoll", "0") == "1";
    g_cfg.floorGuard = iniString("floor_guard", "1") != "0";
    g_cfg.remoteModel = iniString("remote_model", "");
    g_cfg.collisionFix = iniString("collision_fix", "0") == "1";
    g_cfg.carFallback = std::strtoull(iniString("car_fallback", "0xAB8A9425D879B1C4").c_str(), nullptr, 0);
    g_cfg.carClear = static_cast<float>(std::atof(iniString("car_clear", "4").c_str()));
    g_cfg.carCommand = iniString("car_command", "1") != "0";
    g_cfg.carSnap = std::max(1.0f, static_cast<float>(std::atof(iniString("car_snap", "10").c_str())));
    g_cfg.carPedals = iniString("car_pedals", "1") != "0";
    g_cfg.carLoud = iniString("car_loud", "1") != "0";
    g_cfg.carPull = std::clamp(static_cast<float>(std::atof(iniString("car_pull", "3").c_str())), 0.5f, 10.0f);
    g_cfg.playersOnly = iniString("players_only", "1") != "0";
    g_cfg.autotestBump = iniString("autotest_bump", "0") == "1";
    g_cfg.autotestCar = iniString("autotest_car", "0") == "1";
    g_cfg.carTry = iniString("car_try", "last");
    g_cfg.carRayFlags = std::atoi(iniString("car_ray_flags", "2").c_str());
    g_cfg.autotestWeapon = iniString("autotest_weapon", "0") == "1";
    g_cfg.autotestTp = iniString("autotest_tp", "0") == "1";
    g_cfg.autotestSweep = iniString("autotest_sweep", "0") == "1";
    g_cfg.topCam = static_cast<float>(std::atof(iniString("top_cam", "0").c_str()));
    g_cfg.vista = iniString("vista", "0") == "1";
    if (g_cfg.vista && g_cfg.topCam <= 0) g_cfg.topCam = 28.0f;  // about 32 m of ground top to bottom (60 deg)
    g_cfg.sweepNode = iniString("sweep_node", "1") != "0";
    g_cfg.noCollide = iniString("no_collide", "0") == "1";
    {
        std::string jp = iniString("jump_place", "clear");
        g_cfg.jumpPlace = jp == "coords" ? 0 : (jp == "clear" ? 2 : 1);
        g_cfg.jumpRun = std::atoi(iniString("jump_run", "14").c_str()) % 15;
    }
    {
        std::string a = iniString("autotest_at", "-2283.9,-5936.5,2.9,0");
        g_cfg.autotestTeleport = a != "here" &&
            std::sscanf(a.c_str(), "%f,%f,%f,%f", &g_cfg.autotestAt[0], &g_cfg.autotestAt[1], &g_cfg.autotestAt[2], &g_cfg.autotestAt[3]) >= 3;
    }
    g_cfg.leadMs = std::atoi(iniString("lead_ms", "700").c_str());
    g_cfg.forceGait = iniString("force_gait", "0") == "1";
    g_cfg.nudge = static_cast<float>(std::atof(iniString("nudge", "0").c_str()));
    g_cfg.farSlide = static_cast<float>(std::atof(iniString("far_slide", "2.5").c_str()));
    g_cfg.farSlideFrom = static_cast<float>(std::atof(iniString("far_slide_from", "1.2").c_str()));
    g_cfg.behindBias = static_cast<float>(std::atof(iniString("behind_bias", "0.25").c_str()));
    g_cfg.stopM = std::clamp(static_cast<float>(std::atof(iniString("stop_m", "0.3").c_str())), 0.1f, 2.0f);
    g_cfg.farGlide = static_cast<float>(std::atof(iniString("far_glide", "0").c_str()));
    g_cfg.aheadLive = iniString("ahead_live", "1") != "0";
    g_cfg.tagCalibrate = iniString("tag_calibrate", "0") == "1";
    g_cfg.retaskDeg = static_cast<float>(std::atof(iniString("retask_deg", "0").c_str()));
    g_cfg.minRate = static_cast<float>(std::atof(iniString("min_rate", "0.8").c_str()));
    g_cfg.taskMs = std::atoi(iniString("task_ms", "0").c_str());
    g_cfg.noRate = iniString("no_rate", "0") == "1";
    g_cfg.aheadMs = std::atoi(iniString("ahead_ms", "500").c_str());
    g_cfg.aheadAdapt = iniString("ahead_adapt", "0") == "1";
    g_cfg.aheadTrueErr = iniString("ahead_true_err", "1") != "0";
    g_cfg.keepForTaker = iniString("keep_for_taker", "1") != "0";
    g_cfg.anyMeansRange = static_cast<float>(std::atof(iniString("anymeans_range", "0").c_str()));
    g_cfg.taskCheck = std::atoi(iniString("task_check", "0").c_str());
    g_cfg.aimFace = iniString("aim_face", "1") != "0";
    {
        g_cfg.noJack = std::clamp(std::atoi(iniString("no_jack", "3").c_str()), 0, 3);
        std::string aw = iniString("aim_way", "auto");
        g_cfg.aimWay = aw == "test" ? -1 : std::clamp(std::atoi(aw.c_str()), 0, 2);
    }
    g_cfg.shotFx = iniString("shot_fx", "1") != "0";
    g_cfg.aimPose = iniString("aim_pose", "1") != "0";
    g_cfg.mapFriends = iniString("map_friends", "1") != "0";
    g_cfg.shareMarker = iniString("share_marker", "1") != "0";
    g_cfg.shareStars = iniString("share_stars", "1") != "0";
    g_cfg.sharedPolice = iniString("shared_police", "0") == "1";
    g_cfg.musicFrom = std::clamp(musicSetting("car_music", 0), 0, 3);
    g_cfg.myMusic = musicSetting("my_music", 1) == 1;
    g_cfg.musicVolume = std::clamp(static_cast<float>(std::atof(iniString("music_volume", "1").c_str())), 0.f, 2.f);
    g_cfg.copyTarget = iniString("copy_target", "1") != "0";
    g_cfg.damageSync = iniString("damage_sync", "1") != "0";
    g_cfg.deathSync = iniString("death_sync", "1") != "0";
    g_cfg.damageByMe = std::clamp(std::atoi(iniString("damage_by_me", "1").c_str()), 0, 2);
    g_cfg.meleeBlame = iniString("melee_blame", "1") != "0";
    g_cfg.meleeReact = std::atoi(iniString("melee_react", "1").c_str());
    g_cfg.hurtApply = std::atoi(iniString("hurt_apply", "1").c_str());
    g_cfg.copyHitGuard = iniString("copy_hit_guard", "1") != "0";
    g_cfg.hitGuardWaitMs = std::clamp(std::atoi(iniString("hit_guard_wait", "600").c_str()), 0, 5000);
    g_cfg.copyMaxHealth = iniString("copy_max_health", "1") != "0";
    g_cfg.aimPointM = std::clamp(std::atoi(iniString("aim_point_m", "300").c_str()), 20, 1000);
    g_cfg.copyHealthFloor = std::clamp(std::atoi(iniString("copy_health_floor", "100").c_str()), 0, 200);
    g_cfg.respawnMs = std::clamp(std::atoi(iniString("respawn_ms", "400").c_str()), 0, 5000);
    g_cfg.shotDamage = std::atoi(iniString("shot_damage", "0").c_str());
    g_cfg.placeClear = iniString("place_clear", "0") == "1";
    g_cfg.blendAsSpeed = iniString("blend_as", "gait") == "speed";
    g_cfg.maxRate = static_cast<float>(std::atof(iniString("max_rate", "1.4").c_str()));
    {
        std::string k = iniString("debug_key", "F11");
        int fnum = (k.size() > 1 && (k[0] == 'F' || k[0] == 'f')) ? std::atoi(k.c_str() + 1) : 0;
        if (fnum >= 1 && fnum <= 24) g_cfg.debugKey = VK_F1 + fnum - 1;
    }
    {
        std::string m = iniString("move", "lead");
        g_cfg.move = m == "set" ? follow::SET : (m == "task" ? follow::TASK : (m == "lead" ? follow::LEAD : follow::BLEND));
    }
    g_cfg.tags = iniString("tags", "1") != "0";
    g_cfg.tagHeight = static_cast<float>(std::atof(iniString("tag_height", "1.0").c_str()));
    g_cfg.delayMs = std::atoi(iniString("delay_ms", "120").c_str());
    g_cfg.teleportM = std::max(50.0f, static_cast<float>(std::atof(iniString("teleport_m", "50").c_str())));
    // The test bench (the mirror, the probe, the autotest...) only with dev=1 (or VIMP_DEV=1): an old vimp.ini
    // from the tests must not put a copy of us in a normal game.
    g_cfg.dev = iniString("dev", "0") == "1";
    tour::enabled = g_cfg.dev && iniString("selftest", "0") == "1";
    if (!g_cfg.dev) {
        std::string off;
        auto drop = [&](bool& on, const char* what) { if (on) { off += std::string(" ") + what; on = false; } };
        drop(g_cfg.mirror, "mirror=1");
        drop(g_cfg.probe, "probe=1");
        drop(g_cfg.pillarProbes, "pillar_probes=1");
        drop(g_cfg.pillarProbesModel, "pillar_probes_model=1");
        drop(g_cfg.autoplace, "autoplace=1");
        drop(g_cfg.record, "record=1");
        drop(g_cfg.autotest, "autotest=1");
        drop(g_cfg.observe, "observe=1");
        drop(g_cfg.vista, "vista=1");
        drop(g_cfg.voiceTestTone, "voice_test_tone=1");
        if (g_cfg.topCam > 0) { off += " top_cam"; g_cfg.topCam = 0; }
        if (g_cfg.jumpMode == -1) { off += " jump_mode=test"; g_cfg.jumpMode = 5; }
        if (!off.empty()) logf("dev tools off: ignoring%s (set dev=1 to use them)", off.c_str());
    }
    logf("settings: server %s, name '%s', model 0x%016llX, move %s, delay %d ms", g_cfg.server.c_str(),
         g_cfg.name.c_str(), static_cast<unsigned long long>(g_cfg.model), follow::name(g_cfg.move),
         g_cfg.delayMs);
    logf("build: vimp.asi commit %s, built %s %s; log %s", VIMP_COMMIT, __DATE__, __TIME__, g_logName.c_str());
    logf("options: players_only %d, car_command %d, car_fallback 0x%llX, car_clear %.1f, car_snap %.1f, car_pull %.1f, "
         "ahead_ms %d, lead_ms %d, voice %d, debug %d, dev %d",
         (int)g_cfg.playersOnly, (int)g_cfg.carCommand, (unsigned long long)g_cfg.carFallback, g_cfg.carClear, g_cfg.carSnap,
         g_cfg.carPull, g_cfg.aheadMs, g_cfg.leadMs, (int)g_cfg.voice, (int)g_cfg.debug, (int)g_cfg.dev);
    logf("fixes: hit_guard_wait=%d copy_max_health=%d aim_point_m=%d ahead_true_err=%d keep_for_taker=%d", g_cfg.hitGuardWaitMs,
         (int)g_cfg.copyMaxHealth, g_cfg.aimPointM, (int)g_cfg.aheadTrueErr, (int)g_cfg.keepForTaker);
    logf("fixes 2: far_slide_from=%.2f behind_bias=%.2f stop_m=%.2f far_glide=%.1f ahead_live=%d tag_calibrate=%d", g_cfg.farSlideFrom,
         g_cfg.behindBias, g_cfg.stopM, g_cfg.farGlide, (int)g_cfg.aheadLive, (int)g_cfg.tagCalibrate);
}

// ---- network ------------------------------------------------------------------------------------
// g_sock is swapped and closed on the script thread (goOnline, the timeout) while the ping thread and the voice thread
// send on it: every send, swap and close holds g_sockMu. Receiving is on the script thread only.
SOCKET g_sock = INVALID_SOCKET;
std::mutex g_sockMu;
sockaddr_storage g_server{};
int g_serverLen = 0;

bool openSocket() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { logf("WSAStartup failed"); return false; }
    std::string host = g_cfg.server, port = "7788";
    size_t colon = host.rfind(':');
    if (colon != std::string::npos && host.find(':') == colon) {  // host:port (not a bare IPv6 address)
        port = host.substr(colon + 1);
        host = host.substr(0, colon);
    }
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
        logf("cannot resolve %s", g_cfg.server.c_str());
        return false;
    }
    SOCKET s = socket(res->ai_family, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        freeaddrinfo(res);
        logf("socket failed: %d", WSAGetLastError());
        return false;
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    // Without this, an ICMP "port unreachable" (server not up yet) fails later receives.
    BOOL off = FALSE;
    DWORD ret = 0;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &off, sizeof off, nullptr, 0, &ret, nullptr, nullptr);
    // The new socket and address go in together, and the old socket is closed, while no one is sending.
    SOCKET old;
    {
        std::lock_guard<std::mutex> lock(g_sockMu);
        old = g_sock;
        std::memcpy(&g_server, res->ai_addr, res->ai_addrlen);
        g_serverLen = static_cast<int>(res->ai_addrlen);
        g_sock = s;
        if (old != INVALID_SOCKET) closesocket(old);
    }
    freeaddrinfo(res);
    logf("socket ready for %s", g_cfg.server.c_str());
    return true;
}

// Per second, for the "net:" line: datagrams and bytes each way (sent from three threads: atomic).
struct NetCount { std::atomic<uint32_t> sent{0}, got{0}; std::atomic<uint64_t> sentBytes{0}, gotBytes{0}; } g_net;

// Any thread.
void sendRaw(const uint8_t* b, size_t n) {
    std::lock_guard<std::mutex> lock(g_sockMu);
    if (g_sock == INVALID_SOCKET) return;
    ++g_net.sent;
    g_net.sentBytes += n;
    sendto(g_sock, reinterpret_cast<const char*>(b), static_cast<int>(n), 0, reinterpret_cast<const sockaddr*>(&g_server), g_serverLen);
}
void sendMsg(const Writer& w) { sendRaw(w.b.data(), w.b.size()); }

// Closes the socket (leaving, unloading).
void closeSocket() {
    std::lock_guard<std::mutex> lock(g_sockMu);
    if (g_sock != INVALID_SOCKET) closesocket(g_sock);
    g_sock = INVALID_SOCKET;
}

// ---- state --------------------------------------------------------------------------------------

struct GarageLook {
    bool locked = false;
    int appliedLock = 0;
    std::vector<uint8_t> props;
    Entity appliedTo{};
    uint64_t sampleAt = 0;
    int retries = 0;
};
namespace garage {
    void receive(const std::vector<uint8_t>&);
    void reset();
}
struct Remote {
    GarageLook garage;
    std::string name;
    uint64_t model = 0;
    uint64_t nextTaskCheck = 0;  // task_check
    uint64_t delayedJumpAt = 0;  // jump ways 10-12: when the jump order goes
    int lastTaskStatus = -1, taskStatusLogs = 0, taskRedo = 0;
    bool haveInfo = false;
    uint16_t owner = 0;
    uint8_t kind = ENTITY_PLAYER;
    bool police = false;       // one of the host's police (police.h)
    int stars = 0;             // a player's: how wanted they say they are (NODE_WANTED)
    int daySeconds = -1;
    uint64_t daylightAt = 0;
    bool clockHost = false;
    worldsync::Stall stall;
    bool crowd = false;        // one of the host's people or cars (crowd.h), no player's
    std::deque<std::pair<uint32_t, Pose>> samples;  // by the time they were taken (shared clock, or ours for the mirror)
    struct Ev { uint32_t t; uint8_t kind; std::vector<uint8_t> data; };
    std::deque<Ev> events;  // played when the timeline reaches their time
    bool localClock = false;                          // the mirror: times are our own nowMs()
    uint64_t lastSeen = 0;
    bool left = false;
    Ped ped;
    bool spawned = false;
    uint64_t nextSpawnTry = 0;
    // A crowd copy waiting to be made (crowd.h): since when it has been in range for it (0: not waiting), and how far.
    uint64_t queuedAt = 0;
    float queuedD = 0;
    int spawnFails = 0;
    uint64_t lastTask = 0;
    bool standing = false;
    uint64_t firstSeen = 0;
    uint64_t lastReport = 0;
    int delayMs = -1;          // -1: g_cfg.delayMs (the mirror uses its own)
    uint64_t lastJump = 0;
    int jumpVariant = -1;      // the way of jumping tried last (jump test), -1: none pending
    float jumpZ = 0;           // the ped's height when told to jump
    bool jumpSeen = false;
    bool jumpAnim = false;
    uint64_t spawnedModel = 0;
    // Stage 2. For a vehicle, `ped` is the vehicle.
    uint16_t vehNet = 0;       // the vehicle this player is in (0: on foot), and the seat (-1 driver)
    int8_t seat = 0;
    bool getaway = false, hunted = false, hasDrop = false;
    float drop[3] = {};
    uint64_t lastSeatTry = 0, leaving = 0;
    int pinnedInterior = 0;    // floor guard: the interior at its pose we asked the game to keep loaded
    bool floating = false;     // floor guard: gravity off, held at the pose's height
    // crew (crew=<name prefix>): a bot of ours. In our group (it defends us), fights who we shoot at; while it
    // fights, it is not walked to its pose.
    int crew = -1;             // -1 not known yet, 0 no, 1 yes
    bool crewJoined = false, crewFight = false;
    Entity crewTarget;
    uint64_t crewCalmSince = 0, crewArmAt = 0, crewOrderAt = 0, crewOrderedAt = 0, crewLog = 0, crewArmFrom = 0, crewHolsterAt = 0, crewHandAt = 0;
    bool crewLabHold = false;
    Ped crewDefend;
    uint64_t crewDefendAt = 0;  // crew_lab: the lab gives its orders, crewStep only holds it
    uint64_t crewRegroupAt = 0;  // when a fighting bot that strayed was called back to us (0: not now)
    uint64_t floatSince = 0, floorOkSince = 0, lastFloatEnd = 0;
    uint32_t floatMinMs = 4000;
    int floatCount = 0;
    int blip = 0;              // map_friends: its marker, and the copy it is on (mapFriendsStep)
    Entity blipOn{};
    bool hiddenNoCar = false;  // in a vehicle we have no copy of: hidden, not walking in the air (seatPed)
    uint64_t weapon = 0;
    bool aiming = false;
    float aimAt[3] = {};  // where it aims (the weapon node's 21-byte form), and when that came
    uint64_t aimAtWhen = 0;
    uint64_t weaponTried = 0;  // the weapon last put in the ped's hand
    uint64_t weaponHandAt = 0; // a weapon given: put it in hand again then (the give is async)
    uint64_t weaponGiven = 0;  // the gun given (the pistol for one not known to give safely)
    uint64_t weaponCheckAt = 0; // a gun put in hand without a give: whether it holds it, then
    int aimWay = 0;             // the aim order's way (aim_way)
    uint64_t engineAt = 0;      // a car: when its engine was last turned on
    int doorLock = 0;           // a car: the door lock last set (1 open, 2 locked)
    uint64_t aimMeasureAt = 0;  // the last "aim measure" line
    uint64_t weaponChecked = 0; // the gun that check was for
    int16_t health = 0;
    bool dead = false, haveHealth = false;
    uint64_t lastShot = 0;
    int shotsLogged = 0, shotsShown = 0;
    aimorder::State aimOrder;  // aim_pose: its gun raised (aim_order.h)
    int aimMisses = 0, aimMeasures = 0;
    float shotAt[3] = {};      // where its last shot went
    bool shotAtSet = false;
    int aimLogged = 0, aimSelfShots = 0;
    int jumpWay = -1;          // the way of the jump playing now
    follow::State follow;      // walk orders and standing (follow.h)
    float prevZ = 0;
    uint64_t prevZT = 0;
    float lastErr = 0;         // for the debug panel
    int eventsPlayed = 0;
    // A remote car's copy, measured each second (driveVehicle): off its pose across the ground, its height above
    // the ground here and its pose's, and how many times it was put back at once.
    struct CarStats {
        int n = 0, snaps = 0, floorClamps = 0;
        double errSum = 0, errMax = 0, aglSum = 0, aglMax = 0, poseAglSum = 0, speedSum = 0;
    } car;
    // What the debug tools say about it (ents, the F11 panel, the marks over remote cars), logged when it changes.
    std::string state = "announced";
    uint64_t stateSince = 0, lastData = 0;
    int spawnTries = 0;
    int diagFrames = 0, starved = 0;      // frames measured this second, and those past its newest pose
    double diagErrSum = 0, diagErrMax = 0;
    float diagPrev[3] = {};               // where its ped or car was a second ago (the speed we show)
    uint64_t diagLast = 0;
    uint64_t carSince = 0, carPrevT = 0;
    float carPrevZ = 0;
    bool carPlaced = false;
    bool exclDriver = false;
    bool engineOn = false;
    bool engineNearWoke = false;
    parking::Parking park;
    float carPrevH = 0, carPrevFwd = 0, carSmoothFwd = 0, carYawRate = 0, carAccel = 0, carRestAgl = 0, carDriveHeading = 0;
    float carRide = 0;         // Ride, as its owner sent it (0: not told; then learned from its poses)
    float carSunk = 0;         // how far under that the copy is now
    // One of the crowd's people (people.h): what they do about which player, what the copy shows of it, since when.
    uint8_t mood = 0, moodShown = 0;
    uint16_t moodBy = 0;
    uint64_t moodAt = 0;
    held::Theirs moodHow;
    uint64_t punchUntil = 0;   // a player's copy throws a punch (people.h): left to the game until then
    pedals::Pedals pedals;     // its driver's, as sent, and when
    uint64_t pedalsAt = 0, soundAt = 0;
    bool pedalsRefused = false;  // the game refused this car's pedals: not asked again for it
    int soundN = 0, soundIdle = 0, soundTold = 0;  // readings of its engine while it moves; at idle; with pedals sent
    double soundRpm = 0;
    float revs = 0;            // the revs its copy sounds like now (pedals.h Sound), and since when
    uint64_t revsAt = 0;
    int carDriveAct = 0, carDriveLogN = 0;
    uint64_t carDriveAt = 0, carAccelAt = 0;
    // Its clothes or paint, as its owner sent them (clothes.h), and how far its copy is with them.
    look::Inbox clothesIn;
    bool hasOutfit = false;
    look::Clothes clothes, clothesPut;
    look::Dressing dressing;
    uint64_t hiddenForLook = 0;
    uint32_t clothesSum = 0, outfit = 0xFFFFFFFFu;
    Entity lookFor{};
    look::Paint paint;
    int paintTries = 0;
    uint64_t paintAt = 0;
    // One of the crowd's cars that we get into or drive off with (crowd.h).
    uint64_t takenAt = 0, toldTaken = 0;
    bool taken = false;
};

// Our own vehicles: one we drive (or drove) gets a network id from the server and we send its pose.
struct MyVehicle {
    GarageLook garage;
    Ride ride;
    Vehicle veh;
    uint16_t net = 0;
    uint64_t model = 0;
    bool modelSent = false;
    uint64_t lastNear = 0;
    float prev[3] = {0, 0, 0};
    uint64_t prevT = 0;
    uint64_t paintAt = 0;   // when its paint was last read, and what was sent
    look::Paint paint;
    uint64_t pedalsAt = 0;  // when its pedals were last sent, and which
    std::vector<uint8_t> pedals;
};
std::map<uint16_t, MyVehicle> g_myVehicles;  // by our own number for it (the CLAIM's local)
uint16_t g_nextLocal = 1;
// The mirror's copy of our vehicle `local`.
uint16_t mirrorVehNet(uint16_t local) { return static_cast<uint16_t>(0xFF00 | (local & 0xFF)); }

// The mirror (mirror=1): a remote of our own, fed with our pose `mirror_delay_ms` late and moved
// aside, driven exactly as a remote player is, so the sync can be measured with one game and no server.
constexpr uint16_t kMirrorId = 0xFFFF;
struct MirrorStats {
    uint64_t since = 0;
    int n = 0, gaitMatch = 0, placed = 0;
    double errSum = 0, errMax = 0, headSum = 0;
    int taskRedo = 0;  // task_check=2: walk orders given again because the ped had none
    int shotsOut = 0, shotsIn = 0, aimFrames = 0, weaponChanges = 0;  // our shots, the mirror's played ones, frames we aimed
    int vehFrames = 0, vehMatch = 0, carN = 0;  // frames we were in a vehicle, and the mirror in its copy's same seat
    double carErrSum = 0, carErrMax = 0;
    double carRiseMax = 0;        // the most a remote's car stood above its pose before we placed it (pushed up)
    int carDriverN = 0, carDriverIn = 0;  // frames a remote car had a driver pose, and its driver sat in it here
    int aimN = 0;           // frames the remote aimed and we had its aim point
    double aimErrSum = 0;   // degrees between the copy's facing and the way to the aim point
    int lagN = 0;
    double lagSum = 0;
    double speedSum = 0, wantSpeedSum = 0;  // moving: the ped's speed against the pose's
    int gm[4][4] = {};                      // frames by the pose's gait (row) and the ped's (column): 0 still, 1 walk, 2 run, 3 sprint
    int gs[4][4] = {};                      // the same with the ped's gait from its speed (IS_PED_RUNNING and co. say "still" for a tasked ped)
    int gaitSpeedMatch = 0;
} g_mstats, g_mtotal;

// "walk: 80% walk 15% run | run: ..." for the rows the run had.
std::string gaitMatrix(const MirrorStats& m, const MirrorStats* base = nullptr, bool bySpeed = false) {
    static const char* nm[4] = {"still", "walk", "run", "sprint"};
    std::string out;
    for (int w = 0; w < 4; ++w) {
        int row[4], tot = 0;
        for (int g = 0; g < 4; ++g) tot += row[g] = bySpeed ? m.gs[w][g] - (base ? base->gs[w][g] : 0) : m.gm[w][g] - (base ? base->gm[w][g] : 0);
        if (tot < 10) continue;
        char b[120];
        snprintf(b, sizeof b, "%s%s %d: %d/%d/%d/%d%%", out.empty() ? "" : " | ", nm[w], tot, row[0] * 100 / tot, row[1] * 100 / tot,
                 row[2] * 100 / tot, row[3] * 100 / tot);
        out += b;
    }
    return out.empty() ? "-" : out;
}  // g_mtotal: never reset (autotest parts)

int g_myId = -1;
// When the server last sent us something of the game (a welcome, a snapshot, a player's details).
uint64_t g_lastFromServer = 0;
std::atomic<bool> g_keepAlive{true};
// In multiplayer, or wanting to be. False: the story as it is, nothing sent, and the settings menu has Join.
std::atomic<bool> g_online{true};
int g_onlineAsk = -1;       // the menu's Join (1) or Leave (0), done at the next tick
bool g_autojoin = true;     // autojoin=0: wait for Join
std::string g_refused;
std::map<uint16_t, Remote> g_remotes;
uint64_t g_lastHello = 0, g_lastPose = 0, g_lastPong = 0;
uint32_t g_seq = 0;
RelSend g_relSend;
RelRecv g_relRecv;
ClockSync g_clock;
uint64_t g_sentModel = 0;   // the model our appearance node last said (0: say it again)
uint16_t g_nodeVersion = 0;
int32_t g_sentVeh = -1;            // the VEHICLE node last sent: net << 8 | seat (-1: send again)
uint64_t g_sentWeapon = ~0ull;     // weapon | aiming << 63
int32_t g_sentHealth = INT32_MIN;  // health | dead << 16
uint64_t g_lastHealthSent = 0, g_lastShotSent = 0;
uint8_t g_lastLocalFlags = 0;
float g_prevPos[3] = {0, 0, 0};
uint64_t g_prevPosT = 0;

uint64_t nowMs() { return GetTickCount64(); }
bool logServerTime(uint32_t& ms) {
    if (!g_clock.have) return false;
    ms = g_clock.serverNow(nowMs());
    return true;
}

bool badModel(uint64_t m);
void deletePed(Remote& rm);
void goTo(const std::vector<uint8_t>& b);
namespace clothes {
bool onNode(Remote& rm, uint8_t node, const std::vector<uint8_t>& d);
void forget(Remote& rm);
void beginLook(Remote& rm, uint64_t now);
void newSession();
void receiveOutfit(const std::vector<uint8_t>& body);
void restoreCopy(uint16_t id, Remote& rm);
bool painted(Vehicle v, look::Paint& out);
}  // namespace clothes

// Floats off the network that go to natives: real numbers, and within the map's reach (a NaN or a 1e30 sent by
// a broken or hostile client must not reach the game).
bool usable(const float* f, int n) {
    for (int i = 0; i < n; ++i)
        if (!std::isfinite(f[i]) || std::fabs(f[i]) > 100000.0f) return false;
    return true;
}

// VEHICLE, WEAPON and HEALTH nodes (stage 2), for a remote or the mirror. false: not one of these.
bool applyNode(Remote& rm, uint8_t node, const std::vector<uint8_t>& d) {
    if (node == NODE_VEHICLE && d.size() >= 3) {
        uint16_t net;
        std::memcpy(&net, d.data(), 2);
        int8_t seat = static_cast<int8_t>(d[2]);
        if (!rm.crowd && (net != rm.vehNet || seat != rm.seat))
            logf("%s: %s", rm.name.c_str(), net ? ("in vehicle " + std::to_string(net) + ", seat " + std::to_string(seat)).c_str() : "on foot");
        rm.vehNet = net;
        rm.seat = seat;
        rm.getaway = seat == -1 && d.size() >= 4 && (d[3] & 1);
        rm.hunted = rm.getaway && (d[3] & 2);
        rm.hasDrop = rm.getaway && d.size() == 16;
        if (rm.hasDrop) {
            std::memcpy(rm.drop, d.data() + 4, sizeof(rm.drop));
            for (float x : rm.drop) if (!std::isfinite(x)) rm.hasDrop = false;
        }
        rm.lastSeatTry = 0;
        return true;
    }
    if (node == NODE_WEAPON && d.size() >= 8) {
        std::memcpy(&rm.weapon, d.data(), 8);
        rm.aiming = d.size() > 8 && (d[8] & 1);
        float at[3];
        if (d.size() >= 21 && (std::memcpy(at, d.data() + 9, 12), usable(at, 3))) {
            std::memcpy(rm.aimAt, at, 12);
            rm.aimAtWhen = nowMs();
        }
        return true;
    }
    if (node == NODE_HEALTH && d.size() >= 3) {
        std::memcpy(&rm.health, d.data(), 2);
        rm.dead = d[2] != 0;
        rm.haveHealth = true;
        return true;
    }
    if (node == NODE_MOOD && d.size() >= 3) {
        rm.mood = d[0];
        std::memcpy(&rm.moodBy, d.data() + 1, 2);
        return true;
    }
    if (node == worldsync::kClockNode && rm.kind == ENTITY_PLAYER && d.size() == 4) {
        rm.daySeconds = worldsync::seconds(d[0], d[1], d[2]);
        rm.clockHost = d[3] == 1;
        rm.daylightAt = nowMs();
        return true;
    }
    if (node == 12 && d.size() == 1) {  // police::NODE_WANTED
        rm.stars = std::min<int>(d[0], 6);
        return true;
    }
    if (node == NODE_PEDALS && pedals::read(d, rm.pedals)) {
        rm.pedalsAt = nowMs();
        return true;
    }
    return clothes::onNode(rm, node, d);
}

// Adds a pose taken at `t`, in time order whatever order it arrived in (proto/src/timeline.rs).
void pushSample(Remote& rm, uint32_t t, const Pose& p, size_t cap) {
    rm.lastData = nowMs();
    auto it = rm.samples.end();
    while (it != rm.samples.begin() && tdiff(std::prev(it)->first, t) > 0) --it;
    if (it != rm.samples.begin() && std::prev(it)->first == t) return;  // a repeat
    if (it == rm.samples.begin() && rm.samples.size() >= cap) return;  // older than all we keep
    rm.samples.insert(it, {t, p});
    while (rm.samples.size() > cap) rm.samples.pop_front();
}

// The blob being put together (scripts: resource files, events, state).
std::vector<uint8_t> g_blob;
uint8_t g_blobKind = 0;

// A blob to the server in pieces of at most kMaxData bytes (proto/src/blob.rs, split).
void sendBlob(uint8_t kind, const std::vector<uint8_t>& body) {
    size_t off = 0;
    do {
        size_t n = std::min(kMaxData, body.size() - off);
        Item it;
        it.kind = ITEM_BLOB;
        it.blobKind = kind;
        it.more = off + n < body.size() ? 1 : 0;
        it.data.assign(body.begin() + off, body.begin() + off + n);
        g_relSend.push(it);
        off += n;
    } while (off < body.size());
}
#include "emotes.h"
#include "objects.h"
namespace harvest { void reset(); }
namespace ui { void onChat(const std::vector<uint8_t>& body); }
namespace heist { void onBlob(const std::vector<uint8_t>& body); }
namespace prompts { void onBlob(const std::vector<uint8_t>& body); }
namespace interiors_rt {
void onBlob(const std::vector<uint8_t>& body);
void onNewSession();
}
namespace csync {
void hello();
bool onBlob(uint8_t kind, const std::vector<uint8_t>& body, uint64_t now);
void tame(uint16_t id, Remote& rm);
bool holdDead(uint16_t id, Remote& rm);
void forget(uint16_t id);
}  // namespace csync
namespace people {
void onHurt(const std::vector<uint8_t>& b);
void scare(Ped shooter, uint64_t now);
bool show(uint16_t id, Remote& rm, uint64_t now);
bool orderable(Ped p);
void robbed(uint16_t local, uint16_t by, bool drove, uint64_t now);
bool punching(Remote& rm, uint64_t now);
}  // namespace people
namespace marks { void onMark(const std::vector<uint8_t>& b); void onCrew(const std::vector<uint8_t>& b); }
namespace crowd {
void newSession();
bool onMine(uint16_t local, uint16_t net);
void drivePed(uint16_t id, Remote& rm, uint64_t now);
void hostStep(Ped me, uint64_t now);
void onCar(uint16_t by, uint16_t net, uint8_t what);
int level(int what);
void setLevel(int what, int percent);
void askStreets();
void onStreets(bool own);
void askLevel(int what, int percent);
Vehicle handed(uint16_t owner, const float at[3]);
Vehicle carOf(uint16_t net);
bool keptFor(uint16_t id, const Remote& rm);
}  // namespace crowd


void onItem(const Item& it, uint64_t now) {
    switch (it.kind) {
    case ITEM_ENTITY: {
        if (it.owner == g_myId && it.local) {
            if (crowd::onMine(it.local, it.net)) break;
            auto mv = g_myVehicles.find(it.local);
            if (mv != g_myVehicles.end()) {
                mv->second.net = it.net;
                logf("our vehicle %u is entity %u", it.local, it.net);
            }
            break;
        }
        if (it.net == g_myId) break;
        Remote& rm = g_remotes[it.net];
        rm.owner = it.owner;
        rm.kind = it.entityKind;
        if (rm.kind == ENTITY_PLAYER) clothes::restoreCopy(it.net, rm);
        if (it.entityKind == ENTITY_PED) rm.crowd = true;
        rm.left = false;
        if (!rm.firstSeen) rm.firstSeen = now;
        rm.lastSeen = now;
        if (it.entityKind != ENTITY_PED) logf("entity %u: kind %u, owner %u", it.net, it.entityKind, it.owner);
        break;
    }
    case ITEM_GONE: {
        auto f = g_remotes.find(it.net);
        if (f != g_remotes.end() && !f->second.left) {
            f->second.left = true;
            if (!f->second.crowd) logf("entity %u (%s) gone", it.net, f->second.name.c_str());
        }
        break;
    }
    case ITEM_NODE: {
        auto f = g_remotes.find(it.net);
        if (f == g_remotes.end()) break;
        Remote& rm = f->second;
        if (it.node == 13 && (it.data.size() == 92 || it.data.size() == 93) && rm.kind == ENTITY_VEHICLE) {
            rm.garage.locked = it.data.size() == 93 && it.data.back();
            rm.garage.props.assign(it.data.begin(), it.data.begin()+92);
            rm.garage.appliedTo = {};
        } else if (applyNode(rm, it.node, it.data)) {
        } else if (it.node == NODE_IDENTITY) {
            rm.name.assign(it.data.begin(), it.data.end());
        } else if (it.node == NODE_APPEARANCE && it.data.size() >= 8) {
            uint64_t model;
            std::memcpy(&model, it.data.data(), 8);
            if (it.data.size() >= 16 && it.data[8] == 1) rm.crowd = true, rm.police = it.data[9] == 1;
            if (it.data.size() >= 16) rm.carRide = static_cast<float>(it.data[10] | it.data[11] << 8) / 100.0f;
            if (!rm.crowd) logf("entity %u (%s): model 0x%016llX", it.net, rm.name.c_str(), (unsigned long long)model);
            // A new model on a ped already made: make it again.
            if (rm.spawned && model != rm.spawnedModel && !(badModel(model) && rm.spawnedModel == g_cfg.model)) {
                deletePed(rm);
                rm.nextSpawnTry = now;
            }
            rm.model = model;
            rm.haveInfo = true;
        }
        break;
    }
    case ITEM_BLOB: {
        // Pieces of a blob arrive in order: append until one says there are no more.
        if (g_blobKind != it.blobKind) {
            g_blob.clear();
            g_blobKind = it.blobKind;
        }
        g_blob.insert(g_blob.end(), it.data.begin(), it.data.end());
        if (!it.more) {
            std::vector<uint8_t> body;
            body.swap(g_blob);
            g_blobKind = 0;
            if (it.blobKind == 8) ui::onChat(body);  // KIND_CHAT
            else if (it.blobKind == emotes::kind) emotes::receive(body);
            else if (it.blobKind == 21) garage::receive(body);
            else if (it.blobKind == look::kOutfit) clothes::receiveOutfit(body);
            else if (it.blobKind == 24) placed::receive(body);
            else if (it.blobKind == 10) goTo(body);  // KIND_GOTO: the answer to our /tp
            else if (it.blobKind == 11) heist::onBlob(body);  // KIND_HEIST
            else if (it.blobKind == 25) prompts::onBlob(body);
            else if (it.blobKind == 27) interiors_rt::onBlob(body);
            else if (it.blobKind == gamemenu::KIND_MENU) actionmenu::onBlob(body);
            else if (csync::onBlob(it.blobKind, body, now)) {}
            else scripts::onBlob(it.blobKind, body);
        }
        break;
    }
    case ITEM_EVENT: {
        auto f = g_remotes.find(it.net);
        if (f == g_remotes.end()) break;
        f->second.events.push_back({it.t, it.event, it.data});
        while (f->second.events.size() > 32) f->second.events.pop_front();
        break;
    }
    default:
        break;
    }
}

namespace freeroam { void onInfo(const uint8_t* b, size_t n); }

// ---- voice chat ---------------------------------------------------------------------------------
voice::Core g_voice;
bool g_voiceOn = false;
uint64_t g_voiceStateAt = 0;
int32_t g_voiceChannelSent = 0;
std::vector<int32_t> g_voiceListensSent;

void voiceStart() {
    if (!g_cfg.voice || g_voiceOn) return;
    g_voice.send = [](const std::vector<uint8_t>& d) {
        if (g_myId < 0) return;
        sendRaw(d.data(), d.size());
    };
    g_voice.openMic = g_cfg.voiceOpen;
    g_voice.vadLevel = g_cfg.vadLevel;
    g_voice.volume = g_cfg.voiceVolume;
    g_voice.micGain = g_cfg.micGain;
    g_voice.fakeMic = g_cfg.voiceTestTone;
    g_voice.setDevices(g_cfg.voiceIn, g_cfg.voiceOut);
    voice::talkingFn = [](int id) {
        uint64_t now = nowMs();
        if (id == g_myId) return g_voice.selfTalking(now);
        return id >= 0 && g_voice.talking(static_cast<uint16_t>(id), now);
    };
    // The audio thread runs our code: keep the module mapped until the process ends, as phone.cpp does.
    HMODULE pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&voiceStart), &pinned);
    g_voiceOn = voice::startDevices(g_voice, [](const char* line) { logf("%s", line); });
    logf("voice: %s, push to talk on key 0x%02X, heard at %.0f m", g_cfg.voiceOpen ? "open microphone" : "push to talk",
         g_cfg.voiceKey, g_cfg.voiceRange);
}

float camYawRad();

// Once a frame: talk or not, who our voice is for, what we listen to, and where each speaker is.
void voiceFrame(Ped me, uint64_t now, bool focused) {
    if (!g_voiceOn) return;
    voice::Scripted& sc = voice::scripted();
    bool keyDown = focused && g_cfg.voice && (GetAsyncKeyState(g_cfg.voiceKey) & 0x8000);
    if (keyDown || (g_cfg.voice && now < sc.pttUntil)) g_voice.transmitFor(now, keyDown ? 120 : 60);
    if (g_cfg.voiceTestTone && g_cfg.voice && now % 5000 < 3000) g_voice.transmitFor(now, 60);  // tests: talk 3 s of 5
    // The settings menu changes these while playing; voice=0 there mutes both ways.
    g_voice.muted = (sc.active && sc.muted) || !g_cfg.voice;
    g_voice.openMic = g_cfg.voiceOpen;
    g_voice.volume = g_cfg.voice ? g_cfg.voiceVolume : 0.f;
    g_voice.micGain = g_cfg.micGain;

    voice::Route r;
    if (sc.active && sc.hasTarget) {
        r.flags = 0;  // the script says who: channels (pma-voice puts nearby players in) and players
        r.range = sc.proximity > 0 ? sc.proximity : g_cfg.voiceRange;
        r.channels = sc.targetChannels;
        r.players = sc.targetPlayers;
    } else {
        r.flags = voice::kProximity;
        r.range = sc.active && sc.proximity > 0 ? sc.proximity : g_cfg.voiceRange;
    }
    g_voice.setRoute(r);

    // Our channel and what we listen to: when it changes, and every second (the line may drop it).
    if (g_myId >= 0 && (sc.channel != g_voiceChannelSent || sc.listens != g_voiceListensSent || now - g_voiceStateAt > 1000)) {
        Writer w(voice::kVoiceState);
        w.put<int32_t>(sc.channel);
        size_t n = std::min(sc.listens.size(), voice::kMaxTargets);
        w.put<uint8_t>(static_cast<uint8_t>(n));
        for (size_t i = 0; i < n; ++i) w.put<int32_t>(sc.listens[i]);
        sendMsg(w);
        g_voiceChannelSent = sc.channel;
        g_voiceListensSent = sc.listens;
        g_voiceStateAt = now;
    }

    static uint64_t lastLog = 0;
    if (now - lastLog >= 10000) {
        lastLog = now;
        std::string who;
        for (auto& [id, range] : g_voice.speakers()) who += " " + std::to_string(id) + (g_voice.talking(id, now) ? "(talking)" : "");
        logf("voice: mic %.4f, sent %u, played %u, made up %u, %s, speakers:%s", g_voice.micLevel.load(), g_voice.framesSent.load(),
             g_voice.framesPlayed.load(), g_voice.framesLost.load(), sc.active && sc.hasTarget ? "script route" : "proximity",
             who.empty() ? " none" : who.c_str());
    }

    // Speakers: a script's volume (a radio or a call) plays flat; else by distance and side.
    Vector3 mine = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    float yaw = camYawRad();
    float right[2] = {std::cos(yaw), std::sin(yaw)};
    for (auto& [id, range] : g_voice.speakers()) {
        voice::Placement p;
        p.radio = sc.radio.count(id) > 0;
        auto ov = sc.overrides.find(id);
        if (ov != sc.overrides.end()) {
            p.gain = ov->second;
        } else {
            auto f = g_remotes.find(id);
            if (f != g_remotes.end() && f->second.spawned) {
                Vector3 at = ENTITY::GET_ENTITY_COORDS(f->second.ped, FALSE);
                float d[3] = {at.x - mine.x, at.y - mine.y, at.z - mine.z};
                float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                float rr = range > 1.f ? range : 1.f;
                p.gain = std::max(0.25f, std::min(1.f, 1.f - 0.6f * dist / rr));
                float h = std::sqrt(d[0] * d[0] + d[1] * d[1]);
                if (h > 0.5f) p.pan = 0.8f * (d[0] * right[0] + d[1] * right[1]) / h;
            }
        }
        g_voice.place(id, p);
    }
}

void onDatagram(const uint8_t* b, size_t n, uint64_t now) {
    if (n < 3 || b[0] != 'V' || b[1] != 'M') return;
    if (b[2] == 13 /* INFO_REPLY */) return freeroam::onInfo(b, n);
    if (b[2] == voice::kVoiceFrom) {
        Reader v{b + 3, n - 3};
        uint16_t from = v.get<uint16_t>(), seq = v.get<uint16_t>();
        float range = v.get<float>();
        std::vector<uint8_t> data = v.bytes();
        if (v.ok) g_voice.onFrom(from, seq, range, data.data(), data.size(), now);
        return;
    }
    if (b[2] == voice::kMusicFrom) {
        Reader v{b + 3, n - 3};
        uint16_t from = v.get<uint16_t>(), seq = v.get<uint16_t>();
        std::vector<uint8_t> data = v.bytes();
        if (v.ok) g_voice.onMusic(from, seq, data.data(), data.size(), now);
        return;
    }
    if (b[2] == voice::kVoiceAck) {
        Reader v{b + 3, n - 3};
        uint16_t seq = v.get<uint16_t>(), heardBy = v.get<uint16_t>();
        uint8_t flags = v.get<uint8_t>();
        if (v.ok) g_voice.onAck(seq, heardBy, flags, now);
        return;
    }
    Reader r{b + 3, n - 3};
    switch (b[2]) {
    case WELCOME: {
        uint16_t id = r.get<uint16_t>();
        r.get<uint16_t>();  // tick rate
        uint64_t serverMs = r.get<uint64_t>();
        if (!r.ok) break;
        g_lastFromServer = now;
        if (g_myId != id) {
            garage::reset();
            g_myId = id;
            crowd::newSession();
            crowd::askStreets();
            // A new session: the server sends the resources again once we say we run scripts.
            harvest::reset(); placed::reset();
            scripts::reset();
            g_blob.clear();
            g_blobKind = 0;
            if (g_cfg.scripts) sendBlob(1, {});  // KIND_HELLO_SCRIPTS
            sendBlob(9, {});                     // KIND_HELLO_CHAT: send us chat lines
            csync::hello();                      // KIND_HELLO_COMBAT: player damage, deaths, PvP rule
            if (!g_clock.have) {
                g_clock.offset = static_cast<int64_t>(serverMs) - static_cast<int64_t>(now);
                g_clock.have = true;
            }
            g_sentModel = 0;  // tell this server our model
            clothes::newSession();
            emotes::reset();
            sendBlob(emotes::kind, {});
            sendBlob(look::kOutfit, {});
            interiors_rt::onNewSession();
            sendBlob(interiors::KIND_PLACE, {});
            actionmenu::hello();
            g_sentVeh = -1;
            g_sentWeapon = ~0ull;
            g_sentHealth = INT32_MIN;
            for (auto& [local, mv] : g_myVehicles) {  // and ask again for ids for our vehicles
                mv.net = 0;
                mv.modelSent = false;
                mv.paint = {}, mv.paintAt = 0;
                Item c;
                c.kind = ITEM_CLAIM;
                c.local = local;
                c.entityKind = ENTITY_VEHICLE;
                g_relSend.push(c);
            }
            logf("welcome: we are player %u", id);
        }
        break;
    }
    case REFUSE: {
        std::string why = r.str();
        if (r.ok && g_refused != why) logf("refused: %s", why.c_str());
        g_refused = why;
        break;
    }
    case PONG: {
        uint64_t t = r.get<uint64_t>(), serverMs = r.get<uint64_t>();
        if (r.ok) g_clock.onPong(t, serverMs, now);
        g_lastPong = now;
        break;
    }
    case SNAPSHOT: {
        g_lastFromServer = now;
        r.get<uint32_t>();  // server tick
        uint8_t count = r.get<uint8_t>();
        for (int i = 0; i < count && r.ok; ++i) {
            uint16_t net = r.get<uint16_t>();
            uint32_t t = r.get<uint32_t>();
            Pose p = r.pose();
            if (!r.ok || net == g_myId) continue;
            auto f = g_remotes.find(net);
            if (f == g_remotes.end() || f->second.left) continue;  // not told about it yet
            pushSample(f->second, t, p, 64);
            f->second.lastSeen = now;
        }
        break;
    }
    case REL: {
        g_lastFromServer = now;
        uint32_t seq = r.get<uint32_t>();
        Item it = r.item();
        if (!r.ok) break;
        for (const Item& got : g_relRecv.onRel(seq, std::move(it))) onItem(got, now);
        break;
    }
    case ACK: {
        uint32_t upto = r.get<uint32_t>(), mask = r.get<uint32_t>();
        if (r.ok) g_relSend.onAck(upto, mask);
        break;
    }
    default:
        break;
    }
}

void receiveAll(uint64_t now) {
    uint8_t buf[1500];
    for (int i = 0; i < 256; ++i) {
        int n = recv(g_sock, reinterpret_cast<char*>(buf), sizeof buf, 0);
        if (n <= 0) break;
        ++g_net.got;
        g_net.gotBytes += static_cast<uint64_t>(n);
        if (g_online) onDatagram(buf, static_cast<size_t>(n), now);  // else the last ones after we left
    }
}

// ---- interpolation ------------------------------------------------------------------------------
// GTA VI's heading and entity rotation are in radians (not GTA V's degrees). The old 360-degree angleLerp added
// +360 radians (~106.5 deg!) whenever pitch or roll dipped negative, flipping remote cars sideways/upside down and
// spinning them backwards across north (0 / 2*pi).
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
float wrapPi(float a) {
    a = std::fmod(a + kPi, kTwoPi);
    if (a < 0.0f) a += kTwoPi;
    return a - kPi;
}
float angleLerpRad(float a, float b, float t) {
    float r = wrapPi(a + wrapPi(b - a) * t);
    return r < 0.0f ? r + kTwoPi : r;
}
float angleLerpSignedRad(float a, float b, float t) {
    return wrapPi(a + wrapPi(b - a) * t);
}

// Where the remote is drawn now on its timeline: `delay_ms` behind the shared clock
// (the mirror: `mirror_delay_ms` behind our own clock).
uint32_t renderTime(const Remote& rm, uint64_t now) {
    if (rm.localClock) return static_cast<uint32_t>(now - static_cast<uint64_t>(g_cfg.mirrorDelayMs));
    return g_clock.serverNow(now) - static_cast<uint32_t>(g_cfg.delayMs);
}

// The pose at timeline time `t`: between the samples around it, or the last one carried
// forward by its velocity (at most 250 ms). Same as proto/src/timeline.rs.
//
// Past the last one its speed fades to nothing between 250 and 750 ms: a sender whose game stands still (its pause
// menu: the ping thread keeps it on the server, the poses stop) is still. Carried at full speed, a car copy was told
// to drive on from a place that did not move: it ran ahead and was put back every second with its passenger inside.
constexpr int32_t kExtrapolateMs = 250, kStillAfterMs = 750;
float staleSpeed(int32_t pastMs) {
    if (pastMs <= kExtrapolateMs) return 1.0f;
    if (pastMs >= kStillAfterMs) return 0.0f;
    return 1.0f - static_cast<float>(pastMs - kExtrapolateMs) / static_cast<float>(kStillAfterMs - kExtrapolateMs);
}
bool poseAt(const Remote& rm, uint32_t t, Pose& out) {
    if (rm.samples.empty()) return false;
    const auto& last = rm.samples.back();
    if (tdiff(t, last.first) >= 0) {
        int32_t ms = tdiff(t, last.first);
        float dt = static_cast<float>(ms > kExtrapolateMs ? kExtrapolateMs : ms) / 1000.0f;
        out = last.second;
        for (int k = 0; k < 3; ++k) out.pos[k] += last.second.vel[k] * dt;
        float keep = staleSpeed(ms);
        for (int k = 0; k < 3; ++k) out.vel[k] *= keep;
        return true;
    }
    if (tdiff(t, rm.samples.front().first) <= 0) {
        out = rm.samples.front().second;
        return true;
    }
    for (size_t i = rm.samples.size() - 1; i > 0; --i) {
        const auto& a = rm.samples[i - 1];
        const auto& b = rm.samples[i];
        if (tdiff(t, a.first) >= 0) {
            int32_t span = tdiff(b.first, a.first);
            float f = static_cast<float>(tdiff(t, a.first)) / static_cast<float>(span > 0 ? span : 1);
            out = b.second;
            for (int k = 0; k < 3; ++k) {
                out.pos[k] = a.second.pos[k] + (b.second.pos[k] - a.second.pos[k]) * f;
                out.vel[k] = a.second.vel[k] + (b.second.vel[k] - a.second.vel[k]) * f;
            }
            out.heading = angleLerpRad(a.second.heading, b.second.heading, f);
            out.rot[0] = angleLerpSignedRad(a.second.rot[0], b.second.rot[0], f);
            out.rot[1] = angleLerpSignedRad(a.second.rot[1], b.second.rot[1], f);
            out.flags = f < 0.5f ? a.second.flags : b.second.flags;
            return true;
        }
    }
    out = rm.samples.front().second;
    return true;
}

// The pose `ahead` ms after `t` (ahead_ms, lead_ms). Past the newest pose poseAt carries it only 250 ms and fades
// its speed (for a paused sender), and ahead_ms reaches ~380 ms past even with fresh data: a sprinting copy was led
// by a slowed, shortened path and fell 3-8 m back (2026-12-14). A live sender (`t` itself within 250 ms of its
// newest pose) is carried from there at its full speed instead (ahead_live=1).
bool poseAhead(const Remote& rm, uint32_t t, uint32_t ahead, Pose& out) {
    uint32_t want = t + ahead;
    if (!g_cfg.aheadLive || rm.samples.empty()) return poseAt(rm, want, out);
    const auto& last = rm.samples.back();
    int32_t past = tdiff(want, last.first), pastNow = tdiff(t, last.first);
    if (past <= kExtrapolateMs || pastNow > kExtrapolateMs) return poseAt(rm, want, out);
    float dt = static_cast<float>(std::min<int32_t>(past, 1000)) / 1000.0f;
    out = last.second;
    for (int k = 0; k < 3; ++k) out.pos[k] += last.second.vel[k] * dt;
    return true;
}

Vector3 vec(float x, float y, float z) {
    Vector3 v;
    v.x = x;
    v.y = y;
    v.z = z;
    return v;
}

// ---- our own state ------------------------------------------------------------------------------
// Pose flags (protocol v1 left them 0, so an old client simply ignores them):
// bits 0-1 gait (0 still, 1 walk, 2 run, 3 sprint), 2 jumping, 3 falling or ragdoll, 4 ducking,
// 5 in a vehicle, 6 swimming, 7 climbing.
enum : uint8_t {
    GAIT_MASK = 3, F_JUMP = 1 << 2, F_FALL = 1 << 3, F_DUCK = 1 << 4, F_VEHICLE = 1 << 5, F_SWIM = 1 << 6,
    F_CLIMB = 1 << 7,
};

// GET_ENTITY_MODEL: natives.h types it as a 32-bit Hash, but GTA VI's model keys are 64-bit.
uint64_t modelOf(Entity e) { return vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, e); }

uint8_t stateFlags(Ped me) {
    uint8_t f = 0;
    if (TASK::IS_PED_SPRINTING(me)) f |= 3;
    else if (TASK::IS_PED_RUNNING(me)) f |= 2;
    else if (TASK::IS_PED_WALKING(me)) f |= 1;
    if (PED::IS_PED_JUMPING(me)) f |= F_JUMP;
    if (PED::IS_PED_FALLING(me) || PED::IS_PED_RAGDOLL(me)) f |= F_FALL;
    if (PED::IS_PED_DUCKING(me)) f |= F_DUCK;
    if (PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) f |= F_VEHICLE;
    if (PED::IS_PED_SWIMMING(me)) f |= F_SWIM;
    if (PED::IS_PED_CLIMBING(me)) f |= F_CLIMB;
    return f;
}

std::string flagText(uint8_t f) {
    static const char* gait[] = {"still", "walk", "run", "sprint"};
    std::string s = gait[f & GAIT_MASK];
    if (f & F_JUMP) s += "+jump";
    if (f & F_FALL) s += "+cae";
    if (f & F_DUCK) s += "+agachado";
    if (f & F_VEHICLE) s += "+vehiculo";
    if (f & F_SWIM) s += "+nada";
    if (f & F_CLIMB) s += "+trepa";
    return s;
}

// Models the game would not make this session: spawnPed holds the script up to 300 frames
// each time, so a model is tried once and then the fallback is used.
std::vector<uint64_t> g_badModels;
bool badModel(uint64_t m) { return std::find(g_badModels.begin(), g_badModels.end(), m) != g_badModels.end(); }

// The persistent-character natives (Jason and Lucia are "perschars" in this game: their outfit may be
// one of these). Their arguments are guessed, so each call is guarded: a crash here only loses the probe.
uint64_t guarded(uint64_t id, Entity a, bool withArg, bool& ok) {
    __try {
        ok = true;
        return withArg ? vh::invoke<uint64_t>(id, a) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
        return 0;
    }
}

void probePerschar(Ped me) {
    bool ok1 = false, ok2 = false, ok3 = false, ok4 = false;
    uint64_t pc = guarded(0xC2AFEF69CD5E1C47ull, me, true, ok1);  // _GET_PERSCHAR_INDEX_FROM_PED_INDEX(ped)
    uint64_t charHash = guarded(0xE14D40F7F7B2B95Dull, me, true, ok2);  // VI_GET_PERSCHAR_CHARACTER_HASH(ped)
    Entity pcE{};
    std::memcpy(&pcE, &pc, sizeof pc);
    uint64_t outfit = guarded(0x8213FCAC2369AA2Bull, pcE, true, ok3);  // _GET_PERSCHAR_OUTFIT(perschar)
    uint64_t name = guarded(0x39FE8C2E5FF208F9ull, pcE, true, ok4);    // _GET_PERSCHAR_MODEL_NAME(perschar)
    logf("probe: perschar index 0x%llX (%s), character hash 0x%llX (%s), outfit 0x%llX (%s), model name 0x%llX (%s)",
         (unsigned long long)pc, ok1 ? "ok" : "crashed", (unsigned long long)charHash, ok2 ? "ok" : "crashed",
         (unsigned long long)outfit, ok3 ? "ok" : "crashed", (unsigned long long)name, ok4 ? "ok" : "crashed");
    // The same, with the character hash in place of the index (the natives may take either).
    Entity chE{};
    std::memcpy(&chE, &charHash, sizeof charHash);
    uint64_t outfit2 = guarded(0x8213FCAC2369AA2Bull, chE, true, ok3);
    logf("probe: outfit by character hash 0x%llX (%s)", (unsigned long long)outfit2, ok3 ? "ok" : "crashed");
}

// ---- natives probe (hito 2) ----------------------------------------------------------------------
// For the first 20 s in the world, twice a second, what each state native answers about us: shows
// which of them this build implements and what they mean, before the sync relies on them.
void probe(Ped me, uint64_t now) {
    static uint64_t start = 0, last = 0;
    static bool done = false;
    if (done || !g_cfg.probe) return;
    if (!start) {
        start = now;
        struct { const char* name; uint64_t id; } ids[] = {
            {"GET_ENTITY_MODEL", 0x6DEF2C9A2589560Cull}, {"IS_PED_WALKING", 0xD464F8E521B3E7B4ull},
            {"IS_PED_RUNNING", 0xE890D75D3AD79003ull}, {"IS_PED_SPRINTING", 0xD3F03E97A81BA832ull},
            {"IS_PED_JUMPING", 0xFF5F4068312543A6ull}, {"IS_PED_CLIMBING", 0xB74019DCAC1734B0ull},
            {"IS_PED_FALLING", 0x0E3B205C046D5EFDull}, {"IS_PED_RAGDOLL", 0xA7E3A4AAB81B1688ull},
            {"IS_PED_DUCKING", 0x4A3A181499F79EF6ull}, {"IS_PED_SWIMMING", 0xED6A4B3D621CD89Cull},
            {"IS_PED_IN_ANY_VEHICLE", 0xE2DA35F466854298ull}, {"IS_PED_SHOOTING", 0x32F80E5ECB9E97D7ull},
            {"IS_PED_IN_MELEE_COMBAT", 0xE152AEA6B1DF64D3ull}, {"GET_ENTITY_HEALTH", 0x158C3F087DC97878ull},
            {"GET_ENTITY_SPEED", 0x5ACC207E04945AEFull}, {"VI_GET_SECONDARY_PLAYER_PED", 0xDA47D31E9BE29968ull},
            {"GET_VEHICLE_PED_IS_USING", 0xE5D157829F6B52FEull}, {"TASK_JUMP", 0xFB1F984EF51BF79Eull},
            {"SET_PED_DESIRED_MOVE_BLEND_RATIO", 0x8E96ED3AE167D537ull},
        };
        std::string have, missing;
        for (auto& n : ids) (nativeExists(n.id) ? have : missing) += std::string(" ") + n.name;
        logf("probe: natives found:%s", have.c_str());
        if (!missing.empty()) logf("probe: natives NOT in this build:%s", missing.c_str());
        Entity second = vh::invoke<Entity>(0xDA47D31E9BE29968ull);
        probePerschar(me);
        logf("probe: our model 0x%016llX; the other protagonist %s, model 0x%016llX", (unsigned long long)modelOf(me),
             second.valid() ? "exists" : "absent", second.valid() ? (unsigned long long)modelOf(second) : 0ull);
    }
    if (now - start > 20000) {
        done = true;
        logf("probe: done (walk, run, jump, duck and get in a car during those 20 s to see every flag)");
        return;
    }
    if (now - last < 500) return;
    last = now;
    Entity veh = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);
    logf("probe: speed %.2f health %d flags %s | walk %d run %d sprint %d jump %d climb %d fall %d ragdoll %d duck %d swim %d veh %d (model 0x%016llX) shoot %d melee %d",
         ENTITY::GET_ENTITY_SPEED(me), ENTITY::GET_ENTITY_HEALTH(me), flagText(stateFlags(me)).c_str(),
         (int)TASK::IS_PED_WALKING(me), (int)TASK::IS_PED_RUNNING(me), (int)TASK::IS_PED_SPRINTING(me),
         (int)PED::IS_PED_JUMPING(me), (int)PED::IS_PED_CLIMBING(me), (int)PED::IS_PED_FALLING(me),
         (int)PED::IS_PED_RAGDOLL(me), (int)PED::IS_PED_DUCKING(me), (int)PED::IS_PED_SWIMMING(me),
         (int)PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE),
         veh.valid() ? (unsigned long long)modelOf(veh) : 0ull, (int)PED::IS_PED_SHOOTING(me),
         (int)PED::IS_PED_IN_MELEE_COMBAT(me));
}

// ---- recording (hito 2) --------------------------------------------------------------------------
FILE* g_rec = nullptr;
void recordPose(uint64_t now, const Pose& p, uint64_t model) {
    if (!g_cfg.record) return;
    if (!g_rec) {
        std::string safe;
        for (char c : g_cfg.name) safe += (isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') ? c : '_';
        g_rec = _fsopen((g_dir + "vimp-rec-" + safe + ".csv").c_str(), "w", _SH_DENYNO);
        if (!g_rec) return;
        fprintf(g_rec, "t_ms,x,y,z,heading,vx,vy,vz,flags,model\n");
        logf("record: writing vimp-rec-%s.csv", safe.c_str());
    }
    fprintf(g_rec, "%llu,%.3f,%.3f,%.3f,%.2f,%.3f,%.3f,%.3f,%u,0x%016llX\n", (unsigned long long)now, p.pos[0],
            p.pos[1], p.pos[2], p.heading, p.vel[0], p.vel[1], p.vel[2], p.flags, (unsigned long long)model);
    static uint64_t lastFlush = 0;
    if (now - lastFlush > 1000) { fflush(g_rec); lastFlush = now; }
}

void feedMirror(uint64_t now, Pose p, uint64_t model) {
    if (!g_cfg.mirror) return;
    Remote& rm = g_remotes[kMirrorId];
    if (rm.firstSeen == 0) {
        rm.firstSeen = now;
        rm.name = "espejo";
        rm.model = model;
        rm.haveInfo = true;
        rm.localClock = true;
        logf("mirror: on, %d ms behind, %.1f %.1f m aside, model 0x%016llX", g_cfg.mirrorDelayMs, g_cfg.mirrorOffset[0],
             g_cfg.mirrorOffset[1], (unsigned long long)model);
    }
    p.pos[0] += g_cfg.mirrorOffset[0];
    p.pos[1] += g_cfg.mirrorOffset[1];
    pushSample(rm, static_cast<uint32_t>(now), p, 200);  // 10 s at 20 Hz: room for the delay
    rm.lastSeen = now;
}

// ---- other players on the map -------------------------------------------------------------------
// The game's own marker for a companion, attached to the copy, so it moves with it and with the car it sits in. Only
// for players near enough to have a copy here. The game names markers after its own players only: the name tag and
// the player list say who it is.
bool guardedBlipAdd(Ped p, int& out) {
    __try {
        // BLIP_ADD_FOR_ENTITY(blip_style_buddy, ped, the modifier the game's own scripts give with it, 0, no offset, TRUE)
        out = vh::invoke<int>(0x2591839EDC08B3D0ull, static_cast<Hash>(0x811F9939u), p, static_cast<Hash>(0xEA2BE367u), 0, Vector3{}, TRUE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedBlipExists(int blip, bool& out) {
    __try {
        out = vh::invoke<BOOL>(0xBF7F4C4E327D05E8ull, blip) != 0;  // DOES_BLIP_EXIST
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void dropBlip(Remote& rm) {
    if (!rm.blip) return;
    int ref = rm.blip;  // REMOVE_BLIP takes the address of the number
    rm.blip = 0;
    rm.blipOn = Entity{};
    __try {
        vh::invoke<void>(0xB8555AB50D3C3625ull, reinterpret_cast<Any>(&ref));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Twice a second: a marker on each player's copy that has none.
void mapFriendsStep(uint64_t now) {
    static uint64_t next = 0;
    static int made = 0, failed = 0;
    if (now < next) return;
    next = now + 500;
    for (auto& [id, rm] : g_remotes) {
        if (rm.kind != ENTITY_PLAYER || id == kMirrorId) continue;
        bool here = g_cfg.mapFriends && rm.spawned && ENTITY::DOES_ENTITY_EXIST(rm.ped);
        bool exists = false;
        if (rm.blip && (!here || !(rm.blipOn == rm.ped) || (guardedBlipExists(rm.blip, exists) && !exists))) dropBlip(rm);
        if (!here || rm.blip || failed >= 10) continue;
        int b = 0;
        if (guardedBlipAdd(rm.ped, b) && b) {
            rm.blip = b;
            rm.blipOn = rm.ped;
            if (++made <= 10) logf("map: player %u (%s) is marked on the map (marker %d)", id, rm.name.c_str(), b);
        } else {
            logf("map: player %u (%s): the game made no marker (%d of 10 tries)", id, rm.name.c_str(), ++failed);
        }
    }
}

// ---- remote peds --------------------------------------------------------------------------------
void deletePedNow(Remote& rm);
void deletePed(Remote& rm) {
    if (!rm.spawned) return deletePedNow(rm);
    perfspan::Span span(perfspan::g_delete);
    deletePedNow(rm);
}
void deletePedNow(Remote& rm) {
    dropBlip(rm);
    clothes::forget(rm);
    rm.aimOrder = aimorder::State{};
    if (rm.pinnedInterior) INTERIOR::UNPIN_INTERIOR(rm.pinnedInterior), rm.pinnedInterior = 0;
    rm.floating = false;
    if (!rm.spawned) return;
    if (ENTITY::DOES_ENTITY_EXIST(rm.ped)) {
        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(rm.ped, TRUE, TRUE);
        Entity ref = rm.ped;  // the DELETE_* natives take the address of a reference and clear it
        if (rm.kind == ENTITY_VEHICLE) vh::invoke<void>(0x73B58F071DF56F62ull, reinterpret_cast<Any>(&ref));  // DELETE_VEHICLE
        else PED::DELETE_PED(reinterpret_cast<Any>(&ref));
        if (ENTITY::DOES_ENTITY_EXIST(rm.ped)) {
            ref = rm.ped;
            ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
        }
    }
    rm.spawned = false;
    rm.ped = Ped{};
}

// ---- stage 2: vehicles, weapons, health (remote side) ---------------------------------------
Entity pedInSeat(Vehicle v, int seat) { return vh::invoke<Entity>(0x8F49AC9944BF22DDull, v, seat); }  // GET_PED_IN_VEHICLE_SEAT

// This game's handle of vehicle `net`: a remote's copy we made, or one of our own.
Vehicle vehicleFor(uint16_t net) {
    if (!net) return Vehicle{};
    auto f = g_remotes.find(net);
    if (f != g_remotes.end() && f->second.kind == ENTITY_VEHICLE && f->second.spawned) return f->second.ped;
    for (auto& [local, mv] : g_myVehicles)
        if (mv.net == net) return mv.veh;
    return crowd::carOf(net);
}

// CLEAR_AREA (VI: position, radius, flags), guarded: the flags are a guess.
bool clearArea(const float at[3], float radius) {
    __try {
        vh::invoke<void>(0x15882A4EC477D569ull, vec(at[0], at[1], at[2]), radius, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Where a remote's copy appears, the game may have its own car: the same parked car exists in every game, and
// the one the remote took is still parked here. Two cars in one place push each other apart (seen as the
// remote flying with its car), so that spot is cleared first. Mission entities (copies, our own cars, remote
// peds) are not the game's to clear; we skip it when we stand there ourselves.
void clearForCopy(uint16_t id, const float at[3]) {
    if (g_cfg.carClear <= 0) return;
    Ped me = PLAYER::PLAYER_PED_ID();
    Vector3 m = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    float dx = m.x - at[0], dy = m.y - at[1], dz = m.z - at[2];
    if (std::sqrt(dx * dx + dy * dy + dz * dz) < g_cfg.carClear + 3.0f) {
        logf("vehicle %u: not clearing its spot, we are %.1f m from it", id, std::sqrt(dx * dx + dy * dy + dz * dz));
        return;
    }
    // Every copy we make is a mission entity, which CLEAR_AREA should leave be; in case this game's does not,
    // no clearing with another remote player or car there. The one getting into this car (it stands at the
    // spot) does not count: it is why the spot is cleared.
    for (auto& [oid, o] : g_remotes) {
        if (oid == id || !o.spawned || !ENTITY::DOES_ENTITY_EXIST(o.ped)) continue;
        if (o.kind == ENTITY_PLAYER && o.vehNet == id) continue;
        Vector3 c = ENTITY::GET_ENTITY_COORDS(o.ped, FALSE);
        float ox = c.x - at[0], oy = c.y - at[1], oz = c.z - at[2];
        if (std::sqrt(ox * ox + oy * oy + oz * oz) < g_cfg.carClear + 3.0f) {
            logf("vehicle %u: not clearing its spot, %s %u is there", id, o.kind == ENTITY_VEHICLE ? "remote car" : "player", oid);
            return;
        }
    }
    bool ok = clearArea(at, g_cfg.carClear);
    logf("vehicle %u: cleared %.1f m around its spot%s", id, g_cfg.carClear, ok ? "" : " (CLEAR_AREA failed, guarded)");
}

void setState(uint16_t id, Remote& rm, const std::string& st, uint64_t now) {
    if (rm.state == st) return;
    if (!rm.crowd) logf("entity %u (%s): %s -> %s", id, rm.kind == ENTITY_VEHICLE ? "car" : rm.name.c_str(), rm.state.c_str(), st.c_str());
    rm.state = st;
    rm.stateSince = now;
}

// Someone where a remote car's copy would appear: the game's create task then waits for the spot and never ends
// (two tries of 12 s each, 15:07 on 2026-12-10, with us 0.9 m away; ViceHook gives up after 300 ticks and our
// script stands still meanwhile). Its own driver does not count.
const char* spotTaken(uint16_t id, const float at[3]) {
    auto near3 = [&](const Vector3& c) {
        float dx = c.x - at[0], dy = c.y - at[1], dz = c.z - at[2];
        return dx * dx + dy * dy + dz * dz < 3.0f * 3.0f;
    };
    if (near3(ENTITY::GET_ENTITY_COORDS(PLAYER::PLAYER_PED_ID(), FALSE))) return "we stand there";
    for (auto& [oid, o] : g_remotes) {
        if (oid == id || o.crowd || !o.spawned || !ENTITY::DOES_ENTITY_EXIST(o.ped)) continue;
        if (o.kind == ENTITY_PLAYER && o.vehNet == id) continue;
        if (near3(ENTITY::GET_ENTITY_COORDS(o.ped, FALSE))) return o.kind == ENTITY_VEHICLE ? "another car is there" : "a player stands there";
    }
    return nullptr;
}

// A remote car's copy, just made.
void carMade(Remote& rm, Vehicle v, uint64_t model) {
    rm.ped = v;
    rm.spawned = true;
    rm.spawnedModel = model;
    rm.carPlaced = false;  // put at its pose at once on the first frame (driveVehicle)
    rm.carPrevT = 0;
    rm.carRestAgl = 0;
    rm.engineOn = false;
    rm.engineNearWoke = false;
    rm.park = {};
    rm.carDriveAct = 0;
    rm.carDriveLogN = 0;
    rm.carDriveHeading = 0;
    rm.spawnFails = 0;
    rm.doorLock = 0;
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(v, TRUE, TRUE);
    ENTITY::SET_ENTITY_INVINCIBLE(v, TRUE);
}

// The remote's model, then (every third try) car_fallback or, when that is the same model, another of /car's;
// never given up: every 3 s, then every 10 s after four failures. Not while someone stands where it goes.
// Runs on the spawn fiber: re-looks up g_remotes after spawnVehicle() yields.
bool trySpawnVehicle(uint16_t id, uint64_t now) {
    auto f = g_remotes.find(id);
    if (f == g_remotes.end() || f->second.spawned || f->second.left || f->second.kind != ENTITY_VEHICLE || !f->second.haveInfo) return false;
    Remote& rm0 = f->second;
    Pose p;
    if (!poseAt(rm0, renderTime(rm0, now), p)) return false;
    if (Vehicle had = crowd::handed(rm0.owner, p.pos); had.valid()) {  // the very car they took (crowd.h)
        carMade(rm0, had, rm0.model);
        setState(id, rm0, "made", now);
        logf("vehicle %u (owner %u): the car they took, as it stands here", id, rm0.owner);
        return true;
    }
    if (const char* why = spotTaken(id, p.pos)) {
        setState(id, rm0, std::string("waiting: ") + why, now);
        rm0.nextSpawnTry = now + 1000;
        return true;
    }
    uint64_t wantedModel = rm0.model;
    uint64_t other = g_cfg.carFallback && g_cfg.carFallback != wantedModel ? g_cfg.carFallback
                   : wantedModel != 0xC90B5928E300DA7Full ? 0xC90B5928E300DA7Full : 0xAB8A9425D879B1C4ull;
    bool fallback = rm0.spawnFails % 3 == 2;
    uint64_t model = fallback ? other : wantedModel;
    if (rm0.spawnFails == 0) clearForCopy(id, p.pos);
    ++rm0.spawnTries;
    char st[48];
    snprintf(st, sizeof st, "creating (try %d%s)", rm0.spawnTries, fallback ? ", fallback" : "");
    setState(id, rm0, st, now);
    Vehicle v;
    BOOL ok = spawnVehicle(model, vec(p.pos[0], p.pos[1], p.pos[2]), p.heading, &v);
    uint64_t after = nowMs();
    f = g_remotes.find(id);
    if (f == g_remotes.end() || f->second.left || f->second.spawned || f->second.kind != ENTITY_VEHICLE) {
        if (ok && v.valid()) {
            Remote gone;
            gone.kind = ENTITY_VEHICLE, gone.ped = v, gone.spawned = true;
            deletePed(gone);
        }
        return true;
    }
    Remote& rm = f->second;
    if (!ok || !v.valid()) {
        ++rm.spawnFails;
        rm.nextSpawnTry = after + (rm.spawnFails >= 4 ? 10000 : 3000);
        logf("vehicle %u: spawnVehicle 0x%016llX%s failed after %llu ms (try %d); trying again in %d s, its driver hidden meanwhile",
             id, (unsigned long long)model, fallback ? " (fallback)" : "", (unsigned long long)(after - now), rm.spawnTries,
             rm.spawnFails >= 4 ? 10 : 3);
        snprintf(st, sizeof st, "failed %d times (%llu ms)", rm.spawnFails, (unsigned long long)(after - now));
        setState(id, rm, st, after);
        return true;
    }
    carMade(rm, v, model);
    setState(id, rm, "made", after);
    if (fallback) logf("vehicle %u: its model 0x%016llX would not load; made 0x%016llX instead", id, (unsigned long long)rm.model,
                       (unsigned long long)model);
    // Do NOT call SET_VEHICLE_ENGINE_ON here while the car is empty / far away: in build 1.0.2.1
    // (0x14076792E) setting bit 2 early causes later SET_VEHICLE_ENGINE_ON(..., instantly=FALSE)
    // calls to return early without running the driver check or starting engine audio (0x140768580).
    logf("vehicle %u (owner %u): 0x%016llX created in %llu ms", id, rm.owner, (unsigned long long)model,
         (unsigned long long)(after - now));
    return true;
}

// A remote vehicle: placed on its timeline every frame (position, pitch, roll, heading), with its
// velocity so it moves between placings.
// Mark a friend driving a remote car as our ally and its exclusive driver so the game does not auto-shuffle us
// across from the passenger seat into seat -1 ("getting in at seat -3, jacking", 2026-12-11).
bool guardedFriendDriver(Vehicle v, Entity drv, Ped me) {
    __try {
        if (drv.valid() && me.valid())
            PED::SET_PED_RELATIONSHIP_GROUP_HASH(drv, PED::GET_PED_RELATIONSHIP_GROUP_HASH(me));
        VEHICLE::SET_VEHICLE_EXCLUSIVE_DRIVER(v, drv, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool guardedVehDriveTo(Entity drv, Vehicle v, Vector3 dest, float speed) {
    __try {
        // 0xC0000 (786432) = ShortestPath | IgnorePathing without StopAtTrafficLights / StopBeforeVehicles / AvoidPeds,
        // so the AI copy holds throttle matching the real driver instead of slamming brakes at intersections.
        TASK::TASK_VEHICLE_DRIVE_TO_COORD(drv, v, dest, speed, 0, 0, 786432, 1.0f, 1.0f);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool guardedVehForwardSpeed(Vehicle v, float speed) {
    __try {
        VEHICLE::SET_VEHICLE_FORWARD_SPEED(v, speed, FALSE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool guardedVehActive(Vehicle v) {
    __try {
        VEHICLE::SET_VEHICLE_ACTIVE_DURING_PLAYBACK(v, TRUE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool guardedSteerBias(Vehicle v, float bias) {
    __try {
        VEHICLE::SET_VEHICLE_STEER_BIAS(v, bias);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Read-only diagnostic for build 1.0.2.1 (PE 1794606036): inspects EngineComponent, TransmissionComponent,
// VehicleControlComponent, and audVehicleAudioEntity so we can compare our own working car against remote cars.
struct VehAudioSnap {
    uint32_t entityId = 0, engFlags = 0, subCount = 0;
    uint8_t subRun = 0, hb = 0, audAC = 0, aud120 = 0, aud680 = 0;
    int32_t gear = -99, audType = -99;
    float rpm = -1.f, minRpm = -1.f, maxRpm = -1.f, rev = -1.f, thr = -1.f, brk = -1.f, s5d8 = -1.f, s5dc = -1.f;
};

bool readVehAudioSnap(Vehicle v, VehAudioSnap& out) {
    if (getGameVersion() != 1794606036u || !v.valid()) return false;
    auto* base = reinterpret_cast<uint8_t*>(getGameBase());
    if (!base) return false;
    __try {
        using ResolveFn = uint8_t* (*)(const Entity*);
        using CompFn = uint8_t* (*)(uint32_t);
        using FloatFn = float (*)(uint8_t*);
        using ByteFn = uint8_t (*)(uint8_t*);
        uint8_t* ent = reinterpret_cast<ResolveFn>(base + 0x007BA630)(&v);
        if (!ent) return false;
        uint32_t eid = *reinterpret_cast<uint32_t*>(ent + 0x9C);
        out.entityId = eid;
        if (uint8_t* eng = reinterpret_cast<CompFn>(base + 0x050572A0)(eid)) {
            out.engFlags = *reinterpret_cast<uint32_t*>(eng + 0x10);
            out.subCount = *reinterpret_cast<uint32_t*>(eng + 0xEC);
            auto* sub = *reinterpret_cast<uint8_t**>(eng + 0xF0);
            if (out.subCount > 0 && sub) {
                out.rpm = *reinterpret_cast<float*>(sub + 0x34);
                out.minRpm = *reinterpret_cast<float*>(sub + 0x70);
                out.maxRpm = *reinterpret_cast<float*>(sub + 0x74);
                out.subRun = *reinterpret_cast<uint8_t*>(sub + 0xEC);
            }
        }
        if (uint8_t* tr = reinterpret_cast<CompFn>(base + 0x05056860)(eid)) {
            out.gear = *reinterpret_cast<int32_t*>(tr + 0xD4);
            out.rev = *reinterpret_cast<float*>(tr + 0x68);
        }
        if (uint8_t* ctrl = reinterpret_cast<CompFn>(base + 0x04EC2D10)(eid)) {
            out.thr = reinterpret_cast<FloatFn>(base + 0x04EC2D60)(ctrl);
            out.brk = reinterpret_cast<FloatFn>(base + 0x04EC2F00)(ctrl);
            out.hb = reinterpret_cast<ByteFn>(base + 0x04FCF9D0)(ctrl);
        }
        if (uint8_t* aud = reinterpret_cast<CompFn>(base + 0x0506C3D0)(eid)) {
            out.audType = *reinterpret_cast<int32_t*>(aud + 0x33C);
            out.audAC = *reinterpret_cast<uint8_t*>(aud + 0xAC);
            out.aud120 = *reinterpret_cast<uint8_t*>(aud + 0x120);
            out.aud680 = *reinterpret_cast<uint8_t*>(aud + 0x680);
            out.s5d8 = *reinterpret_cast<float*>(aud + 0x5D8);
            out.s5dc = *reinterpret_cast<float*>(aud + 0x5DC);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The pedals of the car we drive, as the game has them this frame.
bool readPedals(Vehicle v, pedals::Pedals& out) {
    if (getGameVersion() != 1794606036u || !v.valid()) return false;
    auto* base = reinterpret_cast<uint8_t*>(getGameBase());
    if (!base) return false;
    __try {
        uint8_t* ent = reinterpret_cast<uint8_t* (*)(const Entity*)>(base + 0x007BA630)(&v);
        if (!ent) return false;
        uint8_t* ctrl = reinterpret_cast<uint8_t* (*)(uint32_t)>(base + 0x04EC2D10)(*reinterpret_cast<uint32_t*>(ent + 0x9C));
        if (!ctrl) return false;
        using FloatFn = float (*)(uint8_t*);
        out.steer = reinterpret_cast<FloatFn>(base + 0x054943E0)(ctrl);
        out.throttle = reinterpret_cast<FloatFn>(base + 0x04EC2D60)(ctrl);
        out.brake = reinterpret_cast<FloatFn>(base + 0x04EC2F00)(ctrl);
        out.hand = reinterpret_cast<uint8_t (*)(uint8_t*)>(base + 0x04FCF9D0)(ctrl) != 0;
        VehAudioSnap s;
        if (readVehAudioSnap(v, s) && s.subRun && std::fabs(s.maxRpm - s.minRpm) > 1.f)  // the two are named the wrong way round
            out.revs = std::clamp((s.rpm - s.maxRpm) / (s.minRpm - s.maxRpm), 0.f, 1.f);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// A copy's pedals for this frame, by the game's own script function. 0x20000: over whatever the stand-in driver
// asks for (his own orders win over a plain one).
bool writePedals(Vehicle v, const pedals::Pedals& p, bool steer) {
    __try {
        constexpr int kOverAll = 0x20000;
        auto put = [&](uint64_t what, float is) { vh::invoke<void>(0x67ECBD982B3D09A5ull, v, what, is, kOverAll); };
        if (steer) put(0x74D5E091ull, p.steer);
        put(0xEA0151DCull, p.throttle);
        put(0x0E83633Cull, p.brake);
        put(0x281E61A5ull, p.hand ? 1.f : 0.f);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// What a car's engine sounds like, in the numbers the game's own sound code works with (build 1.0.2.1: its update at
// 0x83D260, what it hands to the synthesizer at 0x83B2F0): revs and load (0..1) and the two volumes of its level, one
// of five (0x506CB70): the model's own, one more with a tuned exhaust.
struct EngineSound {
    float revs = -1, load = -1, volA = -1, volB = -1, speed = -1;
    int level = -1;
    uint8_t set = 0, near_ = 0, flags = 0;
};
uint8_t* audioOf(uint32_t entityId) {
    auto* base = reinterpret_cast<uint8_t*>(getGameBase());
    return base ? reinterpret_cast<uint8_t* (*)(uint32_t)>(base + 0x0506C3D0)(entityId) : nullptr;
}
bool readEngineSound(uint32_t entityId, EngineSound& out) {
    if (getGameVersion() != 1794606036u) return false;
    auto* base = reinterpret_cast<uint8_t*>(getGameBase());
    __try {
        uint8_t* aud = audioOf(entityId);
        if (!aud || *reinterpret_cast<int32_t*>(aud + 0x33C) != 3) return false;  // 3: a car's
        uint8_t* parts = reinterpret_cast<uint8_t* (*)(uint8_t*)>((*reinterpret_cast<uintptr_t**>(aud))[0x160 / 8])(aud);
        if (!parts) return false;
        uint8_t* engines = reinterpret_cast<uint8_t* (*)(uint8_t*, uint32_t)>(base + 0x04DD9C70)(parts, 0x1324C9DAu);
        if (!engines || *reinterpret_cast<int32_t*>(engines + 0x78) < 1) return false;
        uint8_t* e = *reinterpret_cast<uint8_t**>(engines + 0x68);
        if (!e || *reinterpret_cast<uint8_t**>(e + 0x10) != engines) return false;
        out.revs = *reinterpret_cast<float*>(e + 0x240);
        out.load = *reinterpret_cast<float*>(e + 0x218);
        out.volA = *reinterpret_cast<float*>(e + 0x4A0);
        out.volB = *reinterpret_cast<float*>(e + 0x4A4);
        out.set = *reinterpret_cast<uint8_t*>(e + 0x4B5);
        out.speed = *reinterpret_cast<float*>(aud + 0x5DC);
        out.near_ = *reinterpret_cast<uint8_t*>(aud + 0x120) & 1;
        out.flags = *reinterpret_cast<uint8_t*>(aud + 0x680);
        out.level = static_cast<int>(reinterpret_cast<float (*)(uint8_t*)>(base + 0x0506CB70)(aud));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Sets how a copy's engine sounds, in the car's own sound variables (0x4EBEEB0, which the game itself uses for it; it
// only writes one the car has). The gas and the revs wear off by themselves in a few frames when no longer set.
bool writeSound(Vehicle v, const pedals::Sound& snd, bool loud) {
    if (getGameVersion() != 1794606036u || !v.valid()) return false;
    auto* base = reinterpret_cast<uint8_t*>(getGameBase());
    if (!base) return false;
    __try {
        uint8_t* ent = reinterpret_cast<uint8_t* (*)(const Entity*)>(base + 0x007BA630)(&v);
        uint8_t* aud = ent ? audioOf(*reinterpret_cast<uint32_t*>(ent + 0x9C)) : nullptr;
        if (!aud) return false;
        auto put = [&](uint32_t what, float is) {
            return reinterpret_cast<bool (*)(uint8_t*, uint32_t, float)>(base + 0x04EBEEB0)(aud, what, is);
        };
        bool ok = true;
        if (snd.gas != 0) {
            ok = put(0xC3ED6872u, snd.gas);
            ok = put(0xAB3BA483u, snd.revs) && ok;
            put(0x3C3E8100u, snd.gas > 0 ? 1.f : 0.f);
        }
        if (loud) ok = put(0xD4AF336Bu, 1.f) && ok;
        return ok;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Whether a moving copy's engine runs or only idles: read twice a second, said every ten seconds.
void soundCheck(uint16_t id, Remote& rm, float speed, bool told, uint64_t now) {
    if (now - rm.soundAt < 500) return;
    rm.soundAt = now;
    VehAudioSnap s;
    if (speed < 3.f || !readVehAudioSnap(rm.ped, s) || s.rpm < 0) return;
    ++rm.soundN;
    rm.soundRpm += s.rpm;
    if (s.rpm <= 110.f) ++rm.soundIdle;
    if (told) ++rm.soundTold;
    if (rm.soundN < 20) return;
    logf("car %u: engine while moving: idle in %d of %d readings, rpm %.0f on average; now %.1f m/s, rpm %.0f, gear %d, throttle %.2f, "
         "brake %.2f; driver's own pedals in %d", id, rm.soundIdle, rm.soundN, rm.soundRpm / rm.soundN, speed, s.rpm, s.gear, s.thr, s.brk,
         rm.soundTold);
    rm.soundN = rm.soundIdle = rm.soundTold = 0;
    rm.soundRpm = 0;
}

void logVehAudioDiag(const char* tag, Vehicle v) {
    VehAudioSnap s;
    if (!readVehAudioSnap(v, s)) return;
    logf("aud [%s]: id=%u eng=0x%X sub=%u run=%u rpm=%.0f (%.0f..%.0f) gear=%d rev=%.2f thr=%.2f brk=%.2f hb=%u | "
         "type=%d ac=%u f120=0x%02X f680=0x%02X s5d8=%.1f s5dc=%.1f",
         tag, s.entityId, s.engFlags, s.subCount, (unsigned)s.subRun, s.rpm, s.minRpm, s.maxRpm,
         s.gear, s.rev, s.thr, s.brk, (unsigned)s.hb, s.audType, (unsigned)s.audAC,
         (unsigned)s.aud120, (unsigned)s.aud680, s.s5d8, s.s5dc);
}

void driveVehicle(uint16_t id, Remote& rm, uint64_t now) {
    if (!ENTITY::DOES_ENTITY_EXIST(rm.ped)) {
        if (!rm.crowd) logf("vehicle %u: the game removed our copy; creating it again", id);
        rm.spawned = false;
        rm.ped = Vehicle{};
        rm.nextSpawnTry = now + 1000;
        return;
    }
    // We get into it, or sit at its wheel: it stands still for us, then it is ours to drive (crowd.h).
    if (rm.takenAt && now - rm.takenAt < 2000) {
        if (!rm.taken) writePedals(rm.ped, pedals::hold(pedInSeat(rm.ped, -1).valid()), false);
        return;
    }
    rm.takenAt = rm.toldTaken = 0, rm.taken = false;
    Pose p;
    if (!poseAt(rm, renderTime(rm, now), p)) return;
    Vector3 cur = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
    float dx = p.pos[0] - cur.x, dy = p.pos[1] - cur.y, dz = p.pos[2] - cur.z;
    float err = std::sqrt(dx * dx + dy * dy + dz * dz), errH = std::sqrt(dx * dx + dy * dy);
    if (rm.localClock || g_cfg.observe) {
        // A real remote's driver: the player whose vehicle node names this car, seat -1.
        int driver = -1;
        for (auto& [pid, pr] : g_remotes)
            if (pr.kind == ENTITY_PLAYER && pr.vehNet == id && pr.seat < 0) driver = pr.spawned && pedInSeat(rm.ped, -1) == pr.ped ? 1 : 0;
        for (MirrorStats* m : {&g_mstats, &g_mtotal}) {
            ++m->carN;
            m->carErrSum += err;
            if (err > m->carErrMax) m->carErrMax = err;
            if (-dz > m->carRiseMax) m->carRiseMax = -dz;
            if (driver >= 0) { ++m->carDriverN; m->carDriverIn += driver; }
        }
    }
    // Driven like a car, not put there every frame. SET_ENTITY_COORDS every frame (the old way) lifted the car by
    // the game's placing offset (0.81 m in the mirror test of 11:21) and fought its physics: a car in the air,
    // jumping. Now: put at its pose once (and again only when far off), with SET_ENTITY_COORDS_NO_OFFSET, then
    // steered there by its velocity, the pose's plus a pull toward where it should be; up and down left to its
    // own physics (gravity, its wheels on our ground) unless far off. Pitch, roll and heading follow the pose.
    // Drive throttle, brake/reverse lights, steering wheel and engine audio from the pose's forward speed and yaw rate
    // before applying exact pose rotation/velocity (moving by velocity alone left throttle at 0 -> silent engine and
    // stiff wheels/driver).
    float fx = -std::sin(p.heading), fy = std::cos(p.heading);
    float fwd = p.vel[0] * fx + p.vel[1] * fy;
    if (rm.carPrevT && now > rm.carPrevT && now - rm.carPrevT < 500) {
        float dt = static_cast<float>(now - rm.carPrevT) / 1000.0f;
        float dh = wrapPi(p.heading - rm.carPrevH);
        rm.carYawRate = rm.carYawRate * 0.8f + (dh / dt) * 0.2f;
        rm.carSmoothFwd = rm.carSmoothFwd * 0.85f + fwd * 0.15f;
        if (now - rm.carAccelAt >= 250) {
            float adt = rm.carAccelAt ? static_cast<float>(now - rm.carAccelAt) / 1000.0f : 0.25f;
            rm.carAccel = (rm.carSmoothFwd - rm.carPrevFwd) / (adt > 0.05f ? adt : 0.25f);
            rm.carPrevFwd = rm.carSmoothFwd;
            rm.carAccelAt = now;
        }
    } else {
        rm.carYawRate = 0;
        rm.carSmoothFwd = fwd;
        rm.carPrevFwd = fwd;
        rm.carAccel = 0;
        rm.carAccelAt = now;
    }
    rm.carPrevH = p.heading;
    Entity drvNow = pedInSeat(rm.ped, -1);
    if (drvNow.valid()) {
        Vector3 mp = ENTITY::GET_ENTITY_COORDS(PLAYER::PLAYER_PED_ID(), FALSE);
        float dmx = cur.x - mp.x, dmy = cur.y - mp.y;
        float distMe = std::sqrt(dmx * dmx + dmy * dmy);
        if (!rm.engineOn) {
            VEHICLE::SET_VEHICLE_UNDRIVEABLE(rm.ped, FALSE);
            VEHICLE::SET_VEHICLE_KEEP_ENGINE_ON_WHEN_ABANDONED(rm.ped, TRUE);
            // instantly=FALSE so the engine actually cranks/starts its audio synth (0x140768580);
            // disableAutoStart=TRUE so the game does not shut it off while an AI copy sits in seat -1.
            VEHICLE::SET_VEHICLE_ENGINE_ON(rm.ped, TRUE, FALSE, TRUE);
            bool actOk = guardedVehActive(rm.ped);
            float eh = VEHICLE::GET_VEHICLE_ENGINE_HEALTH(rm.ped);
            rm.engineOn = true;
            rm.engineNearWoke = distMe < 45.0f;
            if (!rm.crowd) logf("car %u: engine on (dist %.1f m, health %.2f, active_playback %s)", id, distMe, eh, actOk ? "ok" : "faulted");
        } else if (!rm.engineNearWoke && distMe < 45.0f) {
            // The car originally started far away (unloaded / out of audio range): cycle OFF->ON once now that it
            // is near us so 0x140767660 actually runs 0x140767D60 + 0x140768580 with audio streamed in.
            VEHICLE::SET_VEHICLE_ENGINE_ON(rm.ped, FALSE, TRUE, TRUE);
            VEHICLE::SET_VEHICLE_ENGINE_ON(rm.ped, TRUE, FALSE, TRUE);
            rm.engineNearWoke = true;
            if (!rm.crowd) logf("car %u: engine re-cranked near us (dist %.1f m)", id, distMe);
        }
        float steer = std::fabs(rm.carSmoothFwd) > 0.5f ? std::clamp(rm.carYawRate * 0.65f, -1.0f, 1.0f) : 0.0f;
        guardedSteerBias(rm.ped, steer);
        // Keep the AI driver holding positive throttle: aim 120 m ahead with target speed above actual speed so the
        // AI never thinks it is overspeeding and slams the brakes, and refresh every 1.5 s (or on a >25 deg turn)
        // instead of tearing down the task every 400 ms.
        int wantDrive = rm.carSmoothFwd > 0.8f ? 1 : 0;
        bool turned = std::fabs(wrapPi(p.heading - rm.carDriveHeading)) > 0.45f;
        if (wantDrive && (rm.carDriveAct != 1 || now - rm.carDriveAt >= 1500 || turned)) {
            Vector3 ahead = vec(p.pos[0] + fx * 120.0f, p.pos[1] + fy * 120.0f, p.pos[2]);
            float spd = std::clamp(rm.carSmoothFwd + 12.0f, 15.0f, 80.0f);
            bool ok = guardedVehDriveTo(drvNow, rm.ped, ahead, spd);
            if (!rm.crowd && rm.carDriveLogN < 10) {
                ++rm.carDriveLogN;
                logf("car %u: drive_to_coord (spd %.1f m/s, steer %.2f, eng_spd %.1f): %s",
                     id, spd, steer, ENTITY::GET_ENTITY_SPEED(rm.ped), ok ? "ok" : "faulted");
            }
            rm.carDriveAct = 1;
            rm.carDriveAt = now;
            rm.carDriveHeading = p.heading;
        } else if (!wantDrive && rm.carDriveAct != 0) {
            TASK::CLEAR_PED_TASKS(drvNow, FALSE, FALSE);
            rm.carDriveAct = 0;
            rm.carDriveAt = now;
        }
        // The pedals are its real driver's, not the stand-in's: he brakes against the speed we give the car, and the
        // engine idled at full speed (12-12: 16 of 17 readings with his foot on the brake).
        if (g_cfg.carPedals) {
            // Its driver's game stands still (no poses for a while): their last pedals are not what the car does.
            bool stalled = !rm.samples.empty() && tdiff(renderTime(rm, now), rm.samples.back().first) >= kStillAfterMs;
            bool told = rm.pedalsAt && now - rm.pedalsAt < pedals::kFreshMs && !stalled;
            pedals::Pedals its = told ? rm.pedals : pedals::guess(rm.carSmoothFwd, rm.carAccel);
            pedals::Pedals ask = rm.park.on ? pedals::hold(true) : pedals::forCopy(its, rm.carSmoothFwd);
            // One car the game will not take pedals for (a model without them, a car in a bad state) leaves the others
            // be; only when three different cars refuse does it look like this game build: then off for all.
            static int carsRefused = 0;
            if (carsRefused < 3 && !rm.pedalsRefused && !rm.park.on) {  // parked: held further down
                if (told) guardedSteerBias(rm.ped, 0);  // it is added to the wheel's own
                if (!writePedals(rm.ped, ask, told)) {
                    rm.pedalsRefused = true;
                    ++carsRefused;
                    logf("car %u: the game refused its pedals: off for this car%s", id, carsRefused >= 3 ? " (3 cars now: off for all)" : "");
                }
            }
            rm.revs = pedals::smooth(rm.revs, std::max(its.revs, 0.f), rm.revsAt ? (now - rm.revsAt) / 1000.f : 0.f);
            rm.revsAt = now;
            static int soundSaid = -1;
            if (!rm.crowd) {
                bool ok = writeSound(rm.ped, pedals::soundOf(its, ask, rm.revs), g_cfg.carLoud);
                if (soundSaid != (ok ? 1 : 0)) logf("car %u: its driver's revs in its sound: %s", id, ok ? "ok" : "the car has no such variables");
                soundSaid = ok ? 1 : 0;
            }
        }
        soundCheck(id, rm, std::fabs(rm.carSmoothFwd), rm.pedalsAt && now - rm.pedalsAt < pedals::kFreshMs, now);
    } else if (rm.engineOn) {
        rm.engineOn = false;
        rm.engineNearWoke = false;
        rm.carDriveAct = 0;
    }

    // Measure ground clearance so the car's wheels cannot sink into the map floor.
    float agl = ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(rm.ped, FALSE);
    bool haveGround = agl > -5.0f && agl < 5.0f;
    if (rm.carRide > 0.1f && rm.carRide < 3.0f) {
        rm.carRestAgl = rm.carRide;
    } else if (haveGround && std::fabs(p.vel[2]) < 0.5f) {
        float poseAgl = agl + dz;
        if (poseAgl >= 0.25f && poseAgl <= 2.0f) {
            if (rm.carRestAgl <= 0.0f) rm.carRestAgl = poseAgl;
            else rm.carRestAgl = rm.carRestAgl * 0.95f + poseAgl * 0.05f;
        }
    }
    float floorZ = (haveGround && rm.carRestAgl > 0.0f) ? (cur.z - agl + rm.carRestAgl) : -1e9f;
    float targetZ = std::max(p.pos[2], floorZ);
    // On its wheels there: on its wheels here, on our own floor, be it higher or lower than theirs. More than 1.5 m
    // apart it is another floor (a bridge ours has not loaded): the pose's height then.
    if (floorZ > -1e8f && rm.carRide > 0.1f) {
        if (std::fabs(p.pos[2] - floorZ) > 1.5f) floorZ = -1e9f, targetZ = p.pos[2];
        else if (p.flags & kCarOnGround) targetZ = floorZ;
    }

    float poseSpeed = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1]);
    // In the ground: lifted out first. Ours to hold only while nobody of this game drives it.
    bool level = std::fabs(targetZ - cur.z) < (rm.carRide > 0.1f ? (rm.park.on ? 0.35f : 0.2f) : 1.5f);
    bool wasParked = rm.park.on;
    bool parked = rm.park.step(poseSpeed, errH, rm.carPlaced && level, now);
    if (parked) {
        // Parked: do not overwrite rotation/velocity every frame (that made the wheels/suspension twitch upward
        // while stationary). Let the car rest naturally on its 4 wheels, held there by its brakes (parking.h).
        if (!wasParked) vh::invoke<void>(0x91692E90E3664484ull, rm.ped, vec(0.f, 0.f, 0.f));  // SET_ENTITY_VELOCITY
        if (!drvNow.valid() || drvNow != PLAYER::PLAYER_PED_ID()) writePedals(rm.ped, pedals::hold(drvNow.valid()), false);
        rm.carPrevZ = cur.z;
        rm.carPrevT = now;
        rm.lastErr = err;
        agl = ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(rm.ped, FALSE);
    } else {
        if (wasParked) VEHICLE::SET_VEHICLE_HANDBRAKE(rm.ped, FALSE);
        bool snap = !rm.carPlaced || errH > g_cfg.carSnap || std::fabs(targetZ - cur.z) > 3.0f;
        if (snap) {
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(rm.ped, vec(p.pos[0], p.pos[1], targetZ), FALSE, FALSE, FALSE, -1.0f);
            cur.x = p.pos[0];
            cur.y = p.pos[1];
            cur.z = targetZ;
            if (rm.carPlaced) ++rm.car.snaps;
            rm.carPlaced = true;
        } else if (floorZ > -1e8f && cur.z < floorZ - 0.08f) {
            // Emergency hard floor barrier only if wheels actually sink >8 cm below rest height (a 1 cm threshold
            // fired SET_ENTITY_COORDS_NO_OFFSET 6-17 times/sec on normal suspension compression, glitching audio).
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(rm.ped, vec(cur.x, cur.y, floorZ), FALSE, FALSE, FALSE, -1.0f);
            cur.z = floorZ;
            ++rm.car.floorClamps;
        }
        // p5=FALSE (non-warp): p5=TRUE enters CVehicle::SetMatrix's teleport reset (0x14506DEA7/0x14506E02F/0x14506E04C)
        // which zeroes wheel spin/contacts and sets vehPhys+0x229|=2 every frame, locking RPM at idle (105) and gear at 1.
        vh::invoke<void>(0x0121BBE16337CEB2ull, rm.ped, vec(p.rot[0], p.rot[1], p.heading), 2, FALSE);  // SET_ENTITY_ROTATION
        float vx = p.vel[0], vy = p.vel[1], vz = p.vel[2];
        if (!snap) {
            float pull = g_cfg.carPull, cx = dx * pull, cy = dy * pull, c = std::sqrt(cx * cx + cy * cy);
            float maxPull = std::max(12.f, std::fabs(rm.carSmoothFwd) * 0.6f);
            if (c > maxPull) { cx *= maxPull / c; cy *= maxPull / c; }
            vx += cx;
            vy += cy;
            float dzT = targetZ - cur.z;
            // Hold wheels gently at targetZ via vertical velocity without teleporting on normal road bumps.
            vz = p.vel[2] + dzT * 8.0f;
            if (floorZ > -1e8f && cur.z <= floorZ + 0.01f && vz < 0.0f) vz = 0.0f;
            vz = std::clamp(vz, -6.0f, 6.0f);
        }
        vh::invoke<void>(0x91692E90E3664484ull, rm.ped, vec(vx, vy, vz));  // SET_ENTITY_VELOCITY
        rm.carPrevZ = cur.z;
        rm.carPrevT = now;
        rm.lastErr = err;
        // The measure, once a second per car: "car N: off its pose ... above the ground ...".
        agl = ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(rm.ped, FALSE);
    }
    auto& cs = rm.car;
    ++cs.n;
    cs.errSum += errH;
    if (errH > cs.errMax) cs.errMax = errH;
    cs.aglSum += agl;
    if (agl > cs.aglMax) cs.aglMax = agl;
    rm.carSunk = rm.carRestAgl > 0 && haveGround ? rm.carRestAgl - agl : 0;
    cs.poseAglSum += agl + dz;  // the pose's height above our ground here (near enough over a metre or two)
    // A car someone drives: friend-driver flags and door locks refreshed every 2 s. Engine is turned on once above.
    if (now - rm.engineAt > 2000) {
        rm.engineAt = now;
        Entity drv = pedInSeat(rm.ped, -1);
        // Doors locked while a friend drives it and we are not in it: the enter button then pulls no one out (taking
        // the seat back after the game's pull-out still showed it: "still jacked", 11:16); noJackStep puts us beside
        // them when we try the locked door.
        bool friendDrives = false;
        for (auto& [pn, pr] : g_remotes)
            if (pr.kind == ENTITY_PLAYER && pr.spawned && pr.ped == drv) friendDrives = true;
        Ped meNow = PLAYER::PLAYER_PED_ID();
        bool weIn = vh::invoke<Entity>(0xE5D157829F6B52FEull, meNow, FALSE) == rm.ped && PED::IS_PED_IN_ANY_VEHICLE(meNow, FALSE, FALSE, FALSE);
        int lock = rm.garage.locked || (g_cfg.noJack == 1 && friendDrives && !weIn) ? 2 : 1;
        // no_jack=2: the driver copy told the game not to be dragged out and to let a friend in beside it. GTA V's
        // numbers (citizenfx natives, SetPedConfigFlag.md): 26 DontDragMeOutCar, 255 AIDriverAllowFriendlyPassenger-
        // SeatEntry, 398 PlayersDontDragMeOutOfCar. Read back once each, to see they took.
        if (g_cfg.noJack == 3) {
            if (friendDrives) {
                bool ok = guardedFriendDriver(rm.ped, drv, meNow);
                if (!rm.exclDriver) {
                    rm.exclDriver = true;
                    logf("no jack: exclusive driver + ally group on car %u (%s)", id, ok ? "ok" : "faulted");
                }
            } else if (rm.exclDriver) {
                rm.exclDriver = false;
                guardedFriendDriver(rm.ped, Entity{}, Ped{});
                logf("no jack: exclusive driver cleared on car %u", id);
            }
        }
        if (g_cfg.noJack == 2 && friendDrives) {
            static int told = 0;
            for (int f : {26, 255, 398}) {
                PED::SET_PED_CONFIG_FLAG(drv, f, TRUE);
                if (told < 6) {
                    ++told;
                    logf("no jack flags: driver copy flag %d set, reads %d", f, PED::GET_PED_CONFIG_FLAG(drv, f) ? 1 : 0);
                }
            }
        }
        if (lock != rm.doorLock) {
            rm.doorLock = lock;
            VEHICLE::SET_VEHICLE_DOORS_LOCKED(rm.ped, lock);
        }
    }
    cs.speedSum += std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1]);
    if (!rm.carSince) rm.carSince = now;
    if (now - rm.carSince >= 1000 && cs.n) {
        double speed = cs.speedSum / cs.n;
        if (!rm.crowd && (speed > 0.5 || cs.snaps || cs.errMax > 0.5 || g_cfg.observe))
            logf("car %u: off its pose %.2f m (max %.2f) across, %.2f m above our ground (max %.2f), its pose %.2f m (rest %.2f); "
                 "%d put back, %d floor-clamped; %.1f m/s",
                 id, cs.errSum / cs.n, cs.errMax, cs.aglSum / cs.n, cs.aglMax, cs.poseAglSum / cs.n, rm.carRestAgl,
                 cs.snaps, cs.floorClamps, speed);
        cs = {};
        rm.carSince = now;
    }
}

void showAgain(uint16_t id, Remote& rm) {
    if (!rm.hiddenNoCar) return;
    rm.hiddenNoCar = false;
    if (!rm.hiddenForLook) ENTITY::SET_ENTITY_VISIBLE(rm.ped, TRUE);
    ENTITY::SET_ENTITY_COLLISION(rm.ped, TRUE, TRUE, FALSE);
    if (!rm.crowd) logf("player %u (%s): shown again", id, rm.name.c_str());
    setState(id, rm, "made", nowMs());
}

// A remote player in a vehicle (its VEHICLE node): put in its seat, once the vehicle exists here.
// true: it is in a vehicle, nothing else moves it. Out of one: it gets out, then walks.
bool seatPed(uint16_t id, Remote& rm, uint64_t now) {
    bool inAny = PED::IS_PED_IN_ANY_VEHICLE(rm.ped, FALSE, FALSE, FALSE);
    if (!rm.vehNet) {
        showAgain(id, rm);
        if (!inAny) {
            rm.leaving = 0;
            return false;
        }
        if (!rm.leaving) {
            vh::invoke<void>(0xC090DDB8AFB2AB20ull, rm.ped, 0, 0);  // TASK_LEAVE_ANY_VEHICLE
            rm.leaving = now;
        }
        return now - rm.leaving < 2500;
    }
    rm.leaving = 0;
    Vehicle v = vehicleFor(rm.vehNet);
    if (!v.valid()) {
        // No copy of its vehicle (not made yet, or it would not load): walking to the pose looks like flying at
        // seat height beside a car that is not there. Hidden and without collision instead, kept at its pose
        // so it shows up in place once the car exists.
        Pose p;
        if (!rm.hiddenNoCar) {
            rm.hiddenNoCar = true;
            ENTITY::SET_ENTITY_VISIBLE(rm.ped, FALSE);
            ENTITY::SET_ENTITY_COLLISION(rm.ped, FALSE, FALSE, FALSE);
            if (!rm.crowd) logf("player %u (%s): in vehicle %u, which we have no copy of: hidden until it exists", id, rm.name.c_str(), rm.vehNet);
            setState(id, rm, "hidden: no copy of car " + std::to_string(rm.vehNet), now);
        }
        if (poseAt(rm, renderTime(rm, now), p))
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(rm.ped, vec(p.pos[0], p.pos[1], p.pos[2]), FALSE, FALSE, FALSE, -1.0f);
        return true;
    }
    showAgain(id, rm);
    Entity in = pedInSeat(v, rm.seat);
    // Not into the driver's seat while we get into this car (pulled out, the seat is empty for a moment and the
    // copy put back fought us: "glitchy", 2026-12-11); noJackStep sorts the seats out once we are in.
    Ped meNow = PLAYER::PLAYER_PED_ID();
    bool weEnter = rm.seat < 0 && (PED::IS_PED_GETTING_INTO_A_VEHICLE(meNow) || PED::IS_PED_JACKING(meNow));
    if (weEnter) rm.lastSeatTry = now;
    // Straight into the seat, never by the door: told to get in beside us (TASK_ENTER_VEHICLE, seat 0), Rosa went to
    // the driver's door and pulled us out of our own car (2026-12-12).
    if (in != rm.ped && now - rm.lastSeatTry > 1000) {
        bool first = rm.lastSeatTry == 0;
        rm.lastSeatTry = now;
        if (in.valid()) {
            if (first && !rm.crowd) logf("player %u (%s): seat %d of vehicle %u is taken", id, rm.name.c_str(), rm.seat, rm.vehNet);
        } else {
            vh::invoke<void>(0x61E3F9C208A4F29Dull, rm.ped, v, static_cast<int>(rm.seat));  // SET_PED_INTO_VEHICLE
            if (!rm.crowd) logf("player %u (%s): put in vehicle %u, seat %d", id, rm.name.c_str(), rm.vehNet, rm.seat);
        }
    }
    return true;
}

// The weapon a remote holds: this build has no GIVE_WEAPON_TO_PED, so it is only put in hand
// (works if the ped has it); guarded, as the arguments are a guess.
bool guardedSetWeapon(Ped ped, uint64_t weapon) {
    __try {
        vh::invoke<void>(0xAB6883F352096D4Dull, ped, weapon, TRUE, 0, FALSE, FALSE, 0);  // SET_CURRENT_PED_WEAPON
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The game's entity pools (layout from RAGEngineer/GTAVI-Classes, checked against this build: the ped and
// vehicle create handlers sit at the RVAs it gives). fwEntityPoolTable at +0xABBE7C0 holds a pool per entity
// type (2 vehicle, 3 ped, 4 object); an entity's +0x20 is its dynamic data, whose +0x60 is the model info, whose
// +0x60 is the 64-bit model key and +0x68 the name's joaat. Every read is guarded.
struct KeyPath { int depth = 0, a = 0, b = 0, c = 0; };
KeyPath g_keyPath;  // the first path scanForKey found (depth 0: none)
bool plausiblePtr(uint64_t v) { return v > 0x10000 && v < 0x7FFFFFFFFFFFull && (v & 7) == 0; }
// The model info from a model index: the game's own lookup (+0x4E929D0, reads two tables, no side effects), as
// GET_ENTITY_MODEL does it in this build (disassembled 2026-12-10): entity +0x20 -> dynamic data, its +0x5C (u32)
// -> model index -> this lookup -> model info, whose +0x60 is the 64-bit key.
uint64_t modelInfoOf(uint32_t index) {
    uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
    if (!base) return 0;
    using Fn = uint64_t (*)(uint32_t);
    __try { return reinterpret_cast<Fn>(base + 0x4E929D0)(index); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
struct PoolModel { uint64_t key; uint32_t nameHash; int count; };
bool readU64(uintptr_t a, uint64_t& v) {
    __try { v = *reinterpret_cast<const uint64_t*>(a); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool readU32(uintptr_t a, uint32_t& v) {
    __try { v = *reinterpret_cast<const uint32_t*>(a); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
std::vector<PoolModel> poolModels(int type, int maxSlots, int& used, int& valid) {
    std::vector<PoolModel> out;
    used = valid = 0;
    uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
    uint64_t pool = 0, entries = 0, flagsPtr = 0;
    uint32_t item = 0, usedCount = 0, mask = 0;
    if (!base || !readU64(base + 0xABBE7C0 + 8 * (type & 0x1F), pool) || !pool) return out;
    if (!readU64(pool, entries) || !readU32(pool + 8, item) || !readU32(pool + 0x10, usedCount) || !readU64(pool + 0x28, flagsPtr) ||
        !readU32(pool + 0x30, mask) || !entries || !item || !flagsPtr)
        return out;
    used = static_cast<int>(usedCount);
    for (int i = 0; i < maxSlots && valid < used; ++i) {
        uint32_t fl = 0;
        if (!readU32(flagsPtr + 4ull * i, fl)) break;
        if (!mask || (fl & mask) != mask) continue;
        uintptr_t e = entries + static_cast<uintptr_t>(i) * item;
        uint32_t et = 0;
        uint64_t dyn = 0, mi = 0, key = 0;
        uint32_t nh = 0;
        if (!readU32(e + 0x30, et) || (et & 0xFF) != static_cast<uint32_t>(type)) continue;
        ++valid;
        uint32_t idx = 0;
        if (readU64(e + 0x20, dyn) && dyn && readU32(dyn + 0x5C, idx)) mi = modelInfoOf(idx);
        if (!mi || !readU64(mi + 0x60, key) || !readU32(mi + 0x68, nh) || !key) {
            // Else the path found on our own ped (scanForKey), if any.
            uint64_t p1 = 0, p2 = 0;
            key = 0;
            bool ok = g_keyPath.depth == 1 ? readU64(e + g_keyPath.a, key)
                    : g_keyPath.depth == 2 ? readU64(e + g_keyPath.a, p1) && plausiblePtr(p1) && readU64(p1 + g_keyPath.b, key)
                    : g_keyPath.depth == 3 ? readU64(e + g_keyPath.a, p1) && plausiblePtr(p1) && readU64(p1 + g_keyPath.b, p2) &&
                                                 plausiblePtr(p2) && readU64(p2 + g_keyPath.c, key)
                                           : false;
            if (!ok || !key) continue;
        }
        bool seen = false;
        for (auto& m : out)
            if (m.key == key) { ++m.count; seen = true; }
        if (!seen) out.push_back({key, nh, 1});
    }
    return out;
}

// The entities in a pool (2 vehicles, 3 peds), as the game's own pointers (population.h counts the ones near us).
std::vector<uintptr_t> poolEntries(int type, int maxSlots) {
    std::vector<uintptr_t> out;
    uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
    uint64_t pool = 0, entries = 0, flagsPtr = 0;
    uint32_t item = 0, usedCount = 0, mask = 0;
    if (!base || !readU64(base + 0xABBE7C0 + 8 * (type & 0x1F), pool) || !pool) return out;
    if (!readU64(pool, entries) || !readU32(pool + 8, item) || !readU32(pool + 0x10, usedCount) || !readU64(pool + 0x28, flagsPtr) ||
        !readU32(pool + 0x30, mask) || !entries || !item || !flagsPtr)
        return out;
    for (int i = 0; i < maxSlots && out.size() < usedCount; ++i) {
        uint32_t fl = 0, et = 0;
        if (!readU32(flagsPtr + 4ull * i, fl)) break;
        if (!mask || (fl & mask) != mask) continue;
        uintptr_t e = entries + static_cast<uintptr_t>(i) * item;
        if (!readU32(e + 0x30, et) || (et & 0xFF) != static_cast<uint32_t>(type)) continue;
        out.push_back(e);
    }
    return out;
}

bool readF32(uintptr_t a, float& v) {
    __try { v = *reinterpret_cast<const float*>(a); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Where the model key sits: resolve our own ped (fwEntity* from its 16-byte handle: +0xC51680, what GET_ENTITY_MODEL uses)
// and look for a known key up to three pointer steps away. Logs every path found (tests only).
uintptr_t resolveEntity(const void* handle) {
    uintptr_t base = reinterpret_cast<uintptr_t>(getGameBase());
    if (!base) return 0;
    using Fn = uintptr_t (*)(const void*);
    __try { return reinterpret_cast<Fn>(base + 0xC51680)(handle); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// The 64-bit model key of any entity, read the way GET_ENTITY_MODEL does it in this build (checked in game on
// 2026-12-10: 482 vehicles, 109 models, our ped's key found). 0 if the entity does not resolve.
uint64_t poolModelKey(uintptr_t e) {
    uint64_t dyn = 0, mi = 0, key = 0;
    uint32_t idx = 0;
    if (!e || !readU64(e + 0x20, dyn) || !dyn || !readU32(dyn + 0x5C, idx)) return 0;
    mi = modelInfoOf(idx);
    if (!mi || !readU64(mi + 0x60, key)) return 0;
    return key;
}

uint64_t modelKeyOf(Entity ent) { return poolModelKey(resolveEntity(&ent)); }

// The model of a car we are in, to send: GET_ENTITY_MODEL, checked with IS_MODEL_A_VEHICLE; if that gives no
// vehicle model, the key read from the entity itself.
uint64_t vehicleModelOf(Vehicle veh) {
    uint64_t byNative = modelOf(veh);
    if (byNative && vh::invoke<BOOL>(0xD21824F5CAB09D98ull, byNative)) return byNative;  // IS_MODEL_A_VEHICLE
    uint64_t byReader = modelKeyOf(veh);
    logf("vehicle model: GET_ENTITY_MODEL gave 0x%016llX (not a vehicle model), the entity reader 0x%016llX",
         (unsigned long long)byNative, (unsigned long long)byReader);
    return byReader ? byReader : byNative;
}

void scanForKey(uintptr_t e, uint64_t key, const char* what) {
    int found = 0;
    logf("keyscan %s: entity at %p", what, reinterpret_cast<void*>(e));
    for (int o = 0; o < 0x60; o += 8) {
        uint64_t v = 0;
        readU64(e + o, v);
        logf("keyscan %s:   +0x%02X = 0x%016llX", what, o, (unsigned long long)v);
    }
    for (int a = 0; a < 0x400 && found < 24; a += 8) {
        uint64_t v1 = 0;
        if (!readU64(e + a, v1)) break;
        if (v1 == key) { logf("keyscan %s: key at +0x%X", what, a); if (!found++) g_keyPath = {1, a, 0, 0}; }
        if (!plausiblePtr(v1)) continue;
        for (int b = 0; b < 0x400 && found < 24; b += 8) {
            uint64_t v2 = 0;
            if (!readU64(v1 + b, v2)) break;
            if (v2 == key) { logf("keyscan %s: key at [+0x%X]+0x%X", what, a, b); if (!found++) g_keyPath = {2, a, b, 0}; }
            if (!plausiblePtr(v2) || a >= 0x200) continue;
            for (int c = 0; c < 0x200 && found < 24; c += 8) {
                uint64_t v3 = 0;
                if (!readU64(v2 + c, v3)) break;
                if (v3 == key) { logf("keyscan %s: key at [[+0x%X]+0x%X]+0x%X", what, a, b, c); if (!found++) g_keyPath = {3, a, b, c}; }
            }
        }
    }
    logf("keyscan %s: %d paths", what, found);
}

// Black box: every order, placing and clearing on a remote ped, one line each, flushed (vimp-cajanegra.log
// beside vimp.log): if the game closes, the last lines say what was done to which ped just before.
void bb(uint16_t id, const char* what, const float* at = nullptr, float extra = 0) {
    static FILE* f = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        std::string name = g_logName;  // vimp-xxx.log -> vimp-xxx-cajanegra.log
        size_t dot = name.rfind('.');
        name = (dot == std::string::npos ? name : name.substr(0, dot)) + "-cajanegra.log";
        f = _fsopen((g_dir + name).c_str(), "w", _SH_DENYNO);
    }
    if (!f) return;
    uint64_t t = nowMs();
    if (at) std::fprintf(f, "%llu %u %s %.2f %.2f %.2f %.2f\n", (unsigned long long)t, id, what, at[0], at[1], at[2], extra);
    else std::fprintf(f, "%llu %u %s %.2f\n", (unsigned long long)t, id, what, extra);
    std::fflush(f);
}

uint64_t guardedGive(Ped ped, const uint64_t c[8], bool& ok);
uint64_t giveHeld(Ped ped, const uint64_t c[8], bool& ok);
uint32_t giveToken();
uint64_t currentWeapon(Ped me);
    // Only guns a give is known to work for (give_ok, hex, comma separated; the pistol by default). Another gun's
    // give took the game down half a second later (0x5DD5E66D, 21:50; 0x6B992EEE, 21:19): a ped with another gun
    // gets the pistol instead, so it still draws one.
const std::vector<uint32_t>& giveOkList() {
    static const std::vector<uint32_t> none;
    if (!giveToken()) return none;  // gives off: no task type token (see giveToken)
    static const std::vector<uint32_t> giveOk = [] {
        std::vector<uint32_t> v;
        std::string list = iniString("give_ok", "362C337E");
        for (size_t i = 0; i < list.size();) {
            size_t j = list.find(',', i);
            if (j == std::string::npos) j = list.size();
            uint32_t h = static_cast<uint32_t>(std::strtoul(list.substr(i, j - i).c_str(), nullptr, 16));
            if (h) v.push_back(h);
            i = j + 1;
        }
        return v;
    }();
    return giveOk;
}
bool guardedIsGun(uint64_t w) {
    __try { return WEAPON::IS_WEAPON_A_GUN(static_cast<Hash>(w)) != FALSE; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint64_t guardedUnarmed(Ped p) {
    __try { return WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(p); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// A weapon the ped does not have is given first with VI_GIVE_ITEM_TO_PED_ASYNC (cells found by weapon_lab,
// 2026-12-10: item hash in cell 4, 100 in cell 6; 5 of 5 lab peds had it and were armed a second later), then put
// in hand again a second later. Unarmed: the ped's default unarmed weapon in hand.
void applyWeapon(uint16_t id, Remote& rm) {
    uint64_t now = nowMs();
    if (rm.weaponHandAt && now >= rm.weaponHandAt) {
        rm.weaponHandAt = 0;
        bool has = rm.weapon && rm.weaponGiven && WEAPON::HAS_PED_GOT_WEAPON(rm.ped, static_cast<Hash>(rm.weaponGiven), 0, FALSE);
        if (has) guardedSetWeapon(rm.ped, rm.weaponGiven);
        logf("player %u (%s): weapon 0x%016llX %s", id, rm.name.c_str(), (unsigned long long)rm.weapon,
             has ? "arrived: put in hand" : "never arrived");
    }
    // A gun put in hand without a give (HAS_PED_GOT_WEAPON said it had it): does it hold it? Rosa's copy was told
    // to and never raised its arms (2026-12-11). If not, given now and put in hand 2 s later.
    if (rm.weaponCheckAt && now >= rm.weaponCheckAt) {
        rm.weaponCheckAt = 0;
        uint64_t held = currentWeapon(rm.ped);
        bool holds = static_cast<uint32_t>(held) == static_cast<uint32_t>(rm.weaponChecked);
        if (!holds && rm.weapon && giveToken()) {
            const uint64_t c[8] = {0, 0, rm.weaponChecked & 0xFFFFFFFFull, 0, 100, 0, 0, 0};
            bool gok = false;
            uint64_t r = giveHeld(rm.ped, c, gok);
            rm.weaponHandAt = now + 2000;
            rm.weaponGiven = rm.weaponChecked;
            logf("player %u (%s): holds 0x%llX, not the gun 0x%llX: given now: %s (0x%llX)", id, rm.name.c_str(),
                 (unsigned long long)held, (unsigned long long)rm.weaponChecked, gok ? "asked" : "crashed (guarded)",
                 (unsigned long long)r);
        } else {
            logf("player %u (%s): holds 0x%llX (%s)", id, rm.name.c_str(), (unsigned long long)held, holds ? "the gun" : "not the gun");
        }
    }
    if (rm.weapon == rm.weaponTried) return;
    rm.weaponTried = rm.weapon;
    uint64_t hand = rm.weapon;
    const std::vector<uint32_t>& giveOk = giveOkList();
    auto known = [&](uint64_t w) { return std::find(giveOk.begin(), giveOk.end(), static_cast<uint32_t>(w)) != giveOk.end(); };
    // Guns only: a give of something else (0x6B992EEE, 21:19) took the game down a moment later.
    bool gun = false;
    if (rm.weapon) gun = guardedIsGun(rm.weapon);
    if (rm.weapon && !gun) logf("player %u (%s): weapon 0x%016llX is not a gun: not given", id, rm.name.c_str(), (unsigned long long)rm.weapon);
    if (gun && !known(rm.weapon) && !giveOk.empty()) {
        logf("player %u (%s): gun 0x%016llX not known to give safely: the 0x%08X instead", id, rm.name.c_str(),
             (unsigned long long)rm.weapon, giveOk[0]);
        hand = giveOk[0];
    }
    if (rm.weapon && gun && !giveToken() && !WEAPON::HAS_PED_GOT_WEAPON(rm.ped, static_cast<Hash>(hand), 0, FALSE)) {
        logf("player %u (%s): gun 0x%016llX not given: gives are off until give_type is known", id, rm.name.c_str(), (unsigned long long)rm.weapon);
        return;
    }
    if (rm.weapon && gun && !WEAPON::HAS_PED_GOT_WEAPON(rm.ped, static_cast<Hash>(hand), 0, FALSE)) {
        const uint64_t c[8] = {0, 0, hand & 0xFFFFFFFFull, 0, 100, 0, 0, 0};
        bool gok = false;
        uint64_t r = giveHeld(rm.ped, c, gok);
        // In hand only once it has arrived, 2 s on (as weapon_lab did): put in hand in the same frame as the
        // give, the game went down a moment later twice (21:19, 21:37).
        rm.weaponHandAt = now + 2000;
        rm.weaponGiven = hand;
        logf("player %u (%s): weapon 0x%016llX given: %s (0x%llX)", id, rm.name.c_str(), (unsigned long long)rm.weapon,
             gok ? "asked" : "crashed (guarded)", (unsigned long long)r);
        return;
    }
    if (!rm.weapon) {
        hand = guardedUnarmed(rm.ped);
    }
    bool ok = guardedSetWeapon(rm.ped, hand);
    if (rm.weapon && gun) {
        rm.weaponCheckAt = now + 1000;
        rm.weaponChecked = hand;
    }
    logf("player %u (%s): weapon 0x%016llX%s, put in hand: %s", id, rm.name.c_str(), (unsigned long long)rm.weapon,
         rm.aiming ? " (aiming)" : "", ok ? "asked" : "crashed (guarded)");
}

// Runs on the spawn fiber (crowd::spawnerMain): re-looks up g_remotes after spawnPed() yields.
bool trySpawn(uint16_t id, uint64_t now) {
    auto f = g_remotes.find(id);
    if (f == g_remotes.end()) return false;
    Remote& rm0 = f->second;
    if (rm0.spawned || rm0.crowd || rm0.left || now < rm0.nextSpawnTry) return false;  // the crowd's: crowd::spawnerMain
    if (rm0.kind == ENTITY_VEHICLE) return trySpawnVehicle(id, now);
    if (rm0.kind != ENTITY_PLAYER) return false;
    // Wait up to 2 s for the name and model; then go with ours.
    if (!rm0.haveInfo && now - rm0.firstSeen < 2000) return false;
    Pose p;
    if (!poseAt(rm0, renderTime(rm0, now), p)) return false;
    // Their own model (Jason, Lucia, a skin...) unless it already failed this session; then ours.
    uint64_t model = (rm0.model && !badModel(rm0.model)) ? rm0.model : g_cfg.model;
    bool splitTest = iniString("split_test", "0") == "1";  // split_test=1: remote_model on even ids only, collision_fix on odd
    if (splitTest && (id & 1)) {
    } else if (g_cfg.remoteModel == "nearby") {
        int used = 0, valid = 0;
        auto ms = poolModels(3, 1024, used, valid);
        uint64_t mine = modelOf(PLAYER::PLAYER_PED_ID());
        const PoolModel* best = nullptr;
        for (auto& m : ms)
            if (m.key != mine && (!best || m.count > best->count)) best = &m;
        std::string list;
        char b[48];
        for (auto& m : ms) { snprintf(b, sizeof b, " %016llX x%d", (unsigned long long)m.key, m.count); list += b; }
        logf("remote_model nearby: %d peds, models:%s", valid, list.c_str());
        if (best) model = best->key;
    } else if (!g_cfg.remoteModel.empty()) {
        model = std::strtoull(g_cfg.remoteModel.c_str(), nullptr, 16);
    }
    Ped ped;
    BOOL ok = spawnPed(model, vec(p.pos[0], p.pos[1], p.pos[2]), p.heading, &ped);
    uint64_t after = nowMs();
    f = g_remotes.find(id);
    if (f == g_remotes.end() || f->second.left || f->second.spawned || f->second.kind != ENTITY_PLAYER) {
        if (ok && ped.valid()) {
            Remote gone;
            gone.kind = ENTITY_PLAYER, gone.ped = ped, gone.spawned = true;
            deletePed(gone);
        }
        return true;
    }
    Remote& rm = f->second;
    if (!ok || !ped.valid()) {
        ++rm.spawnFails;
        if (model != g_cfg.model && !badModel(model)) {
            g_badModels.push_back(model);
            logf("model 0x%016llX can't be made here (%llu ms): players with it show as 0x%016llX", (unsigned long long)model,
                 (unsigned long long)(after - now), (unsigned long long)g_cfg.model);
            return true;  // the fallback model on the next frame
        }
        rm.nextSpawnTry = after + 3000;
        logf("player %u (%s): spawnPed 0x%016llX refused (try %d), again in 3 s", id, rm.name.c_str(),
             (unsigned long long)model, rm.spawnFails);
        return true;
    }
    rm.ped = ped;
    rm.spawned = true;
    rm.spawnedModel = model;
    rm.follow.standing = false;
    rm.follow.lastTask = 0;
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(ped, TRUE, TRUE);
    ENTITY::SET_ENTITY_INVINCIBLE(ped, TRUE);
    PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(ped, TRUE);
    if (!g_cfg.ragdoll) {
        // Running into the copy with the keyboard crashed the game (0xc0000005, 8 of 11 runs with it 2 m away,
        // 0 of 2 without it near): no ragdoll for remote peds.
        PED::SET_PED_CAN_RAGDOLL(ped, FALSE);
        PED::SET_PED_CAN_RAGDOLL_FROM_PLAYER_IMPACT(ped, FALSE);
    }
    // A created ped is not always drawn: gta6-coop had to make it visible and opaque itself.
    clothes::beginLook(rm, after);
    logf("player %u (%s): at spawn coll-loaded %d coll-off %d air %d above-ground %.2f", id, rm.name.c_str(),
         (int)ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(ped), (int)ENTITY::GET_ENTITY_COLLISION_DISABLED(ped),
         (int)ENTITY::IS_ENTITY_IN_AIR(ped), ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(ped, FALSE));
    if (g_cfg.collisionFix && (!iniString("split_test", "0").compare("1") ? (id & 1) : true)) {
        ENTITY::SET_ENTITY_COLLISION(ped, TRUE, TRUE, FALSE);
        ENTITY::SET_ENTITY_LOAD_COLLISION_FLAG(ped, TRUE);
    }
    Vector3 at = ENTITY::GET_ENTITY_COORDS(ped, FALSE);
    logf("player %u (%s): ped 0x%016llX created in %llu ms at %.1f %.1f %.1f (asked %.1f %.1f %.1f), visible %d", id,
         rm.name.c_str(), (unsigned long long)model, (unsigned long long)(after - now), at.x, at.y, at.z, p.pos[0], p.pos[1], p.pos[2],
         (int)ENTITY::IS_ENTITY_VISIBLE(ped));
    csync::tame(id, rm);
    setState(id, rm, "made", after);
    return true;
}

// The jump test: ways of making a ped jump, tried in turn (this build's TASK_JUMP has no documented
// arguments; in GTA V it was ped, usePlayerLaunchForce, doSuperJump, useFullSuperJumpForce).
// Ways 0-3 (TASK_JUMP) did nothing in the first test (0 of 6); 4 and 5 are tried now.
constexpr int kJumpWayCount = 15;
const char* kJumpWays[kJumpWayCount] = {"TASK_JUMP(ped,0)", "TASK_JUMP(ped,1)", "clear tasks + TASK_JUMP(ped,0)",
                                        "clear tasks + TASK_JUMP(ped,1,0,0)", "push up (SET_ENTITY_VELOCITY z 5.5)",
                                        "follow the sender's height (coords each frame)", "TASK_CLIMB(ped,0)",
                                        "_TASK_JUMP_2(ped, point ahead)", "_TASK_JUMP_2 + follow the height",
                                        "TASK_CLIMB + follow the height", "clear, then TASK_JUMP(ped,1)",
                                        "clear, then TASK_JUMP 4 args", "clear, then _TASK_JUMP_2 ahead",
                                        "_TASK_JUMP_2 ahead, run kept", "TASK_JUMP(ped,1), run kept"};
struct JumpStats { int tried = 0, jumped = 0, anim = 0; } g_jumps[kJumpWayCount];
uint32_t g_jumpTurn = 0;

void doJump(Ped ped, int way, const Pose& p) {
    if (way == 4) {
        vh::invoke<void>(0x91692E90E3664484ull, ped, vec(p.vel[0], p.vel[1], 5.5f));  // SET_ENTITY_VELOCITY
        return;
    }
    if (way == 5) return;  // drive() places it on the sender's arc while the jump lasts
    if (way == 6 || way == 9) {
        TASK::CLEAR_PED_TASKS(ped, FALSE, FALSE);
        TASK::TASK_CLIMB(ped, FALSE);
        return;
    }
    if (way == 7 || way == 8) {
        Vector3 to = vec(p.pos[0] + p.vel[0] * 0.8f, p.pos[1] + p.vel[1] * 0.8f, p.pos[2]);
        TASK::CLEAR_PED_TASKS(ped, FALSE, FALSE);
        TASK::_TASK_JUMP_2(ped, to, Entity{});
        return;
    }
    if (way >= 2) TASK::CLEAR_PED_TASKS_IMMEDIATELY(ped, FALSE, FALSE);
    if (way == 3) vh::invoke<void>(0xFB1F984EF51BF79Eull, ped, TRUE, FALSE, FALSE);
    else TASK::TASK_JUMP(ped, way == 1 || way == 3 ? TRUE : FALSE);
}

std::string jumpSummary() {
    std::string s;
    char b[48];
    for (int i = 0; i < kJumpWayCount; ++i) {
        if (!g_jumps[i].tried) continue;
        snprintf(b, sizeof b, " way%d anim %d rose %d of %d", i, g_jumps[i].anim, g_jumps[i].jumped, g_jumps[i].tried);
        s += b;
    }
    return s;
}

// How far the mirror's ped is from where it should be, its heading and gait against ours (as they
// were `mirror_delay_ms` ago); every 10 s a line in the log. This is the number to improve.
void mirrorMeasure(const Remote& rm, const Pose& want, float err, uint64_t now) {
    float h = ENTITY::GET_ENTITY_HEADING(rm.ped);
    float dh = std::fabs(std::fmod((h - want.heading) * 57.29578f + 540.0f, 360.0f) - 180.0f);  // radians in this build
    int gotGait = stateFlags(rm.ped) & GAIT_MASK, wantGait = want.flags & GAIT_MASK;
    bool gaitOk = gotGait == wantGait;
    float sp = std::sqrt(want.vel[0] * want.vel[0] + want.vel[1] * want.vel[1]);
    double lag = 0;
    // The ped's speed from its own positions (no GET_ENTITY_SPEED on it: one suspect of a crash).
    static float lastXY[2] = {0, 0};
    static uint64_t lastT = 0;
    Vector3 here = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
    float pedSpeed = 0.f;
    if (lastT && now > lastT && now - lastT < 500)
        pedSpeed = std::hypot(here.x - lastXY[0], here.y - lastXY[1]) / ((now - lastT) / 1000.0f);
    lastXY[0] = here.x;
    lastXY[1] = here.y;
    lastT = now;
    // The ped's gait from its speed, smoothed over ~0.3 s (one frame's step is noisy).
    static float smooth = 0.f;
    static uint64_t smoothAt = 0;
    int speedGait = -1;
    if (lastT == now && smoothAt && now - smoothAt < 500) {
        float a = std::fmin((now - smoothAt) / 300.0f, 1.0f);
        smooth += (pedSpeed - smooth) * a;
        speedGait = smooth < 0.4f ? 0 : (smooth < 2.4f ? 1 : (smooth < 4.4f ? 2 : 3));
    }
    smoothAt = now;
    if (sp > 1.0f) {
        Vector3 c = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
        lag = ((c.x - want.pos[0]) * want.vel[0] + (c.y - want.pos[1]) * want.vel[1]) / sp;
    }
    for (MirrorStats* m : {&g_mstats, &g_mtotal}) {
        if (!m->since) m->since = now;
        ++m->n;
        m->errSum += err;
        if (err > m->errMax) m->errMax = err;
        m->headSum += dh;
        if (gaitOk) ++m->gaitMatch;
        ++m->gm[wantGait][gotGait];
        if (speedGait >= 0) {
            // Rows by the pose's own speed (same bins): the sender's flags are no measure, its speed under
            // "run" is 27 % walk, 22 % run and 47 % sprint by these bins (turns, the gait's own range).
            int wantSpeedGait = sp < 0.4f ? 0 : (sp < 2.4f ? 1 : (sp < 4.4f ? 2 : 3));
            ++m->gs[wantSpeedGait][speedGait];
            if (std::abs(speedGait - wantSpeedGait) <= (wantSpeedGait >= 2 ? 1 : 0)) ++m->gaitSpeedMatch;
        }
        if (sp > 1.0f) {
            m->lagSum += lag;
            ++m->lagN;
            m->speedSum += pedSpeed;
            m->wantSpeedSum += sp;
        }
    }
}

// Every 10 s, the mirror's numbers: on foot, and in a vehicle.
std::string g_mirrorLine = "mirror: waiting for 10 s of data";

void mirrorReport(uint64_t now) {
    MirrorStats& m = g_mstats;
    if (!g_cfg.mirror && !g_cfg.observe) return;
    if (!m.since) m.since = now;
    if (now - m.since < 10000) return;
    char line[200];
    snprintf(line, sizeof line, "mirror (10 s): off avg %.2f m max %.2f m | gait %d%% | car same seat %d%%, car off %.2f m",
             m.n ? m.errSum / m.n : 0.0, m.errMax, m.n ? m.gaitMatch * 100 / m.n : 0,
             m.vehFrames ? m.vehMatch * 100 / m.vehFrames : 0, m.carN ? m.carErrSum / m.carN : 0.0);
    g_mirrorLine = line;
    if (m.n)
        logf("mirror: %d frames | position off avg %.2f m, max %.2f m | heading off avg %.0f deg | gait matches %d%% | placed %d times | jumps%s",
             m.n, m.errSum / m.n, m.errMax, m.headSum / m.n, m.gaitMatch * 100 / m.n, m.placed, jumpSummary().c_str());
    if (m.vehFrames || m.carN)
        logf("mirror: in a vehicle %d ticks, mirror in its copy's same seat %d%% | its car off avg %.2f m, max %.2f m (%d frames)",
             m.vehFrames, m.vehFrames ? m.vehMatch * 100 / m.vehFrames : 0, m.carN ? m.carErrSum / m.carN : 0.0,
             m.carErrMax, m.carN);
    m = MirrorStats{};
    m.since = now;
}

// ---- crew: bots that fight beside us (crew=<name prefix>, e.g. crew=bot) --------------------------------------
// From combat_lab (2026-12-10): a ped in our group (SET_PED_AS_GROUP_MEMBER) picked the ped attacking us as its
// target by itself and shot it (150 -> 45); TASK_COMBAT_PED(ped, target, 0, 16, -1, 0) makes one fight a given ped
// (cell 6 is how long in ms: 0 ends it at once). TASK_COMBAT_HATED_TARGETS did nothing.
bool guardedJoinCrew(Ped me, Ped p) {
    __try {
        PED::SET_PED_RELATIONSHIP_GROUP_HASH(p, PED::GET_PED_RELATIONSHIP_GROUP_HASH(me));
        PED::SET_PED_AS_GROUP_MEMBER(p, PED::GET_PED_GROUP_INDEX(me));
        // A fighter, not a bystander: no fleeing (0 = all flee attributes off), always fight (46), fight armed peds
        // even unarmed (5), professional (2). They acted shocked when we hit someone (23:05).
        PED::SET_PED_FLEE_ATTRIBUTES(p, 0, FALSE);
        PED::SET_PED_COMBAT_ATTRIBUTES(p, 46, TRUE);
        PED::SET_PED_COMBAT_ATTRIBUTES(p, 5, TRUE);
        PED::SET_PED_COMBAT_ABILITY(p, 2);
        // And stay near us in a fight: they shot back, then ran off (6 m -> 18 m from us in 10 s, 23:34). Defensive
        // movement (1) inside a sphere around us, never flee (17 CA_ALWAYS_FLEE off, 58 CA_DISABLE_FLEE_FROM_COMBAT
        // on; GTA V's numbers, as 46 and 5 above).
        PED::SET_PED_COMBAT_ATTRIBUTES(p, 17, FALSE);
        PED::SET_PED_COMBAT_ATTRIBUTES(p, 58, TRUE);
        PED::SET_PED_COMBAT_MOVEMENT(p, 1);
        PED::_SET_PED_DEFENSIVE_SPHERE_ATTACHED_TO_ENTITY(p, me, Vector3{}, 8.0f, FALSE, FALSE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// Remote peds block non-temporary events (so they don't wander off in normal play), and a group's defending runs on
// those events: in a fight the block comes off, after it it goes back.
void guardedCrewEvents(Ped p, bool fighting) {
    __try {
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, fighting ? FALSE : TRUE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// Shoot at a ped: stand where it is while aiming at the target's position; with these cells the task fires (combat
// lab, 2026-12-10), where TASK_COMBAT_PED at a neutral ped gave "target none" and no shot (23:04).
bool guardedShootAt(Ped p, Ped target) {
    __try {
        Vector3 at = ENTITY::GET_ENTITY_COORDS(p, FALSE), aim = ENTITY::GET_ENTITY_COORDS(target, FALSE);
        TASK::TASK_GO_TO_COORD_WHILE_AIMING_AT_COORD(p, at, aim, 1.0f, 0.5f, 1, 0, 0, Entity{});
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// Another player's shot, shown: a bullet from the copy's chest to where the shot went (the SHOOT event's point),
// with its sound. VI's form (natives_fivem.inc, "vvibhebfb"): from, to, damage, p3, weapon, owner, audible, speed
// (-1: the weapon's own), invisible. Before this the shots were only logged: nothing was seen or heard of them.
bool guardedShotFx(Ped from, const float to[3], uint32_t weapon, int damage) {
    __try {
        Vector3 c = ENTITY::GET_ENTITY_COORDS(from, FALSE);
        float dx = to[0] - c.x, dy = to[1] - c.y;
        float d = std::sqrt(dx * dx + dy * dy);
        if (d < 1.0f) return false;
        Vector3 a, b;
        a.x = c.x + dx / d * 0.8f;  // out of the copy's own body
        a.y = c.y + dy / d * 0.8f;
        a.z = c.z + 0.5f;
        b.x = to[0];
        b.y = to[1];
        b.z = to[2];
        MISC::SHOOT_SINGLE_BULLET_BETWEEN_COORDS(a, b, damage, TRUE, static_cast<Hash>(weapon), from, TRUE, -1.0f, FALSE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// A fighting bot that strayed: run back to us (stop 4 m off), the fight ordered again once it is back.
bool guardedRegroup(Ped p, Ped me) {
    __try {
        TASK::CLEAR_PED_TASKS(p, FALSE, FALSE);
        TASK::TASK_GO_TO_ENTITY(p, me, -1, 4.0f, 3.0f);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// A copy raises its gun (aim_order.h says when). Two ways to hold it up standing: 1 the game's weapon task, told to
// aim and not fire; 2 the walk-while-aiming task at speed 0 toward a goal it never reaches. Walking, always the
// walk-while-aiming task. None fires by itself (the shots are the sender's, shown by shot_fx).
bool guardedAimStand(Ped p, const float cur[3], const float at[3], int way) {
    __try {
        if (way == 1) {
            aimorder::WeaponTask block(at);
            vh::invoke<void>(0xD675188DF7556A17ull, p, static_cast<Any>(reinterpret_cast<uintptr_t>(block.b)));  // TASK_SHOOT_WITH_WEAPON
        } else {
            float go[3];
            aimorder::standGoal(cur, at, go);
            TASK::TASK_GO_TO_COORD_WHILE_AIMING_AT_COORD(p, vec(go[0], go[1], go[2]), vec(at[0], at[1], at[2]), 0.0f, 0.5f, 0, 0, 0, Entity{});
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedAimWalk(Ped p, const float goal[3], const float at[3], float blend) {
    __try {
        TASK::TASK_GO_TO_COORD_WHILE_AIMING_AT_COORD(p, vec(goal[0], goal[1], goal[2]), vec(at[0], at[1], at[2]), blend, 0.5f, 0, 0, 0, Entity{});
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// How high the right hand is: metres under the head (a gun aimed is held near the shoulder, ~0.3; a lowered one near
// the hip, ~0.8) and ahead of the body. By bone name: GET_PED_BONE_COORDS gave 0 for every bone in this build.
bool guardedHand(Ped p, float& under, float& ahead) {
    __try {
        int hand = vh::invoke<int>(0x3893EDB145357016ull, p, static_cast<int>(0xB35ABA83u));  // GET_ENTITY_BONE_INDEX_BY_NAME, skel_r_hand
        int head = vh::invoke<int>(0x3893EDB145357016ull, p, static_cast<int>(0x34C53E77u));  // skel_head
        if (hand < 0 || head < 0) return false;
        Vector3 h = vh::invoke<Vector3>(0xCB97E35A7D305AF1ull, p, hand), t = vh::invoke<Vector3>(0xCB97E35A7D305AF1ull, p, head);
        Vector3 c = ENTITY::GET_ENTITY_COORDS(p, FALSE);
        float hd = ENTITY::GET_ENTITY_HEADING(p);
        under = t.z - h.z;
        ahead = (h.x - c.x) * -std::sin(hd) + (h.y - c.y) * std::cos(hd);
        return std::fabs(h.x - c.x) < 3.0f && std::fabs(t.z - c.z) < 3.0f;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
int g_aimWay = 1;         // the way in use: changes to the other when the game does not take it up (aim_way=auto)
int g_aimWaySwaps = 0;
uint32_t g_aimTurn = 0;
// One frame of a copy that may aim. True: it has an aim order, so the walk and stand orders must not be given.
bool aimStep(uint16_t id, Remote& rm, const Pose& p, const float cur[3], float blend, uint64_t now) {
    aimorder::In in;
    bool fresh = (rm.aiming && now - rm.aimAtWhen < 1000) || (rm.lastShot && now - rm.lastShot < 800 && rm.shotAtSet);
    in.want = g_cfg.aimPose && rm.kind == ENTITY_PLAYER && fresh && rm.weapon && !rm.weaponHandAt && !(p.flags & F_VEHICLE) && !rm.dead;
    bool byAim = rm.aiming && now - rm.aimAtWhen < 1000;
    for (int i = 0; i < 3; ++i) in.cur[i] = cur[i], in.pos[i] = p.pos[i], in.vel[i] = p.vel[i], in.at[i] = byAim || !rm.shotAtSet ? rm.aimAt[i] : rm.shotAt[i];
    if (!in.want)
        for (int i = 0; i < 3; ++i) in.at[i] = rm.aimOrder.at[i];  // held up a moment longer, where it was
    bool was = rm.aimOrder.on;
    aimorder::What w = aimorder::step(rm.aimOrder, in, now);
    if (w == aimorder::END) {
        TASK::CLEAR_PED_TASKS(rm.ped, FALSE, FALSE);
        rm.follow.lastIssued = rm.follow.lastTask = 0;  // follow.h's orders again, from the next frame
        rm.follow.standing = false;
        if (rm.aimLogged <= 8) logf("aim: player %u (%s): lowers its gun", id, rm.name.c_str());
        return true;
    }
    if (w == aimorder::STAND || w == aimorder::WALK) {
        if (!was) {
            rm.aimWay = g_cfg.aimWay == 1 || g_cfg.aimWay == 2 ? g_cfg.aimWay : g_cfg.aimWay < 0 ? static_cast<int>(1 + g_aimTurn++ % 2) : g_aimWay;
            rm.aimMeasureAt = now;
        }
        bool ok = w == aimorder::STAND ? guardedAimStand(rm.ped, cur, rm.aimOrder.at, rm.aimWay)
                                       : guardedAimWalk(rm.ped, rm.aimOrder.goal, rm.aimOrder.at, blend);
        if (rm.aimLogged++ < 8 || !ok)
            logf("aim: player %u (%s) aims at %.1f %.1f %.1f, %s: %s", id, rm.name.c_str(), rm.aimOrder.at[0], rm.aimOrder.at[1], rm.aimOrder.at[2],
                 w == aimorder::WALK ? "walking" : rm.aimWay == 1 ? "standing (way 1)" : "standing (way 2)", ok ? "ordered" : "CRASHED (guarded)");
    }
    if (!rm.aimOrder.on) return false;
    if (now - rm.aimMeasureAt >= 1000) {  // did it take? the game's gun task (0x152), and where the hand is
        rm.aimMeasureAt = now;
        BOOL gun = TASK::GET_IS_TASK_ACTIVE(rm.ped, 0x152);
        float under = 0, ahead = 0;
        bool hand = guardedHand(rm.ped, under, ahead);
        if (rm.aimMeasures++ < 60)
            logf("aim measure: player %u %s%s: gun task %s; right hand %s%.2f m under the head, %.2f m ahead; %.2f m off its spot", id,
                 rm.aimOrder.walking ? "walking" : "way ", rm.aimOrder.walking ? "" : rm.aimWay == 1 ? "1" : "2", gun ? "ON" : "off",
                 hand ? "" : "(not read) ", under, ahead, std::hypot(p.pos[0] - cur[0], p.pos[1] - cur[1]));
        if (!gun) {
            rm.aimOrder.on = false;  // given again in the next frame
            if (!rm.aimOrder.walking && ++rm.aimMisses >= 2 && !g_cfg.aimWay && rm.aimWay == g_aimWay && g_aimWaySwaps < 4) {
                rm.aimMisses = 0;
                g_aimWay = 3 - g_aimWay;
                ++g_aimWaySwaps;
                logf("aim: the game does not take up way %d: way %d from now on", 3 - g_aimWay, g_aimWay);
            }
        } else if (!rm.aimOrder.walking) {
            rm.aimMisses = 0;
        }
    }
    if (PED::IS_PED_SHOOTING(rm.ped) && rm.aimSelfShots++ < 5) logf("aim: player %u (%s): the aiming copy FIRES by itself", id, rm.name.c_str());
    return true;
}
bool guardedFight(Ped p, Ped target) {
    __try {
        TASK::TASK_COMBAT_PED(p, target, 0, 16, -1, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// crew_lab (23:22): TASK_COMBAT_PED does make crew bots fight (B 150 -> 48 in 4 s; the bot with events blocked shot
// 7 times, the other once), at a ped we made, i.e. a mission entity. The ambient ped we shot at gave "target none",
// so our target is made a mission entity first.
bool guardedFightMission(Ped p, Ped target) {
    __try {
        if (!ENTITY::IS_ENTITY_A_MISSION_ENTITY(target)) ENTITY::SET_ENTITY_AS_MISSION_ENTITY(target, TRUE, TRUE);
        TASK::TASK_COMBAT_PED(p, target, 0, 16, -1, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// GET_PED_NEARBY_PEDS writes a managed array object to its out cell (handler 0x4BCB640 -> 0x4BEAD50: the array is
// allocated, its pointer stored at the out pointer, then peds appended). Its layout isn't known, but every entity
// reference of a session starts with the same u64 (our own ped's .a), so the 16-byte references are picked out of
// the array's first 0x800 bytes by that. Read in the same frame, guarded.
int guardedNearbyPeds(Ped me, Ped* out, int max) {
    uint64_t arr = 0;
    int n = 0;
    __try {
        vh::invoke<void>(0x8173B594DC070A03ull, me, reinterpret_cast<Any>(&arr), -1);
        if (arr < 0x10000) return 0;
        const uint64_t* q = reinterpret_cast<const uint64_t*>(arr);
        for (int i = 0; i + 1 < 0x800 / 8 && n < max; i++)
            if (q[i] == me.a && q[i + 1] && q[i + 1] != me.b) {
                out[n].a = q[i], out[n].b = q[i + 1];
                ++n, ++i;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return n;
}
// Who is fighting us: the nearest ped (not ours) around us whose target is us or that is in combat with us; 0 if none.
Ped g_attacker;
uint64_t g_attackerAt = 0;
Ped findAttacker(Ped me, uint64_t now) {
    if (now - g_attackerAt < 1000) return g_attacker;
    g_attackerAt = now;
    g_attacker = Ped{};
    Ped around[48];
    int n = guardedNearbyPeds(me, around, 48);
    Vector3 mp = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    float best = 1e9f;
    int fighting = 0;
    for (int i = 0; i < n; i++) {
        Ped p = around[i];
        if (!ENTITY::DOES_ENTITY_EXIST(p) || ENTITY::IS_ENTITY_DEAD(p)) continue;
        bool ours = false;
        for (auto& [oid, o] : g_remotes) ours = ours || (o.spawned && o.ped == p);
        if (ours) continue;
        if (PED::GET_CURRENT_TARGET_FOR_PED(p) != me && !PED::IS_PED_IN_COMBAT(p, me)) continue;
        ++fighting;
        Vector3 pp = ENTITY::GET_ENTITY_COORDS(p, FALSE);
        float d = std::hypot(pp.x - mp.x, pp.y - mp.y);
        if (d < best) best = d, g_attacker = p;
    }
    static int logs = 0;
    if (logs < 30) {
        ++logs;
        logf("crew: nearby peds %d, fighting us %d, nearest %.0f m", n, fighting, g_attacker.valid() ? best : -1.0f);
    }
    return g_attacker;
}
bool guardedMyAimTarget(Entity& out) {
    __try {
        Entity e;
        if (!PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(PLAYER::GET_PLAYER_INDEX(), reinterpret_cast<Any>(&e)) || !e.valid()) return false;
        if (!ENTITY::IS_ENTITY_A_PED(e) || ENTITY::IS_ENTITY_DEAD(e)) return false;
        out = e;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// Who we are shooting at this frame (none if we are not shooting), worked out once a frame.
Entity myShotTarget(Ped me, uint64_t now) {
    static uint64_t at = 0;
    static Entity t;
    if (at == now) return t;
    at = now;
    t = Entity{};
    if (PED::IS_PED_SHOOTING(me)) guardedMyAimTarget(t);
    return t;
}
// How many peds fight us (COUNT_PEDS_IN_COMBAT_WITH_TARGET: 1 while the lab's attacker shot at us), once a frame.
int fightingUs(Ped me, uint64_t now) {
    static uint64_t at = 0;
    static int n = 0;
    if (at != now) {
        at = now;
        n = PED::COUNT_PEDS_IN_COMBAT_WITH_TARGET(me, 0);
    }
    return n;
}
// true while the ped fights (drive() then leaves it to the game). First play test (22:30): the bots were sent back to
// following 1.5 s after the order because the game did not report a target yet, and the walk orders (5 a second)
// kept the group's defending from ever starting. Now a fight lasts while our target lives (up to 30 s, the order
// given again every 3 s) or while anyone fights us, and the bot is not walked meanwhile.
bool crewStep(uint16_t id, Remote& rm, uint64_t now) {
    static const std::string prefix = iniString("crew", "");
    if (prefix.empty()) return false;
    if (rm.crew < 0) rm.crew = !rm.name.empty() && rm.name.rfind(prefix, 0) == 0 ? 1 : 0;
    if (rm.crew != 1) return false;
    if (rm.crewLabHold) return true;
    Ped me = PLAYER::PLAYER_PED_ID();
    if (!me.valid()) return false;
    if (!rm.crewJoined) {
        rm.crewJoined = true;
        rm.crewArmFrom = now + 10000;
        logf("crew: %s (player %u) joins our group: %s", rm.name.c_str(), id, guardedJoinCrew(me, rm.ped) ? "done" : "CRASHED (guarded)");
    }
    // Armed once, 10 s after it joins, in a calm moment, then the gun put away: drawing later is only a put in hand.
    if (rm.crewArmFrom && now >= rm.crewArmFrom) {
        rm.crewArmFrom = 0;
        const std::vector<uint32_t>& ok = giveOkList();
        if (!ok.empty() && !WEAPON::HAS_PED_GOT_WEAPON(rm.ped, static_cast<Hash>(ok[0]), 0, FALSE)) {
            const uint64_t c[8] = {0, 0, ok[0], 0, 100, 0, 0, 0};
            bool gok = false;
            giveHeld(rm.ped, c, gok);
            rm.crewHolsterAt = now + 2500;
            logf("crew: %s given its pistol ahead of time: %s", rm.name.c_str(), gok ? "asked" : "CRASHED (guarded)");
        }
    }
    if (rm.crewHolsterAt && now >= rm.crewHolsterAt) {
        rm.crewHolsterAt = 0;
        const std::vector<uint32_t>& okh = giveOkList();
        logf("crew: %s has its pistol: %d", rm.name.c_str(), okh.empty() ? -1 : (int)WEAPON::HAS_PED_GOT_WEAPON(rm.ped, static_cast<Hash>(okh[0]), 0, FALSE));
        if (!rm.weapon && !rm.crewFight) guardedSetWeapon(rm.ped, guardedUnarmed(rm.ped));
    }
    Vector3 a = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE), b = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    float away = std::hypot(a.x - b.x, a.y - b.y);
    // In a fight, 15 m from us is the end of the leash: back to us, then the fight again (from 7 m, or after 5 s).
    if (rm.crewFight && !rm.crewRegroupAt && away > 15.0f && away < 40.0f) {
        rm.crewRegroupAt = now;
        logf("crew: %s strayed %.0f m in the fight: back to us: %s", rm.name.c_str(), away,
             guardedRegroup(rm.ped, me) ? "ordered" : "CRASHED (guarded)");
    }
    if (rm.crewRegroupAt) {
        if (rm.crewFight && away > 7.0f && now - rm.crewRegroupAt < 5000) return true;  // still running back
        logf("crew: %s back with us (%.0f m), fights again", rm.name.c_str(), away);
        rm.crewRegroupAt = 0;
        rm.crewOrderAt = 0;      // the target's order again now
        rm.crewDefend = Ped{};   // and the attacker's
    }
    // Who we shoot at: fight that one.
    Entity target = myShotTarget(me, now);
    bool ours = target == me;
    for (auto& [oid, o] : g_remotes) ours = ours || (o.spawned && o.ped == target);
    if (target.valid() && !ours && target != rm.crewTarget) {
        rm.crewTarget = target;
        rm.crewOrderAt = now;
        rm.crewOrderedAt = now;
        if (!rm.crewFight) TASK::CLEAR_PED_TASKS(rm.ped, FALSE, FALSE);
        rm.crewFight = true;
        logf("crew: %s fights who we shoot at: %s", rm.name.c_str(), guardedFightMission(rm.ped, target) ? "ordered" : "CRASHED (guarded)");
    }
    bool targetUp = rm.crewTarget.valid() && ENTITY::DOES_ENTITY_EXIST(rm.crewTarget) && !ENTITY::IS_ENTITY_DEAD(rm.crewTarget) &&
                    now - rm.crewOrderedAt < 30000;
    if (rm.crewTarget.valid() && !targetUp) {
        logf("crew: %s: our target is %s", rm.name.c_str(), now - rm.crewOrderedAt >= 30000 ? "still up after 30 s: let go" : "down");
        rm.crewTarget = Entity{};
    }
    if (targetUp && now - rm.crewOrderAt >= 3000) {
        rm.crewOrderAt = now;
        if (PED::GET_CURRENT_TARGET_FOR_PED(rm.ped) != rm.crewTarget) guardedFightMission(rm.ped, rm.crewTarget);
    }
    // Anyone fighting us: stop walking it and let the group defend us.
    int threats = fightingUs(me, now);
    if (threats > 0 && away < 40.0f) {
        if (!rm.crewFight) {
            TASK::CLEAR_PED_TASKS(rm.ped, FALSE, FALSE);
            logf("crew: %s defends us (%d fighting us), %.0f m from us", rm.name.c_str(), threats, away);
        }
        rm.crewFight = true;
        rm.crewCalmSince = now;
        // The group's own defending never picked a target (23:11: "2 fighting us, target none"): the nearest attacker
        // is ordered, again every 3 s while the bot has another target.
        Ped att = targetUp ? Ped{} : findAttacker(me, now);
        if (att.valid() && (att != rm.crewDefend || (now - rm.crewDefendAt >= 3000 && PED::GET_CURRENT_TARGET_FOR_PED(rm.ped) != att))) {
            bool first = att != rm.crewDefend;
            rm.crewDefend = att;
            rm.crewDefendAt = now;
            bool ok = guardedFightMission(rm.ped, att);
            if (first) logf("crew: %s fights who attacks us: %s", rm.name.c_str(), ok ? "ordered" : "CRASHED (guarded)");
        }
    }
    Entity cur = PED::GET_CURRENT_TARGET_FOR_PED(rm.ped);
    bool busy = cur.valid() && cur != me && !ENTITY::IS_ENTITY_DEAD(cur);
    if (targetUp || busy) rm.crewCalmSince = now;
    if (rm.crewFight) {
        // Unarmed in a fight: the pistol (the one gun known to give safely), in hand once it arrives.
        const std::vector<uint32_t>& ok = giveOkList();
        if (!ok.empty() && !rm.crewArmAt && !WEAPON::HAS_PED_GOT_WEAPON(rm.ped, static_cast<Hash>(ok[0]), 0, FALSE)) {
            const uint64_t c[8] = {0, 0, ok[0], 0, 100, 0, 0, 0};
            bool gok = false;
            giveHeld(rm.ped, c, gok);
            rm.crewArmAt = now + 2000;
            logf("crew: %s armed for the fight: %s", rm.name.c_str(), gok ? "asked" : "CRASHED (guarded)");
        }
        // In a fight the pistol goes in hand (once a second while it isn't): defending bots were empty-handed, as
        // nothing put an earlier given pistol back in hand (22:56: "target none, shooting 0" all fight).
        if (!ok.empty() && !rm.crewArmAt && now - rm.crewHandAt >= 1000) {
            rm.crewHandAt = now;
            if (WEAPON::HAS_PED_GOT_WEAPON(rm.ped, static_cast<Hash>(ok[0]), 0, FALSE) && currentWeapon(rm.ped) != ok[0])
                guardedSetWeapon(rm.ped, ok[0]);
        }
        if (now - rm.crewLog >= 1000) {
            rm.crewLog = now;
            logf("crew: %s holds 0x%llX, has the pistol %d", rm.name.c_str(), (unsigned long long)currentWeapon(rm.ped),
                 ok.empty() ? -1 : (int)WEAPON::HAS_PED_GOT_WEAPON(rm.ped, static_cast<Hash>(ok[0]), 0, FALSE));
            logf("crew: %s fighting: target %s, our target %s, %d fighting us, shooting %d, %.0f m from us", rm.name.c_str(),
                 cur.valid() ? (cur == rm.crewTarget ? "OURS" : "other") : "none", targetUp ? "up" : "-", threats,
                 (int)PED::IS_PED_SHOOTING(rm.ped), away);
        }
    }
    if (rm.crewArmAt && now >= rm.crewArmAt) {
        rm.crewArmAt = 0;
        const std::vector<uint32_t>& ok = giveOkList();
        if (!ok.empty() && WEAPON::HAS_PED_GOT_WEAPON(rm.ped, static_cast<Hash>(ok[0]), 0, FALSE)) guardedSetWeapon(rm.ped, ok[0]);
    }
    if (rm.crewFight && (away >= 40.0f || (!targetUp && threats == 0 && now - rm.crewCalmSince > 3000))) {
        rm.crewFight = false;
        rm.crewTarget = Entity{};
        if (away >= 40.0f) TASK::CLEAR_PED_TASKS(rm.ped, FALSE, FALSE);
        rm.follow.lastIssued = 0;
        logf("crew: %s back to following (%s)", rm.name.c_str(), away >= 40.0f ? "too far from us" : "no one left to fight");
    }
    return rm.crewFight;
}

void drive(uint16_t id, Remote& rm, uint64_t now) {
    if (rm.kind == ENTITY_VEHICLE) {
        driveVehicle(id, rm, now);
        return;
    }
    if (rm.kind == ENTITY_PED) {
        crowd::drivePed(id, rm, now);
        return;
    }
    if (!ENTITY::DOES_ENTITY_EXIST(rm.ped)) {
        logf("player %u (%s): the game removed our ped; creating it again", id, rm.name.c_str());
        rm.spawned = false;
        rm.ped = Ped{};
        rm.nextSpawnTry = now + 1000;
        return;
    }
    if (csync::holdDead(id, rm)) return;  // death_sync: a dead player's copy lies where it fell
    Pose p;
    if (!poseAt(rm, renderTime(rm, now), p)) return;
    applyWeapon(id, rm);
    bool onFoot = !rm.vehNet && !(p.flags & (F_FALL | F_JUMP | F_VEHICLE | F_SWIM | F_CLIMB));
    if (!onFoot) {
        rm.stall.since = 0;
        if (rm.floating) {
            ENTITY::SET_ENTITY_HAS_GRAVITY(rm.ped, TRUE);
            PED::SET_PED_GRAVITY(rm.ped, TRUE);
            rm.floating = false;
        }
    }
    if (seatPed(id, rm, now)) return;  // in a vehicle: the vehicle carries it
    if (people::punching(rm, now)) return;
    if (crewStep(id, rm, now)) return;  // fighting beside us: the game moves it
    Vector3 cur = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
    if (now - rm.lastReport >= 5000) {
        rm.lastReport = now;
        Vector3 mine = ENTITY::GET_ENTITY_COORDS(PLAYER::PLAYER_PED_ID(), FALSE);
        float mx = cur.x - mine.x, my = cur.y - mine.y, mz = cur.z - mine.z;
        BOOL vis = ENTITY::IS_ENTITY_VISIBLE(rm.ped);
        logf("player %u (%s): ped at %.1f %.1f %.1f, %.1f m from us (dz %.1f), pose %.1f %.1f %.1f, visible %d", id,
             rm.name.c_str(), cur.x, cur.y, cur.z, std::sqrt(mx * mx + my * my + mz * mz), mz, p.pos[0], p.pos[1],
             p.pos[2], (int)vis);
        if (!vis && !rm.hiddenForLook && !rm.hiddenNoCar) {
            ENTITY::SET_ENTITY_VISIBLE(rm.ped, TRUE);
            ENTITY::SET_ENTITY_ALPHA(rm.ped, 255, FALSE);
        }
    }
    float dx = p.pos[0] - cur.x, dy = p.pos[1] - cur.y, dz = p.pos[2] - cur.z;
    float err = std::sqrt(dx * dx + dy * dy + dz * dz);
    float speed = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1]);
    Vector3 target = vec(p.pos[0], p.pos[1], p.pos[2]);
    // Floor guard. Where our game has no floor loaded under a remote (an interior it has not streamed, as the store
    // by the gas station: 2026-12-10, a bot in it fell, was placed back from 8 m and fell again every 1.2 s), the
    // ped falls although its player walks. While the sender is on foot and not falling: keep the interior at its
    // pose loaded. Once it sinks 0.8 m, suspend gravity and follow all three coordinates.
    if (g_cfg.floorGuard) {
        int interior = INTERIOR::GET_INTERIOR_AT_COORDS(target);
        if (interior != rm.pinnedInterior) {
            if (rm.pinnedInterior) INTERIOR::UNPIN_INTERIOR(rm.pinnedInterior);
            if (interior) INTERIOR::PIN_INTERIOR_IN_MEMORY(interior);
            if (interior) logf("player %u (%s): in interior %d, asked to keep it loaded", id, rm.name.c_str(), interior);
            rm.pinnedInterior = interior;
        }
        if (onFoot) {
            if (!rm.floating && cur.z < p.pos[2] - 0.8f) {
                rm.floatMinMs = rm.lastFloatEnd && now - rm.lastFloatEnd < 5000 ? 6000 : 2000;
                rm.floating = true;
                rm.floatSince = now;
                rm.floorOkSince = 0;
                ++rm.floatCount;
                ENTITY::SET_ENTITY_HAS_GRAVITY(rm.ped, FALSE);
                PED::SET_PED_GRAVITY(rm.ped, FALSE);
                logf("player %u (%s): no floor under it (%.1f m under its pose%s): held at its height for %u ms or more (%d)",
                     id, rm.name.c_str(), p.pos[2] - cur.z, interior ? ", interior" : "", rm.floatMinMs, rm.floatCount);
            }
            if (rm.floating) {
                rm.stall.since = 0;
                float hag = ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(rm.ped, FALSE);
                // A roof or counter can have collision well above the reported ground.
                bool probe = now - rm.floatSince >= 6000;
                bool ok = ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(rm.ped) && (probe || (hag > 0.5f && hag < 1.5f)) &&
                          (!interior || INTERIOR::IS_INTERIOR_READY(interior));
                if (!ok) rm.floorOkSince = 0;
                else if (!rm.floorOkSince) rm.floorOkSince = now;
                if (rm.floorOkSince && now - rm.floorOkSince >= 1000 && now - rm.floatSince >= rm.floatMinMs) {
                    ENTITY::SET_ENTITY_HAS_GRAVITY(rm.ped, TRUE);
                    PED::SET_PED_GRAVITY(rm.ped, TRUE);
                    rm.floating = false;
                    rm.lastFloatEnd = now;
                    logf("player %u (%s): floor there again after %llu ms", id, rm.name.c_str(),
                         (unsigned long long)(now - rm.floatSince));
                } else if (err > 0.05f) {
                    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(rm.ped, target, FALSE, FALSE, FALSE, -1.0f);
                    cur = target;
                }
            }
        }
    }
    if (onFoot && !rm.floating && rm.stall.recover(now, cur.x, cur.y, std::hypot(dx, dy))) {
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(rm.ped, target, FALSE, FALSE, FALSE, -1.0f);
        logf("player %u: stalled %.1f m from pose, placed back on path", id, err);
        cur = target;
        rm.follow = {};
    }
    if (id == kMirrorId || (g_cfg.observe && rm.kind == ENTITY_PLAYER)) mirrorMeasure(rm, p, err, now);
    rm.lastErr = err;
    float truePos[3] = {p.pos[0], p.pos[1], p.pos[2]};
    bool ledAhead = false;
    if (g_cfg.aheadMs > 0 && speed > 1.0f) {
        // ahead_ms: follow the pose this much later (the ped runs ~0.4 s behind what it is given); measured
        // above against the real one. For a player past its newest pose this is poseAt's extrapolation.
        Pose pf;
        uint32_t ahead = static_cast<uint32_t>(g_cfg.aheadMs);
        if (g_cfg.aheadAdapt && poseAt(rm, renderTime(rm, now) + ahead, pf)) {
            // Where the path turns between now and the point ahead, going straight to that point cuts the corner:
            // take the angle between the motion now and the motion there, and aim nearer (down to a fifth) the
            // sharper it is. Slow motion gets less ahead too.
            float v0 = std::hypot(p.vel[0], p.vel[1]), v1 = std::hypot(pf.vel[0], pf.vel[1]);
            float turn = 0;
            if (v0 > 0.5f && v1 > 0.5f) {
                float c = (p.vel[0] * pf.vel[0] + p.vel[1] * pf.vel[1]) / (v0 * v1);
                turn = std::acos(std::max(-1.0f, std::min(1.0f, c)));  // radians
            } else if (v1 <= 0.5f) {
                turn = 3.1416f;  // it stops there: no point going past where it stops
            }
            float k = std::max(0.2f, 1.0f - turn / 1.5708f);
            if (speed < 2.0f) k = std::min(k, 0.6f);
            ahead = static_cast<uint32_t>(ahead * k);
        }
        if (poseAhead(rm, renderTime(rm, now), ahead, pf) &&
            std::hypot(pf.pos[0] - p.pos[0], pf.pos[1] - p.pos[1]) < 8.0f) {
            p.pos[0] = pf.pos[0];
            p.pos[1] = pf.pos[1];
            p.vel[0] = pf.vel[0];
            p.vel[1] = pf.vel[1];
            ledAhead = true;
        }
    }

    // A jump: on the flag's rising edge (the sender's IS_PED_JUMPING), once a second at most.
    // Did the last jump order make the ped jump? (IS_PED_JUMPING, or it rose 30 cm) Judged within 1 s.
    if (rm.jumpVariant >= 0) {
        if (PED::IS_PED_JUMPING(rm.ped) || PED::IS_PED_CLIMBING(rm.ped)) rm.jumpAnim = true;
        if (cur.z - rm.jumpZ > 0.3f) rm.jumpSeen = true;
        if (now - rm.lastJump > 1000) {
            JumpStats& js = g_jumps[rm.jumpVariant];
            ++js.tried;
            if (rm.jumpSeen) ++js.jumped;
            if (rm.jumpAnim) ++js.anim;
            logf("jump test: way %d (%s) %s | so far:%s", rm.jumpVariant, kJumpWays[rm.jumpVariant],
                 rm.jumpAnim ? (rm.jumpSeen ? "JUMPED with the jump animation" : "jump animation, no height")
                             : (rm.jumpSeen ? "rose (no jump animation)" : "did not jump"),
                 jumpSummary().c_str());
            rm.jumpVariant = -1;
        }
    }
    // Events, when the timeline reaches the moment they happened (one too late by 2 s is dropped).
    // A jump: jump_mode=test (the default for now) tries each way in turn and the log says which works.
    uint32_t rt = renderTime(rm, now);
    bool jumpNow = false;
    while (!rm.events.empty() && tdiff(rt, rm.events.front().t) >= 0) {
        auto ev = rm.events.front();
        rm.events.pop_front();
        if (tdiff(rt, ev.t) > 2000) continue;
        ++rm.eventsPlayed;
        if (ev.kind == EVENT_JUMP) jumpNow = true;
        if (ev.kind == EVENT_SHOOT) {
            rm.lastShot = now;
            if (rm.spawned && id != kMirrorId) people::scare(rm.ped, now);
            if (id == kMirrorId || (g_cfg.observe && rm.kind == ENTITY_PLAYER)) ++g_mtotal.shotsIn;
            if (rm.shotsLogged++ < 20 && ev.data.size() >= 12) {
                float at[3];
                std::memcpy(at, ev.data.data(), 12);
                logf("player %u (%s) shoots at %.1f %.1f %.1f", id, rm.name.c_str(), at[0], at[1], at[2]);
            }
            float shot[3];
            bool shotOk = ev.data.size() >= 12 && (std::memcpy(shot, ev.data.data(), 12), usable(shot, 3));
            if (shotOk) {
                std::memcpy(rm.shotAt, shot, 12);
                rm.shotAtSet = true;
            }
            if (g_cfg.shotFx && rm.spawned && shotOk) {
                float at[3];
                std::memcpy(at, ev.data.data(), 12);
                const std::vector<uint32_t>& gok = giveOkList();
                uint32_t w = rm.weaponGiven ? static_cast<uint32_t>(rm.weaponGiven) : (gok.empty() ? 0x362C337Eu : gok[0]);
                bool ok = guardedShotFx(rm.ped, at, w, g_cfg.shotDamage);
                if (rm.shotsShown++ < 5)
                    logf("player %u (%s): shot shown (weapon 0x%08X, damage %d): %s", id, rm.name.c_str(), w, g_cfg.shotDamage,
                         ok ? "asked" : "CRASHED (guarded)");
            }
        }
        if (ev.kind == EVENT_ENTER_VEHICLE || ev.kind == EVENT_LEAVE_VEHICLE)
            logf("player %u (%s) %s a vehicle", id, rm.name.c_str(), ev.kind == EVENT_ENTER_VEHICLE ? "gets into" : "gets out of");
    }
    if (jumpNow && g_cfg.jumpMode == -2) jumpNow = false;  // jump_mode=off: remote jumps are not played at all
    if (jumpNow && now - rm.lastJump > 500 && !(p.flags & F_VEHICLE)) {
        static const int kTry[] = {6, 7, 8, 9, 5};  // jump_mode=test: the candidates in turn
        int way = g_cfg.jumpMode >= 0 ? g_cfg.jumpMode : kTry[g_jumpTurn++ % 5];
        // Running: the game's own jump, with its animation (11 and 12 jumped with it only while running, 23:52/23:56);
        // walking or standing still it does not, so the copy follows the sender's height (a jump without the animation).
        if (g_cfg.jumpMode == 5 && g_cfg.jumpRun > 0 && std::hypot(p.vel[0], p.vel[1]) > 2.5f) way = g_cfg.jumpRun;
        bb(id, "jump", p.pos, static_cast<float>(way));
        if (way >= 13) {
            // 13-14: no clearing (the copy keeps its run: 11 and 12 jumped with the animation only while running,
            // 23:52/23:56); 13 _TASK_JUMP_2 to 1 s ahead now, 14 TASK_JUMP(ped, TRUE) now.
            rm.delayedJumpAt = now;
        } else if (way >= 10) {
            // 10-12: clear now, jump order a few frames later (an order in the frame of the clearing may be lost):
            // 10 TASK_JUMP(ped, TRUE); 11 the 4-argument form; 12 _TASK_JUMP_2 to 1 s ahead. No placing over it.
            TASK::CLEAR_PED_TASKS(rm.ped, FALSE, FALSE);
            rm.delayedJumpAt = now + 60;
            rm.follow.lastIssued = 0;
        } else {
            doJump(rm.ped, way, p);
        }
        if (way == 5 && g_cfg.jumpPlace == 2) {
            TASK::CLEAR_PED_TASKS(rm.ped, FALSE, FALSE);  // no walk order under the placing
            rm.follow.lastIssued = 0;  // and a new one right after it (retask_deg would think the old one still runs)
        }
        rm.jumpVariant = way;
        rm.jumpWay = way;
        rm.jumpZ = cur.z;
        rm.jumpSeen = false;
        rm.jumpAnim = false;
        rm.lastJump = now;
        rm.follow.lastTask = now;
        rm.follow.standing = false;
    }
    if (rm.delayedJumpAt && now >= rm.delayedJumpAt) {
        rm.delayedJumpAt = 0;
        bb(id, "jump-order", p.pos, static_cast<float>(rm.jumpWay));
        if (rm.jumpWay == 10 || rm.jumpWay == 14) TASK::TASK_JUMP(rm.ped, TRUE);
        else if (rm.jumpWay == 11) vh::invoke<void>(0xFB1F984EF51BF79Eull, rm.ped, TRUE, FALSE, FALSE);
        else {
            Vector3 to = vec(p.pos[0] + p.vel[0], p.pos[1] + p.vel[1], p.pos[2]);
            TASK::_TASK_JUMP_2(rm.ped, to, Entity{});
        }
    }
    if (now - rm.lastJump < 1200) {  // let the jump play: no walk order or stand-still over it
        if (rm.jumpWay == 5 || rm.jumpWay == 8 || rm.jumpWay == 9) {
            // jump_place=coords: SET_ENTITY_COORDS every frame (with it the game crashed ~60 % of the runs; with
            // the copy not jumping, 0 of 3); nooffset: SET_ENTITY_COORDS_NO_OFFSET.
            if (g_cfg.jumpPlace == 1)
                ENTITY::SET_ENTITY_COORDS_NO_OFFSET(rm.ped, target, FALSE, FALSE, FALSE, -1.0f);
            else
                ENTITY::SET_ENTITY_COORDS(rm.ped, target, FALSE, FALSE, FALSE, FALSE, -1.0f);
            ENTITY::SET_ENTITY_HEADING(rm.ped, p.heading);
        }
        return;
    }

    // Where it is and how fast it falls (for blend: the vertical speed stays the game's).
    float zVel = 0;
    if (rm.prevZT && now > rm.prevZT) zVel = (cur.z - rm.prevZ) / (static_cast<float>(now - rm.prevZT) / 1000.0f);
    rm.prevZ = cur.z;
    rm.prevZT = now;
    if (g_cfg.noCollide) {
        // no_collide=1: we walk through remote peds (bumping into the mirror seemed to crash the game).
        Ped me = PLAYER::PLAYER_PED_ID();
        ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(rm.ped, me, TRUE);
        ENTITY::SET_ENTITY_NO_COLLISION_ENTITY(me, rm.ped, TRUE);
    }
    follow::Params fk;
    fk.teleportM = g_cfg.teleportM;
    fk.maxRate = g_cfg.maxRate;
    fk.minRate = g_cfg.minRate;
    if (g_cfg.taskMs > 0) fk.taskEveryMs = static_cast<uint32_t>(g_cfg.taskMs);
    fk.nudgeRate = g_cfg.nudge;
    fk.farSlideRate = g_cfg.farSlide;
    fk.farSlideFromM = g_cfg.farSlideFrom;
    fk.behindBiasS = g_cfg.behindBias;
    fk.stopM = g_cfg.stopM;
    fk.glideFromM = g_cfg.farGlide;
    fk.retaskTurnDeg = g_cfg.retaskDeg;
    follow::Target tg{};
    for (int i = 0; i < 3; ++i) {
        tg.pos[i] = p.pos[i];
        tg.vel[i] = p.vel[i];
    }
    tg.heading = p.heading;
    tg.gait = p.flags & GAIT_MASK;
    if (ledAhead && g_cfg.aheadTrueErr) {
        tg.haveTrue = true;
        for (int i = 0; i < 3; ++i) tg.truePos[i] = truePos[i];
    }
    {
        Pose pa;  // the path 0.7 s later, from the timeline (the mirror has 1.5 s of it; a player 0.12 s, then a guess)
        if (g_cfg.leadMs > 0 && poseAhead(rm, renderTime(rm, now), static_cast<uint32_t>(g_cfg.leadMs), pa) &&
            std::isfinite(pa.pos[0]) && std::isfinite(pa.pos[1]) && std::hypot(pa.pos[0] - p.pos[0], pa.pos[1] - p.pos[1]) < 15.0f) {
            tg.haveAhead = true;
            for (int i = 0; i < 3; ++i) tg.ahead[i] = pa.pos[i];
        }
    }
    float curA[3] = {cur.x, cur.y, cur.z}, curV[3] = {0, 0, zVel};
    follow::Step o = follow::step(g_cfg.move, fk, rm.follow, tg, curA, curV, now);
    if (rm.floating) o.place = o.setVel = false;  // already at the real pose, never slide toward the extrapolation
    if (rm.aimOrder.on && o.err < 1.0f) o.place = o.heading = false;  // aiming: its order keeps it there, a nudge would fight it
    if (o.place) {
        bool fromFar = o.err > fk.teleportM;
        if (fromFar && g_cfg.placeClear) {
            // place_clear: like the jump, no walk order under a placing from far (the crash's suspect)
            TASK::CLEAR_PED_TASKS(rm.ped, FALSE, FALSE);
            rm.follow.lastIssued = 0;
            bb(id, "clear-before-place");
        }
        bb(id, fromFar ? "place-far" : "place", o.placePos, o.err);
        bool full = o.err > fk.teleportM || g_cfg.move == follow::SET;
        // (run 5: SET_ENTITY_COORDS_NO_OFFSET here made copies hop along instead of running; back to the old call)
        ENTITY::SET_ENTITY_COORDS(rm.ped, vec(o.placePos[0], o.placePos[1], o.placePos[2]), FALSE, FALSE, FALSE, full, -1.0f);
        if (o.err > fk.teleportM) {
            if (id == kMirrorId || g_cfg.observe) { ++g_mstats.placed; ++g_mtotal.placed; }
            logf("player %u (%s): %.1f m off, placed", id, rm.name.c_str(), o.err);
        }
    }
    if (o.heading) ENTITY::SET_ENTITY_HEADING(rm.ped, p.heading);
    if (rm.aiming && rm.weapon && now - rm.aimAtWhen < 1000) {
        // Aiming: face the aim point (heading in radians in this build, 0 north, counter-clockwise; degrees gave
        // 156 deg off, 22:08) while not walking.
        Vector3 c = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
        float want = std::atan2(-(rm.aimAt[0] - c.x), rm.aimAt[1] - c.y);
        float speedNow = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1]);
        if (g_cfg.aimFace && speedNow < 0.5f && !rm.aimOrder.on) ENTITY::SET_ENTITY_HEADING(rm.ped, want < 0 ? want + 6.2831853f : want);
        if (id == kMirrorId || (g_cfg.observe && rm.kind == ENTITY_PLAYER)) {
            float d = std::fmod(std::fabs(ENTITY::GET_ENTITY_HEADING(rm.ped) - want) * 57.29578f + 720.0f, 360.0f);
            if (d > 180.0f) d = 360.0f - d;
            for (MirrorStats* m : {&g_mstats, &g_mtotal}) {
                ++m->aimN;
                m->aimErrSum += d;
            }
        }
    }
    if (g_cfg.taskCheck && now >= rm.nextTaskCheck) {
        // task_check: is the walk order still on? (GET_SCRIPT_TASK_STATUS, GTA V's hash of the go-to task.)
        // 1: logs status changes; 2: also gives the order again when it is gone while the ped should move.
        rm.nextTaskCheck = now + 250;
        static bool first = true;
        if (first) logf("task_check: first GET_SCRIPT_TASK_STATUS call");
        int st = TASK::GET_SCRIPT_TASK_STATUS(rm.ped, 0x93399E79u, FALSE);
        if (first) logf("task_check: it returned %d", st);
        first = false;
        float sp = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1]);
        if (g_cfg.taskCheck == 3) {
            // Which GET_IS_TASK_ACTIVE indices are on while walking, and while standing? (once each, 0-599)
            static int scans = 0;
            bool walking = sp > 1.0f, standing = sp < 0.05f;
            static uint64_t standSince = 0;
            if (!standing) standSince = now;
            if ((walking && !(scans & 1)) || (standing && now - standSince > 3000 && !(scans & 2))) {
                if (scans == 0) logf("task_check: calling GET_IS_TASK_ACTIVE 0-599");
                std::string on;
                for (int i = 0; i < 600; ++i)
                    if (TASK::GET_IS_TASK_ACTIVE(rm.ped, i)) on += " " + std::to_string(i);
                logf("task_check: %s (%.1f m/s), active tasks:%s", walking ? "walking" : "standing", sp, on.c_str());
                scans |= walking ? 1 : 2;
            }
        }
        if (st != rm.lastTaskStatus && rm.taskStatusLogs++ < 80)
            logf("player %u (%s): task status %d -> %d (moving %.1f m/s)", id, rm.name.c_str(), rm.lastTaskStatus, st, sp);
        rm.lastTaskStatus = st;
        // Walking: tasks 215 238 255 (and 267) are on; standing still: 33 46 267 (GET_IS_TASK_ACTIVE scan, 21:50).
        bool walkOn = TASK::GET_IS_TASK_ACTIVE(rm.ped, 215) || TASK::GET_IS_TASK_ACTIVE(rm.ped, 238) ||
                      TASK::GET_IS_TASK_ACTIVE(rm.ped, 255);
        bool stillOn = TASK::GET_IS_TASK_ACTIVE(rm.ped, 33) || TASK::GET_IS_TASK_ACTIVE(rm.ped, 46);
        if (g_cfg.taskCheck == 2 && sp > 0.5f && !walkOn && !stillOn && !o.task && now - rm.lastJump > 1300) {
            if (rm.taskRedo < 20) logf("player %u (%s): no walk order while moving %.1f m/s: giving it again", id, rm.name.c_str(), sp);
            ++rm.taskRedo;
            if (id == kMirrorId || g_cfg.observe) ++g_mtotal.taskRedo;
            TASK::TASK_GO_TO_COORD_ANY_MEANS(rm.ped, vec(p.pos[0], p.pos[1], p.pos[2]), 2.0f, Entity{}, FALSE, 0, g_cfg.anyMeansRange);
            rm.follow.lastIssued = 0;  // the next frame gives the real order
        }
    }
    if (rm.kind == ENTITY_PLAYER && emotes::copy(id, rm.ped, now)) o.task = o.stand = false;
    else if (aimStep(id, rm, p, curA, o.blend, now)) o.task = o.stand = false;  // it aims: its aim order walks it, or holds it
    if (o.task) {
        // blend_as=speed: give the walk order the speed itself (m/s, a little more while behind), in case
        // this build reads that argument as a speed; gait (default): 1 walk, 2 run, 3 sprint as in GTA V.
        float b = o.blend;
        if (g_cfg.blendAsSpeed) {
            float sp = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1]);
            b = std::fmax(1.0f, sp * (o.behind > 0.3f ? 1.25f : 1.05f));
        }
        bb(id, "goto", o.goal, b);
        TASK::TASK_GO_TO_COORD_ANY_MEANS(rm.ped, vec(o.goal[0], o.goal[1], o.goal[2]), b, Entity{}, FALSE, 0, g_cfg.anyMeansRange);
    }
    if (o.stand) {
        bb(id, "stand");
        TASK::CLEAR_PED_TASKS(rm.ped, FALSE, FALSE);
        TASK::TASK_STAND_STILL(rm.ped, -1);
    }
    if (o.moveRate > 0 && !g_cfg.noRate) {
        PED::SET_PED_MOVE_RATE_OVERRIDE(rm.ped, o.moveRate);
        if (g_cfg.forceGait && tg.gait) {  // force_gait=1: hold the sender's gait every frame, not the task's
            PED::SET_PED_MAX_MOVE_BLEND_RATIO(rm.ped, 3.0f);
            TASK::SET_PED_DESIRED_MOVE_BLEND_RATIO(rm.ped, static_cast<float>(tg.gait));
        }
    }
    if (o.setVel) ENTITY::SET_ENTITY_VELOCITY(rm.ped, vec(o.vel[0], o.vel[1], o.vel[2]));
}

// Name tags. The game's GET_SCREEN_COORD_FROM_WORLD_COORD never answers here, so we project from
// the rendered camera ourselves. Which component of GET_FINAL_RENDERED_CAM_ROT is the yaw and which
// the pitch, and in what unit, is not known for this build (the first guess put the tags anywhere),
// so 24 readings are tried on our own head: the one that keeps it near the middle of the screen in
// third person wins (calibration; the log says which). Until then, the GTA V reading.
struct ProjCand {
    int yawI, pitchI;
    bool rad;
    float yawSign;
    int score = 0;
};
std::vector<ProjCand> g_cands;
int g_proj = -1, g_calFrames = 0;
bool g_calDone = false;


float comp(const Vector3& v, int i) { return i == 0 ? v.x : (i == 1 ? v.y : v.z); }

// The camera's heading in radians, as the name tags read it (calibrated, else GTA V's reading).
float camYawRad() {
    Vector3 rot = CAM::GET_FINAL_RENDERED_CAM_ROT(2);
    if (g_proj >= 0 && g_proj < static_cast<int>(g_cands.size())) {
        const ProjCand& c = g_cands[g_proj];
        return comp(rot, c.yawI) * (c.rad ? 1.0f : 0.01745329252f) * c.yawSign;
    }
    return rot.z;  // radians (what calibration found in Larp 1, as worldToScreen assumes)
}

namespace ui { extern int g_w, g_h; }  // the game window's size (ui.h, further down)
bool projectWith(const ProjCand& c, Vector3 w, Vector3 cam, Vector3 rot, float fov, float& sx, float& sy) {
    const float k = c.rad ? 1.0f : 0.01745329252f;
    float yaw = comp(rot, c.yawI) * k * c.yawSign, pitch = comp(rot, c.pitchI) * k;
    // The window's own shape: tags and markers sat off to the side on 21:9 and 32:9 screens with a fixed 16:9.
    float aspect = ui::g_h > 0 ? static_cast<float>(ui::g_w) / static_cast<float>(ui::g_h) : 16.f / 9.f;
    return target::project({w.x, w.y, w.z}, {cam.x, cam.y, cam.z}, yaw, pitch, fov, aspect, sx, sy);  // target.h
}

void camNow(Vector3& cam, Vector3& rot, float& fov) {
    cam = CAM::GET_FINAL_RENDERED_CAM_COORD();
    rot = CAM::GET_FINAL_RENDERED_CAM_ROT(2);
    fov = CAM::GET_FINAL_RENDERED_CAM_FOV();
    if (fov > 0.2f && fov < 3.2f) fov *= 57.2957795f;  // radians
    if (!(fov > 1.f && fov < 170.f)) fov = 50.f;
}

// One frame of calibration: our head should be near the middle (third person, on foot).
void calibrate(Ped me, uint64_t now) {
    if (g_calDone) return;
    // 1.0.2.1: the reading is known (yaw = rot.z, pitch = rot.x, radians: the tags' default). Worked out on the
    // loading screen it once came out wrong (yaw = rot.x, 2026-12-14) and the tags never turned with the camera.
    if (getGameVersion() == 1794606036u && !g_cfg.tagCalibrate) {
        g_calDone = true;
        g_proj = -1;
        logf("tags: this build's camera reading (yaw = rot.z, pitch = rot.x, radians), not worked out");
        return;
    }
    if (DLC::GET_IS_LOADING_SCREEN_ACTIVE()) return;
    if (g_cands.empty()) {
        for (int y = 0; y < 3; ++y)
            for (int p = 0; p < 3; ++p)
                if (p != y)
                    for (int r = 0; r < 2; ++r)
                        for (int sgn = 0; sgn < 2; ++sgn) g_cands.push_back({y, p, r == 1, sgn ? -1.f : 1.f});
    }
    Vector3 head = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    head.z += 0.6f;
    Vector3 cam, rot;
    float fov;
    camNow(cam, rot, fov);
    float dx = head.x - cam.x, dy = head.y - cam.y;
    if (dx * dx + dy * dy < 1.0f || dx * dx + dy * dy > 225.0f) return;  // first person, a cutscene or a far camera: no use
    ++g_calFrames;
    for (auto& c : g_cands) {
        float sx, sy;
        if (projectWith(c, head, cam, rot, fov, sx, sy) && std::fabs(sx - 0.5f) < 0.30f && sy > 0.15f && sy < 0.85f) ++c.score;
    }
    static uint64_t lastLog = 0;
    if (now - lastLog > 5000) {
        lastLog = now;
        logf("tags: cam rot %.2f %.2f %.2f fov %.1f, cam %.1f %.1f %.1f, head %.1f %.1f %.1f", rot.x, rot.y, rot.z, fov,
             cam.x, cam.y, cam.z, head.x, head.y, head.z);
    }
    if (g_calFrames < 300) return;
    int best = 0;
    for (int i = 1; i < static_cast<int>(g_cands.size()); ++i)
        if (g_cands[i].score > g_cands[best].score) best = i;
    const ProjCand& b = g_cands[best];
    if (b.score < g_calFrames / 2) {
        logf("tags: no reading keeps our head in the middle (best %d of %d frames); trying again", b.score, g_calFrames);
        for (auto& c : g_cands) c.score = 0;
        g_calFrames = 0;
        return;
    }
    g_proj = best;
    g_calDone = true;
    logf("tags: calibrated: yaw = rot.%c%s, pitch = rot.%c, %s (%d of %d frames)", "xyz"[b.yawI], b.yawSign < 0 ? " (negated)" : "",
         "xyz"[b.pitchI], b.rad ? "radians" : "degrees", b.score, g_calFrames);
}

bool worldToScreen(Vector3 w, float& sx, float& sy) {
    Vector3 cam, rot;
    float fov;
    camNow(cam, rot, fov);
    static const ProjCand found{2, 0, true, 1.f};  // what calibration found in Larp 1: yaw rot.z, pitch rot.x, radians
    return projectWith(g_proj >= 0 ? g_cands[g_proj] : found, w, cam, rot, fov, sx, sy);
}

// The camera as the scripts see it (scripts::Env::camera): where it is, its yaw and pitch in radians read
// the way the name tags read them, its field of view in degrees and the window's shape.
void camForScripts(float pos[3], float& yaw, float& pitch, float& fov, float& aspect) {
    Vector3 cam, rot;
    camNow(cam, rot, fov);
    static const ProjCand found{2, 0, true, 1.f};
    const ProjCand& c = g_proj >= 0 ? g_cands[g_proj] : found;
    const float k = c.rad ? 1.0f : 0.01745329252f;
    yaw = comp(rot, c.yawI) * k * c.yawSign;
    pitch = comp(rot, c.pitchI) * k;
    pos[0] = cam.x, pos[1] = cam.y, pos[2] = cam.z;
    aspect = ui::g_h > 0 ? static_cast<float>(ui::g_w) / static_cast<float>(ui::g_h) : 16.f / 9.f;
}

// ---- debug panel (debug_key, F11) --------------------------------------------------------------------------
bool g_debugShown = true;

void line(float& y, const char* text, uint32_t rgba = 0xFFFFFFE6u) {
    drawText(text, 0.012f, y, 0.017f, rgba, 0);
    y += 0.021f;
}

void drawDebug(Ped me, uint64_t now) {
    if (GetAsyncKeyState(g_cfg.debugKey) & 1) g_debugShown = !g_debugShown;
    if (!g_cfg.debug || !g_debugShown) return;
    int rows = 10 + static_cast<int>(g_remotes.size()) * 2;
    drawRect(0.005f, 0.04f, 0.50f, 0.021f * rows + 0.01f, 0x000000A8u);
    float y = 0.045f;
    char b[320];
    snprintf(b, sizeof b, "VI:MP debug  | %s #%d on %s | ping %d ms | clock %s | move: %s", g_cfg.name.c_str(), g_myId,
             g_cfg.server.c_str(), g_clock.rttMs, g_clock.have ? "ok" : "not synced", follow::name(g_cfg.move));
    line(y, b, 0x80FFFFFFu);
    snprintf(b, sizeof b, "reliable lane: %zu unacked, %u received | last data from the server %llu ms ago",
             g_relSend.pending.size(), g_relRecv.next - 1,
             g_lastFromServer ? (unsigned long long)(now - g_lastFromServer) : 0ull);
    line(y, b, g_relSend.pending.size() > 20 ? 0xFF8080FFu : 0xFFFFFFE6u);
    snprintf(b, sizeof b, "me: %s | weapon 0x%llX%s | health %d | my cars %zu", flagText(g_lastLocalFlags).c_str(),
             (unsigned long long)(g_sentWeapon & ~(1ull << 63)), (g_sentWeapon >> 63) ? " aiming" : "",
             g_sentHealth == INT32_MIN ? -1 : static_cast<int16_t>(g_sentHealth & 0xFFFF), g_myVehicles.size());
    line(y, b);
    snprintf(b, sizeof b, "etiquetas: %s", g_calDone ? "calibradas" : ("calibrando " + std::to_string(g_calFrames) + "/300 (camina en 3a persona)").c_str());
    line(y, b);
    snprintf(b, sizeof b, "jumps:%s", jumpSummary().c_str());
    line(y, b);
    {
        std::string who;
        for (auto& [id, range] : g_voice.speakers())
            if (g_voice.talking(id, now)) {
                auto f = g_remotes.find(id);
                who += " " + (f != g_remotes.end() ? f->second.name : "#" + std::to_string(id));
            }
        const voice::Scripted& sc = voice::scripted();
        snprintf(b, sizeof b, "voice: %s | mic %.3f | sent %u, played %u, made up %u | %s | talking:%s",
                 !g_voiceOn ? "off" : (g_voice.selfTalking(now) ? "TALKING" : "quiet"), g_voice.micLevel.load(),
                 g_voice.framesSent.load(), g_voice.framesPlayed.load(), g_voice.framesLost.load(),
                 sc.active && sc.hasTarget ? "script route" : "proximity", who.empty() ? " -" : who.c_str());
        line(y, b, g_voice.selfTalking(now) ? 0x80FF80FFu : 0xFFFFFFE6u);
    }
    line(y, g_mirrorLine.c_str(), 0xA0FFA0FFu);
    for (auto& [id, rm] : g_remotes) {
        Pose p;
        bool have = poseAt(rm, renderTime(rm, now), p);
        int32_t age = rm.samples.empty() ? -1 : tdiff(rm.localClock ? static_cast<uint32_t>(now) : g_clock.serverNow(now), rm.samples.back().first);
        snprintf(b, sizeof b, "%u %s %s | %s | modelo 0x%llX | poses %zu (ultima hace %d ms) | error %.2f m", id,
                 rm.kind == ENTITY_VEHICLE ? "car" : "player", rm.name.c_str(), rm.state.c_str(),
                 (unsigned long long)rm.model, rm.samples.size(), age, rm.lastErr);
        line(y, b, rm.spawned ? 0xFFFFFFE6u : 0xFF8080FFu);
        snprintf(b, sizeof b, "     %s | vehicle %u seat %d | weapon 0x%llX | health %s | events %d queued, %d played",
                 have ? flagText(p.flags).c_str() : "-", rm.vehNet, rm.seat, (unsigned long long)rm.weapon,
                 rm.haveHealth ? std::to_string(rm.health).c_str() : "-", static_cast<int>(rm.events.size()), rm.eventsPlayed);
        line(y, b, 0xC0C0C0FFu);
        // In the world: where the pose says it should be (yellow +), and the ped's tag (white).
        float sx, sy;
        if (have && worldToScreen(vec(p.pos[0], p.pos[1], p.pos[2] + 0.2f), sx, sy)) drawText("+", sx, sy, 0.03f, 0xFFFF40FFu, 1);
    }
    // A tag over us: if it is not over our head, the projection is wrong.
    Vector3 head = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    head.z += g_cfg.tagHeight;
    float sx, sy;
    if (worldToScreen(head, sx, sy)) drawText("YO", sx, sy, 0.022f, 0x40FFFFFFu, 1);
}

// Forward helpers used by the Leonida Deck F2 mod menu (settings.h).
namespace csync { bool pvpOn(); uint8_t pvpRule(); const char* ruleName(uint8_t r); bool serverReady(); }
namespace crowd { int level(int what); void askLevel(int what, int percent); }
namespace clothes { extern bool g_people, g_cars, g_colours; }
void menuSpawnCar();
void menuRideAlong();
namespace music { std::string command(phone::Command cmd); }
void menuChatCmd(const std::string& cmd);
std::string menuNearestFriend();
int menuOnlinePlayers();

#include "ui.h"
#include "settings.h"
#include "voice_ui.h"

// /car [1-4 | 0x<model key>]: a car in front of us, with us at the wheel (car_command=0 turns it off). With
// players_only there is no traffic, so this is how a player gets one. Made in tick() (spawnVehicle waits frames).
// The four are models seen in the game's own vehicle pool (2026-12-10); the first one made in 263 ms in game.
const uint64_t kCarModels[] = {0xAB8A9425D879B1C4ull, 0xC90B5928E300DA7Full, 0x6CA96923A869BA29ull, 0xC6046E50D9AAB079ull};
uint64_t g_carAsk = 0;

// "/car", "/car 2", "/car 0x..." and the same without the slash (a keyboard whose / the chat missed).
bool carCommand(const std::string& line) {
    size_t at = line.rfind("/car", 0) == 0 ? 4 : line.rfind("car", 0) == 0 ? 3 : 0;
    if (!g_cfg.carCommand || !at || (line.size() > at && line[at] != ' ')) return false;
    std::string arg = line.size() > at + 1 ? line.substr(at + 1) : "";
    while (!arg.empty() && arg[0] == ' ') arg.erase(0, 1);
    uint64_t model = kCarModels[0];
    if (arg.rfind("0x", 0) == 0 || arg.rfind("0X", 0) == 0) model = std::strtoull(arg.c_str(), nullptr, 16);
    else if (!arg.empty()) {
        int n = std::atoi(arg.c_str());
        if (n >= 1 && n <= static_cast<int>(sizeof kCarModels / sizeof kCarModels[0])) model = kCarModels[n - 1];
    }
    g_carAsk = model;
    return true;
}

void carStep(Ped me) {
    if (!g_carAsk) return;
    uint64_t model = g_carAsk;
    g_carAsk = 0;
    if (!vh::invoke<BOOL>(0xD21824F5CAB09D98ull, model)) {  // IS_MODEL_A_VEHICLE
        ui::notice("/car", "that is no vehicle model", kit::kDanger);
        return;
    }
    if (PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) {
        ui::notice("/car", "get out of this one first", kit::kDanger);
        return;
    }
    Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    float h = ENTITY::GET_ENTITY_HEADING(me);  // radians in this build
    Vector3 pos = vec(at.x - std::sin(h) * 4.0f, at.y + std::cos(h) * 4.0f, at.z);
    Vehicle v;
    uint64_t t0 = nowMs();
    BOOL ok = spawnVehicle(model, pos, h, &v);
    if (!ok || !v.valid()) {
        logf("car command: spawnVehicle 0x%016llX refused", (unsigned long long)model);
        ui::notice("/car", "the game would not make it", kit::kDanger);
        return;
    }
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(v, TRUE, TRUE);
    vh::invoke<void>(0x61E3F9C208A4F29Dull, me, v, -1);  // SET_PED_INTO_VEHICLE, driver
    logf("car command: 0x%016llX made in %llu ms, we drive it", (unsigned long long)model, (unsigned long long)(nowMs() - t0));
}

// "/ride" (or "ride"): into a free passenger seat of the nearest car of another player's, within 12 m (VI's way of
// getting in beside a driver is not known; the car test, 2026-12-11).
bool g_rideAsk = false;
void menuSpawnCar() { g_carAsk = kCarModels[0]; }
void menuRideAlong() { g_rideAsk = true; }
void menuChatCmd(const std::string& cmd) { ui::sendChat(cmd); }

void setupActionMenuEnv() {
    actionmenu::env().sendBlob = [](uint8_t kind, const std::vector<uint8_t>& body) { sendBlob(kind, body); };
    actionmenu::env().sendChat = [](const std::string& line) { ui::sendChat(line); };
    actionmenu::env().log = [](const std::string& line) { logf("%s", line.c_str()); };
    actionmenu::env().myId = g_myId;
}
std::string menuNearestFriend() {
    for (auto& [id, rm] : g_remotes)
        if (id != kMirrorId && !rm.crowd && rm.kind == ENTITY_PLAYER && !rm.left && !rm.name.empty()) return rm.name;
    return "";
}
int menuOnlinePlayers() {
    int n = g_myId >= 0 ? 1 : 0;
    for (auto& [id, rm] : g_remotes)
        if (id != kMirrorId && !rm.crowd && rm.kind == ENTITY_PLAYER && !rm.left) ++n;
    return n;
}
bool rideCommand(const std::string& line) {
    if (line != "/ride" && line != "ride") return false;
    g_rideAsk = true;
    return true;
}
void rideStep(Ped me) {
    if (!g_rideAsk) return;
    g_rideAsk = false;
    if (PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) {
        ui::notice("/ride", "get out of this one first", kit::kDanger);
        return;
    }
    Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    Vehicle best{};
    float bestD = 12.0f;
    for (auto& [net, rm] : g_remotes) {
        if (rm.kind != ENTITY_VEHICLE || rm.crowd || !rm.spawned || net >= 0xFF00) continue;
        Vector3 c = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
        float d = std::sqrt((c.x - at.x) * (c.x - at.x) + (c.y - at.y) * (c.y - at.y) + (c.z - at.z) * (c.z - at.z));
        if (d < bestD) { bestD = d; best = rm.ped; }
    }
    if (!best.valid()) {
        ui::notice("/ride", "no car of another player's within 12 m", kit::kDanger);
        return;
    }
    for (int seat = 0; seat < 4; ++seat) {
        if (pedInSeat(best, seat).valid()) continue;
        vh::invoke<void>(0x61E3F9C208A4F29Dull, me, best, seat);  // SET_PED_INTO_VEHICLE
        logf("ride: into seat %d of a car %.1f m away", seat, bestD);
        ui::notice("/ride", "in beside the driver", kit::kIce);
        return;
    }
    ui::notice("/ride", "no free seat in that car", kit::kDanger);
}

namespace csync { bool g_revivePrompt = false; }
#include "heist.h"
#include "prompts.h"
#include "interiors_game.h"
#include "props.h"

// No jacking a friend: getting into the driver's seat of a car another player drives (the game would pull them out,
// "if he's on my team I don't want to rob him", 2026-12-11) turns into getting in beside them. Every player is a
// friend for now. no_jack=0: off.
uint64_t g_noJackAt = 0;
void onNoJackKey(DWORD key, WORD, BYTE, BOOL, BOOL, BOOL wasDown, BOOL isUp) {
    if (key == VK_GAMEPAD_Y) {
        prompts::g_enterPadHeld = !isUp;
        if (!isUp && !wasDown) {
            prompts::g_enterPressed = true;
            prompts::g_enterWasPad = true;
        }
    } else if (key == 'F') {
        if (isUp) {
            prompts::g_enterKeyHeld = false;
        } else if (!ui::g_typing && !ui::g_menuOpen) {
            prompts::g_enterKeyHeld = true;
            if (!wasDown) {
                prompts::g_enterPressed = true;
                prompts::g_enterWasPad = false;
            }
        }
    }
}
bool findFriendCarToEnter(Ped me, float maxDist, Vehicle& outVeh, const Remote*& outDriver, float& outDist) {
    Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    Vehicle bestVeh{};
    const Remote* bestWho = nullptr;
    float bestDist = maxDist;
    for (auto& [net, car] : g_remotes) {
        if (car.kind != ENTITY_VEHICLE || !car.spawned || net >= 0xFF00) continue;
        Entity driver = pedInSeat(car.ped, -1);
        const Remote* who = nullptr;
        for (auto& [pn, rm] : g_remotes) {
            if (rm.kind != ENTITY_PLAYER || !rm.spawned) continue;
            if ((driver.valid() && rm.ped == driver) || (rm.vehNet == net && rm.seat < 0)) {
                who = &rm;
                break;
            }
        }
        if (!who) continue;
        Vector3 c = ENTITY::GET_ENTITY_COORDS(car.ped, FALSE);
        float d = std::sqrt((c.x - at.x) * (c.x - at.x) + (c.y - at.y) * (c.y - at.y) + (c.z - at.z) * (c.z - at.z));
        if (d < bestDist) { bestDist = d; bestVeh = car.ped; bestWho = who; }
    }
    for (auto& [local, mv] : g_myVehicles) {  // a car of ours someone else is at the wheel of (chauffeur.h)
        if (!mv.net || !mv.veh.valid() || !ENTITY::DOES_ENTITY_EXIST(mv.veh)) continue;
        for (auto& [pn, rm] : g_remotes) {
            if (rm.kind != ENTITY_PLAYER || !rm.spawned || rm.left || rm.vehNet != mv.net || rm.seat >= 0) continue;
            Vector3 c = ENTITY::GET_ENTITY_COORDS(mv.veh, FALSE);
            float d = std::sqrt((c.x - at.x) * (c.x - at.x) + (c.y - at.y) * (c.y - at.y) + (c.z - at.z) * (c.z - at.z));
            if (d < bestDist) { bestDist = d; bestVeh = mv.veh; bestWho = &rm; }
        }
    }
    if (!bestWho) return false;
    for (auto& [local, mv] : g_myVehicles) {
        if (!mv.veh.valid() || mv.veh == bestVeh || !ENTITY::DOES_ENTITY_EXIST(mv.veh)) continue;
        Vector3 c = ENTITY::GET_ENTITY_COORDS(mv.veh, FALSE);
        float d = std::sqrt((c.x - at.x) * (c.x - at.x) + (c.y - at.y) * (c.y - at.y) + (c.z - at.z) * (c.z - at.z));
        if (d < bestDist - 0.25f) return false;
    }
    for (auto& [net, car] : g_remotes) {
        if (car.kind != ENTITY_VEHICLE || !car.spawned || net >= 0xFF00 || car.ped == bestVeh) continue;
        Vector3 c = ENTITY::GET_ENTITY_COORDS(car.ped, FALSE);
        float d = std::sqrt((c.x - at.x) * (c.x - at.x) + (c.y - at.y) * (c.y - at.y) + (c.z - at.z) * (c.z - at.z));
        if (d < bestDist - 0.25f) return false;
    }
    outVeh = bestVeh;
    outDriver = bestWho;
    outDist = bestDist;
    return true;
}
bool guardedEnterSeat(Ped me, Vehicle v, int seat, float speed = 1.0f) {
    __try {
        // flag 0: normal walk/open-door/enter animation without auto-resuming if cancelled.
        TASK::TASK_ENTER_VEHICLE(me, v, 10000, seat, speed, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
int g_noJackDiag = 0;
void noJackStep(Ped me, uint64_t now) {
    if (!g_cfg.noJack) return;
    if (g_cfg.noJack == 3) {
        // Intercept Triangle / F before the game sees it when on foot near a teammate's car, and seat us in a free
        // passenger seat (same proven path as /ride). Keep Triangle blocked until released (+ 300 ms) so the game
        // does not read the same press as "exit car". Also guard against far-away enters, in-car slides, and seat -1.
        static bool keyReg = false;
        if (!keyReg) { keyboardHandlerRegister(onNoJackKey); keyReg = true; }
        static bool wasInAny = false, armed = false, blockUntilRelease = false;
        static uint64_t leftCarAt = 0, blockUntilMs = 0, ourEnterUntil = 0;
        static Vehicle ourEnterCar{};
        static int ourEnterSeat = -2;
        static int armLogN = 0, stateLast = 200, stateLogN = 0;
        bool inAny = PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE);
        if (wasInAny && !inAny) leftCarAt = now;
        wasInAny = inAny;

        bool pressed = prompts::g_enterPressed;
        bool wasPad = prompts::g_enterWasPad;
        prompts::g_enterPressed = false;
        bool enterHeld = prompts::g_enterPadHeld || prompts::g_enterKeyHeld;

        if (blockUntilRelease) {
            blockGameInput(VH_BLOCK_PAD_ENTER);
            if (!enterHeld) {
                blockUntilRelease = false;
                blockUntilMs = now + 300;
            }
        } else if (now < blockUntilMs) {
            blockGameInput(VH_BLOCK_PAD_ENTER);
        }

        bool entering = PED::IS_PED_GETTING_INTO_A_VEHICLE(me) || PED::IS_PED_JACKING(me);
        int st = !entering ? 200 : PED::IS_PED_JACKING(me) ? 100 + PED::GET_SEAT_PED_IS_TRYING_TO_ENTER(me)
                                                           : PED::GET_SEAT_PED_IS_TRYING_TO_ENTER(me);
        if (st != stateLast && stateLogN < 40) {
            ++stateLogN;
            if (st == 200) logf("no jack: not getting in");
            else logf("no jack: getting in at seat %d%s", st >= 50 ? st - 100 : st, st >= 50 ? ", jacking" : "");
        }
        // A get-in that ends without us in the car (Jordan, 2026-12-14: F/Triangle took several presses, or none
        // worked): what the car was and what else happened just then, so the next run says what stops it.
        {
            static Vehicle tryCar{};
            static uint64_t trySince = 0;
            static int stopLogN = 0;
            if (st != 200 && !inAny) {
                Vehicle u = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);  // GET_VEHICLE_PED_IS_USING
                if (u.valid()) tryCar = u;
                if (!trySince) trySince = now;
            } else if (st == 200 && trySince) {
                if (!inAny && stopLogN < 60) {
                    ++stopLogN;
                    bool exists = tryCar.valid() && ENTITY::DOES_ENTITY_EXIST(tryCar);
                    const char* what = "a street car";
                    for (auto& [net, rm] : g_remotes)
                        if (rm.kind == ENTITY_VEHICLE && rm.ped == tryCar) what = rm.crowd ? "a crowd copy" : "a player's car copy";
                    for (auto& [l, mv] : g_myVehicles)
                        if (mv.veh == tryCar) what = "our own car";
                    Vector3 c = exists ? ENTITY::GET_ENTITY_COORDS(tryCar, FALSE) : Vector3{};
                    Vector3 m = ENTITY::GET_ENTITY_COORDS(me, FALSE);
                    logf("car entry: stopped after %llu ms without getting in (%s): %s, exists %d, mission %d, lock %d, "
                         "driver %d, %.1f m | ragdoll %d, health %d, menu %d, chat %d",
                         (unsigned long long)(now - trySince), prompts::g_enterWasPad ? "pad" : "key", what, exists ? 1 : 0,
                         exists ? (int)ENTITY::IS_ENTITY_A_MISSION_ENTITY(tryCar) : -1,
                         exists ? VEHICLE::GET_VEHICLE_DOOR_LOCK_STATUS(tryCar) : -1,
                         exists && pedInSeat(tryCar, -1).valid() ? 1 : 0,
                         exists ? std::sqrt((c.x - m.x) * (c.x - m.x) + (c.y - m.y) * (c.y - m.y)) : -1.0f,
                         (int)PED::IS_PED_RAGDOLL(me), ENTITY::GET_ENTITY_HEALTH(me), (int)ui::g_menuOpen, (int)ui::g_typing);
                }
                trySince = 0;
                tryCar = Vehicle{};
            }
        }

        if (!inAny) {
            Vehicle car{};
            const Remote* who = nullptr;
            float dist = 0;
            bool nearFriend = findFriendCarToEnter(me, 6.0f, car, who, dist);
            if (nearFriend != armed) {
                armed = nearFriend;
                if (armLogN < 30) {
                    ++armLogN;
                    if (armed) logf("no jack: enter blocked near %s's car (%.1f m)", who->name.c_str(), dist);
                    else logf("no jack: enter unblocked");
                }
            }
            if (nearFriend) {
                blockGameInput(VH_BLOCK_PAD_ENTER);
                if (pressed && now - leftCarAt > 800 && now - g_noJackAt > 800) {
                    g_noJackAt = now;
                    blockUntilRelease = true;
                    int seat = -2;
                    for (int s = 0; s < 4 && seat == -2; ++s)
                        if (!pedInSeat(car, s).valid()) seat = s;
                    if (entering) TASK::CLEAR_PED_TASKS_IMMEDIATELY(me, FALSE, FALSE);
                    if (seat == -2) {
                        logf("no jack: %s near %s's car (%.1f m): no free passenger seat",
                             wasPad ? "Triangle" : "F", who->name.c_str(), dist);
                        ui::notice("car", who->name + " drives it: no free seat", kit::kDanger);
                    } else {
                        guardedFriendDriver(car, who->ped, me);
                        if (guardedEnterSeat(me, car, seat, 1.0f)) {
                            ourEnterUntil = now + 5000;
                            ourEnterCar = car;
                            ourEnterSeat = seat;
                            logf("no jack: %s near %s's car (%.1f m): entering seat %d (animated)",
                                 wasPad ? "Triangle" : "F", who->name.c_str(), dist, seat);
                        } else {
                            vh::invoke<void>(0x61E3F9C208A4F29Dull, me, car, seat);  // SET_PED_INTO_VEHICLE
                            logf("no jack: %s near %s's car (%.1f m): seated in seat %d (fallback)",
                                 wasPad ? "Triangle" : "F", who->name.c_str(), dist, seat);
                        }
                        ui::notice("car", "beside " + who->name, kit::kIce);
                    }
                    return;
                }
            }
            // If our animated TASK_ENTER_VEHICLE ever starts jacking the driver, cancel immediately and seat directly.
            if (now < ourEnterUntil && PED::IS_PED_JACKING(me) && ourEnterCar.valid() && ourEnterSeat >= 0) {
                ourEnterUntil = 0;
                TASK::CLEAR_PED_TASKS_IMMEDIATELY(me, FALSE, FALSE);
                vh::invoke<void>(0x61E3F9C208A4F29Dull, me, ourEnterCar, ourEnterSeat);  // SET_PED_INTO_VEHICLE
                logf("no jack: animated enter tried to jack: seated directly in seat %d", ourEnterSeat);
                return;
            }
            if (now >= ourEnterUntil && entering && (st < 0 || st >= 50) && now - g_noJackAt > 1000 &&
                findFriendCarToEnter(me, 9.0f, car, who, dist)) {
                g_noJackAt = now;
                int seat = -2;
                for (int s = 0; s < 4 && seat == -2; ++s)
                    if (!pedInSeat(car, s).valid()) seat = s;
                TASK::CLEAR_PED_TASKS_IMMEDIATELY(me, FALSE, FALSE);
                if (seat >= 0) {
                    guardedFriendDriver(car, who->ped, me);
                    vh::invoke<void>(0x61E3F9C208A4F29Dull, me, car, seat);  // SET_PED_INTO_VEHICLE
                    logf("no jack: stopped far enter into %s's driver seat (%.1f m): seated in seat %d",
                         who->name.c_str(), dist, seat);
                    ui::notice("car", "beside " + who->name, kit::kIce);
                } else {
                    logf("no jack: stopped far enter into %s's car (%.1f m): no free seat", who->name.c_str(), dist);
                    ui::notice("car", who->name + " drives it: no free seat", kit::kDanger);
                }
            }
            return;
        }
        ourEnterUntil = 0;

        if (armed) {
            armed = false;
            if (armLogN < 30) { ++armLogN; logf("no jack: enter unblocked (in vehicle)"); }
        }
        Vehicle v = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);  // GET_VEHICLE_PED_IS_USING
        if (!v.valid()) return;
        uint16_t carNet = 0;
        for (auto& [net, rm] : g_remotes)
            if (rm.kind == ENTITY_VEHICLE && rm.spawned && rm.ped == v) { carNet = net; break; }
        for (auto& [local, mv] : g_myVehicles)
            if (mv.veh == v) carNet = mv.net;
        if (!carNet) return;
        const Remote* who = nullptr;
        Entity drv = pedInSeat(v, -1);
        for (auto& [net, rm] : g_remotes) {
            if (rm.kind != ENTITY_PLAYER || !rm.spawned) continue;
            if ((drv.valid() && rm.ped == drv) || (rm.vehNet == carNet && rm.seat < 0)) { who = &rm; break; }
        }
        if (!who) return;
        if (entering && (st < 0 || st >= 50)) {
            int mine = -2;
            for (int k = 0; k < 4; ++k)
                if (pedInSeat(v, k) == me) { mine = k; break; }
            if (mine >= 0) {
                static int slideLogN = 0;
                TASK::CLEAR_PED_TASKS_IMMEDIATELY(me, FALSE, FALSE);
                vh::invoke<void>(0x61E3F9C208A4F29Dull, me, v, mine);  // SET_PED_INTO_VEHICLE
                if (slideLogN < 15) {
                    ++slideLogN;
                    logf("no jack: stopped slide to %s's driver seat (st %d): kept in seat %d", who->name.c_str(), st, mine);
                }
                return;
            }
        }
        if (pedInSeat(v, -1) == me) {
            for (int s = 0; s < 4; ++s) {
                Entity in = pedInSeat(v, s);
                if (in.valid() && in != who->ped) continue;
                vh::invoke<void>(0x61E3F9C208A4F29Dull, me, v, s);  // SET_PED_INTO_VEHICLE
                if (who->spawned) vh::invoke<void>(0x61E3F9C208A4F29Dull, who->ped, v, -1);
                logf("no jack: moved from %s's driver seat to seat %d", who->name.c_str(), s);
                ui::notice("car", "beside " + who->name, kit::kIce);
                return;
            }
        }
        return;
    }
    if (g_cfg.noJack == 2) {
        // Ourselves (GTA V numbers): 342 NotAllowedToJackAnyPlayers, 184 PreventAutoShuffleToDriversSeat, 159
        // PlayerPreferFrontSeatMP. Every 2 s (a respawn makes a new ped). The game picks the seat; we move no one.
        static uint64_t at = 0;
        static int told = 0;
        if (now - at > 2000) {
            at = now;
            for (int f : {342, 184, 159}) {
                PED::SET_PED_CONFIG_FLAG(me, f, TRUE);
                if (told < 3) {
                    ++told;
                    logf("no jack flags: our flag %d set, reads %d", f, PED::GET_PED_CONFIG_FLAG(me, f) ? 1 : 0);
                }
            }
        }
        // What the game does when we press enter, for the log: the first 40 changes.
        static int last = 200, n = 0;  // 200 not getting in; 100 + seat jacking
        bool entering = PED::IS_PED_GETTING_INTO_A_VEHICLE(me) || PED::IS_PED_JACKING(me);
        int st = !entering ? 200 : PED::IS_PED_JACKING(me) ? 100 + PED::GET_SEAT_PED_IS_TRYING_TO_ENTER(me)
                                                           : PED::GET_SEAT_PED_IS_TRYING_TO_ENTER(me);
        if (st != last && n < 40) {
            ++n;
            if (st == 200) logf("no jack flags: not getting in");
            else logf("no jack flags: getting in at seat %d%s", st >= 50 ? st - 100 : st, st >= 50 ? ", jacking" : "");
        }
        last = st;
        // The slide across: the game seats us beside the friend driving, then starts a second "get in at seat -1"
        // from inside the car, which slides us over and pushes them out (11:36:58 passenger, 11:36:59 driver). That
        // second step is stopped and we are put back in the seat we sat in.
        if (st == -1 || st == 99) {
            if (PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) {
                Vehicle v = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);  // GET_VEHICLE_PED_IS_USING
                Entity drv = v.valid() ? pedInSeat(v, -1) : Entity{};
                bool friendDrives = false;
                for (auto& [pn, pr] : g_remotes)
                    if (pr.kind == ENTITY_PLAYER && pr.spawned && drv.valid() && pr.ped == drv) friendDrives = true;
                int mine = -2;
                for (int k = 0; k < 4 && v.valid(); ++k)
                    if (pedInSeat(v, k) == me) mine = k;
                if (friendDrives && mine >= 0) {
                    TASK::CLEAR_PED_TASKS_IMMEDIATELY(me, FALSE, FALSE);
                    vh::invoke<void>(0x61E3F9C208A4F29Dull, me, v, mine);  // SET_PED_INTO_VEHICLE
                    logf("no jack: the slide to the driver's seat stopped: kept in seat %d", mine);
                }
            }
        }
        return;
    }
    // Already in: in the driver's seat of a car a friend drives (their node says seat -1), moved beside them at once
    // and the seat theirs again (the entering checks below missed the first jack, 2026-12-11 10:46; and the copy
    // put back in its seat fought ours: "glitchy").
    if (PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) {
        Vehicle v = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);
        if (!v.valid() || pedInSeat(v, -1) != me) return;
        uint16_t carNet = 0;
        for (auto& [net, rm] : g_remotes)
            if (rm.kind == ENTITY_VEHICLE && rm.spawned && rm.ped == v) carNet = net;
        if (!carNet) return;
        const Remote* who = nullptr;
        for (auto& [net, rm] : g_remotes)
            if (rm.kind == ENTITY_PLAYER && rm.vehNet == carNet && rm.seat < 0) who = &rm;
        if (!who) return;
        for (int s = 0; s < 4; ++s) {
            Entity in = pedInSeat(v, s);
            if (in.valid() && in != who->ped) continue;
            vh::invoke<void>(0x61E3F9C208A4F29Dull, me, v, s);  // SET_PED_INTO_VEHICLE
            if (who->spawned) vh::invoke<void>(0x61E3F9C208A4F29Dull, who->ped, v, -1);
            logf("no jack: we sat in %s's seat: moved to seat %d, the seat theirs again", who->name.c_str(), s);
            ui::notice("car", "beside " + who->name, kit::kIce);
            return;
        }
        return;
    }
    // Entering: what the game says while we get in next to a friend's car (the first lines only, to learn it).
    if (g_noJackDiag < 30) {
        bool g = PED::IS_PED_GETTING_INTO_A_VEHICLE(me), j = PED::IS_PED_JACKING(me);
        Vehicle u = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);
        if (g || j || u.valid()) {
            ++g_noJackDiag;
            logf("no jack diag: getting in %d, jacking %d, seat %d, vehicle %s", (int)g, (int)j, PED::GET_SEAT_PED_IS_TRYING_TO_ENTER(me),
                 u.valid() ? "known" : "none");
        }
    }
    if (now - g_noJackAt < 1500) return;
    bool locked = PED::IS_PED_TRYING_TO_ENTER_A_LOCKED_VEHICLE(me);
    bool entering = PED::IS_PED_GETTING_INTO_A_VEHICLE(me) || PED::IS_PED_JACKING(me);
    if (!locked && (!entering || PED::GET_SEAT_PED_IS_TRYING_TO_ENTER(me) != -1)) return;
    // Which car: GET_VEHICLE_PED_IS_USING says none while getting in (no jack diag, 10:56), so the nearest car within
    // 6 m that a friend drives.
    Vehicle v{};
    const Remote* who = nullptr;
    Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    float best = 6.0f;
    for (auto& [net, car] : g_remotes) {
        if (car.kind != ENTITY_VEHICLE || !car.spawned) continue;
        Entity driver = pedInSeat(car.ped, -1);
        if (!driver.valid()) continue;
        const Remote* d = nullptr;
        for (auto& [pn, rm] : g_remotes)
            if (rm.kind == ENTITY_PLAYER && rm.spawned && rm.ped == driver) d = &rm;
        if (!d) continue;
        Vector3 c = ENTITY::GET_ENTITY_COORDS(car.ped, FALSE);
        float dist = std::sqrt((c.x - at.x) * (c.x - at.x) + (c.y - at.y) * (c.y - at.y) + (c.z - at.z) * (c.z - at.z));
        if (dist < best) { best = dist; v = car.ped; who = d; }
    }
    if (!who) return;
    g_noJackAt = now;
    int seat = -2;
    for (int s = 0; s < 4 && seat == -2; ++s)
        if (!pedInSeat(v, s).valid()) seat = s;
    TASK::CLEAR_PED_TASKS_IMMEDIATELY(me, FALSE, FALSE);
    if (seat == -2) {
        ui::notice("car", who->name + " drives it: no free seat", kit::kDanger);
        logf("no jack: %s drives it, no free seat: stopped", who->name.c_str());
        return;
    }
    // Put in, not TASK_ENTER_VEHICLE: told seat 0 it pulled her out anyway and, with its resume flag, again every 3 s
    // ("it kept respawning him in the car", 11:11): its seat numbers are not SET_PED_INTO_VEHICLE's (0 = beside the
    // driver there: /ride works).
    vh::invoke<void>(0x61E3F9C208A4F29Dull, me, v, seat);  // SET_PED_INTO_VEHICLE
    logf("no jack: %s drives it: put in at seat %d instead", who->name.c_str(), seat);
    ui::notice("car", "beside " + who->name, kit::kIce);
}

// ---- ents: what this game makes of the others' entities ---------------------------------------------------
// "ents" (or "/ents") in the chat: one line per remote player and car in the chat and the log, and marks in the
// world over each (its id, kind and state, where its pose says it is, drawn even when the game draws nothing
// there); "ents" again hides the marks. The F11 panel (debug=1) shows the same state per row.
bool g_entsShown = false;
uint64_t g_entsAsk = 0;

bool entsCommand(const std::string& line) {
    if (line != "ents" && line != "/ents") return false;
    g_entsAsk = 1;
    return true;
}

std::string entityLine(uint16_t id, Remote& rm, const Vector3& mine, uint64_t now) {
    Pose p;
    bool have = poseAt(rm, renderTime(rm, now), p);
    char b[256];
    float dist = -1, agl = -100;
    if (have) dist = std::sqrt((p.pos[0] - mine.x) * (p.pos[0] - mine.x) + (p.pos[1] - mine.y) * (p.pos[1] - mine.y) +
                               (p.pos[2] - mine.z) * (p.pos[2] - mine.z));
    if (rm.spawned && ENTITY::DOES_ENTITY_EXIST(rm.ped)) agl = ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(rm.ped, FALSE);
    long long age = rm.lastData ? static_cast<long long>(now - rm.lastData) : -1;
    if (rm.kind == ENTITY_VEHICLE)
        snprintf(b, sizeof b, "#%u car of #%u, model %llX: %s | %.0f m | off %.1f m | %s | data %lld ms ago", id, rm.owner,
                 (unsigned long long)rm.model, rm.state.c_str(), dist, rm.lastErr,
                 agl > -50 ? (std::to_string(static_cast<int>(agl * 100)) + " cm above ground").c_str() : "-", age);
    else
        snprintf(b, sizeof b, "#%u %s: %s%s | %.0f m | off %.1f m | data %lld ms ago", id, rm.name.c_str(), rm.state.c_str(),
                 rm.vehNet ? (" | in car #" + std::to_string(rm.vehNet) + " seat " + std::to_string(rm.seat)).c_str() : "", dist,
                 rm.lastErr, age);
    return b;
}

std::string announceLine(Ped me) {
    if (!PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) return "me #" + std::to_string(g_myId) + ": on foot";
    Vehicle v = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);  // GET_VEHICLE_PED_IS_USING
    for (auto& [local, mv] : g_myVehicles)
        if (mv.veh == v) {
            char b[160];
            snprintf(b, sizeof b, "me #%d: in my car %s, model %llX", g_myId,
                     mv.net ? ("#" + std::to_string(mv.net) + " (announced)").c_str() : "(no id from the server yet)",
                     (unsigned long long)mv.model);
            return b;
        }
    return "me #" + std::to_string(g_myId) + ": in a car not announced (not ours yet)";
}

void entsStep(Ped me, uint64_t now) {
    if (!me.valid()) return;
    static uint64_t lastAudLog = 0;
    if (now - lastAudLog >= 2000 && PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) {
        Vehicle myV = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);
        if (myV.valid()) {
            lastAudLog = now;
            bool driving = pedInSeat(myV, -1) == me;
            logVehAudioDiag(driving ? "my-car" : "ride-car", myV);
        }
    }
    Vector3 mine = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    if (g_entsAsk) {
        g_entsAsk = 0;
        g_entsShown = !g_entsShown;
        std::vector<std::string> lines{announceLine(me)};
        for (auto& [id, rm] : g_remotes)
            if (id != kMirrorId) lines.push_back(entityLine(id, rm, mine, now));
        if (lines.size() == 1) lines.push_back("no remote players or cars");
        for (auto& l : lines) {
            logf("ents: %s", l.c_str());
            kit::chatLine("ents", l, kit::kSun);
        }
        kit::chatLine("ents", g_entsShown ? "marks over remote players and cars on (ents again: off)" : "marks off", kit::kSun);
    }
    if (!g_entsShown) return;
    for (auto& [id, rm] : g_remotes) {
        if (id == kMirrorId) continue;
        Pose p;
        if (!poseAt(rm, renderTime(rm, now), p)) continue;
        float sx, sy;
        bool car = rm.kind == ENTITY_VEHICLE;
        char b[96];
        snprintf(b, sizeof b, "%s #%u: %s", car ? "CAR" : rm.name.c_str(), id, rm.state.c_str());
        uint32_t col = rm.state == "made" ? 0x80FF80FFu : rm.state.rfind("hidden", 0) == 0 || rm.state.rfind("failed", 0) == 0 ? 0xFF8080FFu : 0xFFFF40FFu;
        if (worldToScreen(vec(p.pos[0], p.pos[1], p.pos[2] + (car ? 1.6f : 1.2f)), sx, sy)) drawText(b, sx, sy, 0.02f, col, 1);
        if (worldToScreen(vec(p.pos[0], p.pos[1], p.pos[2]), sx, sy)) drawText("+", sx, sy, 0.03f, col, 1);
    }
}

// ---- the log, once a second: us, each remote, the network; and pauses of our own thread ---------------------
// "me:" what we send (where, how fast, gait, car and seat); "ent N:" each remote player (cars: "car N:" in
// driveVehicle): off its pose, height above our ground, the speed it was sent at and the one we show, its gait,
// frames past its newest pose (the buffer ran dry), how old its newest data is; "net:" datagrams each way, the
// reliable lane, ping and clock. Quiet ones (still, near, nothing missing) every 10 s instead.
uint64_t g_diagLast = 0, g_meLast = 0;
float g_mePrev[3] = {};
uint32_t g_resentSeen = 0;

void diagFrame(Ped me, uint64_t now) {
    for (auto& [id, rm] : g_remotes) {
        if (id == kMirrorId || !rm.spawned || rm.samples.empty()) continue;
        ++rm.diagFrames;
        rm.diagErrSum += rm.lastErr;
        if (rm.lastErr > rm.diagErrMax) rm.diagErrMax = rm.lastErr;
        if (tdiff(renderTime(rm, now), rm.samples.back().first) > 0) ++rm.starved;
    }
    if (now - g_diagLast < 1000) return;
    float dt = g_diagLast ? (now - g_diagLast) / 1000.f : 1.f;
    g_diagLast = now;
    bool tenth = now - g_meLast >= 10000;
    if (me.valid()) {
        Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        float vx = (at.x - g_mePrev[0]) / dt, vy = (at.y - g_mePrev[1]) / dt, sp = std::sqrt(vx * vx + vy * vy);
        bool inCar = PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE);
        if (sp > 0.3f || inCar || tenth)
            logf("me: at %.1f %.1f %.1f, %.1f m/s, %s | %s", at.x, at.y, at.z, sp > 200 ? 0.f : sp, flagText(g_lastLocalFlags).c_str(),
                 announceLine(me).c_str());
        g_mePrev[0] = at.x, g_mePrev[1] = at.y, g_mePrev[2] = at.z;
    }
    for (auto& [id, rm] : g_remotes) {
        if (id == kMirrorId || rm.kind != ENTITY_PLAYER) continue;
        Pose p;
        bool have = poseAt(rm, renderTime(rm, now), p);
        float shown = -1, agl = -1;
        if (rm.spawned && ENTITY::DOES_ENTITY_EXIST(rm.ped)) {
            Vector3 c = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
            if (rm.diagLast) shown = std::sqrt((c.x - rm.diagPrev[0]) * (c.x - rm.diagPrev[0]) + (c.y - rm.diagPrev[1]) * (c.y - rm.diagPrev[1])) / dt;
            rm.diagPrev[0] = c.x, rm.diagPrev[1] = c.y, rm.diagPrev[2] = c.z;
            rm.diagLast = now;
            agl = ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(rm.ped, FALSE);
        }
        float sent = have ? std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1]) : 0;
        bool busy = sent > 0.3f || rm.diagErrMax > 0.5 || rm.starved || !rm.spawned || rm.vehNet;
        if (busy || tenth)
            logf("ent %u (%s): %s | off %.2f m (max %.2f), %.2f m above our ground | sent %.1f m/s %s, shown %.1f m/s | "
                 "%d of %d frames past its newest pose | newest data %lld ms old%s",
                 id, rm.name.c_str(), rm.state.c_str(), rm.diagFrames ? rm.diagErrSum / rm.diagFrames : 0.0, rm.diagErrMax, agl, sent,
                 have ? flagText(p.flags).c_str() : "-", shown > 200 ? 0.f : shown, rm.starved, rm.diagFrames,
                 rm.lastData ? (long long)(now - rm.lastData) : -1LL,
                 rm.vehNet ? (", in car #" + std::to_string(rm.vehNet) + " seat " + std::to_string(rm.seat)).c_str() : "");
        rm.diagFrames = rm.starved = 0;
        rm.diagErrSum = rm.diagErrMax = 0;
    }
    if (g_myId >= 0) {
        uint32_t resent = g_relSend.resent - g_resentSeen;
        g_resentSeen = g_relSend.resent;
        uint32_t sent = g_net.sent.exchange(0), got = g_net.got.exchange(0);
        uint64_t sentB = g_net.sentBytes.exchange(0), gotB = g_net.gotBytes.exchange(0);
        if (got || sent)
            logf("net: sent %u (%llu B), got %u (%llu B) | reliable: %zu waiting, %u sent again | ping %d ms | clock %s %lld ms",
                 sent, (unsigned long long)sentB, got, (unsigned long long)gotB,
                 g_relSend.pending.size(), resent, g_clock.rttMs, g_clock.have ? "offset" : "not synced",
                 (long long)g_clock.offset);
    }
    if (tenth) g_meLast = now;
}

// "mark <text>" in the chat: a line in the log with the time and where we are, for "the car floats" said at the
// moment it is seen.
std::string g_markAsk;
bool markCommand(const std::string& line) {
    if (line.rfind("mark", 0) != 0 && line.rfind("/mark", 0) != 0) return false;
    size_t at = line[0] == '/' ? 5 : 4;
    if (line.size() > at && line[at] != ' ') return false;
    g_markAsk = line.size() > at + 1 ? line.substr(at + 1) : "(no text)";
    return true;
}
void markStep(Ped me) {
    if (g_markAsk.empty()) return;
    Vector3 at = me.valid() ? ENTITY::GET_ENTITY_COORDS(me, FALSE) : vec(0, 0, 0);
    logf("MARK: %s | at %.1f %.1f %.1f | %zu remotes", g_markAsk.c_str(), at.x, at.y, at.z, g_remotes.size());
    kit::chatLine("mark", "noted in " + g_logName + ": " + g_markAsk, kit::kSun);
    g_markAsk.clear();
}

// /tp <name> (the server's chat command): the server knows where everyone is and says where to go (KIND_GOTO: f32 x, y,
// z, heading in radians, then the player's name). The game's own teleport, as autotest's (it waits for the place to load).
void goTo(const std::vector<uint8_t>& b) {
    if (b.size() < 18) return;
    float f[4];
    std::memcpy(f, b.data(), 16);
    if (!usable(f, 4)) {
        logf("tp: ignored, not a place (%g %g %g %g)", f[0], f[1], f[2], f[3]);
        return;
    }
    size_t n = std::min<size_t>(static_cast<size_t>(b[16] | b[17] << 8), b.size() - 18);
    std::string to(b.begin() + 18, b.begin() + 18 + n);
    Ped me = PLAYER::PLAYER_PED_ID();
    if (!me.valid()) return;
    // The first flag is "with the vehicle" (GTA V's teleportWithVehicle): off, so our car stays where it is ("when i
    // tp to her my car tp's as well", 11:37).
    bool inCar = PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE);
    PLAYER::START_PLAYER_TELEPORT(PLAYER::GET_PLAYER_INDEX(), vec(f[0], f[1], f[2] + 0.5f), f[3], FALSE, TRUE, TRUE, FALSE, FALSE, FALSE);
    if (inCar) logf("tp: we were in a car: teleported without it");
    logf("tp: to %s at %.1f %.1f %.1f", to.c_str(), f[0], f[1], f[2]);
    ui::notice("/tp", "to " + to, kit::kIce);
}

namespace chauffeur { void heard(std::string line); }
namespace gphone { bool command(const std::string& line, bool dev, Ped me, uint64_t now); }
namespace radar_rt { bool command(const std::string& line, bool dev, Ped me); }
// A line we typed, to the server (KIND_CHAT); it comes back to us with everyone else's copy.
bool g_resmon = false;
void ui::sendChat(const std::string& line) {
    if (line == "/resmon") {
        g_resmon = !g_resmon;
        return;
    }
    if (line == "/props" || line.rfind("/props ", 0) == 0) {
        if (g_cfg.dev) harvest::command(line.substr(6));
        return;
    }
    if (g_cfg.dev && (line == "/testprop" || line == "/testprop remove")) {
        sendBlob(24, {static_cast<uint8_t>(line == "/testprop")});
        return;
    }
    if (carCommand(line) || rideCommand(line) || heist::command(line)) return;  // ours, not the server's
    if (interiors_rt::placeCommand(line)) return;
    if (interiors_rt::command(line)) return;
    if (entsCommand(line) || markCommand(line)) return;
    if (prompts::command(line)) return;
    if (gphone::command(line, g_cfg.dev, PLAYER::PLAYER_PED_ID(), nowMs())) return;  // the game's phone research (gphone.h)
    if (radar_rt::command(line, g_cfg.dev, PLAYER::PLAYER_PED_ID())) return;  // /radar dev toggle & diagnostics (radar_game.h)
    // A client script's RegisterCommand runs here first, as in FiveM; only what none has goes to the server (run 5:
    // /nuifocus went out as chat).
    if (scripts::command(line)) return;
    if (line.compare(0, 3, "/e ") == 0) {
        if (!emotes::request(line.c_str() + 3))
            ui::notice("Emotes", "Try handsup, cower, duck, point or c", kit::kDanger);
        return;
    }
    chauffeur::heard(line);
    sendBlob(8, std::vector<uint8_t>(line.begin(), line.end()));
    logf("chat: sent %zu bytes", line.size());
}

// ---- stage 2: vehicles, weapons, health (our side) ------------------------------------------
// The weapon in our hand. This build's GET_CURRENT_PED_WEAPON takes (ped, out, int, BOOL): the
// out is a guess, so the call is guarded and the buffer roomy.
uint64_t currentWeapon(Ped me) {
    alignas(16) uint64_t out[4] = {0, 0, 0, 0};
    __try {
        vh::invoke<BOOL>(0x465FE2ABC5781BB4ull, me, reinterpret_cast<Any>(out), 0, TRUE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return out[0];
}

// Where we aim: 60 m along the camera.
void aimPoint(float out[3]) {
    Vector3 cam = CAM::GET_FINAL_RENDERED_CAM_COORD();
    Vector3 rot = CAM::GET_FINAL_RENDERED_CAM_ROT(2);
    float yaw = rot.z, pitch = rot.x;  // radians in this build (the tag calibration found it)
    // aim_point_m: how far along the camera's line. Shots are judged on a line from the shooter's chest to this point;
    // at 60 m the camera sitting off the shoulder bent that line enough to miss a target 150 m or more away.
    float m = static_cast<float>(g_cfg.aimPointM);
    out[0] = cam.x - std::sin(yaw) * std::cos(pitch) * m;
    out[1] = cam.y + std::cos(yaw) * std::cos(pitch) * m;
    out[2] = cam.z + std::sin(pitch) * m;
}

void pushNode(uint16_t net, uint8_t node, const std::vector<uint8_t>& data) {
    Item it;
    it.kind = ITEM_NODE;
    it.net = net;
    it.node = node;
    it.version = ++g_nodeVersion;
    it.data = data;
    g_relSend.push(it);
}

void pushEvent(uint8_t event, const std::vector<uint8_t>& data, uint64_t now) {
    Item it;
    it.kind = ITEM_EVENT;
    it.net = static_cast<uint16_t>(g_myId);
    it.t = g_clock.serverNow(now);
    it.event = event;
    it.data = data;
    g_relSend.push(it);
}

std::vector<uint8_t> vehicleData(uint16_t net, int seat) {
    return {static_cast<uint8_t>(net & 0xFF), static_cast<uint8_t>(net >> 8), static_cast<uint8_t>(static_cast<int8_t>(seat))};
}

struct MirrorPedals {
    uint64_t at;
    uint16_t local;
    std::vector<uint8_t> d;
};
std::deque<MirrorPedals> g_mirrorPedals;
void feedMirrorVehicle(uint16_t local, uint64_t model, Pose p, uint64_t now) {
    Remote& rm = g_remotes[mirrorVehNet(local)];
    if (!rm.firstSeen) {
        rm.firstSeen = now;
        rm.name = "mirror (car)";
        rm.kind = ENTITY_VEHICLE;
        rm.model = model;
        rm.haveInfo = true;
        rm.localClock = true;
        logf("mirror: a copy of our vehicle %u, %.1f %.1f m aside", local, g_cfg.mirrorVehOffset[0], g_cfg.mirrorVehOffset[1]);
    }
    p.pos[0] += g_cfg.mirrorVehOffset[0];
    p.pos[1] += g_cfg.mirrorVehOffset[1];
    pushSample(rm, static_cast<uint32_t>(now), p, 200);
    rm.lastSeen = now;
}

// 20 times a second: which vehicle we are in and our vehicles' poses, our weapon and aim, shots,
// health. Nodes go when they change; events when they happen. The mirror gets the same.
void sendStage2(Ped me, uint64_t now) {
    bool connected = g_myId >= 0;
    auto mirrorIt = g_remotes.find(kMirrorId);
    Remote* mirror = (g_cfg.mirror && mirrorIt != g_remotes.end()) ? &mirrorIt->second : nullptr;

    // Which vehicle, which seat.
    uint16_t vnet = 0, mnet = 0;
    int seat = 0;
    bool inVeh = false;
    if (PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) {
        Vehicle veh = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);  // GET_VEHICLE_PED_IS_USING
        if (veh.valid()) {
            inVeh = true;
            seat = -2;
            for (int s = -1; s < 15 && seat == -2; ++s)
                if (pedInSeat(veh, s) == me) seat = s;
            if (seat == -2) seat = -1;
            bool theirs = false;
            for (auto& [net, rm] : g_remotes)
                if (rm.kind == ENTITY_VEHICLE && rm.spawned && rm.ped == veh) {
                    theirs = true;
                    mnet = net;
                    if (net < 0xFF00) vnet = net;  // a mirror's car is no network vehicle
                    break;
                }
            if (!theirs) {
                uint16_t local = 0;
                for (auto& [l, mv] : g_myVehicles)
                    if (mv.veh == veh) local = l;
                // A new one: the next of 1..250 not in use (the mirror uses the low 8 bits). After 250 cars the
                // numbers come round again, and one still held must not be given twice; all 250 held: not shared.
                bool fresh = !local;
                for (int tries = 0; fresh && tries < 250 && !local; ++tries) {
                    uint16_t n = g_nextLocal;
                    g_nextLocal = static_cast<uint16_t>(g_nextLocal % 250 + 1);
                    if (!g_myVehicles.count(n)) local = n;
                }
                if (fresh && local) {
                    MyVehicle& mv = g_myVehicles[local];
                    mv.veh = veh;
                    mv.model = vehicleModelOf(veh);
                    mv.lastNear = now;
                    // Ours now: CLEAR_AREA (a remote's copy appearing beside it, population.h) leaves mission entities be.
                    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(veh, TRUE, TRUE);
                    logf("our vehicle %u: model 0x%016llX, seat %d", local, (unsigned long long)mv.model, seat);
                    if (connected) {
                        Item c;
                        c.kind = ITEM_CLAIM;
                        c.local = local;
                        c.entityKind = ENTITY_VEHICLE;
                        g_relSend.push(c);
                    }
                }
                if (local) {
                    vnet = g_myVehicles[local].net;
                    mnet = mirrorVehNet(local);
                }
                // Our own car's height above the ground, to hold the remote copies' against (a remote car "dips into
                // the ground": 0.30-0.36 m, 11:12). The first 40, every 2 s.
                static uint64_t aglAt = 0;
                static int aglN = 0;
                if (local && aglN < 40 && now - aglAt > 2000) {
                    aglAt = now;
                    ++aglN;
                    logf("our car: model 0x%016llX, %.2f m above the ground, engine health %.2f",
                         (unsigned long long)g_myVehicles[local].model,
                         ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(veh, FALSE),
                         VEHICLE::GET_VEHICLE_ENGINE_HEALTH(veh));
                }
            }
        }
    }
    int32_t packed = vnet ? (static_cast<int32_t>(vnet) << 8 | static_cast<uint8_t>(static_cast<int8_t>(seat))) : 0;
    if (connected && packed != g_sentVeh) {
        int32_t old = g_sentVeh;
        pushNode(static_cast<uint16_t>(g_myId), NODE_VEHICLE, vehicleData(vnet, seat));
        if (old > 0 && (packed == 0 || (old >> 8) != vnet)) {
            uint16_t was = static_cast<uint16_t>(old >> 8);
            pushEvent(EVENT_LEAVE_VEHICLE, {static_cast<uint8_t>(was & 0xFF), static_cast<uint8_t>(was >> 8)}, now);
        }
        if (packed > 0 && (old <= 0 || (old >> 8) != vnet)) pushEvent(EVENT_ENTER_VEHICLE, vehicleData(vnet, seat), now);
        g_sentVeh = packed;
    }
    if (mirror) {
        std::vector<uint8_t> d = vehicleData(inVeh ? mnet : 0, seat);
        applyNode(*mirror, NODE_VEHICLE, d);
        if (inVeh) {
            Vehicle copy = vehicleFor(mnet);
            bool same = copy.valid() && mirror->spawned && pedInSeat(copy, seat) == mirror->ped;
            for (MirrorStats* m : {&g_mstats, &g_mtotal}) {
                ++m->vehFrames;
                if (same) ++m->vehMatch;
            }
        }
    }

    // Our vehicles: their pose while near us; forgotten when gone or left 30 s behind.
    Vector3 mine = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    for (auto it = g_myVehicles.begin(); it != g_myVehicles.end();) {
        uint16_t local = it->first;
        MyVehicle& mv = it->second;
        bool exists = ENTITY::DOES_ENTITY_EXIST(mv.veh);
        Vector3 at = exists ? ENTITY::GET_ENTITY_COORDS(mv.veh, FALSE) : Vector3{};
        float ddx = at.x - mine.x, ddy = at.y - mine.y;
        if (exists && ddx * ddx + ddy * ddy < 150.f * 150.f) mv.lastNear = now;
        if (!exists || (mv.garage.props.empty() && now - mv.lastNear > 30000)) {
            logf("our vehicle %u: %s, released", local, exists ? "left behind" : "gone");
            if (connected && mv.net) {
                Item g;
                g.kind = ITEM_GONE;
                g.net = mv.net;
                g_relSend.push(g);
            }
            auto mr = g_remotes.find(mirrorVehNet(local));
            if (mr != g_remotes.end()) mr->second.left = true;
            it = g_myVehicles.erase(it);
            continue;
        }
        Pose vp;
        vp.pos[0] = at.x;
        vp.pos[1] = at.y;
        vp.pos[2] = at.z;
        vp.heading = ENTITY::GET_ENTITY_HEADING(mv.veh);
        Vector3 r = vh::invoke<Vector3>(0x3CD34B701F635079ull, mv.veh, 2);  // GET_ENTITY_ROTATION
        vp.rot[0] = r.x;
        vp.rot[1] = r.y;
        static int rotLogN = 0;
        static uint64_t rotLogAt = 0;
        if (rotLogN < 5 && now - rotLogAt > 1500) {
            rotLogAt = now;
            ++rotLogN;
            logf("our car rot: rx=%.3f ry=%.3f rz=%.3f, heading=%.3f", r.x, r.y, r.z, vp.heading);
        }
        if (mv.prevT && now > mv.prevT) {
            float dt = static_cast<float>(now - mv.prevT) / 1000.0f;
            for (int k = 0; k < 3; ++k) vp.vel[k] = (vp.pos[k] - mv.prev[k]) / dt;
            if (vp.vel[0] * vp.vel[0] + vp.vel[1] * vp.vel[1] > 200.f * 200.f) vp.vel[0] = vp.vel[1] = vp.vel[2] = 0;
        }
        std::memcpy(mv.prev, vp.pos, sizeof mv.prev);
        mv.prevT = now;
        if (inVeh && mv.veh == vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE)) vp.flags = F_VEHICLE;
        if (mv.ride.look(ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(mv.veh, FALSE), vp.vel[2], r.x, r.y)) vp.flags |= kCarOnGround;
        if (connected && mv.net) {
            if (!mv.modelSent || mv.ride.news()) {
                std::vector<uint8_t> d(16, 0);
                std::memcpy(d.data(), &mv.model, 8);
                mv.ride.put(d);
                pushNode(mv.net, NODE_APPEARANCE, d);
                mv.modelSent = true;
            }
            Writer w(MOVE);
            w.put<uint16_t>(mv.net);
            w.put<uint32_t>(++g_seq);
            w.put<uint32_t>(g_clock.serverNow(now));
            w.pose(vp);
            sendMsg(w);
        }
        // Its paint and parts, which a garage may change.
        if (now - mv.paintAt >= 3000 && (mv.net || !connected)) {
            mv.paintAt = now;
            look::Paint is;
            if (clothes::painted(mv.veh, is) && !(is == mv.paint)) {
                mv.paint = is;
                logf("look: our car %u: %08X %08X %08X", local, is.preset, is.first, is.second);
                if (connected) pushNode(mv.net, look::NODE_PAINT, look::pack(is));
            }
        }
        // Its pedals while we drive it: for its copies' engines and wheels.
        if (inVeh && seat == -1 && mv.veh == vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE) &&
            now - mv.pedalsAt >= 100) {
            pedals::Pedals foot;
            if (readPedals(mv.veh, foot)) {
                std::vector<uint8_t> d = pedals::pack(foot);
                if (now - mv.pedalsAt >= 1000 || pedals::differs(d, mv.pedals)) {
                    mv.pedalsAt = now;
                    mv.pedals = d;
                    if (connected && mv.net) pushNode(mv.net, NODE_PEDALS, d);
                    if (g_cfg.mirror) g_mirrorPedals.push_back({now + static_cast<uint64_t>(g_cfg.mirrorDelayMs), local, d});
                }
            }
        }
        if (g_cfg.mirror) {
            feedMirrorVehicle(local, mv.model, vp, now);
            if (mv.paint.known()) applyNode(g_remotes[mirrorVehNet(local)], look::NODE_PAINT, look::pack(mv.paint));
            // As late as its poses: at once, its engine was 1.5 s ahead of it (12-12).
            while (!g_mirrorPedals.empty() && g_mirrorPedals.front().at <= now) {
                auto mr = g_remotes.find(mirrorVehNet(g_mirrorPedals.front().local));
                if (mr != g_remotes.end()) applyNode(mr->second, NODE_PEDALS, g_mirrorPedals.front().d);
                g_mirrorPedals.pop_front();
            }
        }
        ++it;
    }

    // Weapon in hand, aiming.
    uint64_t weapon = currentWeapon(me);
    int player = vh::invoke<int>(0x26A8372BB81C7A4Full);                   // GET_PLAYER_INDEX
    bool aiming = weapon && vh::invoke<BOOL>(0xB41E31626C906982ull, player);  // IS_PLAYER_FREE_AIMING
    uint64_t packedW = (weapon & ~(1ull << 63)) | (aiming ? 1ull << 63 : 0);
    // While aiming, the aim point goes too (21 bytes), 5 times a second: the copy turns to face it.
    static uint64_t lastAimSent = 0;
    float aimP[3] = {};
    if (aiming) aimPoint(aimP);
    bool aimDue = aiming && now - lastAimSent >= 200;
    if (connected && (packedW != g_sentWeapon || aimDue)) {
        std::vector<uint8_t> d(aiming ? 21 : 9, 0);
        std::memcpy(d.data(), &weapon, 8);
        d[8] = aiming ? 1 : 0;
        if (aiming) std::memcpy(d.data() + 9, aimP, 12);
        lastAimSent = now;
        pushNode(static_cast<uint16_t>(g_myId), NODE_WEAPON, d);
        static int logged = 0;
        if (logged++ < 20) logf("our weapon 0x%016llX%s", (unsigned long long)weapon, aiming ? " (aiming)" : "");
        g_sentWeapon = packedW;
    }
    if (mirror) {
        if (mirror->weapon != weapon) {
            ++g_mtotal.weaponChanges;
            logf("autotest: weapon now 0x%016llX", (unsigned long long)weapon);
        }
        if (aiming) ++g_mtotal.aimFrames;
        mirror->weapon = weapon;
        mirror->aiming = aiming;
        if (aiming) {
            std::memcpy(mirror->aimAt, aimP, 12);
            mirror->aimAtWhen = now;
        }
    }

    // Shots: where they went, at most 8 a second. Nothing is hit: the others show them.
    if (PED::IS_PED_SHOOTING(me) && now - g_lastShotSent >= 120) {
        float at[3];
        aimPoint(at);
        std::vector<uint8_t> d(12);
        std::memcpy(d.data(), at, 12);
        if (connected) pushEvent(EVENT_SHOOT, d, now);
        if (mirror) mirror->events.push_back({static_cast<uint32_t>(now), EVENT_SHOOT, d});
        g_lastShotSent = now;
        ++g_mtotal.shotsOut;
    }

    // Health: send immediately on death or respawn, otherwise at most 4 times a second.
    int hp = ENTITY::GET_ENTITY_HEALTH(me);
    bool dead = ENTITY::IS_ENTITY_DEAD(me);
    int32_t packedH = (hp & 0xFFFF) | (dead ? 1 << 16 : 0);
    bool deadFlipped = g_sentHealth != INT32_MIN && ((packedH >> 16) != (g_sentHealth >> 16));
    if (connected && packedH != g_sentHealth && (deadFlipped || now - g_lastHealthSent >= 250)) {
        int16_t h16 = static_cast<int16_t>(hp);
        std::vector<uint8_t> d(3);
        std::memcpy(d.data(), &h16, 2);
        d[2] = dead ? 1 : 0;
        pushNode(static_cast<uint16_t>(g_myId), NODE_HEALTH, d);
        g_sentHealth = packedH;
        g_lastHealthSent = now;
    }
    if (mirror) {
        mirror->health = static_cast<int16_t>(hp);
        mirror->dead = dead;
        mirror->haveHealth = true;
    }
}

// ---- autotest: we walk ourselves along a fixed route and the mirror is measured on each part ----
// autotest=1 (VIMP_AUTOTEST=1). Our ped gets walk orders like a remote's; jumps are the space key
// while the game's window is in front (else TASK_JUMP on us). Each part logs "autotest: part ..."
// with the mirror's numbers; at the end "autotest: done" .
struct AtPart {
    const char* name;
    uint32_t ms;
    int gait;     // 0 stand, 1 walk, 2 run, 3 sprint
    int route;    // 0 stay, 1 square, 2 zigzag, 3 out and back
    int jumps;    // spread over the part
    int keys = 0; // 1: we walk with the keyboard (W held, the camera's way), 2: W and sprint (space) held,
                  // 3: the weapon wheel (TAB held, the mouse to one side), 4: aim (Z held) and shoot (X every 0.5 s)
};
const AtPart kParts[] = {
    {"still", 6000, 0, 0, 0},          {"standing jumps", 14000, 0, 0, 4}, {"walk (square)", 22000, 1, 1, 0},
    {"run zigzag", 26000, 2, 2, 0},  {"keyboard: run and jump", 10000, 0, 0, 3, 1},
    {"sprint ida y vuelta", 22000, 3, 3, 0}, {"teclado: sprint y saltar", 8000, 0, 0, 2, 2},
    {"walk (square) again", 16000, 1, 1, 0}, {"final stand", 6000, 0, 0, 0},
};
// autotest_car=1: a parked car near the start: get in, drive 35 s, get out (route 5 get in, 6 drive, 7 get out).
const AtPart kCarParts[] = {
    {"still", 6000, 0, 0, 0}, {"enter the car", 15000, 0, 5, 0}, {"drive", 35000, 0, 6, 0},
    {"leave the car", 10000, 0, 7, 0}, {"final stand", 6000, 0, 0, 0},
};
// autotest_weapon=1: the weapon wheel to each side, then aim and shoot at the sea (larp keys: TAB, Z aim, X shoot).
const AtPart kWeaponParts[] = {
    {"still", 6000, 0, 0, 0},      {"weapon wheel", 4000, 0, 0, 0, 3}, {"aim and shoot", 8000, 0, 0, 0, 4},
    {"weapon wheel 2", 4000, 0, 0, 0, 3}, {"aim and shoot 2", 8000, 0, 0, 0, 4},
    {"weapon wheel 3", 4000, 0, 0, 0, 3}, {"aim and shoot 3", 8000, 0, 0, 0, 4}, {"final stand", 6000, 0, 0, 0},
};
// autotest_tp=1: we walk and run, and every 6 s jump 20 m ahead (START_PLAYER_TELEPORT): the copy is placed from far
// while it walks (keys 5: the teleports).
const AtPart kTpParts[] = {
    {"still", 6000, 0, 0, 0}, {"walk and jump 20 m", 40000, 1, 1, 0, 5}, {"run and jump 20 m", 40000, 2, 2, 0, 5},
    {"sprint and jump 20 m", 30000, 3, 3, 0, 5}, {"final stand", 6000, 0, 0, 0},
};
// vista=1: every part in a 40 x 40 m box north of the start, under the top camera (top_cam), north up.
// keys 6: stop and go (1.5 s standing every 4 s).
const AtPart kVistaParts[] = {
    {"still", 4000, 0, 0, 0},
    {"walk (8 m square)", 20000, 1, 1, 0},
    {"run (7 m circle)", 20000, 2, 8, 0},
    {"zigzag corriendo", 16000, 2, 9, 0},
    {"sprint ida y vuelta 18 m", 16000, 3, 10, 0},
    {"parar y partir", 20000, 2, 10, 0, 6},
    {"giros cerrados (sprint, 4 m)", 16000, 3, 11, 0},
    {"standing jumps", 12000, 0, 0, 4},
    {"running jumps (circle)", 20000, 2, 8, 4},
    {"final stand", 4000, 0, 0, 0},
};
// autotest_bump=1: we walk and run into the copy again and again (do bumps crash the game?).
const AtPart kBumpParts[] = {
    {"still", 6000, 0, 0, 0}, {"bump walking", 40000, 1, 4, 0}, {"bump running", 40000, 2, 4, 0},
    {"chocar sprint", 40000, 3, 4, 0}, {"saltar caminando", 30000, 1, 1, 8}, {"saltar corriendo", 30000, 2, 2, 8},
    {"bump and jump", 30000, 2, 4, 8}, {"final stand", 6000, 0, 0, 0},
};
const AtPart* atParts(int& n) {
    if (g_cfg.vista) {
        n = static_cast<int>(sizeof kVistaParts / sizeof kVistaParts[0]);
        return kVistaParts;
    }
    if (g_cfg.autotestTp) {
        n = static_cast<int>(sizeof kTpParts / sizeof kTpParts[0]);
        return kTpParts;
    }
    if (g_cfg.autotestWeapon) {
        n = static_cast<int>(sizeof kWeaponParts / sizeof kWeaponParts[0]);
        return kWeaponParts;
    }
    if (g_cfg.autotestCar) {
        n = static_cast<int>(sizeof kCarParts / sizeof kCarParts[0]);
        return kCarParts;
    }
    if (g_cfg.autotestBump) {
        n = static_cast<int>(sizeof kBumpParts / sizeof kBumpParts[0]);
        return kBumpParts;
    }
    n = static_cast<int>(sizeof kParts / sizeof kParts[0]);
    return kParts;
}
struct Autotest {
    int part = -1;  // -1 waiting for the world and the mirror
    uint64_t partStart = 0, lastOrder = 0, readySince = 0;
    float start[3] = {}, fwd[2] = {0, 1}, right[2] = {1, 0}, origin[3] = {};
    int wp = 0, jumpsDone = 0, localJumps = 0;
    uint64_t jumpKeyAt = 0;  // standing jump: the key goes down 1 s after the orders are cleared
    float moved = 0, last[3] = {};
    bool keyDown = false;
    WORD keyVk = 'B';  // the key keyDown lets go of
    int held = 0, wheelTurn = 0;
    uint64_t keyUpAt = 0;
    uint64_t settleUntil = 0;
    int issued0 = 0, skipped0 = 0;
    Vehicle car;            // the car of the car parts
    bool carOrdered = false;
    int rayDir = 8, rayHandle = 0, tpDone = 0;
    bool rayLogged = false;  // after a part with walk orders: we stand still this long before the next one
    MirrorStats base;
    bool done = false;
} g_at;

void atKey(bool down, WORD vk = 'B') {  // B: jump in larp's controls.ini (space is sprint)
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyA(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
    SendInput(1, &in, sizeof in);
}

void atMouse(int dx, int dy) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &in, sizeof in);
}

bool gameInFront() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

Vector3 atPoint(int route, int wp) {
    float f = 0, rt = 0;
    if (route == 1) {  // a 8 m square
        static const float sq[4][2] = {{8, 0}, {8, 8}, {0, 8}, {0, 0}};
        f = sq[wp % 4][0];
        rt = sq[wp % 4][1];
    } else if (route == 2) {  // zigzag: 6 m on, 4 m to a side, back the same way
        int k = wp % 12, leg = k < 6 ? k + 1 : 12 - k;
        f = 6.0f * leg;
        rt = (wp % 2 ? 4.0f : -4.0f);
    } else if (route == 3) {  // 30 m out, then back
        f = wp % 2 ? 0.0f : 30.0f;
    } else if (route == 8) {  // a circle of 7 m around (0, 8), 12 points
        float a = (wp % 12) * 0.5235988f;
        f = 8.0f + 7.0f * std::cos(a);
        rt = 7.0f * std::sin(a);
    } else if (route == 9) {  // short zigzag: 4 m on, 3 m to a side, 5 legs, back
        int k = wp % 10, leg = k < 5 ? k + 1 : 10 - k;
        f = 4.0f * leg;
        rt = (wp % 2 ? 3.0f : -3.0f);
    } else if (route == 10) {  // 18 m out and back
        f = wp % 2 ? 0.0f : 18.0f;
    } else if (route == 11) {  // tight turns: a 4 m square
        static const float sq[4][2] = {{4, 0}, {4, 4}, {0, 4}, {0, 0}};
        f = 6.0f + sq[wp % 4][0];
        rt = sq[wp % 4][1] - 2.0f;
    }
    return vec(g_at.start[0] + g_at.fwd[0] * f + g_at.right[0] * rt, g_at.start[1] + g_at.fwd[1] * f + g_at.right[1] * rt,
               g_at.start[2]);
}

void atPartReport(const AtPart& pt, uint64_t now) {
    const MirrorStats &m = g_mtotal, &b = g_at.base;
    const follow::State& mf = g_remotes[kMirrorId].follow;
    int n = m.n - b.n, lagN = m.lagN - b.lagN;
    double ws = m.wantSpeedSum - b.wantSpeedSum, ps = m.speedSum - b.speedSum;
    double err = n ? (m.errSum - b.errSum) / n : 0, lag = lagN ? (m.lagSum - b.lagSum) / lagN : 0;
    logf("autotest: part '%s' (%s, %.0f s): we moved %.0f m, jumped %d of %d | mirror off avg %.2f m (max %.2f in the run so far), "
         "along the motion %+.2f m, speed %.0f%% of ours (%.1f m/s), gait matches %d%% (by speed %d%%), placed %d | gaits by speed (asked: still/walk/run/sprint) %s | orders %d given %d held | car: our frames in it %d, mirror in the same seat %d%%, car copy off avg %.2f m | weapon: changes %d, aimed %d frames, shots ours %d mirror %d, aim facing off %.0f deg (%d frames) | jumps:%s",
         pt.name, follow::name(g_cfg.move), (now - g_at.partStart) / 1000.0, g_at.moved, g_at.localJumps, pt.jumps, err, m.errMax,
         lag, ws > 0 ? ps * 100 / ws : 0.0, lagN ? ws / lagN : 0.0, n ? (m.gaitMatch - b.gaitMatch) * 100 / n : 0, n ? (m.gaitSpeedMatch - b.gaitSpeedMatch) * 100 / n : 0, m.placed - b.placed,
         gaitMatrix(m, &b, true).c_str(), mf.issued - g_at.issued0, mf.skipped - g_at.skipped0,
         m.vehFrames - b.vehFrames, m.vehFrames > b.vehFrames ? (m.vehMatch - b.vehMatch) * 100 / (m.vehFrames - b.vehFrames) : 0,
         m.carN > b.carN ? (m.carErrSum - b.carErrSum) / (m.carN - b.carN) : 0.0, m.weaponChanges - b.weaponChanges,
         m.aimFrames - b.aimFrames, m.shotsOut - b.shotsOut, m.shotsIn - b.shotsIn,
         m.aimN > b.aimN ? (m.aimErrSum - b.aimErrSum) / (m.aimN - b.aimN) : 0.0, m.aimN - b.aimN, jumpSummary().c_str());
    g_at.issued0 = mf.issued;
    g_at.skipped0 = mf.skipped;
}

// autotest_sweep=1: look for a car to learn a vehicle model key. Points on rings of 100/200/300 m every 45 deg
// around Jason's house (-2350, -5523), each moved to the closest road node; at each, 36 sweeps of 80 m at 1 m
// height that hit vehicles only. At a hit: go beside it, press F (enter vehicle) and read the model once in.
// Each native is logged before its call. The key goes to vimp.log and vimp-car-model.txt.
struct Sweep {
    int point = -1, phase = 0, dir = 0, handle = 0, enterTries = 0;
    uint64_t until = 0;
    float hit[3] = {};
    bool nodeLogged = false, resultLogged = false;
} g_sw;

void sweepDone(const char* why) {
    logf("autotest: sweep: %s", why);
    logf("autotest: done | whole run: mirror off avg 0.00 m, max 0.00 m, along the motion +0.00 m, placed 0 | jumps:");
    g_at.done = true;
}

void sweepStep(Ped me, uint64_t now) {
    if (now < g_sw.until) return;
    Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    if (g_sw.point < 0) {
        g_sw.point = 0;
        g_sw.phase = 0;
        logf("autotest: sweep: starting (24 points around Jason's house)");
    }
    if (g_sw.phase == 0) {  // go to the next point
        if (g_sw.point >= 24) return sweepDone("no car found at 24 points");
        float rr = 100.0f * (1 + g_sw.point / 8), a = (g_sw.point % 8) * 0.785398f;
        Vector3 want = vec(-2350.0f + std::cos(a) * rr, -5523.0f + std::sin(a) * rr, 10.0f);
        if (g_cfg.sweepNode) {
            alignas(16) float node[8] = {};
            float hdg = 0;
            if (!g_sw.nodeLogged) logf("autotest: sweep: calling GET_CLOSEST_VEHICLE_NODE_WITH_HEADING");
            BOOL ok = PATHFIND::GET_CLOSEST_VEHICLE_NODE_WITH_HEADING(want, (Any)(uintptr_t)node, (Any)(uintptr_t)&hdg, 1, 3.0f, FALSE);
            if (!g_sw.nodeLogged) logf("autotest: sweep: it returned %d, node %.1f %.1f %.1f", ok, node[0], node[1], node[2]);
            g_sw.nodeLogged = true;
            if (ok && std::isfinite(node[0]) && std::hypot(node[0] - want.x, node[1] - want.y) < 150.0f && (node[0] != 0 || node[1] != 0))
                want = vec(node[0], node[1], node[2] + 1.0f);
        }
        logf("autotest: sweep: point %d at %.1f %.1f %.1f", g_sw.point, want.x, want.y, want.z);
        PLAYER::START_PLAYER_TELEPORT(PLAYER::GET_PLAYER_INDEX(), want, 0.0f, TRUE, TRUE, TRUE, FALSE, FALSE, FALSE);
        g_sw.phase = 1;
        g_sw.dir = 0;
        g_sw.handle = 0;
        g_sw.until = now + 6000;  // the world loads around us
        return;
    }
    if (g_sw.phase == 1) {  // 36 sweeps, one at a time
        if (g_sw.dir >= 36) {
            ++g_sw.point;
            g_sw.phase = 0;
            return;
        }
        if (!g_sw.handle) {
            float a = g_sw.dir * 0.174533f;
            Vector3 from = vec(at.x, at.y, at.z + 0.2f), to = vec(at.x + std::cos(a) * 80.0f, at.y + std::sin(a) * 80.0f, at.z + 0.2f);
            g_sw.handle = SHAPETEST::START_SHAPE_TEST_CAPSULE(from, to, 1.0f, 2, me, 7);
            if (!g_sw.handle) ++g_sw.dir;
            return;
        }
        alignas(16) uint8_t hit[32] = {}, end[32] = {}, normal[32] = {}, ent[32] = {};
        int st = static_cast<int>(vh::invoke<uint64_t>(0xAEF704E212175383ull, g_sw.handle, (uint64_t)(uintptr_t)hit,
                                                       (uint64_t)(uintptr_t)end, (uint64_t)(uintptr_t)normal, (uint64_t)(uintptr_t)ent, 0ull));
        if (st == 1) return;
        g_sw.handle = 0;
        if (hit[0]) {
            std::memcpy(g_sw.hit, end, 12);
            logf("autotest: sweep: point %d direction %d: a vehicle at %.1f %.1f %.1f (%.0f m)", g_sw.point, g_sw.dir, g_sw.hit[0],
                 g_sw.hit[1], g_sw.hit[2], std::hypot(g_sw.hit[0] - at.x, g_sw.hit[1] - at.y));
            // Beside it, 2 m short on our side, facing it; then F.
            float dx = g_sw.hit[0] - at.x, dy = g_sw.hit[1] - at.y, d = std::hypot(dx, dy);
            Vector3 to = vec(g_sw.hit[0] - dx / d * 2.0f, g_sw.hit[1] - dy / d * 2.0f, at.z + 0.5f);
            PLAYER::START_PLAYER_TELEPORT(PLAYER::GET_PLAYER_INDEX(), to, std::atan2(-dx, dy), TRUE, TRUE, TRUE, FALSE, FALSE, FALSE);
            g_sw.phase = 2;
            g_sw.enterTries = 0;
            g_sw.until = now + 2500;
            return;
        }
        ++g_sw.dir;
        return;
    }
    if (g_sw.phase == 2) {  // press F (larp: enter_vehicle = F, E), wait, see whether we are in
        if (PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) {
            Vehicle veh = vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE);  // GET_VEHICLE_PED_IS_USING
            uint64_t model = veh.valid() ? modelOf(veh) : 0;
            logf("autotest: sweep: in a vehicle, model 0x%016llX, at %.1f %.1f %.1f", (unsigned long long)model, at.x, at.y, at.z);
            if (FILE* f = _fsopen((g_dir + "vimp-car-model.txt").c_str(), "a", _SH_DENYNO)) {
                std::fprintf(f, "0x%016llX %.1f %.1f %.1f\n", (unsigned long long)model, at.x, at.y, at.z);
                std::fclose(f);
            }
            if (model) {
                TASK::TASK_LEAVE_ANY_VEHICLE(me, 0, 0);
                g_sw.phase = 3;
                g_sw.until = now + 4000;
                return;
            }
        }
        if (g_sw.enterTries++ < 3) {
            if (gameInFront()) {
                atKey(true, 'F');
                g_at.keyVk = 'F';
                g_at.keyDown = true;
                g_at.keyUpAt = now + 200;
            }
            logf("autotest: sweep: pressing F (try %d)", g_sw.enterTries);
            g_sw.until = now + 4000;
            return;
        }
        logf("autotest: sweep: did not get in; next directions");
        g_sw.phase = 1;
        ++g_sw.dir;
        return;
    }
    if (g_sw.phase == 3) return sweepDone("found a car model");
}

// top_cam=<height m>: a script camera straight above us and the copy (their midpoint), looking down, so the
// screenshots show both moving (tests only; 0 off). The camera follows each frame; its height grows with
// their distance so both stay in view.
void topCamStep(Ped me, uint64_t now) {
    static int cam = 0;
    static bool tried = false;
    static uint64_t since = 0;
    if (!since) since = now;
    if (now - since < 15000) return;  // once the world is up
    // Ways to get the script camera on screen, tried in turn until the rendered camera is the one we placed
    // (GET_FINAL_RENDERED_CAM_COORD high above us): 0 with params, as in GTA V; 1 the same and RENDER_SCRIPT_CAMS
    // again every frame; 2 CREATE_CAMERA and place it; 3 like 2 with the rotation in degrees.
    static int way = 1;  // 1 worked (00:43): 0 showed 7 s and lost the screen
    static uint64_t wayAt = 0, lastCheck = 0;
    static bool rendering = false;
    if (!cam) {
        if (tried || way > 3) return;
        tried = true;
        Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        if (way <= 1) {
            logf("top_cam: way %d: calling CREATE_CAMERA_WITH_PARAMS (DEFAULT_SCRIPTED_CAMERA)", way);
            cam = CAM::CREATE_CAMERA_WITH_PARAMS(0x019286A9u, vec(at.x, at.y, at.z + g_cfg.topCam), vec(-1.5708f, 0, 0), 60.0f, FALSE, 2);
        } else {
            logf("top_cam: way %d: calling CREATE_CAMERA (DEFAULT_SCRIPTED_CAMERA, active)", way);
            cam = CAM::CREATE_CAMERA(0x019286A9u, TRUE);
        }
        logf("top_cam: camera %d; calling SET_CAM_ACTIVE and RENDER_SCRIPT_CAMS", cam);
        if (!cam) return;
        CAM::SET_CAM_ACTIVE(cam, TRUE);
        CAM::RENDER_SCRIPT_CAMS(TRUE, FALSE, 0, TRUE, FALSE, 0);
        logf("top_cam: on, %.0f m up", g_cfg.topCam);
        wayAt = now;
    }
    if (now - lastCheck > 1000 && !g_at.done) {
        lastCheck = now;
        Vector3 me3 = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        Vector3 fc = vh::invoke<Vector3>(0x13D4BE90ACAD1FDAull);  // GET_FINAL_RENDERED_CAM_COORD
        BOOL act = CAM::IS_CAM_ACTIVE(cam), ren = CAM::IS_CAM_RENDERING(cam);
        bool now_r = fc.z - me3.z > g_cfg.topCam * 0.6f;
        if (now_r != rendering || now - wayAt < 3500)
            logf("top_cam: way %d: active %d rendering %d, final camera at %.1f %.1f %.1f (%.1f m over us)", way, act, ren, fc.x, fc.y,
                 fc.z, fc.z - me3.z);
        rendering = now_r;
        if (!rendering && now - wayAt > 3000 && way < 3) {
            logf("top_cam: way %d did not take the screen; next way", way);
            CAM::RENDER_SCRIPT_CAMS(FALSE, FALSE, 0, TRUE, FALSE, 0);
            CAM::DESTROY_CAM(cam, FALSE);
            cam = 0;
            tried = false;
            ++way;
            return;
        }
    }
    if (way == 1 && !g_at.done) CAM::RENDER_SCRIPT_CAMS(TRUE, FALSE, 0, TRUE, FALSE, 0);
    Vector3 a = ENTITY::GET_ENTITY_COORDS(me, FALSE), mid = a;
    float spread = 0;
    auto mr = g_remotes.find(kMirrorId);
    if (mr != g_remotes.end() && mr->second.spawned) {
        Vector3 b = ENTITY::GET_ENTITY_COORDS(mr->second.ped, FALSE);
        mid = vec((a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2);
        spread = std::hypot(a.x - b.x, a.y - b.y);
    }
    float h = g_cfg.topCam + spread * 1.5f;
    if (g_cfg.vista && g_at.part >= 0) {
        // Fixed over the test box, north up: the track drawing maps world to picture with these numbers.
        mid = vec(g_at.origin[0], g_at.origin[1] + 8.0f, g_at.origin[2]);
        h = g_cfg.topCam;
        static bool said = false;
        if (!said) {
            said = true;
            logf("top_cam: fixed at %.2f %.2f, %.1f m over %.2f, looking straight down, fov 60", mid.x, mid.y, h, mid.z);
        }
    }
    if (g_at.done) {
        logf("top_cam: off (the game's camera again)");
        CAM::RENDER_SCRIPT_CAMS(FALSE, FALSE, 0, TRUE, FALSE, 0);
        CAM::SET_CAM_ACTIVE(cam, FALSE);
        CAM::DESTROY_CAM(cam, FALSE);
        cam = 0;  // tried stays true: not made again
        return;
    }
    CAM::SET_CAM_COORD(cam, vec(mid.x, mid.y, mid.z + h), FALSE);
    CAM::SET_CAM_ROT(cam, way == 3 ? vec(-90.0f, 0, 0) : vec(-1.5708f, 0, 0), 2, FALSE);
    CAM::SET_CAM_FOV(cam, 60.0f);

    // vista: the track, 10 times a second (us, the copy and where the copy should be), and the part's name
    // for the frames' captions.
    if (!g_cfg.vista || g_at.part < 0) return;
    static FILE* track = nullptr;
    static uint64_t lastRow = 0;
    static int lastPart = -2;
    if (!track) {
        std::string name = g_logName;
        size_t dot = name.rfind('.');
        name = (dot == std::string::npos ? name : name.substr(0, dot)) + "-pista.csv";
        track = _fsopen((g_dir + name).c_str(), "w", _SH_DENYNO);
        if (track) std::fprintf(track, "t_ms,part,me_x,me_y,copy_x,copy_y,want_x,want_y,cam_x,cam_y,cam_h\n");
    }
    if (!track || now - lastRow < 100) return;
    lastRow = now;
    // The part and this row's time, for the screenshot captions: each frame then matches its track row.
    {
        lastPart = g_at.part;
        int n = 0;
        const AtPart* parts = atParts(n);
        if (FILE* f = _fsopen((g_dir + "vimp-tramo.txt").c_str(), "w", _SH_DENYNO)) {
            std::fprintf(f, "%d %s @%llu\n", g_at.part, g_at.part < n ? parts[g_at.part].name : "fin", (unsigned long long)now);
            std::fclose(f);
        }
    }
    float cx = 0, cy = 0, wx = 0, wy = 0;
    if (mr != g_remotes.end() && mr->second.spawned) {
        Vector3 b = ENTITY::GET_ENTITY_COORDS(mr->second.ped, FALSE);
        cx = b.x;
        cy = b.y;
        Pose p;
        if (poseAt(mr->second, renderTime(mr->second, now), p)) {
            wx = p.pos[0];
            wy = p.pos[1];
        }
    }
    std::fprintf(track, "%llu,%d,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.1f\n", (unsigned long long)now, g_at.part, a.x, a.y, cx, cy, wx,
                 wy, mid.x, mid.y, h);
    std::fflush(track);
}

void autotestStep(Ped me, uint64_t now) {
    if (g_at.done) return;
    if (g_at.keyDown && now >= g_at.keyUpAt) {
        atKey(false, g_at.keyVk);
        g_at.keyDown = false;
    }
    if (g_cfg.autotestSweep) {
        static uint64_t since = 0;
        if (!since) since = now;
        if (now - since > 20000) sweepStep(me, now);  // after the world has loaded
        return;
    }
    Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    if (g_at.part < 0) {
        auto mr = g_remotes.find(kMirrorId);
        // mirror=0: no copy to wait for (to try the route on its own: is a crash ours or the game's?)
        bool ready = (!g_cfg.mirror || (mr != g_remotes.end() && mr->second.spawned)) && !PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE);
        if (!ready) {
            g_at.readySince = 0;
            return;
        }
        if (!g_at.readySince) {
            g_at.readySince = now;

            logf("autotest: ready (mirror %d); starting in 10 s (game window in front: %d)", g_cfg.mirror ? 1 : 0, gameInFront() ? 1 : 0);
        }
        if (g_cfg.autotestTeleport) {
            // The same open ground every run (the game saves where the last one ended). Tried each second
            // while we wait: one SET_ENTITY_COORDS right away did not take.
            static uint64_t lastTry = 0;
            static int tries = 0;
            float dx = at.x - g_cfg.autotestAt[0], dy = at.y - g_cfg.autotestAt[1];
            bool there = dx * dx + dy * dy < 3.0f * 3.0f;
            if (!there && now - lastTry >= 1000 && tries < 8) {
                lastTry = now;
                Vector3 to = vec(g_cfg.autotestAt[0], g_cfg.autotestAt[1], g_cfg.autotestAt[2]);
                if (tries % 2 == 0) {
                    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(me, to, FALSE, FALSE, FALSE, -1.0f);
                    ENTITY::SET_ENTITY_HEADING(me, g_cfg.autotestAt[3]);
                } else {
                    PLAYER::START_PLAYER_TELEPORT(PLAYER::GET_PLAYER_INDEX(), to, g_cfg.autotestAt[3], TRUE, TRUE, TRUE, FALSE, FALSE, FALSE);
                }
                logf("autotest: moving to %.1f %.1f %.1f (try %d, %s), we are %.0f m away", to.x, to.y, to.z, tries + 1,
                     tries % 2 == 0 ? "SET_ENTITY_COORDS_NO_OFFSET" : "START_PLAYER_TELEPORT", std::sqrt(dx * dx + dy * dy));
                ++tries;
                g_at.readySince = now;  // the 10 s count again from here
                return;
            }
            if (there && now - lastTry < 3000) return;  // let the ground load
        }
        if (now - g_at.readySince < 10000) return;
        g_at.start[0] = at.x;
        g_at.start[1] = at.y;
        g_at.start[2] = at.z;
        float h = g_cfg.vista ? 0.0f : ENTITY::GET_ENTITY_HEADING(me);  // radians in this build; vista: north
        g_at.fwd[0] = -std::sin(h);
        g_at.fwd[1] = std::cos(h);
        g_at.right[0] = std::cos(h);
        g_at.right[1] = std::sin(h);
        std::memcpy(g_at.origin, g_at.start, sizeof g_at.origin);
        g_at.part = 0;
        g_at.partStart = now;
        g_mtotal = MirrorStats{};  // the teleport is not part of the run
        g_at.base = g_mtotal;
        std::memcpy(g_at.last, g_at.start, sizeof g_at.last);
        logf("autotest: start at %.1f %.1f %.1f, move=%s, jump_mode=%d", at.x, at.y, at.z, follow::name(g_cfg.move), g_cfg.jumpMode);
        return;
    }
    if (g_at.settleUntil) {
        // Clearing our tasks while running, then holding keys, crashed the game (0xc0000005, always at the
        // start of a keyboard part): we stop first, then clear, then the next part begins.
        if (now < g_at.settleUntil) return;
        g_at.settleUntil = 0;
        TASK::CLEAR_PED_TASKS(me, FALSE, FALSE);
        g_at.partStart = now;
        g_at.base = g_mtotal;
        g_at.last[0] = at.x;
        g_at.last[1] = at.y;
        return;
    }
    int nParts = 0;
    const AtPart* parts = atParts(nParts);
    const AtPart& pt = parts[g_at.part];
    float mx = at.x - g_at.last[0], my = at.y - g_at.last[1];
    g_at.moved += std::sqrt(mx * mx + my * my);
    g_at.last[0] = at.x;
    g_at.last[1] = at.y;
    if (g_lastLocalFlags & F_JUMP) {
        static uint64_t lastSeen = 0;
        if (now - lastSeen > 900) ++g_at.localJumps;
        lastSeen = now;
    }
    uint64_t in = now - g_at.partStart;
    // The car parts.
    if (pt.route >= 5) {
        bool inCar = PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE);
        if (pt.route == 5 && !g_at.carOrdered) {
            // car_try: which native finds a car (logged before the call, so a crash names it).
            // GET_CLOSEST_VEHICLE crashed the game (21:51, write to 0x0).
            if (g_cfg.carTry == "pool") {
                // The vehicle pool: every loaded vehicle's model key. Check with the ped pool (Jason's key).
                int used = 0, valid = 0;
                {
                    Ped mePed = PLAYER::PLAYER_PED_ID();
                    logf("autotest: car: resolving our ped to its entity (+0xC51680)");
                    uintptr_t e = resolveEntity(&mePed);
                    logf("autotest: car: our ped entity %p", reinterpret_cast<void*>(e));
                    if (e) scanForKey(e, modelOf(mePed), "our ped");
                }
                logf("autotest: car: reading the ped pool");
                auto peds = poolModels(3, 4096, used, valid);
                logf("autotest: car: ped pool: %d used, %d read, %zu models", used, valid, peds.size());
                for (size_t i = 0; i < peds.size() && i < 6; ++i)
                    logf("autotest: car:   ped model 0x%016llX name joaat 0x%08X x%d", (unsigned long long)peds[i].key, peds[i].nameHash, peds[i].count);
                logf("autotest: car: reading the vehicle pool");
                auto vehs = poolModels(2, 8192, used, valid);
                logf("autotest: car: vehicle pool: %d used, %d read, %zu models", used, valid, vehs.size());
                FILE* f = _fsopen((g_dir + "vimp-car-model.txt").c_str(), "a", _SH_DENYNO);
                for (auto& v : vehs) {
                    logf("autotest: car:   vehicle model 0x%016llX name joaat 0x%08X x%d", (unsigned long long)v.key, v.nameHash, v.count);
                    if (f) std::fprintf(f, "0x%016llX joaat 0x%08X x%d (pool)\n", (unsigned long long)v.key, v.nameHash, v.count);
                }
                if (f) std::fclose(f);
                g_at.car = Vehicle{};
                for (auto& v : vehs) {
                    logf("autotest: car: calling IS_MODEL_A_VEHICLE 0x%016llX", (unsigned long long)v.key);
                    BOOL isVeh = vh::invoke<BOOL>(0xD21824F5CAB09D98ull, v.key);
                    logf("autotest: car: it returned %d; calling spawnVehicle", isVeh);
                    if (!isVeh) continue;
                    Vector3 pos = vec(at.x + g_at.fwd[0] * 6.0f, at.y + g_at.fwd[1] * 6.0f, at.z + 0.5f);
                    Vehicle made;
                    BOOL ok = spawnVehicle(v.key, pos, 0.0f, &made);
                    logf("autotest: car: spawnVehicle 0x%016llX: %d", (unsigned long long)v.key, ok);
                    if (ok && made.valid()) {
                        ENTITY::SET_ENTITY_AS_MISSION_ENTITY(made, TRUE, TRUE);
                        g_at.car = made;
                        break;
                    }
                }
            } else if (g_cfg.carTry == "model") {
                // A known model made 6 m ahead (players_only leaves no parked cars to take): /car's first one.
                Vector3 pos = vec(at.x + g_at.fwd[0] * 6.0f, at.y + g_at.fwd[1] * 6.0f, at.z + 0.5f);
                Vehicle made;
                BOOL ok = spawnVehicle(kCarModels[0], pos, 0.0f, &made);
                logf("autotest: car: spawnVehicle 0x%016llX: %d", (unsigned long long)kCarModels[0], ok);
                g_at.car = ok ? made : Vehicle{};
                if (g_at.car.valid()) ENTITY::SET_ENTITY_AS_MISSION_ENTITY(g_at.car, TRUE, TRUE);
            } else if (g_cfg.carTry == "ray") {
                // Capsule sweeps (3 m wide, 60 m long) in 8 directions, vehicles only (flag 2), one per frame below.
                g_at.rayDir = 0;
                g_at.rayHandle = 0;
                g_at.car = Vehicle{};
            } else if (g_cfg.carTry == "lastb") {
                logf("autotest: car: calling VI_GET_PLAYERS_LAST_VEHICLE_B");
                g_at.car = PLAYER::VI_GET_PLAYERS_LAST_VEHICLE_B();
            } else {
                logf("autotest: car: calling GET_PLAYERS_LAST_VEHICLE");
                g_at.car = PLAYER::GET_PLAYERS_LAST_VEHICLE();
            }
            logf("autotest: car: got %s", g_at.car.valid() ? "a vehicle" : "nothing");
            if (g_at.car.valid() && !ENTITY::DOES_ENTITY_EXIST(g_at.car)) g_at.car = Vehicle{};
            if (g_at.car.valid()) {
                Vector3 c = ENTITY::GET_ENTITY_COORDS(g_at.car, FALSE);
                float away = std::hypot(c.x - at.x, c.y - at.y);
                logf("autotest: car 0x%016llX at %.1f %.1f %.1f (%.0f m away), getting in",
                     (unsigned long long)vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, g_at.car), c.x, c.y, c.z, away);
                if (away > 15.0f) {
                    PLAYER::START_PLAYER_TELEPORT(PLAYER::GET_PLAYER_INDEX(), vec(c.x + 3.0f, c.y, c.z + 0.5f), 0.0f, TRUE, TRUE, TRUE, FALSE, FALSE, FALSE);
                    logf("autotest: car: teleporting beside it");
                }
                logf("autotest: car: unlocking and TASK_ENTER_VEHICLE");
                VEHICLE::SET_VEHICLE_DOORS_LOCKED(g_at.car, 1);
                TASK::TASK_ENTER_VEHICLE(me, g_at.car, 12000, -1, 2.0f, 1);
            } else {
                logf("autotest: no car within 60 m");
            }
            g_at.carOrdered = true;
        }
        if (pt.route == 5 && g_cfg.carTry == "ray" && !g_at.car.valid() && g_at.rayDir < 8) {
            if (!g_at.rayHandle) {
                float a = g_at.rayDir * 0.785398f;
                Vector3 from = vec(at.x, at.y, at.z + 0.5f), to = vec(at.x + std::cos(a) * 60.0f, at.y + std::sin(a) * 60.0f, at.z + 0.5f);
                logf("autotest: car: calling START_SHAPE_TEST_CAPSULE, direction %d", g_at.rayDir);
                g_at.rayHandle = SHAPETEST::START_SHAPE_TEST_CAPSULE(from, to, 3.0f, g_cfg.carRayFlags, me, 7);
                logf("autotest: car: shape test handle %d", g_at.rayHandle);
                if (!g_at.rayHandle) g_at.rayDir = 8;
            } else {
                alignas(16) uint8_t hit[32] = {}, end[32] = {}, normal[32] = {}, ent[32] = {};
                if (g_at.rayDir == 0 && !g_at.rayLogged) logf("autotest: car: calling GET_SHAPE_TEST_RESULT");
                g_at.rayLogged = true;
                int st = static_cast<int>(vh::invoke<uint64_t>(0xAEF704E212175383ull, g_at.rayHandle, (uint64_t)(uintptr_t)hit,
                                                               (uint64_t)(uintptr_t)end, (uint64_t)(uintptr_t)normal, (uint64_t)(uintptr_t)ent, 0ull));
                Vehicle hv;
                std::memcpy(&hv, ent, sizeof hv);
                uint64_t e = hv.a | hv.b;
                float ep[3];
                std::memcpy(ep, end, 12);
                logf("autotest: car: direction %d: status %d, hit %d, entity 0x%llX, at %.1f %.1f %.1f", g_at.rayDir, st, hit[0],
                     (unsigned long long)e, ep[0], ep[1], ep[2]);
                if (st != 1) {  // 1: not done yet (GTA V); 2 done; 0 bad handle
                    if (hit[0] && e) {
                        Vehicle v = hv;
                        if (ENTITY::DOES_ENTITY_EXIST(v) && ENTITY::IS_ENTITY_A_VEHICLE(v)) {
                            g_at.car = v;
                            g_at.carOrdered = false;  // the block above gets in it next frame
                            g_cfg.carTry = "found";
                        }
                    }
                    ++g_at.rayDir;
                    g_at.rayHandle = 0;
                }
            }
        }
        static bool putIn = false;
        if (pt.route == 5 && g_at.car.valid() && !inCar && in > pt.ms - 1500 && !putIn) {
            PED::SET_PED_INTO_VEHICLE(me, g_at.car, -1);  // did not get in by itself: put in
            logf("autotest: put in the car (the enter task did not finish)");
            putIn = true;
        }
        if (pt.route == 6 && !g_at.carOrdered && inCar && g_at.car.valid()) {
            Vector3 to = vec(at.x + g_at.fwd[0] * 150.0f, at.y + g_at.fwd[1] * 150.0f, at.z);
            TASK::TASK_VEHICLE_DRIVE_TO_COORD(me, g_at.car, to, 14.0f, 0, 0, 786603, 4.0f, -1.0f);
            logf("autotest: driving to %.1f %.1f", to.x, to.y);
            g_at.carOrdered = true;
        }
        if (pt.route == 7 && !g_at.carOrdered && inCar) {
            TASK::TASK_LEAVE_ANY_VEHICLE(me, 0, 0);
            g_at.carOrdered = true;
        }
    }
    if (pt.keys == 6 && in % 4000 < 1500) {  // stop and go: stand 1.5 s of every 4
        if (now >= g_at.lastOrder + 250) {
            TASK::TASK_STAND_STILL(me, 300);
            g_at.lastOrder = now;
        }
        return;
    }
    // Walk orders, like a remote's: to the next point of the route.
    if (pt.gait && now >= g_at.lastOrder + 250) {
        Vector3 to = atPoint(pt.route, g_at.wp);
        if (pt.route == 4) {
            auto mr = g_remotes.find(kMirrorId);
            if (mr != g_remotes.end() && mr->second.spawned) {
                Vector3 c = ENTITY::GET_ENTITY_COORDS(mr->second.ped, FALSE);
                float ex = c.x - at.x, ey = c.y - at.y, el = std::sqrt(ex * ex + ey * ey);
                if (el > 0.1f) to = vec(c.x + ex / el * 4.0f, c.y + ey / el * 4.0f, c.z);  // through it
                static uint64_t lastNear = 0;
                if (el < 1.0f && now - lastNear > 1000) {
                    lastNear = now;
                    logf("autotest: bump: %.2f m from the copy", el);
                }
            }
        }
        float dx = to.x - at.x, dy = to.y - at.y;
        if (pt.route != 4 && dx * dx + dy * dy < 1.5f * 1.5f) to = atPoint(pt.route, ++g_at.wp);
        TASK::TASK_GO_TO_COORD_ANY_MEANS(me, to, static_cast<float>(pt.gait), Entity{}, FALSE, 0, g_cfg.anyMeansRange);
        g_at.lastOrder = now;
    }
    // Jumps, spread over the part.
    if (g_at.jumpKeyAt && now >= g_at.jumpKeyAt) {
        g_at.jumpKeyAt = 0;
        std::string on;
        for (int i = 0; i < 600; ++i)
            if (TASK::GET_IS_TASK_ACTIVE(me, i)) on += " " + std::to_string(i);
        logf("autotest: standing jump: front %d, tasks on:%s; pressing B", gameInFront() ? 1 : 0, on.c_str());
        atKey(true);
        g_at.keyVk = 'B';
        g_at.keyDown = true;
        g_at.keyUpAt = now + 120;
    }
    if (pt.jumps && g_at.jumpsDone < pt.jumps && in > static_cast<uint64_t>(g_at.jumpsDone + 1) * pt.ms / (pt.jumps + 1)) {
        ++g_at.jumpsDone;
        if (!pt.gait && gameInFront()) {
            // Standing: no orders at all for a second, then the key.
            TASK::CLEAR_PED_TASKS(me, FALSE, FALSE);
            g_at.jumpKeyAt = now + 1000;
        } else if (gameInFront()) {
            // Any order still on us (a walk order, or the last part's when this one stands) swallows the key:
            // let go of it for the jump.
            TASK::CLEAR_PED_TASKS(me, FALSE, FALSE);
            if (pt.gait) g_at.lastOrder = now + 700;
            atKey(true);
            g_at.keyVk = 'B';
            g_at.keyDown = true;
            g_at.keyUpAt = now + 120;
        } else {
            TASK::TASK_JUMP(me, FALSE);
        }
    }
    if (pt.keys && pt.keys <= 2 && !g_at.held && gameInFront()) {
        atKey(true, 'W');
        if (pt.keys == 2) atKey(true, VK_SPACE);
        g_at.held = pt.keys;
    }
    if (pt.keys == 5 && in > static_cast<uint64_t>(g_at.tpDone + 1) * 6000) {
        ++g_at.tpDone;
        float h = ENTITY::GET_ENTITY_HEADING(me);
        Vector3 to = vec(at.x - std::sin(h) * 20.0f, at.y + std::cos(h) * 20.0f, at.z + 0.5f);
        PLAYER::START_PLAYER_TELEPORT(PLAYER::GET_PLAYER_INDEX(), to, h, TRUE, TRUE, TRUE, FALSE, FALSE, FALSE);
        logf("autotest: teleport %d, 20 m ahead", g_at.tpDone);
        g_at.lastOrder = now + 1500;  // a new walk order after the teleport lands
    }
    if (pt.keys == 3 && gameInFront()) {
        // Weapon wheel: TAB held 0.4-2.4 s with the mouse pushed one way (each wheel part another way), let go.
        static const int kDir[][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        if (!g_at.held && in > 400) {
            atKey(true, VK_TAB);
            g_at.held = 3;
            ++g_at.wheelTurn;
        }
        if (g_at.held == 3 && in < 2400 && now >= g_at.lastOrder + 50) {
            const int* d = kDir[g_at.wheelTurn % 4];
            atMouse(d[0] * 40, d[1] * 40);
            g_at.lastOrder = now;
        }
        if (g_at.held == 3 && in >= 2400) {
            atKey(false, VK_TAB);
            g_at.held = -1;  // done for this part
        }
    }
    if (pt.keys == 4 && gameInFront()) {
        if (!g_at.held && in < 600) {
            // First look up (the sky over the sea), so no shot goes near people: mouse up in small steps.
            if (now >= g_at.lastOrder + 30) {
                atMouse(0, 60);  // larp: mouse down looks up (-60 aimed at the ground, 21:40)
                g_at.lastOrder = now;
            }
        } else if (!g_at.held) {
            atKey(true, 'Z');
            g_at.held = 4;
            g_at.lastOrder = now;
        }
        if (g_at.held == 4 && in > 1000 && in < pt.ms - 500 && now >= g_at.lastOrder + 500) {
            atKey(true, 'X');
            g_at.keyDown = true;  // let go of X in 120 ms (keyUpAt below)
            g_at.keyVk = 'X';
            g_at.keyUpAt = now + 120;
            g_at.lastOrder = now;
        }
    }
    if (in < pt.ms) return;
    if (g_at.held == 1 || g_at.held == 2) {
        atKey(false, 'W');
        if (g_at.held == 2) atKey(false, VK_SPACE);
    }
    if (g_at.held == 3) atKey(false, VK_TAB);
    if (g_at.held == 4) atKey(false, 'Z');
    g_at.held = 0;
    atPartReport(pt, now);
    if (pt.gait) {
        TASK::TASK_STAND_STILL(me, 1500);
        g_at.settleUntil = now + 1600;
    } else {
        TASK::CLEAR_PED_TASKS(me, FALSE, FALSE);
    }
    if (++g_at.part >= nParts) {
        const MirrorStats& m = g_mtotal;
        logf("autotest: done | whole run: mirror off avg %.2f m, max %.2f m, along the motion %+.2f m, placed %d, orders redone %d | jumps:%s",
             m.n ? m.errSum / m.n : 0.0, m.errMax, m.lagN ? m.lagSum / m.lagN : 0.0, m.placed, m.taskRedo, jumpSummary().c_str());
        g_at.done = true;
        return;
    }
    g_at.partStart = now;
    g_at.base = g_mtotal;
    g_at.wp = 0;
    g_at.carOrdered = false;
    g_at.tpDone = 0;
    g_at.jumpsDone = 0;
    g_at.localJumps = 0;
    g_at.moved = 0;
    // Each part from where the last one ended (vista: all from the same origin, under the camera).
    if (!g_cfg.vista) {
        g_at.start[0] = at.x;
        g_at.start[1] = at.y;
    }
}

// ---- observe: a second game measures a remote player (the real path: network, 120 ms delay) ----
// observe=1 (VIMP_OBSERVE=1): we go 6 m beside the first remote player and stay near it; its numbers
// go in the log like the mirror's ("mirror:" lines every 10 s) and "observe: summary" every 30 s.
void observeStep(Ped me, uint64_t now) {
    static uint64_t lastMove = 0, lastSum = 0;
    for (auto& [id, rm] : g_remotes) {
        if (id == kMirrorId || rm.kind != ENTITY_PLAYER || !rm.spawned) continue;
        Vector3 them = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE), mine = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        float dx = them.x - mine.x, dy = them.y - mine.y;
        if (dx * dx + dy * dy > 40.f * 40.f && now - lastMove > 3000) {
            ENTITY::SET_ENTITY_COORDS(me, vec(them.x + 6.f, them.y + 6.f, them.z), FALSE, FALSE, FALSE, TRUE, -1.0f);
            logf("observe: moved beside player %u (%s) at %.1f %.1f %.1f", id, rm.name.c_str(), them.x, them.y, them.z);
            lastMove = now;
        }
        break;
    }
    if (now - lastSum >= 30000) {
        lastSum = now;
        const MirrorStats& m = g_mtotal;
        if (m.n)
            logf("observe: summary | remote off avg %.2f m, max %.2f m, along the motion %+.2f m, speed %.0f%%, gait matches %d%% (by speed %d%%), placed %d | gaits by speed (asked: still/walk/run/sprint) %s | shots seen %d, aim facing off %.0f deg (%d frames) | jumps:%s",
                 m.errSum / m.n, m.errMax, m.lagN ? m.lagSum / m.lagN : 0.0, m.wantSpeedSum > 0 ? m.speedSum * 100 / m.wantSpeedSum : 0.0,
                 m.gaitMatch * 100 / m.n, m.gaitSpeedMatch * 100 / m.n, m.placed, gaitMatrix(m, nullptr, true).c_str(), m.shotsIn,
                 m.aimN ? m.aimErrSum / m.aimN : 0.0, m.aimN, jumpSummary().c_str());
        if (m.carN)
            logf("observe: remote car | %d frames, off its pose before placing avg %.2f m, max %.2f m, rose above it up to %.2f m | "
                 "driver in its seat %d%% (%d frames)",
                 m.carN, m.carErrSum / m.carN, m.carErrMax, m.carRiseMax, m.carDriverN ? m.carDriverIn * 100 / m.carDriverN : 0,
                 m.carDriverN);
    }
}

// ---- the script ---------------------------------------------------------------------------------
#include "freeroam.h"
#include "clothes.h"
#include "vehicles.h"
#include "crowd.h"
#include "daylight.h"
#include "people.h"
#include "police.h"
#include "chauffeur.h"
#include "marks.h"
#include "music.h"
#include "population.h"
#include "combatsync.h"
#include "probes.h"
#include "autoplace_game.h"
#include "gphone.h"
#include "radar_game.h"
#include "selftest_game.h"

void tickBody();
// A pass of ours over 500 ms: the game stood still for it (a copy being made waits up to 300 ticks).
// ped_lab=1 (test): 15 s into the world, a ped and a car made 2 m up beside us, then their height, air and speed
// every 250 ms (does the game's physics take them?), and the first 0x200 bytes of the ped, an ambient ped of the
// same model and our own, to compare.
struct LabState { int stage = 0; uint64_t start = 0, t = 0, last = 0; Ped ped; Vehicle car; uint64_t model = 0; };
LabState g_lab;
void labDump(const char* what, uintptr_t e) {
    if (!e) { logf("lab: %s: no pointer", what); return; }
    std::string s;
    char b[24];
    for (int off = 0; off < 0x200; off += 8) {
        uint64_t v = 0;
        if (!readU64(e + off, v)) { logf("lab: %s: unreadable at +%03X", what, off); return; }
        snprintf(b, sizeof b, "%016llX ", (unsigned long long)v);
        s += b;
        if ((off & 0x38) == 0x38) { logf("lab: %s +%03X %s", what, off - 0x38, s.c_str()); s.clear(); }
    }
}
void labLog(const char* what, Entity e) {
    if (!e.valid() || !ENTITY::DOES_ENTITY_EXIST(e)) { logf("lab: %s: none", what); return; }
    Vector3 c = ENTITY::GET_ENTITY_COORDS(e, FALSE);
    logf("lab: %s at %.2f %.2f %.2f above %.2f air %d speed %.2f coll-off %d vis %d", what, c.x, c.y, c.z,
         ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(e, FALSE), (int)ENTITY::IS_ENTITY_IN_AIR(e), ENTITY::GET_ENTITY_SPEED(e),
         (int)ENTITY::GET_ENTITY_COLLISION_DISABLED(e), (int)ENTITY::IS_ENTITY_VISIBLE(e));
}
uintptr_t labAmbient(uint64_t model, uintptr_t not1, uintptr_t not2) {
    for (uintptr_t e : poolEntries(3, 1024)) {
        if (e == not1 || e == not2) continue;
        uint64_t dyn = 0, key = 0;
        uint32_t idx = 0;
        if (!readU64(e + 0x20, dyn) || !dyn || !readU32(dyn + 0x5C, idx)) continue;
        uint64_t mi = modelInfoOf(idx);
        if (mi && readU64(mi + 0x60, key) && key == model) return e;
    }
    return 0;
}
void pedLab(Ped me, uint64_t now) {
    static const bool on = iniString("ped_lab", "0") == "1";
    if (!on || !me.valid()) return;
    // Variants of the create call's cells 4, 5, 6 (flags), 8 (per-call u64), 9, 10 (flag).
    struct V { const char* name; uint64_t c4, c5, c6, c8, c9, c10; };
    static const uint64_t k9 = static_cast<uint32_t>(-15793149);
    static V vs[] = {{"base", 1, 0, 1, 0, k9, 1},         {"c8rand", 1, 0, 1, 1, k9, 1},  {"f111", 1, 1, 1, 0, k9, 1},
                     {"f000", 0, 0, 0, 0, k9, 1},         {"f001", 0, 0, 1, 0, k9, 1},    {"f100", 1, 0, 0, 0, k9, 1},
                     {"f010", 0, 1, 0, 0, k9, 1},         {"c10off", 1, 0, 1, 0, k9, 0},  {"c9zero", 1, 0, 1, 0, 0, 1}};
    constexpr int kN = sizeof(vs) / sizeof(vs[0]);
    static Ped peds[kN];
    static int made = 0;
    LabState& L = g_lab;
    Vector3 mp = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    using SpawnCells = BOOL (*)(const uint64_t*, Ped*);
    static SpawnCells spawnCells = reinterpret_cast<SpawnCells>(GetProcAddress(GetModuleHandleA("ViceHook.dll"), "spawnPedCells"));
    if (L.stage == 0) {
        if (std::fabs(mp.x) < 1 && std::fabs(mp.y) < 1) return;
        if (!L.start) L.start = now;
        if (now - L.start < 15000) return;
        int used = 0, valid = 0;
        auto ms = poolModels(3, 1024, used, valid);
        uint64_t mine = modelOf(me);
        L.model = g_cfg.model;
        int best = 0;
        for (auto& m : ms)
            if (m.key != mine && m.count > best) best = m.count, L.model = m.key;
        logf("lab: start, me at %.2f %.2f %.2f, model %016llX (x%d), spawnPedCells %s", mp.x, mp.y, mp.z,
             (unsigned long long)L.model, best, spawnCells ? "found" : "MISSING");
        BOOL okc = spawnVehicle(g_cfg.carFallback, vec(mp.x - 6.0f, mp.y, mp.z + 0.5f), 0.0f, &L.car);
        logf("lab: spawnVehicle %d", (int)okc);
        L.stage = 1, L.t = now;
        return;
    }
    if (L.stage == 1) {
        if (made >= kN) { L.stage = 2, L.t = now; return; }
        if (now - L.t < 500 || !spawnCells) { if (!spawnCells) L.stage = 2; return; }
        V& v = vs[made];
        uint64_t c[13] = {L.model, 0, 0, 0, v.c4, v.c5, v.c6, 0, v.c8 ? __rdtsc() : 0, v.c9, v.c10, 0, 0};
        Vector3 at = vec(mp.x + 2.0f + 1.5f * made, mp.y + 2.0f, mp.z + 0.3f);
        memcpy(&c[1], &at, 16);
        BOOL ok = spawnCells(c, &peds[made]);
        logf("lab: variant %d %s: spawn %d", made, v.name, (int)ok);
        if (ok) ENTITY::SET_ENTITY_AS_MISSION_ENTITY(peds[made], TRUE, TRUE);
        ++made;
        L.t = nowMs();
        return;
    }
    if (L.stage == 2) {
        if (now - L.last >= 1000) {
            L.last = now;
            std::string line;
            char b[64];
            for (int i = 0; i < made; i++) {
                bool ex = peds[i].valid() && ENTITY::DOES_ENTITY_EXIST(peds[i]);
                snprintf(b, sizeof b, " %s:%s", vs[i].name, !ex ? "gone" : ENTITY::IS_ENTITY_VISIBLE(peds[i]) ? "VIS" : "hid");
                line += b;
            }
            bool cv = L.car.valid() && ENTITY::IS_ENTITY_VISIBLE(L.car);
            logf("lab: t+%llus car:%s%s", (unsigned long long)((now - L.t) / 1000), cv ? "VIS" : "hid", line.c_str());
        }
        if (now - L.t > 12000) {
            for (int i = 0; i < made; i++) labLog(vs[i].name, peds[i]);
            logf("lab: done");
            L.stage = 3;
        }
    }
}

// weapon_lab=1: how VI_GIVE_ITEM_TO_PED_ASYNC hands a ped a weapon (this build has no GIVE_WEAPON_TO_PED). Its handler
// (game+0x4A87F20) passes cells 0-1 (the ped), 2-7 (a 48-byte item: +0x10 u32 item hash, read when +0x14 is 0;
// +0x20 and +0x24 two u32 kept with it), 8 (u64) and 9 (int). One ped per guess, then a pistol put in hand; logs
// HAS_PED_GOT_WEAPON and IS_PED_ARMED each second.
uint64_t guardedGive(Ped ped, const uint64_t c[8], bool& ok) {
    __try {
        ok = true;
        return vh::invoke<uint64_t>(0xF6B90B9A3B4F8493ull, ped, c[0], c[1], c[2], c[3], c[4], c[5], c[6], static_cast<int>(c[7]));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
        return 0;
    }
}
// A give returns an async task that must be held until it is done: left unheld, the game reclaimed it while it ran
// and crashed reading through it (the crash log, 22:35: read 0x30008, rbx = the give's task 0x1A834C0000; the same
// "random" crash as 21:19, 21:37 and 21:50). ViceHook's holdTask pins it; taskSweep lets it go once done.
struct HeldTask { uint32_t handle; uint64_t since; };
std::vector<HeldTask> g_heldTasks;
using HoldTaskFn = BOOL (*)(uint64_t, uint32_t*);
using TaskStatusFn = int (*)(uint32_t);
using ReleaseTaskFn = BOOL (*)(uint32_t);
// Cell 9 of a give is the task TYPE token of the calling script program: the game's task builder (0x192D3C0)
// allocates the task by that token's type record with no check. VI:MP sent 0 (another type), so the give's result
// was written into a wrong-sized object and corrupted the script heap: the crashes at 21:19, 21:37, 21:50, 22:35,
// 22:41 and 22:46, seconds after a give, "even doing nothing". give_type (hex) is the give task's type hash, as
// ViceTrace.log shows it for the game's own call ("task type 0x..."); ViceHook's taskToken turns it into this
// program's token. Without it, no gives at all.
// The token is looked up again for every give, in the frame of the give: the program the task builder reads
// (TLS -> +0x1478 -> fn[4]) changes from frame to frame under our tick. A token taken once at start (44743, 23:01:
// 31552 was another type by then) was right for that frame only, and a later give with it built a wrong-type task:
// the 22:56 crash came on the third give, 90 s after the first two had worked.
uint64_t giveTypeHash() {
    // This build's give task type (ViceTrace, 2026-12-10, commit 81372f8) unless vimp.ini says another; without it
    // no copy ever held a gun (Jordan's vimp.ini had none: shots were heard, no gun seen, 2026-12-14).
    static const uint64_t hash = strtoull(
        iniString("give_type", getGameVersion() == 1794606036u ? "8DD851918FCDCCA4" : "").c_str(), nullptr, 16);
    return hash;
}
bool g_givesBroken = false;  // a give built a task of another type: no more gives this session
uint32_t giveToken() {
    using TaskTokenFn = uint32_t (*)(uint64_t);
    static TaskTokenFn fn = reinterpret_cast<TaskTokenFn>(GetProcAddress(GetModuleHandleA("ViceHook.dll"), "taskToken"));
    static bool logged = false;
    if (!logged) {
        logged = true;
        logf("gives: %s", !giveTypeHash() ? "off (no give_type)" : !fn ? "off (this ViceHook has no taskToken)" : "on, token looked up per give");
    }
    if (g_givesBroken || !fn || !giveTypeHash()) return 0;
    return fn(giveTypeHash());
}
uint64_t taskTypeAt(uint64_t task) {
    __try {
        if (task < 0x10000) return 0;
        uint64_t rec = *reinterpret_cast<uint64_t*>(task);
        if (rec < 0x10000) return 0;
        return *reinterpret_cast<uint64_t*>(rec + 0x10);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
uint64_t giveHeld(Ped ped, const uint64_t c0[8], bool& ok) {
    static HoldTaskFn hold = reinterpret_cast<HoldTaskFn>(GetProcAddress(GetModuleHandleA("ViceHook.dll"), "holdTask"));
    ok = false;
    uint32_t token = giveToken();
    if (!token) return 0;
    uint64_t c[8];
    memcpy(c, c0, sizeof(c));
    c[7] = token;
    uint64_t r = guardedGive(ped, c, ok);
    uint64_t type = ok ? taskTypeAt(r) : 0;
    static int addrLogs = 0;
    if (addrLogs++ < 10) logf("give: token %u, task at 0x%llX, type 0x%016llX%s", token, (unsigned long long)r, (unsigned long long)type,
                              type == giveTypeHash() ? " (right)" : "");
    if (ok && type != giveTypeHash()) {
        g_givesBroken = true;
        logf("give: WRONG task type 0x%016llX (want 0x%016llX): no more gives this session", (unsigned long long)type,
             (unsigned long long)giveTypeHash());
    }
    uint32_t h = 0;
    if (ok && r && hold && hold(r, &h) && h) g_heldTasks.push_back({h, nowMs()});
    else if (ok) logf("give: task 0x%llX not held (%s)", (unsigned long long)r, hold ? "holdTask refused it" : "this ViceHook has no holdTask");
    ok = ok && (h != 0 || !hold);
    return r;
}
void taskSweep(uint64_t now) {
    static TaskStatusFn status = reinterpret_cast<TaskStatusFn>(GetProcAddress(GetModuleHandleA("ViceHook.dll"), "taskStatus"));
    static ReleaseTaskFn release = reinterpret_cast<ReleaseTaskFn>(GetProcAddress(GetModuleHandleA("ViceHook.dll"), "releaseTask"));
    if (!status) return;
    (void)release;
    for (auto it = g_heldTasks.begin(); it != g_heldTasks.end();) {
        int st = status(it->handle);
        if (st == 5) {
            // Kept held for good (a small leak, one per gun given): letting the done task go crashed the game 50 ms
            // later (22:41, a read of 0x10000 in a game thread). Each bot is given its gun once a session.
            static int logged = 0;
            if (logged++ < 20) logf("give: task done after %llu ms, kept held", (unsigned long long)(now - it->since));
            it = g_heldTasks.erase(it);
        } else {
            // Still running (or unreadable): kept held; letting a running task go corrupts the heap.
            if (now - it->since > 60000 && now - it->since < 60100) logf("give: task still not done after 60 s (status %d): kept", st);
            ++it;
        }
    }
}
void weaponLab(Ped me, uint64_t now) {
    static const bool on = iniString("weapon_lab", "0") == "1";
    if (!on || !me.valid()) return;
    constexpr uint64_t H = 0x362C337E;  // the pistol the showcase bot holds
    struct V { const char* name; uint64_t c[8]; bool give; };
    static V vs[] = {{"none", {}, false},
                     {"h", {0, 0, H, 0, 0, 0, 0, 0}, true},
                     {"h-a100", {0, 0, H, 0, 100, 0, 0, 0}, true},
                     {"h-both", {H, 0, H, 0, 100, 0, 0, 0}, true},
                     {"h-a100x2", {0, 0, H, 0, 100, 100, 0, 0}, true},
                     {"h-c3", {0, H, H, 0, 100, 0, 0, 0}, true}};
    constexpr int kN = sizeof(vs) / sizeof(vs[0]);
    static Ped peds[kN];
    static int made = 0, given = 0;
    static uint64_t start = 0, t = 0, last = 0, handAt = 0;
    static int stage = 0;
    static uint64_t model = 0;
    using SpawnCells = BOOL (*)(const uint64_t*, Ped*);
    static SpawnCells spawnCells = reinterpret_cast<SpawnCells>(GetProcAddress(GetModuleHandleA("ViceHook.dll"), "spawnPedCells"));
    Vector3 mp = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    if (stage == 0) {
        if (std::fabs(mp.x) < 1 && std::fabs(mp.y) < 1) return;
        if (!start) start = now;
        if (now - start < 15000) return;
        int used = 0, valid = 0;
        auto ms = poolModels(3, 1024, used, valid);
        uint64_t mine = modelOf(me);
        model = g_cfg.model;
        int best = 0;
        for (auto& m : ms)
            if (m.key != mine && m.count > best) best = m.count, model = m.key;
        logf("wlab: start, model %016llX, spawnPedCells %s, me armed %d has %d", (unsigned long long)model, spawnCells ? "found" : "MISSING",
             (int)WEAPON::IS_PED_ARMED(me, 7), (int)WEAPON::HAS_PED_GOT_WEAPON(me, static_cast<Hash>(H), 0, FALSE));
        stage = spawnCells ? 1 : 4;
        t = now;
        return;
    }
    if (stage == 1) {
        if (made >= kN) { stage = 2, t = now; return; }
        if (now - t < 400) return;
        static const uint64_t k9 = static_cast<uint32_t>(-15793149);
        uint64_t c[13] = {model, 0, 0, 0, 0, 0, 1, 0, 0, k9, 1, 0, 0};
        Vector3 at = vec(mp.x + 2.0f + 1.2f * made, mp.y + 2.0f, mp.z + 0.3f);
        memcpy(&c[1], &at, 16);
        BOOL ok = spawnCells(c, &peds[made]);
        if (ok) ENTITY::SET_ENTITY_AS_MISSION_ENTITY(peds[made], TRUE, TRUE);
        logf("wlab: %d %s: spawn %d", made, vs[made].name, (int)ok);
        ++made;
        t = nowMs();
        return;
    }
    if (stage == 2) {  // the gives, one per frame
        if (given >= kN) { stage = 3, t = now, handAt = now + 2000; return; }
        V& v = vs[given];
        if (v.give && peds[given].valid()) {
            bool ok = false;
            uint64_t r = giveHeld(peds[given], v.c, ok);
            logf("wlab: %d %s: give -> 0x%llX%s", given, v.name, (unsigned long long)r, ok ? "" : " (CRASHED, guarded)");
        }
        ++given;
        return;
    }
    if (stage == 3) {
        if (handAt && now >= handAt) {
            handAt = 0;
            for (int i = 0; i < kN; i++)
                if (peds[i].valid()) guardedSetWeapon(peds[i], H);
            logf("wlab: pistol put in hand for all");
        }
        if (now - last >= 1000) {
            last = now;
            std::string line;
            char b[80];
            for (int i = 0; i < kN; i++) {
                bool ex = peds[i].valid() && ENTITY::DOES_ENTITY_EXIST(peds[i]);
                if (!ex) { snprintf(b, sizeof b, " %s:gone", vs[i].name); line += b; continue; }
                snprintf(b, sizeof b, " %s:has%d/arm%d", vs[i].name, (int)WEAPON::HAS_PED_GOT_WEAPON(peds[i], static_cast<Hash>(H), 0, FALSE),
                         (int)WEAPON::IS_PED_ARMED(peds[i], 7));
                line += b;
            }
            logf("wlab: t+%llus%s", (unsigned long long)((now - t) / 1000), line.c_str());
        }
        if (now - t > 10000) { logf("lab: done"); stage = 4; }
    }
}

// combat_lab=1: can a ped be told to shoot another one, and what is an entity reference? Three armed peds (A) are
// each told to fight an unarmed one (B) 8 m away, a different way each; per second: how many frames A shot, B's
// health, IS_PED_IN_COMBAT(A, B), and whether GET_CURRENT_TARGET_FOR_PED(A) is B.
bool guardedCombat(Ped a, Ped b, int variant) {
    __try {
        // Cell 6 is how long, in ms (the handler turns it into seconds, x0.001): 0 ended the fight at once (22:15).
        // -1 and 20000 gave no fight either (22:17); now cell 5 = 16 (GTA V's usual) and a registered target.
        // That started a walk (tasks 238 255 257) but no shot (22:19). Now p1, p2: walk on the spot while aiming at
        // B (cells 6-12: float, float, int, int, hash, entity; which int shoots is a guess).
        if (variant == 0) {
            TASK::TASK_COMBAT_PED(a, b, 0, 16, -1, 0);
        } else {
            Vector3 ap = ENTITY::GET_ENTITY_COORDS(a, FALSE), bp = ENTITY::GET_ENTITY_COORDS(b, FALSE);
            if (variant == 1) TASK::TASK_GO_TO_COORD_WHILE_AIMING_AT_COORD(a, ap, bp, 1.0f, 0.5f, 1, 0, 0, Entity{});
            else TASK::TASK_GO_TO_COORD_WHILE_AIMING_AT_COORD(a, ap, bp, 1.0f, 0.5f, 1, 1, 0xC6EE6B4Cu, b);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// combat_lab=2: does a ped on our side fight someone who attacks us? B0 (armed) attacks us; A0 and A1 are put in our
// relationship group and told TASK_COMBAT_HATED_TARGETS around us (two guesses at its ints), A2 joins our group.
bool guardedDefend(Ped me, Ped a, int variant) {
    __try {
        PED::SET_PED_RELATIONSHIP_GROUP_HASH(a, PED::GET_PED_RELATIONSHIP_GROUP_HASH(me));
        Vector3 mp = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        if (variant == 0) TASK::TASK_COMBAT_HATED_TARGETS(a, mp, 40.0f, 0, 0, 0, 0, 0.0f);
        if (variant == 1) TASK::TASK_COMBAT_HATED_TARGETS(a, mp, 40.0f, 0, 16, -1, 0, -1.0f);
        if (variant == 2) PED::SET_PED_AS_GROUP_MEMBER(a, PED::GET_PED_GROUP_INDEX(me));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedAimAt(Entity& out) {
    __try {
        return PLAYER::GET_ENTITY_PLAYER_IS_FREE_AIMING_AT(PLAYER::GET_PLAYER_INDEX(), reinterpret_cast<Any>(&out)) != FALSE;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// crew_lab=1: why crew bots don't fight. Once both are armed, a neutral ped B is made 10 m away and both bots are told
// TASK_COMBAT_PED(bot, B), the order the combat lab saw fire (A0: target B in 1 s, B 150 -> 49). bot1 has the remote
// peds' event block off, bot2 keeps it on. Logs each second: target, shots, B's health, active tasks.
void crewLab(Ped me, uint64_t now) {
    // crew_lab=2: B (armed) attacks us instead, and the bots are left to crewStep: do they find it (findAttacker) and
    // fight it? We are invincible meanwhile.
    static const std::string mode = iniString("crew_lab", "0");
    const bool on = mode == "1" || mode == "2", attack = mode == "2";
    if (!on || !me.valid()) return;
    static int stage = 0, shots[2] = {};
    static uint64_t t = 0, last = 0;
    static Ped B;
    static Remote* bot[2] = {};
    using SpawnCells = BOOL (*)(const uint64_t*, Ped*);
    static SpawnCells spawnCells = reinterpret_cast<SpawnCells>(GetProcAddress(GetModuleHandleA("ViceHook.dll"), "spawnPedCells"));
    constexpr uint64_t H = 0x362C337E;
    if (stage == 0) {
        int n = 0;
        for (auto& [id, rm] : g_remotes)
            if (rm.crew == 1 && rm.spawned && n < 2 && WEAPON::HAS_PED_GOT_WEAPON(rm.ped, static_cast<Hash>(H), 0, FALSE)) bot[n++] = &rm;
        if (n < 2) return;
        if (!t) { t = now; return; }
        if (now - t < 5000) return;
        Vector3 mp = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        int used = 0, valid = 0;
        auto ms = poolModels(3, 1024, used, valid);
        uint64_t mine = modelOf(me), model = g_cfg.model;
        int best = 0;
        for (auto& m : ms)
            if (m.key != mine && m.count > best) best = m.count, model = m.key;
        static const uint64_t k9 = static_cast<uint32_t>(-15793149);
        uint64_t c[13] = {model, 0, 0, 0, 0, 0, 1, 0, 0, k9, 1, 0, 0};
        Vector3 at = vec(mp.x, mp.y + 10.0f, mp.z + 0.3f);
        memcpy(&c[1], &at, 16);
        BOOL ok = spawnCells && spawnCells(c, &B);
        if (ok) ENTITY::SET_ENTITY_AS_MISSION_ENTITY(B, TRUE, TRUE);
        logf("crewlab: B made %d", (int)ok);
        stage = ok ? 1 : 9, t = now;
        if (!ok) logf("lab: done");
        if (ok && attack) {
            const uint64_t c2[8] = {0, 0, H, 0, 100, 0, 0, 0};
            bool gok = false;
            giveHeld(B, c2, gok);
            logf("crewlab: B given a pistol: %d", (int)gok);
        }
        return;
    }
    if (stage == 1 && attack) {
        if (now - t < 2500) return;
        ENTITY::SET_ENTITY_INVINCIBLE(me, TRUE);
        guardedSetWeapon(B, H);
        logf("crewlab: B told to attack us: %s", guardedFight(B, me) ? "given" : "CRASHED (guarded)");
        stage = 2, t = now;
        return;
    }
    if (stage == 1) {
        if (now - t < 1000) return;
        for (int k = 0; k < 2; k++) {
            bot[k]->crewLabHold = true;
            TASK::CLEAR_PED_TASKS(bot[k]->ped, FALSE, FALSE);
            guardedCrewEvents(bot[k]->ped, k == 0);
            guardedSetWeapon(bot[k]->ped, H);
            logf("crewlab: %s (events %s) told to fight B: %s", bot[k]->name.c_str(), k == 0 ? "unblocked" : "blocked",
                 guardedFight(bot[k]->ped, B) ? "given" : "CRASHED (guarded)");
        }
        stage = 2, t = now;
        return;
    }
    if (stage == 2) {
        for (int k = 0; k < 2; k++)
            if (PED::IS_PED_SHOOTING(bot[k]->ped)) ++shots[k];
        if (now - last >= 1000) {
            last = now;
            std::string line;
            char b[200];
            for (int k = 0; k < 2; k++) {
                Ped p = bot[k]->ped;
                Entity tg = PED::GET_CURRENT_TARGET_FOR_PED(p);
                std::string tasks;
                for (int i = 0; i < 600; ++i)
                    if (TASK::GET_IS_TASK_ACTIVE(p, i)) tasks += " " + std::to_string(i);
                Vector3 a = ENTITY::GET_ENTITY_COORDS(p, FALSE), bp = ENTITY::GET_ENTITY_COORDS(B, FALSE);
                snprintf(b, sizeof b, " | %s: %.1fm target %s shots %d combat %d holds 0x%llX tasks%s", bot[k]->name.c_str(),
                         std::hypot(a.x - bp.x, a.y - bp.y), tg == B ? "B" : (tg.valid() ? "other" : "none"), shots[k],
                         (int)PED::IS_PED_IN_COMBAT(p, B), (unsigned long long)currentWeapon(p), tasks.c_str());
                line += b;
            }
            logf("crewlab: t+%llus B hp %d dead %d, B targets us %d, fighting us %d%s", (unsigned long long)((now - t) / 1000),
                 ENTITY::GET_ENTITY_HEALTH(B), (int)ENTITY::IS_ENTITY_DEAD(B), (int)(PED::GET_CURRENT_TARGET_FOR_PED(B) == me),
                 PED::COUNT_PEDS_IN_COMBAT_WITH_TARGET(me, 0), line.c_str());
        }
        if (now - t > (attack ? 20000u : 15000u)) {
            if (attack) ENTITY::SET_ENTITY_INVINCIBLE(me, FALSE);
            for (int k = 0; k < 2; k++) {
                bot[k]->crewLabHold = false;
                guardedCrewEvents(bot[k]->ped, false);
                bot[k]->follow.lastIssued = 0;
            }
            logf("lab: done");
            stage = 9;
        }
    }
}
void combatLab(Ped me, uint64_t now) {
    static const std::string mode = iniString("combat_lab", "0");
    if ((mode != "1" && mode != "2") || !me.valid()) return;
    const bool defend = mode == "2";
    constexpr uint64_t H = 0x362C337E;
    constexpr int kP = 3;
    static Ped A[kP], B[kP];
    static int stage = 0, made = 0, shots[kP] = {};
    static uint64_t start = 0, t = 0, last = 0, model = 0;
    using SpawnCells = BOOL (*)(const uint64_t*, Ped*);
    static SpawnCells spawnCells = reinterpret_cast<SpawnCells>(GetProcAddress(GetModuleHandleA("ViceHook.dll"), "spawnPedCells"));
    Vector3 mp = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    if (stage == 0) {
        if (std::fabs(mp.x) < 1 && std::fabs(mp.y) < 1) return;
        if (!start) start = now;
        if (now - start < 15000) return;
        int used = 0, valid = 0;
        auto ms = poolModels(3, 1024, used, valid);
        uint64_t mine = modelOf(me);
        model = g_cfg.model;
        int best = 0;
        for (auto& m : ms)
            if (m.key != mine && m.count > best) best = m.count, model = m.key;
        auto pool = poolEntries(3, 1024);
        bool aIn = std::find(pool.begin(), pool.end(), static_cast<uintptr_t>(me.a)) != pool.end();
        bool bIn = std::find(pool.begin(), pool.end(), static_cast<uintptr_t>(me.b)) != pool.end();
        Entity aim;
        bool aiming = guardedAimAt(aim);
        logf("clab: start; me = {0x%llX, 0x%llX}, a in ped pool %d, b in ped pool %d (pool %zu, first 0x%llX); aim-at call %d",
             (unsigned long long)me.a, (unsigned long long)me.b, (int)aIn, (int)bIn, pool.size(),
             (unsigned long long)(pool.empty() ? 0 : pool[0]), (int)aiming);
        stage = spawnCells ? 1 : 9;
        t = now;
        return;
    }
    if (stage == 1) {  // spawn A0 B0 A1 B1 A2 B2
        if (made >= 2 * kP) { stage = 2, t = now; return; }
        if (now - t < 400) return;
        static const uint64_t k9 = static_cast<uint32_t>(-15793149);
        uint64_t c[13] = {model, 0, 0, 0, 0, 0, 1, 0, 0, k9, 1, 0, 0};
        int i = made / 2;
        bool isB = made % 2;
        Vector3 at = vec(mp.x + 3.0f + 5.0f * i, mp.y + 3.0f + (isB ? 8.0f : 0.0f), mp.z + 0.3f);
        memcpy(&c[1], &at, 16);
        Ped& p = isB ? B[i] : A[i];
        BOOL ok = spawnCells(c, &p);
        if (ok) ENTITY::SET_ENTITY_AS_MISSION_ENTITY(p, TRUE, TRUE);
        logf("clab: %c%d spawn %d {0x%llX, 0x%llX}", isB ? 'B' : 'A', i, (int)ok, (unsigned long long)p.a, (unsigned long long)p.b);
        ++made;
        t = nowMs();
        return;
    }
    if (stage == 2) {  // arm the A peds
        for (int i = 0; i < kP; i++) {
            bool ok = false;
            const uint64_t c[8] = {0, 0, H, 0, 100, 0, 0, 0};
            if (A[i].valid()) giveHeld(A[i], c, ok);
            if (defend && i == 0 && B[0].valid()) giveHeld(B[0], c, ok);
        }
        logf("clab: A peds given the pistol");
        stage = 3, t = now;
        return;
    }
    if (stage == 3) {
        if (now - t < 2500) return;
        if (defend) {
            guardedSetWeapon(B[0], H);
            bool ok = guardedCombat(B[0], me, 0);
            logf("clab: B0 told to attack us: %s", ok ? "given" : "CRASHED (guarded)");
        }
        for (int i = 0; i < kP; i++) {
            if (A[i].valid()) guardedSetWeapon(A[i], H);
            bool ok = A[i].valid() && B[i].valid() && (defend ? guardedDefend(me, A[i], i) : guardedCombat(A[i], B[i], i));
            logf("clab: pair %d: has gun %d, combat order %s", i, (int)WEAPON::HAS_PED_GOT_WEAPON(A[i], static_cast<Hash>(H), 0, FALSE),
                 ok ? "given" : "CRASHED (guarded)");
        }
        stage = 4, t = now;
        return;
    }
    if (stage == 4) {
        for (int i = 0; i < kP; i++)
            if (A[i].valid() && PED::IS_PED_SHOOTING(A[i])) ++shots[i];
        if (now - last >= 1000) {
            last = now;
            static std::string was[kP];
            for (int i = 0; i < kP; i++) {
                std::string on;
                for (int k = 0; k < 600; ++k)
                    if (TASK::GET_IS_TASK_ACTIVE(A[i], k)) on += " " + std::to_string(k);
                if (on != was[i]) logf("clab: A%d tasks:%s", i, on.c_str());
                was[i] = on;
            }
            std::string line;
            char b[200];
            for (int i = 0; i < kP; i++) {
                Entity tg = PED::GET_CURRENT_TARGET_FOR_PED(A[i]);
                Vector3 ap = ENTITY::GET_ENTITY_COORDS(A[i], FALSE), bp = ENTITY::GET_ENTITY_COORDS(B[i], FALSE);
                float dAB = std::hypot(ap.x - bp.x, ap.y - bp.y);
                snprintf(b, sizeof b, " p%d: %.1fm shot %d hpB %d dead %d combat %d target %s", i, dAB, shots[i], ENTITY::GET_ENTITY_HEALTH(B[i]),
                         (int)ENTITY::IS_ENTITY_DEAD(B[i]), (int)PED::IS_PED_IN_COMBAT(A[i], B[i]),
                         tg == B[i] ? "B" : (tg.valid() ? "other" : "none"));
                line += b;
            }
            if (defend) {
                Entity tb = PED::GET_CURRENT_TARGET_FOR_PED(B[0]);
                snprintf(b, sizeof b, " | B0 hp %d targets %s; me hp %d, damaged %d, in combat with me %d", ENTITY::GET_ENTITY_HEALTH(B[0]),
                         tb == me ? "ME" : (tb.valid() ? "other" : "none"), ENTITY::GET_ENTITY_HEALTH(me),
                         (int)ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ANY_PED(me), PED::COUNT_PEDS_IN_COMBAT_WITH_TARGET(me, 0));
                line += b;
                for (int i = 0; i < kP; i++) {
                    Entity ta = PED::GET_CURRENT_TARGET_FOR_PED(A[i]);
                    snprintf(b, sizeof b, " A%d->%s", i, ta == B[0] ? "B0" : (ta == me ? "ME" : (ta.valid() ? "other" : "none")));
                    line += b;
                }
            }
            logf("clab: t+%llus%s", (unsigned long long)((now - t) / 1000), line.c_str());
        }
        if (now - t > 14000) { logf("lab: done"); stage = 9; }
    }
}

// How smooth the game runs here and how much of it is ours, every 10 s: "perf: ..." (a friend's game was "not smooth
// with the mods", 2026-12-12, and the log could not say whose time it was). Our script runs once a frame.
void perf(double passMs) {
    static LARGE_INTEGER freq{}, last{}, since{};
    static int n = 0, slow = 0;
    static double sum = 0, most = 0, longest = 0;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq), last = since = t;
    double gap = static_cast<double>(t.QuadPart - last.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
    last = t;
    ++n;
    sum += passMs;
    most = std::max(most, passMs);
    longest = std::max(longest, gap);
    slow += gap > 100.0;
    static std::vector<float> gaps;
    gaps.push_back(static_cast<float>(gap));
    double span = static_cast<double>(t.QuadPart - since.QuadPart) / static_cast<double>(freq.QuadPart);
    if (span < 10.0) return;
    int copies = 0;
    for (auto& [id, rm] : g_remotes) copies += rm.spawned;
    // Gaps between our ticks (a frame, give or take), with their count: at 8 frames a second a 10 s p99 is the worst.
    std::sort(gaps.begin(), gaps.end());
    auto pct = [&](double q) { return gaps.empty() ? 0.0 : static_cast<double>(gaps[std::min(gaps.size() - 1, static_cast<size_t>(q * gaps.size()))]); };
    logf("perf: %.1f frames a second, longest %.0f ms, %d over 100 ms | gaps p50 %.0f p95 %.0f p99 %.0f ms of %d | our part %.2f ms a "
         "frame, most %.1f | %s, %d copies",
         n / span, longest, slow, pct(0.5), pct(0.95), pct(0.99), n, sum / n, most,
         !g_online ? "single player" : g_myId >= 0 ? "joined" : "joining", copies);
    std::string resources = "resmon: avg/max ms per frame";
    for (auto& row : scripts::resourceTimes(true)) resources += " | " + row;
    logf("%s", resources.c_str());
    // Where our part goes, as total ms over the window and the most at once (perfspan.h). Only once there is a crowd.
    using perfspan::Section;
    const std::pair<const char*, Section*> parts[] = {{"drive", &perfspan::g_drive}, {"look", &perfspan::g_look},
                                                      {"moods", &perfspan::g_moods}, {"host", &perfspan::g_hostStep},
                                                      {"hide", &perfspan::g_hideFar}, {"people", &perfspan::g_people},
                                                      {"sweep", &perfspan::g_sweep}, {"delete", &perfspan::g_delete}};
    if (copies || perfspan::g_look.n || perfspan::g_delete.n) {
        std::string line;
        char b[64];
        for (auto& [name, s] : parts) {
            snprintf(b, sizeof b, "%s%s %.0f/%.1f ms x%d", line.empty() ? "" : ", ", name, s->ms, s->most, s->n);
            line += b;
        }
        logf("perf parts (total/most, count): %s", line.c_str());
    }
    for (auto& [name, s] : parts) s->clear();
    gaps.clear();
    n = slow = 0;
    sum = most = longest = 0;
    since = t;
}

uint64_t g_prevTick = 0;
void tick() {
    LARGE_INTEGER p0, p1, pf;
    QueryPerformanceCounter(&p0);
    uint64_t t0 = nowMs();
    // Our own script stalled (the pause menu, a long load): the server's silence over that time is not its own.
    // Without this, coming back from the pause menu (55 s, 2026-12-11 10:36) rejoined us as a new player (id 1 -> 4);
    // the server kept us all along (the ping thread).
    if (g_prevTick && t0 - g_prevTick > 2000 && g_lastFromServer) {
        logf("our script stood still for %llu s: the server's silence over it is not counted", (unsigned long long)((t0 - g_prevTick) / 1000));
        g_lastFromServer += t0 - g_prevTick;
    }
    g_prevTick = t0;
    g_step = "";
    tickBody();
    uint64_t took = nowMs() - t0;
    if (took > 500) logf("pause: our pass took %llu ms (%s)", (unsigned long long)took, *g_step ? g_step : "-");
    QueryPerformanceCounter(&p1);
    QueryPerformanceFrequency(&pf);
    perf(static_cast<double>(p1.QuadPart - p0.QuadPart) * 1000.0 / static_cast<double>(pf.QuadPart));
}

// Join and Leave, from the settings menu.
void goOffline(Ped me) {
    if (g_myId >= 0)
        for (int i = 0; i < 3; ++i) sendMsg(Writer(BYE));  // one may be lost
    for (auto it = g_remotes.begin(); it != g_remotes.end();) {
        Remote& rm = it->second;
        if (it->first == kMirrorId) { ++it; continue; }
        // The car we sit in stays (as when its owner leaves, below).
        if (rm.kind == ENTITY_VEHICLE && rm.spawned && me.valid() && ENTITY::DOES_ENTITY_EXIST(rm.ped) &&
            vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE) == rm.ped) {  // GET_VEHICLE_PED_IS_USING
            rm.spawned = false;
            rm.ped = Ped{};
        }
        deletePed(rm);
        it = g_remotes.erase(it);
    }
    police::ignore(me, false, "we left");
    crowd::newSession();
    population::restore();
    clothes::newSession();
    garage::reset();
    emotes::reset();
    harvest::reset(); placed::reset();
    g_online = false;
    csync::leaveCombat();
    prompts::reset();
    g_myId = -1;
    g_refused.clear();
    g_lastFromServer = 0;
    g_relSend = RelSend{};
    g_relRecv = RelRecv{};
    logf("offline: we left the server");
}
void goOnline() {
    // A new socket: the server then sees a new player, even if it never heard us leave. openSocket keeps the old
    // one when it cannot make a new one.
    if (!openSocket()) {
        ui::notice("Multiplayer", "could not find " + g_cfg.server, kit::kDanger);
        return;
    }
    harvest::reset(); placed::reset();
    csync::leaveCombat();
    g_myId = -1;
    g_refused.clear();
    g_lastFromServer = g_lastHello = 0;
    g_relSend = RelSend{};
    g_relRecv = RelRecv{};
    g_online = true;
    logf("online: joining %s", g_cfg.server.c_str());
}

void tickBody() {
    uint64_t now = nowMs();
    Ped me = PLAYER::PLAYER_PED_ID();
    receiveAll(now);
    if (g_onlineAsk >= 0) {
        bool join = g_onlineAsk == 1;
        g_onlineAsk = -1;
        join ? goOnline() : goOffline(me);
    }
    if (g_cfg.dev && (tour::enabled || g_cfg.autoplace)) unattendedStart(me);
    freeroam::step(me, now);
    population::step(me, now);
    dayclock::step(me, now);
    garage::step(now);
    emotes::step(me, now);
    carStep(me);
    rideStep(me);
    noJackStep(me, nowMs());
    mapFriendsStep(now);
    csync::downFrame(me, now);
    csync::carryFrame(me, now);
    heist::step(me, now);
    prompts::step(me, now);
    { perfspan::Span span(perfspan::g_people); people::step(me, now); }
    police::step(me, now);
    csync::step(me, now);
    crowd::frame(me, now);
    { perfspan::Span span(perfspan::g_hideFar); crowd::hideFar(me, now); }
    chauffeur::step(me, now);
    marks::step(now);
    music::step(me, now);
    pedLab(me, now);
    weaponLab(me, now);
    taskSweep(now);
    static bool traceAsked = false;  // trace=PATTERN: ViceHook's call tracer into ViceTrace.log (finds give_type)
    if (!traceAsked) {
        traceAsked = true;
        std::string pat = iniString("trace", "");
        using TraceFn = BOOL (*)(const char*);
        auto fn = reinterpret_cast<TraceFn>(GetProcAddress(GetModuleHandleA("ViceHook.dll"), "vhTrace"));
        if (!pat.empty()) logf("trace %s: %s", pat.c_str(), !fn ? "this ViceHook has no vhTrace" : fn(pat.c_str()) ? "on" : "refused (see ViceHook.log)");
    }
    combatLab(me, now);
    crewLab(me, now);
    scripts::tick();
    if (g_resmon) {
        static uint64_t refresh = 0;
        static std::vector<std::string> rows;
        if (now >= refresh) {
            rows = scripts::resourceTimes(false);
            refresh = now + 500;
        }
        float y = 0.28f;
        drawText("Lua avg/max ms per frame", 0.012f, y, 0.017f, 0xFFDD88FFu, 0);
        for (auto& row : rows) drawText(row.c_str(), 0.012f, y += 0.023f, 0.017f, 0xFFFFFFFFu, 0);
    }
    if (g_cfg.dev) harvest::tick(me, now);
    voiceFrame(me, now, gameInFront());

    // The server dropped us (a long stall: a ped being made waits up to 300 frames) or restarted: join again.
    if (g_myId >= 0 && g_lastFromServer && now - g_lastFromServer > 8000) {
        logf("the server has sent nothing for %llu s: joining again", (unsigned long long)((now - g_lastFromServer) / 1000));
        for (auto it = g_remotes.begin(); it != g_remotes.end();) {
            if (it->first == kMirrorId) { ++it; continue; }
            deletePed(it->second);
            it = g_remotes.erase(it);
        }
        // Join again from a new socket, as Join does: the server may still hold the old session for up to 20 s
        // (it resets one that says HELLO again, but a newer server is not a given).
        goOnline();
    }
    if (g_online && g_myId < 0 && g_refused.empty() && now - g_lastHello >= 1000) {
        Writer w(HELLO);
        w.put<uint16_t>(kVersion);
        w.str(g_cfg.name);
        if (!g_installKey.empty() || !g_cfg.password.empty()) {  // after the name: an older server does not read it
            w.put<uint8_t>(static_cast<uint8_t>(g_installKey.size()));
            for (char c : g_installKey) w.put<uint8_t>(static_cast<uint8_t>(c));
        }
        if (!g_cfg.password.empty()) {  // then the server's password (sv_password), after the key
            size_t n = g_cfg.password.size() < 64 ? g_cfg.password.size() : 64;
            w.put<uint8_t>(static_cast<uint8_t>(n));
            for (size_t i = 0; i < n; i++) w.put<uint8_t>(static_cast<uint8_t>(g_cfg.password[i]));
        }
        sendMsg(w);
        g_lastHello = now;
    }
    if (me.valid() && now - g_lastPose >= 50) {
        Vector3 at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        Pose p;
        p.pos[0] = at.x;
        p.pos[1] = at.y;
        p.pos[2] = at.z;
        p.heading = ENTITY::GET_ENTITY_HEADING(me);
        if (g_prevPosT && now > g_prevPosT) {
            float dt = static_cast<float>(now - g_prevPosT) / 1000.0f;
            for (int k = 0; k < 3; ++k) p.vel[k] = (p.pos[k] - g_prevPos[k]) / dt;
            float s2 = p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1];
            if (s2 > 100.0f * 100.0f) p.vel[0] = p.vel[1] = p.vel[2] = 0;  // a teleport, not a speed
        }
        std::memcpy(g_prevPos, p.pos, sizeof g_prevPos);
        g_prevPosT = now;
        p.flags = stateFlags(me);
        bool jumped = (p.flags & F_JUMP) && !(g_lastLocalFlags & F_JUMP);
        g_lastLocalFlags = p.flags;
        if (g_myId >= 0) {
            Writer w(MOVE);
            w.put<uint16_t>(static_cast<uint16_t>(g_myId));
            w.put<uint32_t>(++g_seq);
            w.put<uint32_t>(g_clock.serverNow(now));
            w.pose(p);
            sendMsg(w);
        }
        g_lastPose = now;
        static uint64_t myModel = 0;
        if (!myModel || now % 5000 < 50) myModel = modelOf(me);
        // Our model (Jason, Lucia...), as a node: sent when it changes, and to each server we join.
        uint64_t model = g_cfg.sendRealModel && myModel ? myModel : g_cfg.model;
        if (g_myId >= 0 && model != g_sentModel) {
            Item it;
            it.kind = ITEM_NODE;
            it.net = static_cast<uint16_t>(g_myId);
            it.node = NODE_APPEARANCE;
            it.version = ++g_nodeVersion;
            it.data.resize(16, 0);
            std::memcpy(it.data.data(), &model, 8);
            g_relSend.push(it);
            g_sentModel = model;
        }
        // A jump is an event: the others play it at the moment it happened, on their timeline.
        if (jumped) {
            if (g_myId >= 0) {
                Item it;
                it.kind = ITEM_EVENT;
                it.net = static_cast<uint16_t>(g_myId);
                it.t = g_clock.serverNow(now);
                it.event = EVENT_JUMP;
                g_relSend.push(it);
            }
            auto mirror = g_remotes.find(kMirrorId);
            if (mirror != g_remotes.end()) mirror->second.events.push_back({static_cast<uint32_t>(now), EVENT_JUMP, {}});
        }
        sendStage2(me, now);
        { perfspan::Span span(perfspan::g_hostStep); crowd::hostStep(me, now); }
        recordPose(now, p, myModel);
        feedMirror(now, p, myModel);
    }
    if (me.valid()) probe(me, now);
    // The reliable lane: items due (new, or not acked in 200 ms), and our ack of what came in.
    if (g_myId >= 0) g_relSend.due(now, 32, [](const Writer& w) { sendMsg(w); });
    if (g_relRecv.ackDue) {
        sendMsg(g_relRecv.ack());
        g_relRecv.ackDue = false;
    }

    // Players who left, or the server stopped sending (out of range, or gone).
    {
    perfspan::Span sweepSpan(perfspan::g_sweep);
    for (auto it = g_remotes.begin(); it != g_remotes.end();) {
        Remote& rm = it->second;
        bool stale = it->first != kMirrorId && rm.lastSeen && now - rm.lastSeen > 5000;
        if (rm.left || stale) {
            if (stale && !rm.left && !rm.crowd) logf("player %u (%s): no news for 5 s, removed", it->first, rm.name.c_str());
            // A car whose owner left while we sit in it stays: deleting it under us would drop us on the road at
            // speed. It is a car of ours from here (sendStage2 claims it on the next tick).
            if (rm.kind == ENTITY_VEHICLE && rm.spawned && me.valid() && ENTITY::DOES_ENTITY_EXIST(rm.ped) &&
                vh::invoke<Entity>(0xE5D157829F6B52FEull, me, FALSE) == rm.ped) {  // GET_VEHICLE_PED_IS_USING
                logf("car %u: gone while we sit in it: it stays, ours now", it->first);
                ENTITY::SET_ENTITY_INVINCIBLE(rm.ped, FALSE);
                rm.spawned = false;
                rm.ped = Ped{};
            } else if (crowd::keptFor(it->first, rm)) {
                rm.spawned = false;
                rm.ped = Ped{};
            }
            deletePed(rm);
            csync::forget(it->first);
            it = g_remotes.erase(it);
        } else {
            ++it;
        }
    }
    }

    if (me.valid()) {
        // Spawning runs on crowd::spawnerMain (its own script fiber) so tick() never blocks 100-250 ms on spawnPed/spawnVehicle.
        perfspan::Span span(perfspan::g_drive);
        for (auto& [id, rm] : g_remotes) {
            if (!rm.spawned) continue;
            drive(id, rm, nowMs());
        }
    }

    // Diagnostics (hito 1): every 5 s, what the game says about us, the camera and each remote ped.
    static uint64_t lastDiag = 0;
    if (me.valid() && now - lastDiag >= 5000) {
        lastDiag = now;
        Vector3 mp = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        Vector3 cam, rot;
        float fov;
        camNow(cam, rot, fov);
        // The camera's angles and field of view too: with our head's place on screen they check the tags' projection.
        float msx = -1, msy = -1;
        Vector3 mhead = mp;
        mhead.z += g_cfg.tagHeight;
        worldToScreen(mhead, msx, msy);
        logf("diag: me %.1f %.1f %.1f visible %d onscreen %d alpha %d | cam %.1f %.1f %.1f rot %.2f %.2f %.2f fov %.1f | our tag point at %.2f %.2f",
             mp.x, mp.y, mp.z, (int)ENTITY::IS_ENTITY_VISIBLE(me), (int)ENTITY::IS_ENTITY_ON_SCREEN(me), ENTITY::GET_ENTITY_ALPHA(me),
             cam.x, cam.y, cam.z, rot.x, rot.y, rot.z, fov, msx, msy);
        for (auto& [id, rm] : g_remotes) {
            if (!rm.spawned || rm.crowd) continue;
            Vector3 pp = ENTITY::GET_ENTITY_COORDS(rm.ped, FALSE);
            float dx = pp.x - mp.x, dy = pp.y - mp.y, dz = pp.z - mp.z;
            float sx = -1, sy = -1;
            Vector3 head = pp;
            head.z += g_cfg.tagHeight;
            bool tag = worldToScreen(head, sx, sy);
            logf("diag: player %u (%s) ped %.1f %.1f %.1f, %.1f m from me, exists %d visible %d onscreen %d alpha %d dead %d, tag %d at %.2f %.2f",
                 id, rm.name.c_str(), pp.x, pp.y, pp.z, std::sqrt(dx * dx + dy * dy + dz * dz),
                 (int)ENTITY::DOES_ENTITY_EXIST(rm.ped), (int)ENTITY::IS_ENTITY_VISIBLE(rm.ped),
                 (int)ENTITY::IS_ENTITY_ON_SCREEN(rm.ped), ENTITY::GET_ENTITY_ALPHA(rm.ped),
                 (int)ENTITY::IS_ENTITY_DEAD(rm.ped), (int)tag, sx, sy);
            logf("diag: player %u model %016llX coll-loaded %d coll-off %d air %d above-ground %.2f", id,
                 (unsigned long long)modelOf(rm.ped), (int)ENTITY::HAS_COLLISION_LOADED_AROUND_ENTITY(rm.ped),
                 (int)ENTITY::GET_ENTITY_COLLISION_DISABLED(rm.ped), (int)ENTITY::IS_ENTITY_IN_AIR(rm.ped),
                 ENTITY::GET_ENTITY_HEIGHT_ABOVE_GROUND(rm.ped, FALSE));
        }
    }

    mirrorReport(now);
    if (g_cfg.autotest && me.valid()) autotestStep(me, now);
    if (g_cfg.topCam > 0 && me.valid()) topCamStep(me, now);
    if (g_cfg.observe && me.valid()) observeStep(me, now);
    if (me.valid()) {
        if (!PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE)) calibrate(me, now);
        drawDebug(me, now);
    }
    clothes::step(me, now);
    entsStep(me, now);
    if (g_cfg.dev) population::loudness(me, now);
    markStep(me);
    diagFrame(me, now);
    crowd::report(now);

    // Name tags, the player list and the connection badge (ui.h).
    ui::draw(me, me.valid(), now);
    heist::draw(me, now);  // robberies and the police (heist.h)
    marks::draw(me);
    // Voice, bottom right: are we talking, does the server pass it on, who else talks (voice_ui.h).
    voiceui::draw(now);
    // The settings menu (menu_key, F2) on top, and vimp.ini changes while playing (settings.h).
    settings::frame(now);
    interiors_rt::step(me, now);
    radar_rt::step(me, now);
    if (g_cfg.dev && g_cfg.pillarProbes) probes::step(me, now);
    if (g_cfg.dev) {
        if (tour::enabled) {
            runTour(me, now);
            return;
        }
        static bool autoplaceArmed = false;
        if (g_cfg.autoplace && unattendedReady(me) && !autoplaceArmed) {
            logf("selftest: in world");
            autoplaceArmed = true;
            autoplace::requestSweep();
        }
        autoplace::step(me, now);
        gphone::step(me, now);  // /gphone: the game's own phone, research (docs/GAME-PHONE.md)
    }
}

// What the scripts' rays may hit and what a hit is (scripts::Env::targets, scripts_target.cpp): boxes of a
// ped's and a car's rough size around their coordinates.
std::vector<scripts::Env::Target> scriptTargets() {
    std::vector<scripts::Env::Target> v;
    auto add = [&](Entity e, int type, int sid, int net) {
        if (!e.valid() || !ENTITY::DOES_ENTITY_EXIST(e)) return;
        Vector3 c = ENTITY::GET_ENTITY_COORDS(e, FALSE);
        scripts::Env::Target t{e, type, sid, net, {c.x, c.y, c.z}, ENTITY::GET_ENTITY_HEADING(e), {0.35f, 0.35f, 0.95f}};
        if (type == 2) t.half[0] = 1.0f, t.half[1] = 2.4f, t.half[2] = 0.8f;
        v.push_back(t);
    };
    add(PLAYER::PLAYER_PED_ID(), 1, g_myId, g_myId);
    for (auto& [local, mv] : g_myVehicles) add(mv.veh, 2, g_myId, mv.net);
    for (auto& [net, rm] : g_remotes) {
        if (net == kMirrorId || net >= 0xFF00 || !rm.spawned || rm.left) continue;
        bool car = rm.kind == ENTITY_VEHICLE;
        int sid = rm.kind == ENTITY_PLAYER ? net : (rm.crowd || rm.owner >= 0xFFFE ? -1 : rm.owner);
        add(rm.ped, car ? 2 : 1, sid, net);
    }
    return v;
}

void scriptMain() {
    loadSettings();
    setupActionMenuEnv();
    {
        scripts::Env env;
        env.emote = emotes::request;
        env.vehicle = garage::script;
        env.deleteVehicle = [](Entity car) {
            garage::eraseCar(car);
            return !ENTITY::DOES_ENTITY_EXIST(car);
        };
        env.outfit = clothes::scriptOutfit;
        env.sendBlob = [](uint8_t kind, const std::vector<uint8_t>& body) { sendBlob(kind, body); };
        env.log = [](const char* line) { logf("%s", line); };
        env.myServerId = []() { return g_myId; };
        env.myName = []() { return g_cfg.name; };
        env.remotes = []() {
            std::vector<scripts::Env::Remote> v;
            for (auto& [net, rm] : g_remotes)
                if (net != kMirrorId && rm.kind == ENTITY_PLAYER && !rm.left)
                    v.push_back({net, rm.name, rm.spawned ? rm.ped : Ped{}});
            return v;
        };
        env.camera = camForScripts;
        env.preview = placed::preview;
        env.targets = scriptTargets;
        scripts::init(env, g_dir);
        ::prompts_bridge::set(
            [](const ::prompts_bridge::Spec& s) { return prompts::add(s); },
            [](uint32_t id) { return prompts::remove(id); });
    }
    g_autojoin = iniString("autojoin", "1") != "0";
    g_online = g_autojoin;
    if (!g_autojoin) logf("offline: autojoin=0, waiting for Join in the settings menu");
    voiceStart();
    logf("VI:MP client up (ViceHook 0x%06X, game build stamp %u)", getHookVersion(), getGameVersion());
    if (getGameVersion() != 1794606036u) logf("warning: this is not game build 1.0.2.1; natives may not match");
    if (!openSocket()) {
        while (true) {
            drawText("VI:MP: could not open the network (see vimp.log)", 0.01f, 0.965f, 0.02f, 0xFF6060FFu, 0);
            WAIT(0);
        }
    }
    // Pings from a thread of our own: a frame that stalls the script (spawnPed waits up to 300 frames)
    // must not make the server drop us. A ping from a player it does not know only gets a pong.
    std::thread([] {
        while (g_keepAlive) {
            Sleep(1000);
            if (!g_online) continue;
            Writer w(PING);
            w.put<uint64_t>(nowMs());
            sendMsg(w);
        }
    }).detach();
    while (true) {
        tick();
        WAIT(0);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = module;
        DisableThreadLibraryCalls(module);
        scriptRegister(module, scriptMain);
        scriptRegister(module, crowd::spawnerMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_keepAlive = false;
        scriptUnregister(module);
        // Unloaded, not the game ending: our threads still run. Tell them to stop (no waiting under the loader lock;
        // voiceStart pinned the module, so their code stays mapped until they do).
        if (reserved == nullptr) {
            voice::stopDevicesSoon();
            phone::stop();
        }
        sendMsg(Writer(BYE));
        closeSocket();
        if (g_log) fclose(g_log);
    }
    return TRUE;
}
