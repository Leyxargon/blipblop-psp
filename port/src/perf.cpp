#include "perf.h"
#include "scroll_view.h"

#include <pspkernel.h>
#include <psppower.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <malloc.h>

#include "asset_io.h"
#include "core/debug.h"
#include "entities/gore_splatter.h"
#if !PSP_MEDIA_ENGINE
#include "music_activation.h"
#endif
#include "native_view.h"
#include "water_rows.h"
#include "world_profile.h"

#include "interface_perf.h"

#if PSP_LOGGING
namespace PspScreenPerf {
namespace {
constexpr unsigned bucketUs = 1000;
struct Distribution {
    std::array<unsigned, 128> bins{};
    std::uint64_t sum = 0, maximum = 0;
    void add(std::uint64_t us) {
        ++bins[std::min<std::uint64_t>(us / bucketUs, bins.size() - 1)];
        sum += us;
        maximum = std::max(maximum, us);
    }
    unsigned percentile(unsigned pct, unsigned frames) const {
        const unsigned rank = (frames * pct + 99) / 100;
        unsigned total = 0;
        for (unsigned i = 0; i < bins.size(); ++i) {
            total += bins[i];
            if (total >= rank)
                return i + 1 == bins.size() ? static_cast<unsigned>(maximum) : (i + 1) * bucketUs;
        }
        return 0;
    }
};
struct Work {
    unsigned software = 0, sprites = 0, uploads = 0, uploadBytes = 0;
    unsigned copies = 0, copyBytes = 0, reads = 0, readBytes = 0, submit = 0, wait = 0;
};
struct Window {
    Distribution work, frame;
    unsigned frames = 0;
    Work totals;
};
std::array<Window,static_cast<unsigned>(Scene::Count)> windows{};
constexpr std::array names{"title","high-scores","options","selection","pause","ending","credits","results","final-results","pause-options"};
Scene current = Scene::Count;
std::uint64_t started = 0;
Work frame{};
}

void begin(Scene scene) {
    current = scene;
    started = PspPerf::now();
    frame = {};
}
void softwareDraw() { if (started) ++frame.software; }

static void ge(unsigned sprites, unsigned uploads, unsigned bytes) {
    if (!started) return;
    frame.sprites += sprites;
    frame.uploads += uploads;
    frame.uploadBytes += bytes;
}
static void transfer(bool read, unsigned count, unsigned bytes) {
    if (!started) return;
    (read ? frame.reads : frame.copies) += count;
    (read ? frame.readBytes : frame.copyBytes) += bytes;
}
static void phase(PspPerf::Phase phase, unsigned duration) {
    if (!started) return;
    if (phase == PspPerf::Phase::GeSubmit) frame.submit += duration;
    if (phase == PspPerf::Phase::GeWait) frame.wait += duration;
}
void finish(std::uint64_t ready, std::uint64_t observed) {
    if (!started) return;
    auto& screen = windows[static_cast<unsigned>(current)];
    screen.work.add(ready - started);
    screen.frame.add(std::max(observed, ready) - started);
    ++screen.frames;
    auto& sum = screen.totals;
    sum.software += frame.software;
    sum.sprites += frame.sprites;
    sum.uploads += frame.uploads;
    sum.uploadBytes += frame.uploadBytes;
    sum.copies += frame.copies;
    sum.copyBytes += frame.copyBytes;
    sum.reads += frame.reads;
    sum.readBytes += frame.readBytes;
    sum.submit += frame.submit;
    sum.wait += frame.wait;
    started = 0;
}
static void report() {
    for (unsigned i = 0; i < windows.size(); ++i) {
        auto& w = windows[i];
        if (!w.frames) continue;
        const auto format = [&](const Distribution& d) {
            return std::array<unsigned, 5>{static_cast<unsigned>(d.sum / w.frames),
                d.percentile(50, w.frames), d.percentile(95, w.frames),
                d.percentile(99, w.frames), static_cast<unsigned>(d.maximum)};
        };
        const auto work = format(w.work);
        const auto frameTime = format(w.frame);
        const auto& t = w.totals;
        char line[440];
        std::snprintf(line, sizeof(line),
            "PSP interface scene=%s frames=%u work_us=%u/%u/%u/%u/%u frame_us=%u/%u/%u/%u/%u "
            "sw=%u ge=%u uploads=%u upload_bytes=%u copies=%u copy_bytes=%u readbacks=%u "
            "readback_bytes=%u ge_submit_us=%u ge_wait_us=%u\n", names[i], w.frames,
            work[0], work[1], work[2], work[3], work[4], frameTime[0], frameTime[1], frameTime[2],
            frameTime[3], frameTime[4], t.software, t.sprites, t.uploads, t.uploadBytes, t.copies,
            t.copyBytes, t.reads, t.readBytes, t.submit, t.wait);
        debug << line;
        w = {};
    }
}
}

namespace PspPerf {
DrawTargetWork drawTargetWork;
namespace {

struct Timing {
    std::uint64_t sum = 0;
    std::uint64_t max = 0;
    unsigned count = 0;

    void add(std::uint64_t duration) {
        sum += duration;
        max = std::max(max, duration);
        ++count;
    }
};

constexpr const char* names[] = {
    "input", "sim", "scroll", "draw", "weather", "weather_draw", "selection", "compose", "scale", "color", "transfer", "display", "png", "menu", "dork_frame", "tiles", "pcm", "wav", "ogg", "log", "water_draw", "ge", "water_scene_ge", "water_post", "readback", "asset_color", "decor_upload",
    "water_geometry", "water_pixels", "water_edges", "water_flush", "world_flush",
    "fb_writeback", "fb_invalidate", "fb_dma", "fb_cpu_copy",
    "sim_events", "sim_entities", "sim_collisions", "sim_cleanup",
    "scroll_prepare", "scroll_prefetch", "scroll_target", "scroll_clear", "scroll_stamp", "scroll_setup", "scroll_copy", "draw_target", "water_ge_commands", "water_ge_wait", "ge_submit", "ge_wait",
};
static_assert(std::size(names) == static_cast<unsigned>(Phase::Count));
std::array<Timing, std::size(names)> phases{};
std::array<unsigned, std::size(names)> framePhases{};
std::array<unsigned, std::size(names)> worstPhases{};
constexpr unsigned histogramStep = 2000;
std::array<unsigned, 512> histogram{};
constexpr std::array thresholds{33333u, 50000u, 100000u, 200000u, 300000u, 500000u};
std::array<unsigned, thresholds.size()> over{};
std::array<unsigned, thresholds.size()> windowsOver{};
unsigned pacingFrames = 0, pacingWindows = 0, slowest = 0;
std::uint64_t slowTime = 0;
std::uint64_t lastInputStart = 0;
int worstCamera = 0;
bool previousGameplay = false;
bool inDialogue = false;
unsigned simulationOrdinal = 0, detailFrames = 0;
bool sampleSimulation = false;
struct FrameWork {
    unsigned requested = 0, executed = 0;
    unsigned animated = 0, gore = 0, splatters = 0, events = 0;
    unsigned scaled = 0, scaledPixels = 0;
    unsigned particleUs = 0, created = 0, destroyed = 0, reused = 0;
};
FrameWork currentWork{}, worstWork{};
struct EntitySample {
    Timing time;
    unsigned visited = 0, removed = 0;
};
std::array<EntitySample, static_cast<unsigned>(EntityWork::Count)> entitySamples{};
GoreSplatter::Slots::Stats lastPool{};

struct FrameScheduleStats {
    static constexpr unsigned bucketUs = 1000;
    std::array<unsigned, 128> workHistogram{};
    std::array<unsigned, 5> intervals{}, newIntervals{}, slackRanges{};
    std::array<unsigned, 11> steps{};
    Timing work, limiter, vsync, overhead, late, simulation;
    std::int64_t slackSum = 0, slackMin = 0;
    std::uint64_t lastReadyUs = 0, lastQueuedUs = 0, lastObservedUs = 0;
    std::uint64_t lastDeadlineUs = 0;
    std::uint32_t lastVcount = 0, lastExpectedVcount = 0;
    unsigned refresh = 0, rendered = 0, repeated = 0, programmed = 0, presented = 0, resync = 0;
    unsigned waits = 0, errors = 0, onTime = 0, missed = 0, lostSlots = 0, lateRunMax = 0;
    unsigned requested = 0, executed = 0, clamped = 0;
    unsigned lateOgg = 0;
    std::uint64_t lateOggUs = 0;
};
FrameScheduleStats schedule{};
PresentationTrace lastTrace{};
unsigned lateRun = 0, lateWindows = 0, consecutiveLateWindows = 0;
bool hasNewFrame = false;
std::uint32_t previousNewFrame = 0;

unsigned workPercentile(unsigned p) {
    const auto rank = (schedule.work.count * p + 99) / 100;
    unsigned seen = 0;
    for (unsigned i = 0; i < schedule.workHistogram.size(); ++i) {
        seen += schedule.workHistogram[i];
        if (seen >= rank) return i + 1 == schedule.workHistogram.size()
            ? schedule.work.max : std::min<std::uint64_t>((i + 1) * schedule.bucketUs, schedule.work.max);
    }
    return 0;
}

void reportSchedule() {
    if (!schedule.work.count && !schedule.errors) return;
    lateWindows += schedule.missed != 0;
    consecutiveLateWindows += schedule.lateRunMax > 1;
    const auto avg = [](const Timing& t) -> unsigned {
        return t.count ? static_cast<unsigned>(t.sum / t.count) : 0;
    };
    const auto deadlines = schedule.onTime + schedule.missed;
    char line[512];
    std::snprintf(line, sizeof(line),
                  "PSP frame_scheduler target_fps=30 refresh_millihz=%u active_flips=%u rendered=%u programmed=%u "
                  "observed_new=%u repeated=%u on_time=%u missed_deadline=%u missed_vblanks=%u "
                  "resync=%u wait_calls=%u errors=%u late_run_max=%u late_windows=%u multi_late_windows=%u\n",
                  schedule.refresh, schedule.work.count, schedule.rendered, schedule.programmed, schedule.presented,
                  schedule.repeated, schedule.onTime, schedule.missed, schedule.lostSlots,
                  schedule.resync, schedule.waits, schedule.errors, schedule.lateRunMax, lateWindows, consecutiveLateWindows);
    debug << line;
    std::snprintf(line, sizeof(line),
                  "PSP frame_budget_us work_avg=%u work_p50=%u work_p95=%u work_p99=%u work_max=%llu "
                  "ready_slack_avg=%lld ready_slack_min=%lld limiter_wait_avg=%u vsync_wait_avg=%u "
                  "schedule_overhead_avg=%u schedule_overhead_max=%llu deadline_late_avg=%u deadline_late_max=%llu\n",
                  avg(schedule.work), workPercentile(50), workPercentile(95), workPercentile(99),
                  static_cast<unsigned long long>(schedule.work.max),
                  static_cast<long long>(deadlines ? schedule.slackSum / deadlines : 0),
                  static_cast<long long>(schedule.slackMin), avg(schedule.limiter), avg(schedule.vsync),
                  avg(schedule.overhead), static_cast<unsigned long long>(schedule.overhead.max),
                  avg(schedule.late), static_cast<unsigned long long>(schedule.late.max));
    debug << line;
    const auto& i = schedule.intervals;
    const auto& n = schedule.newIntervals;
    const auto& s = schedule.slackRanges;
    std::snprintf(line, sizeof(line),
                  "PSP presentation_interval refresh_1=%u refresh_2=%u refresh_3=%u refresh_4=%u refresh_5_plus=%u "
                  "new_1=%u new_2=%u new_3=%u new_4=%u new_5_plus=%u\n"
                  "PSP frame_slack at_least_10ms=%u from_5ms=%u from_2ms=%u below_2ms=%u missed=%u\n",
                  i[0], i[1], i[2], i[3], i[4], n[0], n[1], n[2], n[3], n[4], s[0], s[1], s[2], s[3], s[4]);
    debug << line;
    const auto& k = schedule.steps;
    std::snprintf(line, sizeof(line),
                  "PSP frame_steps requested=%u executed=%u clamped=%u sim_avg_us=%u sim_us_per_step=%u "
                  "steps_0=%u steps_1=%u steps_2=%u steps_3=%u steps_4=%u steps_5=%u steps_6=%u "
                  "steps_7=%u steps_8=%u steps_9=%u steps_10_plus=%u late_ogg=%u late_ogg_us=%llu\n",
                  schedule.requested, schedule.executed, schedule.clamped, avg(schedule.simulation),
                  schedule.executed ? static_cast<unsigned>(schedule.simulation.sum / schedule.executed) : 0,
                  k[0], k[1], k[2], k[3], k[4], k[5], k[6], k[7], k[8], k[9], k[10], schedule.lateOgg,
                  static_cast<unsigned long long>(schedule.lateOggUs));
    debug << line;
    std::snprintf(line, sizeof(line),
                  "PSP frame_last_us ready=%llu deadline_est=%llu queue_call=%llu observed=%llu vcount=%u target_vcount=%u\n",
                  static_cast<unsigned long long>(schedule.lastReadyUs),
                  static_cast<unsigned long long>(schedule.lastDeadlineUs),
                  static_cast<unsigned long long>(schedule.lastQueuedUs),
                  static_cast<unsigned long long>(schedule.lastObservedUs), schedule.lastVcount, schedule.lastExpectedVcount);
    debug << line;
    if (lastTrace.queueBefore) {
        const auto& t = lastTrace;
        std::snprintf(line, sizeof(line),
            "PSP present sample ready=%llu queue_before=%llu queue_after=%llu v_before=%u v_after=%u "
            "first_wake=%llu last_wake=%llu confirmed=%llu target=%u observed=%u buffer=%u slack=%lld\n",
            static_cast<unsigned long long>(t.ready), static_cast<unsigned long long>(t.queueBefore),
            static_cast<unsigned long long>(t.queueAfter), static_cast<unsigned>(t.vcountBefore),
            static_cast<unsigned>(t.vcountAfter), static_cast<unsigned long long>(t.firstWake),
            static_cast<unsigned long long>(t.lastWake), static_cast<unsigned long long>(t.confirmed),
            static_cast<unsigned>(t.target), static_cast<unsigned>(t.observed),
            static_cast<unsigned>(t.buffer), static_cast<long long>(t.slack));
        debug << line;
    }
    lastTrace = {};
    schedule = {};
}

unsigned percentile(unsigned p) {
    if (!pacingFrames) return 0;
    const auto rank = (pacingFrames * p + 99) / 100;
    unsigned seen = 0;
    for (unsigned i = 0; i < histogram.size(); ++i) {
        seen += histogram[i];
        if (seen >= rank) return i + 1 == histogram.size() ? slowest : std::min((i + 1) * histogramStep, slowest);
    }
    return slowest;
}

void reportPacing() {
    if (!pacingFrames) return;
    ++pacingWindows;
    for (unsigned i = 0; i < thresholds.size(); ++i) windowsOver[i] += over[i] != 0;
    char line[768];
    std::snprintf(line, sizeof(line),
                  "PSP pacing samples=%u p50_us=%u p95_us=%u p99_us=%u max_us=%u "
                  "gt33=%u gt50=%u gt100=%u gt200=%u gt300=%u gt500=%u slow_us=%llu "
                  "windows=%u w33=%u w50=%u w100=%u w200=%u w300=%u w500=%u\n",
                  pacingFrames, percentile(50), percentile(95), percentile(99), slowest,
                  over[0], over[1], over[2], over[3], over[4], over[5],
                  static_cast<unsigned long long>(slowTime), pacingWindows,
                  windowsOver[0], windowsOver[1], windowsOver[2], windowsOver[3], windowsOver[4], windowsOver[5]);
    debug << line;
    if (slowest > 100000) {
        const auto time = [&](Phase phase) { return worstPhases[static_cast<unsigned>(phase)]; };
        std::snprintf(line, sizeof(line),
                      "PSP slow frame us=%u camera=%d sim=%u draw=%u scroll=%u png=%u tiles=%u "
                      "decor_upload=%u pcm=%u ogg=%u ge=%u transfer=%u display=%u log_enqueue=%u\n"
                      "PSP slow work requested=%u executed=%u animated=%u gore=%u splatter=%u events=%u "
                      "scaled=%u scaled_pixels=%u sim_detail_us=%u/%u/%u/%u "
                      "splatter_draw_us=%u drop_created=%u drop_destroyed=%u drop_reused=%u\n",
                      slowest, worstCamera, time(Phase::Simulation), time(Phase::Draw), time(Phase::Scroll),
                      time(Phase::Png), time(Phase::Tiles), time(Phase::DecorUpload), time(Phase::Pcm),
                      time(Phase::Ogg), time(Phase::GameplayGe), time(Phase::Transfer),
                      time(Phase::Display), time(Phase::Log),
                      worstWork.requested, worstWork.executed, worstWork.animated, worstWork.gore,
                      worstWork.splatters, worstWork.events, worstWork.scaled, worstWork.scaledPixels,
                      time(Phase::SimEvents), time(Phase::SimEntities),
                      time(Phase::SimCollisions), time(Phase::SimCleanup),
                      worstWork.particleUs, worstWork.created, worstWork.destroyed, worstWork.reused);
        debug << line;
    }
    histogram = {};
    over = {};
    slowTime = pacingFrames = slowest = 0;
}

Timing frameIntervals;
std::uint64_t windowStart = 0;
std::uint64_t lastPresent = 0;
unsigned frames = 0;
unsigned gameplayFrames = 0;
unsigned steps = 0;
unsigned columns = 0;
unsigned batches = 0;
struct ScrollWork {
    unsigned views = 0, still = 0, sameNative = 0, unchangedColumns = 0;
    unsigned wrap = 0, targetChanges = 0, full = 0, partial = 0, reused = 0;
    unsigned pixels = 0, copies = 0, deltaX = 0, deltaY = 0;
} scroll;
struct ScrollRepairWork {
    unsigned eligible = 0, empty = 0, exact = 0, bands = 0, box = 0, full = 0;
    unsigned dirtyTiles = 0, pixels = 0, before = 0, after = 0;
    unsigned spans = 0, rows = 0, merges = 0, budgetExhausted = 0;
    unsigned exactRectangles = 0, candidates = 0, comparisons = 0;
    unsigned oldFragmented = 0, oldRecovered = 0;
    unsigned samples = 0, sumUs = 0, maxUs = 0;
} scrollRepairWork;
struct ScrollStagingWork {
    unsigned moves = 0, rebases = 0, paddingBytes = 0;
} scrollStagingWork;
unsigned scrollPlannerOrdinal = 0;
std::array<unsigned, static_cast<unsigned>(ScrollFullCause::Count)> scrollFullCauses{};
int previousScrollX = -1, previousScrollY = -1;
bool scrollUpdatedColumns = false;
bool drewLevel = false;
unsigned geFrames = 0, geSprites = 0, geUploads = 0, geBytes = 0, geBatches = 0;
unsigned geRotated = 0, geEvictions = 0;
unsigned geSegments = 0, geSplits = 0, geAtlasPressure = 0, geCpuOps = 0, geErrors = 0;
unsigned copiedBytes = 0, readbackBytes = 0, peakHeap = 0;
unsigned frameCopied = 0, frameReadback = 0, frameGeLists = 0, frameGeErrors = 0;
constexpr std::array frameCauses{"initial", "water", "software", "dialogue", "hud", "present", "repeat", "diagnostic"};
static_assert(frameCauses.size() == static_cast<unsigned>(FrameCause::Count));
std::array<unsigned, frameCauses.size()> framebufferUploads{}, framebufferReadbacks{};
unsigned framebufferAccesses = 0, framebufferAccessWithoutCopy = 0, framebufferRepeats = 0;
unsigned overwriteSkipRead = 0, overwriteSkipUpload = 0, repeatSkipUpload = 0;
unsigned waterOrdinal = 0, waterSamples = 0;
WaterRowsWork waterWork;
struct WaterTraffic {
    unsigned frames = 0;
    unsigned uploads = 0;
    unsigned readbacks = 0;
    unsigned uploadedBytes = 0;
    unsigned readbackBytes = 0;
    unsigned transferUs = 0;
    unsigned readbackUs = 0;
    unsigned geLists = 0;
    unsigned geErrors = 0;
};
WaterTraffic waterTraffic;
struct WaterGeWork {
    unsigned calls = 0, bands = 0, sprites = 0, blocks = 0;
    unsigned copied = 0, shaded = 0, cleared = 0, basePreserved = 0;
} waterGeWork;
int cameraX = 0;
unsigned enemiesInLevel = 0;
unsigned shotsInLevel = 0;

unsigned microseconds(std::uint64_t value) {
    return static_cast<unsigned>(std::min<std::uint64_t>(value, UINT32_MAX));
}

void reportWater() {
    if (!waterTraffic.frames) return;
    char line[768];
    std::snprintf(line, sizeof(line),
                  "PSP water frames=%u uploads=%u readbacks=%u upload_bytes=%u readback_bytes=%u "
                  "transfer_us=%u readback_us=%u ge_lists=%u ge_errors=%u samples=%u "
                  "logical_bands=%u visible_bands=%u merged_bands=%u rows=%u opaque_rows=%u zero_shift_rows=%u "
                  "skipped_pixel_rows=%u source_pixels=%u copied_pixels=%u blended_pixels=%u cleared_pixels=%u "
                  "pixel_read_bytes=%u pixel_write_bytes=%u\n",
                  waterTraffic.frames, waterTraffic.uploads, waterTraffic.readbacks,
                  waterTraffic.uploadedBytes, waterTraffic.readbackBytes, waterTraffic.transferUs, waterTraffic.readbackUs,
                  waterTraffic.geLists, waterTraffic.geErrors, waterSamples, waterWork.logicalBands, waterWork.visibleBands,
                  waterWork.mergedBands, waterWork.rows, waterWork.opaqueRows, waterWork.zeroShiftRows, waterWork.skippedRows,
                  waterWork.pixels, waterWork.copiedPixels, waterWork.blendedPixels, waterWork.clearedPixels,
                  (waterWork.pixels + waterWork.destinationReads) * 4,
                  (waterWork.copiedPixels + waterWork.blendedPixels + waterWork.clearedPixels) * 4);
    debug << line;
    if (waterGeWork.calls) {
        std::snprintf(line, sizeof(line),
                      "PSP water pipeline ge_calls=%u bands=%u sprites=%u blocks=%u local_copy_bytes=%u "
                      "shaded_pixels=%u cleared_pixels=%u base_preserved=%u scratch_edram=65536\n",
                      waterGeWork.calls, waterGeWork.bands, waterGeWork.sprites, waterGeWork.blocks,
                      waterGeWork.copied * 4, waterGeWork.shaded, waterGeWork.cleared, waterGeWork.basePreserved);
        debug << line;
    }
    waterGeWork = {};
    waterTraffic = {};
    waterWork = {};
    waterSamples = 0;
}

struct FrameCopyCount { unsigned count = 0, bytes = 0; };
std::array<FrameCopyCount, static_cast<unsigned>(FrameCopyPath::Count)> frameCopies{};

void reportFramebuffer() {
    char line[480];
    auto length = std::snprintf(line, sizeof(line),
        "PSP framebuffer cpu_access=%u no_copy=%u repeat=%u repeat_skip_up=%u "
        "overwrite_skip_up=%u overwrite_skip_down=%u full_up/down",
        framebufferAccesses, framebufferAccessWithoutCopy, framebufferRepeats, repeatSkipUpload,
        overwriteSkipUpload, overwriteSkipRead);
    for (unsigned i = 0; i < frameCauses.size(); ++i) {
        if (!framebufferUploads[i] && !framebufferReadbacks[i]) continue;
        length += std::snprintf(line + length, sizeof(line) - length, " %s=%u/%u",
            frameCauses[i], framebufferUploads[i], framebufferReadbacks[i]);
    }
    line[length++] = '\n';
    line[length] = '\0';
    debug << line;
    framebufferAccesses = framebufferAccessWithoutCopy = framebufferRepeats = 0;
    overwriteSkipRead = overwriteSkipUpload = repeatSkipUpload = 0;
    framebufferUploads = framebufferReadbacks = {};
    constexpr std::array paths{"ge_water", "dmac_up", "cpu_up", "dmac_down", "cpu_down"};
    if (std::any_of(frameCopies.begin(), frameCopies.end(), [](const auto& item) { return item.count != 0; })) {
        length = std::snprintf(line, sizeof(line), "PSP framebuffer routes count/bytes");
        for (unsigned i = 0; i < frameCopies.size(); ++i) {
            const auto& item = frameCopies[i];
            length += std::snprintf(line + length, sizeof(line) - length, " %s=%u/%u",
                                    paths[i], item.count, item.bytes);
        }
        line[length++] = '\n';
        line[length] = '\0';
        debug << line;
    }
    frameCopies = {};
}

void reportEntities() {
    constexpr std::array names{"update_splatters", "splatters", "gore", "enemies", "enemy_shots",
        "bb_shots", "impacts", "bonus", "other"};
    static_assert(names.size() == entitySamples.size());
    char line[480];
    if (entitySamples[0].time.count) {
        auto length = std::snprintf(line, sizeof(line), "PSP entities sum_us/visits/removed");
        for (unsigned i = 0; i < names.size(); ++i) {
            const auto& sample = entitySamples[i];
            length += std::snprintf(line + length, sizeof(line) - length, " %s=%llu/%u/%u",
                names[i], static_cast<unsigned long long>(sample.time.sum), sample.visited, sample.removed);
        }
        line[length++] = '\n';
        line[length] = '\0';
        debug << line;
    }
    entitySamples = {};
    const auto& pool = GoreSplatter::poolStats();
    if (!pool.created) return;
    std::snprintf(line, sizeof(line),
        "PSP gore pool cumulative_created=%u destroyed=%u reused=%u growth=%u live=%u peak=%u slots=%u bytes=%zu object=%zu\n",
        pool.created, pool.destroyed, pool.reused, pool.growth, pool.live, pool.peak, pool.capacity,
        pool.bytes, sizeof(GoreSplatter));
    debug << line;
}

void reportScroll() {
    if (!scroll.views) return;
    char line[416];
    std::snprintf(line, sizeof(line),
                  "PSP scroll views=%u still=%u same_native=%u no_columns=%u wrap=%u targets=%u "
                  "full=%u partial=%u reused=%u pixels=%u read_bytes=%u write_bytes=%u copies=%u dx=%u dy=%u\n",
                  scroll.views, scroll.still, scroll.sameNative, scroll.unchangedColumns, scroll.wrap,
                  scroll.targetChanges, scroll.full, scroll.partial, scroll.reused,
                  scroll.pixels, 4 * scroll.pixels, 4 * scroll.pixels, scroll.copies, scroll.deltaX, scroll.deltaY);
    debug << line;
    scroll = {};
    if (scrollStagingWork.moves || scrollStagingWork.rebases) {
        std::snprintf(line, sizeof(line), "PSP scroll staging moves=%u rebases=%u padding_write_bytes=%u\n",
                      scrollStagingWork.moves, scrollStagingWork.rebases, scrollStagingWork.paddingBytes);
        debug << line;
    }
    scrollStagingWork = {};
    const auto& c = scrollFullCauses;
    std::snprintf(line, sizeof(line),
                  "PSP scroll full_reason horiz=%u vert=%u no_base=%u readback=%u target=%u "
                  "generic=%u area=%u fragmented=%u reset=%u transition=%u cost=%u planner_budget=%u\n",
                  c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8], c[9], c[10], c[11], c[12]);
    debug << line;
    scrollFullCauses = {};
    const auto& work = scrollRepairWork;
    const auto dirtyPixels = work.dirtyTiles * PspScrollView::tile * PspScrollView::tile;
    if (work.eligible) {
        std::snprintf(line, sizeof(line),
                      "PSP scroll repair eligible=%u empty=%u exact=%u bands=%u box=%u full=%u "
                      "dirty_tiles=%u dirty_pixels=%u repair_pixels=%u extra_pixels=%u "
                      "rectangles_before=%u rectangles_after=%u spans=%u rows=%u merges=%u budget_exhausted=%u\n",
                      work.eligible, work.empty, work.exact, work.bands, work.box, work.full,
                      work.dirtyTiles, dirtyPixels, work.pixels, work.pixels - dirtyPixels,
                      work.before, work.after, work.spans, work.rows, work.merges, work.budgetExhausted);
        debug << line;
        std::snprintf(line, sizeof(line),
                      "PSP scroll planner samples=%u total_us=%u max_us=%u exact_rectangles=%u "
                      "candidates=%u comparisons=%u full_selected=%u old_fragmented=%u old_fragmented_recovered=%u\n",
                      work.samples, work.sumUs, work.maxUs, work.exactRectangles,
                      work.candidates, work.comparisons, work.full, work.oldFragmented, work.oldRecovered);
        debug << line;
    }
    scrollRepairWork = {};
}

void reportDrawTarget() {
    const auto& work = drawTargetWork;
    if (work.bindRequests || work.validations) {
        char line[320];
        std::snprintf(line, sizeof(line),
            "PSP draw target requests=%u reads=%u binds=%u checks=%u reuse=%u invalidations=%u fast_access=%u damage=%u\n",
            work.bindRequests, work.targetReads, work.binds, work.validations, work.reuses,
            work.invalidations, work.fastAccess, work.damage);
        debug << line;
    }
    drawTargetWork = {};
}

void report(std::uint64_t ended) {
    if (!frames || !windowStart || ended <= windowStart) return;
    const auto period = ended - windowStart;
    const unsigned fpsTenths = frames * 10'000'000ULL / period;
    const auto heap = mallinfo();
    peakHeap = std::max(peakHeap, static_cast<unsigned>(heap.uordblks));
    char line[2528];
    const auto heading = std::snprintf(line, sizeof(line),
                  "PSP perf window_us=%llu fps=%u.%u frames=%u level_frames=%u "
                  "frame_avg_us=%u frame_max_us=%u steps=%u camera_x=%d camera_top=%d enemies=%u shots=%u "
                  "scroll_columns=%u scroll_batches=%u ge_frames=%u "
                  "ge_sprites=%u ge_uploads=%u ge_upload_bytes=%u ge_batches=%u "
                  "ge_rotated=%u ge_evictions=%u ge_segments=%u ge_splits=%u ge_atlas_pressure=%u ge_cpu_ops=%u ge_submit_errors=%u "
                  "native_copy_bytes=%u native_readback_bytes=%u heap_peak_sampled=%u "
                  "cpu_mhz=%d bus_mhz=%d heap_live=%u heap_free=%u kernel_free=%u\n",
                  static_cast<unsigned long long>(period), fpsTenths / 10, fpsTenths % 10,
                  frames, gameplayFrames, microseconds(frameIntervals.sum / frames), microseconds(frameIntervals.max), steps,
                  cameraX, PspView::cameraTop(), enemiesInLevel, shotsInLevel, columns, batches,
                  geFrames, geSprites, geUploads, geBytes, geBatches,
                  geRotated, geEvictions, geSegments, geSplits, geAtlasPressure, geCpuOps, geErrors,
                  copiedBytes, readbackBytes, peakHeap,
                  scePowerGetCpuClockFrequencyInt(), scePowerGetBusClockFrequencyInt(),
                  static_cast<unsigned>(heap.uordblks), static_cast<unsigned>(heap.fordblks),
                  static_cast<unsigned>(sceKernelTotalFreeMemSize()));

    constexpr char label[] = "PSP timings_us avg/max/n";
    if (heading < 0 || static_cast<std::size_t>(heading) >= sizeof(line) - sizeof(label) - 1) return;
    std::size_t length = heading;
    std::memcpy(line + length, label, sizeof(label) - 1);
    length += sizeof(label) - 1;
    for (std::size_t i = 0; i < phases.size(); ++i) {
        const auto& phase = phases[i];
        const int added = std::snprintf(line + length, sizeof(line) - length, " %s=%u/%u/%u", names[i],
                                        phase.count ? microseconds(phase.sum / phase.count) : 0,
                                        microseconds(phase.max), phase.count);
        if (added < 0 || static_cast<std::size_t>(added) >= sizeof(line) - length - 1) break;
        length += added;
    }
    line[length++] = '\n';
    line[length] = '\0';

    windowStart = ended;
    phases = {};
    frameIntervals = {};
    frames = gameplayFrames = steps = columns = batches = 0;
    geFrames = geSprites = geUploads = geBytes = geBatches = 0;
    geRotated = geEvictions = 0;
    geSegments = geSplits = geAtlasPressure = geCpuOps = geErrors = 0;
    copiedBytes = readbackBytes = 0;
    const auto writeStarted = now();
    debug << line;
    reportScroll();
    reportDrawTarget();
    reportWater();
    reportFramebuffer();
    PspScreenPerf::report();
    reportEntities();
    PspWorldProfile::report();
    reportPacing();
    reportSchedule();
#if !PSP_MEDIA_ENGINE
    PspMusic::reportActivations();
#endif
    PspAssets::report();
    record(Phase::Log, writeStarted);
}

}  // namespace

std::uint64_t now() { return sceKernelGetSystemTimeWide(); }

std::uint64_t record(Phase phase, std::uint64_t started) {
    const auto ended = now();
    const auto duration = ended - started;
    PspScreenPerf::phase(phase, microseconds(duration));
    if (phase == Phase::Input) lastInputStart = started;
    if (phase == Phase::Transfer || phase == Phase::GameplayGe || phase == Phase::WorldFlush)
        PspWorldProfile::shared(duration);
    const auto index = static_cast<unsigned>(phase);
    phases[index].add(duration);
    framePhases[index] += microseconds(duration);
    return ended;
}

void beginSimulation(unsigned requested) {
    currentWork.requested = requested;
    sampleSimulation = simulationOrdinal++ % 32 == 0 || followSlowFrame();
}

bool simulationDetail() { return sampleSimulation; }

void entityWork(EntityWork kind, std::uint64_t started, unsigned visited, unsigned removed) {
    auto& sample = entitySamples[static_cast<unsigned>(kind)];
    sample.time.add(now() - started);
    sample.visited += visited;
    sample.removed += removed;
}

void particleDraw(unsigned time) { currentWork.particleUs = time; }
bool followSlowFrame() { return detailFrames != 0; }

void simulationSteps(unsigned count) {
    steps += count;
    currentWork.executed = count;
    sampleSimulation = false;
}

void worldWork(unsigned animated, unsigned gore, unsigned splatters, unsigned activeEvents) {
    currentWork.animated = animated;
    currentWork.gore = gore;
    currentWork.splatters = splatters;
    currentWork.events = activeEvents;
}

void scaledWorld(unsigned pixels) {
    ++currentWork.scaled;
    currentWork.scaledPixels += pixels;
}

void scrollWork(unsigned count, unsigned draws) {
    columns += count;
    batches += draws;
    scrollUpdatedColumns = count != 0;
}

void scrollFullCause(ScrollFullCause cause) {
    ++scrollFullCauses[static_cast<unsigned>(cause)];
}

void scrollStagingMove(bool reused, unsigned paddingBytes) {
    if (reused) ++scrollStagingWork.moves;
    else ++scrollStagingWork.rebases;
    scrollStagingWork.paddingBytes += paddingBytes;
}

bool sampleScrollPlanner() { return (scrollPlannerOrdinal++ & 31u) == 0; }

void scrollRepair(const PspScrollView::Repair& repair, unsigned spans, unsigned rows,
                  bool sampled, unsigned planUs) {
    using PspScrollView::PlanKind;
    auto& work = scrollRepairWork;
    ++work.eligible;
    work.empty += repair.count == 0;
    work.exact += repair.count && repair.kind == PlanKind::Exact;
    work.bands += repair.kind == PlanKind::Bands;
    work.box += repair.kind == PlanKind::Box;
    work.full += repair.pixels == PspScrollView::width * PspScrollView::height;
    work.dirtyTiles += repair.dirtyTiles;
    work.pixels += repair.pixels;
    work.before += repair.oldRectangles;
    work.after += repair.count;
    work.spans += spans;
    work.rows += rows;
    work.merges += repair.merges;
    work.budgetExhausted += repair.budgetExhausted;
    work.exactRectangles += repair.exactRectangles;
    work.candidates += repair.candidates;
    work.comparisons += repair.comparisons;
    const bool oldFragmented = repair.oldRectangles > 8;
    work.oldFragmented += oldFragmented;
    work.oldRecovered += oldFragmented && repair.pixels < PspScrollView::width * PspScrollView::height;
    if (sampled) {
        ++work.samples;
        work.sumUs += planUs;
        work.maxUs = std::max(work.maxUs, planUs);
    }
}

void scrollView(int x, int y, bool wrap, bool sameNative, bool changedTarget, unsigned pixels, unsigned copies) {
    ++scroll.views;
    scroll.still += x == previousScrollX && y == previousScrollY;
    if (previousScrollX >= 0) scroll.deltaX += std::abs(x - previousScrollX);
    if (previousScrollY >= 0) scroll.deltaY += std::abs(y - previousScrollY);
    previousScrollX = x;
    previousScrollY = y;
    scroll.sameNative += sameNative;
    scroll.unchangedColumns += !scrollUpdatedColumns;
    scroll.wrap += wrap;
    scroll.targetChanges += changedTarget;
    scroll.full += pixels == 480 * 272;
    scroll.partial += pixels && pixels < 480 * 272;
    scroll.reused += pixels == 0;
    scroll.pixels += pixels;
    scroll.copies += copies;
}

void gameDraw(int camera, unsigned enemies, unsigned shots) {
    drewLevel = true;
    cameraX = camera;
    enemiesInLevel = enemies;
    shotsInLevel = shots;
}

void geFrame(unsigned sprites, unsigned uploads, unsigned bytes, unsigned batches, unsigned rotated) {
    PspScreenPerf::ge(sprites, uploads, bytes);
    ++geFrames;
    geSprites += sprites;
    geUploads += uploads;
    geBytes += bytes;
    geBatches += batches;
    geRotated += rotated;
}

void geSplit(bool atlasPressure) {
    ++geSplits;
    geAtlasPressure += atlasPressure;
}

void geSegment() { ++geSegments; ++frameGeLists; }
void geCpuOperation() { ++geCpuOps; }
void geSubmissionError() { ++geErrors; ++frameGeErrors; }
void frameCopy(FrameCopyPath path, unsigned count, unsigned bytes) {
    if (path != FrameCopyPath::GeWater)
        PspScreenPerf::transfer(path == FrameCopyPath::DmaReadback || path == FrameCopyPath::CpuReadback,
                                count, bytes);
    auto& item = frameCopies[static_cast<unsigned>(path)];
    item.count += count;
    item.bytes += bytes;
}

void presentationTrace(const PresentationTrace& trace) {
    // Keep a sampled positive-slack miss in preference to an ordinary sample.
    const auto anomaly = [](const PresentationTrace& t) {
        return t.slack > 0 && PspFrame::forwardDistance(t.target, t.observed);
    };
    if (!lastTrace.queueBefore || anomaly(trace) || !anomaly(lastTrace)) lastTrace = trace;
}

void nativeTransfer(unsigned bytes, FrameCause cause) {
    copiedBytes += bytes;
    frameCopied += bytes;
    ++framebufferUploads[static_cast<unsigned>(cause)];
}

void nativeReadback(unsigned bytes, FrameCause cause) {
    readbackBytes += bytes;
    frameReadback += bytes;
    ++framebufferReadbacks[static_cast<unsigned>(cause)];
}

FrameCause cpuFrameCause() {
    if (inDialogue) return FrameCause::Dialogue;
    const auto layer = PspView::layer();
    if (layer == PspView::Layer::HudLeft || layer == PspView::Layer::HudRight) return FrameCause::Hud;
    return FrameCause::Software;
}

void cpuFrameAccess(bool copied) {
    ++framebufferAccesses;
    framebufferAccessWithoutCopy += !copied;
}

void overwriteFrame(bool skippedRead, bool skippedUpload) {
    cpuFrameAccess(false);
    overwriteSkipRead += skippedRead;
    overwriteSkipUpload += skippedUpload;
}

void repeatedFrame(bool reusedStaging) {
    ++framebufferRepeats;
    repeatSkipUpload += reusedStaging;
}

bool sampleWaterRows() { return waterOrdinal++ % 32 == 0; }

void waterGe(unsigned bands, unsigned sprites, unsigned blocks, unsigned copiedPixels,
             unsigned shadedPixels, unsigned clearedPixels, bool basePreserved) {
    ++waterGeWork.calls;
    waterGeWork.bands += bands;
    waterGeWork.sprites += sprites;
    waterGeWork.blocks += blocks;
    waterGeWork.copied += copiedPixels;
    waterGeWork.shaded += shadedPixels;
    waterGeWork.cleared += clearedPixels;
    waterGeWork.basePreserved += basePreserved;
}

void waterRows(const WaterRowsWork& work) {
    ++waterSamples;
    waterWork.logicalBands += work.logicalBands;
    waterWork.visibleBands += work.visibleBands;
    waterWork.mergedBands += work.mergedBands;
    waterWork.rows += work.rows;
    waterWork.opaqueRows += work.opaqueRows;
    waterWork.zeroShiftRows += work.zeroShiftRows;
    waterWork.skippedRows += work.skippedRows;
    waterWork.pixels += work.pixels;
    waterWork.destinationReads += work.destinationReads;
    waterWork.copiedPixels += work.copiedPixels;
    waterWork.blendedPixels += work.blendedPixels;
    waterWork.clearedPixels += work.clearedPixels;
}

void geEviction() { ++geEvictions; }

std::uint64_t lastPresentation() { return lastPresent; }

void dialogue(bool active) { inDialogue = active; }

void frameSchedule(const PspFrame::Work& work, const PspFrame::Deadline& deadline,
                   const PspFrame::Presentation& sample, std::uint64_t ready,
                   std::uint32_t previous, bool repeat, unsigned refreshMillihz) {
    schedule.refresh = refreshMillihz;
    schedule.lastReadyUs = ready;
    schedule.lastDeadlineUs = deadline.predictedUs;
    schedule.lastQueuedUs = sample.queuedUs;
    schedule.lastObservedUs = sample.observedUs;
    schedule.lastVcount = sample.vblank;
    schedule.lastExpectedVcount = deadline.target;
    const auto workStart = deadline.anchored && lastInputStart >= lastPresent && lastInputStart <= work.started
        ? lastInputStart : work.started;
    const auto workUs = ready - workStart;
    schedule.work.add(workUs);
    ++schedule.workHistogram[std::min<std::uint64_t>(workUs / schedule.bucketUs, schedule.workHistogram.size() - 1)];
    schedule.limiter.add(sample.limiterWaitUs);
    schedule.vsync.add(sample.vsyncWaitUs);
    schedule.overhead.add(sample.observedUs - ready - sample.limiterWaitUs - sample.vsyncWaitUs);
    schedule.waits += sample.waitCalls;
    schedule.rendered += drewLevel;
    schedule.repeated += repeat;
    schedule.programmed += !repeat;
    schedule.presented += !repeat;
    schedule.simulation.add(work.simulationUs);
    schedule.requested += work.requested;
    schedule.executed += work.executed;
    schedule.clamped += work.catchUpClamped;
    ++schedule.steps[std::min<unsigned>(work.executed, schedule.steps.size() - 1)];

    if (!deadline.anchored) {
        ++schedule.resync;
        lateRun = 0;
        hasNewFrame = false;
    } else {
        const auto interval = PspFrame::forwardDistance(previous, sample.vblank);
        if (interval) ++schedule.intervals[std::min(interval, 5u) - 1];
        const auto missed = deadline.lateness(sample.vblank);
        const auto slack = static_cast<std::int64_t>(deadline.predictedUs) - static_cast<std::int64_t>(ready);
        if (!schedule.onTime && !schedule.missed) schedule.slackMin = slack;
        schedule.slackSum += slack;
        schedule.slackMin = std::min(schedule.slackMin, slack);
        if (missed) {
            ++schedule.missed;
            schedule.lostSlots += missed;
            schedule.late.add(sample.observedUs > deadline.predictedUs ? sample.observedUs - deadline.predictedUs : 0);
            schedule.lateRunMax = std::max(schedule.lateRunMax, ++lateRun);
            ++schedule.slackRanges[4];
            const auto ogg = framePhases[static_cast<unsigned>(Phase::Ogg)];
            schedule.lateOgg += ogg != 0;
            schedule.lateOggUs += ogg;
        } else {
            ++schedule.onTime;
            lateRun = 0;
            const unsigned bin = slack >= 10000 ? 0 : slack >= 5000 ? 1 : slack >= 2000 ? 2 : 3;
            ++schedule.slackRanges[bin];
        }
    }
    if (!repeat) {
        const auto interval = PspFrame::forwardDistance(previousNewFrame, sample.vblank);
        if (hasNewFrame && interval) ++schedule.newIntervals[std::min(interval, 5u) - 1];
        previousNewFrame = sample.vblank;
        hasNewFrame = true;
    }
}

void frameDisplayError(const char* message) {
    ++schedule.errors;
    debug << "PSP frame_scheduler error=" << message << '\n';
}

void present(bool scheduled) {
    const auto ended = now();
    const auto& pool = GoreSplatter::poolStats();
    currentWork.created = pool.created - lastPool.created;
    currentWork.destroyed = pool.destroyed - lastPool.destroyed;
    currentWork.reused = pool.reused - lastPool.reused;
    lastPool = pool;
    const bool active = scheduled && drewLevel && !inDialogue && PspAssets::inGameplay();
    const auto time = [](Phase phase) { return framePhases[static_cast<unsigned>(phase)]; };
    if (detailFrames) --detailFrames;
    if (lastPresent) {
        if (time(Phase::WaterDraw)) {
            constexpr unsigned frameBytes = 512 * 272 * 4;
            ++waterTraffic.frames;
            waterTraffic.uploads += frameCopied / frameBytes;
            waterTraffic.readbacks += frameReadback / frameBytes;
            waterTraffic.uploadedBytes += frameCopied;
            waterTraffic.readbackBytes += frameReadback;
            waterTraffic.transferUs += time(Phase::Transfer);
            waterTraffic.readbackUs += time(Phase::Readback);
            waterTraffic.geLists += frameGeLists;
            waterTraffic.geErrors += frameGeErrors;
        }
        if (active && previousGameplay) {
            const unsigned duration = microseconds(ended - lastPresent);
            if (duration > thresholds[2]) detailFrames = 2;
            ++pacingFrames;
            ++histogram[std::min<unsigned>(duration / histogramStep, histogram.size() - 1)];
            for (unsigned i = 0; i < thresholds.size(); ++i) over[i] += duration > thresholds[i];
            if (duration > thresholds[1]) slowTime += duration;
            if (duration > slowest) {
                slowest = duration;
                worstCamera = cameraX;
                worstPhases = framePhases;
                worstWork = currentWork;
            }
        }
        framePhases = {};
        frameIntervals.add(ended - lastPresent);
        ++frames;
        gameplayFrames += drewLevel;
        if (ended - windowStart >= 2'000'000) report(ended);
    } else {
        windowStart = ended;
        phases = {};
    }
    frameCopied = frameReadback = frameGeLists = frameGeErrors = 0;
    currentWork = {};
    previousGameplay = active;
    lastPresent = ended;
    drewLevel = false;
}

void flush() { report(lastPresent); }

}  // namespace PspPerf

#else
namespace PspScreenPerf {
void begin(Scene) {}
void finish(std::uint64_t, std::uint64_t) {}
void softwareDraw() {}
}
namespace PspPerf {
namespace { std::uint64_t lastPresent = 0; }
DrawTargetWork drawTargetWork;
std::uint64_t now() { return sceKernelGetSystemTimeWide(); }
std::uint64_t record(Phase, std::uint64_t) { return 0; }
void beginSimulation(unsigned) {  }
bool simulationDetail() { return false; }
void entityWork(EntityWork, std::uint64_t, unsigned, unsigned) {  }
void particleDraw(unsigned) {  }
bool followSlowFrame() { return false; }
void simulationSteps(unsigned) {  }
void worldWork(unsigned, unsigned, unsigned, unsigned) {  }
void scaledWorld(unsigned) {  }
void scrollWork(unsigned, unsigned) {  }
void scrollFullCause(ScrollFullCause) {  }
void scrollStagingMove(bool, unsigned) {  }
bool sampleScrollPlanner() { return false; }
void scrollRepair(const PspScrollView::Repair&, unsigned, unsigned, bool, unsigned) {  }
void scrollView(int, int, bool, bool, bool, unsigned, unsigned) {  }
void gameDraw(int, unsigned, unsigned) {  }
void geFrame(unsigned, unsigned, unsigned, unsigned, unsigned) {  }
void geSplit(bool) {  }
void geSegment() {  }
void geCpuOperation() {  }
void geSubmissionError() {  }
void frameCopy(FrameCopyPath, unsigned, unsigned) {  }
void presentationTrace(const PresentationTrace&) {  }
void nativeTransfer(unsigned, FrameCause) {  }
void nativeReadback(unsigned, FrameCause) {  }
FrameCause cpuFrameCause() { return FrameCause::Software; }
void cpuFrameAccess(bool) {  }
void overwriteFrame(bool, bool) {  }
void repeatedFrame(bool) {  }
bool sampleWaterRows() { return false; }
void waterGe(unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, bool) {  }
void waterRows(const WaterRowsWork&) {  }
void geEviction() {  }
std::uint64_t lastPresentation() { return lastPresent; }
void dialogue(bool) {  }
void frameSchedule(const PspFrame::Work&, const PspFrame::Deadline&, const PspFrame::Presentation&, std::uint64_t, std::uint32_t, bool, unsigned) {  }
void frameDisplayError(const char*) {  }
void present(bool) { ++lastPresent; }
void flush() {  }
}
#endif
