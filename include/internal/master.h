/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <exec/semaphores.h>

struct ExecBase;

enum { HDA_MUTED = 0x100, HDA_LEVEL = 0xff };

struct HdaMaster {
    struct SignalSemaphore lock;
    volatile UWORD setting;
};

struct HdaMaster* hdaMaster(struct ExecBase* SysBase);

/* Sample the two controls once per period. At unity this preserves every
 * AHI 16.16 gain value, including 0x10000. */
static inline LONG hdaEffectiveVolume(LONG volume, UWORD setting)
{
    /* A set mute bit or an invalid setting must never amplify a sample. */
    if (setting > 100) {
        return 0;
    }

    return (volume * setting + 50) / 100;
}

static inline void hdaWriteSamples(volatile UWORD* buffer, const WORD* stereo, ULONG frames, LONG volume)
{
    for (ULONG i = 0; i < frames * 2; ++i) {
        LONG sample = (LONG)stereo[i] * volume / 0x10000;
        buffer[i] = __builtin_bswap16((UWORD)sample);
    }
}
