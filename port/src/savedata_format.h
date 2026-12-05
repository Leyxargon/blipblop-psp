#pragma once

#include "savedata.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <zlib.h>

namespace PspSavedata::Format {
constexpr unsigned headerSize = 20;
constexpr unsigned capacity = 4096;
constexpr std::uint32_t magic = 0x44534242; // BBSD
constexpr std::uint32_t schema = 1;

inline std::uint32_t read(std::span<const unsigned char> data, unsigned offset) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= std::uint32_t(data[offset + i]) << (8 * i);
    return value;
}

inline void write(std::span<unsigned char> data, unsigned offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) data[offset + i] = static_cast<unsigned char>(value >> (8 * i));
}

inline unsigned encode(const Profile& profile, std::span<unsigned char> out) {
    if (out.size() < headerSize || profile.settings.empty() || profile.scores.empty()) return 0;
    const auto bodySize = profile.settings.size() + profile.scores.size();
    if (bodySize > out.size() - headerSize) return 0;
    auto body = out.subspan(headerSize, bodySize);
    const auto mid = std::copy(profile.settings.begin(), profile.settings.end(), body.begin());
    std::copy(profile.scores.begin(), profile.scores.end(), mid);
    write(out, 0, magic);
    write(out, 4, schema);
    write(out, 8, profile.settings.size());
    write(out, 12, profile.scores.size());
    write(out, 16, crc32(0, body.data(), body.size()));
    return headerSize + bodySize;
}

inline bool decode(std::span<const unsigned char> in, Profile& profile) {
    if (in.size() < headerSize || in.size() > capacity || read(in, 0) != magic || read(in, 4) != schema) return false;
    const auto settingsSize = read(in, 8);
    const auto scoresSize = read(in, 12);
    const auto body = in.subspan(headerSize);
    if (!settingsSize || !scoresSize || settingsSize >= body.size() || scoresSize != body.size() - settingsSize ||
        read(in, 16) != crc32(0, body.data(), body.size())) return false;
    const auto* text = reinterpret_cast<const char*>(body.data());
    profile = {{text, settingsSize}, {text + settingsSize, scoresSize}};
    return true;
}
}
