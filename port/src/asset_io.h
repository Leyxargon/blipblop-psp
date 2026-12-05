#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <streambuf>


namespace PspAssets {

enum class Kind { Pcm, Music, Decor, Other, Count };
enum class Transition { Start, Natural, Diagnostic, Restart, GameOver, Exit, LoadError };
enum class State { Idle, Queued, Running, Ready, Failed, Cancelled };

enum class Step { Done, More, Failed };

struct Job {
    Kind kind = Kind::Decor;
    std::atomic<State> state{State::Idle};
    std::atomic<bool> cancel{false};
    Step (*prepare)(Job&) = nullptr;
    void (*retire)(Job&) = nullptr;
    std::uint64_t queuedAt = 0, deadline = 0, startedAt = 0, endedAt = 0;
    unsigned opens = 0;
    unsigned bytes = 0;
    unsigned readUs = 0;
    unsigned decodeUs = 0;
};

struct Counters {
    unsigned opens = 0, bytes = 0, readUs = 0, sync = 0, blockingUs = 0;
    unsigned hit = 0, miss = 0, eviction = 0, unavailable = 0, resident = 0;
};

bool start(const char* logPath);
bool shutdown(const char* fatal = nullptr);
std::streambuf* logBuffer();
bool submit(Job& job, std::uint64_t deadline);
void expedite(Job& job, std::uint64_t deadline);
bool waitUntil(Job& job, std::uint64_t deadline);
void wait(Job& job);
void cancelAndWait(Job& job);
void* allocatePool(Kind kind, const char* name, unsigned bytes);
void checkpoint(const char* phase, const char* asset = "", unsigned bytes = 0);
void beginLevel(const char* name);
void transition(Transition reason);
void reused(Kind kind, unsigned bytes);
void usage(Kind kind, bool hit, bool unavailable = false);
void evicted(Kind kind);
void resident(Kind kind, unsigned bytes);
void deadline(bool onTime);
void decorDeferred();
void mainRead(Kind kind, unsigned opens, unsigned bytes, std::uint64_t started);
std::size_t textureBudget(std::size_t baseline);
void gameplay(bool active);
bool inGameplay();
void report();

} // namespace PspAssets
