/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <dos/dos.h>
#include <exec/execbase.h>
#include <exec/semaphores.h>
#include <libraries/ahi_sub.h>

enum { HDA_FRAMES = 256, HDA_FREQUENCY = 48000 };

struct AudioBase {
    struct Library library;
    struct ExecBase* exec;
    struct Library* pci;
    struct Library* utility;
    BPTR seglist;
};

struct AudioStream {
    struct AudioBase* base;
    struct AHIAudioCtrlDrv* control;
    struct HdaController* controller;
    struct SignalSemaphore stopped;
    struct Task* caller;
    struct Task* worker;
    ULONG started_signal;
    ULONG period_signal;
    volatile BOOL stopping;
    BOOL started;
    WORD* mix;
    ULONG next_frame;
    ULONG remaining;
    WORD period[2 * HDA_FRAMES];
};

ULONG startPlayback(struct AudioStream* stream);
void stopPlayback(struct AudioStream* stream);
