#include "high_score_osk.h"

#include <array>
#include <vector>
#include <pspdisplay.h>
#include <psputility.h>

#include "core/app.h"
#include "localization.h"
#include "core/debug.h"
#include "engine/input.h"

Task<> readHighScoreName(std::string& name, bool& handled, bool& accepted) {
    const std::string_view label = PspLocale::text(PspLocale::Key::record_osk);
    std::vector<unsigned short> prompt(label.begin(), label.end());
    prompt.push_back(0);
    unsigned short initial[]{0};
    std::array<unsigned short, HS_NAME_LENGTH> text{};
    SceUtilityOskData field{};
    field.lines = 1;
    field.unk_24 = 1;
    field.inputtype = PSP_UTILITY_OSK_INPUTTYPE_LATIN_DIGIT | PSP_UTILITY_OSK_INPUTTYPE_LATIN_LOWERCASE |
        PSP_UTILITY_OSK_INPUTTYPE_LATIN_UPPERCASE | PSP_UTILITY_OSK_INPUTTYPE_LATIN_SYMBOL;
    field.desc = prompt.data();
    field.intext = initial;
    field.outtext = text.data();
    field.outtextlength = text.size();
    field.outtextlimit = text.size() - 1;

    SceUtilityOskParams params{};
    params.base.size = sizeof(params);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &params.base.language);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, &params.base.buttonSwap);
    params.base.graphicsThread = 17;
    params.base.accessThread = 19;
    params.base.fontThread = 18;
    params.base.soundThread = 16;
    params.datacount = 1;
    params.data = &field;

    const int init = sceUtilityOskInitStart(&params);
    if (init < 0) {
        debug << "PSP high score OSK init failed " << init << '\n';
        co_return;
    }
    handled = true;
    debug << "PSP high score OSK opened\n";
    bool shutdown = false;
    bool failed = false;
    while (true) {
        const int status = sceUtilityOskGetStatus();
        if (status == PSP_UTILITY_DIALOG_NONE || status < 0) break;
        if (status == PSP_UTILITY_DIALOG_VISIBLE) {
            const int update = graphics.DrawUtilityFrame(sceUtilityOskUpdate);
            if (update < 0 && !failed) {
                failed = true;
                debug << "PSP high score OSK update failed " << update << '\n';
            }
        } else {
            if (status == PSP_UTILITY_DIALOG_QUIT && !shutdown) {
                const int result = sceUtilityOskShutdownStart();
                shutdown = result >= 0;
                if (!shutdown) debug << "PSP high score OSK shutdown failed " << result << '\n';
            }
            sceDisplayWaitVblankStart();
        }
        co_await nextFrame();
    }

    graphics.EndUtility();
    if (!failed && params.base.result == 0 && field.result == PSP_UTILITY_OSK_RESULT_CHANGED) {
        accepted = true;
        for (unsigned i = 0; i < text.size() - 1 && text[i]; ++i) {
            unsigned code = text[i];
            if (code >= 'a' && code <= 'z') code -= 'a' - 'A';
            if (code >= 32 && code <= 126) {
                const char c = static_cast<char>(code);
                if (assets().fonts.cool.width(std::string_view(&c, 1)) > 0) name += c;
            }
        }
    }
    debug << "PSP high score OSK closed result=" << field.result << " length=" << name.size() << '\n';
    co_await in.waitClean();
}
