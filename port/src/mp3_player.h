#pragma once

#include <string_view>

namespace PspMp3 {

struct Track {
    const char* bankPath;
    const char* streamPath;
    unsigned samples, skip, bytes;
};

const Track* find(std::string_view bankPath);
bool initialize();
void shutdown();
void play(const Track* track, bool loop = false);
void volume(int gain);
void report();

} // namespace PspMp3
