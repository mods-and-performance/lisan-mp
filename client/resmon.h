#pragma once
#include <chrono>

namespace resmon {
struct Stats {
    double pending = 0, total = 0, peak = 0;
    unsigned frames = 0;
    void finish() {
        total += pending;
        if (pending > peak) peak = pending;
        ++frames;
        pending = 0;
    }
    double average() const { return frames ? total / frames : 0; }
};

// Pause the caller during nested event dispatch, even within the same VM.
struct Scope {
    using Clock = std::chrono::steady_clock;
    inline static thread_local Scope* active = nullptr;
    Stats& stats;
    Scope* parent = active;
    Clock::time_point start = Clock::now();
    explicit Scope(Stats& s) : stats(s) {
        if (parent) parent->charge(start);
        active = this;
    }
    void charge(Clock::time_point end) {
        stats.pending += std::chrono::duration<double, std::milli>(end - start).count();
    }
    ~Scope() {
        auto end = Clock::now();
        charge(end);
        active = parent;
        if (parent) parent->start = end;
    }
};
}
