// menu_test: gamemenu JSON catalogue, navigation, and KIND_MENU wire helpers (menu.h).
#include "menu.h"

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
        {"id":"dev","cat":"Dev","label":"Survey","parent":"","run":"/survey next","local":1}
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

    auto pick = gamemenu::makePick("a");
    CHECK(pick[0] == gamemenu::MENU_MSG_PICK);

    std::printf("menu_test: %d failures\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}