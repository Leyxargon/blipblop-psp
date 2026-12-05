#include "asset_io.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <malloc.h>
#include <pspkernel.h>

#include "core/debug.h"
#include "decor_tiles.h"
#include "perf.h"
#include "platform.h"

namespace PspAssets {
namespace {

constexpr unsigned jobCount = 8;
std::array<Job*, jobCount> jobs{};
std::atomic<unsigned> pending{0};
#if PSP_LOGGING
constexpr unsigned logSize = 32768;
std::array<char, logSize> messages{};
std::atomic<unsigned> written{0}, consumed{0};
#endif
std::atomic<unsigned> completed{0}, cancelled{0}, failed{0}, workerBytes{0}, workerRead{0}, workerDecode{0}, workerOpens{0};
std::atomic<unsigned> workerLatency{0}, workerQueue{0}, logErrors{0};
struct WorkerKind {
    std::atomic<unsigned> opens{0}, bytes{0}, readUs{0}, decodeUs{0}, count{0};
};
std::array<WorkerKind, static_cast<unsigned>(Kind::Count)> byKind{};
std::atomic<bool> stopping{false};
unsigned requested = 0, duplicated = 0, queuePeak = 0, queueSum = 0, dropped = 0, onTime = 0, late = 0;
std::array<Counters, static_cast<unsigned>(Kind::Count)> counters{};
std::array<unsigned, static_cast<unsigned>(Kind::Count)> reserved{}, peaks{};
std::array<char, 64> levelName{};
Transition transitionReason = Transition::Start;
unsigned allocationCount = 0, allocationFailures = 0, largestRequest = 0;
unsigned reuseCount = 0, avoidedBytes = 0, deferred = 0;
std::atomic<unsigned> reordered{0}, slices{0}, tightened{0};

constexpr std::size_t textureAndAssetLimit = 11 * 1024 * 1024;

bool playing = false;
[[maybe_unused]] std::FILE* logFile = nullptr;
SceUID wake = -1, finished = -1, thread = -1, queueLock = -1;

struct QueueGuard {
    QueueGuard() { sceKernelWaitSema(queueLock, 1, nullptr); }
    ~QueueGuard() { sceKernelSignalSema(queueLock, 1); }
};

bool pendingJob(const Job& job) {
    const auto state = job.state.load(std::memory_order_acquire);
    return state == State::Queued || state == State::Running;
}

#if PSP_LOGGING
class LogBuffer final : public std::streambuf {
    std::streamsize xsputn(const char* data, std::streamsize size) override {
        const unsigned count = written.load(std::memory_order_relaxed);
        const unsigned free = logSize - (count - consumed.load(std::memory_order_acquire));
        const unsigned length = std::min<std::streamsize>(size, free);
        if (length) {
            const unsigned offset = count % logSize;
            const unsigned first = std::min(length, logSize - offset);
            std::memcpy(messages.data() + offset, data, first);
            std::memcpy(messages.data(), data + first, length - first);
            written.store(count + length, std::memory_order_release);
        }
        dropped += static_cast<unsigned>(size) - length;
        if ((length && data[length - 1] == '\n') || !free) sceKernelSignalSema(wake, 1);
        return size;
    }

    int_type overflow(int_type value) override {
        if (traits_type::eq_int_type(value, traits_type::eof())) return traits_type::not_eof(value);
        const char byte = traits_type::to_char_type(value);
        return xsputn(&byte, 1) == 1 ? value : traits_type::eof();
    }

    int sync() override {
        sceKernelSignalSema(wake, 1);
        return 0;
    }
};

LogBuffer logStream;

#endif
void add(std::atomic<unsigned>& counter, unsigned amount) {
    if constexpr (PSP_LOGGING) counter.store(counter.load(std::memory_order_relaxed) + amount, std::memory_order_relaxed);
}

#if PSP_LOGGING
bool writeLog() {
    const unsigned start = consumed.load(std::memory_order_relaxed);
    const unsigned bytes = written.load(std::memory_order_acquire) - start;
    if (!bytes) return false;
    const unsigned run = std::min({bytes, logSize - start % logSize, 4096u});
    if (logFile && (std::fwrite(messages.data() + start % logSize, 1, run, logFile) != run ||
                    std::fflush(logFile) != 0)) add(logErrors, 1);
    consumed.store(start + run, std::memory_order_release);
    return true;
}

#endif

// Jobs keep their queue entry through a slice, including while Running.
constexpr std::uint64_t maxQueueAgeUs = 3000000;
constexpr std::uint64_t logGuardUs = 150000;

Job** chooseJob() {
    Job** best = nullptr;
    Job* oldest = nullptr;
    const auto deadline = [](const Job* job) {
        if (job->cancel.load(std::memory_order_acquire)) return std::uint64_t{0};
        return std::min(job->deadline, job->queuedAt + maxQueueAgeUs);
    };
    for (auto& job : jobs) {
        if (!job) continue;
        if (!oldest || job->queuedAt < oldest->queuedAt) oldest = job;
        if (!best || deadline(job) < deadline(*best) ||
            (deadline(job) == deadline(*best) && job->queuedAt < (*best)->queuedAt)) best = &job;
    }
    if (best && *best != oldest) add(reordered, 1);
    return best;
}

int worker(SceSize, void*) {
#if PSP_LOGGING
    unsigned sinceLog = 4;
#endif
    for (;;) {
        Job** entry = nullptr;
        Job* job = nullptr;
        const auto start = PspPerf::now();
        {
            QueueGuard lock;
            entry = chooseJob();
            if (entry) {
                job = *entry;
#if PSP_LOGGING
                const bool logPressure = written.load() - consumed.load() > logSize / 2;
                if (logPressure && sinceLog >= 4 && job->deadline > start + logGuardUs &&
                    !job->cancel.load(std::memory_order_acquire)) {
                    job = nullptr;
                } else
#endif
                {
                    job->state.store(State::Running, std::memory_order_seq_cst);
                    if (!job->startedAt) job->startedAt = start;
                }
            }
        }
        if (job) {
#if PSP_LOGGING
            ++sinceLog;
#endif
            add(slices, 1);
            const bool obsoleteBefore = job->cancel.load(std::memory_order_acquire);
            const auto step = obsoleteBefore ? Step::Failed : job->prepare(*job);
            if (step == Step::More && !job->cancel.load(std::memory_order_acquire)) {
                job->state.store(State::Queued, std::memory_order_release);
                continue;
            }
            if (job->retire) job->retire(*job);
            const auto ended = PspPerf::now();
            add(workerQueue, static_cast<unsigned>(job->startedAt - job->queuedAt));
            add(workerLatency, static_cast<unsigned>(ended - job->queuedAt));
            add(workerOpens, job->opens);
            add(workerBytes, job->bytes);
            add(workerRead, job->readUs);
            add(workerDecode, job->decodeUs);
            auto& category = byKind[static_cast<unsigned>(job->kind)];
            add(category.count, 1);
            add(category.opens, job->opens);
            add(category.bytes, job->bytes);
            add(category.readUs, job->readUs);
            add(category.decodeUs, job->decodeUs);
            {
                QueueGuard lock;
                const bool obsolete = job->cancel.load(std::memory_order_acquire);
                const bool ok = step == Step::Done;
                add(obsolete ? cancelled : ok ? completed : failed, 1);
                job->endedAt = ended;
                *entry = nullptr;
                pending.fetch_sub(1);
                job->state.store(obsolete ? State::Cancelled : ok ? State::Ready : State::Failed,
                                 std::memory_order_release);
            }
            sceKernelSignalSema(finished, 1);
            continue;
        }
#if PSP_LOGGING
        if (writeLog()) {
            sinceLog = 0;
            continue;
        }
#endif
        if (stopping.load(std::memory_order_acquire) && !pending.load()) break;
        sceKernelWaitSema(wake, 1, nullptr);
    }
    return 0;
}

} // namespace

bool start([[maybe_unused]] const char* path) {
#if PSP_LOGGING
    logFile = std::fopen(path, "wb");
    if (!logFile) return false;
#endif
    wake = sceKernelCreateSema("asset worker wake", 0, 0, 1, nullptr);
    finished = sceKernelCreateSema("asset worker complete", 0, 0, 1, nullptr);
    queueLock = sceKernelCreateSema("asset queue lock", 0, 1, 1, nullptr);
    const int priority = sceKernelGetThreadCurrentPriority();
    if (wake >= 0 && finished >= 0 && queueLock >= 0) {
        thread = sceKernelCreateThread("Asset I/O", worker, std::min(priority + 8, 0x77), 32 * 1024,
                                       PSP_THREAD_ATTR_USER, nullptr);
        if (thread >= 0 && sceKernelStartThread(thread, 0, nullptr) >= 0) return true;
    }
    if (thread >= 0) sceKernelDeleteThread(thread);
    if (wake >= 0) sceKernelDeleteSema(wake);
    if (finished >= 0) sceKernelDeleteSema(finished);
#if PSP_LOGGING
    std::fclose(logFile);
    logFile = nullptr;
#endif
    if (queueLock >= 0) sceKernelDeleteSema(queueLock);
    thread = wake = finished = queueLock = -1;
    return false;
}

#if PSP_LOGGING
std::streambuf* logBuffer() { return &logStream; }
#endif

bool shutdown(const char* fatal) {
    if (thread < 0) return false;
    stopping.store(true, std::memory_order_release);
    sceKernelSignalSema(wake, 1);
    SceUInt fatalTimeout = 1000000;
    if (sceKernelWaitThreadEnd(thread, fatal ? &fatalTimeout : nullptr) < 0) return false;
    sceKernelDeleteThread(thread);
    sceKernelDeleteSema(wake);
    sceKernelDeleteSema(finished);
    if (queueLock >= 0) sceKernelDeleteSema(queueLock);
    thread = wake = finished = queueLock = -1;
#if PSP_LOGGING
    const bool savedFatal = !fatal || std::fprintf(logFile, "PSP fatal persisted: %s\n", fatal) >= 0;
    std::fprintf(logFile, "PSP asset worker stopped completed=%u cancelled=%u failed=%u log_dropped_bytes_total=%u\n",
                 completed.load(), cancelled.load(), failed.load(), dropped);
    const bool ok = std::fclose(logFile) == 0 && savedFatal && logErrors.load(std::memory_order_relaxed) == 0;
    logFile = nullptr;
    return ok;
#else
    return true;
#endif
}

bool submit(Job& job, std::uint64_t deadline) {
    if (thread < 0) return false;
    {
        QueueGuard lock;
        if (job.state.load(std::memory_order_acquire) != State::Idle) {
            if constexpr (PSP_LOGGING) ++duplicated;
            return false;
        }
        const auto slot = std::find(jobs.begin(), jobs.end(), nullptr);
        if (slot == jobs.end()) return false;
        [[maybe_unused]] const unsigned depth = pending.fetch_add(1) + 1;
        if constexpr (PSP_LOGGING) {
            ++requested;
            queuePeak = std::max(queuePeak, depth);
            queueSum += depth;
        }
        job.cancel.store(false, std::memory_order_relaxed);
        job.queuedAt = PspPerf::now();
        job.deadline = deadline;
        job.startedAt = job.endedAt = 0;
        job.opens = job.bytes = job.readUs = job.decodeUs = 0;
        job.state.store(State::Queued, std::memory_order_seq_cst);
        *slot = &job;
    }
    sceKernelSignalSema(wake, 1);
    return true;
}

void expedite(Job& job, std::uint64_t deadline) {
    if (!pendingJob(job)) return;
    QueueGuard lock;
    if (pendingJob(job) && deadline < job.deadline) {
        job.deadline = deadline;
        add(tightened, 1);
    }
}

bool waitUntil(Job& job, std::uint64_t deadline) {
    while (pendingJob(job)) {
        const auto now = PspPerf::now();
        if (now >= deadline) return false;
        SceUInt remaining = static_cast<SceUInt>(deadline - now);
        if (sceKernelWaitSema(finished, 1, &remaining) < 0) return !pendingJob(job);
    }
    return true;
}

void cancelAndWait(Job& job) {
    job.cancel.store(true, std::memory_order_release);
    while (pendingJob(job)) sceKernelWaitSema(finished, 1, nullptr);
    job.state.store(State::Idle, std::memory_order_release);
}

void gameplay(bool active) { playing = active; }
bool inGameplay() { return playing; }

void beginLevel(const char* name) {
    if constexpr (!PSP_LOGGING) return;
    if ((transitionReason == Transition::GameOver || transitionReason == Transition::Exit) &&
        std::strcmp(levelName.data(), name) == 0)
        transitionReason = Transition::Restart;
    std::snprintf(levelName.data(), levelName.size(), "%s", name);
    checkpoint("load.begin");
}

void transition(Transition reason) {
    if constexpr (!PSP_LOGGING) return;
    transitionReason = reason;
    checkpoint("transition.begin");
}

void checkpoint(const char* phase, const char* asset, unsigned bytes) {
    if constexpr (!PSP_LOGGING) return;
    constexpr const char* reasons[] = {"start", "natural", "diagnostic", "restart", "game_over", "exit", "load_error"};
    const auto heap = mallinfo();
    const auto pcm = static_cast<unsigned>(Kind::Pcm);
    const auto music = static_cast<unsigned>(Kind::Music);
    const auto decor = static_cast<unsigned>(Kind::Decor);
    const auto textures = static_cast<unsigned>(Kind::Other);
    unsigned used = 0, reserve = 0, poolFree = 0;
    for (unsigned i = 0; i < counters.size(); ++i) {
        used += std::max(counters[i].resident, reserved[i]);
        reserve += reserved[i];
        poolFree += reserved[i] - std::min(reserved[i], counters[i].resident);
    }
    char line[896];
    std::snprintf(line, sizeof(line),
                  "PSP memory phase=%s transition=%s level=%s asset=%s request=%u "
                  "arena=%d live=%d free=%d kernel_free=%u kernel_largest=%u "
                  "pool_reserved=%u pool_free=%u pcm=%u pcm_peak=%u decor=%u decor_peak=%u "
                  "music=%u textures=%u pending=%u allocations=%u failed=%u max_request=%u "
                  "asset_budget_left=%u reused=%u avoided_bytes=%u\n",
                  phase, reasons[static_cast<unsigned>(transitionReason)], levelName.data(), asset, bytes,
                  heap.arena, heap.uordblks, heap.fordblks, sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize(),
                  reserve, poolFree, counters[pcm].resident, peaks[pcm], counters[decor].resident, peaks[decor],
                  counters[music].resident, counters[textures].resident,
                  pending.load(),
                  allocationCount, allocationFailures, largestRequest,
                  static_cast<unsigned>(textureAndAssetLimit - std::min(textureAndAssetLimit, std::size_t(used))),
                  reuseCount, avoidedBytes);
    debug << line;
}

void* allocatePool(Kind kind, const char* name, unsigned bytes) {
    ++allocationCount;
    largestRequest = std::max(largestRequest, bytes);
    checkpoint("allocate.before", name, bytes);
    void* data = std::malloc(bytes);
    if (!data) {
        ++allocationFailures;
        checkpoint("allocate.failed", name, bytes);
        pspFatal("Cannot reserve a PSP asset pool.");
    }
    reserved[static_cast<unsigned>(kind)] += bytes;
    checkpoint("allocate.after", name, bytes);
    return data;
}

void reused(Kind, unsigned bytes) {
    if constexpr (!PSP_LOGGING) return;
    ++reuseCount;
    avoidedBytes += bytes;
}

void usage(Kind kind, bool hit, bool unavailable) {
    if constexpr (!PSP_LOGGING) return;
    auto& count = counters[static_cast<unsigned>(kind)];
    if (hit) ++count.hit;
    else ++count.miss;
    if (unavailable) ++count.unavailable;
}

void evicted(Kind kind) { if constexpr (PSP_LOGGING) ++counters[static_cast<unsigned>(kind)].eviction; }
void resident(Kind kind, unsigned bytes) {
    const auto i = static_cast<unsigned>(kind);
    counters[i].resident = bytes;
    if constexpr (PSP_LOGGING) peaks[i] = std::max(peaks[i], bytes);
}
void deadline(bool ready) { if constexpr (PSP_LOGGING) (ready ? ++onTime : ++late); }
void decorDeferred() { if constexpr (PSP_LOGGING) ++deferred; }

void mainRead(Kind kind, unsigned opens, unsigned bytes, std::uint64_t started) {
    if constexpr (!PSP_LOGGING) return;
    auto& count = counters[static_cast<unsigned>(kind)];
    const auto duration = static_cast<unsigned>(PspPerf::now() - started);
    count.opens += opens;
    count.readUs += duration;
    count.bytes += bytes;
    if (playing) {
        count.sync += opens;
        count.blockingUs += duration;
    }
}

std::size_t textureBudget(std::size_t baseline) {
    if (!playing) return baseline;

    constexpr std::size_t textureMinimum = 1024 * 1024;
    std::size_t current = 0;
    for (unsigned i = 0; i < static_cast<unsigned>(Kind::Other); ++i)
        current += std::max(counters[i].resident, reserved[i]);
    const auto room = textureAndAssetLimit - std::min(textureAndAssetLimit, current);
    return std::min(baseline, std::max(textureMinimum, room));
}



void report() {
#if PSP_LOGGING
    char line[640];
    constexpr const char* names[] = {"pcm", "music", "decor", "other"};
    for (unsigned i = 0; i < counters.size(); ++i) {
        const auto& entry = counters[i];
        const auto& background = byKind[i];
        const auto tasks = background.count.load();
        if (!(entry.opens || entry.hit || entry.miss || entry.eviction || tasks)) continue;
        std::snprintf(line, sizeof(line),
                      "PSP asset category=%s hit=%u miss=%u unavailable=%u eviction=%u "
                      "opens=%u bytes=%u read_us=%u gameplay_sync=%u blocking_us=%u resident_bytes=%u "
                      "background_jobs=%u background_opens=%u background_bytes=%u "
                      "background_read_us=%u background_decode_us=%u\n",
                      names[i], entry.hit, entry.miss, entry.unavailable, entry.eviction,
                      entry.opens, entry.bytes, entry.readUs, entry.sync, entry.blockingUs, entry.resident, tasks,
                      background.opens.load(), background.bytes.load(), background.readUs.load(),
                      background.decodeUs.load());
        debug << line;
    }
    if (!(requested || dropped)) return;
    SceKernelThreadRunStatus status{};
    status.size = sizeof(status);
    const bool haveCpuTime = sceKernelReferThreadRunStatus(thread, &status) == 0;
    std::snprintf(line, sizeof(line),
        "PSP asset worker requested=%u completed=%u failed=%u cancelled=%u dedup=%u "
        "queue_avg_x100=%u queue_max=%u opens=%u bytes=%u read_us=%u decode_elapsed_us=%u "
        "on_time=%u late=%u lookahead_deferred=%u "
        "queue_us=%u latency_us=%u cpu_us=%llu log_dropped_bytes=%u log_errors=%u reorder=%u slices=%u tightened=%u\n",
        requested, completed.load(), failed.load(), cancelled.load(), duplicated,
        requested ? static_cast<unsigned>(100ULL * queueSum / requested) : 0, queuePeak,
        workerOpens.load(), workerBytes.load(), workerRead.load(), workerDecode.load(), onTime, late, deferred, workerQueue.load(), workerLatency.load(),
        haveCpuTime ? (static_cast<unsigned long long>(status.runClocks.hi) << 32) | status.runClocks.low : 0ULL,
        dropped, logErrors.load(), reordered.load(), slices.load(), tightened.load());
    debug << line;
    PspDecor::report();
#endif
}

} // namespace PspAssets
