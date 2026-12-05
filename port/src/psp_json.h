#pragma once

#include <cstdint>
#include <json.h>

using PspJson = nlohmann::basic_json<std::map, std::vector, std::string, bool, std::int64_t, std::uint64_t, float>;
