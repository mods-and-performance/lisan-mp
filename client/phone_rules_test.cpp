// phone_rules_test: which program's sound is taken, and whose mute is undone (phone_rules.h), no phone and no game.
#include <cstdio>

#include "phone_rules.h"
#include "radio_gate.h"

using namespace phonerules;

int fails = 0;
void check(const char* what, bool ok) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++fails;
}

struct Fake {
    bool muted = false, refuses = false;
    int tries = 0, deaf = 0, refuse = 0;  // the next so many: will not say, will not do
    Device as(const char* id) {
        return {id, [this](bool& is) { return deaf ? --deaf, false : (is = muted, true); }, [this](bool on) { return ++tries, refuses ? false : refuse ? --refuse, false : (muted = on, true); }};
    }
};

int main() {
    using phone::Command;
    auto personal = carradio::output(true, true, false, false, false);
    check("my music with the radio off", personal.send && !personal.pause);
    auto game = carradio::output(false, true, false, false, false);
    check("game radio selected even before a station starts", !game.send && game.pause);
    auto station = carradio::output(true, true, true, true, false);
    check("active or unknown radio wins", !station.send && station.pause);
    auto entry = carradio::output(true, true, true, false, false);
    check("entry waits to send without pausing a song", !entry.send && !entry.pause);
    auto foot = carradio::output(false, false, false, false, false);
    check("on foot never sends or takes a new player", !foot.send && !foot.pause);
    auto occupied = carradio::output(true, true, false, false, true);
    check("another musician wins", !occupied.send && occupied.pause);
    check("next and previous without a song do nothing", action(Command::Next, Song::None, true) == Action::None &&
          action(Command::Previous, Song::None, true) == Action::None);
    check("blocked music ignores every command", action(Command::Next, Song::Playing, false) == Action::None &&
          action(Command::Previous, Song::Paused, false) == Action::None && action(Command::Toggle, Song::Paused, false) == Action::None);
    check("play and pause follow actual Windows state", action(Command::Toggle, Song::Playing, true) == Action::Pause &&
          action(Command::Toggle, Song::Paused, true) == Action::Play && action(Command::Toggle, Song::None, true) == Action::None);
    check("next and previous reach their own actions", action(Command::Next, Song::Playing, true) == Action::Next &&
          action(Command::Previous, Song::Paused, true) == Action::Previous);
    check("targeted media controls", matchesApp("msedge", "msedge") && matchesApp("chrome.exe", "chrome") &&
          matchesApp("spotifyab.spotifymusic_zpdnekdrzrea0!spotify", "spotify") && !matchesApp("chrome", "msedge") &&
          !matchesApp("mychromehelper", "chrome") && !matchesApp("msedgewebview2", "msedge") &&
          !matchesApp("msedge.helper", "msedge"));

    carradio::Gate gate;
    const carradio::Sample off{0, 0, 0, 0, 17};
    check("wait for car entry", gate.blocked(off, true, 0) && !gate.blocked(off, false, 500));
    check("fallback radio on at the same station", gate.blocked({0, 1, 1, 0, 17}, false, 600));
    check("passing stations", gate.blocked(off, false, 700) && gate.blocked({0, 0, 0, 1, 17}, false, 900)
          && gate.blocked(off, false, 1200) && !gate.blocked(off, false, 1700));
    check("same station in a new car", gate.blocked(off, true, 1800));
    check("missing radio or failed read", gate.blocked({0, 0, 0, 0, 255}, false, 2400)
          && gate.blocked({0, -1, 0, 0, 17}, false, 3000));
    check("station changes restart the delay", gate.blocked(off, false, 3100)
          && gate.blocked({0, 0, 0, 0, 18}, false, 3600) && !gate.blocked({0, 0, 0, 0, 18}, false, 4100));
    {
        carradio::Doubt d;
        const carradio::Sample none{0, 0, 0, 0, 255};
        check("just got in, the radio says nothing yet: the song is not paused", !d.playing(none, true, 5000) && !d.playing(none, false, 5900));
        check("still nothing after a second: taken as on", d.playing(none, false, 6000));
        check("just got in, the radio is on: paused at once", d.playing({0, 1, 1, 0, 17}, true, 9000) && d.playing({0, 1, 1, 0, 255}, true, 9100));
        check("off", !d.playing(off, false, 20000));
    }
    check("direct radio overrides fallback", gate.blocked({1, 0, 0, 0, 18}, false, 4200));

    {
        bool plays = true;
        auto tell = [&](bool play) { return plays == play ? Told::NOTHING : (plays = play, Told::DONE); };
        Pause p;
        check("radio on: paused; off: goes on", p.set(true, tell) && !plays && p.set(false, tell) && plays);
        p.set(true, tell), plays = true;
        check("started by its owner meanwhile: left playing", p.set(false, tell) && plays && !p.ours());
        check("and paused at the next radio", p.set(true, tell) && !plays);
        p.set(false, tell), plays = false;
        check("paused by its owner: nothing to do, not asked again", p.set(true, tell) && !p.ours());
        check("and not started by us", p.set(false, tell) && !plays);
        plays = true;
        check("it will not: to be tried again", !p.set(true, [](bool) { return Told::FAILED; }) && !p.ours());
    }
    check("a music program is taken, a browser after it", rank("spotify", "", true) < rank("chrome", "", true) && rank("chrome", "", true) < kNever);
    check("music app: no browser", rank("chrome", "", false) == kNever && rank("msedge", "", false) == kNever);
    check("music app, with music_app=chrome: still no browser", rank("chrome", "chrome", false) == kNever);
    check("music app or browser, with music_app=chrome: Chrome only", rank("chrome", "chrome", true) == 0 && rank("spotify", "chrome", true) == kNever);
    check("music_app is a whole name", rank("spotify", "spot", false) == kNever && rank("spotify", "spotify", false) == 0);
    check("a program not known here, named: not as a music app", rank("chromium", "chromium", false) == kNever && rank("chromium", "chromium", true) == 0);
    check("a chat program is never taken by itself", rank("discord", "", true) == kNever && rank("ms-teams", "", true) == kNever);

    auto dir = std::filesystem::temp_directory_path() / "vimp-phone-rules-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    auto files = [&] { return std::distance(std::filesystem::directory_iterator(dir), {}); };

    Fake a, b;
    {
        Mute m(a.as("A"), dir);
        m.set(true);
        check("muted, and remembered", a.muted && files() == 1);
        m.set(false);
        check("heard again, and forgotten", !a.muted && files() == 0);
        m.set(true);
    }  // the game goes down here
    b.muted = true;
    {
        Mute m(b.as("B"), dir);
        check("A was left muted by us, B by its owner: B stays muted", b.muted && m.theirs());
        m.set(true), m.set(false);
        check("whatever we do", b.muted && a.muted && files() == 1);
        b.muted = false;
        m.set(true);
        check("B unmuted by its owner: ours to mute from then on", b.muted && files() == 2);
        m.set(false);
        check("and A is still remembered", !b.muted && files() == 1);
    }
    {
        Mute m(a.as("A"), dir);
        check("A comes back: its mute was ours, undone", !a.muted && !m.theirs() && files() == 0);
    }
    a.muted = true;
    {
        Mute m(a.as("A"), dir);
        check("A muted by its owner later: left alone", a.muted && m.theirs());
    }
    a.muted = false, a.refuses = true;
    {
        Mute m(a.as("A"), dir);
        m.set(true);
        check("Windows would not mute it: nothing is remembered", !a.muted && files() == 0);
    }
    {
        Fake c;
        Mute m(c.as("C"), dir / "not there");
        check("it cannot be remembered: not muted", !m.set(true) && !c.muted && !c.tries && m.unsaved());
    }
    {  // as phone.cpp's read() does, every 8 ms
        Fake c;
        Mute m(c.as("C"), dir);
        Carry carry;
        uint64_t now = 5000;
        auto run = [&](bool silent, int ms) {
            for (int t = 0; t < ms; t += 8, now += 8) carry.step(silent, now, [&](bool on) { return m.set(on); });
        };
        run(true, 100);
        check("out of the car: muted, asked once", c.muted && c.tries == 1);
        c.refuses = true;
        run(false, 2500);
        check("in the car, Windows will not unmute: asked again each second", c.muted && c.tries == 4);
        c.refuses = false;
        run(false, 1100);
        check("until it does, and then no more", !c.muted && c.tries == 5 && files() == 0);
        run(false, 3000);
        check("no more at all", c.tries == 5);
        c.muted = true;
        run(true, 3000), run(false, 3000);
        check("a mute of its owner's is never touched", c.muted && c.tries == 5);
    }
    for (bool marker : {true, false}) {  // Windows does not say at first whether it is muted
        Fake d;
        if (marker) Mute(d.as("D"), dir).set(true);  // and the game goes down
        d.muted = true, d.deaf = 1;
        Mute m(d.as("D"), dir);
        Carry carry;
        for (uint64_t now = 5000; now < 8000; now += 8) carry.step(false, now, [&](bool on) { return m.set(on); });
        if (marker) check("a mute of ours, known late: undone", !d.muted && !m.theirs() && files() == 0);
        else check("its owner's, known late: left alone", d.muted && m.theirs() && !d.tries);
    }
    {
        Fake d;
        Mute(d.as("D"), dir).set(true);
        d.deaf = 1;
        Mute m(d.as("D"), dir);
        check("ours, known late, out of the car: stays muted, ours", m.set(true) && d.muted && !m.theirs() && files() == 1);
        check("and undone at the end", m.release([] {}) && !d.muted && files() == 0);
    }
    {
        Fake d;
        Mute m(d.as("D"), dir);
        int waits = 0;
        m.set(true), d.refuse = 1;
        check("switched off while muted, refused once: undone at the second try", m.release([&] { ++waits; }) && !d.muted && waits == 1 && files() == 0);
        m.set(true), d.refuses = true, waits = 0;
        check("refused for good: given up, and remembered", !m.release([&] { ++waits; }) && waits == Mute::kReleases - 1 && files() == 1);
        d.refuses = false;
        Mute next(d.as("D"), dir);
        check("so the next time undoes it", !d.muted && files() == 0);
        d.muted = true;
        Mute owner(d.as("D"), dir);
        check("its owner's mute is released as it is", owner.release([] {}) && d.muted);
        d.deaf = 1000;
        Mute none(d.as("E"), dir);
        waits = 0;
        check("a device that never says, and nothing of ours: no waiting", none.release([&] { ++waits; }) && !waits);
    }
    std::filesystem::remove_all(dir);
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
