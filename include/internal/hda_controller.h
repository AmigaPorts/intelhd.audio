/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <exec/types.h>

struct ExecBase;
struct Library;
struct Task;
struct HdaController;

struct HdaController* hdaOpen(struct ExecBase* SysBase, struct Library* PCIEBase);
BOOL hdaStart(struct HdaController* card, ULONG frames, struct Task* worker, ULONG signal_mask);
/* Whether a period waits for new samples. One signal can stand for several periods. */
BOOL hdaPeriodDue(struct HdaController* card);
BOOL hdaSubmit(struct HdaController* card, const WORD* stereo, ULONG frames);
void hdaStop(struct HdaController* card);
void hdaClose(struct HdaController* card);

BOOL hdaSetVolume(struct HdaController* card, LONG volume);
LONG hdaGetVolume(const struct HdaController* card);

#ifdef INTELHD_DIAGNOSTIC
struct HdaRouteInfo {
    UBYTE codec;
    UBYTE speaker_pin;
    UBYTE headphone_pin;
    BOOL headphones_present;
};

BOOL hdaReadRouteInfo(struct HdaController* card, struct HdaRouteInfo* info);
#endif
