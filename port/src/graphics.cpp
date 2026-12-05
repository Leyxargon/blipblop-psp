#include "resources.h"

#include "engine/graphics.h"

#include <pspdisplay.h>
#include <pspdmac.h>
#include <pspge.h>
#include <pspkernel.h>
#include <psputility.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <malloc.h>

#include "engine/chrono.h"
#include "engine/errors.h"
#include "core/assets.h"
#include "perf.h"
#include "interface_perf.h"
#include "platform.h"
#include "localization.h"
#include "native_view.h"
#include "level/scroll.h"
#include "water_rows.h"
#include "world_blit.h"
#include "world_profile.h"
#include "scroll_view.h"
#include "packed_pixels.h"
#include "texture_failure.h"
#include "gameplay_ge.h"
#include <psputils.h>

Graphics& graphics = *new Graphics;

namespace {

constexpr int screenWidth = 480;
constexpr int screenHeight = 272;
constexpr int vramPitch = 512;
constexpr int frameBytes = vramPitch * screenHeight * 4;
constexpr int stagingMargin = vramPitch - screenWidth;
static_assert(stagingMargin < 64);


SDL_Surface* lcd = nullptr;
std::uint8_t* stagingBase = nullptr;
int stagingBias = 0;
std::uint64_t supportedStagingBiases = 1;
std::uint8_t* vram = nullptr;
int drawBuffer = 1;
bool useDma = true;
std::unique_ptr<SDL::Surface> scrollBuffer;
SDL_Texture* decorTexture = nullptr;
SDL_Texture* backTarget = nullptr;

// SDL 2.32.10's software backend creates one public SDL_Surface per target.
// Capture it only during our synchronous target construction. The texture
// owns the surface, and the rest of SDL's surface allocations pass through.
struct SurfaceCapture {
    SDL_Surface* surface = nullptr;
    bool called = false;
    void* backing = nullptr;
    int pitch = 0;
};
SurfaceCapture* pendingSurface = nullptr;
PspTexture::Failure* allocationFailure = nullptr;
constexpr bool knownSoftwareBackend = SDL_COMPILEDVERSION == SDL_VERSIONNUM(2, 32, 10);
bool onVram = false;
// Storage and scanout are independent. Only drawBuffer can receive writes.
bool ramCurrent = true;
bool ramChanged = true;
int lastPresentedFrame = -1;
PspPerf::FrameCause stagingCause = PspPerf::FrameCause::Initial;
PspFrame::Scheduler frameScheduler;
unsigned refreshMillihz = 0;
unsigned refreshPeriodUs = 0;

// The RAM surface can still contain the old scroll base plus local changes
// even when the complete, presentable frame exists only in EDRAM.
struct ScrollStaging {
    const SDL::Surface* owner = nullptr;
    int x = 0, y = 0;
    PspScrollView::Damage damage;
    PspPerf::ScrollFullCause invalidatedBy = PspPerf::ScrollFullCause::None;
};
ScrollStaging scrollStaging;

struct DrawTarget {
    SDL_Texture* texture = nullptr;
    bool bound = false;
    bool validated = false;
    Graphics::TargetStatus geometry = Graphics::TargetStatus::Transformed;
};
DrawTarget drawTarget;

SDL_Texture* currentTarget(SDL_Renderer* renderer) {
    if (!drawTarget.bound) {
        drawTarget.texture = SDL_GetRenderTarget(renderer);
        drawTarget.bound = true;
        if constexpr (PSP_LOGGING) ++PspPerf::drawTargetWork.targetReads;
    }
    return drawTarget.texture;
}

Graphics::TargetStatus queryTargetGeometry(SDL_Renderer* renderer) {
    if (SDL_RenderIsClipEnabled(renderer)) return Graphics::TargetStatus::Clipped;
    SDL_Rect viewport{};
    float scaleX, scaleY;
    SDL_RenderGetViewport(renderer, &viewport);
    SDL_RenderGetScale(renderer, &scaleX, &scaleY);
    return !viewport.x && !viewport.y && viewport.w == screenWidth && viewport.h == screenHeight &&
           scaleX == 1.0f && scaleY == 1.0f
        ? Graphics::TargetStatus::Native : Graphics::TargetStatus::Transformed;
}

Graphics::TargetStatus targetGeometry(SDL_Renderer* renderer) {
    if (!drawTarget.validated) {
        const PspPerf::Scope time(PspPerf::Phase::DrawTarget);
        drawTarget.geometry = queryTargetGeometry(renderer);
        drawTarget.validated = true;
        if constexpr (PSP_LOGGING) ++PspPerf::drawTargetWork.validations;
    } else {
        if constexpr (PSP_LOGGING) ++PspPerf::drawTargetWork.reuses;
#ifndef NDEBUG
        if ((PspPerf::drawTargetWork.reuses & 63) == 0) {
            assert(drawTarget.texture == SDL_GetRenderTarget(renderer));
            assert(drawTarget.geometry == queryTargetGeometry(renderer));
        }
#endif
    }
    return drawTarget.geometry;
}

std::uint8_t* drawingFrame() { return vram + frameBytes * drawBuffer; }

template<class MakeTexture>
auto captureSurface(int width, int height, SDL_Surface*& pixels, MakeTexture makeTexture, void* backing = nullptr, int pitch = 0) {
    SurfaceCapture capture{nullptr, false, backing, pitch};
    struct RestoreCapture {
        SurfaceCapture* previous = pendingSurface;
        ~RestoreCapture() { pendingSurface = previous; }
    } restore;
    pendingSurface = knownSoftwareBackend ? &capture : nullptr;
    auto target = makeTexture();
    auto* surface = capture.surface;
    pixels = target && surface && surface->w == width && surface->h == height &&
        surface->format->format == SDL_PIXELFORMAT_ABGR8888 ? surface : nullptr;
    return target;
}

void checkDisplayResult(int result, const char* operation) {
    if (result >= 0) return;
    char message[128];
    std::snprintf(message, sizeof(message), "%s failed (0x%08X)", operation, static_cast<unsigned int>(result));
    throw std::runtime_error(message);
}

void setFrameBuffer(void* frame, PspDisplaySetBufSync sync) {
    checkDisplayResult(sceDisplaySetFrameBuf(frame, vramPitch, PSP_DISPLAY_PIXEL_FORMAT_8888, sync),
                       sync == PSP_DISPLAY_SETBUF_NEXTVSYNC ? "Set PSP framebuffer at VSync" : "Swap PSP framebuffer");
}

struct LcdPresentation {
    PspPerf::PresentationTrace* trace = nullptr;
    std::uint32_t vcount() const { return sceDisplayGetVcount(); }
    std::uint64_t now() const { return PspPerf::now(); }
    void wait() const {
        checkDisplayResult(sceDisplayWaitVblankStart(), "Wait for PSP VSync");
        if (trace) {
            trace->lastWake = now();
            if (!trace->firstWake) trace->firstWake = trace->lastWake;
        }
    }
    void queue(void* frame) const {
        if (trace) {
            trace->vcountBefore = vcount();
            trace->queueBefore = now();
        }
        setFrameBuffer(frame, PSP_DISPLAY_SETBUF_NEXTVSYNC);
        if (trace) {
            trace->queueAfter = now();
            trace->vcountAfter = vcount();
        }
    }
    bool active(void* frame) const {
        void* address = nullptr;
        int pitch = 0, format = 0;
        checkDisplayResult(sceDisplayGetFrameBuf(&address, &pitch, &format, PSP_DISPLAY_SETBUF_IMMEDIATE),
                           "Query active PSP framebuffer");
        constexpr std::uintptr_t physicalAddress = 0x1fffffffu;
        const bool confirmed = (reinterpret_cast<std::uintptr_t>(address) & physicalAddress) ==
                               (reinterpret_cast<std::uintptr_t>(frame) & physicalAddress) &&
                               pitch == vramPitch && format == PSP_DISPLAY_PIXEL_FORMAT_8888;
        if (confirmed && trace) trace->confirmed = now();
        return confirmed;
    }
};

using PspPerf::FrameCause;

void probeStagingBiases() {
    // Exercise both directions at the exact frame length on the offscreen
    // slot. The SDK does not specify which RAM offsets DMAC can transfer.
    const auto started = PspPerf::measure();
    auto* offscreen = drawingFrame();
    for (int bias = 1; bias <= stagingMargin; ++bias) {
        auto* ram = reinterpret_cast<std::uint32_t*>(stagingBase) + bias;
        constexpr unsigned words = frameBytes / sizeof(std::uint32_t);
        const auto matches = [bias, words](const std::uint32_t* pixels) {
            for (unsigned i = 0; i < words; ++i) {
                if (pixels[i] != (0xa532b89fu ^ (i + bias))) return false;
            }
            return true;
        };
        for (unsigned i = 0; i < words; ++i) ram[i] = 0xa532b89fu ^ (i + bias);
        sceKernelDcacheWritebackRange(ram, frameBytes);
        if (sceDmacMemcpy(offscreen, ram, frameBytes) != 0) continue;
        sceKernelDcacheInvalidateRange(offscreen, frameBytes);
        if (!matches(reinterpret_cast<const std::uint32_t*>(offscreen))) continue;

        std::memset(ram, 0, frameBytes);
        sceKernelDcacheWritebackInvalidateRange(ram, frameBytes);
        if (sceDmacMemcpy(ram, offscreen, frameBytes) == 0 && matches(ram))
            supportedStagingBiases |= std::uint64_t(1) << bias;
    }
    std::memset(offscreen, 0, frameBytes);
    sceKernelDcacheWritebackRange(offscreen, frameBytes);
    std::memset(stagingBase, 0, frameBytes + stagingMargin * 4);
    SDL_FillRect(lcd, nullptr, SDL_MapRGBA(lcd->format, 0, 0, 0, 255));
    if constexpr (PSP_LOGGING) {
        char report[112];
        std::snprintf(report, sizeof(report), "PSP scroll DMA offsets mask=%09llx accepted=%u elapsed_us=%llu\n",
                      static_cast<unsigned long long>(supportedStagingBiases),
                      static_cast<unsigned>(std::popcount(supportedStagingBiases)),
                      static_cast<unsigned long long>(PspPerf::measure() - started));
        debug << report;
    }
}

void copyFrame(void* frame, FrameCause cause) {
    const PspPerf::Scope transfer(PspPerf::Phase::Transfer);
    PspPerf::nativeTransfer(frameBytes, cause);
    if (useDma) {
        {
            const PspPerf::Scope time(PspPerf::Phase::FrameWriteback);
            sceKernelDcacheWritebackRange(lcd->pixels, frameBytes);
        }
        int result;
        {
            const PspPerf::Scope time(PspPerf::Phase::FrameDma);
            result = sceDmacMemcpy(frame, lcd->pixels, frameBytes);
        }
        if (result == 0) {
            PspPerf::frameCopy(PspPerf::FrameCopyPath::DmaUpload, 1, frameBytes);
            return;
        }
        useDma = false;
        if constexpr (PSP_LOGGING) {
            char message[88];
            std::snprintf(message, sizeof(message), "PSP framebuffer DMA failed (0x%08X), using CPU copy\n",
                          static_cast<unsigned int>(result));
            debug << message;
        }
    }
    {
        const PspPerf::Scope time(PspPerf::Phase::FrameCpuCopy);
        std::memcpy(frame, lcd->pixels, frameBytes);
    }
    PspPerf::frameCopy(PspPerf::FrameCopyPath::CpuUpload, 1, frameBytes);
    const PspPerf::Scope time(PspPerf::Phase::FrameWriteback);
    sceKernelDcacheWritebackRange(frame, frameBytes);
}

void readFrame(const void* frame, FrameCause cause = FrameCause::Diagnostic) {
    const PspPerf::Scope transfer(PspPerf::Phase::Transfer);
    const PspPerf::Scope readback(PspPerf::Phase::Readback);
    PspPerf::nativeReadback(frameBytes, cause);
    graphics.InvalidateScrollView(PspPerf::ScrollFullCause::Readback);
    void* pixels = lcd->pixels;
    if (useDma) {
        {
            const PspPerf::Scope time(PspPerf::Phase::FrameInvalidate);
            sceKernelDcacheWritebackInvalidateRange(pixels, frameBytes);
        }
        int result;
        {
            const PspPerf::Scope time(PspPerf::Phase::FrameDma);
            result = sceDmacMemcpy(pixels, frame, frameBytes);
        }
        if (result == 0) {
            PspPerf::frameCopy(PspPerf::FrameCopyPath::DmaReadback, 1, frameBytes);
            return;
        }
        useDma = false;
        debug << "PSP framebuffer read DMA failed, using CPU copy\n";
    }
    {
        const PspPerf::Scope time(PspPerf::Phase::FrameInvalidate);
        sceKernelDcacheInvalidateRange(frame, frameBytes);
    }
    const PspPerf::Scope time(PspPerf::Phase::FrameCpuCopy);
    std::memcpy(pixels, frame, frameBytes);
    PspPerf::frameCopy(PspPerf::FrameCopyPath::CpuReadback, 1, frameBytes);
}

std::unique_ptr<SDL::Surface> createScrollBuffer(int height) {
    auto buffer = std::make_unique<SDL::Surface>(ScrollRenderer::WIDTH, height, true);
    // The ring starts opaque black and blends all stamps onto that opaque base.
    if (SDL_SetTextureBlendMode(buffer->Get(), SDL_BLENDMODE_NONE) < 0) throw std::runtime_error(SDL_GetError());
    return buffer;
}

void printFrameHash(const std::uint8_t* frame, bool inVram) {
    static std::uint32_t last = 0;
    const auto count = FrameClock::frames();
    if (count % 60 != 0 || count == last) return;
    last = count;
    if (inVram) {
        readFrame(frame);
        frame = static_cast<const std::uint8_t*>(lcd->pixels);
    }
    std::uint32_t hash = 2166136261u;
    for (int y = 0; y < screenHeight; ++y) {
        const auto* row = frame + y * vramPitch * 4;
        for (int x = 0; x < screenWidth * 4; ++x) hash = (hash ^ row[x]) * 16777619u;
    }
    debug << "frame " << count << " hash " << std::hex << hash << std::dec << '\n';
}

}  // namespace

PspTexture::ObserveAllocation::ObserveAllocation(Failure& failure) : previous_(allocationFailure) {
    allocationFailure = &failure;
}

PspTexture::ObserveAllocation::~ObserveAllocation() {
    allocationFailure = previous_;
}

extern "C" SDL_Surface* SDLCALL __real_SDL_CreateRGBSurface(
    Uint32 flags, int width, int height, int depth, Uint32 red, Uint32 green, Uint32 blue, Uint32 alpha);

extern "C" SDL_Surface* SDLCALL __wrap_SDL_CreateRGBSurface(
    Uint32 flags, int width, int height, int depth, Uint32 red, Uint32 green, Uint32 blue, Uint32 alpha) {
    auto* capture = pendingSurface;
    SDL_Surface* surface;
    if (capture && capture->backing && !capture->called && width == screenWidth && height == screenHeight && depth == 32) {
        pendingSurface = nullptr;
        surface = SDL_CreateRGBSurfaceFrom(capture->backing, width, height, depth, capture->pitch, red, green, blue, alpha);
        pendingSurface = capture;
    } else {
        surface = __real_SDL_CreateRGBSurface(flags, width, height, depth, red, green, blue, alpha);
    }
    if (!surface && allocationFailure && !allocationFailure->surface.front())
        std::snprintf(allocationFailure->surface.data(), allocationFailure->surface.size(), "%s", SDL_GetError());
    if (pendingSurface) {
        pendingSurface->surface = pendingSurface->called ? nullptr : surface;
        pendingSurface->called = true;
    }
    return surface;
}

void Graphics::Init() {
    if (SDL_Init(SDL_INIT_TIMER | SDL_INIT_EVENTS) < 0) throw std::runtime_error(SDL_GetError());
}

bool Graphics::SelectTarget(SDL_Texture* target) {
    auto* renderer = renderer_.get();
    if constexpr (PSP_LOGGING) ++PspPerf::drawTargetWork.bindRequests;
    if (currentTarget(renderer) == target) return false;
    if (SDL_SetRenderTarget(renderer, target) < 0) {
        InvalidateDrawTarget();
        throw std::runtime_error(SDL_GetError());
    }
    drawTarget = {target, true, false, TargetStatus::Transformed};
    if constexpr (PSP_LOGGING) ++PspPerf::drawTargetWork.binds;
    return true;
}

void Graphics::ReleaseTarget(SDL_Texture* target) noexcept {
    if (currentTarget(renderer_.get()) == target) {
        SDL_SetRenderTarget(renderer_.get(), nullptr);
        InvalidateDrawTarget();
    }
}

void Graphics::InvalidateDrawTarget() {
    drawTarget.bound = drawTarget.validated = false;
    if constexpr (PSP_LOGGING) ++PspPerf::drawTargetWork.invalidations;
}

void Graphics::SetDirectSelection(bool enabled) {
    if (direct_selection_ == enabled) return;
    direct_selection_ = enabled;
    InvalidateDrawTarget();
}

void Graphics::MarkTargetsLost() {
    targets_lost_ = true;
    InvalidateDrawTarget();
    frameScheduler.reset();
}

Graphics::TargetStatus Graphics::BackTargetStatus() {
    auto* renderer = renderer_.get();
    auto* expected = DirectSelection() && interfaceAtlas_ ? nullptr : backTarget;
    if (currentTarget(renderer) != expected) return TargetStatus::Transformed;
    return targetGeometry(renderer);
}

bool Graphics::NativeTarget(SDL_Texture* expected) {
    auto* renderer = renderer_.get();
    return currentTarget(renderer) == expected && targetGeometry(renderer) == TargetStatus::Native;
}

void Graphics::SetGfxMode() {

    auto* lcdPixels = memalign(64, frameBytes + stagingMargin * 4);
    if (!lcdPixels) throw std::bad_alloc();
    // The SDL window surface and its gameplay target share the native staging pixels.
    lcd = SDL_CreateRGBSurfaceWithFormatFrom(lcdPixels, screenWidth, screenHeight, 32, vramPitch * 4, SDL_PIXELFORMAT_ABGR8888);
    if (!lcd) {
        free(lcdPixels);
        throw std::runtime_error(SDL_GetError());
    }
    // Initialize the pitch padding as well as the visible pixels.
    stagingBase = static_cast<std::uint8_t*>(lcdPixels);
    stagingBias = 0;
    supportedStagingBiases = 1;
    std::memset(lcdPixels, 0, frameBytes + stagingMargin * 4);
    SDL_FillRect(lcd, nullptr, SDL_MapRGBA(lcd->format, 0, 0, 0, 255));
    renderer_.reset(SDL_ErrWrap(SDL_CreateSoftwareRenderer(lcd)));
    InvalidateDrawTarget();
    if (!SDL_RenderTargetSupported(renderer_.get())) throw std::runtime_error("SDL software render targets unavailable");

    const auto edramBytes = sceGeEdramGetSize();
    if (edramBytes < 2 * frameBytes) throw std::runtime_error("Not enough PSP EDRAM for two framebuffers");
    checkDisplayResult(sceDisplaySetMode(PSP_DISPLAY_MODE_LCD, screenWidth, screenHeight), "Set PSP LCD mode");
    const float refresh = sceDisplayGetFramePerSec();
    refreshMillihz = refresh > 0.0f ? static_cast<unsigned>(refresh * 1000.0f + 0.5f) : 59940;
    refreshPeriodUs = (1'000'000'000 + refreshMillihz / 2) / refreshMillihz;
    frameScheduler.reset();

    vram = reinterpret_cast<std::uint8_t*>(sceGeEdramGetAddr());
    PspGameplayGe::configure(renderer_.get(), vram, edramBytes, frameBytes);
    std::memset(vram, 0, 2 * frameBytes);
    sceKernelDcacheWritebackRange(vram, 2 * frameBytes);

    void* previousFrame = nullptr;
    int previousPitch = 0;
    int previousFormat = 0;
    if (sceDisplayGetFrameBuf(&previousFrame, &previousPitch, &previousFormat, PSP_DISPLAY_SETBUF_NEXTVSYNC) >= 0)
        debug << "PSP inherited framebuffer: address=" << previousFrame << " stride=" << previousPitch
              << " format=" << previousFormat << '\n';

    // The PSP requires format and stride changes to be registered for the next VSync.
    LcdPresentation display;
    PspFrame::Presentation initial;
    if (!PspFrame::present(display, vram, false, {}, initial))
        throw std::runtime_error("Initial PSP framebuffer did not become active");
    drawBuffer = 1;
    if (knownSoftwareBackend) probeStagingBiases();

    debug << "PSP VSync enabled\n";
    debug << "PSP LCD " << screenWidth << 'x' << screenHeight << ", EDRAM=" << edramBytes
          << " bytes, framebuffers=" << 2 * frameBytes << " bytes\n";
    SDL_RendererInfo info{};
    if (SDL_GetRendererInfo(renderer_.get(), &info) == 0)
        debug << "PSP renderer=" << info.name << " composition=480x272 menu=480x272 world=640x363"
              << " stride=" << vramPitch << " present=1:1 output=ABGR8888 presentation=DMAC with CPU fallback\n";
}

std::unique_ptr<SDL::Surface> Graphics::CreateSurface(int width, int height) {
    return std::make_unique<SDL::Surface>(width, height);
}

SDL::Surface& Graphics::SelfBlitScratch(int width, int height) {
    if (self_blit_scratch_) {
        width = std::max(width, self_blit_scratch_->w());
        height = std::max(height, self_blit_scratch_->h());
    }
    if (!self_blit_scratch_ || width > self_blit_scratch_->w() || height > self_blit_scratch_->h()) {
        self_blit_scratch_ = std::make_unique<SDL::Surface>(width, height);
    }
    return *self_blit_scratch_;
}

void Graphics::CreateScreens(int, int height) {
    back_ = captureSurface(screenWidth, screenHeight, back_pixels_, [&] {
        return std::make_unique<SDL::Surface>(screenWidth, screenHeight);
    }, lcd->pixels, lcd->pitch);
    if (!back_pixels_ || back_pixels_->pixels != lcd->pixels || back_pixels_->pitch != lcd->pitch ||
        SDL_MUSTLOCK(back_pixels_)) throw std::runtime_error("Cannot share the native PSP framebuffer with SDL");
    backTarget = back_->Get();
    scrollBuffer = createScrollBuffer(height);
    // Some original decor banks contain a one-pixel margin after the 640th column.
    constexpr int decorWidth = 641;
    decorTexture = SDL_ErrWrap(SDL_CreateTexture(renderer_.get(), SDL_PIXELFORMAT_ABGR8888,
                                               SDL_TEXTUREACCESS_STREAMING, decorWidth, height));
    SDL_SetTextureBlendMode(decorTexture, SDL_BLENDMODE_BLEND);
}

void Graphics::DrawWaterRows(int phase) {
    auto* renderer = renderer_.get();
    if (PspGameplayGe::canWarpWater() && BackTargetStatus() == TargetStatus::Native) {
        {
            const PspPerf::Scope geScene(PspPerf::Phase::WaterSceneGe);
            SubmitGameplayBatch();
            if (!onVram) {
                const PspPerf::Scope flush(PspPerf::Phase::WaterFlush);
                if (SDL_RenderFlush(renderer) < 0) throw std::runtime_error(SDL_GetError());
                copyFrame(drawingFrame(), stagingCause);
                onVram = true;
                ramCurrent = false;
            }
        }
        const PspPerf::Scope post(PspPerf::Phase::WaterPost);
        PspGameplayGe::warpWater(drawBuffer, vramPitch, phase, scrollStaging.owner != nullptr);
    } else {
        if (PspGameplayGe::pending()) {
            const PspPerf::Scope geScene(PspPerf::Phase::WaterSceneGe);
            AccessBack(BackAccess::Modify, FrameCause::Water);
        } else {
            AccessBack(BackAccess::Modify, FrameCause::Water);
        }
        const PspPerf::Scope post(PspPerf::Phase::WaterPost);
        {
            const PspPerf::Scope flush(PspPerf::Phase::WaterFlush);
            SelectTarget(backTarget);
            if (SDL_RenderFlush(renderer) < 0)
                throw std::runtime_error(SDL_GetError());
        }
        drawWaterRows(*back_pixels_, phase);
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
}

bool Graphics::DrawWorldSprite(SDL_Texture* texture, const SDL_Surface* image, SDL_Rect source, SDL_Rect dest,
                              bool trusted, bool binaryAlpha) {
    if (PspView::layer() != PspView::Layer::World ||
        !image || SDL_MUSTLOCK(image) || image->format->format != SDL_PIXELFORMAT_ABGR8888 ||
        source.x < 0 || source.y < 0 || source.w <= 0 || source.h <= 0 ||
        source.w > 65535 || source.h > 65535 || dest.w <= 0 || dest.h <= 0 || dest.w > 65535 || dest.h > 65535 ||
        source.w > image->w - source.x || source.h > image->h - source.y) return false;

    if (BackTargetStatus() != TargetStatus::Native) return false;

    SDL_Rect visible{};
    if (dest.x < screenWidth && dest.y < screenHeight) {
        visible.x = std::max(0, dest.x);
        visible.y = std::max(0, dest.y);
        visible.w = std::min(screenWidth, dest.x + dest.w) - visible.x;
        visible.h = std::min(screenHeight, dest.y + dest.h) - visible.y;
    }
    if (visible.w <= 0 || visible.h <= 0) {
        PspWorldProfile::culled();
        return true;
    }

    if (!trusted) {
        SDL_BlendMode blend;
        SDL_ScaleMode scale;
        Uint8 r, g, b, alpha;
        if (SDL_GetTextureBlendMode(texture, &blend) < 0 || blend != SDL_BLENDMODE_BLEND ||
            SDL_GetTextureScaleMode(texture, &scale) < 0 || scale != SDL_ScaleModeNearest ||
            SDL_GetTextureColorMod(texture, &r, &g, &b) < 0 || r != 255 || g != 255 || b != 255 ||
            SDL_GetTextureAlphaMod(texture, &alpha) < 0 || alpha != 255) return false;
    }

    AccessBackPixels(BackAccess::Modify, FrameCause::Software);
    if (scrollStaging.owner) {
        scrollStaging.damage.mark(visible);
        if constexpr (PSP_LOGGING) ++PspPerf::drawTargetWork.damage;
    }
    // SDL_CreateSoftwareRenderer runs its draw queue immediately. AccessBack
    // already finishes pending GE work before the direct write into staging.
    PspWorldProfile::software(source, dest, screenWidth, screenHeight, nullptr, true);
    if (source.w == dest.w && source.h == dest.h) {
        PspWorldProfile::nativeBlit();
        if (trusted && binaryAlpha)
            PspWorldBlit::paint<true, true, true>(*image, *back_pixels_, source, dest, visible);
        else
            PspWorldBlit::paint<true, true>(*image, *back_pixels_, source, dest, visible);
        return true;
    }
    PspWorldProfile::fused(static_cast<unsigned>(dest.w) * dest.h - visible.w * visible.h);
    PspPerf::scaledWorld(static_cast<unsigned>(visible.w * visible.h));
    if (visible.w != dest.w || visible.h != dest.h)
        PspWorldBlit::paint<true>(*image, *back_pixels_, source, dest, visible);
    else
        PspWorldBlit::paint<false>(*image, *back_pixels_, source, dest, visible);
    return true;
}

SDL_Texture* Graphics::CreateReadableSpriteTexture(int width, int height, SDL_Surface*& pixels) {
    return captureSurface(width, height, pixels, [&] {
        return SDL_CreateTexture(renderer_.get(), SDL_PIXELFORMAT_ABGR8888,
                                 SDL_TEXTUREACCESS_STREAMING, width, height);
    });
}

SDL_Texture* Graphics::CreateReadableSpriteTexture(SDL_Surface* image, SDL_Surface*& pixels) {
    return captureSurface(image->w, image->h, pixels, [&] {
        return SDL_CreateTextureFromSurface(renderer_.get(), image);
    });
}

void Graphics::StartGameplayFrame() {
    // The scrolling pass restores a complete base before other draws.
    // Changing the presentable-frame owner does not write to the staging pixels.
    onVram = false;
    ramCurrent = ramChanged = true;
    stagingCause = FrameCause::Initial;
    PspGameplayGe::endFrame(false);
}

void Graphics::StartInterfaceFrame() {
    // The following opaque blits cover the LCD before any blending.
    StartGameplayFrame();
}

void Graphics::CapturePauseBackdrop() {
    if (SDL_RenderFlush(renderer_.get()) < 0) throw std::runtime_error(SDL_GetError());
    AccessBack(BackAccess::Read, FrameCause::Present);
    // Borrow storage from the streaming texture while the game is suspended.
    // Keep a clean frame and one with the invariant Options artwork.
    SDL::invalidateSharedTexture();
    int height = 0, pitch = 0;
    void* pixels = nullptr;
    if (SDL_QueryTexture(decorTexture, nullptr, nullptr, nullptr, &height) < 0 ||
        SDL_LockTexture(decorTexture, nullptr, &pixels, &pitch) < 0)
        throw std::runtime_error(SDL_GetError());
    if (pitch * height < 2 * frameBytes) {
        SDL_UnlockTexture(decorTexture);
        throw std::runtime_error("PSP pause backing store is too small");
    }
    pauseBackdrop_ = static_cast<std::uint8_t*>(pixels);
    pauseOptionsBackdrop_ = false;
    std::memcpy(pauseBackdrop_, lcd->pixels, frameBytes);
}

void Graphics::DrawPauseBackdrop(bool optionsPanel) {
    StartInterfaceFrame();
    SelectTarget(backTarget);
    PspScreenPerf::softwareDraw();
    const int offset = optionsPanel && pauseOptionsBackdrop_ ? frameBytes : 0;
    std::memcpy(lcd->pixels, pauseBackdrop_ + offset, frameBytes);
}

void Graphics::CapturePauseOptionsBackdrop() {
    if (SDL_RenderFlush(renderer_.get()) < 0) throw std::runtime_error(SDL_GetError());
    std::memcpy(pauseBackdrop_ + frameBytes, lcd->pixels, frameBytes);
    pauseOptionsBackdrop_ = true;
}

void Graphics::ReleasePauseBackdrop() {
    SDL_UnlockTexture(decorTexture);
    pauseBackdrop_ = nullptr;
    pauseOptionsBackdrop_ = false;
}

void Graphics::BeginInterfaceGe() {
    if (!interfaceAtlas_) {
        PspGameplayGe::invalidateAtlas();
        interfaceAtlas_ = true;
    }
    PspGameplayGe::begin();
}

void Graphics::BeginGameplayGe() {
    if (interfaceAtlas_) {
        PspGameplayGe::invalidateAtlas();
        interfaceAtlas_ = false;
    }
    if (currentTarget(renderer_.get()) != backTarget || DirectSelection())
        throw std::runtime_error("Invalid gameplay render target");
    PspGameplayGe::begin();
}

void Graphics::SubmitGameplayBatch() {
    if (!PspGameplayGe::pending()) return;
    {
        const PspPerf::Scope flush(PspPerf::Phase::WorldFlush);
        if (SDL_RenderFlush(renderer_.get()) < 0) throw std::runtime_error(SDL_GetError());
    }
    if (!onVram) copyFrame(drawingFrame(), stagingCause);
    onVram = true;
    ramCurrent = false;
    PspGameplayGe::submit(drawBuffer, vramPitch);
}

void Graphics::InvalidateScrollView(PspPerf::ScrollFullCause cause) {
    if (scrollStaging.owner || cause == PspPerf::ScrollFullCause::Readback ||
        cause == PspPerf::ScrollFullCause::Reset ||
        (cause == PspPerf::ScrollFullCause::Transition &&
         scrollStaging.invalidatedBy != PspPerf::ScrollFullCause::Reset))
        scrollStaging.invalidatedBy = cause;
    scrollStaging.owner = nullptr;
}

void Graphics::DamageScrollCache(SDL::Surface* cache, SDL_Rect region) {
    if (scrollStaging.owner != cache) return;
    region.x -= scrollStaging.x;
    region.y -= scrollStaging.y;
    scrollStaging.damage.mark(region);
    region.x += cache->w();
    scrollStaging.damage.mark(region);
}

void Graphics::DrawScrollView(SDL::Surface* cache, int x, int y, int logicalX, int logicalY) {
    const bool sameView = scrollStaging.owner == cache && scrollStaging.x == x && scrollStaging.y == y;
    auto* target = DirectSelection() ? nullptr : backTarget;
    bool changedTarget = false;
    if (currentTarget(renderer_.get()) != target) {
        const PspPerf::Scope time(PspPerf::Phase::ScrollTarget);
        changedTarget = SelectTarget(target);
    }
    const auto setupStarted = PspPerf::measure();
    using Cause = PspPerf::ScrollFullCause;
    const bool nativeTarget = knownSoftwareBackend && BackTargetStatus() == TargetStatus::Native;
    auto reason = Cause::None;
    if (!nativeTarget) reason = Cause::Target;
    else if (!scrollStaging.owner) reason = scrollStaging.invalidatedBy == Cause::None
        ? Cause::NoBase : scrollStaging.invalidatedBy;
    else if (scrollStaging.owner != cache) reason = Cause::Transition;
    else if (scrollStaging.x != x) reason = Cause::Horizontal;
    else if (scrollStaging.y != y) reason = Cause::Vertical;
    bool biasedView = false;
    if (nativeTarget && !sameView && supportedStagingBiases != 1 &&
        ramCurrent && ramChanged && !onVram && !PspGameplayGe::pending()) {
        const int ring = cache->w();
        int dx = x - scrollStaging.x;
        if (dx > ring / 2) dx -= ring;
        if (dx < -ring / 2) dx += ring;
        const int shifted = stagingBias + dx;
        const bool linked = scrollStaging.owner == cache && scrollStaging.y == y && dx;
        biasedView = useDma && linked && shifted >= 0 && shifted <= stagingMargin &&
                     (supportedStagingBiases & (std::uint64_t(1) << shifted));
        const int bias = biasedView ? shifted : linked && dx < 0 && useDma
            ? static_cast<int>(std::bit_width(supportedStagingBiases)) - 1 : 0;
        if (bias != stagingBias) {
            if (SDL_RenderFlush(renderer_.get()) < 0) throw std::runtime_error(SDL_GetError());
            stagingBias = bias;
            lcd->pixels = back_pixels_->pixels = stagingBase + bias * 4;
            // Padding from the old viewport stays zero. Clear only pixels of
            // the old view that become padding, including the next row prefix.
            const int clearX = biasedView && dx > 0 ? vramPitch - dx : screenWidth;
            const int clearW = biasedView ? (dx < 0 ? -dx : dx) : stagingMargin;
            auto* padding = static_cast<std::uint8_t*>(lcd->pixels) + clearX * 4;
            for (int row = 0; row < screenHeight; ++row)
                std::memset(padding + row * lcd->pitch, 0, clearW * 4);
            PspPerf::scrollStagingMove(biasedView, clearW * screenHeight * 4);
        }
        if (biasedView) {
            scrollStaging.damage = scrollStaging.damage.biased(dx);
            reason = Cause::None;
        }
    }
    const bool eligible = nativeTarget && (sameView || biasedView);
    const bool sample = eligible && PspPerf::sampleScrollPlanner();
    const auto planStarted = sample ? PspPerf::measure() : 0;
    const auto repair = eligible ? scrollStaging.damage.plan(cache->w(), x) : PspScrollView::Damage::full();
    const auto planUs = sample ? static_cast<unsigned>(PspPerf::measure() - planStarted) : 0;
    if (reason == Cause::None && repair.pixels == screenWidth * screenHeight) {
        using PspScrollView::PlanKind;
        reason = repair.kind == PlanKind::FullArea ? Cause::Area :
            repair.kind == PlanKind::FullBudget ? Cause::PlannerBudget : Cause::Cost;
    }
    if (reason != Cause::None) PspPerf::scrollFullCause(reason);
    PspPerf::record(PspPerf::Phase::ScrollSetup, setupStarted);
    unsigned copies = 0, copyRows = 0;
    if (repair.count) {
        const PspPerf::Scope time(PspPerf::Phase::ScrollCopy);
        for (unsigned i = 0; i < repair.count; ++i) {
            PspScrollView::spans(cache->w(), x, y, repair.rectangles[i], [&](int dx, int dy, SDL_Rect source) {
                back_->BltPixels(dx, dy, cache, source);
                ++copies;
                copyRows += source.h;
            });
        }
    }
    if (eligible) PspPerf::scrollRepair(repair, copies, copyRows, sample, planUs);
    scrollStaging = {nativeTarget ? cache : nullptr, x, y, {}};
    PspPerf::scrollView(logicalX, logicalY, x + screenWidth > cache->w(),
                        sameView, changedTarget, repair.pixels, copies);
}

void Graphics::AccessBack(BackAccess access, FrameCause cause, const SDL_Rect* nativeDamage) {
    if (access != BackAccess::Read && scrollStaging.owner) {
        if (nativeDamage && BackTargetStatus() == TargetStatus::Native) {
            scrollStaging.damage.mark(*nativeDamage);
            if constexpr (PSP_LOGGING) ++PspPerf::drawTargetWork.damage;
        } else {
            InvalidateScrollView(PspPerf::ScrollFullCause::GenericWrite);
        }
    }
    AccessBackPixels(access, cause);
}

void Graphics::AccessBackPixels(BackAccess access, FrameCause cause) {
    if (access != BackAccess::Read) PspScreenPerf::softwareDraw();
    if (access != BackAccess::Overwrite && ramCurrent && ramChanged && !onVram && !PspGameplayGe::pending()) {
        PspPerf::cpuFrameAccess(false);
        if constexpr (PSP_LOGGING) ++PspPerf::drawTargetWork.fastAccess;
        return;
    }
    if (access == BackAccess::Overwrite) {
        auto* target = DirectSelection() ? nullptr : backTarget;
        if (NativeTarget(target)) {
            const bool pending = PspGameplayGe::pending();
            PspPerf::overwriteFrame(!ramCurrent || pending, pending && !onVram);
            PspGameplayGe::discardPending();
            onVram = false;
            ramCurrent = ramChanged = true;
            stagingCause = FrameCause::Initial;
            return;
        }
    }

    SubmitGameplayBatch();
    PspPerf::cpuFrameAccess(!ramCurrent);
    if (!ramCurrent) {
        stagingCause = cause == FrameCause::Software ? PspPerf::cpuFrameCause() : cause;
        if (!onVram && stagingCause == FrameCause::Software) stagingCause = FrameCause::Repeat;
        readFrame(onVram ? drawingFrame() : vram + frameBytes * lastPresentedFrame, stagingCause);
        ramCurrent = true;
    }
    if (access != BackAccess::Read) {
        onVram = false;
        ramChanged = true;
    }
}

std::unique_ptr<SDL::Surface> takeScrollBuffer() {
    if (scrollBuffer) return std::move(scrollBuffer);
    return createScrollBuffer(480);
}

SDL_Texture* pspDecorTexture() { return decorTexture; }

bool Graphics::ShowControlsGuide() {
    const auto unavailable = [](const char* operation, const char* error) {
        debug << "PSP controls guide unavailable: " << operation << ": " << error << '\n';
        return false;
    };
    const bool italian = PspLocale::language() == LANG_IT;
    const char* path = italian ? "assets/psp-cache/menu/controls_guide_it.bbf"
                               : "assets/psp-cache/menu/controls_guide.bbf";
    const std::string_view identity = italian ? "assets/gfx/it/inter.gfx/controls_guide.png:0:0:480:272:"
                                              : "assets/gfx/inter.gfx/controls_guide.png:0:0:480:272:";
    std::unique_ptr<std::FILE, decltype(&std::fclose)> file(pspOpenResource(path), std::fclose);
    if (!file) return unavailable("open BBM4", path);
    char magic[4];
    std::uint32_t header[3];
    if (std::fread(magic, 1, sizeof(magic), file.get()) != sizeof(magic) ||
        std::memcmp(magic, "BBM4", sizeof(magic)) != 0 ||
        std::fread(header, sizeof(header), 1, file.get()) != 1 ||
        header[0] != crc32(0, reinterpret_cast<const Bytef*>(identity.data()), identity.size()) ||
        !header[1] || header[1] > compressBound(screenWidth * screenHeight * 4) || header[2] != 1)
        return unavailable("read BBM4 header", path);
    SelectTarget(backTarget);
    if (BackTargetStatus() != TargetStatus::Native)
        return unavailable("select native target", "incompatible renderer geometry");
    if (SDL_RenderFlush(renderer_.get()) < 0) return unavailable("flush", SDL_GetError());
    AccessBack(BackAccess::Overwrite, FrameCause::Present);
    if (!PspTexture::unpackFileRows(file.get(), header[1], back_pixels_->pixels, back_pixels_->pitch,
                                    screenWidth * 4, screenHeight))
        return unavailable(std::ferror(file.get()) ? "read BBM4" : "decode BBM4", path);
    return true;
}

bool Graphics::TakeTargetsLost() {
    const bool lost = targets_lost_;
    targets_lost_ = false;
    if (lost) {
        InvalidateScrollView(PspPerf::ScrollFullCause::Reset);
        PspGameplayGe::invalidateAtlas();
    }
    return lost;
}

int Graphics::DrawUtilityFrame(int (*update)(int)) {
    back()->FillRect(nullptr, 0xff000000);
    if (SDL_RenderFlush(renderer_.get()) < 0) throw std::runtime_error(SDL_GetError());
    SubmitGameplayBatch();
    copyFrame(drawingFrame(), FrameCause::Present);
    PspGameplayGe::prepareOskTarget(drawBuffer, vramPitch);
    const int result = update(1);
    checkDisplayResult(sceGeDrawSync(0), "Wait for PSP utility draw");
    onVram = true;
    ramCurrent = false;
    Flip();
    return result;
}

void Graphics::EndUtility() {
    checkDisplayResult(sceGeDrawSync(0), "Wait for PSP utility shutdown");
    InvalidateDrawTarget();
    InvalidateScrollView();
    frameScheduler.reset();
}

void Graphics::DrawProfileNotice(std::string_view text, bool centered, int centerY) {
    const auto previous = PspView::layer();
    PspView::select(PspView::Layer::NativeUi);
    auto& font = assets().fonts.small_rpg;
    const int height = font.height(text);
    const int width = font.width(text);
    const int x = centered ? (screenWidth - width) / 2 : screenWidth - 8 - width;
    const int y = centered ? centerY - height / 2 : screenHeight - 8 - height;
    Rect shade{x - 2, y - 2, x + width + 2, y + height + 2};
    back()->Darken(&shade);
    PspGameplayGe::begin();
    font.print(back(), x, y, text);
    PspView::select(previous);
}

bool Graphics::ShowSaveNotice(std::string_view text) {
    if (lastPresentedFrame < 0) return false;
    // Keep the clean frame in its current EDRAM buffer. Reuse the normal
    // staging surface and draw the notice to the other buffer.
    SubmitGameplayBatch();
    if (SDL_RenderFlush(renderer_.get()) < 0) throw std::runtime_error(SDL_GetError());
    readFrame(vram + frameBytes * lastPresentedFrame, FrameCause::Present);
    onVram = false;
    ramCurrent = ramChanged = true;
    stagingCause = FrameCause::Present;
    DrawProfileNotice(text, false);
    Flip(); // Wait until the notice is the active scanout before starting Savedata.
    debug << "PSP profile notice presented: " << text << '\n';
    return true;
}

void Graphics::RestoreSaveNotice() {
    // No frame was submitted during AUTO mode, so drawingFrame() still
    // holds the clean frame. Present it without a copy.
    onVram = true;
    ramCurrent = false;
    Flip();
}

void Graphics::Flip() {
    Present(nullptr);
}

void Graphics::FlipGameplay(const PspFrame::Work& work) {
    Present(&work);
}

void Graphics::Present(const PspFrame::Work* work) {
    SDL_Renderer* renderer = renderer_.get();
    {
        const PspPerf::Scope compose(PspPerf::Phase::Compose);
        if (SDL_RenderFlush(renderer) < 0) throw std::runtime_error(SDL_GetError());
    }
    SubmitGameplayBatch();
    const bool repeat = !onVram && !ramChanged && lastPresentedFrame >= 0;
    auto* frame = repeat ? vram + frameBytes * lastPresentedFrame : drawingFrame();
    if (repeat) PspPerf::repeatedFrame(ramCurrent);
    else if (!onVram) copyFrame(frame, stagingCause == FrameCause::Initial ? FrameCause::Present : stagingCause);
    if (frame_hash_)
        printFrameHash(!ramCurrent ? frame : static_cast<const std::uint8_t*>(lcd->pixels), !ramCurrent);
    SelectTarget(nullptr);
    PspGameplayGe::endFrame(true);
    LcdPresentation display;
    const auto ready = PspPerf::measure();
    if (!work) frameScheduler.reset();
    const auto deadline = work ? frameScheduler.deadline(display.vcount(), work->started, refreshPeriodUs)
                               : PspFrame::Deadline{};
    PspFrame::Presentation sample;
    PspPerf::PresentationTrace trace{};
    static unsigned traceOrdinal = 0;
    if (PSP_LOGGING && deadline.anchored && !repeat && (++traceOrdinal % 32 == 0)) {
        trace.ready = ready;
        trace.target = deadline.target;
        trace.buffer = drawBuffer;
        trace.slack = static_cast<std::int64_t>(deadline.predictedUs) - static_cast<std::int64_t>(ready);
        display.trace = &trace;
    }
    {
        const PspPerf::Scope timing(PspPerf::Phase::Display);
        try {
            if (!PspFrame::present(display, frame, repeat, deadline, sample))
                throw std::runtime_error("Queued PSP framebuffer did not become active");
        } catch (const std::runtime_error& error) {
            PspPerf::frameDisplayError(error.what());
            throw;
        }
    }
    if (display.trace) {
        trace.observed = sample.vblank;
        PspPerf::presentationTrace(trace);
    }
    if (!repeat) {
        lastPresentedFrame = drawBuffer;
        drawBuffer ^= 1;
    }
    onVram = false;
    ramChanged = false;
    stagingCause = FrameCause::Initial;
    if (work) {
        PspPerf::frameSchedule(*work, deadline, sample, ready, frameScheduler.last(), repeat, refreshMillihz);
        // A repeated frame observed well after its VBlank has no new latch timestamp.
        const auto observed = repeat && deadline.anchored && !sample.waitCalls
            ? deadline.predictedUs + deadline.lateness(sample.vblank) * std::uint64_t(refreshPeriodUs)
            : sample.observedUs;
        frameScheduler.observe(sample.vblank, observed);
    }
    PspScreenPerf::finish(ready, sample.observedUs);
    PspPerf::present(work != nullptr);
}
