// perfspan.h: where a frame's time goes, for vimp.cpp's 10 s "perf" lines. Measurement only: nothing here changes
// what the mod does. A Span adds the time between its making and its end to a Section (QueryPerformanceCounter).
// Some sections wait across a script yield (the spawner): those are labelled elapsed, not work.
#pragma once
#include <windows.h>
#include <algorithm>

namespace perfspan {

struct Section {
    double ms = 0, most = 0;
    int n = 0;
    void add(double v) { ms += v, most = std::max(most, v), ++n; }
    void clear() { *this = Section{}; }
};

inline double qpcMs(const LARGE_INTEGER& a, const LARGE_INTEGER& b) {
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
}

struct Span {
    Section& s;
    LARGE_INTEGER t0;
    explicit Span(Section& sec) : s(sec) { QueryPerformanceCounter(&t0); }
    ~Span() {
        LARGE_INTEGER t1;
        QueryPerformanceCounter(&t1);
        s.add(qpcMs(t0, t1));
    }
    Span(const Span&) = delete;
    Span& operator=(const Span&) = delete;
};

// The main tick's parts that grow with the crowd.
inline Section g_drive, g_look, g_moods, g_hostStep, g_hideFar, g_people, g_delete, g_sweep;

}  // namespace perfspan
