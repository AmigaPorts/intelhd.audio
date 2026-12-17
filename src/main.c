/* SPDX-License-Identifier: MPL-2.0 */
#include "audio.h"
#include "hda_controller.h"

#include <exec/memory.h>
#include <exec/resident.h>

#define __NOLIBBASE__
#include <proto/exec.h>

static const char name[] = LIBRARY_NAME;
static const char version[] = VERSION_STRING;
extern const UBYTE rom_end;

LONG __attribute__((used, section(".text.entry"))) doNotExecute(void)
{
    return -1;
}

static BPTR expungeDriver(struct AudioBase* base asm("a6"))
{
    struct ExecBase* SysBase = base->exec;

    if (base->library.lib_OpenCnt) {
        base->library.lib_Flags |= LIBF_DELEXP;
        return 0;
    }
    BPTR seglist = base->seglist;
    ULONG negative = base->library.lib_NegSize;
    Remove(&base->library.lib_Node);
    CloseLibrary(base->utility);
    CloseLibrary(base->pci);
    FreeMem((UBYTE*)base - negative, negative + base->library.lib_PosSize);
    return seglist;
}

static struct AudioBase* openDriver(struct AudioBase* base asm("a6"))
{
    ++base->library.lib_OpenCnt;
    base->library.lib_Flags &= ~LIBF_DELEXP;
    return base;
}

static BPTR closeDriver(struct AudioBase* base asm("a6"))
{
    if (!--base->library.lib_OpenCnt && (base->library.lib_Flags & LIBF_DELEXP)) {
        return expungeDriver(base);
    }
    return 0;
}

static ULONG reserved(void)
{
    return 0;
}

static ULONG allocateAudio(struct AHIAudioCtrlDrv* control asm("a2"), struct AudioBase* base asm("a6"))
{
    struct ExecBase* SysBase = base->exec;
    if (!control || control->ahiac_DriverData) {
        return AHISF_ERROR;
    }

    struct AudioStream* stream = AllocVec(sizeof(*stream), MEMF_PUBLIC | MEMF_CLEAR);
    if (!stream) {
        return AHISF_ERROR;
    }
    stream->controller = hdaOpen(SysBase, base->pci);
    if (!stream->controller) {
        FreeVec(stream);
        return AHISF_ERROR;
    }

    stream->base = base;
    stream->control = control;
    InitSemaphore(&stream->stopped);
    control->ahiac_DriverData = stream;
    control->ahiac_MixFreq = HDA_FREQUENCY;
    return AHISF_MIXING | AHISF_TIMING | AHISF_KNOWSTEREO;
}

static void freeAudio(struct AHIAudioCtrlDrv* control asm("a2"), struct AudioBase* base asm("a6"))
{
    struct ExecBase* SysBase = base->exec;
    struct AudioStream* stream = control->ahiac_DriverData;
    if (stream) {
        stopPlayback(stream);
        hdaClose(stream->controller);
        control->ahiac_DriverData = NULL;
        FreeVec(stream);
    }
}

void disableAudio(struct AudioBase* base asm("a6"));
void enableAudio(struct AudioBase* base asm("a6"));

static ULONG startAudio(ULONG flags asm("d0"), struct AHIAudioCtrlDrv* control asm("a2"))
{
    if (flags & AHISF_RECORD) {
        return AHIE_HALFDUPLEX;
    }
    if (!(flags & AHISF_PLAY)) {
        return AHIE_OK;
    }
    if (!control->ahiac_DriverData) {
        return AHIE_UNKNOWN;
    }
    return startPlayback(control->ahiac_DriverData);
}

static ULONG stopAudio(ULONG flags asm("d0"), struct AHIAudioCtrlDrv* control asm("a2"))
{
    if ((flags & AHISF_PLAY) && control->ahiac_DriverData) {
        stopPlayback(control->ahiac_DriverData);
    }
    return AHIE_OK;
}

/* The worker reads the current hooks and sample count for each mixer pass. */
static ULONG updateAudio(void)
{
    return AHIE_OK;
}

/* AHI handles channel, sound and effect operations in its software mixer. */
static ULONG softwareMixer(void)
{
    return AHIS_UNKNOWN;
}

static LONG getAttribute(ULONG attribute asm("d0"), LONG argument asm("d1"), LONG fallback asm("d2"),
    struct AHIAudioCtrlDrv* control asm("a2"))
{
    switch (attribute) {
        case AHIDB_Bits:
            return 16;
        case AHIDB_Frequencies:
        case AHIDB_Outputs:
        case AHIDB_Realtime:
            return 1;
        case AHIDB_Frequency:
            return argument == 0 ? HDA_FREQUENCY : fallback;
        case AHIDB_Index:
        case AHIDB_Record:
        case AHIDB_Inputs:
        case AHIDB_FullDuplex:
        case AHIDB_MaxRecordSamples:
            return 0;
        case AHIDB_MinOutputVolume:
            return 0;
        case AHIDB_MaxOutputVolume:
            return 0x10000;
        case AHIDB_Output:
            return argument == 0 ? (LONG) "Speakers / headphones" : fallback;
        case AHIDB_Author:
            return (LONG) "AmigaPorts";
        case AHIDB_Version:
            return (LONG)version;
        case AHIDB_MaxPlaySamples:
            return control ? HDA_FRAMES + (LONG)control->ahiac_MaxBuffSamples : fallback;
        default:
            return fallback;
    }
}

static LONG hardwareControl(
    ULONG attribute asm("d0"), LONG argument asm("d1"), struct AHIAudioCtrlDrv* control asm("a2"))
{
    struct AudioStream* stream = control ? control->ahiac_DriverData : NULL;
    switch (attribute) {
        case AHIC_Output:
            return argument == 0;
        case AHIC_OutputVolume:
            return stream && hdaSetVolume(stream->controller, argument);
        case AHIC_OutputVolume_Query:
            return stream ? hdaGetVolume(stream->controller) : 0;
        default:
            return 0;
    }
}

static APTR initDriver(struct AudioBase* base asm("d0"), BPTR seglist asm("a0"), struct ExecBase* SysBase asm("a6"))
{
    base->exec = SysBase;
    base->seglist = seglist;
    base->pci = OpenLibrary("pcie.library", 2);
    if (!base->pci) {
        base->pci = OpenLibrary("bcmpcie.library", 2);
    }

    base->utility = OpenLibrary("utility.library", 36);
    if (!base->pci || !base->utility) {
        if (base->pci) {
            CloseLibrary(base->pci);
        }
        if (base->utility) {
            CloseLibrary(base->utility);
        }
        ULONG negative = base->library.lib_NegSize;
        FreeMem((UBYTE*)base - negative, negative + base->library.lib_PosSize);
        return NULL;
    }

    base->library.lib_Revision = LIBRARY_REVISION;
    return base;
}

static const APTR vectors[] = {openDriver, closeDriver, expungeDriver, reserved, allocateAudio, freeAudio, disableAudio,
    enableAudio, startAudio, updateAudio, stopAudio, softwareMixer, softwareMixer, softwareMixer, softwareMixer,
    softwareMixer, softwareMixer, getAttribute, hardwareControl, (APTR)-1};

static const ULONG init_table[] = {sizeof(struct AudioBase), (ULONG)vectors, 0, (ULONG)initDriver};
const struct Resident audio_resident
    __attribute__((used, aligned(2))) = {RTC_MATCHWORD, (struct Resident*)&audio_resident, (APTR)&rom_end, RTF_AUTOINIT,
        LIBRARY_VERSION, NT_LIBRARY, 0, (APTR)name, (APTR)version, (APTR)init_table};
