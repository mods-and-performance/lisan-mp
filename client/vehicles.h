// Included after clothes.h. The server owns the network id. Ordinary MyVehicle
// sampling handles appearance and movement even before anyone enters the car.
namespace garage {
using Bytes = std::vector<uint8_t>;
std::map<uint16_t, Bytes> pending;

void eraseCar(Vehicle v) {
    if (!ENTITY::DOES_ENTITY_EXIST(v)) return;
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(v, TRUE, TRUE);
    Entity ref = v;
    vh::invoke<void>(0x73B58F071DF56F62ull, reinterpret_cast<Any>(&ref));
    if (ENTITY::DOES_ENTITY_EXIST(v)) {
        ref = v;
        ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&ref));
    }
}

void reset() {
    pending.clear();
    for (auto it = g_myVehicles.begin(); it != g_myVehicles.end();) {
        if (it->second.garage.props.empty()) { ++it; continue; }
        eraseCar(it->second.veh);
        it = g_myVehicles.erase(it);
    }
}

void receive(const Bytes& wire) {
    Bytes b = wire;
    bool locked = false;
    if (b.size() == 119 || b.size() == 95) {
        locked = b.back() != 0;
        b.pop_back();
    }
    if (b.size() != 2 && b.size() != 94 && b.size() != 118) return;
    uint16_t net = b[0] | (b[1] << 8);
    for (auto it = g_myVehicles.begin(); it != g_myVehicles.end(); ++it) {
        auto& mv = it->second;
        if (mv.net != net || mv.garage.props.empty()) continue;
        mv.garage.locked = locked;
        if (b.size() == 2) {
            eraseCar(mv.veh);
            g_myVehicles.erase(it);
        } else if (b.size() == 94 && !std::equal(b.begin()+2, b.end(), mv.garage.props.begin())) {
            mv.garage.props.assign(b.begin()+2, b.end());
            mv.garage.appliedTo = {};
        }
        return;
    }
    if (b.size() == 118) { b.push_back(locked); pending[net] = b; }
    else if (b.size() == 2) pending.erase(net);
    else if (pending.count(net)) {
        std::copy(b.begin()+2, b.end(), pending[net].begin()+26);
        pending[net].back() = locked;
    }
}

void spawnOne() {
    auto [net,b] = *pending.begin();
    pending.erase(net);
    uint16_t local = 1;
    while (local <= 250 && g_myVehicles.count(local)) ++local;
    uint64_t model;
    float at[4];
    std::memcpy(&model, &b[2], 8);
    std::memcpy(at, &b[10], 16);
    Vehicle v{};
    if (local > 250 || !vh::invoke<BOOL>(0xD21824F5CAB09D98ull, model) ||
        !spawnVehicle(model, vec(at[0],at[1],at[2]), at[3], &v) || !v.valid()) {
        Item gone;
        gone.kind = ITEM_GONE;
        gone.net = net;
        g_relSend.push(gone);
        return;
    }
    ENTITY::SET_ENTITY_AS_MISSION_ENTITY(v, TRUE, TRUE);
    auto& mv = g_myVehicles[local];
    mv.veh = v;
    mv.net = net;
    mv.model = model;
    mv.lastNear = nowMs();
    mv.garage.props.assign(b.begin()+26,b.end()-1);
    mv.garage.locked = b.back() != 0;
}

void publish(const MyVehicle& mv) {
    Bytes body{uint8_t(mv.net), uint8_t(mv.net >> 8)};
    body.insert(body.end(), mv.garage.props.begin(), mv.garage.props.end());
    sendBlob(21,body);
}

Bytes script(Entity v, const Bytes* set) {
    for (auto& [local,mv] : g_myVehicles) {
        if (!(mv.veh == v) || mv.garage.props.empty()) continue;
        if (set) {
            if (set->size() != 92) return {};
            mv.garage.props = *set;
            mv.garage.appliedTo = {};
            publish(mv);
        }
        return mv.garage.props;
    }
    if (!set) for (auto& [net,r] : g_remotes)
        if (r.spawned && !r.left && r.ped == v) return r.garage.props;
    return {};
}

// Only fit a changed slot. Presets can replace fitted parts, so apply them first.
void apply(Vehicle v, GarageLook& state, uint64_t now) {
    using namespace clothes;
    auto& b = state.props;
    if (b.empty()) return;
    if (!(state.appliedTo == v)) {
        float health;
        std::memcpy(&health,&b[12],4);
        VEHICLE::SET_VEHICLE_ENGINE_HEALTH(v,health);
        state.appliedTo = v;
        state.retries = 3;
        state.sampleAt = 0;
    }
    if (!state.retries || now < state.sampleAt) return;
    --state.retries;
    state.sampleAt = now + 500;
    look::Paint cur;
    std::map<uint32_t,uint32_t> parts;
    if (!readCarLook(v,cur,false,&parts)) return;
    look::Paint want{look::get32(&b[16]),look::get32(&b[20]),look::get32(&b[24])};
    repaint(v,cur,want);
    if (!g_colours || (want.preset && want.preset != cur.preset)) return;
    for (int i=28; i<92; i+=8) {
        uint32_t slot=look::get32(&b[i]), item=look::get32(&b[i+4]);
        if (!slot || !item) continue;
        uint32_t old = g_colourNative ? colour(v,slot) : parts[slot];
        if (old == item) continue;
        if (old) safe([&] { return vh::invoke<void>(N_UNFIT,v,uint64_t(old)),0; },0);
        safe([&] { return vh::invoke<void>(N_FIT,v,uint64_t(item)),0; },0);
    }
}

void sample(MyVehicle& mv,uint64_t now) {
    auto& state = mv.garage;
    if (state.retries || now < state.sampleAt) return;
    state.sampleAt = now + 1000;
    Bytes b = state.props;
    float h = VEHICLE::GET_VEHICLE_ENGINE_HEALTH(mv.veh);
    if (h >= -4000 && h <= 1000) std::memcpy(&b[12],&h,4);
    look::Paint paint;
    std::map<uint32_t,uint32_t> parts;
    if (clothes::readCarLook(mv.veh,paint,false,&parts)) {
        auto packed = look::pack(paint);
        for (int i=0;i<12;i+=4)
            if (look::get32(&packed[i])) std::memcpy(&b[16+i],&packed[i],4);
    }
    // Refresh existing slots first, then fill spare entries deterministically.
    for (int i=28;i<92;i+=8) {
        auto slot=look::get32(&b[i]);
        if (!slot) continue;
        auto item=clothes::g_colourNative ? clothes::colour(mv.veh,slot) : parts[slot];
        if (item) std::memcpy(&b[i+4],&item,4);
        parts.erase(slot);
    }
    for (int i=28;i<92 && !parts.empty();i+=8) {
        if (look::get32(&b[i])) continue;
        const auto [slot,item] = *parts.begin();
        std::memcpy(&b[i],&slot,4);
        std::memcpy(&b[i+4],&item,4);
        parts.erase(parts.begin());
    }
    if (b != state.props) {
        state.props = b;
        publish(mv);
    }
}

void step(uint64_t now) {
    if (!pending.empty()) spawnOne();
    for (auto& [local,mv] : g_myVehicles) {
        if (mv.garage.props.empty() || !ENTITY::DOES_ENTITY_EXIST(mv.veh)) continue;
        int lock = mv.garage.locked ? 2 : 1;
        if (lock != mv.garage.appliedLock) {
            VEHICLE::SET_VEHICLE_DOORS_LOCKED(mv.veh, lock);
            mv.garage.appliedLock = lock;
        }
        apply(mv.veh,mv.garage,now);
        sample(mv,now);
    }
    for (auto& [net,r] : g_remotes)
        if (r.spawned && !r.left && !r.garage.props.empty() && ENTITY::DOES_ENTITY_EXIST(r.ped))
            apply(r.ped,r.garage,now);
}
} // namespace garage
