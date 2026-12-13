// phone_test: our own music for the car (phone.cpp), with no game: is it found, and does its sound arrive?
//   phone_test [seconds 60] [phone | pc | browser] [part of a recording device's or a program's name]
// Play a song on the paired phone, or on this PC. Says the level it hears once a second; silenced from second 20 to 25, as out of a car.
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "phone.h"

int main(int argc, char** argv) {
    int seconds = argc > 1 ? atoi(argv[1]) : 60;
    std::string from = argc > 2 ? argv[2] : "phone";
    static std::atomic<int> frames{0}, loudest{0};
    phone::silence(false);
    phone::start(
        from == "pc" ? phone::PC : from == "browser" ? phone::PC_BROWSER : phone::PHONE,
        [](const int16_t* s, uint64_t) {
            double sum = 0;
            for (int i = 0; i < 1920; ++i) sum += static_cast<double>(s[i]) * s[i];
            int rms = static_cast<int>(std::sqrt(sum / 1920));
            if (rms > loudest) loudest = rms;
            ++frames;
        },
        [](const char* line) {
            printf("%s\n", line);
            fflush(stdout);
        },
        argc > 3 ? argv[3] : "");
    bool heard = false;
    for (int t = 1; t <= seconds; ++t) {
        bool silent = t >= 20 && t < 25;
        phone::silence(silent);
        phone::alive();
        Sleep(1000);
        int f = frames.exchange(0), l = loudest.exchange(0);
        static const char* const kStates[] = {"off", "looking", "nothing found", "no sound device", "connected", "browser only"};
        heard = heard || l > 100;
        printf("%3d s  %-20s %3d frames, level %5d%s\n", t, kStates[phone::state()], f, l, silent ? "  (silenced)" : "");
        fflush(stdout);
    }
    phone::stop();
    for (int i = 0; i < 50 && phone::state() != phone::OFF; ++i) Sleep(100);  // it lets the phone be heard again
    printf("%s\n", heard ? "The sound arrives." : "No sound arrived.");
    return heard ? 0 : 1;
}
