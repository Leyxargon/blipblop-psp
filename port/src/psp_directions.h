#pragma once

#include <algorithm>
#include <cstdlib>
#include <pspctrl.h>

class PspDirections {
public:
    unsigned int merge(unsigned int buttons, int x, int y, bool enabled) {
        const int absX = std::abs(x);
        const int absY = std::abs(y);
        const int major = std::max(absX, absY);
        engaged_ = enabled && major >= (engaged_ ? 18 : 26);

        constexpr auto dpad = PSP_CTRL_LEFT | PSP_CTRL_RIGHT | PSP_CTRL_UP | PSP_CTRL_DOWN;
        if ((buttons & dpad) || !engaged_) return buttons;

        // tan(22.5 degrees), retaining the original eight-way stick mapping.
        const bool diagonal = std::min(absX, absY) * 1000000 >= major * 414214;
        if (diagonal || absX > absY) buttons |= x < 0 ? PSP_CTRL_LEFT : PSP_CTRL_RIGHT;
        if (diagonal || absY > absX) buttons |= y < 0 ? PSP_CTRL_UP : PSP_CTRL_DOWN;
        return buttons;
    }

private:
    bool engaged_ = false;
};
