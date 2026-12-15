// In-game glue between settings.h (F2 Leonida Deck) and gamemenu::Catalogue from KIND_MENU sync.
#pragma once

#include "menu.h"

#include <functional>
#include <string>
#include <vector>

namespace actionmenu {

struct Env {
    std::function<void(uint8_t kind, const std::vector<uint8_t>& body)> sendBlob;
    std::function<void(const std::string& chat)> sendChat;
    std::function<void(const std::string& line)> log;  // vimp.cpp's logf
    int myId = -1;
};

inline Env& env() {
    static Env e;
    return e;
}

inline gamemenu::Catalogue& cat() {
    static gamemenu::Catalogue c;
    return c;
}

inline gamemenu::Nav& nav() {
    static gamemenu::Nav n;
    return n;
}

inline void onBlob(const std::vector<uint8_t>& body) {
    std::string json;
    if (!gamemenu::readSync(body, json)) return;
    std::string err;
    if (!cat().loadJson(json, &err) && env().log) env().log("menu: parse failed: " + err);
}

inline void hello() { env().sendBlob(gamemenu::KIND_MENU, {}); }

inline const char* categoryName() {
    int i = std::clamp(nav().category, 0, gamemenu::kCategoryCount - 1);
    return gamemenu::kCategories[i];
}

inline void categoryStep(int dir) {
    nav().category = (nav().category + dir + gamemenu::kCategoryCount) % gamemenu::kCategoryCount;
}

inline std::vector<const gamemenu::Row*> visible() {
    return gamemenu::listVisible(cat(), categoryName(), nav().parent());
}

inline bool activate(const gamemenu::Row& row) {
    if (gamemenu::hasChildren(cat(), row.id)) {
        nav().enter(row.id);
        return true;
    }
    if (row.local) {
        if (!row.run.empty()) env().sendChat(row.run);
        return true;
    }
    if (!row.run.empty() && env().myId >= 0) {
        env().sendBlob(gamemenu::KIND_MENU, gamemenu::makePick(row.id));
        return true;
    }
    return false;
}

}  // namespace actionmenu