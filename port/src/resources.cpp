#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "resources.h"

#include <SDL2/SDL_image.h>
#include <algorithm>
#include <cerrno>
#include <cstring>

#if PSP_STANDALONE
#include <pspiofilemgr.h>
#include <array>
#include <unistd.h>
#include <cstdint>
#include <memory>
#include <new>
#include <string_view>
#include <vector>

namespace {
constexpr unsigned recordSize = 12;
std::string packagePath;
std::vector<char> index;
unsigned count = 0;
std::uint32_t payloadStart = 0;

std::uint32_t read32(const char* p) {
    return static_cast<unsigned char>(p[0]) |
        (std::uint32_t(static_cast<unsigned char>(p[1])) << 8) |
        (std::uint32_t(static_cast<unsigned char>(p[2])) << 16) |
        (std::uint32_t(static_cast<unsigned char>(p[3])) << 24);
}

bool readExact(SceUID fd, void* target, unsigned size) {
    auto* out = static_cast<char*>(target);
    while (size) {
        const int n = sceIoRead(fd, out, size);
        if (n <= 0) return false;
        out += n;
        size -= n;
    }
    return true;
}

const char* entry(unsigned i) { return index.data() + recordSize * i; }
const char* name(const char* row) { return index.data() + read32(row); }

const char* find(std::string_view path) {
    unsigned low = 0, high = count;
    while (low < high) {
        const unsigned mid = low + (high - low) / 2;
        if (std::string_view(name(entry(mid))) < path) low = mid + 1;
        else high = mid;
    }
    return low < count && path == name(entry(low)) ? entry(low) : nullptr;
}

bool loadIndex(SceUID fd) {
    const auto size = sceIoLseek(fd, 0, PSP_SEEK_END);
    if (size < 56 || size > INT32_MAX || sceIoLseek(fd, 0, PSP_SEEK_SET) != 0) return false;
    std::array<char, 40> pbp;
    if (!readExact(fd, pbp.data(), pbp.size()) || std::memcmp(pbp.data(), "\0PBP", 4) != 0 ||
        read32(pbp.data() + 8) != pbp.size()) return false;
    for (unsigned i = 12; i < pbp.size(); i += 4)
        if (read32(pbp.data() + i) < read32(pbp.data() + i - 4)) return false;
    payloadStart = read32(pbp.data() + 36);
    if (payloadStart > size - 16 || sceIoLseek(fd, payloadStart, PSP_SEEK_SET) != payloadStart) return false;
    std::array<char, 16> header;
    if (!readExact(fd, header.data(), header.size()) ||
        std::memcmp(header.data(), "BBAR", 4) != 0 || read32(header.data() + 4) != 1) return false;
    const auto entries = read32(header.data() + 8);
    const auto indexSize = read32(header.data() + 12);
    const auto payloadSize = static_cast<unsigned>(size - payloadStart);
    if (!entries || entries > 4096 || indexSize < entries * recordSize ||
        indexSize > 512 * 1024 || indexSize > payloadSize - header.size()) return false;
    index.resize(indexSize);
    if (!readExact(fd, index.data(), indexSize)) return false;

    std::string_view previous;
    unsigned nextName = entries * recordSize;
    for (unsigned i = 0; i < entries; ++i) {
        const char* row = entry(i);
        const auto offset = read32(row + 4), length = read32(row + 8);
        if (nextName >= indexSize || read32(row) != nextName ||
            offset < header.size() + indexSize || offset > payloadSize ||
            length > payloadSize - offset) return false;
        const auto* end = static_cast<const char*>(std::memchr(name(row), 0, indexSize - nextName));
        if (!end) return false;
        const std::string_view current(name(row), end - name(row));
        if (!current.starts_with("assets/") || current <= previous ||
            current.find("/../") != current.npos || current.ends_with("/..") ||
            current.find("//") != current.npos || current.find('\\') != current.npos) return false;
        previous = current;
        nextName += current.size() + 1;
    }
    if (nextName != indexSize) return false;
    count = entries;
    return find("assets/uk.dat.json") && find("assets/it.dat.json") && find("assets/bb.lst.json");
}

struct Slice {
    SceUID fd;
    unsigned start, size, position = 0;
};

ssize_t readSlice(void* context, char* target, size_t size) {
    auto& file = *static_cast<Slice*>(context);
    size = std::min<std::size_t>(size, file.size - file.position);
    if (!size) return 0;
    const auto n = sceIoRead(file.fd, target, size);
    if (n < 0) {
        errno = EIO;
        return -1;
    }
    file.position += n;
    return n;
}

int seekSlice(void* context, off_t* displacement, int whence) {
    auto& file = *static_cast<Slice*>(context);
    const std::int64_t base = whence == SEEK_CUR ? file.position : whence == SEEK_END ? file.size : 0;
    const std::int64_t delta = *displacement;
    if ((whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) ||
        delta < -base || delta > file.size - base) {
        errno = EINVAL;
        return -1;
    }
    const auto target = base + delta;
    if (sceIoLseek(file.fd, file.start + target, PSP_SEEK_SET) != file.start + target) {
        errno = EIO;
        return -1;
    }
    file.position = target;
    *displacement = target;
    return 0;
}

int closeSlice(void* context) {
    std::unique_ptr<Slice> file(static_cast<Slice*>(context));
    return sceIoClose(file->fd);
}
}

bool PspResources::mount(const char* executable) {
    packagePath = executable && *executable ? executable : "EBOOT.PBP";
    if (packagePath.find(':') == std::string::npos && !packagePath.starts_with('/')) {
        std::array<char, 1024> cwd;
        if (!getcwd(cwd.data(), cwd.size())) return false;
        packagePath = std::string(cwd.data()) + "/" + packagePath;
    }
    const auto fd = sceIoOpen(packagePath.c_str(), PSP_O_RDONLY, 0);
    if (fd < 0) return false;
    const bool ready = loadIndex(fd);
    sceIoClose(fd);
    return ready;
}

bool PspResources::exists(const char* path) { return find(path) != nullptr; }

extern "C" FILE* pspOpenResource(const char* path) {
    const char* row = find(path);
    if (!row) {
        errno = ENOENT;
        return nullptr;
    }
    const auto fd = sceIoOpen(packagePath.c_str(), PSP_O_RDONLY, 0);
    if (fd < 0) return nullptr;
    const unsigned start = payloadStart + read32(row + 4);
    if (sceIoLseek(fd, start, PSP_SEEK_SET) != start) {
        sceIoClose(fd);
        return nullptr;
    }
    auto* slice = new (std::nothrow) Slice{fd, start, read32(row + 8)};
    if (!slice) {
        sceIoClose(fd);
        errno = ENOMEM;
        return nullptr;
    }
    FILE* file = fopencookie(slice, "rb", {readSlice, nullptr, seekSlice, closeSlice});
    if (!file) closeSlice(slice);
    return file;
}
#else
#include <unistd.h>
bool PspResources::mount(const char*) { return exists("assets/uk.dat.json"); }
bool PspResources::exists(const char* path) { return access(path, R_OK) == 0; }
extern "C" FILE* pspOpenResource(const char* path) { return std::fopen(path, "rb"); }
#endif

void PspResources::Input::open(const std::string& path, std::ios::openmode) {
    if (file_) {
        setstate(std::ios::failbit);
        return;
    }
    if ((file_ = pspOpenResource(path.c_str()))) {
        buffer_.emplace(file_);
        rdbuf(&*buffer_);
    } else {
        setstate(std::ios::failbit);
    }
}

void PspResources::Input::close() {
    if (!file_) return;
    rdbuf(nullptr);
    buffer_.reset();
    std::fclose(file_);
    file_ = nullptr;
}

SDL_Surface* pspLoadResourceImage(const char* path) {
    auto* file = pspOpenResource(path);
    if (!file) {
        SDL_SetError("Cannot open resource %s", path);
        return nullptr;
    }
    auto* rw = SDL_RWFromFP(file, SDL_TRUE);
    if (rw) return IMG_Load_RW(rw, 1);
    std::fclose(file);
    return nullptr;
}
