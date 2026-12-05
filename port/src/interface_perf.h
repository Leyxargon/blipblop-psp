#pragma once

#include <cstdint>

namespace PspScreenPerf {
enum class Scene { MainMenu, HighScores, Options, Selection, Pause, Ending, Credits, Results, FinalResults, PauseOptions, Count };
void begin(Scene scene);
void finish(std::uint64_t ready, std::uint64_t observed);
void softwareDraw();
}
