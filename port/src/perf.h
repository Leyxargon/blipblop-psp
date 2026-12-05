#pragma once

#include <cstdint>

#include "frame_scheduler.h"

struct WaterRowsWork;

namespace PspScrollView { struct Repair; }

namespace PspPerf {

enum class Phase { Input, Simulation, Scroll, Draw, Weather, WeatherDraw, Selection, Compose, Scale, Color, Transfer, Display, Png, MenuImage, DorkFrame, Tiles, Pcm, Wav, Ogg, Log, WaterDraw, GameplayGe, WaterSceneGe, WaterPost, Readback, AssetColor, DecorUpload, WaterGeometry, WaterPixels, WaterEdges, WaterFlush, WorldFlush, FrameWriteback, FrameInvalidate, FrameDma, FrameCpuCopy, SimEvents, SimEntities, SimCollisions, SimCleanup, ScrollPrepare, ScrollPrefetch, ScrollTarget, ScrollClear, ScrollStamp, ScrollSetup, ScrollCopy, DrawTarget, WaterGeCommands, WaterGeWait, GeSubmit, GeWait, Count };

enum class FrameCause { Initial, Water, Software, Dialogue, Hud, Present, Repeat, Diagnostic, Count };
enum class ScrollFullCause { None, Horizontal, Vertical, NoBase, Readback, Target, GenericWrite, Area, Fragmented, Reset, Transition, Cost, PlannerBudget, Count };
struct DrawTargetWork {
    unsigned bindRequests = 0, targetReads = 0, binds = 0, validations = 0, reuses = 0;
    unsigned invalidations = 0, fastAccess = 0, damage = 0;
};
extern DrawTargetWork drawTargetWork;
void scrollFullCause(ScrollFullCause cause);
void scrollStagingMove(bool reused, unsigned paddingBytes);
bool sampleScrollPlanner();
void scrollRepair(const PspScrollView::Repair& repair, unsigned spans, unsigned rows,
                  bool sampled, unsigned planUs);

enum class EntityWork { Update, Splatters, Gore, Enemies, EnemyShots, Shots, Impacts, Bonus, Other, Count };

std::uint64_t now();
inline std::uint64_t measure() { return PSP_LOGGING ? now() : 0; }
std::uint64_t record(Phase phase, std::uint64_t started);
void beginSimulation(unsigned requested);
bool simulationDetail();
void entityWork(EntityWork kind, std::uint64_t started, unsigned visited, unsigned removed);
void particleDraw(unsigned time);
bool followSlowFrame();
void simulationSteps(unsigned steps);
void worldWork(unsigned animated, unsigned gore, unsigned splatters, unsigned activeEvents);
void scaledWorld(unsigned pixels);
void scrollWork(unsigned columns, unsigned batches);
void scrollView(int x, int y, bool wrap, bool sameNative, bool changedTarget, unsigned pixels, unsigned copies);
void gameDraw(int camera, unsigned enemies, unsigned shots);
void geFrame(unsigned sprites, unsigned uploads, unsigned bytes, unsigned batches, unsigned rotated);
void geSplit(bool atlasPressure);
void geSegment();
void geCpuOperation();
void geSubmissionError();
enum class FrameCopyPath { GeWater, DmaUpload, CpuUpload, DmaReadback, CpuReadback, Count };
void frameCopy(FrameCopyPath path, unsigned count, unsigned bytes);

struct PresentationTrace {
    std::uint64_t ready, queueBefore, queueAfter, firstWake, lastWake, confirmed;
    std::uint32_t vcountBefore, vcountAfter, target, observed, buffer;
    std::int64_t slack;
};
void presentationTrace(const PresentationTrace& trace);

void nativeTransfer(unsigned bytes, FrameCause cause);
void nativeReadback(unsigned bytes, FrameCause cause);
FrameCause cpuFrameCause();
void cpuFrameAccess(bool copied);
void overwriteFrame(bool skippedRead, bool skippedUpload);
void repeatedFrame(bool reusedStaging);
bool sampleWaterRows();
void waterRows(const WaterRowsWork& work);
void waterGe(unsigned bands, unsigned sprites, unsigned blocks, unsigned copiedPixels,
             unsigned shadedPixels, unsigned clearedPixels, bool basePreserved);
void geEviction();
std::uint64_t lastPresentation();
void dialogue(bool active);
void frameSchedule(const PspFrame::Work& work, const PspFrame::Deadline& deadline,
                   const PspFrame::Presentation& sample, std::uint64_t ready,
                   std::uint32_t previous, bool repeat, unsigned refreshMillihz);
void frameDisplayError(const char* message);
void present(bool scheduled);
void flush();

class Scope {
public:
    explicit Scope(Phase phase) : phase_(phase), started_(measure()) {}
    ~Scope() { if constexpr (PSP_LOGGING) record(phase_, started_); }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    Phase phase_;
    std::uint64_t started_;
};

}  // namespace PspPerf
