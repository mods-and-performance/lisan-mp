#pragma once
#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

void vhLog(const char* fmt, ...);

// core.cpp
struct NativeInfo {
    uint64_t id;
    const char* name;
    const char* params;  // one letter per parameter: i int, h hash, f float, b bool, a any, e entity, v vector3
    const char* ret;     // "" none, a parameter letter, or "cN" for N raw cells
    const char* confidence;
};
struct NativeContext {
    uint64_t* args;
    uint64_t* ret;
    int32_t argc;
    int32_t retc;
};
using Handler = void (*)(NativeContext*);
const NativeInfo* nativeInfo(uint64_t id);
const NativeInfo* nativeByName(const std::string& upper);
const NativeInfo* nativeTable(size_t* count);
void* nativeHandler(uint64_t id);  // the bound handler (hooks may sit in front of it), or null
bool nativeHooked(uint64_t id);    // ViceHook's own tick hook is on this native
uint8_t* gameBase();
const std::wstring& vhDir();       // folder of ViceHook.dll
void requestReload();              // plugins reload at the end of this tick
extern thread_local bool t_ours;   // set while ViceHook or a plugin is the caller: the tracer skips those calls
int cellsOf(const char* type);     // cells a parameter or return type takes

// overlay.cpp
void overlayStart();
void overlayBeginFrame();  // script thread, before scripts run
void overlayToasts();      // script thread: adds the notifications still showing to this frame
void overlayEndFrame();    // script thread, after: publishes the frame's draw list

// input.cpp
void inputStart();         // after MH_Initialize
bool keyDownRaw(int vk);   // never blocked
WORD padButtonsRaw();      // XINPUT_GAMEPAD_* of every pad (XInput and the layer's SDL 3), never blocked
uint8_t padTriggersRaw();  // bit 0 left, bit 1 right trigger pressed
void inputEndFrame();

int nativeLastFault();             // the exception code of the last nativeCall, 0 when it returned

// console.cpp
void consoleStart();
bool consoleOpen();
void consoleToggle();
void consoleKey(int vk);   // a key went down while the console is open
void consolePrint(const std::string& line);
// Cells as the types say (a parameter letter string, or a return type); raw hex when the cells don't fit.
std::string formatCells(const char* types, const uint64_t* cells, int count);
std::vector<std::string> consoleTokens(const std::string& line);
// Argument cells for a native's parameter letters from args[first..]. Words that need the game
// (me, veh, here, $1, &0) go through lookup, which fills up to two cells or returns false.
bool consoleArgs(const char* params, const std::vector<std::string>& args, size_t first,
                 const std::function<bool(const std::string& word, char type, uint64_t out[2])>& lookup,
                 std::vector<uint64_t>& cells, std::string& error);

// spawn.cpp: the game's TLS slot, found rather than assumed (it differs between VIctory runs and darner)
uint64_t vhScriptProgram();  // the calling script program, or 0
uint8_t* vhGameBlock();      // the game's TLS block for this thread, or null

// trace.cpp: each returns a line for the console
std::string traceNatives(const std::string& pattern);  // a NAME, a NAME_PREFIX*, ~TEXT anywhere in it, or 0x<id>
void traceGate(bool open);
std::string traceCountStart(int seconds);
std::string traceStop();
std::string traceStatus();
void traceTick();          // script thread: ends a count when its time is up
