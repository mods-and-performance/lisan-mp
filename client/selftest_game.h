// Included in vimp.cpp on the game script thread.
using HookAction = void (*)();
HookAction testHook(const char* name) {
    return reinterpret_cast<HookAction>(GetProcAddress(GetModuleHandleA("ViceHook.dll"), name));
}
void unattendedStart(Ped me) {
    static bool stopped = false;
    if (stopped || !me.valid() || DLC::GET_IS_LOADING_SCREEN_ACTIVE() || !CAM::IS_SCREEN_FADED_IN()) return;
    stopped = true;
    if (auto stop = testHook("stopTitleInput")) stop();
    else logf("selftest: title input unavailable in installed ViceHook");
}
bool unattendedReady(Ped me) {
    const auto& f = freeroam::g;
    return me.valid() && !DLC::GET_IS_LOADING_SCREEN_ACTIVE() && CAM::IS_SCREEN_FADED_IN() &&
        (!f.on || (f.readySince && nowMs() - f.readySince >= 3000 &&
         (f.placed || (!f.haveLocalSpawn && !f.serverSpawn))));
}
void deckKey(DWORD key) {
    settings::onKey(key, 1, 0, FALSE, FALSE, FALSE, FALSE);
    settings::onKey(key, 1, 0, FALSE, FALSE, TRUE, TRUE);
}
const gamemenu::Row* tourRow(const std::string& id) {
    for (const auto& row : actionmenu::cat().rows)
        if (row.id == id) return &row;
    return nullptr;
}
// Recompute the path after each input. Server sync can replace and reorder
// the whole catalogue between frames, especially after a purchase.
bool pickRow(const std::string& id) {
    auto target = tourRow(id);
    if (!target || !settings::g_open || settings::g_tab != settings::kActionsTab) return false;
    if (target->cat != actionmenu::categoryName()) {
        deckKey(VK_GAMEPAD_RIGHT_TRIGGER);
        return false;
    }
    auto parent = actionmenu::nav().parent();
    for (int depth = 0; target && target->parent != parent && depth < 5; ++depth)
        target = tourRow(target->parent);
    if (!target) {
        if (!parent.empty()) deckKey(VK_BACK);
        return false;
    }
    auto rows = actionmenu::visible();
    if (rows.empty()) return false;
    int pos = std::clamp(settings::g_tabSel[settings::g_tab], 0, int(rows.size()) - 1);
    if (rows[pos] != target) {
        deckKey(VK_GAMEPAD_DPAD_DOWN);
        return false;
    }
    bool leaf = target->id == id;
    deckKey(VK_GAMEPAD_A);
    return leaf;
}

void runTour(Ped me, uint64_t now) {
    using namespace tour;
    static Runner r;
    static std::string outside;
    static uint32_t clockAtClose;
    static bool started = false, entered = false, lostCamera = false, escapeHeld = false;
    if (r.step == Done) return;
    if (!started) {
        if (!unattendedReady(me) || g_myId < 0) return;
        started = true;
        r.since = now;
        logf("selftest: in world");
    }
    auto result = [&](const std::string& name, bool ok, const char* why, bool final = false) {
        if (!ok && !final && !r.expired(now)) return;
        if (ok) logf("selftest: PASS %s", name.c_str());
        else logf("selftest: FAIL %s: %s", name.c_str(), why);
        r.advance(ok, now);
    };
    const std::string home = "dyn.prop.ambrosia-bungalow";
    auto wallet = tourRow("dev.balance");
    std::string bucket = wallet ? wallet->hint : "";
    auto age = now - r.since;
    switch (r.step) {
    case Radar:
        result("minimap", radar::shouldEnsureVisible(radar_rt::buildContext(me), radar_rt::g) &&
               radar_rt::readMinimap().ok, "minimap unavailable or radar guard inactive");
        break;
    case Open:
        if (settings::g_open || ui::g_menuOpen) {
            result("F2 opens", false, "deck already open", true);
            break;
        }
        deckKey(VK_F2);
        result("F2 opens", settings::g_open && ui::g_menuOpen, "deck closed", true);
        break;
    case Left:
    case Right:
    case Actions: {
        bool right = r.step == Right;
        int expected = right ? 0 : settings::kActionsTab;
        deckKey(right ? VK_GAMEPAD_RIGHT_SHOULDER : VK_GAMEPAD_LEFT_SHOULDER);
        result(right ? "R1 leaves Actions" : r.step == Left ? "L1 enters Actions" : "L1 returns to Actions",
               settings::g_open && settings::g_tab == expected, "wrong tab", true);
        break;
    }
    case Bank:
        if (!r.sent) {
            bank = false;
            r.sent = pickRow("dev.bank1m");
        }
        result("Dev bank", r.sent && bank, r.sent ? "no exact server balance reply" :
               tourRow("dev.bank1m") ? "Dev action unreachable" : "missing Dev action");
        break;
    case Door: {
        if (!me.valid()) { result("bungalow door", false, "missing player"); break; }
        Vector3 door = vec(-453.92932f, 1160.7205f, 6.01473f);
        if (!r.sent) {
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(me, door, FALSE, FALSE, FALSE, -1.0f);
            r.sent = true;
        }
        auto at = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        result("bungalow door", age >= 1000 && std::abs(at.x-door.x) < 2 && std::abs(at.y-door.y) < 2 &&
               std::abs(at.z-door.z) < 3, "player did not reach recorded door");
        break;
    }
    case Buy: {
        if (!r.sent) r.sent = pickRow(home + ".buy");
        auto row = tourRow(home);
        result("Home buy", r.sent && row && !tourRow(home + ".buy") && row->label.find("(Yours)") != std::string::npos,
               r.sent ? "ownership not confirmed" : "buy row unavailable");
        break;
    }
    case Enter: {
        if (!r.sent && !bucket.empty()) {
            outside = bucket;
            r.sent = pickRow(home + ".enter");
        }
        auto inside = tourRow("dyn.entered");
        entered = r.sent && !bucket.empty() && bucket != outside && inside &&
                  inside->label == "Inside: ambrosia-bungalow";
        result("Home enter", entered, "no bungalow bucket transition");
        break;
    }
    case Exit:
        if (!r.sent) r.sent = pickRow("home.exit");
        result("Home exit", entered && r.sent && !outside.empty() && bucket == outside && !tourRow("dyn.entered"),
               "original routing bucket not restored");
        break;
    case CloseMenu:
    case ClosePhone: {
        bool phoneOpen = r.step == ClosePhone;
        const char* name = phoneOpen ? "phone Circle" : "deck Circle";
        if (!r.sent) {
            auto pulse = testHook("pulseCircle");
            if (!pulse || !(phoneOpen ? nui::focused() : settings::g_open)) {
                result(name, false, "missing pad hook or UI already closed", true);
                break;
            }
            if (phoneOpen && !nui::selftestPageInFront()) {
                result(name, false, "phone window never took foreground");
                break;
            }
            logf("selftest: checking %s", name);
            clockAtClose = MISC::GET_GAME_TIMER();
            pulse();
            if (phoneOpen) {
                if (!nui::sendSelftestEscape(true)) {
                    result(name, false, "page not foreground or Escape injection failed", true);
                    break;
                }
                escapeHeld = true;
            } else deckKey(VK_GAMEPAD_B);
            lostCamera = false;
            r.since = now;
            r.sent = true;
            break;
        }
        if (escapeHeld && (age >= 100 || !nui::focused())) {
            escapeHeld = false;
            if (!nui::sendSelftestEscape(false)) {
                result(name, false, "Escape release failed", true);
                break;
            }
        }
        if (radar_rt::guardedGameplayCam() != 1) lostCamera = true;
        // The deck deliberately holds input for twenty frames after release.
        if (age < 1800 || (!phoneOpen && ui::g_menuOpen && age < 5000)) break;
        bool closed = !nui::focused() && !settings::g_open && !ui::g_menuOpen;
        uint32_t elapsed = uint32_t(MISC::GET_GAME_TIMER()) - clockAtClose;
        result(name, closed && elapsed >= age / 2 && !lostCamera,
               closed ? "possible pause: game clock or camera stopped" : "UI still open", true);
        break;
    }
    case Phone:
        if (!r.sent && nui::focused()) {
            result("F1 phone", false, "focus was already held", true);
            break;
        }
        if (!r.sent) nui::requestSelftestForeground();
        f1 = !r.sent;
        r.sent = true;
        if (age > 0 && !f1) result("F1 phone", nui::focused(), "no NUI focus");
        break;
    case Hold:
        if (!nui::focused() || age >= 2000) result("phone holds focus", nui::focused(), "focus lost within 2s", true);
        break;
    case App: {
        std::string app = apps[r.app];
        if (!r.sent) {
            page.clear();
            nui::send("lisan-phone", "{\"action\":\"selftest\",\"app\":\"" + app + "\"}");
            r.sent = true;
        }
        bool failed = page == r.answer(false);
        result("phone " + app, page == r.answer(true) && nui::focused(),
               failed ? "RPC or visible list missing" : "no matching render reply with focus", failed);
        break;
    }
    case Emote:
        if (!r.sent) {
            if (!me.valid() || ui::g_typing || ui::g_menuOpen || nui::focused() || emotes::local.code == 2 ||
                TASK::GET_IS_TASK_ACTIVE(me, 130)) {
                result("emote cower", false, "chat blocked or already cowering", true);
                break;
            }
            ui::onKey(ui::g_chatKey, 1, 0, FALSE, FALSE, FALSE, FALSE);
            if (!ui::g_typing) {
                result("emote cower", false, "chat did not open", true);
                break;
            }
            ui::g_entry = "/e cower";
            ui::onKey(VK_RETURN, 1, 0, FALSE, FALSE, FALSE, FALSE);
            r.sent = true;
        }
        // docs/EMOTES.md: cower starts tasks 46 + 130 while _IS_PED_COWERING
        // stays false. Duck shares 46 but starts 131 instead of 130.
        result("emote cower", me.valid() && emotes::local.ped == me && emotes::local.code == 2 &&
               TASK::GET_IS_TASK_ACTIVE(me, 46) && TASK::GET_IS_TASK_ACTIVE(me, 130),
               emotes::local.code == 2 ? "ped did not report cowering" : "command rejected or emote cancelled");
        break;
    case Scripts:
        result("clean scripts", scripts::lastError().empty(), "see client Lua errors above", true);
        logf("selftest: done %d pass %d fail", r.pass, r.fail);
        if (iniString("selftest_quit", "0") == "1") nui::requestGameClose();
        break;
    case Done: break;
    }
}
