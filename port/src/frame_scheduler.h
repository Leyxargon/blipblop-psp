#pragma once

#include <cstdint>

namespace PspFrame {

constexpr unsigned cadence = 2;

struct Work {
    std::uint64_t started = 0;
    unsigned simulationUs = 0;
    unsigned requested = 0, executed = 0;
    bool catchUpClamped = false;
};

constexpr unsigned forwardDistance(std::uint32_t from, std::uint32_t to) {
    const auto distance = to - from;
    return distance < 0x80000000u ? distance : 0;
}

struct Deadline {
    bool anchored = false;
    std::uint32_t target = 0;
    std::uint64_t predictedUs = 0;

    bool mustWaitToQueue(std::uint32_t now) const {
        return anchored && forwardDistance(now, target) > 1;
    }

    unsigned lateness(std::uint32_t observed) const {
        return anchored ? forwardDistance(target, observed) : 0;
    }
};

class Scheduler {
public:
    void reset() { anchored_ = false; }

    Deadline deadline(std::uint32_t now, std::uint64_t workStart, unsigned periodUs) const {
        // A gap before work starts can be a suspend or an input-only transition.
        // Long frames that already started are still counted as late.
        constexpr unsigned idleResetUs = 500'000;
        if (!anchored_ || now - last_ >= 0x80000000u ||
            (workStart >= lastUs_ && workStart - lastUs_ >= idleResetUs)) return {};
        return {true, last_ + cadence, lastUs_ + cadence * periodUs};
    }

    void observe(std::uint32_t vblank, std::uint64_t observedUs) {
        last_ = vblank;
        lastUs_ = observedUs;
        anchored_ = true;
    }

    std::uint32_t last() const { return last_; }

private:
    std::uint64_t lastUs_ = 0;
    std::uint32_t last_ = 0;
    bool anchored_ = false;
};

struct Presentation {
    std::uint64_t limiterWaitUs = 0, vsyncWaitUs = 0, queuedUs = 0, observedUs = 0;
    std::uint32_t vblank = 0;
    unsigned waitCalls = 0;
};

// Display supplies the actual scanout address independently of the queued address.
template<class Display>
bool present(Display& display, void* frame, bool repeat, const Deadline& deadline,
             Presentation& sample) {
    if (deadline.anchored && deadline.mustWaitToQueue(display.vcount())) {
        const auto started = display.now();
        display.wait();
        sample.limiterWaitUs = display.now() - started;
        ++sample.waitCalls;
    }
    const auto waitVsync = [&] {
        const auto started = display.now();
        display.wait();
        sample.vsyncWaitUs += display.now() - started;
        ++sample.waitCalls;
    };
    if (repeat) {
        // When already past the deadline, there is no new buffer to latch.
        if (!deadline.anchored || forwardDistance(display.vcount(), deadline.target)) {
            waitVsync();
        }
    } else {
        sample.queuedUs = display.now();
        display.queue(frame);
        // If a VBlank crossed while queueing, the frame may already be active.
        // Bound retries and never release the old draw target on an unconfirmed swap.
        constexpr unsigned latchWaitLimit = 3;
        unsigned waits = 0;
        while (!display.active(frame)) {
            if (waits == latchWaitLimit) return false;
            waitVsync();
            ++waits;
        }
    }
    sample.vblank = display.vcount();
    sample.observedUs = display.now();
    return true;
}

} // namespace PspFrame
