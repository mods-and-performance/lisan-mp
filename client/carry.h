// Included inside csync (combatsync.h). Multiplayer sync for the game's body carry (Triangle pickup / throw).
constexpr uint8_t KIND_CARRY = 22;
constexpr uint8_t CARRY_PICKUP = 1;
constexpr uint8_t CARRY_DROP = 2;
constexpr uint8_t CARRY_ON = 1;
constexpr uint8_t CARRY_OFF = 0;
constexpr uint32_t kCarryBoneHash = 0xB1C7365Eu;  // joaat("SKEL_Spine2"), guessed attach point

struct CarryPair {
    uint16_t carrier = 0;
    Ped carriedPed;
    Ped carrierPed;
    uint64_t refresh = 0;
};
std::map<uint16_t, CarryPair> g_carried;  // carried player id -> state
uint16_t g_carriedBy = 0;
uint16_t g_localCarry = 0;
uint64_t g_carryProbe = 0;

Ped pedFor(uint16_t id) {
    if (id == g_myId) return PLAYER::PLAYER_PED_ID();
    auto it = g_remotes.find(id);
    if (it == g_remotes.end() || !it->second.spawned) return Ped{};
    return it->second.ped;
}

uint16_t playerFromPed(Ped p) {
    if (!p.valid()) return 0;
    Ped me = PLAYER::PLAYER_PED_ID();
    if (p == me && g_myId >= 0) return static_cast<uint16_t>(g_myId);
    for (auto& [id, rm] : g_remotes) {
        if (id == kMirrorId || rm.crowd) continue;
        if (rm.kind == ENTITY_PLAYER && rm.spawned && rm.ped == p) return id;
    }
    return 0;
}

bool copyDeadEnough(const Remote& rm, Ped p) {
    if (!ENTITY::DOES_ENTITY_EXIST(p)) return false;
    if (ENTITY::IS_ENTITY_DEAD(p)) return true;
    return rm.kind == ENTITY_PLAYER && rm.haveHealth && rm.dead;
}

bool sehAttachCarry(Ped carried, Ped carrier, int bone) {
    __try {
        if (ENTITY::IS_ENTITY_ATTACHED_TO_ENTITY(carried, carrier)) return true;
        ENTITY::ATTACH_ENTITY_TO_ENTITY(carried, carrier, bone, vec(0.0f, 0.28f, 0.0f), vec(-10.0f, 0.0f, 180.0f), FALSE, FALSE, FALSE,
                                        FALSE, 2);
        return ENTITY::IS_ENTITY_ATTACHED_TO_ENTITY(carried, carrier) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void detachCarried(Ped p, bool place, const float at[3], float heading) {
    if (!p.valid() || !ENTITY::DOES_ENTITY_EXIST(p)) return;
    if (ENTITY::IS_ENTITY_ATTACHED(p)) ENTITY::DETACH_ENTITY(p, TRUE, TRUE);
    ENTITY::SET_ENTITY_COLLISION(p, TRUE, TRUE, TRUE);
    if (place && at) {
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(p, vec(at[0], at[1], at[2]), FALSE, FALSE, FALSE, -1.0f);
        ENTITY::SET_ENTITY_HEADING(p, heading);
    }
}

void applyCarryAttach(uint16_t carriedId, uint16_t carrierId, uint64_t now) {
    Ped carried = pedFor(carriedId);
    Ped carrier = pedFor(carrierId);
    if (!carried.valid() || !carrier.valid()) return;
    CarryPair& st = g_carried[carriedId];
    st.carrier = carrierId;
    st.carriedPed = carried;
    st.carrierPed = carrier;
    if (now < st.refresh && st.carriedPed == carried && st.carrierPed == carrier) return;
    if (carriedId != g_myId) {
        auto it = g_remotes.find(carriedId);
        if (it != g_remotes.end()) {
            it->second.follow = {};
            it->second.aimOrder = {};
            it->second.floating = false;
            TASK::CLEAR_PED_TASKS_IMMEDIATELY(carried, FALSE, FALSE);
        }
    }
    if (carriedId == g_myId) {
        g_carriedBy = carrierId;
        blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_ENTER | VH_BLOCK_PAD_NAV);
    }
    int bone = ENTITY::GET_ENTITY_BONE_INDEX_BY_NAME(carrier, static_cast<int>(kCarryBoneHash));
    if (bone < 0) bone = 0;
    if (!sehAttachCarry(carried, carrier, bone))
        logf("carry: attach player %u to %u failed (bone %d)", carriedId, carrierId, bone);
    PED::SET_PED_CAN_RAGDOLL(carried, FALSE);
    st.refresh = now + 500;
}

void carryClear(uint16_t carriedId, bool place, const float at[3], float heading) {
    auto it = g_carried.find(carriedId);
  if (it != g_carried.end()) {
        Ped p = it->second.carriedPed.valid() ? it->second.carriedPed : pedFor(carriedId);
        detachCarried(p, place, at, heading);
    } else if (carriedId == g_myId) {
        detachCarried(PLAYER::PLAYER_PED_ID(), place, at, heading);
    } else {
        auto f = g_remotes.find(carriedId);
        if (f != g_remotes.end() && f->second.spawned) detachCarried(f->second.ped, place, at, heading);
    }
    if (carriedId == g_myId) g_carriedBy = 0;
    g_carried.erase(carriedId);
}

void carryBlob(const std::vector<uint8_t>& b) {
    if (b.size() < 5) return;
    uint16_t carrier = 0, carried = 0;
    std::memcpy(&carrier, b.data(), 2);
    std::memcpy(&carried, b.data() + 2, 2);
    uint8_t state = b[4];
    bool land = state == CARRY_OFF && b.size() >= 21;
    float pos[3] = {}, heading = 0;
    if (land) {
        for (int i = 0; i < 3; ++i) std::memcpy(&pos[i], b.data() + 5 + i * 4, 4);
        std::memcpy(&heading, b.data() + 17, 4);
    }
    if (state == CARRY_ON) {
        applyCarryAttach(carried, carrier, nowMs());
        return;
    }
    carryClear(carried, land, land ? pos : nullptr, heading);
}

uint16_t localCarryTarget(Ped me) {
    Entity got{};
    __try { got = PED::_GET_FIRST_ENTITY_PED_IS_CARRYING(me); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (!got.valid()) {
        BOOL carrying = FALSE;
        __try { carrying = PED::IS_PED_CARRYING_SOMETHING(me, 0); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (!carrying) return 0;
        __try {
            for (auto& [id, rm] : g_remotes) {
                if (rm.kind != ENTITY_PLAYER || !rm.spawned || !ENTITY::DOES_ENTITY_EXIST(rm.ped)) continue;
                if (ENTITY::IS_ENTITY_ATTACHED_TO_ENTITY(rm.ped, me)) return id;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        return 0;
    }
    return playerFromPed(Ped(got));
}

void carryProbe(Ped me, uint64_t now) {
    if (!g_cfg.dev || now < g_carryProbe) return;
    g_carryProbe = now + 500;
    uint16_t t = localCarryTarget(me);
    if (!t && !g_localCarry) return;
    Entity got = PED::_GET_FIRST_ENTITY_PED_IS_CARRYING(me);
    BOOL flag = ENTITY::_GET_ENTITY_CARRYING_FLAG(me, 0);
    BOOL som = PED::IS_PED_CARRYING_SOMETHING(me, 0);
    logf("carry probe: target=%u local=%u carrying_ent=%d flag=%d something=%d tasks clear", t, g_localCarry, (int)got.valid(),
         (int)flag, (int)som);
}

void carryFrame(Ped me, uint64_t now) {
    carryProbe(me, now);
    if (g_carriedBy) {
        applyCarryAttach(static_cast<uint16_t>(g_myId), g_carriedBy, now);
        return;
    }
    if (!me.valid() || g_myId < 0) return;
    uint16_t target = localCarryTarget(me);
    if (target) {
        auto f = g_remotes.find(target);
        if (f == g_remotes.end() || !copyDeadEnough(f->second, f->second.ped)) target = 0;
    }
    if (target != g_localCarry) {
        if (target) {
            std::vector<uint8_t> msg{CARRY_PICKUP, static_cast<uint8_t>(target), static_cast<uint8_t>(target >> 8)};
            sendBlob(KIND_CARRY, msg);
            logf("carry: pickup player %u", target);
        } else if (g_localCarry) {
            Vector3 c = ENTITY::GET_ENTITY_COORDS(me, FALSE);
            float land[4] = {c.x, c.y, c.z, ENTITY::GET_ENTITY_HEADING(me)};
            auto f = g_remotes.find(g_localCarry);
            if (f != g_remotes.end() && f->second.spawned && ENTITY::DOES_ENTITY_EXIST(f->second.ped)) {
                Vector3 b = ENTITY::GET_ENTITY_COORDS(f->second.ped, FALSE);
                land[0] = b.x;
                land[1] = b.y;
                land[2] = b.z;
                land[3] = ENTITY::GET_ENTITY_HEADING(f->second.ped);
            }
            std::vector<uint8_t> msg{CARRY_DROP, static_cast<uint8_t>(g_localCarry), static_cast<uint8_t>(g_localCarry >> 8)};
            for (float v : land) {
                uint32_t u;
                std::memcpy(&u, &v, 4);
                msg.push_back(static_cast<uint8_t>(u));
                msg.push_back(static_cast<uint8_t>(u >> 8));
                msg.push_back(static_cast<uint8_t>(u >> 16));
                msg.push_back(static_cast<uint8_t>(u >> 24));
            }
            sendBlob(KIND_CARRY, msg);
            logf("carry: dropped player %u", g_localCarry);
        }
        g_localCarry = target;
    }
    for (auto& [id, st] : g_carried) applyCarryAttach(id, st.carrier, now);
}

void leaveCarry() {
    g_carried.clear();
    g_carriedBy = 0;
    g_localCarry = 0;
}

bool holdCarried(uint16_t id, Remote& rm) {
    (void)rm;
    if (g_carried.count(id) || g_carriedBy == id) return true;
    for (const auto& [carried, st] : g_carried) {
        if (st.carrier == id) return true;  // carrier: game's task moves them
    }
    return false;
}