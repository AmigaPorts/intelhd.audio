/* SPDX-License-Identifier: MPL-2.0 */
#include "hda_controller.h"

#include <libraries/pcitags.h>
#include <proto/exec.h>
#include <proto/pcie.h>
#include <stdio.h>

struct Library* PCIEBase;

int main(void)
{
    PCIEBase = OpenLibrary("pcie.library", 2);
    if (!PCIEBase) {
        puts("pcie.library 2 is unavailable.");
        return 20;
    }

    struct pci_dev* board = NULL;
    while ((board = pci_find_device(0x8086, 0xffff, board)) != NULL) {
        if ((board->devclass >> 8) != 0x0403) {
            continue;
        }
        ULONG address = 0, size = 0, flags = 0;
        struct TagItem tags[] = {{PRM_MemoryAddr0, (ULONG)&address}, {PRM_MemorySize0, (ULONG)&size},
            {PRM_MemoryFlags0, (ULONG)&flags}, {TAG_DONE, 0}};
        GetBoardAttrsA(board, tags);
        printf("Intel HDA %04x:%04x class %06lx CPU BAR0 %08lx size %08lx flags %08lx\n", board->vendor, board->device,
            board->devclass, address, size, flags);
    }
    puts("Opening Intel analog codec.");
    fflush(stdout);
    struct HdaController* controller = hdaOpen(SysBase, PCIEBase);
    puts(controller ? "Analog playback route found." : "No usable controller / analog route.");
    struct HdaRouteInfo routes;
    if (hdaReadRouteInfo(controller, &routes)) {
        printf("Codec %u, speaker pin %u, headphone pin %u, jack present %d\n", routes.codec, routes.speaker_pin,
            routes.headphone_pin, routes.headphones_present);
    }
    fflush(stdout);
    hdaClose(controller);
    CloseLibrary(PCIEBase);
    return controller ? 0 : 20;
}
