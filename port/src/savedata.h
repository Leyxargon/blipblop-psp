#pragma once

#include <string>
#include <string_view>

namespace PspSavedata {
enum class Mode { Manual, Automatic };
enum class LoadResult { Ready, Missing, Unavailable };
struct Profile {
    std::string settings;
    std::string scores;
    bool operator==(const Profile&) const = default;
};

LoadResult load(Profile& profile, Mode mode);
bool save(const Profile& profile, bool overwrite, Mode mode);
}
