#pragma once

#include <cstddef>
#include <memory>

template<class T, std::size_t blockSize>
class ParticleSlots {
    struct Free { Free* next; };
    static constexpr auto alignment = alignof(T) > alignof(Free) ? alignof(T) : alignof(Free);
    struct alignas(alignment) Slot {
        std::byte bytes[sizeof(T) > sizeof(Free) ? sizeof(T) : sizeof(Free)];
    };
    struct Block {
        Block* next;
        Slot slots[blockSize];
    };

public:
    struct Stats {
        unsigned created = 0, destroyed = 0, reused = 0, growth = 0;
        unsigned live = 0, peak = 0, capacity = 0;
        std::size_t bytes = 0;
    };

    ParticleSlots() = default;
    ParticleSlots(const ParticleSlots&) = delete;
    ParticleSlots& operator=(const ParticleSlots&) = delete;
    ~ParticleSlots() { releaseBlocks(); }

    void* allocate() {
        void* result;
        if (free_) {
            result = free_;
            free_ = free_->next;
            ++stats_.reused;
        } else {
            if (nextSlot_ == blockSize) {
                auto* block = new Block;
                block->next = blocks_;
                blocks_ = block;
                nextSlot_ = 0;
                ++stats_.growth;
                stats_.capacity += blockSize;
                stats_.bytes += sizeof(Block);
            }
            result = blocks_->slots[nextSlot_++].bytes;
        }
        ++stats_.created;
        if (++stats_.live > stats_.peak) stats_.peak = stats_.live;
        return result;
    }

    void recycle(void* address) noexcept {
        free_ = std::construct_at(static_cast<Free*>(address), Free{free_});
        --stats_.live;
        ++stats_.destroyed;
    }

    void trim() {
        if (stats_.live == 0) releaseBlocks();
    }

    const Stats& stats() const { return stats_; }

private:
    void releaseBlocks() {
        while (blocks_) {
            auto* block = blocks_;
            blocks_ = block->next;
            delete block;
        }
        free_ = nullptr;
        nextSlot_ = blockSize;
        stats_.capacity = 0;
        stats_.bytes = 0;
    }

    Block* blocks_ = nullptr;
    Free* free_ = nullptr;
    std::size_t nextSlot_ = blockSize;
    Stats stats_;
};
