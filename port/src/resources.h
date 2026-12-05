#pragma once

#include "resource_file.h"
#include <ext/stdio_sync_filebuf.h>
#include <istream>
#include <optional>
#include <string>

namespace PspResources {
bool mount(const char* executable);
bool exists(const char* path);
class Input final : public std::istream {
public:
    Input() : std::istream(nullptr) {}
    explicit Input(const std::string& path, std::ios::openmode mode = std::ios::in) : Input() {
        open(path, mode);
    }
    ~Input() override { close(); }
    void open(const std::string& path, std::ios::openmode mode = std::ios::in);
    void close();
    bool is_open() const { return file_ != nullptr; }

private:
    std::FILE* file_ = nullptr;
    std::optional<__gnu_cxx::stdio_sync_filebuf<char>> buffer_;
};
}
struct SDL_Surface;
SDL_Surface* pspLoadResourceImage(const char* path);
