// menu_test: gamemenu JSON catalogue, navigation, and KIND_MENU wire helpers (menu.h).
#include "menu_game.h"

#include <cstdio>
#include <cstring>

static int g_fail = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } \
    } while (0)

int main() {
    gamemenu::Catalogue cat;
    std::string err;
    const char* json = R"({"v":1,"rows":[
        {"id":"root","cat":"Home","label":"Properties","parent":"","run":""},
        {"id":"a","cat":"Home","label":"Buy cafe","parent":"root","run":"/property buy cafe"},
        {"id":"dev.bank1m","cat":"Dev","label":"Set bank","parent":"","run":"/setbalance 1 bank 1000000","local":0}
    ]})";
    CHECK(cat.loadJson(json, &err));
    CHECK(cat.rows.size() == 3);

    auto visible = gamemenu::listVisible(cat, "Home", "");
    CHECK(visible.size() == 1 && visible[0]->id == "root");
    CHECK(gamemenu::hasChildren(cat, "root"));

    gamemenu::Nav nav;
    nav.category = 0;
    visible = gamemenu::listVisible(cat, gamemenu::kCategories[nav.category], nav.parent());
    CHECK(visible.size() == 1);
    nav.enter("root");
    visible = gamemenu::listVisible(cat, "Home", nav.parent());
    CHECK(visible.size() == 1 && visible[0]->id == "a");

    std::vector<uint8_t> wire = {gamemenu::MENU_MSG_SYNC};
    wire.insert(wire.end(), json, json + std::strlen(json));
    std::string out;
    CHECK(gamemenu::readSync(wire, out) && out == json);

    std::vector<uint8_t> sent;
    actionmenu::env().myId = 1;
    actionmenu::env().sendBlob = [&](uint8_t kind, const std::vector<uint8_t>& body) {
        CHECK(kind == gamemenu::KIND_MENU);
        sent = body;
    };
    actionmenu::onBlob(wire);
    int selection = 3;
    actionmenu::nav().enter("root");
    for (int i = 1; i < gamemenu::kCategoryCount; ++i) {
        actionmenu::categoryStep(1, selection);
        CHECK(selection == 0 && actionmenu::nav().category == i && actionmenu::nav().parent().empty());
    }
    visible = actionmenu::visible();
    CHECK(visible.size() == 1 && visible[0]->id == "dev.bank1m");
    if (visible.size() == 1) CHECK(actionmenu::activate(*visible[0]));
    CHECK(sent == gamemenu::makePick("dev.bank1m"));
    actionmenu::categoryStep(1, selection);
    CHECK(actionmenu::nav().category == 0);
    visible = actionmenu::visible();
    CHECK(visible.size() == 1 && actionmenu::activate(*visible[0]));
    visible = actionmenu::visible();
    CHECK(visible.size() == 1 && actionmenu::activate(*visible[0]));
    CHECK(sent == gamemenu::makePick("a"));
    actionmenu::categoryStep(-1, selection);
    CHECK(actionmenu::nav().category == 6);

    auto pick = gamemenu::makePick("a");
    CHECK(pick[0] == gamemenu::MENU_MSG_PICK);

    std::printf("menu_test: %d failures\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}