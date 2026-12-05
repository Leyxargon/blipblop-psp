#pragma once

#include <memory>
#include <span>

#include <SDL2/SDL_keycode.h>

namespace SDL { class Surface; }
struct SDL_Texture;

bool initPsp(const char* executable);
bool closePspDiagnostics(const char* fatal = nullptr);
void pollPspInput();

inline constexpr SDL_Keycode PSP_MENU_CONFIRM = SDLK_z;
inline constexpr SDL_Keycode PSP_MENU_BACK = SDLK_c;

struct PspButtonBinding {
    unsigned int button;
    SDL_Keycode key;
    const char* label;
};
std::span<const PspButtonBinding> pspAssignableButtons();
const char* pspButtonLabel(const PspButtonBinding& binding);
int takePspLevelJump();
void logPspMemory(const char* phase);
[[noreturn]] void pspFatal(const char* message);

std::unique_ptr<SDL::Surface> takeScrollBuffer();
SDL_Texture* pspDecorTexture();
