// Our own music in a car (docs/MUSIC.md), from our phone or this PC: when it is heard, and how the others' sounds to us.
// - Only sitting in a car, with the car's own radio off: the radio always wins, for each player by their own.
// - One player's music a car: who plays already keeps it; two at once, the lower player number.
// - In the same car it is heard in full; from outside muffled, fading out over kFarM.
//
// Included inside vimp.cpp's namespace, after marks.h. In vimp.log: "music: ...", "phone: ..." and "pc music: ...".
#pragma once

namespace music {

constexpr float kFarM = 35.0f;  // the server sends it within 45 (MUSIC_RANGE)
int g_started = phone::NONE;
bool g_inCar = false;
bool g_radioPlaying = false;

std::string command(phone::Command cmd) {
    if (!g_inCar) return "Get in a car first";
    if (!g_cfg.myMusic) return "Choose My music first";
    if (g_cfg.musicFrom < phone::PC) return "Choose a PC music source";
    if (g_radioPlaying) return "Turn the car radio off to hear your music";
    if (g_cfg.musicFrom != g_started || !g_voice.musicOn) return "Music is waiting";
    if (!phone::request(cmd)) return "Start a song on this PC";
    return "Sent to music app";
}

template <typename... Args>
int radioRead(uint64_t id, Args... args) {
    if (!nativeExists(id)) return -1;
    return heist::guardedInt([&] { return vh::invoke<int>(id, args...); }, -1);
}

// `playing`: it is on, or may be; not only waited for after getting in.
bool radioOn(Entity car, uint64_t now, bool& playing) {
    playing = false;
    static Entity previous;
    static carradio::Gate gate;
    static carradio::Doubt doubt;
    static std::vector<int> last;
    bool changed = previous != car;
    previous = car;
    if (!car.valid()) {
        if (changed) logf("music: radio left car");
        return false;
    }
    // Build 1.0.2.1: the direct lookup at 4C083B0 can miss. 4C07F20
    // resolves the same fallback as the station getter and checks its
    // enable byte (true) or also asks the radio's playback method (false).
    constexpr uint64_t resolved = 0x53342055DCF38688ull;
    carradio::Sample s{radioRead(0x5B3F2FC4B516FABCull), radioRead(resolved, TRUE),
                       radioRead(resolved, FALSE), radioRead(0xB5DEB19A5EAE58C6ull),
                       radioRead(0x3F95236C1750883Bull)};
    bool block = gate.blocked(s, changed, now);
    playing = doubt.playing(s, changed, now);
    int source = radioRead(0x94CF96E6CE45C1FDull);
    int genre = radioRead(0x0329D4DB2FC4C2D5ull);
    int name = s.station >= 0 && s.station < 255 ? radioRead(0xFB9357464D7135EAull, s.station) : -1;
    int equipped = radioRead(0x0045375EEF69681Dull);
    std::vector<int> readings{s.direct, s.enabled, s.playing, s.tuning, s.station, source, genre, name, equipped, block};
    if (changed || readings != last) {
        const char* state = !s.readable() ? "unknown" : s.active() ? "on" : block ? "settling" : "off";
        logf("music: radio %s%s direct=%d enabled=%d playing=%d tuning=%d station=%d source=%08X genre=%08X name=%08X equipped=%d sent=%u",
             state, changed ? " (new car)" : "", s.direct, s.enabled, s.playing, s.tuning, s.station,
             unsigned(source), unsigned(genre), unsigned(name), equipped, g_voice.musicSent.load());
        last = std::move(readings);
    }
    return block;
}
Entity carOf(Ped p) {
    if (!p.valid() || !PED::IS_PED_IN_ANY_VEHICLE(p, FALSE, FALSE, FALSE)) return Entity{};
    return vh::invoke<Entity>(0xE5D157829F6B52FEull, p, FALSE);  // GET_VEHICLE_PED_IS_USING
}

void flushMusic() {
    // Made on the music's own thread, sent from here: the connection is this thread's.
    static int as = -1;
    for (auto& m : g_voice.takeMusic()) {
        if (g_myId < 0 || as != g_myId || !g_voice.musicOn) continue;  // made for a connection that is gone
        Writer w(voice::kMusic);
        w.b = std::move(m);
        sendMsg(w);
        ++g_voice.musicSent;
    }
    as = g_myId;
}

void step(Ped me, uint64_t now) {
    static uint64_t next = 0, sayAt = 0;
    static int was = -1;
    static bool previousChoice = true;
    static bool warnedRadio = false, warnedBrowser = false;
    phone::alive();
    if (now < next && g_cfg.musicFrom == g_started && previousChoice == g_cfg.myMusic) return flushMusic();
    previousChoice = g_cfg.myMusic;
    next = now + 100;
    if (g_cfg.musicFrom != g_started) {
        g_voice.musicOn = false;
        g_voice.takeMusic();
        phone::stop();
        warnedBrowser = false;
        g_started = g_cfg.musicFrom;
        was = -1;
        logf("music: ours comes from %s", g_started == phone::PHONE ? "the phone" : g_started == phone::PC ? "this PC's music program" : g_started == phone::PC_BROWSER ? "this PC's music program or browser" : "nowhere (off)");
        if (g_started)
            phone::start(static_cast<phone::Source>(g_started), [](const int16_t* s, uint64_t t) { g_voice.captureMusic(s, t); }, [](const char* l) { logf("%s", l); },
                         iniString(g_started == phone::PHONE ? "music_device" : "music_app", ""));
    }
    g_voice.musicVolume = g_cfg.musicVolume;
    Entity car = me.valid() && g_myId >= 0 ? carOf(me) : Entity{};
    std::vector<uint16_t> theirs = g_voice.musicians(now);
    bool playing = false, radio = radioOn(g_started || !theirs.empty() ? car : Entity{}, now, playing);
    g_inCar = car.valid();
    g_radioPlaying = playing;
    bool needsOff = g_started && g_cfg.myMusic && playing;
    if (needsOff && !warnedRadio) ui::notice("My music", "Turn the car radio off to hear your music", kit::kIce);
    warnedRadio = needsOff;
    auto sourceState = phone::state();
    if (sourceState == phone::READY || sourceState == phone::NOTHING) warnedBrowser = false;
    if (g_started == phone::PC && sourceState == phone::BROWSER_ONLY && !warnedBrowser) {
        ui::notice("Browser detected", "Choose Music app or browser in Voice", kit::kIce);
        warnedBrowser = true;
    }
    bool sending = g_voice.lastMusicSent() + 1000 > now, other = false;

    Vector3 mine = me.valid() ? ENTITY::GET_ENTITY_COORDS(me, FALSE) : Vector3{};
    float yaw = camYawRad();
    for (uint16_t id : theirs) {
        voice::Placement p;
        p.gain = 0;
        auto f = g_remotes.find(id);
        if (me.valid() && f != g_remotes.end() && f->second.spawned && ENTITY::DOES_ENTITY_EXIST(f->second.ped)) {
            if (car.valid() && carOf(f->second.ped) == car) {
                other = other || !sending || id < g_myId;
                p.gain = radio || !g_cfg.myMusic ? 0.0f : 1.0f;
            } else {
                Vector3 at = ENTITY::GET_ENTITY_COORDS(f->second.ped, FALSE);
                float dx = at.x - mine.x, dy = at.y - mine.y, dz = at.z - mine.z, d = std::sqrt(dx * dx + dy * dy + dz * dz);
                float close = std::clamp(1.0f - d / kFarM, 0.0f, 1.0f);
                p.gain = 0.7f * close * close * (car.valid() ? 0.5f : 1.0f);
                p.muffled = true;
                if (d > 1.0f) p.pan = 0.7f * (dx * std::cos(yaw) + dy * std::sin(yaw)) / d;
            }
        }
        g_voice.placeMusic(id, p);
    }
    auto output = carradio::output(g_cfg.myMusic, car.valid(), radio, playing, other);
    bool on = g_started && output.send;
    if (g_started && was != static_cast<int>(on)) {
        was = on;
        logf("music: ours is %s", on ? "heard in this car"
                                       : !car.valid() ? "silent: not in a car" : !g_cfg.myMusic ? "silent: game radio selected"
                                       : radio ? "silent: waiting for radio off" : "silent: another player is playing");
    }
    phone::silence(!on, output.pause && g_started);
    g_voice.musicOn = on;
    auto message = phone::takeNotice();
    if (on && !message.empty() && ui::s.notices) {
        if (message.size() > 80) {
            size_t end = 77;
            while (end && (message[end] & 0xC0) == 0x80) --end;
            message = message.substr(0, end) + "...";
        }
        kit::notify("My music", message, kit::kIce);
    }
    flushMusic();
    if (now - sayAt >= 10000 && (on || !theirs.empty())) {
        sayAt = now;
        logf("music: %u frames sent, %u of others' played", g_voice.musicSent.load(), g_voice.musicPlayed.load());
    }
}

}  // namespace music
