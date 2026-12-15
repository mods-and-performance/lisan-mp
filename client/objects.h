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
void reset() {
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
    auto& old = props[id];
    if (old.model != p.model) { leave(id, old); p.generation = ++generation; }
    else { p.generation = old.generation; p.entity = old.entity; p.retry = old.retry; }
    old = std::move(p);
    if (old.entity.valid() && ENTITY::DOES_ENTITY_EXIST(old.entity)) place(id, old, false);
}
// Called from crowd::spawnerMain. Never retain an iterator across a wait.
bool spawnNext(uint64_t now) {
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
    if (!id) return false;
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
