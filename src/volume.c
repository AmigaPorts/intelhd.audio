/* SPDX-License-Identifier: MPL-2.0 */
#include "master.h"
#include <proto/exec.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

enum Action { QUERY, SET, UP, DOWN, MUTE, UNMUTE, TOGGLE };

static enum Action actionFor(const char* arg)
{
    static const char* const names[] = {"UP", "DOWN", "MUTE", "UNMUTE", "TOGGLE"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        if (!strcasecmp(arg, names[i])) {
            return UP + i;
        }
    }

    return SET;
}

static LONG parseLevel(const char* arg)
{
    char* end;
    LONG level = strtol(arg, &end, 10);
    if (end == arg || *end || level < 0 || level > 100) {
        return -1;
    }

    return level;
}

int main(int argc, char** argv)
{
    enum Action action = argc > 1 ? actionFor(argv[1]) : QUERY;
    BOOL step = action == UP || action == DOWN;
    LONG value = 5;

    if (action == SET) {
        value = parseLevel(argv[1]);
    } else if (step && argc == 3) {
        value = parseLevel(argv[2]);
    }

    if (argc > (step ? 3 : 2) || value < 0 || (step && !value)) {
        puts("Usage: IntelHdVolume [0-100 | UP [1-100] | DOWN [1-100] | MUTE | UNMUTE | TOGGLE]");
        return 10;
    }

    struct Library* driver = OpenLibrary("DEVS:AHI/intelhd.audio", 4);
    if (!driver || (driver->lib_Version == 4 && driver->lib_Revision < 2)) {
        if (driver) {
            CloseLibrary(driver);
        }
        puts("IntelHdVolume requires intelhd.audio 4.2 or later.");
        return 20;
    }

    struct HdaMaster* master = hdaMaster(SysBase);
    CloseLibrary(driver);
    if (!master) {
        puts("Cannot allocate Intel HDA volume control.");
        return 20;
    }

    ObtainSemaphore(&master->lock);
    UWORD setting = master->setting;
    LONG level = setting & HDA_LEVEL;
    if (step) {
        level += action == UP ? value : -value;
        if (level < 0) {
            level = 0;
        } else if (level > 100) {
            level = 100;
        }
    } else if (action == SET) {
        level = value;
    } else if (action == MUTE) {
        setting |= HDA_MUTED;
    } else if (action == UNMUTE) {
        setting &= ~HDA_MUTED;
    } else if (action == TOGGLE) {
        setting ^= HDA_MUTED;
    }

    setting = (setting & HDA_MUTED) | level;
    master->setting = setting;
    ReleaseSemaphore(&master->lock);

    printf("Intel HDA volume %ld%%%s\n", level, setting & HDA_MUTED ? " (muted)" : "");
    return 0;
}
