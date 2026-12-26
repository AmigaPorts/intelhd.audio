/* SPDX-License-Identifier: MPL-2.0 */
#include "hda_controller.h"
#include "hda_codec.h"

#include <devices/timer.h>
#include <exec/interrupts.h>
#include <exec/memory.h>
#include <libraries/pcitags.h>
#include <libraries/pci_constants.h>
#define __NOLIBBASE__
#include <proto/exec.h>
#include <proto/pcie.h>
#include <proto/timer.h>

enum {
    GCAP = 0,
    GCTL = 8,
    STATESTS = 0x0e,
    INTCTL = 0x20,
    INTSTS = 0x24,
    CORB = 0x40,
    RIRB = 0x50,
    STREAMS = 0x80,
    PERIODS = 4,
    RING_BYTES = 3072
};

struct HdaDma {
    UBYTE* allocation;
    UBYTE* data;
    ULONG size;
    ULONG bus;
};

struct HdaController {
    struct ExecBase* exec;
    struct Library* pci;
    struct pci_dev* board;
    struct Node owner;
    UBYTE* registers;
    struct timerequest timer;
    ULONG frequency, last_sense;
    volatile LONG output_volume;
    volatile BOOL stream_error;
    struct HdaDma rings, playback;
    struct Interrupt interrupt;
    struct HdaCodec codec;
    struct Task* worker;
    ULONG signal_mask, period_bytes, irq_bit, stream, regsize;
    unsigned corb_mask, rirb_mask, write, read, refill;
    UWORD original_command;
    BOOL owned, linked, vectors, server, configured, running, command_timeout;
};

static UBYTE reg8(struct HdaController* c, unsigned reg)
{
    struct Library* PCIEBase = c->pci;
    return pci_inb(c->registers + reg);
}

static UWORD reg16(struct HdaController* c, unsigned reg)
{
    struct Library* PCIEBase = c->pci;
    return pci_inw(c->registers + reg);
}

static ULONG reg32(struct HdaController* c, unsigned reg)
{
    struct Library* PCIEBase = c->pci;
    return pci_inl(c->registers + reg);
}

static void w8(struct HdaController* c, unsigned reg, UBYTE v)
{
    struct Library* PCIEBase = c->pci;
    pci_outb(v, c->registers + reg);
}

static void w16(struct HdaController* c, unsigned reg, UWORD v)
{
    struct Library* PCIEBase = c->pci;
    pci_outw(v, c->registers + reg);
}

static void w32(struct HdaController* c, unsigned reg, ULONG v)
{
    struct Library* PCIEBase = c->pci;
    pci_outl(v, c->registers + reg);
}

static ULONG ticks(struct HdaController* c)
{
    struct Device* TimerBase = c->timer.tr_node.io_Device;
    struct EClockVal t;
    ReadEClock(&t);
    return t.ev_lo;
}

static void delayUs(struct HdaController* c, unsigned us)
{
    ULONG start = ticks(c);
    ULONG duration = ((uint64_t)c->frequency * us + 999999) / 1000000;
    while (ticks(c) - start < duration) {
    }
}

static BOOL waitByte(struct HdaController* c, unsigned reg, UBYTE mask, UBYTE value)
{
    ULONG start = ticks(c);
    do {
        if ((reg8(c, reg) & mask) == value) {
            return TRUE;
        }
    } while (ticks(c) - start < c->frequency / 10);
    return FALSE;
}

static BOOL dma(struct HdaController* c, struct HdaDma* d, ULONG bytes)
{
    struct Library* PCIEBase = c->pci;
    d->size = bytes + 127;
    d->allocation = AllocateDMAMemoryForBoard(c->board, d->size, MEM_NONCACHEABLE);
    if (!d->allocation) {
        return FALSE;
    }

    ULONG bus = (ULONG)pci_logic_to_physic_addr(d->allocation, c->board);
    ULONG skip = (0UL - bus) & 127;
    d->data = d->allocation + skip;
    d->bus = bus + skip;
    return bus && d->bus >= bus && d->bus <= ~0UL - (bytes - 1) &&
        (ULONG)pci_logic_to_physic_addr(d->data + bytes - 1, c->board) == d->bus + bytes - 1;
}

static void freeDma(struct HdaController* c, struct HdaDma* d)
{
    struct Library* PCIEBase = c->pci;
    if (d->allocation) {
        ReleaseDMAMemoryForBoard(c->board, d->allocation, d->size);
        *d = (struct HdaDma){0};
    }
}

static BOOL commandRing(struct HdaController* c, unsigned reg, unsigned* mask)
{
    unsigned cap = reg8(c, reg + 14);
    unsigned size;
    if (cap & 0x40) {
        size = 2;
        *mask = 255;
    } else if (cap & 0x20) {
        size = 1;
        *mask = 15;
    } else if (cap & 0x10) {
        size = 0;
        *mask = 1;
    } else {
        return FALSE;
    }
    w8(c, reg + 14, size);
    return (reg8(c, reg + 14) & 3) == size;
}

static bool command(void* context, uint32_t verb, uint32_t* result)
{
    struct HdaController* c = context;
    if (c->command_timeout) {
        return false;
    }
    struct ExecBase* SysBase = c->exec;
    volatile ULONG* corb = (volatile ULONG*)c->rings.data;
    volatile ULONG* rirb = (volatile ULONG*)(c->rings.data + 1024);
    unsigned index = (c->write + 1) & c->corb_mask;
    corb[index] = __builtin_bswap32(verb);
    ULONG bytes = sizeof(ULONG);
    CachePreDMA((APTR)&corb[index], &bytes, DMA_ReadFromRAM);
    w16(c, CORB + 8, index);
    c->write = index;

    ULONG start = ticks(c);
    do {
        unsigned end = reg16(c, RIRB + 8) & c->rirb_mask;
        if (c->read != end) {
            /* A controller may stop at RINTCNT responses until this is acknowledged. */
            w8(c, RIRB + 13, 5);
        }
        while (c->read != end) {
            c->read = (c->read + 1) & c->rirb_mask;
            bytes = 2 * sizeof(ULONG);
            CachePostDMA((APTR)&rirb[c->read * 2], &bytes, 0);
            ULONG ex = __builtin_bswap32(rirb[c->read * 2 + 1]);
            if (!(ex & 0x10) && (ex & 15) == verb >> 28) {
                *result = __builtin_bswap32(rirb[c->read * 2]);
                return true;
            }
        }
    } while (ticks(c) - start < c->frequency / 10);
    /* A late solicited reply cannot be paired with another command. */
    c->command_timeout = TRUE;
    return false;
}

static BOOL resetLink(struct HdaController* c)
{
    w32(c, INTCTL, 0);
    w32(c, GCTL, 0);
    if (!waitByte(c, GCTL, 1, 0)) {
        return FALSE;
    }
    delayUs(c, 100);
    w32(c, GCTL, 1);
    if (!waitByte(c, GCTL, 1, 1)) {
        return FALSE;
    }
    delayUs(c, 1000);
    return TRUE;
}

static BOOL setup(struct HdaController* c)
{
    UWORD caps = reg16(c, GCAP);
    unsigned inputs = (caps >> 8) & 15;
    unsigned outputs = (caps >> 12) & 15;
    unsigned total = inputs + outputs + ((caps >> 3) & 31);
    if (!outputs || total > 30 || STREAMS + total * 32 > c->regsize) {
        return FALSE;
    }
    for (unsigned i = 0; i < total; ++i) {
        if (reg8(c, STREAMS + i * 32) & 2) {
            return FALSE;
        }
    }

    c->stream = STREAMS + inputs * 32;
    c->irq_bit = 1UL << inputs;
    c->linked = TRUE;
    if (!resetLink(c) || !dma(c, &c->rings, RING_BYTES) || !commandRing(c, CORB, &c->corb_mask) ||
        !commandRing(c, RIRB, &c->rirb_mask)) {
        return FALSE;
    }
    struct ExecBase* SysBase = c->exec;
    ULONG ring_bytes = RING_BYTES;
    CachePreDMA(c->rings.data, &ring_bytes, 0);
    w32(c, CORB, c->rings.bus);
    w32(c, CORB + 4, 0);
    w16(c, CORB + 8, 0);
    w16(c, CORB + 10, 0x8000);
    w16(c, CORB + 10, 0);
    w32(c, RIRB, c->rings.bus + 1024);
    w32(c, RIRB + 4, 0);
    w16(c, RIRB + 8, 0x8000);
    w16(c, RIRB + 10, 1);
    w8(c, RIRB + 13, 5);
    /* Response status is polled: INTCTL keeps controller interrupts off. */
    w8(c, RIRB + 12, 3);
    w8(c, CORB + 12, 2);

    c->codec.context = c;
    c->codec.command = command;
    UWORD codecs = reg16(c, STATESTS);
    for (unsigned i = 0; i < 15; ++i) {
        if (codecs & (1u << i)) {
            c->codec.address = i;
            if (hdaFindAnalog(&c->codec)) {
                return TRUE;
            }
        }
    }
    return FALSE;
}

static struct HdaController* openBoard(struct ExecBase* SysBase, struct Library* PCIEBase, struct pci_dev* board)
{
    struct HdaController* c = AllocVec(sizeof(*c), MEMF_PUBLIC | MEMF_CLEAR);
    if (!c) {
        return NULL;
    }
    c->exec = SysBase;
    c->pci = PCIEBase;
    c->board = board;
    c->output_volume = 0x10000;
    c->owner.ln_Name = "intelhd.audio";
    struct TagItem owner[] = {{PRM_BoardOwner, (ULONG)&c->owner}, {TAG_DONE, 0}};
    ULONG address = 0, flags = 0;
    struct TagItem attrs[] = {{PRM_MemoryAddr0, (ULONG)&address}, {PRM_MemorySize0, (ULONG)&c->regsize},
        {PRM_MemoryFlags0, (ULONG)&flags}, {TAG_DONE, 0}};
    if (GetBoardAttrsA(board, attrs) != 3 || !address || (flags & 1) || c->regsize < STREAMS ||
        !SetBoardAttrsA(board, owner)) {
        goto fail;
    }
    c->owned = TRUE;
    c->original_command = pci_read_config_word(4, board);
    // The PCI attribute already supplies the CPU mapping for high BARs.
    c->registers = (UBYTE*)address;
    if (!c->registers || !(c->original_command & 2) || OpenDevice(TIMERNAME, UNIT_MICROHZ, &c->timer.tr_node, 0)) {
        goto fail;
    }
    struct Device* TimerBase = c->timer.tr_node.io_Device;
    struct EClockVal now;
    c->frequency = ReadEClock(&now);
    if (!c->frequency || !pci_set_master(board) || !setup(c)) {
        goto fail;
    }
    return c;

fail:
    hdaClose(c);
    return NULL;
}

struct HdaController* hdaOpen(struct ExecBase* SysBase, struct Library* PCIEBase)
{
    struct pci_dev* board = NULL;
    while ((board = pci_find_device(0x8086, 0xffff, board)) != NULL) {
        if ((board->devclass >> 8) == 0x0403) {
            struct HdaController* c = openBoard(SysBase, PCIEBase, board);
            if (c) {
                return c;
            }
        }
    }
    return NULL;
}

static ULONG interrupt(ULONG vector asm("d0"), struct HdaController* c asm("a1"), struct ExecBase* SysBase asm("a6"))
{
    (void)vector;
    if (!(reg32(c, INTSTS) & c->irq_bit)) {
        return 0;
    }
    UBYTE status = reg8(c, c->stream + 3) & 0x1c;
    if (!status) {
        return 0;
    }
    w8(c, c->stream + 3, status);
    if (status & 0x18) {
        c->stream_error = TRUE;
    }
    if (c->worker) {
        Signal(c->worker, c->signal_mask);
    }
    return 1;
}

BOOL hdaStart(struct HdaController* c, ULONG frames, struct Task* worker, ULONG signal_mask)
{
    if (!c || !frames || frames > 16384 || (frames & 31) || !worker || !signal_mask || c->playback.allocation) {
        return FALSE;
    }
    struct Library* PCIEBase = c->pci;
    ULONG s = c->stream;
    c->period_bytes = frames * 4;
    if (!dma(c, &c->playback, 128 + PERIODS * c->period_bytes)) {
        goto fail;
    }
    volatile ULONG* bdl = (volatile ULONG*)c->playback.data;
    ULONG bytes = PERIODS * c->period_bytes;
    for (ULONG i = 0; i < bytes; ++i) {
        c->playback.data[128 + i] = 0;
    }
    for (unsigned i = 0; i < PERIODS; ++i) {
        bdl[4 * i] = __builtin_bswap32(c->playback.bus + 128 + i * c->period_bytes);
        bdl[4 * i + 1] = 0;
        bdl[4 * i + 2] = __builtin_bswap32(c->period_bytes);
        bdl[4 * i + 3] = __builtin_bswap32(1);
    }
    struct ExecBase* SysBase = c->exec;
    bytes += 128;
    CachePreDMA(c->playback.data, &bytes, DMA_ReadFromRAM);
    w8(c, s, 1);
    if (!waitByte(c, s, 1, 1)) {
        goto fail;
    }
    w8(c, s, 0);
    if (!waitByte(c, s, 1, 0)) {
        goto fail;
    }
    w8(c, s + 2, 0x10);
    w32(c, s + 8, PERIODS * c->period_bytes);
    w16(c, s + 12, PERIODS - 1);
    w16(c, s + 18, 0x11);
    w32(c, s + 24, c->playback.bus);
    w32(c, s + 28, 0);
    w8(c, s + 3, 0x1c);

    c->configured = TRUE;
    if (!hdaEnableAnalog(&c->codec, 1) || AllocIntVectors(c->board, 1, 1, PCI_IRQ_MSI | PCI_IRQ_INTX) != 1) {
        goto fail;
    }
    c->vectors = TRUE;
    c->interrupt.is_Node.ln_Name = "intelhd.audio";
    c->interrupt.is_Node.ln_Type = NT_INTERRUPT;
    c->interrupt.is_Data = c;
    c->interrupt.is_Code = (void*)interrupt;
    if (AddIntVectorServer(c->board, 0, &c->interrupt) != PCIE_OK) {
        goto fail;
    }
    c->server = TRUE;
    c->stream_error = FALSE;
    c->refill = 0;
    c->worker = worker;
    c->signal_mask = signal_mask;
    w32(c, INTCTL, 0x80000000UL | c->irq_bit);
    w8(c, s, 0x1e);
    c->running = TRUE;
    if (waitByte(c, s, 2, 2)) {
        return TRUE;
    }

fail:
    hdaStop(c);
    return FALSE;
}

BOOL hdaPeriodDue(struct HdaController* c)
{
    ULONG position = reg32(c, c->stream + 4);

    /* hdaSubmit() reports a stream that has failed. */
    return c->stream_error || position >= PERIODS * c->period_bytes || position / c->period_bytes != c->refill;
}

BOOL hdaSubmit(struct HdaController* c, const WORD* stereo, ULONG frames)
{
    if (!c || !c->running || c->stream_error || !stereo || frames != c->period_bytes / 4) {
        return FALSE;
    }
    ULONG now = ticks(c);
    if (now - c->last_sense >= c->frequency / 4) {
        if (!hdaRouteAnalog(&c->codec)) {
            return FALSE;
        }
        c->last_sense = now;
    }

    if (reg32(c, c->stream + 4) >= PERIODS * c->period_bytes) {
        return FALSE;
    }

    /* The oldest period which has retired since it was filled. */
    unsigned period = c->refill;
    c->refill = (period + 1) % PERIODS;
    volatile UWORD* buffer = (volatile UWORD*)(c->playback.data + 128 + period * c->period_bytes);
    LONG volume = c->output_volume;
    for (ULONG i = 0; i < frames * 2; ++i) {
        LONG sample = (LONG)stereo[i] * volume / 0x10000;
        buffer[i] = __builtin_bswap16((UWORD)sample);
    }
    struct ExecBase* SysBase = c->exec;
    ULONG bytes = c->period_bytes;
    CachePreDMA((APTR)buffer, &bytes, DMA_ReadFromRAM);
    return TRUE;
}

void hdaStop(struct HdaController* c)
{
    if (!c || !c->playback.allocation) {
        return;
    }
    struct Library* PCIEBase = c->pci;
    w32(c, INTCTL, 0);
    w8(c, c->stream, 0);
    BOOL stopped = waitByte(c, c->stream, 2, 0);
    c->running = FALSE;
    if (c->server) {
        RemIntVectorServer(c->board, 0, &c->interrupt);
        c->server = FALSE;
    }
    c->worker = NULL;
    if (c->vectors) {
        FreeIntVectors(c->board);
        c->vectors = FALSE;
    }
    if (c->configured) {
        hdaMuteAnalog(&c->codec);
        c->configured = FALSE;
    }
    if (stopped) {
        w32(c, c->stream + 24, 0);
        freeDma(c, &c->playback);
    }
}

void hdaClose(struct HdaController* c)
{
    if (!c) {
        return;
    }
    struct ExecBase* SysBase = c->exec;
    struct Library* PCIEBase = c->pci;
    hdaStop(c);
    if (c->linked) {
        w8(c, CORB + 12, 0);
        w8(c, RIRB + 12, 0);
        w32(c, GCTL, 0);
        if (!waitByte(c, GCTL, 1, 0) && (c->playback.allocation || c->rings.allocation)) {
            /* The device still owns its DMA buffers. Keep them pinned. */
            return;
        }
        freeDma(c, &c->playback);
        freeDma(c, &c->rings);
    }
    if (c->timer.tr_node.io_Device) {
        CloseDevice(&c->timer.tr_node);
    }
    if (c->owned) {
        pci_write_config_word(4, c->original_command, c->board);
        struct TagItem owner[] = {{PRM_BoardOwner, 0}, {TAG_DONE, 0}};
        SetBoardAttrsA(c->board, owner);
    }
    FreeVec(c);
}

BOOL hdaSetVolume(struct HdaController* c, LONG volume)
{
    if (!c || volume < 0 || volume > 0x10000) {
        return FALSE;
    }
    c->output_volume = volume;
    return TRUE;
}

LONG hdaGetVolume(const struct HdaController* c)
{
    return c ? c->output_volume : 0;
}

#ifdef INTELHD_DIAGNOSTIC
BOOL hdaReadRouteInfo(struct HdaController* c, struct HdaRouteInfo* info)
{
    if (!c || !info) {
        return FALSE;
    }

    *info = (struct HdaRouteInfo){0};
    info->codec = c->codec.address;
    if (c->codec.speaker.length) {
        info->speaker_pin = c->codec.speaker.nodes[0];
    }
    if (c->codec.headphone.length) {
        info->headphone_pin = c->codec.headphone.nodes[0];
        ULONG sense;
        if (!command(c, ((ULONG)info->codec << 28) | ((ULONG)info->headphone_pin << 20) | 0xf0900, &sense)) {
            return FALSE;
        }
        info->headphones_present = (sense & 0x80000000UL) != 0;
    }
    return TRUE;
}
#endif
