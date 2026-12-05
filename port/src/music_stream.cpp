#include "resources.h"

#include "music_stream.h"

#include <algorithm>
#include <cstring>
#include <string>

#include "music_activation.h"
#include "perf.h"

namespace PspMusic {
namespace {
unsigned musicBytes = 0;
constexpr unsigned musicBudget = 1152 * 1024;
} // namespace

Stream::~Stream() {
    for (auto& page : pages_) PspAssets::cancelAndWait(page);
    if (file_) std::fclose(file_);
    musicBytes -= bytes();
    PspAssets::resident(PspAssets::Kind::Music, musicBytes);
}

Stream& Stream::from(SDL_RWops* io) { return *static_cast<Stream*>(io->hidden.unknown.data1); }

Sint64 SDLCALL Stream::size(SDL_RWops* io) { return from(io).length_; }

Sint64 SDLCALL Stream::seek(SDL_RWops* io, Sint64 offset, int fromWhere) {
    auto& stream = from(io);
    if (fromWhere != RW_SEEK_SET && fromWhere != RW_SEEK_CUR && fromWhere != RW_SEEK_END) return -1;
    const auto cursor = stream.cursor_.load(std::memory_order_relaxed);
    const auto base = fromWhere == RW_SEEK_SET ? 0u : fromWhere == RW_SEEK_CUR ? cursor : stream.length_;
    if (offset < -Sint64(base) || offset > Sint64(stream.length_) - base) return -1;
    const unsigned position = base + offset;
    stream.cursor_.store(position, std::memory_order_release);
    return position;
}

size_t SDLCALL Stream::read(SDL_RWops* io, void* dest, size_t itemSize, size_t count) {
    auto& stream = from(io);
    const unsigned cursor = stream.cursor_.load(std::memory_order_relaxed);
    if (!itemSize) return 0;
    const unsigned size = std::min(count, (stream.length_ - cursor) / itemSize) * itemSize;
    if (!size) return 0;
    const auto activationRead = startActivationRead();
    std::size_t read = 0;
    if (stream.prepared_) {
        read = stream.readPages(static_cast<unsigned char*>(dest), cursor, size);
        if (read != size) stream.underrun_.store(true, std::memory_order_release);
    } else {
        const auto started = PspPerf::measure();
        if (std::fseek(stream.file_, cursor, SEEK_SET) == 0)
            read = std::fread(dest, 1, size, stream.file_);
        PspAssets::mainRead(PspAssets::Kind::Music, 0, read, started);
    }
    stream.cursor_.store(cursor + read, std::memory_order_release);
    if (activationRead) finishActivationRead(activationRead, read);
    return read / itemSize;
}

int SDLCALL Stream::close(SDL_RWops* io) {
    SDL_FreeRW(io);
    return 0;
}

bool Stream::refill(PspAssets::Job& job) {
    auto& page = static_cast<Page&>(job);
    auto& stream = *page.owner;
    // The reader takes a lease before testing Ready. Running prevents new
    // leases on the contents. An already active read keeps the old page safe.
    if (page.reading.load(std::memory_order_seq_cst)) return false;
    const auto start = PspPerf::measure();
    const unsigned offset = page.nextOffset;
    const unsigned bytes = std::min(pageSize, stream.length_ - offset);
    const bool good = std::fseek(stream.file_, offset, SEEK_SET) == 0 &&
        std::fread(page.data.data(), 1, bytes, stream.file_) == bytes;
    page.readUs = PspPerf::measure() - start;
    if (!good) return false;
    page.offset = offset;
    page.length = bytes;
    page.bytes = bytes;
    return true;
}

Mix_Music* Stream::open(std::string_view path, bool prepareDecoder) {
    const auto started = PspPerf::measure();
    file_ = pspOpenResource(std::string(path).c_str());
    PspAssets::mainRead(PspAssets::Kind::Music, 1, 0, started);
    if (!file_ || std::fseek(file_, 0, SEEK_END) != 0) return nullptr;
    const long size = std::ftell(file_);
    if (size <= 0 || size > 4 * 1024 * 1024) return nullptr;
    length_ = size;
    for (unsigned i = 0; i < pages_.size() && i * pageSize < length_; ++i) {
        auto& page = pages_[i];
        page.owner = this;
        page.prepare = [](PspAssets::Job& job) {
            return refill(job) ? PspAssets::Step::Done : PspAssets::Step::Failed;
        };
        page.kind = PspAssets::Kind::Music;
        // Later pages are reused after the cursor has passed them.
        const auto bytes = i == 0 ? std::min(pageSize, length_) : pageSize;
        if (bytes > musicBudget - musicBytes) {
            PspAssets::checkpoint("music budget rejected", path.data(), bytes);
            return nullptr;
        }
        try {
            page.data.resize(bytes);
        } catch (const std::bad_alloc&) {
            PspAssets::checkpoint("music page allocation failed", path.data(), bytes);
            throw;
        }
        musicBytes += bytes;
        PspAssets::resident(PspAssets::Kind::Music, musicBytes);
        page.nextOffset = i * pageSize;
        const auto reading = PspPerf::measure();
        if (!refill(page)) return nullptr;
        PspAssets::mainRead(PspAssets::Kind::Music, 0, page.bytes, reading);
        page.state.store(PspAssets::State::Ready, std::memory_order_release);
    }
    auto* io = SDL_AllocRW();
    if (!io) return nullptr;
    io->size = Stream::size;
    io->seek = Stream::seek;
    io->read = Stream::read;
    io->write = nullptr;
    io->close = Stream::close;
    io->type = SDL_RWOPS_UNKNOWN;
    io->hidden.unknown.data1 = this;
    auto* music = loadMusic(io, prepareDecoder);
    prepared_ = true;
    return music;
}

std::size_t Stream::readPages(unsigned char* destination, unsigned offset, unsigned length) {
    unsigned done = 0;
    while (done < length) {
        unsigned copied = 0;
        for (auto& page : pages_) {
            page.reading.store(true, std::memory_order_seq_cst);
            if (page.state.load(std::memory_order_seq_cst) == PspAssets::State::Ready &&
                offset >= page.offset && offset - page.offset < page.length) {
                const auto start = offset - page.offset;
                copied = std::min(length - done, page.length - start);
                std::memcpy(destination + done, page.data.data() + start, copied);
            }
            page.reading.store(false, std::memory_order_seq_cst);
            if (copied) break;
        }
        if (!copied) break;
        offset += copied;
        done += copied;
    }
    return done;
}

void Stream::quiesce() {
    for (auto& page : pages_) {
        const auto state = page.state.load(std::memory_order_acquire);
        if (state == PspAssets::State::Queued || state == PspAssets::State::Running)
            PspAssets::cancelAndWait(page);
    }
}

void Stream::service() {
    using PspAssets::State;
    const auto cursor = cursor_.load(std::memory_order_acquire);
    const unsigned current = cursor / pageSize * pageSize;
    if (length_ <= pageSize || current >= length_) return;
    const auto next = current + pageSize;
    const unsigned desired[] = {current, next};
    const auto now = PspPerf::now();
    // Budget against a conservative 512 kbit/s compressed rate, allowing
    // 100 ms for vorbis read-ahead and the mixer callback.
    constexpr unsigned bytesPerSecond = 64000;
    constexpr unsigned readAheadUs = 100000;
    const auto deadlineFor = [&](unsigned offset) {
        const auto bufferedUs = offset > cursor ?
            std::uint64_t(offset - cursor) * 1000000 / bytesPerSecond : 0;
        return now + (bufferedUs > readAheadUs ? bufferedUs - readAheadUs : 0);
    };
    for (const unsigned offset : desired) {
        if (offset == 0 || offset >= length_) continue;
        bool requested = false;
        for (auto& page : pages_) {
            const auto state = page.state.load(std::memory_order_acquire);
            if (page.nextOffset == offset && (state == State::Ready || state == State::Running || state == State::Queued)) {
                if (state == State::Queued) PspAssets::expedite(page, deadlineFor(offset));
                requested = true;
                break;
            }
        }
        if (requested) continue;

        for (unsigned i = 1; i < pages_.size(); ++i) {
            auto& page = pages_[i];
            if (page.data.empty()) continue;
            const auto state = page.state.load(std::memory_order_acquire);
            if (state == State::Running || state == State::Queued) continue;
            if (state == State::Ready && (page.nextOffset == current || page.nextOffset == next)) continue;
            page.state.store(State::Idle, std::memory_order_seq_cst);
            page.nextOffset = offset;
            PspAssets::submit(page, deadlineFor(offset));
            break;
        }
    }
}

unsigned Stream::bytes() const {
    unsigned total = 0;
    for (const auto& page : pages_) total += page.data.size();
    return total;
}

bool Stream::takeUnderrun() {
    if (!underrun_.load(std::memory_order_acquire)) return false;
    underrun_.store(false, std::memory_order_release);
    return true;
}

} // namespace PspMusic
