#pragma once

#include <algorithm>
#include <cstdint>

namespace PspPcm {

inline void mix(std::int16_t* output, const std::int16_t* pcm, unsigned frames, unsigned channels) {
    const auto add = [](int a, int b) {
        return static_cast<std::int16_t>(std::clamp(a + b, -32768, 32767));
    };
    if (channels == 1) {
        for (unsigned i = 0; i < frames; ++i) {
            const int sample = pcm[i];
            output[2 * i] = add(output[2 * i], sample);
            output[2 * i + 1] = add(output[2 * i + 1], sample);
        }
    } else {
        for (unsigned i = 0; i < frames * 2; ++i) output[i] = add(output[i], pcm[i]);
    }
}

inline void mixAttenuated(std::int16_t* output, const std::int16_t* pcm, unsigned frames, unsigned channels, int level) {
    const auto add = [level](int destination, int source) {
        return static_cast<std::int16_t>(std::clamp(destination + source * level / 10, -32768, 32767));
    };
    if (channels == 1) {
        for (unsigned i = 0; i < frames; ++i) {
            const int sample = pcm[i];
            output[2 * i] = add(output[2 * i], sample);
            output[2 * i + 1] = add(output[2 * i + 1], sample);
        }
    } else {
        for (unsigned i = 0; i < frames * 2; ++i) output[i] = add(output[i], pcm[i]);
    }
}

} // namespace PspPcm
