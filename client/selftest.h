#pragma once
#include <cstdint>
#include <string>

namespace tour {
inline bool enabled = false, bank = false, f1 = false;
inline std::string page;
inline bool bankReply(const std::string& line, int player) {
    return line == "Player " + std::to_string(player) + " bank: 1000000";
}
inline const char* const apps[] = {
    "calls", "feed", "gallery", "market", "events", "races", "messages",
    "contacts", "bank", "services", "homes", "business", "garage"
};
enum Step { Radar, Open, Left, Right, Actions, Bank, Door, Buy, Enter, Exit,
            CloseMenu, Phone, Hold, App, ClosePhone, Emote, Scripts, Done };
struct Runner {
    Step step = Radar;
    unsigned app = 0;
    int pass = 0, fail = 0;
    uint64_t since = 0;
    bool sent = false;
    bool expired(uint64_t now) const { return now - since >= 16000; }
    std::string answer(bool ok) const {
        return std::string("[lisan-phone] render ") + apps[app] + (ok ? " ok" : " failed");
    }
    void advance(bool ok, uint64_t now) {
        if (step == Done) return;
        ok ? ++pass : ++fail;
        since = now;
        sent = false;
        if (step == App && ++app < sizeof(apps) / sizeof(*apps)) return;
        step = static_cast<Step>(step + 1);
    }
};
}
