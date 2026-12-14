// scripts_test: the client scripts (scripts.cpp) against a real vimp-server, with no game.
//
//   vimp-server --bind 127.0.0.1:7799 --cfg <server.cfg>
//   scripts_test [127.0.0.1:7799] [seconds 12] [command]
//
// One client: joins, says HELLO_SCRIPTS, gets the resources and runs their client scripts here,
// with natives answered by stubs (zeros; PlayerPedId a ped, GetEntityCoords a fixed place).
// Prints what the scripts log. Exit code 0 when resources started and no script error happened.
// With a command (nuifocus for testdata/nui): once the resources run, "/<command>" typed in chat must run
// the client script's RegisterCommand (scripts::command, as vimp.cpp's chat does) and print "<command> ran";
// unknown commands and lines without a slash must not.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstdio>
#include <cstring>

#include "main.h"
#include "scripts.h"
#include "target.h"
#include "voice.h"
#include "wire.h"

#pragma comment(lib, "ws2_32.lib")

using namespace wire;

// ---- native stubs (what ViceHook.dll gives in the game) ----
namespace {
uint64_t g_nativeId = 0;
uint64_t g_cells[16];
int g_nativeCalls = 0;
}  // namespace

VH_API void nativeInit(uint64_t id) {
    g_nativeId = id;
    ++g_nativeCalls;
}
VH_API void nativePush64(uint64_t) {}
VH_API uint64_t* nativeCall() {
    memset(g_cells, 0, sizeof g_cells);
    if (g_nativeId == 0x6471F11FF69D8A77ull) {  // PLAYER_PED_ID
        g_cells[0] = 0x1111;
        g_cells[1] = 0x2222;
    } else if (g_nativeId == 0x6C660BB25792A0F9ull) {  // GET_ENTITY_COORDS
        float v[4] = {-2349.1f, -5531.3f, 7.0f, 0};
        memcpy(g_cells, v, sizeof v);
    }
    return g_cells;
}
VH_API BOOL nativeExists(uint64_t) { return TRUE; }
VH_API void blockGameInput(uint32_t) {}  // nui.cpp holds the game's keys while a page has the focus

namespace {

SOCKET g_s = INVALID_SOCKET;
sockaddr_in g_server{};
int g_id = -1;
RelSend g_tx;
RelRecv g_rx;
std::vector<uint8_t> g_blob;
uint8_t g_blobKind = 0;
int g_errors = 0;
int g_blobs[8] = {};
int g_rels = 0;
// The chat command check (third argument).
std::string g_wantRan;
bool g_ran = false;

void send(const Writer& w) {
    sendto(g_s, reinterpret_cast<const char*>(w.b.data()), static_cast<int>(w.b.size()), 0,
           reinterpret_cast<const sockaddr*>(&g_server), sizeof g_server);
}

void sendBlob(uint8_t kind, const std::vector<uint8_t>& body) {
    size_t off = 0;
    do {
        size_t n = std::min(kMaxData, body.size() - off);
        Item it;
        it.kind = ITEM_BLOB;
        it.blobKind = kind;
        it.more = off + n < body.size() ? 1 : 0;
        it.data.assign(body.begin() + off, body.begin() + off + n);
        g_tx.push(it);
        off += n;
    } while (off < body.size());
}

void receive() {
    uint8_t buf[1500];
    for (;;) {
        int n = recv(g_s, reinterpret_cast<char*>(buf), sizeof buf, 0);
        if (n < 3) break;
        Reader r{buf + 3, static_cast<size_t>(n - 3)};
        switch (buf[2]) {
        case WELCOME: {
            uint16_t got = r.get<uint16_t>();
            if (r.ok && g_id < 0) {
                g_id = got;
                printf("welcome, id %d\n", g_id);
                sendBlob(1, {});  // HELLO_SCRIPTS
            }
            break;
        }
        case REFUSE:
            printf("refused: %s\n", r.str().c_str());
            exit(2);
        case REL: {
            uint32_t sq = r.get<uint32_t>();
            Item it = r.item();
            ++g_rels;
            if (!r.ok) { printf("bad REL item kind %u\n", it.kind); break; }
            for (const Item& got : g_rx.onRel(sq, std::move(it))) {
                if (got.kind != ITEM_BLOB) continue;
                if (g_blobKind != got.blobKind) {
                    g_blob.clear();
                    g_blobKind = got.blobKind;
                }
                g_blob.insert(g_blob.end(), got.data.begin(), got.data.end());
                if (!got.more) {
                    std::vector<uint8_t> body;
                    body.swap(g_blob);
                    g_blobKind = 0;
                    ++g_blobs[got.blobKind];
                    scripts::onBlob(got.blobKind, body);
                }
            }
            break;
        }
        case ACK: {
            uint32_t upto = r.get<uint32_t>(), mask = r.get<uint32_t>();
            if (r.ok) g_tx.onAck(upto, mask);
            break;
        }
        default: break;
        }
    }
}

}  // namespace

// ---- targeting maths (target.h): the name tags' projection and the fallback ray, no server ----
namespace {
int g_mathFails = 0;
void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_mathFails;
}
bool nearEq(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

int mathTests() {
    using namespace target;
    const float pi = 3.14159265f;
    float sx, sy;
    // Yaw 0 looks north (+y), the window 16:9, 60 degrees up and down.
    V3 cam{0, 0, 0};
    check(project({0, 10, 0}, cam, 0, 0, 60, 16.f / 9.f, sx, sy) && nearEq(sx, 0.5f) && nearEq(sy, 0.5f), "a point straight ahead is the middle");
    check(!project({0, -10, 0}, cam, 0, 0, 60, 16.f / 9.f, sx, sy), "a point behind is not on screen");
    check(!project({0, 0.1f, 0}, cam, 0, 0, 60, 16.f / 9.f, sx, sy), "nearer than 0.2 m is not on screen");
    // At the top edge of the view: tan(30) * 10 up.
    float top = std::tan(30.f * kDeg) * 10.f;
    check(project({0, 10, top * 0.999f}, cam, 0, 0, 60, 16.f / 9.f, sx, sy) && nearEq(sy, 0.0f, 2e-3f), "the top of the view is y 0");
    check(project({top * 16.f / 9.f * 0.5f, 10, 0}, cam, 0, 0, 60, 16.f / 9.f, sx, sy) && nearEq(sx, 0.75f), "right is +x when facing north, and the window's shape counts");
    // Yaw 90 degrees (counter-clockwise) looks west (-x).
    check(project({-10, 0, 0}, cam, pi / 2, 0, 60, 16.f / 9.f, sx, sy) && nearEq(sx, 0.5f) && nearEq(sy, 0.5f), "yaw 90 looks west");
    // Pitch up 15 degrees: a point level ahead sits below the middle, at 0.5 + 0.5 tan 15 / tan 30.
    check(project({0, 10, 0}, cam, 0, 15 * kDeg, 60, 16.f / 9.f, sx, sy) && nearEq(sx, 0.5f) &&
              nearEq(sy, 0.5f + 0.5f * std::tan(15 * kDeg) / std::tan(30 * kDeg)),
          "looking up puts a level point lower");
    check(project({0, 10, std::tan(30 * kDeg) * 10}, cam, 0, 30 * kDeg, 60, 16.f / 9.f, sx, sy) && nearEq(sx, 0.5f) && nearEq(sy, 0.5f),
          "pitch 30 looks along its own forward");
    V3 f = forward(0, 0);
    check(nearEq(f.x, 0) && nearEq(f.y, 1) && nearEq(f.z, 0), "forward(0, 0) is north");

    // The fallback ray: a car-sized box 10 m north, turned 0, then 90 degrees.
    Box car{{0, 10, 0}, {1.0f, 2.4f, 0.8f}, 0};
    float t;
    V3 n;
    check(rayBox({0, 0, 0}, {0, 1, 0}, 50, car, t, n) && nearEq(t, 7.6f) && nearEq(n.y, -1) && nearEq(n.x, 0), "a ray north meets the car's back at 7.6 m");
    check(!rayBox({0, 0, 0}, {0, 1, 0}, 5, car, t, n), "too short a ray does not reach it");
    check(!rayBox({0, 0, 0}, {0, -1, 0}, 50, car, t, n), "a ray away from it does not hit");
    check(!rayBox({1.5f, 0, 0}, {0, 1, 0}, 50, car, t, n), "a ray past its side misses");
    car.headingDeg = 90;  // now 4.8 m wide across x, 2 m along y
    check(rayBox({1.5f, 0, 0}, {0, 1, 0}, 50, car, t, n) && nearEq(t, 9.0f) && nearEq(n.y, -1, 1e-3f), "turned 90, the same ray meets its side at 9 m");
    check(rayBox({10, 10, 0}, {-1, 0, 0}, 50, car, t, n) && nearEq(t, 7.6f) && nearEq(n.x, 1, 1e-3f), "from the east it meets the front, normal east");
    Box ped{{0, 5, 0}, {0.35f, 0.35f, 0.95f}, 0};
    check(rayBox({0, 0, 1.5f}, V3{0, 5, -1.5f} * (1.f / len({0, 5, -1.5f})), 50, ped, t, n), "a ray down at a ped's chest hits it");
    check(!rayBox({0, 0, 3}, {0, 1, 0}, 50, ped, t, n), "a ray over its head misses");
    check(!rayBox({0, 5, 0}, {0, 1, 0}, 50, ped, t, n), "a ray from inside (our own ped) does not hit");
    // From the camera: project the hit point back, it is the middle of the screen.
    V3 camPos{0, -3, 1.2f};
    V3 dir = V3{0, 10, 0} - camPos;
    dir = dir * (1.f / len(dir));
    float yaw = std::atan2(-dir.x, dir.y), pitch = std::asin(dir.z);
    Box car2{{0, 10, 0}, {1.0f, 2.4f, 0.8f}, 0};
    V3 fw = forward(yaw, pitch);
    check(rayBox(camPos, fw, 50, car2, t, n), "the camera's ray at a car hits it");
    V3 hit = camPos + fw * t;
    check(project(hit, camPos, yaw, pitch, 50, 16.f / 9.f, sx, sy) && nearEq(sx, 0.5f) && nearEq(sy, 0.5f), "its hit is the middle of the screen");
    printf("targeting maths: %d failed\n", g_mathFails);
    return g_mathFails;
}
}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);  // a crash keeps what was printed
    if (mathTests() != 0) return 3;
    if (argc > 1 && strcmp(argv[1], "--math") == 0) return 0;
    std::string addr = argc > 1 ? argv[1] : "127.0.0.1:7799";
    int seconds = argc > 2 ? atoi(argv[2]) : 12;
    std::string cmd = argc > 3 ? argv[3] : "";
    if (!cmd.empty()) g_wantRan = cmd + " ran";
    int cmdFails = -1;  // not tried yet
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    g_s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    u_long nb = 1;
    ioctlsocket(g_s, FIONBIO, &nb);
    g_server.sin_family = AF_INET;
    size_t colon = addr.find(':');
    g_server.sin_port = htons(static_cast<u_short>(atoi(addr.c_str() + colon + 1)));
    inet_pton(AF_INET, addr.substr(0, colon).c_str(), &g_server.sin_addr);

    scripts::Env env;
    env.sendBlob = [](uint8_t kind, const std::vector<uint8_t>& body) { sendBlob(kind, body); };
    env.log = [](const char* line) {
        printf("%s\n", line);
        if (strstr(line, "script error")) ++g_errors;
        if (!g_wantRan.empty() && strstr(line, g_wantRan.c_str())) g_ran = true;
    };
    env.myServerId = []() { return g_id; };
    env.myName = []() { return std::string("scripts_test"); };
    env.remotes = []() { return std::vector<scripts::Env::Remote>{}; };
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    scripts::init(env, tmp);

    uint64_t start = GetTickCount64(), lastHello = 0, lastPing = 0;
    while (GetTickCount64() - start < static_cast<uint64_t>(seconds) * 1000) {
        uint64_t now = GetTickCount64();
        receive();
        if (g_id < 0 && now - lastHello >= 300) {
            Writer w(HELLO);
            w.put<uint16_t>(kVersion);
            w.str("scripts_test");
            send(w);
            lastHello = now;
        }
        if (now - lastPing >= 1000) {
            Writer w(PING);
            w.put<uint64_t>(now);
            send(w);
            lastPing = now;
        }
        scripts::tick();
        if (!cmd.empty() && cmdFails < 0 && scripts::running() > 0 && now - start >= 3000) {
            cmdFails = 0;
            auto expect = [&](bool ok, const char* what) {
                printf("chat command: %s: %s\n", ok ? "ok" : "FAIL", what);
                if (!ok) ++cmdFails;
            };
            expect(!scripts::command("/vimp_no_such_command"), "an unknown /command is not ours: it goes to the server");
            expect(!scripts::command(cmd), "a line without a slash is chat");
            expect(!scripts::command("/"), "a bare slash is chat");
            expect(!g_ran, "nothing ran yet");
            expect(scripts::command("/" + cmd + " now"), "the client script's /command runs here, not on the server");
            std::string upper = cmd;
            for (char& ch : upper) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
            expect(scripts::command("/" + upper), "in any case, as FiveM");
            expect(g_ran, "its Lua function ran");
        }
        if (g_id >= 0) g_tx.due(now, 32, [](const Writer& w) { send(w); });
        if (g_rx.ackDue) {
            send(g_rx.ack());
            g_rx.ackDue = false;
        }
        static uint64_t lastStat = 0;
        if (now - lastStat >= 1000) {
            lastStat = now;
            printf("t=%llus rel=%d blobs: event %d file %d start %d state %d convar %d\n", (unsigned long long)((now - start) / 1000), g_rels,
                   g_blobs[2], g_blobs[3], g_blobs[4], g_blobs[6], g_blobs[7]);
        }
        Sleep(16);
    }
    {
        const voice::Scripted& v = voice::scripted();
        printf("voice from scripts: %s, channel %d, %zu listened, target %s (%zu channels, %zu players), heard at %.1f m\n",
               v.active ? "set" : "not set", v.channel, v.listens.size(), v.hasTarget ? "set" : "none",
               v.targetChannels.size(), v.targetPlayers.size(), v.proximity);
    }
    send(Writer(BYE));
    printf("resources running: %zu, natives called: %d, script errors: %d\n", scripts::running(), g_nativeCalls, g_errors);
    if (!cmd.empty()) printf("chat command /%s: %s\n", cmd.c_str(), cmdFails == 0 ? "ok" : cmdFails < 0 ? "never tried (no resource ran)" : "FAILED");
    int code = scripts::running() > 0 && g_errors == 0 && (cmd.empty() || cmdFails == 0) ? 0 : 1;
    // Not a return: nui.cpp's pipe thread (detached; in the game it lives as long as the process) would still run
    // while the statics are destroyed, and the test crashed there with a page loaded (testdata/nui).
    fflush(stdout);
    ExitProcess(static_cast<UINT>(code));
}
