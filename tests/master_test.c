/* SPDX-License-Identifier: MPL-2.0 */
#include "master.h"
#include <stdio.h>

/* Exercise the exact period conversion without opening a device or playing audio. */
int main(void)
{
    const WORD input[] = {-32768, 32767, -1, 1, -3, 3, 0, 0};
    volatile UWORD output[10] = {0x1234, 0, 0, 0, 0, 0, 0, 0, 0, 0xabcd};

    for (LONG volume = 0; volume <= 0x10000; ++volume) {
        volatile UWORD unity = 100;
        if (hdaEffectiveVolume(volume, unity) != volume || hdaEffectiveVolume(volume, 0) != 0 ||
            hdaEffectiveVolume(volume, unity | HDA_MUTED) != 0) {
            return 20;
        }
    }

    if (hdaEffectiveVolume(0x10000, 101) || hdaEffectiveVolume(0x10000, 0xffff)) {
        return 20;
    }

    for (UWORD level = 0; level <= 100; ++level) {
        if (hdaEffectiveVolume(0x10000, level | HDA_MUTED) != 0) {
            return 20;
        }

        LONG gain = hdaEffectiveVolume(0x10000, level);
        if (gain != (65536L * level + 50) / 100) {
            return 20;
        }
    }

    hdaWriteSamples(output + 1, input, 4, hdaEffectiveVolume(0x10000, 50));
    if (output[1] != 0x00c0 || output[2] != 0xff3f || output[3] || output[4] || output[5] != 0xffff ||
        output[6] != 0x0100 || output[7] || output[8]) {
        return 20;
    }

    hdaWriteSamples(output + 1, input, 4, hdaEffectiveVolume(0x10000, 50 | HDA_MUTED));
    for (unsigned i = 1; i <= 8; ++i) {
        if (output[i]) {
            return 20;
        }
    }
    if (output[0] != 0x1234 || output[9] != 0xabcd) {
        return 20;
    }

    puts("Intel HDA master gain, mute, PCM and guard checks passed");
    return 0;
}
