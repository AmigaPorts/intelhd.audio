/* SPDX-License-Identifier: MPL-2.0 */
#include "audio.h"

#define __NOLIBBASE__
#include <proto/exec.h>

/* AHI specifies nesting and register preservation for these two vectors. */
void disableAudio(struct AudioBase* base asm("a6"))
{
    struct ExecBase* SysBase = base->exec;
    Disable();
}

void enableAudio(struct AudioBase* base asm("a6"))
{
    struct ExecBase* SysBase = base->exec;
    Enable();
}
