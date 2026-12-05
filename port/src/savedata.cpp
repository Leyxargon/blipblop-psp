#include "resources.h"

#include "savedata_format.h"
#include "savedata_notice.h"
#include "localization.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <new>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspiofilemgr.h>
#include <pspkernel.h>
#include <psputility.h>

#include "core/debug.h"
#include "engine/graphics.h"
#include "engine/input.h"
#include "engine/music_bank.h"

namespace PspSavedata {
namespace {
constexpr char gameId[] = "BBPS00001";
constexpr char slot[] = "PROFILE";
constexpr char root[] = "ms0:/PSP/SAVEDATA";
constexpr char slotDirectory[] = "ms0:/PSP/SAVEDATA/BBPS00001PROFILE";
// Permanent slot compatibility key. Keep it independent of title and release.
constexpr unsigned char profileKey[]{0x75, 0x30, 0xa0, 0x79, 0x29, 0xd8, 0xfe, 0x89, 0x2e, 0xb1, 0x55, 0xa0, 0x64, 0x17, 0x3d, 0x64};
static_assert(sizeof(profileKey) == 16);
static_assert(sizeof(profileKey) == sizeof(SceUtilitySavedataParam::key));
static_assert(sizeof(PSP_PRODUCT_TITLE) <= sizeof(PspUtilitySavedataSFOParam::title));
static_assert([] {
    using PspLocale::Key;
    for (unsigned lang = 0; lang < 2; ++lang) {
        if (std::string_view(PspLocale::strings[static_cast<unsigned>(Key::savedata_title)][lang]).size() >=
                sizeof(PspUtilitySavedataSFOParam::savedataTitle) ||
            std::string_view(PspLocale::strings[static_cast<unsigned>(Key::savedata_detail)][lang]).size() >=
                sizeof(PspUtilitySavedataSFOParam::detail)) return false;
    }
    return true;
}());
constexpr std::uint32_t missing = 0x80010002;
constexpr std::uint32_t canceled = 1;

struct Request {
    alignas(64) SceUtilitySavedataParam params{};
    alignas(64) std::array<unsigned char, Format::capacity> data{};
    alignas(64) std::array<unsigned char, 16 * 1024> icon{};
};

// Firmware can retain pointers after an abnormal status return.
std::unique_ptr<Request> active;

void logCode(const char* operation, int code) {
    constexpr char digits[] = "0123456789ABCDEF";
    char hex[9]{};
    auto bits = static_cast<std::uint32_t>(code);
    for (int i = 7; i >= 0; --i, bits >>= 4) hex[i] = digits[bits & 15];
    debug << "PSP savedata " << operation << '=' << code << " (0x" << hex << ")\n";
}

LoadResult presence() {
    SceIoStat stat{};
    int result = sceIoGetstat(slotDirectory, &stat);
    logCode("slot stat", result);
    if (result == 0) return FIO_S_ISDIR(stat.st_mode) ? LoadResult::Ready : LoadResult::Unavailable;
    if (static_cast<std::uint32_t>(result) != missing) return LoadResult::Unavailable;
    result = sceIoGetstat(root, &stat);
    logCode("savedata root stat", result);
    if (result == 0) return FIO_S_ISDIR(stat.st_mode) ? LoadResult::Missing : LoadResult::Unavailable;
    if (static_cast<std::uint32_t>(result) != missing) return LoadResult::Unavailable;
    result = sceIoGetstat("ms0:/", &stat);
    logCode("memory stick stat", result);
    return result == 0 && FIO_S_ISDIR(stat.st_mode) ? LoadResult::Missing : LoadResult::Unavailable;
}

void initialize(Request& request, PspUtilitySavedataMode mode) {
    auto& p = request.params;
    p.base.size = sizeof(p);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &p.base.language);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, &p.base.buttonSwap);
    p.base.graphicsThread = 17;
    p.base.accessThread = 19;
    p.base.fontThread = 18;
    p.base.soundThread = 16;
    p.mode = mode;
    std::memcpy(p.key, profileKey, sizeof(profileKey));
    p.secureVersion = 0;
    p.dataBuf = request.data.data();
    p.dataBufSize = request.data.size();
    std::strcpy(p.gameName, gameId);
    std::strcpy(p.saveName, slot);
    std::strcpy(p.fileName, "PROFILE.DAT");
}

bool transact(std::unique_ptr<Request>& request) {
    if (active) return false;
    const auto& p = request->params;
    const bool automatic = p.mode == PSP_UTILITY_SAVEDATA_AUTOLOAD || p.mode == PSP_UTILITY_SAVEDATA_AUTOSAVE;
    const auto alignment = [](const void* ptr) { return reinterpret_cast<std::uintptr_t>(ptr) % 64; };
    debug << "PSP savedata " << p.gameName << p.saveName << " mode=" << static_cast<int>(p.mode)
          << " operation=" << (automatic ? "automatic" : "manual")
          << " abi=" << p.base.size << " fw=" << _PSP_FW_VERSION << " bind=" << p.bind
          << " language=" << p.base.language << " button_swap=" << p.base.buttonSwap
          << " priorities=" << p.base.graphicsThread << '/' << p.base.accessThread << '/'
          << p.base.fontThread << '/' << p.base.soundThread << " file=" << p.fileName
          << " focus=" << static_cast<int>(p.focus) << " overwrite=" << p.overwrite
          << " capacity=" << request->data.size() << " sdk_capacity=" << p.dataBufSize << " bytes=" << p.dataSize
          << " icon0=" << p.icon0FileData.bufSize << '/' << p.icon0FileData.size
          << " icon1=" << p.icon1FileData.bufSize << '/' << p.icon1FileData.size
          << " pic1=" << p.pic1FileData.bufSize << '/' << p.pic1FileData.size
          << " snd0=" << p.snd0FileData.bufSize << '/' << p.snd0FileData.size
          << " new_data=" << (p.newData != nullptr) << " slot_list=absent"
          << " alignment_mod64=" << alignment(&p) << '/' << alignment(p.dataBuf) << '/' << alignment(p.icon0FileData.buf)
          << " parental=" << static_cast<unsigned>(p.sfoParam.parentalLevel)
          << " key_present=" << std::any_of(std::begin(p.key), std::end(p.key), [](char b) { return b != 0; })
          << " key_size=" << sizeof(p.key)
          << " secureVersion=" << p.secureVersion << " kernel_free=" << sceKernelTotalFreeMemSize()
          << " kernel_largest=" << sceKernelMaxFreeMemSize() << '\n';
    graphics.SubmitGameplayBatch();
    if (SDL_RenderFlush(graphics.renderer()) < 0) {
        debug << "PSP savedata renderer flush failed: " << SDL_GetError() << '\n';
        return false;
    }
    const int result = sceUtilitySavedataInitStart(&request->params);
    logCode("init", result);
    if (result < 0) return false;
    active = std::move(request);
    bool shuttingDown = false;
    int previous = -1;
    while (true) {
        const int status = sceUtilitySavedataGetStatus();
        if (status != previous) logCode("status", status);
        previous = status;
        if (status == PSP_UTILITY_DIALOG_NONE || status == PSP_UTILITY_DIALOG_FINISHED) break;
        if (status < 0) {
            graphics.EndUtility();
            debug << "PSP savedata renderer restored after status error, request retained\n";
            return false;
        }
        if (status == PSP_UTILITY_DIALOG_VISIBLE) {
            // The PSPSDK Savedata update returns void. Error codes arrive
            // through GetStatus, ShutdownStart and the result in params.
            if (automatic) {
                sceUtilitySavedataUpdate(1);
                sceDisplayWaitVblankStart();
            } else {
                graphics.DrawUtilityFrame([](int speed) {
                    sceUtilitySavedataUpdate(speed);
                    return 0;
                });
            }
        } else {
            if (status == PSP_UTILITY_DIALOG_QUIT && !shuttingDown) {
                const int shutdown = sceUtilitySavedataShutdownStart();
                logCode("shutdown", shutdown);
                if (shutdown < 0) {
                    graphics.EndUtility();
                    debug << "PSP savedata renderer restored after shutdown error, request retained\n";
                    return false;
                }
                shuttingDown = true;
            }
            sceDisplayWaitVblankStart();
        }
        servicePspMusic();
        in.update();
    }
    request = std::move(active);
    graphics.EndUtility();
    SceCtrlData pad{};
    while (!in.quitRequested() && sceCtrlPeekBufferPositive(&pad, 1) > 0 &&
           (pad.Buttons & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE | PSP_CTRL_START))) {
        sceDisplayWaitVblankStart();
        servicePspMusic();
        in.update();
    }
    in.update();
    logCode("result", request->params.base.result);
    if (static_cast<std::uint32_t>(request->params.base.result) == canceled)
        debug << "PSP savedata canceled\n";
    if (static_cast<std::uint32_t>(request->params.base.result) == 0x80110388u)
        debug << "PSP savedata SAVE_BAD_PARAMS\n";
    debug << "PSP savedata renderer restored\n";
    return shuttingDown && request->params.base.result == 0;
}

bool verifySavedata(std::uint32_t payloadSize) {
    SceIoStat data{}, sfo{};
    const int dataResult = sceIoGetstat("ms0:/PSP/SAVEDATA/BBPS00001PROFILE/PROFILE.DAT", &data);
    const int sfoResult = sceIoGetstat("ms0:/PSP/SAVEDATA/BBPS00001PROFILE/PARAM.SFO", &sfo);
    logCode("verify data", dataResult);
    logCode("verify SFO", sfoResult);
    if (dataResult != 0 || sfoResult != 0 || !FIO_S_ISREG(data.st_mode) || !FIO_S_ISREG(sfo.st_mode) ||
        data.st_size < payloadSize || sfo.st_size <= 0) return false;
    debug << "PSP savedata written " << gameId << slot << " bytes=" << data.st_size << '\n';
    return true;
}
}

LoadResult load(Profile& profile, Mode mode) {
    const auto exists = presence();
    if (exists != LoadResult::Ready) return exists;
    auto request = std::unique_ptr<Request>(new (std::nothrow) Request{});
    if (!request) return LoadResult::Unavailable;
    initialize(*request, mode == Mode::Automatic ? PSP_UTILITY_SAVEDATA_AUTOLOAD : PSP_UTILITY_SAVEDATA_LOAD);
    if (!transact(request)) return LoadResult::Unavailable;
    const auto size = request->params.dataSize;
    if (size > request->data.size() || !Format::decode(std::span(request->data).first(size), profile)) {
        debug << "PSP savedata invalid profile bytes=" << size << '\n';
        return LoadResult::Unavailable;
    }
    debug << "PSP savedata loaded " << gameId << slot << " bytes=" << size << '\n';
    return LoadResult::Ready;
}

bool save(const Profile& profile, bool overwrite, Mode mode) {
    const auto exists = presence();
    if (exists != (overwrite ? LoadResult::Ready : LoadResult::Missing)) return false;
    auto request = std::unique_ptr<Request>(new (std::nothrow) Request{});
    if (!request) return false;
    initialize(*request, mode == Mode::Automatic ? PSP_UTILITY_SAVEDATA_AUTOSAVE : PSP_UTILITY_SAVEDATA_SAVE);
    auto& p = request->params;
    // Let the direct native dialog handle confirmation. The presence
    // check above still protects profiles that the game could not load.
    p.overwrite = 1;
    p.dataSize = Format::encode(profile, request->data);
    if (!p.dataSize) return false;
    p.dataBufSize = p.dataSize;
    std::strcpy(p.sfoParam.title, PSP_PRODUCT_TITLE);
    std::strcpy(p.sfoParam.savedataTitle, PspLocale::text(PspLocale::Key::savedata_title));
    std::strcpy(p.sfoParam.detail, PspLocale::text(PspLocale::Key::savedata_detail));
    p.sfoParam.parentalLevel = 1;
    PspResources::Input icon("assets/psp-save-icon.png", std::ios::binary);
    if (!icon) return false;
    icon.read(reinterpret_cast<char*>(request->icon.data()), request->icon.size());
    if (!icon.eof() || icon.bad() || icon.gcount() < 8) return false;
    p.icon0FileData.buf = request->icon.data();
    p.icon0FileData.bufSize = p.icon0FileData.size = icon.gcount();
    const auto payloadSize = p.dataSize;
    // AUTO mode uses the already visible frame throughout the utility cycle.
    const bool shown = mode == Mode::Automatic && !active && graphics.ShowSaveNotice(PspLocale::text(PspLocale::Key::savedata_saving));
    const bool saved = transact(request) && verifySavedata(payloadSize);
    if (shown) graphics.RestoreSaveNotice();
    return saved;
}
}

void PspSavedataNotice::showSaveFailure() {
    if (in.quitRequested() || !graphics.ShowSaveNotice(PspLocale::text(PspLocale::Key::savedata_save_failed))) return;
    const auto started = PspPerf::now();
    while (!in.quitRequested() && PspPerf::now() - started < 1500000) {
        sceDisplayWaitVblankStart();
        servicePspMusic();
        in.update();
    }
    graphics.RestoreSaveNotice();
}
