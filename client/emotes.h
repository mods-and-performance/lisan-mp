#pragma once
// Included by vimp.cpp on the game script thread.
namespace probes { inline uint32_t joaat(const char*); }
namespace emotes {
constexpr uint8_t kind = 23;
constexpr const char* names[] = {"c", "handsup", "cower", "duck", "sit", "lean", "phone", "smoke"};
constexpr const char* scenarios[] = {"WORLD_HUMAN_SIT_GROUND", "WORLD_HUMAN_LEANING",
                                     "WORLD_HUMAN_STAND_MOBILE", "WORLD_HUMAN_SMOKING"};
struct Action {
    uint8_t code = 0;
    Ped ped{};
    uint64_t checkAt = 0;
};
Action local;
std::map<uint16_t, Action> copies;
uint8_t probe = 0;
uint64_t nextProbe = 0;

void clear(Action& a) {
    if (a.ped.valid() && ENTITY::DOES_ENTITY_EXIST(a.ped) && !ENTITY::IS_ENTITY_DEAD(a.ped)
        && !PED::IS_PED_IN_ANY_VEHICLE(a.ped, FALSE, FALSE, FALSE))
        TASK::CLEAR_PED_TASKS(a.ped, FALSE, FALSE);
    a = {};
}
void reset() {
    clear(local);
    copies.clear();
    probe = 0;
}
void play(Action& a, Ped ped, uint64_t now) {
    if (a.ped != ped) {
        a.ped = ped;
        a.checkAt = now + 1200;
        switch (a.code) {
        case 1: TASK::TASK_HANDS_UP(ped, -1, Entity{}, 0, 0); break;
        case 2: TASK::TASK_COWER(ped, -1, Entity{}, 0); break;
        case 3: TASK::TASK_DUCK(ped, -1); break;
        default: TASK::TASK_START_SCENARIO_IN_PLACE_HASH(ped, probes::joaat(scenarios[a.code-4]),
                                                       -1, TRUE, 0, -1.f, FALSE);
        }
    }
    if (g_cfg.dev && a.checkAt && now >= a.checkAt) {
        a.checkAt = 0;
        int active = -1;
        if (a.code == 2) active = PED::_IS_PED_COWERING(ped);
        if (a.code == 3) active = PED::IS_PED_DUCKING(ped);
        if (a.code >= 4) active = PED::IS_PED_USING_SCENARIO_HASH(ped, probes::joaat(scenarios[a.code-4]));
        std::string tasks;
        for (int i = 0; i < 600; ++i)
            if (TASK::GET_IS_TASK_ACTIVE(ped, i)) tasks += " " + std::to_string(i);
        logf("emote probe: %s %s active=%d (-1: visual check) tasks:%s",
             &a == &local ? "local" : "copy", names[a.code], active, tasks.c_str());
    }
}
void receive(const std::vector<uint8_t>& b) {
    if (getGameVersion() != 1794606036u || b.size() != 3 || b[2] >= std::size(names)) return;
    uint16_t id = b[0] | (b[1] << 8);
    auto it = copies.find(id);
    if (it != copies.end()) {
        auto r = g_remotes.find(id);
        if (r != g_remotes.end() && r->second.ped == it->second.ped) clear(it->second);
        copies.erase(it);
    }
    if (b[2]) copies[id].code = b[2];
}
bool copy(uint16_t id, Ped ped, uint64_t now) {
    auto it = copies.find(id);
    if (it == copies.end() || ENTITY::IS_ENTITY_DEAD(ped)
        || PED::IS_PED_IN_ANY_VEHICLE(ped, FALSE, FALSE, FALSE)) return false;
    play(it->second, ped, now);
    return true;
}
void selectAction(uint8_t code) {
    clear(local);
    local.code = code;
    if (g_myId >= 0) sendBlob(kind, {code});
}
bool request(const char* name) {
    if (g_myId < 0 || getGameVersion() != 1794606036u) return false;
    if (g_cfg.dev && !_stricmp(name, "probe")) {
        probe = 1;
        nextProbe = 0;
        return true;
    }
    for (uint8_t i = 0; i < std::size(names); ++i) {
        if (!_stricmp(names[i], name)) {
            probe = 0;
            selectAction(i);
            return true;
        }
    }
    return false;
}
void step(Ped me, uint64_t now) {
    if (!local.code && !probe) return;
    if (!me.valid() || !ENTITY::DOES_ENTITY_EXIST(me) || ENTITY::IS_ENTITY_DEAD(me) || (local.ped.valid() && local.ped != me)
        || PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE) || ENTITY::GET_ENTITY_SPEED(me) > 0.55f
        || std::fabs(PAD::GET_CONTROL_NORMAL(0, probes::joaat("INPUT_MOVE_LR"))) > .2f
        || std::fabs(PAD::GET_CONTROL_NORMAL(0, probes::joaat("INPUT_MOVE_UD"))) > .2f) {
        probe = 0;
        selectAction(0);
        return;
    }
    if (probe && now >= nextProbe) {
        if (probe == std::size(names)) {
            probe = 0;
            selectAction(0);
            return;
        }
        selectAction(probe++);
        nextProbe = now + 3500;
    }
    if (local.code) play(local, me, now);
}
} // namespace emotes
