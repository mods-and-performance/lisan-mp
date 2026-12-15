// gphone_test: the /gphone research probe's parts with no game in them (gphone.h): the command, hashes, the trace
// windows, the overlay's selection. Exit code 0 when all pass.
#include "gphone.h"

#include <cstdio>

static int g_fail = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } \
    } while (0)

int main() {
    using namespace gphone;

    // Commands.
    CHECK(parse("hello").kind == Kind::NotOurs);
    CHECK(parse("/gphones").kind == Kind::NotOurs);
    CHECK(parse("/gphone").kind == Kind::Status);
    CHECK(parse("gphone status").kind == Kind::Status);
    CHECK(parse("/GPHONE  watch").kind == Kind::Watch);
    CHECK(parse("/gphone trace").kind == Kind::Trace);
    CHECK(parse("/gphone ui").kind == Kind::Ui);
    CHECK(parse("/gphone what").kind == Kind::Help);
    Cmd c = parse("/gphone count");
    CHECK(c.kind == Kind::Count && c.seconds == 8 && c.label.empty());
    c = parse("/gphone count 12 open");
    CHECK(c.seconds == 12 && c.label == "open");
    c = parse("/gphone count closed");
    CHECK(c.seconds == 8 && c.label == "closed");
    CHECK(parse("/gphone count 1").seconds == 2 && parse("/gphone count 999").seconds == 60);
    c = parse("/gphone open ctl INPUT_CELLPHONE_UP");
    CHECK(c.kind == Kind::Open && lower(c.a) == "ctl" && c.b == "INPUT_CELLPHONE_UP");

    // Hashes: joaat as RAGE has it (lowercased), and 0x.. taken as is.
    CHECK(joaat("") == 0);
    CHECK(joaat("adder") == 0xB779A091u);  // GTA V's Adder, a well-known joaat
    CHECK(joaat("player_zero") == joaat("PLAYER_ZERO"));
    CHECK(controlHash("0xDEADBEEF") == 0xDEADBEEFu);
    CHECK(controlHash("INPUT_PHONE") == joaat("input_phone"));
    CHECK(scriptName(joaat("cellphone_controller")) != nullptr);
    CHECK(scriptName(12345u) == nullptr);
    CHECK(controlNames().size() > 20 && std::string(controlNames()[0]) == "INPUT_MOVE_LR");

    // Trace windows: arming waits for the hooks, a 4 s baseline, then one capture per opening with a 1.5 s tail.
    TraceWindow w;
    CHECK(w.step(true, false, 0).marker.empty() && w.phase == Phase::Off);
    w.start(1000);
    TraceWindow::Out o = w.step(false, false, 1010);
    CHECK(w.phase == Phase::Arming && !o.gateChange);
    o = w.step(true, false, 1100);
    CHECK(w.phase == Phase::Baseline && o.gateChange && o.gateOpen && o.marker == "=== gphone: baseline begin");
    o = w.step(true, true, 3000);  // the phone opening during the baseline does not end it early
    CHECK(w.phase == Phase::Baseline && !o.gateChange);
    o = w.step(true, false, 5100);
    CHECK(w.phase == Phase::Waiting && o.gateChange && !o.gateOpen && o.marker == "=== gphone: baseline end");
    o = w.step(true, true, 6000);
    CHECK(w.phase == Phase::Capture && o.gateOpen && w.captures == 1 && o.marker.find("capture 1 begin") != std::string::npos);
    CHECK(!w.step(true, false, 6500).gateChange);  // closed: the tail starts
    CHECK(!w.step(true, true, 6600).gateChange);   // open again within the tail: still the same capture
    CHECK(!w.step(true, false, 6700).gateChange);
    CHECK(!w.step(true, false, 8100).gateChange);  // 1.4 s after closing
    o = w.step(true, false, 8300);
    CHECK(w.phase == Phase::Waiting && o.gateChange && !o.gateOpen && o.marker.find("capture 1 end") != std::string::npos);
    o = w.step(true, true, 9000);
    CHECK(w.captures == 2 && o.marker.find("capture 2 begin") != std::string::npos);
    o = w.stop();
    CHECK(w.phase == Phase::Off && o.gateChange && !o.gateOpen && o.marker.find("2 captures") != std::string::npos);
    CHECK(!w.stop().gateChange);
    TraceWindow early;
    early.start(0);
    CHECK(early.step(true, true, 5).marker.find("WARNING") != std::string::npos);

    // The overlay's selection wraps both ways and reports the row chosen.
    Nav n;
    int pressed = 0;
    CHECK(n.step(true, false, false, 5, pressed) == 4 && pressed == -1);
    CHECK(n.step(false, true, false, 5, pressed) == 0);
    CHECK(n.step(false, true, true, 5, pressed) == 1 && pressed == 1);
    CHECK(n.step(false, false, false, 0, pressed) == 0 && pressed == -1);
    CHECK(demoRows().size() == 5 && demoRows()[3].button != nullptr);

    std::printf(g_fail ? "gphone_test: %d FAILED\n" : "gphone_test: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
