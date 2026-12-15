#pragma once
// Main fiber only. Use the existing async placement ghost for inspection.
namespace harvest {
using std::string;
using std::to_string;
const char* file = "props-harvest.csv";
std::vector<uint64_t> keys;
std::unordered_set<uint64_t> known;
uint64_t nextScan = 0, selected = 0, serial = 0;
size_t cursor = 0;
bool automatic = false, loaded = false, indexed = false;
Vector3 spot{};
void say(string msg) { kit::chatLine("props", msg, kit::kSun); }
void reset() { automatic = loaded = false; selected = 0; }
string hexKey(uint64_t k) {
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llX", k);
    return buf;
}
uint64_t parse(string s) {
    if (s.size() == 18 && (s.substr(0,2) == "0x" || s.substr(0,2) == "0X")) s.erase(0,2);
    return s.size() == 16 && s.find_first_not_of("0123456789aAbBcCdDeEfF") == string::npos
        ? std::strtoull(s.c_str(), nullptr, 16) : 0;
}
void remember(uint64_t k) {
    if (k && known.insert(k).second) keys.push_back(k);
}
void indexFile() {
    if (indexed) return;
    std::ifstream in(g_dir + file);
    string row;
    while (std::getline(in, row)) remember(parse(row.substr(0, row.find(','))));
    indexed = true;
}
string quote(const string& s) {
    string out = "\"";
    for (char c : s) { if (c == '"') out += '"'; out += c; }
    return out + '"';
}
bool append(const char* path, const char* header, const string& rows) {
    std::ofstream out(g_dir + path, std::ios::app | std::ios::ate);
    out.seekp(0, std::ios::end);
    if (out.tellp() == 0) out << header << '\n';
    out << rows;
    out.close();
    if (!out) say(string("Cannot write ") + path);
    return !!out;
}
Vector3 dimensions(uint64_t k) {
    Vector3 a{}, b{};
    __try {
        vh::invoke<void>(0x2FAB58182347222Aull, k, reinterpret_cast<Any>(&a), reinterpret_cast<Any>(&b));
        Vector3 d{b.x-a.x,b.y-a.y,b.z-a.z};
        if (d.x>0 && d.y>0 && d.z>0 && d.x<1000 && d.y<1000 && d.z<1000) return d;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return {};
}
// Guide-only on this build. Keep separate from the corroborated static query.
const char* frozen(Entity obj) {
    __try { return vh::invoke<BOOL>(0xA848BFF0F7C2B682ull, obj) ? "yes" : "no"; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return "unknown"; }
}
const char* motion(Entity obj) {
    __try { return ENTITY::IS_ENTITY_STATIC(obj) ? "static" : "dynamic"; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return "unknown"; }
}
struct Sample { uintptr_t pointer = 0; Vector3 pos{}; unsigned count = 0; };
void scan(Ped me, float radius, bool report) {
    indexFile();
    auto center = ENTITY::GET_ENTITY_COORDS(me, FALSE);
    auto ignore = resolveEntity(&placed::ghost.entity);
    std::map<uint64_t, Sample> samples;
    for (auto e : poolEntries(4, 16384)) {
        uint64_t q = 0;
        Vector3 p{};
        if (e == ignore || !readU64(e+0x38,q) || q < 65536 || !readF32(q+0x90,p.x) ||
            !readF32(q+0x94,p.y) || !readF32(q+0x98,p.z)) continue;
        float x=p.x-center.x, y=p.y-center.y, z=p.z-center.z;
        if (!(x*x+y*y+z*z <= radius*radius)) continue;
        auto k = poolModelKey(e);
        if (!k) continue;
        auto& s = samples[k];
        ++s.count;
        s.pointer = e;
        s.pos = p;
    }
    interiors_rt::loadCatalogue();
    std::ostringstream rows;
    for (auto& [k,s] : samples) {
        auto p = s.pos, d = dimensions(k);
        Entity obj{};
        int id = -1;
        uint32_t room = 0;
        string name, roomKey, state = "unknown", fixed = "unknown";
        DWORD ex = 0;
        if (interiors_rt::sehClosestObjectOfType(p, .25f, k, &obj, &ex) && obj.valid() &&
            resolveEntity(&obj) == s.pointer && modelKeyOf(obj) == k) {
            interiors_rt::sehGetInteriorFromEntity(obj, &id, &ex);
            if (interiors_rt::sehGetRoomKeyFromEntity(obj, &room, &ex)) roomKey = to_string(room);
            state = motion(obj);
            fixed = frozen(obj);
        }
        if (id < 0) interiors_rt::sehGetInteriorAtCoords(p, &id, &ex);
        if (id > 0) for (auto& entry : interiors_rt::g.cat.entries)
            if (entry.interiorId == id) { name = entry.interiorName.empty() ? entry.name : entry.interiorName; break; }
        rows << hexKey(k) << ',' << s.count << ',' << p.x << ',' << p.y << ',' << p.z << ','
             << d.x << ',' << d.y << ',' << d.z << ',' << id << ',' << quote(name) << ',' << roomKey << ',' << state << ',' << fixed << '\n';
    }
    if (!samples.empty() && !append(file,"model,count,x,y,z,width,depth,height,interior,interior_name,room,motion,frozen",rows.str())) {
        automatic = false;
        return;
    }
    for (auto& [k,s] : samples) remember(k);
    if (report) say(to_string(samples.size()) + " models nearby, " + to_string(keys.size()) + " collected");
}
void tick(Ped me, uint64_t now) {
    if (!me.valid()) return;
    if (automatic && now >= nextScan) { nextScan = now + 2000; scan(me, 15, false); }
    if (!selected) return;
    if (placed::ghost.serial != serial) { selected = 0; return; }
    int result = placed::preview(selected, spot, 0, nullptr);
    if (!result || (loaded && result > 0)) return;
    auto d = dimensions(selected);
    std::ostringstream msg;
    msg << hexKey(selected) << (result > 0 ? " loaded " : " failed ") << std::fixed << std::setprecision(2);
    if (d.x) msg << d.x << " x " << d.y << " x " << d.z << " m";
    else msg << "size unknown";
    say(msg.str());
    loaded = result > 0;
    if (!loaded) { selected = 0; placed::clearGhost(); }
}
void command(string args) {
    std::istringstream in(args);
    string op, arg, extra;
    in >> op >> arg;
    Ped me = PLAYER::PLAYER_PED_ID();
    if (op == "stop") {
        if (selected && serial == placed::ghost.serial) placed::clearGhost();
        reset();
        return say("Stopped");
    }
    if (!me.valid()) return say("Player unavailable");
    if (op == "scan") {
        if (arg == "auto") { automatic = true; nextScan = 0; return say("Scanning every 2s. /props stop to finish"); }
        if (arg.empty()) arg = "15";
        char* end = nullptr;
        float r = std::strtof(arg.c_str(), &end);
        if (*end || !(r > 0 && r <= 100) || in >> extra) return say("Radius must be 0 < metres <= 100");
        return scan(me,r,true);
    }
    if (op == "try" || op == "next") {
        if (g_myId < 0) return say("Join a server before previewing");
        indexFile();
        uint64_t k = op == "try" ? parse(arg) : 0;
        if (!k) {
            if (op == "try" && (arg.empty() || arg.size()>9 || arg.find_first_not_of("0123456789") != string::npos))
                return say("Use a 16-digit hex key or index");
            size_t i = op == "next" ? cursor+1 : std::strtoul(arg.c_str(),nullptr,10);
            if (!i || i > keys.size()) return say("No such entry. /props try 1 to restart");
            cursor = i;
            k = keys[i-1];
            say("Preview " + to_string(i) + "/" + to_string(keys.size()));
        }
        automatic = loaded = false;
        placed::clearGhost();
        selected = k;
        auto p = ENTITY::GET_ENTITY_COORDS(me,FALSE), f = ENTITY::GET_ENTITY_FORWARD_VECTOR(me);
        spot = {p.x+2*f.x,p.y+2*f.y,p.z};
        placed::preview(k, spot, 0, nullptr);
        serial = placed::ghost.serial;
        return;
    }
    if (op == "label") {
        if (!loaded || !selected || placed::ghost.serial != serial || modelKeyOf(placed::ghost.entity) != selected)
            return say("Wait for a loaded preview with matching model");
        string name, use;
        if (!(in >> std::quoted(name))) return say("Expected a name or quoted label");
        in >> use;
        if (arg.empty() || name.empty() || in >> extra || args.find_first_of("\r\n") != string::npos)
            return say("label category \"item name\" [use]");
        auto d = dimensions(selected);
        std::ostringstream row;
        row << hexKey(selected) << ',' << quote(arg) << ',' << quote(name) << ',' << quote(use)
            << ',' << d.x << ',' << d.y << ',' << d.z << '\n';
        if (append("props-labels.csv","model,category,name,use,width,depth,height",row.str())) say("Saved " + name);
        return;
    }
    say("/props scan [auto|radius], try <key|index>, next, label <category> <name> [use], stop");
}
}
