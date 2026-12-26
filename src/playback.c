/* SPDX-License-Identifier: MPL-2.0 */
#include "audio.h"
#include "hda_controller.h"

#include <exec/memory.h>
#include <exec/lists.h>

#define __NOLIBBASE__
#include <proto/exec.h>
#include <proto/utility.h>

struct Worker {
    struct Task task;
    ULONG stack[2048];
};

static BOOL mixPeriod(struct AudioStream* stream)
{
    struct AHIAudioCtrlDrv* control = stream->control;
    struct Library* UtilityBase = stream->base->utility;
    BOOL stereo = control->ahiac_BuffType == AHIST_S16S;
    ULONG written = 0;

    while (written < HDA_FRAMES) {
        if (!stream->remaining) {
            if (control->ahiac_PlayerFunc) {
                CallHookPkt(control->ahiac_PlayerFunc, control, NULL);
            }
            ULONG frames = control->ahiac_BuffSamples;
            if (!frames || frames > control->ahiac_BuffSize / (stereo ? 4 : 2) || !control->ahiac_MixerFunc) {
                return FALSE;
            }
            CallHookPkt(control->ahiac_MixerFunc, control, stream->mix);
            stream->next_frame = 0;
            stream->remaining = frames;
        }

        ULONG count = HDA_FRAMES - written;
        if (count > stream->remaining) {
            count = stream->remaining;
        }
        const WORD* src = stream->mix + stream->next_frame * (stereo ? 2 : 1);
        WORD* out = stream->period + 2 * written;

        for (ULONG i = 0; i < count; ++i) {
            WORD left = *src++;
            *out++ = left;
            *out++ = stereo ? *src++ : left;
        }
        stream->remaining -= count;
        stream->next_frame += count;
        written += count;
    }
    return TRUE;
}

static void workerMain(void)
{
    struct ExecBase* SysBase = *(struct ExecBase**)4;
    struct Task* self = FindTask(NULL);
    struct AudioStream* stream = self->tc_UserData;

    ObtainSemaphore(&stream->stopped);
    BYTE bit = AllocSignal(-1);
    if (bit >= 0) {
        stream->period_signal = 1UL << bit;
        stream->started = hdaStart(stream->controller, HDA_FRAMES, self, stream->period_signal);
    }
    Signal(stream->caller, stream->started_signal);

    while (stream->started && !stream->stopping) {
        Wait(stream->period_signal);
        if (stream->stopping) {
            break;
        }

        BOOL ok = TRUE;
        while (ok && hdaPeriodDue(stream->controller)) {
            ok = mixPeriod(stream) && hdaSubmit(stream->controller, stream->period, HDA_FRAMES);
        }
        if (!ok) {
            break;
        }
    }

    /* The interrupt can signal this task until the DMA engine is stopped. */
    hdaStop(stream->controller);
    stream->started = FALSE;
    if (bit >= 0) {
        FreeSignal(bit);
    }
    Forbid();
    ReleaseSemaphore(&stream->stopped);
    RemTask(NULL);
}

void stopPlayback(struct AudioStream* stream)
{
    struct ExecBase* SysBase = stream->base->exec;

    if (!stream->worker) {
        return;
    }
    if (stream->started) {
        stream->stopping = TRUE;
        Signal(stream->worker, stream->period_signal);
    }

    ObtainSemaphore(&stream->stopped);
    ReleaseSemaphore(&stream->stopped);
    FreeVec(stream->worker);
    FreeVec(stream->mix);
    stream->worker = NULL;
    stream->mix = NULL;
    stream->started = FALSE;
}

ULONG startPlayback(struct AudioStream* stream)
{
    struct ExecBase* SysBase = stream->base->exec;
    struct AHIAudioCtrlDrv* control = stream->control;
    stopPlayback(stream);
    if (!control->ahiac_BuffSize || (control->ahiac_BuffType != AHIST_S16S && control->ahiac_BuffType != AHIST_M16S)) {
        return AHIE_BADSAMPLETYPE;
    }

    BYTE reply = AllocSignal(-1);
    if (reply < 0) {
        return AHIE_NOMEM;
    }
    struct Worker* worker = AllocVec(sizeof(*worker), MEMF_PUBLIC | MEMF_CLEAR);
    stream->mix = AllocVec(control->ahiac_BuffSize, MEMF_PUBLIC);
    ULONG result = AHIE_NOMEM;
    if (worker && stream->mix) {
        worker->task.tc_Node.ln_Type = NT_TASK;
        worker->task.tc_Node.ln_Name = (char*)"Intel HDA playback";
        /* AHI v4's priority-50 unit waits for the mixer's sound hook in CMD_WRITE. */
        worker->task.tc_Node.ln_Pri = 60;
        worker->task.tc_SPLower = worker->stack;
        worker->task.tc_SPUpper = worker->stack + sizeof(worker->stack) / sizeof(worker->stack[0]);
        worker->task.tc_SPReg = worker->task.tc_SPUpper;
        worker->task.tc_UserData = stream;
        struct List* memory = &worker->task.tc_MemEntry;
        memory->lh_Head = (struct Node*)&memory->lh_Tail;
        memory->lh_TailPred = (struct Node*)&memory->lh_Head;

        stream->remaining = 0;
        stream->stopping = FALSE;
        stream->caller = FindTask(NULL);
        stream->started_signal = 1UL << reply;
        SetSignal(0, stream->started_signal);
        if (AddTask(&worker->task, workerMain, NULL)) {
            stream->worker = &worker->task;
            Wait(stream->started_signal);
            FreeSignal(reply);
            if (stream->started) {
                return AHIE_OK;
            }
            stopPlayback(stream);
            return AHIE_UNKNOWN;
        }
    }
    FreeVec(worker);
    FreeVec(stream->mix);
    stream->mix = NULL;
    FreeSignal(reply);
    return result;
}
