/* SPDX-License-Identifier: MPL-2.0 */
#include <devices/ahi.h>
#include <exec/execbase.h>
#include <proto/ahi.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <utility/hooks.h>
#include <stdio.h>
#include <string.h>

struct Library* AHIBase;

enum { MODE_ID = 0x001f0003, FREQUENCY = 48000, FRAMES = 4800 };
static volatile ULONG callbacks;
static WORD samples[2 * FRAMES];

static ULONG tick(void)
{
    ++callbacks;
    return 0;
}

static int playTone(ULONG seconds, BOOL silent)
{
    char name[96] = "";
    ULONG bits = 0, frequency = 0;

    ULONG found = AHI_GetAudioAttrs(MODE_ID, NULL, AHIDB_BufferLen, sizeof(name), AHIDB_Name, (ULONG)name, AHIDB_Bits,
        (ULONG)&bits, AHIDB_FrequencyArg, 0, AHIDB_Frequency, (ULONG)&frequency, TAG_DONE);
    printf("Intel mode query: result %lu, name '%s', bits %lu, frequency %lu\n", found, name, bits, frequency);
    fflush(stdout);

    if (!found || strcmp(name, "Intel HDA:16 bit stereo")) {
        puts("The Intel HDA mode is unavailable.");
        return RETURN_FAIL;
    }

    printf("%s (%lu bits, %lu Hz)\n", name, bits, frequency);
    if (silent) {
        puts("Using zero-valued samples for the stream lifecycle check.");
    }

    struct Hook player = {.h_Entry = (HOOKFUNC)tick};
    fflush(stdout);
    struct AHIAudioCtrl* control = AHI_AllocAudio(AHIA_AudioID, MODE_ID, AHIA_MixFreq, FREQUENCY, AHIA_Channels, 1,
        AHIA_Sounds, 1, AHIA_PlayerFreq, 50UL << 16, AHIA_PlayerFunc, (ULONG)&player, TAG_DONE);
    if (!control) {
        puts("Could not allocate Intel HDA playback.");
        return RETURN_FAIL;
    }

    Forbid();
    const struct Library* driver = (const struct Library*)FindName(&SysBase->LibList, "intelhd.audio");
    ULONG version = driver ? driver->lib_Version : 0;
    ULONG revision = driver ? driver->lib_Revision : 0;
    Permit();

    printf("Loaded intelhd.audio %lu.%lu\n", version, revision);
    if (version < 4 || (version == 4 && revision < 1)) {
        puts("The current Intel HDA driver has not been loaded.");
        AHI_FreeAudio(control);
        return RETURN_FAIL;
    }

    /* Whole cycles at 500 Hz on the left and 750 Hz on the right. */
    for (unsigned i = 0; i < FRAMES; ++i) {
        samples[2 * i] = silent ? 0 : (i % 96 < 48 ? 1600 : -1600);
        samples[2 * i + 1] = silent ? 0 : (i % 64 < 32 ? 1600 : -1600);
    }

    struct AHISampleInfo sample = {AHIST_S16S, samples, FRAMES};
    ULONG error = AHI_LoadSound(0, AHIST_SAMPLE, &sample, control);
    if (!error) {
        error = AHI_ControlAudio(control, AHIC_Play, TRUE, TAG_DONE);
        if (!error) {
            AHI_Play(control, AHIP_BeginChannel, 0, AHIP_Sound, 0, AHIP_Freq, FREQUENCY, AHIP_Vol, 0x10000, AHIP_Pan,
                0x8000, AHIP_LoopSound, 0, AHIP_EndChannel, 0, TAG_DONE);
            Delay(seconds * 50);
            error = AHI_ControlAudio(control, AHIC_Play, FALSE, TAG_DONE);
        }
        AHI_UnloadSound(0, control);
    }

    AHI_FreeAudio(control);
    printf("AHI result %lu, player callbacks %lu\n", error, callbacks);
    return error || !callbacks ? RETURN_FAIL : RETURN_OK;
}

int main(void)
{
    PutStr((CONST_STRPTR) "IntelHdTone: entered test.\n");
    Flush(Output());

    LONG options[2] = {0};
    struct RDArgs* arguments = ReadArgs((CONST_STRPTR) "SECONDS/N,SILENT/S", options, NULL);
    if (!arguments) {
        return RETURN_ERROR;
    }
    LONG seconds = options[0] ? *(LONG*)options[0] : 2;
    BOOL silent = options[1] != 0;
    FreeArgs(arguments);
    if (seconds < 1 || seconds > 60) {
        PutStr((CONST_STRPTR) "SECONDS must be between 1 and 60.\n");
        return RETURN_ERROR;
    }

    int result = RETURN_FAIL;
    struct MsgPort* port = CreateMsgPort();
    if (!port) {
        return result;
    }

    struct AHIRequest* request = (struct AHIRequest*)CreateIORequest(port, sizeof(*request));
    if (request) {
        PutStr((CONST_STRPTR) "IntelHdTone: opening ahi.device without a unit.\n");
        Flush(Output());
        request->ahir_Version = 4;
        if (!OpenDevice(AHINAME, AHI_NO_UNIT, (struct IORequest*)request, 0)) {
            PutStr((CONST_STRPTR) "IntelHdTone: ahi.device opened.\n");
            Flush(Output());
            AHIBase = (struct Library*)request->ahir_Std.io_Device;
            puts("Loading Intel HDA mode.");
            fflush(stdout);
            if (AHI_LoadModeFile("DEVS:AudioModes/INTELHD")) {
                result = playTone(seconds, silent);
            } else {
                puts("Could not load DEVS:AudioModes/INTELHD");
            }
            CloseDevice((struct IORequest*)request);
        }
        DeleteIORequest((struct IORequest*)request);
    }

    DeleteMsgPort(port);
    return result;
}
