#pragma once
// Kind 24. Network updates run on the main fiber. Only the spawner may yield.
namespace placed {
struct Prop {
    uint64_t model = 0, generation = 0, retry = 0;
    Vector3 pos, rot;
    Object entity;
    std::string owner;
    std::map<std::string, std::string> state; // already encoded MessagePack scalars
};
std::map<uint32_t, Prop> props;
uint64_t nextPropScan = 0;
uint64_t generation = 0;

void destroy(Object e) {
    if (!e.valid() || !ENTITY::DOES_ENTITY_EXIST(e)) return;
    Object ref = e;
    OBJECT::DELETE_OBJECT(reinterpret_cast<Any>(&ref));
    if (ENTITY::DOES_ENTITY_EXIST(e)) ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&e));
}
void leave(uint32_t id, Prop& p) {
    if (!p.entity.valid()) return;
    scripts::objectEvent("objects:streamOut", id, p.entity, p.owner, p.state);
    destroy(p.entity);
    p.entity = {};
}
// Local only. The spawner fiber owns async creation, the script fiber updates the pose.
struct Ghost {
    uint64_t model = 0, serial = 0, expires = 0;
    Vector3 pos{};
    Object entity{};
    bool attempted = false;
} ghost;
void clearGhost() {
    destroy(ghost.entity);
    ghost = {};
    ghost.serial = ++generation;
}
int preview(uint64_t model, Vector3 pos, float yaw, float* floor) {
    if (ghost.model != model) clearGhost();
    if (!model) return 0;
    ghost.model = model;
    ghost.pos = pos;
    ghost.expires = nowMs() + 1500;
    if (floor) {
        Vector3 normal{};
        float z = pos.z;
        pos.z += 0.6f;
        if (MISC::GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD(pos, reinterpret_cast<Any>(&z),
                reinterpret_cast<Any>(&normal)) && std::isfinite(z)) *floor = z;
    }
    if (!ghost.entity.valid() || !ENTITY::DOES_ENTITY_EXIST(ghost.entity))
        return ghost.attempted ? -1 : 0;
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(ghost.entity, ghost.pos, FALSE, FALSE, FALSE, -1.f);
    ENTITY::SET_ENTITY_ROTATION(ghost.entity, {0,0,yaw}, 2, FALSE);
    return 1;
}
bool spawnGhost(uint64_t now) {
    if (!ghost.model) return false;
    if (now > ghost.expires) { clearGhost(); return false; }
    if (ghost.attempted) return false;
    auto job = ghost;
    Object made{};
    bool ok = spawnObject(job.model, job.pos, &made) && made.valid() && ENTITY::DOES_ENTITY_EXIST(made);
    if (ghost.serial == job.serial) ghost.attempted = true;
    if (!ok || ghost.serial != job.serial || nowMs() > ghost.expires) destroy(made);
    else {
        ghost.entity = made;
        ENTITY::SET_ENTITY_COLLISION(made, FALSE, FALSE, FALSE);
        ENTITY::FREEZE_ENTITY_POSITION(made, TRUE);
        ENTITY::SET_ENTITY_ALPHA(made, 150, FALSE);
    }
    return true;
}
void reset() {
    clearGhost();
    for (auto& [id, p] : props) leave(id, p);
    props.clear();
}
void place(uint32_t id, Prop& p, bool first) {
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(p.entity, p.pos, FALSE, FALSE, FALSE, -1.f);
    ENTITY::SET_ENTITY_ROTATION(p.entity, p.rot, 2, FALSE);
    ENTITY::SET_ENTITY_COLLISION(p.entity, TRUE, TRUE, FALSE);
    ENTITY::FREEZE_ENTITY_POSITION(p.entity, TRUE);
    scripts::objectEvent(first ? "objects:streamIn" : "objects:changed", id, p.entity, p.owner, p.state);
}
void receive(const std::vector<uint8_t>& b) {
    Reader r{b.data(), b.size()};
    auto id = r.get<uint32_t>();
    if (!id) return;
    auto it = props.find(id);
    if (!r.n) {
        if (it != props.end()) { leave(id, it->second); props.erase(it); }
        return;
    }
    Prop p;
    p.model = r.get<uint64_t>();
    p.pos = {r.f(), r.f(), r.f()};
    p.rot = {r.f(), r.f(), r.f()};
    r.get<uint32_t>(); // bucket already filtered by server
    auto field = [&](size_t limit) -> std::string {
        size_t n = r.get<uint8_t>();
        if (n > limit || n > r.n) { r.ok = false; return {}; }
        std::string s(reinterpret_cast<const char*>(r.p), n);
        r.p += n; r.n -= n;
        return s;
    };
    p.owner = field(64);
    while (r.ok && r.n && p.state.size() < 8) {
        auto k = field(32), v = field(64);
        if (k.empty() || v.empty()) return;
        p.state.emplace(k, v);
    }
    if (!r.ok || r.n || !p.model || (it == props.end() && props.size() >= 64)) return;
    nextPropScan = 0;
    auto& old = props[id];
    if (old.model != p.model) { leave(id, old); p.generation = ++generation; }
    else { p.generation = old.generation; p.entity = old.entity; p.retry = old.retry; }
    old = std::move(p);
    if (old.entity.valid() && ENTITY::DOES_ENTITY_EXIST(old.entity)) place(id, old, false);
}
// Called from crowd::spawnerMain. Never retain an iterator across a wait.
bool spawnNext(uint64_t now) {
    if (spawnGhost(now)) return true;
    if (now < nextPropScan) return false;
    uint32_t id = 0;
    Prop job;
    for (auto& [key, p] : props) {
        if (p.entity.valid()) {
            if (ENTITY::DOES_ENTITY_EXIST(p.entity)) continue;
            leave(key, p);
        }
        if (now < p.retry) continue;
        id = key; job = p; break;
    }
    if (!id) { nextPropScan = now + 500; return false; }
    // Generated Hash parameters truncate this build's 64-bit model keys.
    vh::invoke<void>(0x9DB903CF05D701C5ull, job.model, FALSE);
    for (int i = 0; i < 60 && !vh::invoke<BOOL>(0x622A2E49ED7C4747ull, job.model); ++i) WAIT(0);
    Object made;
    // The async creator can also stream the model if the preload probe timed out.
    bool ok = props.count(id) && props.at(id).generation == job.generation &&
              spawnObject(job.model, job.pos, &made) && made.valid() && ENTITY::DOES_ENTITY_EXIST(made);
    vh::invoke<void>(0xD742B065B5269106ull, job.model);
    auto it = props.find(id);
    if (it == props.end() || it->second.generation != job.generation || !ok) {
        destroy(made);
        if (it != props.end() && it->second.generation == job.generation) {
            it->second.retry = nowMs() + 15000;
            logf("object %u: spawn failed for %016llX", id, job.model);
        }
    } else {
        it->second.entity = made;
        place(id, it->second, true);
    }
    return true;
}
} // namespace placed
