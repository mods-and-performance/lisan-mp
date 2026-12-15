// Server-driven F2 action menu (KIND_MENU 28, docs/MENU.md). Parsed offline in menu_test.cpp.
#pragma once

#include "interiors.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace gamemenu {

constexpr uint8_t KIND_MENU = 28;
constexpr uint8_t MENU_MSG_SYNC = 0;
constexpr uint8_t MENU_MSG_PICK = 1;

inline const char* const kCategories[] = {"Home", "Vehicles", "Business", "Jobs", "Crime", "Social", "Dev"};
inline constexpr int kCategoryCount = 7;

struct Row {
    std::string id;
    std::string cat;
    std::string label;
    std::string hint;
    std::string parent;
    std::string run;
    bool local = false;
};

struct Catalogue {
    std::vector<Row> rows;

    bool loadJson(const std::string& text, std::string* err = nullptr) {
        rows.clear();
        interiors::json::Val root;
        if (!interiors::json::parse(text, root, err)) return false;
        if (root.type != interiors::json::Val::Object) {
            if (err) *err = "menu: root not object";
            return false;
        }
        const auto* list = root.get("rows");
        if (!list || list->type != interiors::json::Val::Array) return true;
        for (const auto& item : list->arr) {
            if (item.type != interiors::json::Val::Object) continue;
            Row r;
            auto str = [&](const char* k, std::string& dst) {
                if (const auto* v = item.get(k); v && v->type == interiors::json::Val::String) dst = v->str;
            };
            str("id", r.id);
            str("cat", r.cat);
            str("label", r.label);
            str("hint", r.hint);
            str("parent", r.parent);
            str("run", r.run);
            if (const auto* v = item.get("local"); v && v->type == interiors::json::Val::Number) r.local = v->num != 0.0;
            if (!r.id.empty() && !r.label.empty()) rows.push_back(std::move(r));
        }
        return true;
    }
};

inline bool readSync(const std::vector<uint8_t>& body, std::string& jsonOut) {
    if (body.empty() || body[0] != MENU_MSG_SYNC) return false;
    jsonOut.assign(body.begin() + 1, body.end());
    return true;
}

inline std::vector<uint8_t> makePick(const std::string& id) {
    std::vector<uint8_t> out;
    out.push_back(MENU_MSG_PICK);
    uint16_t n = static_cast<uint16_t>(std::min(id.size(), size_t{0xFFFF}));
    out.push_back(static_cast<uint8_t>(n & 0xFF));
    out.push_back(static_cast<uint8_t>((n >> 8) & 0xFF));
    out.insert(out.end(), id.begin(), id.begin() + static_cast<std::ptrdiff_t>(n));
    return out;
}

inline bool hasChildren(const Catalogue& cat, const std::string& id) {
    for (const auto& r : cat.rows)
        if (r.parent == id) return true;
    return false;
}

inline std::vector<const Row*> listVisible(const Catalogue& cat, const char* category, const std::string& parent) {
    std::vector<const Row*> out;
    for (const auto& r : cat.rows) {
        if (r.cat != category) continue;
        if (r.parent != parent) continue;
        out.push_back(&r);
    }
    std::sort(out.begin(), out.end(), [](const Row* a, const Row* b) { return a->label < b->label; });
    return out;
}

struct Nav {
    int category = 0;
    std::vector<std::string> stack;

    std::string parent() const { return stack.empty() ? std::string() : stack.back(); }

    void enter(const std::string& id) { stack.push_back(id); }

    bool back() {
        if (stack.empty()) return false;
        stack.pop_back();
        return true;
    }

    void reset() { stack.clear(); category = 0; }
};

}  // namespace gamemenu