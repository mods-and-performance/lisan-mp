// Included inside csync. The server owns the deadline, including the revive hold.
constexpr uint8_t KIND_DOWNED = 20;
struct DownPose {
    uint64_t deadline, refresh;
    Ped ped;
};
std::map<uint16_t, DownPose> g_down;
uint16_t g_help = 0;
uint64_t g_nextHelp = 0;

void releaseDown(Ped ped, bool local, uint8_t state) {
    if (!ped.valid() || !ENTITY::DOES_ENTITY_EXIST(ped)) return;
    TASK::CLEAR_PED_TASKS_IMMEDIATELY(ped, FALSE, FALSE);
    if (!local) PED::SET_PED_CAN_RAGDOLL(ped, FALSE);
    if (state == 2) {
        if (ENTITY::IS_ENTITY_DEAD(ped)) PED::RESURRECT_PED(ped);
        PED::REVIVE_INJURED_PED(ped);
        setHealth(ped, std::max(100, ENTITY::GET_ENTITY_MAX_HEALTH(ped, FALSE)), Entity{});
    } else if (state == 3) setHealth(ped, 0, Entity{});
}

void leaveDown() {
    if (g_myId >= 0 && g_down.count(static_cast<uint16_t>(g_myId)))
        releaseDown(PLAYER::PLAYER_PED_ID(), true, 0);
    g_down.clear();
    g_help = 0;
}

void downBlob(const std::vector<uint8_t>& b, uint64_t now) {
    if (b.size() != 7) return;
    uint16_t id;
    uint32_t left;
    std::memcpy(&id, b.data(), 2);
    std::memcpy(&left, b.data() + 3, 4);
    bool local = id == g_myId;
    if (local) {
        g_hurt = {};
        g_sentHealth = INT32_MIN;
    }
    if (b[2] == 1) {
        g_down[id] = {now + left, 0, {}};
    } else {
        auto it = g_remotes.find(id);
        if (local) releaseDown(PLAYER::PLAYER_PED_ID(), true, b[2]);
        else if (it != g_remotes.end() && it->second.spawned) releaseDown(it->second.ped, false, b[2]);
        g_down.erase(id);
    }
}

void downFrame(Ped me, uint64_t now) {
    if (!me.valid() || g_myId < 0 || (g_down.empty() && !g_help)) return;
    uint16_t nearest = 0;
    float best = 9.0f;
    Vector3 a = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    bool helping = !g_down.count(static_cast<uint16_t>(g_myId)) && gameInFront() && !ui::g_typing && !ui::g_menuOpen && (GetAsyncKeyState('E') & 0x8000);
    for (auto& [id, pose] : g_down) {
        bool local = id == g_myId;
        Ped p = me;
        if (!local) {
            auto it = g_remotes.find(id);
            if (it == g_remotes.end() || !it->second.spawned || !ENTITY::DOES_ENTITY_EXIST(it->second.ped)) continue;
            p = it->second.ped;
            if (!g_down.count(static_cast<uint16_t>(g_myId))) {
                Vector3 b = ENTITY::GET_ENTITY_COORDS(p, FALSE);
                float d = (a.x-b.x)*(a.x-b.x) + (a.y-b.y)*(a.y-b.y) + (a.z-b.z)*(a.z-b.z);
                if (d <= best) { nearest = id; best = d; }
            }
        } else {
            char line[64];
            auto seconds = pose.deadline > now ? (pose.deadline - now + 999) / 1000 : 0;
            snprintf(line, sizeof line, "Downed   %llu s", static_cast<unsigned long long>(seconds));
            drawText(line, 0.5f, 0.84f, 0.025f, 0xFFFFFFFFu, 1);
            blockGameInput(VH_BLOCK_KEYBOARD | VH_BLOCK_PAD_ENTER | VH_BLOCK_PAD_NAV);
            PLAYER::DISABLE_PLAYER_FIRING(PLAYER::GET_PLAYER_INDEX(), TRUE);
        }
        if (pose.ped != p || now >= pose.refresh || ENTITY::IS_ENTITY_DEAD(p)) {
            if (ENTITY::IS_ENTITY_DEAD(p)) PED::RESURRECT_PED(p);
            if (ENTITY::GET_ENTITY_HEALTH(p) <= 0) setHealth(p, 1, Entity{});
            if (PED::IS_PED_IN_ANY_VEHICLE(p, FALSE, FALSE, FALSE)) {
                Vehicle car = vh::invoke<Entity>(0xE5D157829F6B52FEull, p, FALSE);
                TASK::TASK_LEAVE_VEHICLE(p, car, 16, Entity{}, 0, 0);
            } else {
                PED::SET_PED_CAN_RAGDOLL(p, TRUE);
                TASK::TASK_KNOCKED_OUT(p, static_cast<int>(pose.deadline > now ? pose.deadline-now : 1000), TRUE);
            }
            pose.ped = p;
            pose.refresh = now + 1000;
        }
    }
    if (nearest) drawText("Hold E to revive", 0.5f, 0.84f, 0.025f, 0xFFFFFFFFu, 1);
    if (!helping) nearest = 0;
    if (nearest != g_help || (nearest && now >= g_nextHelp)) {
        sendBlob(KIND_DOWNED, {static_cast<uint8_t>(nearest), static_cast<uint8_t>(nearest >> 8)});
        g_help = nearest;
        g_nextHelp = now + 250;
    }
}
