#include "resmon.h"
int main() {
    resmon::Stats s;
    if (s.average()) return 1;
    s.pending += 0.25;
    s.pending += 0.75;
    s.finish();
    s.finish();
    if (s.average() != 0.5 || s.peak != 1 || s.pending) return 2;
    s = {};
    if (s.frames || s.peak || s.average()) return 3;
    resmon::Stats other;
    {
        resmon::Scope outer(s);
        {
            resmon::Scope inner(other);
            if (resmon::Scope::active != &inner) return 4;
        }
        if (resmon::Scope::active != &outer) return 5;
    }
    if (resmon::Scope::active) return 6;
    return 0;
}
