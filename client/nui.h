// NUI: resources' ui_page shown over the game by `vimp nui` (cli/src/nui), a WebView2 window of its own
// until there is a browser inside the game. This is vimp.asi's end: it starts that program when a
// resource with a page starts, feeds it the page files and SendNUIMessage, takes the pages' callbacks
// back for scripts.cpp, and holds the game's keys and pad while a page has the focus.
//
// The pipe frames are cli/src/nui/proto.rs's; keep the two in step.
//
// Settings (vimp.ini [vimp], or VIMP_<KEY> in the environment): nui_exe = the vimp.exe to start (`vimp play`
// sets VIMP_NUI_EXE); nui = 0 turns pages off (resources then get FiveM's calls as no-ops, as before).
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace nui {

// From the game's script thread (scripts.cpp), except where it says otherwise.
void init(void (*log)(const char* line), const std::string& dataDir);
// A program to show pages is known and pages are not turned off.
bool enabled();

// A resource with a ui_page started: its files (path -> bytes) and the page's path among them.
void addPage(const std::string& res, const std::string& page, const std::map<std::string, std::string>& files);
// It stopped (its focus goes with it).
void dropPage(const std::string& res);
// Every resource stopped (the server dropped us).
void dropAll();

// SendNUIMessage: JSON for the resource's page.
void send(const std::string& res, const std::string& json);
// SetNuiFocus / SetNuiFocusKeepInput of one resource; the pages have the focus while any resource gives it.
void setFocus(const std::string& res, bool focus, bool cursor);
void setKeepInput(const std::string& res, bool keep);
bool focused();
bool selftestPageInFront();
void requestSelftestForeground();
bool sendSelftestEscape(bool down);
void requestGameClose(); // Post WM_CLOSE to this process's game window.
bool keepingInput();

// A page's fetch('https://<res>/<name>', {body}), for the resource's RegisterNUICallback(name).
struct Callback {
    uint32_t id;
    std::string res, name, body;
};
std::vector<Callback> takeCallbacks();
// The callback's answer (ok false: no such callback, the page gets a 404).
void reply(uint32_t id, bool ok, const std::string& body);

// Every frame: hold the game's input while a page has the focus, hand the page window the front and free
// the cursor; the helper's log lines, and a line on each focus change.
void frame();

// The frame bytes (for tests).
namespace frames {
std::string hello(uint32_t version, uint64_t hwnd, uint32_t pid);
std::string window(uint64_t hwnd);
std::string file(const std::string& res, const std::string& path, const std::string& data);
std::string page(const std::string& res, const std::string& path);
std::string drop(const std::string& res);
std::string message(const std::string& res, const std::string& json);
std::string focus(bool focus, bool cursor);
std::string reply(uint32_t id, bool ok, const std::string& body);
std::string quit();
std::string focusRes(const std::string& res);
}  // namespace frames

}  // namespace nui
