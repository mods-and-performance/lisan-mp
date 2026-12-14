// nui_test: the NUI pipe frames vimp.asi writes are the ones `vimp nui` reads (cli/src/nui/proto.rs,
// test bytes_match_the_client), and the focus rules of nui.h.
#include <windows.h>

#include <cstdio>
#include <string>

#include "main.h"
#include "nui.h"

VH_API void blockGameInput(uint32_t) {}

namespace {
int g_fail = 0;

void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

std::string bytes(std::initializer_list<int> b) {
    std::string s;
    for (int c : b) s.push_back(static_cast<char>(c));
    return s;
}
}  // namespace

int main() {
    using namespace nui::frames;
    check(focus(true, false) == bytes({3, 0, 0, 0, 7, 1, 0}), "FOCUS bytes");
    check(drop("ab") == bytes({7, 0, 0, 0, 5, 2, 0, 0, 0, 'a', 'b'}), "DROP bytes");
    check(quit() == bytes({1, 0, 0, 0, 9}), "QUIT bytes");
    std::string h = hello(1, 0x1122334455667788ull, 0x01020304);
    check(h == bytes({17, 0, 0, 0, 1, 1, 0, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 4, 3, 2, 1}), "HELLO bytes");
    check(reply(5, true, "{}") == bytes({12, 0, 0, 0, 8, 5, 0, 0, 0, 1, 2, 0, 0, 0, '{', '}'}), "REPLY bytes");
    std::string f = file("r", "p", std::string("\0x", 2));
    check(f == bytes({17, 0, 0, 0, 3, 1, 0, 0, 0, 'r', 1, 0, 0, 0, 'p', 2, 0, 0, 0, 0, 'x'}), "FILE bytes (a NUL inside)");
    check(message("r", "[1]").size() == 4 + 1 + 5 + 7, "MESSAGE size");
    check(focusRes("ab") == bytes({7, 0, 0, 0, 10, 2, 0, 0, 0, 'a', 'b'}), "FOCUS_RES bytes");

    // Focus: any resource that gives it; keep-input only counts for a resource that has the focus.
    nui::init(nullptr, "");
    nui::setFocus("a", true, true);
    nui::setFocus("b", false, false);
    check(nui::focused(), "a has the focus");
    nui::setKeepInput("b", true);
    check(!nui::keepingInput(), "b keeps input but has no focus");
    nui::setKeepInput("a", true);
    check(nui::keepingInput(), "a keeps input");
    nui::setFocus("a", false, false);
    check(!nui::focused() && !nui::keepingInput(), "a let go");
    nui::setFocus("b", true, false);
    nui::dropAll();
    check(!nui::focused(), "the focus goes with the resources");

    printf("%s\n", g_fail ? "nui_test: FAILED" : "nui_test: all ok");
    return g_fail ? 1 : 0;
}
