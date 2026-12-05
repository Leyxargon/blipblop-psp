#include "platform.h"
#include "resources.h"
#include "core/debug.h"
#include "localization.h"

#include "core/app.h"
#include "engine/music_bank.h"

#include "gameplay_ge.h"
#include "asset_io.h"
#include "decor_tiles.h"
#include "psp_directions.h"

#include <SDL2/SDL.h>
#include <pspctrl.h>
#include <pspdebug.h>
#include <pspkernel.h>
#include <psppower.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <malloc.h>
#include <string>
#include <utility>

PSP_MODULE_INFO("Blip & Blop", PSP_MODULE_USER, PSP_VERSION_MAJOR, PSP_VERSION_MINOR);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);
PSP_MAIN_THREAD_STACK_SIZE_KB(256);
PSP_HEAP_SIZE_KB(-1024);

namespace {

bool analogAvailable = false;
std::atomic<bool> exitRequested{false};
#if PSP_LOGGING
const char* logPath = "blipblop.log";
std::streambuf* consoleOut = nullptr;
std::streambuf* consoleError = nullptr;

bool openDiagnosticLog() {
    if (!PspAssets::start(logPath)) {
        logPath = "ms0:/PSP/BLIPBLOP.LOG";
        if (!PspAssets::start(logPath)) return false;
    }
    consoleOut = std::cout.rdbuf(PspAssets::logBuffer());
    consoleError = std::cerr.rdbuf(PspAssets::logBuffer());
    std::cerr << std::nounitbuf;
    std::cout << "PSP log " << logPath << '\n';
    return true;
}

#endif

unsigned int mergeAnalogDirections(const SceCtrlData& pad, unsigned int buttons) {
    static PspDirections directions;
    return directions.merge(buttons, pad.Lx - 128, pad.Ly - 128, analogAvailable && settings().psp_analog);
}

#if PSP_LEVEL_JUMPS
int pendingLevelJump = 0;

unsigned int extractLevelJump(unsigned int buttons) {
    static int heldDirection = 0;
    constexpr unsigned int shoulders = PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER;
    const bool select = buttons & PSP_CTRL_SELECT;
    const unsigned int held = buttons & shoulders;
    const int direction = select ? ((held == PSP_CTRL_RTRIGGER) - (held == PSP_CTRL_LTRIGGER)) : 0;
    if (direction != 0 && direction != heldDirection) pendingLevelJump = direction;
    heldDirection = direction;
    return select ? buttons & ~shoulders : buttons;
}
#endif

int exitCallback(int, int, void*) {
    exitRequested.store(true, std::memory_order_release);
    return 0;
}

int callbackThread(SceSize, void*) {
    const SceUID callback = sceKernelCreateCallback("Exit", exitCallback, nullptr);
    if (callback >= 0) {
        sceKernelRegisterExitCallback(callback);
        sceKernelSleepThreadCB();
    }
    return 0;
}

constexpr PspButtonBinding bindings[] = {
    {PSP_CTRL_UP, SDLK_UP, "D-PAD UP"}, {PSP_CTRL_DOWN, SDLK_DOWN, "D-PAD DOWN"},
    {PSP_CTRL_LEFT, SDLK_LEFT, "D-PAD LEFT"}, {PSP_CTRL_RIGHT, SDLK_RIGHT, "D-PAD RIGHT"},
    {PSP_CTRL_CROSS, PSP_MENU_CONFIRM, "X"}, {PSP_CTRL_SQUARE, SDLK_x, "SQUARE"},
    {PSP_CTRL_CIRCLE, PSP_MENU_BACK, "CIRCLE"}, {PSP_CTRL_TRIANGLE, SDLK_RETURN, "TRIANGLE"},
    {PSP_CTRL_LTRIGGER, SDLK_LSHIFT, "L"}, {PSP_CTRL_RTRIGGER, SDLK_v, "R"},
    {PSP_CTRL_START, SDLK_ESCAPE, "START"},
};

}  // namespace

std::span<const PspButtonBinding> pspAssignableButtons() {
    // START is reserved for pausing and sits at the end of the physical map.
    return std::span{bindings}.first(std::size(bindings) - 1);
}

const char* pspButtonLabel(const PspButtonBinding& binding) {
    using PspLocale::Key;
    using PspLocale::text;
    switch (binding.button) {
        case PSP_CTRL_UP: return text(Key::controls_dpad_up);
        case PSP_CTRL_DOWN: return text(Key::controls_dpad_down);
        case PSP_CTRL_LEFT: return text(Key::controls_dpad_left);
        case PSP_CTRL_RIGHT: return text(Key::controls_dpad_right);
        case PSP_CTRL_SQUARE: return text(Key::controls_square);
        case PSP_CTRL_CIRCLE: return text(Key::controls_circle);
        case PSP_CTRL_TRIANGLE: return text(Key::controls_triangle);
        default: return binding.label;
    }
}

bool initPsp(const char* executable) {
    const SceUID thread = sceKernelCreateThread("Exit handler", callbackThread, 0x11, 4096, 0, nullptr);
    if (thread >= 0) sceKernelStartThread(thread, 0, nullptr);

    const std::string path = executable ? executable : "";
    if (PSP_STANDALONE && !PspResources::mount(executable)) return false;
    const auto slash = path.find_last_of('/');
    if (slash != std::string::npos && chdir(path.substr(0, slash + 1).c_str()) < 0) {
        // PSPSDK may already have set the directory before main, depending on the loader.
        if (!PSP_STANDALONE && !PspResources::exists("assets/uk.dat.json")) return false;
    }

#if !PSP_STANDALONE
    mkdir("config", 0777);
#endif
#if PSP_LOGGING
    if (!openDiagnosticLog()) pspFatal("Cannot initialize the PSP asset worker.");
#else
    if (!PspAssets::start(nullptr)) pspFatal("Cannot initialize the PSP asset worker.");
#endif

    std::set_terminate([] {
        const char* message = "Unexpected game error";
        if (auto error = std::current_exception()) {
            try {
                std::rethrow_exception(error);
            } catch (const std::exception& e) {
                pspFatal(e.what());
            } catch (...) {
            }
        }
        pspFatal(message);
    });

#if PSP_LOGGING
    std::cout << PSP_PRODUCT_TITLE " — PSP " PSP_PORT_VERSION << '\n';
#if PSP_LEVEL_JUMPS
    std::cout << "PSP level debug shortcuts enabled\n";
#endif
#if PSP_DEV_TOOLS
    std::cout << "PSP gameplay GE enabled (SELECT+SQUARE selects software diagnostics)\n";
#else
    std::cout << "PSP gameplay GE enabled\n";
#endif
    const int clocks = scePowerSetClockFrequency(333, 333, 166);
    std::cout << "PSP clock request 333/166 result=" << clocks << " cpu_mhz=" << scePowerGetCpuClockFrequencyInt()
              << " bus_mhz=" << scePowerGetBusClockFrequencyInt() << '\n';
#else
    scePowerSetClockFrequency(333, 333, 166);
#endif
    sceCtrlSetSamplingCycle(0);
    const int samplingMode = sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    analogAvailable = samplingMode >= 0;
    if (!analogAvailable) debug << "PSP analog controller sampling unavailable: " << samplingMode << '\n';
    if constexpr (!PSP_LOGGING) SDL_LogSetAllPriority(SDL_NUM_LOG_PRIORITIES);
    SDL_SetMainReady();
    PspDecor::reserve();
    logPspMemory("startup");
    return PspResources::exists("assets/uk.dat.json");
}

[[noreturn]] void pspFatal(const char* message) {
    debug << "PSP fatal: " << message << '\n';
    logPspMemory("fatal");
    PspAssets::checkpoint("fatal", message);
    [[maybe_unused]] const bool written = closePspDiagnostics(message);
    pspDebugScreenInit();
    pspDebugScreenPrintf("%s\n\n", message);
#if PSP_LOGGING
    if (written) pspDebugScreenPrintf("Log: %s\n", logPath);
    else pspDebugScreenPrintf("Could not write the diagnostic log.\n");
#endif
    pspDebugScreenPrintf("Press START to exit.\n");
    bool released = false;
    for (;;) {
        if (exitRequested.load(std::memory_order_acquire)) sceKernelExitGame();
        sceKernelDelayThread(16000);
        SceCtrlData pad{};
        if (sceCtrlPeekBufferPositive(&pad, 1) <= 0) continue;
        if (!(pad.Buttons & PSP_CTRL_START)) released = true;
        else if (released) sceKernelExitGame();
    }
}

bool closePspDiagnostics(const char* fatal) {
#if PSP_LOGGING
    if (!consoleOut) return false;
    std::cout.rdbuf(consoleOut);
    std::cerr.rdbuf(consoleError);
    consoleOut = consoleError = nullptr;
#endif
    return PspAssets::shutdown(fatal);
}

void pollPspInput() {
    servicePspMusic();
    static bool sentQuit = false;
    if (!sentQuit && exitRequested.load(std::memory_order_acquire)) {
        SDL_Event event{};
        event.type = SDL_QUIT;
        sentQuit = SDL_PushEvent(&event) == 1;
    }
    static unsigned int previous = 0;
    SceCtrlData pad{};
    if (sceCtrlPeekBufferPositive(&pad, 1) <= 0) return;

#if PSP_DEV_TOOLS
    constexpr auto probeChord = PSP_CTRL_SELECT | PSP_CTRL_SQUARE;
    static bool probeHeld = false;
    const bool probePressed = (pad.Buttons & probeChord) == probeChord;
    if (probePressed && !probeHeld) {
        PspGameplayGe::toggle();
    }
    if (probePressed) pad.Buttons &= ~PSP_CTRL_SQUARE;
    probeHeld = probePressed;
#endif

#if PSP_LEVEL_JUMPS
    const unsigned int buttons = mergeAnalogDirections(pad, extractLevelJump(pad.Buttons));
#else
    const unsigned int buttons = mergeAnalogDirections(pad, pad.Buttons);
#endif
    for (const auto& binding : bindings) {
        if (!((previous ^ buttons) & binding.button)) continue;
        SDL_Event event{};
        event.type = (buttons & binding.button) ? SDL_KEYDOWN : SDL_KEYUP;
        event.key.state = event.type == SDL_KEYDOWN ? SDL_PRESSED : SDL_RELEASED;
        event.key.keysym.sym = binding.key;
        event.key.keysym.scancode = SDL_GetScancodeFromKey(binding.key);
        if (SDL_PushEvent(&event) == 1) previous ^= binding.button;
    }
}

int takePspLevelJump() {
#if PSP_LEVEL_JUMPS
    return std::exchange(pendingLevelJump, 0);
#else
    return 0;
#endif
}

void logPspMemory(const char* phase) {
    if constexpr (!PSP_LOGGING) return;
    const auto heap = mallinfo();
    std::cout << "PSP memory [" << phase << "] malloc arena=" << heap.arena
              << " live=" << heap.uordblks << " free-in-arena=" << heap.fordblks
              << " kernel-free=" << sceKernelTotalFreeMemSize() << '\n';
}
