// music_record: what a friend in our car hears of our music (docs/MUSIC.md), as a WAV file. It joins the server as a
// player who listens, stays near whoever drives, and decodes what arrives with the mod's own code (voice.cpp).
//
//   music_record out.wav [127.0.0.1:7788] [seconds 60]
//   music_record --tone 127.0.0.1:7799 [seconds]     a stand-in for the game, for a test: 440 Hz left, 660 right
//
// It proves what is sent, relayed and decoded; not that another game plays it. The others see a player "Recorder", who
// stands 30 m under the car. A server with a password refuses it.
// Exit code 0 when music was recorded.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmsystem.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "voice.h"
#include "wire.h"

#pragma comment(lib, "ws2_32.lib")

using namespace wire;

namespace {

constexpr uint8_t kInVehicle = 1 << 5;  // F_VEHICLE
constexpr float kUnder = 30.f;          // the server sends music 45 m far

sockaddr_in g_server{};

struct Other {
    uint8_t kind = 0;
    std::string name;
    Pose pose;
    uint64_t seen = 0;
};

struct Client {
    SOCKET s = INVALID_SOCKET;
    int id = -1;
    int musician = -1;
    uint32_t seq = 0, received = 0;
    std::string refused;
    std::map<uint16_t, Other> others;
    RelRecv rx;

    void send(const Writer& w) { send(w.b); }
    void send(const std::vector<uint8_t>& b) {
        sendto(s, reinterpret_cast<const char*>(b.data()), static_cast<int>(b.size()), 0, reinterpret_cast<const sockaddr*>(&g_server), sizeof g_server);
    }
    bool join(const char* name) {
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        id = -1, seq = 0, others.clear(), rx = RelRecv{};
        for (int i = 0; i < 15 && id < 0 && refused.empty(); ++i) {
            Writer w(HELLO);
            w.put<uint16_t>(kVersion);
            w.str(name);
            send(w);
            Sleep(200);
            receive(nullptr, GetTickCount64());
        }
        return id >= 0;
    }
    void leave() {
        send(Writer(BYE));
        closesocket(s);
    }
    void receive(voice::Core* core, uint64_t now) {
        uint8_t buf[1500];
        for (;;) {
            int n = recv(s, reinterpret_cast<char*>(buf), sizeof buf, 0);
            if (n == SOCKET_ERROR && WSAGetLastError() == WSAECONNRESET) continue;  // no server there (yet)
            if (n < 3) break;
            Reader r{buf + 3, static_cast<size_t>(n - 3)};
            if (buf[2] == WELCOME && id < 0) {
                id = r.get<uint16_t>();
            } else if (buf[2] == REFUSE) {
                refused = r.str();
                if (refused.empty()) refused = "refused";
            } else if (buf[2] == SNAPSHOT) {
                r.get<uint32_t>();
                int count = r.get<uint8_t>();
                for (int i = 0; i < count && r.ok; ++i) {
                    uint16_t net = r.get<uint16_t>();
                    r.get<uint32_t>();
                    Pose p = r.pose();
                    if (r.ok) others[net].pose = p, others[net].seen = now;
                }
            } else if (buf[2] == REL) {
                uint32_t sq = r.get<uint32_t>();
                Item it = r.item();
                if (!r.ok) continue;
                for (const Item& got : rx.onRel(sq, it)) {
                    if (got.kind == ITEM_ENTITY) others[got.net].kind = got.entityKind;
                    if (got.kind == ITEM_GONE) others.erase(got.net);
                    if (got.kind == ITEM_NODE && got.node == NODE_IDENTITY) others[got.net].name.assign(got.data.begin(), got.data.end());
                }
            } else if (buf[2] == voice::kMusicFrom && core) {
                uint16_t from = r.get<uint16_t>(), sq = r.get<uint16_t>();
                std::vector<uint8_t> d = r.bytes();
                if (!r.ok || (musician >= 0 && from != musician)) continue;
                musician = from;
                ++received;
                core->onMusic(from, sq, d.data(), d.size(), now);
            }
        }
        if (rx.ackDue) send(rx.ack()), rx.ackDue = false;
    }
    void move(const float* at, float under, uint8_t flags) {
        Writer w(MOVE);
        w.put<uint16_t>(static_cast<uint16_t>(id));
        w.put<uint32_t>(++seq);
        w.put<uint32_t>(0);
        Pose p{};
        p.pos[0] = at[0], p.pos[1] = at[1], p.pos[2] = at[2] - under;
        p.flags = flags;
        w.pose(p);
        send(w);
    }
    // Whom to stay near: who plays music, else a player in a car (Rosa, the test player, has none).
    const Other* driver(uint64_t now) {
        for (auto& [net, o] : others) {
            if (o.kind != ENTITY_PLAYER || now - o.seen > 1000) continue;
            if (musician >= 0 ? net == musician : (o.pose.flags & kInVehicle) && o.name != "Rosa") return &o;
        }
        return nullptr;
    }
};

// Calls `step` every 20 ms of real time, however coarse Sleep is, until it says false.
template <typename F> void everyFrame(F step) {
    LARGE_INTEGER f, t0, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (int64_t n = 0;; ++n) {
        for (;;) {
            QueryPerformanceCounter(&t);
            if ((t.QuadPart - t0.QuadPart) * 50 >= n * f.QuadPart) break;
            Sleep(1);
        }
        if (!step()) return;
    }
}

int tone(int seconds) {
    Client c;
    voice::Core core;
    if (!c.join("Tone")) return printf("no answer\n"), 1;
    core.musicOn = true;
    const double w = 2 * 3.14159265358979 / voice::kRate;
    double t = 0;
    int n = 0;
    everyFrame([&] {
        uint64_t now = GetTickCount64();
        c.receive(nullptr, now);
        float at[3] = {n * 0.5f, -5531.f, 7.f};  // 25 m/s
        if (n % 3 == 0) c.move(at, 0, kInVehicle);
        int16_t song[voice::kFrame * 2];
        for (int i = 0; i < voice::kFrame; ++i, ++t) {
            song[2 * i] = static_cast<int16_t>(9000 * std::sin(w * 440 * t));
            song[2 * i + 1] = static_cast<int16_t>(9000 * std::sin(w * 660 * t));
        }
        core.captureMusic(song, now);
        for (auto& m : core.takeMusic()) c.send(m);
        return ++n < seconds * 50;
    });
    c.leave();
    return 0;
}

bool save(const char* path, const std::vector<int16_t>& pcm) {
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") || !f) return false;
    uint32_t bytes = static_cast<uint32_t>(pcm.size() * 2), riff = 36 + bytes, sixteen = 16, rate = voice::kRate, perS = voice::kRate * 4;
    uint16_t one = 1, two = 2, block = 4, bits = 16;
    fwrite("RIFF", 1, 4, f), fwrite(&riff, 4, 1, f), fwrite("WAVEfmt ", 1, 8, f), fwrite(&sixteen, 4, 1, f);
    fwrite(&one, 2, 1, f), fwrite(&two, 2, 1, f), fwrite(&rate, 4, 1, f), fwrite(&perS, 4, 1, f), fwrite(&block, 2, 1, f), fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f), fwrite(&bytes, 4, 1, f);
    bool ok = fwrite(pcm.data(), 2, pcm.size(), f) == pcm.size();
    return fclose(f) == 0 && ok;
}

int record(const char* path, int seconds) {
    Client c;
    voice::Core core;
    if (!c.join("Recorder")) {
        printf(c.refused.empty() ? "No server answers. Start the game first.\n" : "The server said no: %s\n", c.refused.c_str());
        return 1;
    }
    printf("Joined. Get in a car, turn its radio off and play your song.\n");
    std::vector<int16_t> pcm;
    const uint64_t start = GetTickCount64();
    uint64_t seen = start;
    bool began = false, placed = false, lost = false;
    int n = 0;
    everyFrame([&] {
        uint64_t now = GetTickCount64();
        c.receive(&core, now);
        if (const Other* o = c.driver(now)) {
            seen = now;
            if (n % 3 == 0) c.move(o->pose.pos, kUnder, 0), placed = true;
        } else if (!placed && n % 50 == 0) {
            Writer w(PING);  // the server drops who says nothing for 20 s
            w.put<uint64_t>(now);
            c.send(w);
        } else if (placed && now - seen > 3000) {  // too far away to see them (a teleport): only who joins anew sees everyone
            c.leave();
            c.musician = -1, placed = false, seen = now;
            if (!c.join("Recorder")) return lost = true, false;
        }
        ++n;
        int16_t out[voice::kFrame * 2];
        core.mix(out, now);
        if (!began && core.musicPlayed > 0) began = true, printf("Recording %d seconds...\n", seconds);
        if (began) pcm.insert(pcm.end(), out, out + voice::kFrame * 2);
        if (!began && now - start > 300000) return false;
        return pcm.size() < static_cast<size_t>(seconds) * voice::kRate * 2;
    });
    c.leave();
    if (lost) printf("The server is gone.\n");
    if (!began) return printf("No music came in 5 minutes.\n"), 1;

    int peak = 0, quiet = 0, blocks = 0;
    double sum = 0;
    for (size_t b = 0; b + voice::kFrame * 2 <= pcm.size(); b += voice::kFrame * 2, ++blocks) {
        int top = 0;
        for (size_t i = b; i < b + voice::kFrame * 2; ++i) top = std::max(top, std::abs(static_cast<int>(pcm[i]))), sum += static_cast<double>(pcm[i]) * pcm[i];
        peak = std::max(peak, top), quiet += top < 30;
    }
    if (!save(path, pcm)) return printf("Cannot write %s\n", path), 1;
    printf("Saved %s\n", path);
    printf("%.1f s, %u frames came, %u missing and made up, %.1f s silent, loudest %d%%, average level %.0f\n", blocks / 50.0, c.received,
           core.framesLost.load(), quiet / 50.0, peak * 100 / 32767, std::sqrt(sum / pcm.size()));
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) return printf("music_record out.wav [server] [seconds]\n"), 2;
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    timeBeginPeriod(1);
    std::string at = argc > 2 ? argv[2] : "127.0.0.1:7788";
    size_t colon = at.find(':');
    g_server.sin_family = AF_INET;
    g_server.sin_port = htons(static_cast<u_short>(colon == std::string::npos ? 7788 : std::atoi(at.c_str() + colon + 1)));
    if (inet_pton(AF_INET, at.substr(0, colon).c_str(), &g_server.sin_addr) != 1) return printf("server: an address like 127.0.0.1:7788\n"), 2;
    int seconds = argc > 3 ? std::clamp(std::atoi(argv[3]), 1, 600) : 60;
    return !strcmp(argv[1], "--tone") ? tone(seconds) : record(argv[1], seconds);
}
