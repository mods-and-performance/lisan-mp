// Local time of day for players sharing streets. Node 13 rides the normal
// player snapshot, including its most recent value when someone enters range.
#pragma once

namespace dayclock {

bool set(int value) {
    __try {
        CLOCK::SET_CLOCK_TIME(value / 3600, value / 60 % 60, value % 60, FALSE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int read() {
    __try {
        int h = CLOCK::GET_CLOCK_HOURS();
        int m = CLOCK::GET_CLOCK_MINUTES();
        return worldsync::seconds(h, m, CLOCK::GET_CLOCK_SECONDS());
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

void step(Ped me, uint64_t now) {
    static const bool enabled = iniString("sync_clock", "1") != "0" &&
        nativeExists(0x3D4E6E6637D30DF7ull) && nativeExists(0x47DC2440B1E9DDCEull) &&
        nativeExists(0x9D4A0F7F49EFE541ull) && nativeExists(0x04D21127C5AD3A60ull);
    static worldsync::Clock clock;
    static int joined = -1, following = -1;
    static uint64_t next = 0, publishAt = 0;
    static bool published = false;
    if (!enabled) return;
    if (joined != g_myId) {
        joined = g_myId;
        next = publishAt = 0;
        published = false;
        if (joined < 0 && following < 0) clock = {};
    }
    if (now < next || (joined < 0 && following < 0)) return;
    next = now + 1000;
    if (!me.valid() || DLC::GET_IS_LOADING_SCREEN_ACTIVE() || !CAM::IS_SCREEN_FADED_IN()) return;
    int local = read();
    if (local < 0) return;
    bool ready = clock.observe(local, now);
    bool own = joined >= 0 && crowd::running();
    int leader = -1;
    if (joined >= 0 && !own && ready) {
        // Prefer the configured host, then the nearest active street owner.
        Vector3 here = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        float best = 1e9f;
        for (auto& [id, rm] : g_remotes) {
            if (rm.kind != ENTITY_PLAYER || rm.left || rm.daySeconds < 0 || now > rm.daylightAt + 15000) continue;
            Pose pose;
            if (!poseAt(rm, renderTime(rm, now), pose)) continue;
            float d = std::hypot(pose.pos[0] - here.x, pose.pos[1] - here.y);
            if (d > 150.f) continue;
            float score = d + (rm.clockHost ? 0.f : 200.f);
            if (score < best) best = score, leader = id;
        }
    }
    if (leader != following) {
        if (leader < 0 && clock.adjustment) {
            int original = clock.original();
            if (!set(original)) return;
            clock.applied(original);
            local = original;
        }
        following = leader;
        logf("daylight: following %d (-1 local), local %02d:%02d", leader, local / 3600, local / 60 % 60);
    }
    if (leader >= 0) {
        // Only a reading that just came: the leader sends one every 3 s, and an older one is up to 15 s old (450 s of
        // game time), which set the clock back again and again. Carried on by its age at the game's usual 30x.
        const Remote& lr = g_remotes.at(static_cast<uint16_t>(leader));
        static uint64_t usedAt = 0;
        bool fresh = lr.daylightAt != usedAt && now >= lr.daylightAt && now - lr.daylightAt < 1500;
        int target = worldsync::wrap(lr.daySeconds + static_cast<int>((now - lr.daylightAt) * 30 / 1000));
        if (fresh) usedAt = lr.daylightAt;
        if (fresh && std::abs(worldsync::delta(target, local)) >= 120 && set(target)) {
            clock.applied(target);
            logf("daylight: matched %d at %02d:%02d", leader, target / 3600, target / 60 % 60);
        }
    }
    if (joined < 0) {
        clock = {};
        return;
    }
    if (own && (!published || now >= publishAt)) {
        pushNode(static_cast<uint16_t>(joined), worldsync::kClockNode,
                 {uint8_t(local / 3600), uint8_t(local / 60 % 60), uint8_t(local % 60), uint8_t(crowd::hosting())});
        publishAt = now + 3000;
        published = true;
    } else if (!own && published) {
        pushNode(static_cast<uint16_t>(joined), worldsync::kClockNode, {255, 0, 0, 0});
        published = false;
    }
}

}  // namespace dayclock
