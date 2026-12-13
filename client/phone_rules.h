// What phone.cpp may read and mute, apart from Windows: phone_rules_test.cpp.
#pragma once
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include "phone.h"

namespace phonerules {

// ---- which program's sound -------------------------------------------------------------------------------------------
// Programs that play music, and what Windows' media controls call them where that is another name. Chat programs are
// not here on purpose: a call must not be heard in the car.
struct App { const char *exe, *media; bool browser = false; };
inline constexpr App kApps[] = {
    {"spotify", "spotify"}, {"applemusic", "applemusic"}, {"itunes", "itunes"}, {"amazon music", "amazon"}, {"tidal", "tidal"}, {"deezer", "deezer"},
    {"youtube music", "youtube"}, {"foobar2000", "foobar2000"}, {"winamp", "winamp"}, {"musicbee", "musicbee"}, {"aimp", "aimp"}, {"vlc", "vlc"},
    {"microsoft.media.player", "zunemusic"}, {"wmplayer", "mediaplayer"},
    {"chrome", "chrome", true}, {"msedge", "msedge", true}, {"firefox", "308046b0af4a39cb", true}, {"opera", "opera", true},
    {"brave", "brave", true}, {"vivaldi", "vivaldi", true}};

constexpr int kNever = 1000;
// How soon `exe` is taken (0 first; kNever: not at all). `which`: only that one, by its whole name. Without
// `browsers` (the choice that warns of it) only the music programs above, named or not: a browser is heard whole, a call in
// one of its tabs too, and a program not known here may be one.
inline int rank(const std::string& exe, const std::string& which, bool browsers) {
    int at = kNever;
    for (int a = 0; a < static_cast<int>(std::size(kApps)); ++a)
        if (exe == kApps[a].exe && (browsers || !kApps[a].browser)) at = a;
    if (which.empty()) return at;
    return exe == which && (browsers || at < kNever) ? 0 : kNever;
}
inline std::string mediaOf(const std::string& exe) {
    for (auto& a : kApps)
        if (exe == a.exe) return a.media;
    return exe;
}

// Windows uses both executable names and packaged app IDs. Avoid matching
// another program just because its name contains the requested one.
inline bool matchesApp(const std::string& id, const std::string& media) {
    if (media.empty()) return false;
    if (id == media || id == media + ".exe") return true;
    if (media == "zunemusic" && id.find("microsoft.zunemusic_") == 0) return true;
    if (media == "applemusic" && id.find("appleinc.applemusic_") == 0) return true;
    if (media == "spotify" && id.find("spotifyab.spotifymusic_") == 0) return true;
    return false;
}

enum class Song { None, Playing, Paused };
enum class Action { None, Play, Pause, Next, Previous };

inline Action action(phone::Command command, Song song, bool allowed) {
    if (!allowed || song == Song::None) return Action::None;
    if (command == phone::Command::Next) return Action::Next;
    if (command == phone::Command::Previous) return Action::Previous;
    return song == Song::Playing ? Action::Pause : Action::Play;
}

// ---- the phone's mute ------------------------------------------------------------------------------------------------
// Windows keeps a device muted after us. So a mute of ours is remembered in a file, one for each device, for a game that
// went down meanwhile; and who muted a device themselves finds it muted.
struct Device {
    std::string id;                      // Windows' own, always the same for one device
    std::function<bool(bool&)> get;      // false: Windows would not say
    std::function<bool(bool)> set;       // false: Windows would not do it
};
class Mute {
public:
    Mute(Device d, const std::filesystem::path& dir) : dev_(std::move(d)) {
        uint64_t h = 14695981039346656037ull;  // FNV-1a
        for (unsigned char c : dev_.id) h = (h ^ c) * 1099511628211ull;
        char name[64];
        snprintf(name, sizeof name, "vimp-phone-muted-%016llx", static_cast<unsigned long long>(h));
        file_ = dir / name;
        if (settle() && ours_) set(false);
    }
    bool theirs() const { return theirs_; }  // muted by someone else when we came
    bool unsaved() const { return unsaved_; }  // not muted, as it could not be remembered
    // false: it did not work, to be tried again.
    bool set(bool on) {
        if (!settle()) return false;
        if (on == ours_) return true;
        if (on) {
            bool is = false;
            if (!dev_.get(is)) return false;
            if (is) return true;  // muted by someone else: theirs to undo
            // Before the mute: we may end right after it.
            unsaved_ = !remember();
            if (unsaved_) return false;
        }
        if (!dev_.set(on)) {
            if (on) forget();
            return false;
        }
        ours_ = on;
        if (!on) forget();
        return true;
    }
    // We are done with the device: not left muted by us if Windows lets us, `wait` between the tries. false: it may be,
    // and the file stays for the next time.
    template <typename F>
    bool release(F&& wait) {
        for (int i = 0; i < kReleases; ++i) {
            if (i) wait();
            if (set(false) || (!known_ && !left())) return true;
        }
        return false;
    }
    static constexpr int kReleases = 6;

private:
    // Whose mute it was that we found: asked until Windows says. false: not yet.
    bool settle() {
        bool is = false;
        if (known_) return true;
        if (!dev_.get(is)) return false;
        known_ = true;
        if (!is) forget();
        else if (left()) ours_ = true;
        else theirs_ = true;
        return true;
    }
    bool left() const {
        std::ifstream f(file_);
        std::string id;
        return std::getline(f, id) && id == dev_.id;
    }
    bool remember() {
        std::ofstream f(file_, std::ios::trunc);
        f << dev_.id;
        f.close();
        if (!f.fail() && left()) return true;
        forget();
        return false;
    }
    void forget() {
        std::error_code ec;
        std::filesystem::remove(file_, ec);
    }
    Device dev_;
    std::filesystem::path file_;
    bool known_ = false, ours_ = false, theirs_ = false, unsaved_ = false;
};

// ---- a program's pause -----------------------------------------------------------------------------------------------
enum class Told { DONE, NOTHING, FAILED };  // it obeyed; there was nothing to do; to be tried again

// Only what we paused goes on again, and what its owner starts or pauses meanwhile is theirs.
class Pause {
public:
    // `tell(play)`: to the program. false: it did not work, to be tried again.
    template <typename F>
    bool set(bool silent, F&& tell) {
        if (silent == ours_) return true;
        Told t = tell(!silent);
        if (t == Told::FAILED) return false;
        ours_ = silent && t == Told::DONE;
        return true;
    }
    bool ours() const { return ours_; }

private:
    bool ours_ = false;
};

// Carries a wish out when it changes, and again every second until it worked.
class Carry {
public:
    template <typename F>
    void step(bool want, uint64_t now, F&& apply) {
        if (want == is_ && known_) return;
        if (tried_ && want == last_ && now < next_) return;
        tried_ = true, last_ = want, next_ = now + 1000;
        known_ = apply(want);
        if (known_) is_ = want;
    }

private:
    bool known_ = false, is_ = false, tried_ = false, last_ = false;
    uint64_t next_ = 0;
};

}  // namespace phonerules
