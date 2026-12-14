// Included inside clothes. Keep saves independent of the lifetime of streamed copies.
std::map<uint16_t, Clothes> saved;
Remote selfDress;
bool acknowledged = false;
look::OutfitChanges changes;

void newSession() {
    forget(selfDress);
    selfDress = Remote{};
    saved.clear();
    acknowledged = false;
    changes = {};
    g_mine.clear();
    g_sentSum = g_mineSum = 0;
}

void restoreCopy(uint16_t id, Remote& rm) {
    auto it = saved.find(id);
    if (it == saved.end()) return;
    rm.hasOutfit = true;
    rm.clothes = it->second;
    rm.dressing.wants(look::sum(rm.clothes));
}

void requestSelf(const Clothes& pieces, bool fromServer) {
    forget(selfDress);
    selfDress.clothes = pieces;
    selfDress.dressing.wants(look::sum(pieces));
    changes.baseline = fromServer;
    changes.previous.clear();
}

void receiveOutfit(const std::vector<uint8_t>& body) {
    if (body.size() < 2) return;
    uint16_t id = body[0] | (body[1] << 8);
    auto pieces = look::decode(std::vector<uint8_t>(body.begin() + 2, body.end()));
    if (body.size() > 2 && pieces.empty()) return;
    if (id == g_myId) {
        acknowledged = true;
        if (!pieces.empty()) requestSelf(pieces, true);
        return;
    }
    if (pieces.empty()) saved.erase(id);
    else saved[id] = pieces;
    auto it = g_remotes.find(id);
    if (it == g_remotes.end()) return;
    if (pieces.empty()) it->second.hasOutfit = false;
    else restoreCopy(id, it->second);
}

bool restoring() {
    auto& d = selfDress.dressing;
    return d.want != d.done;
}

void stepSelf(Ped me, uint64_t now, int& loading) {
    auto& r = selfDress;
    if (!restoring() && !r.dressing.busy()) return;
    if (!(r.lookFor == me)) {
        forget(r);
        // beginLook also hides a copy. Never change local visibility.
        r.ped = me;
        r.lookFor = me;
        r.dressing.fresh(now);
        r.dressing.wants(look::sum(r.clothes));
    }
    loading += r.dressing.loading();
    dress(static_cast<uint16_t>(g_myId), r, now, loading);
}

// Two identical samples debounce wardrobe edits. After restore, even a partial
// game result is just the baseline: don't replace the save until a new edit.
void publish(const Clothes& c) {
    if (!acknowledged || g_myId < 0) return;
    if (changes.changed(c)) sendBlob(look::kOutfit, look::encode(c));
}

std::vector<uint8_t> scriptOutfit(Entity ped, const std::vector<uint8_t>* set) {
    if (!g_people || !ped.valid()) return {};
    if (ped == PLAYER::PLAYER_PED_ID()) {
        if (set) {
            auto pieces = look::decode(*set);
            if (pieces.empty()) return {};
            requestSelf(pieces, false);
        }
        return look::encode(restoring() ? selfDress.clothes : g_mine);
    }
    for (auto& [id, rm] : g_remotes) {
        if (!rm.spawned || rm.left || rm.kind != ENTITY_PLAYER || !(rm.ped == ped)) continue;
        if (set) {
            auto pieces = look::decode(*set);
            if (pieces.empty()) return {};
            rm.clothes = pieces;
            rm.dressing.wants(look::sum(pieces));
        }
        return look::encode(rm.clothes);
    }
    return {};
}
