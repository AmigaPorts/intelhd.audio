/* SPDX-License-Identifier: MPL-2.0 */
#include "master.h"
#include <exec/memory.h>

#define __NOLIBBASE__
#include <proto/exec.h>

/* One public setting for this boot. Both the command and driver may be
 * unloaded between streams, so even the semaphore name must outlive them. */
static const char name[] = "intelhd.audio.master.1";

struct HdaMaster* hdaMaster(struct ExecBase* SysBase)
{
    Forbid();
    struct HdaMaster* master = (struct HdaMaster*)FindSemaphore((CONST_STRPTR)name);
    Permit();
    if (master) {
        return master;
    }

    struct HdaMaster* fresh = AllocVec(sizeof(*fresh) + sizeof(name), MEMF_PUBLIC | MEMF_CLEAR);
    if (!fresh) {
        return NULL;
    }

    fresh->setting = 100;
    fresh->lock.ss_Link.ln_Name = (char*)(fresh + 1);
    CopyMem((APTR)name, fresh + 1, sizeof(name));

    Forbid();
    master = (struct HdaMaster*)FindSemaphore((CONST_STRPTR)name);
    if (!master) {
        AddSemaphore(&fresh->lock);
        master = fresh;
    }
    Permit();

    if (master != fresh) {
        FreeVec(fresh);
    }
    return master;
}
