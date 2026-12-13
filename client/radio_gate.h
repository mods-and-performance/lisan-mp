#pragma once
#include <cstdint>

namespace carradio {

struct Output {
    bool send;
    bool pause;
};

// A newly entered car needs a stable reading before we transmit. Avoid
// interrupting local playback during that wait if the radio is already off.
inline Output output(bool myMusic, bool inCar, bool blocked, bool playing, bool other) {
    bool pause = inCar && (!myMusic || playing || other);
    return {inCar && !blocked && !pause, pause};
}

// A station can stay selected after switch-off. Only the radio flags grant
// playback. Require a stable off interval across station changes and entry.
struct Sample {
    int direct, enabled, playing, tuning, station;

    bool readable() const {
        return direct >= 0 && enabled >= 0 && playing >= 0 && tuning >= 0 && station >= 0 && station < 255;
    }
    bool active() const { return direct || enabled || playing || tuning; }
};

// The radio says nothing (station 255) for a moment after getting in: that alone does not pause the music. It is not
// sent meanwhile either (Gate).
class Doubt {
    uint64_t since_ = 0;

public:
    bool playing(Sample s, bool changedCar, uint64_t now) {
        if (changedCar) since_ = now;
        return s.readable() ? s.active() : s.direct > 0 || s.enabled > 0 || s.playing > 0 || s.tuning > 0 || now - since_ >= 1000;
    }
};

class Gate {
    int station_ = -1;
    uint64_t resumeAt_ = 0;

public:
    bool blocked(Sample s, bool changedCar, uint64_t now) {
        if (!s.readable() || s.active()) {
            station_ = -1;
            return true;
        }
        if (changedCar || station_ != s.station) {
            station_ = s.station;
            resumeAt_ = now + 500;
        }
        return now < resumeAt_;
    }
};

}  // namespace carradio
