// The player's own music for the car (docs/MUSIC.md), read for the others to hear:
// - their phone: this PC is its Bluetooth speaker, as a car is, and what it plays is read back;
// - this PC: the one program that plays music, never all of the PC's sound: no calls, no game. A browser only if asked
//   for: it is heard whole, a call in one of its tabs too.
// No game in here: phone_test.cpp runs it alone.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace phone {

enum State { OFF, LOOKING, NOTHING, NO_SOUND, READY, BROWSER_ONLY };
enum Source { NONE = 0, PHONE = 1, PC = 2, PC_BROWSER = 3 };
enum class Command { Toggle, Next, Previous };

// Commands and results cross threads as values. Media sessions stay on the worker.
bool request(Command command);
std::string takeNotice();

// `frame`: 20 ms, 48 kHz, stereo, from a thread of this file's. `which`, if not empty: PHONE: part of the name of a
// recording device to read instead of a Bluetooth phone (a cable in the line input); PC: only this program, a browser
// or not, by its whole name ("spotify").
void start(Source from, std::function<void(const int16_t* stereo, uint64_t now)> frame, void (*log)(const char*), const std::string& which);
// Asks it to end, without waiting for it (it may be in the middle of connecting): it gives no frame after this.
void stop();
// The caller is there: at least every few seconds. Else the thread lets go of everything and waits (ViceHook drops a
// mod without a word when it loads them again).
void alive();
// Not heard, neither here nor by the others. Windows plays the phone by itself, so it is silenced where it comes in; a
// program on this PC is paused, and goes on when this is over, if it lets Windows do that.
void silence(bool on, bool radio = false);
State state();

}  // namespace phone
