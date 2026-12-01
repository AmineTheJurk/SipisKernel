/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_nfe.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*-
 * Copyright (c) 2006, 2007 Damien Bergamini <damien.bergamini@free.fr>
 * Copyright (c) 2005, 2006 Jonathan Gray <jsg@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/* Driver for NVIDIA nForce MCP Fast Ethernet and Gigabit Ethernet */

#include "net.h"

#define IRQ_MASK     0x004
#define SETUP_R6     0x008
#define IMTIMER      0x00C
#define MAC_RESET    0x03C
#define TX_CTL       0x084
#define RXFILTER     0x08C
#define RXBUFSZ      0x090
#define RX_CTL       0x094
#define SETUP_R1     0x0A0
#define SETUP_R2     0x0A4
#define MAC_HI       0x0A8
#define MAC_LO       0x0AC
#define MULTIADDR_HI 0x0B0
#define MULTIADDR_LO 0x0B4
#define MULTIMASK_HI 0x0B8
#define MULTIMASK_LO 0x0BC
#define TX_RING_LO   0x100
#define RX_RING_LO   0x104
#define RING_SIZE    0x108
#define TX_UNK       0x10C
#define RXTX_CTL     0x144
#define TX_RING_HI   0x148
#define RX_RING_HI   0x14C
#define PHY_STATUS   0x180
#define SETUP_R4     0x184
#define STATUS       0x188
#define PWR_STATE    0x26C
#define VTAG_CTL     0x300

/* chip features */
#define JUMBO    1          /* "version 2" flag layout */
#define ADDR40   2          /* 16-byte descriptors */
#define CORRECT  4          /* MAC address is not byte-reversed */
#define PWR      8

#define TX_VALID  0x8000
#define RX_READY  0x8000
#define NTX       16

struct desc32 { uint32_t addr; uint16_t len, flags; };
struct desc64 { uint32_t addr_hi, addr, vtag; uint16_t len, flags; };

static uint32_t base, feat, rxi, txi, ctl;

static const struct { uint16_t id; uint8_t feat; } chips[] = {
    { 0x01C3, 0 }, { 0x0066, 0 }, { 0x00D6, 0 },
    { 0x0086, JUMBO }, { 0x008C, JUMBO }, { 0x00DF, JUMBO }, { 0x00E6, JUMBO },
    { 0x0056, JUMBO | ADDR40 }, { 0x0057, JUMBO | ADDR40 },
    { 0x0037, JUMBO | ADDR40 }, { 0x0038, JUMBO | ADDR40 },
    { 0x0268, ADDR40 | PWR }, { 0x0269, ADDR40 | PWR },
    { 0x0372, JUMBO | ADDR40 | PWR }, { 0x0373, JUMBO | ADDR40 | PWR },
#define C61 (ADDR40 | CORRECT | PWR)
    { 0x03E5, C61 }, { 0x03E6, C61 }, { 0x03EE, C61 }, { 0x03EF, C61 },
    { 0x054C, C61 }, { 0x054D, C61 }, { 0x054E, C61 }, { 0x054F, C61 },
    { 0x07DC, C61 }, { 0x07DD, C61 }, { 0x07DE, C61 }, { 0x07DF, C61 },
    { 0x0760, C61 }, { 0x0761, C61 }, { 0x0762, C61 }, { 0x0763, C61 },
#define C65 (JUMBO | ADDR40 | CORRECT | PWR)
    { 0x0450, C65 }, { 0x0451, C65 }, { 0x0452, C65 }, { 0x0453, C65 },
    { 0x0AB0, C65 }, { 0x0AB1, C65 }, { 0x0AB2, C65 }, { 0x0AB3, C65 },
    { 0x0D7D, C65 },
};

static int chip_index(const struct pci_dev *d)
{
    if (d->vendor != 0x10DE)
        return -1;
    for (uint32_t i = 0; i < sizeof(chips) / sizeof(chips[0]); i++)
        if (chips[i].id == d->device)
            return (int)i;
    return -1;
}

static int match(const struct pci_dev *d) { return chip_index(d) >= 0; }

static void wr(uint32_t reg, uint32_t v) { mmio_w32(base + reg, v); }
static uint32_t rd(uint32_t reg) { return mmio_r32(base + reg); }

static volatile struct desc32 *rx32(void) { return (void *)nic_ringmem; }
static volatile struct desc32 *tx32(void) { return (void *)(nic_ringmem + 4096); }
static volatile struct desc64 *rx64(void) { return (void *)nic_ringmem; }
static volatile struct desc64 *tx64(void) { return (void *)(nic_ringmem + 4096); }

static void give_rx(uint32_t i)
{
    if (feat & ADDR40) {
        rx64()[i].addr_hi = 0;
        rx64()[i].addr = phys(nic_rxbuf[i]);
        rx64()[i].len = 1536;
        barrier();
        rx64()[i].flags = RX_READY;
    } else {
        rx32()[i].addr = phys(nic_rxbuf[i]);
        rx32()[i].len = 1536;
        barrier();
        rx32()[i].flags = RX_READY;
    }
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    base = pci_mem_bar(d, 0);
    if (!base)
        return -1;
    feat = chips[chip_index(d)].feat;

    wr(IRQ_MASK, 0);
    wr(TX_CTL, 0);
    wr(RX_CTL, 0);
    if (feat & PWR) {
        wr(RXTX_CTL, 0x0010 | 0x0004);
        wr(MAC_RESET, 0x00F3);
        delay_100us();
        wr(MAC_RESET, 0);
        delay_100us();
    }

    uint32_t hi = rd(MAC_HI), lo = rd(MAC_LO);
    if (feat & CORRECT) {
        for (int i = 0; i < 4; i++)
            mac[i] = hi >> (8 * i);
        mac[4] = lo;
        mac[5] = lo >> 8;
    } else {
        mac[0] = lo >> 8;
        mac[1] = lo;
        for (int i = 0; i < 4; i++)
            mac[2 + i] = hi >> (24 - 8 * i);
    }

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++)
        give_rx(i);
    rxi = txi = 0;

    wr(TX_UNK, 0);
    wr(STATUS, 0);
    ctl = 0x0004;
    if (feat & ADDR40)
        ctl |= 0x2200;
    else if (feat & JUMBO)
        ctl |= 0x2100;
    wr(RXTX_CTL, 0x0010 | ctl);
    delay_100us();
    wr(RXTX_CTL, ctl);
    wr(VTAG_CTL, 0);
    wr(SETUP_R6, 0);
    wr(MAC_LO, mac[5] << 8 | mac[4]);
    wr(MAC_HI, (uint32_t)mac[3] << 24 | mac[2] << 16 | mac[1] << 8 | mac[0]);
    wr(RX_RING_HI, 0);
    wr(RX_RING_LO, phys(nic_ringmem));
    wr(TX_RING_HI, 0);
    wr(TX_RING_LO, phys(nic_ringmem + 4096));
    wr(RING_SIZE, (NIC_RING - 1) << 16 | (NTX - 1));
    wr(RXBUFSZ, 1536);
    wr(PWR_STATE, rd(PWR_STATE) | 0x8000);          /* wake */
    delay_100us();
    wr(PWR_STATE, rd(PWR_STATE) | 0x0100);          /* valid */
    wr(IMTIMER, 12);
    wr(SETUP_R1, 0x16070F);
    wr(SETUP_R2, 0x16);
    wr(SETUP_R6, 0x03);
    wr(SETUP_R4, 0x08);
    ctl &= ~0x0004u;
    wr(RXTX_CTL, ctl);
    delay_100us();
    wr(RXTX_CTL, 0x0002 | ctl);

    /* our unicast address and broadcast */
    wr(MULTIADDR_HI, 0xFFFFFFFF);
    wr(MULTIADDR_LO, 0xFFFF);
    wr(MULTIMASK_HI, 0xFFFFFFFF);
    wr(MULTIMASK_LO, 0xFFFF);
    wr(RXFILTER, 0x007F0008 | 0x20);
    wr(RX_CTL, 1);
    wr(TX_CTL, 1);
    wr(PHY_STATUS, 0xF);
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    uint32_t i = txi;
    volatile uint16_t *flags;
    len = nic_fill_tx(nic_txbuf, frame, len);
    uint16_t last = (feat & (JUMBO | ADDR40)) ? 0x2000 : 0x0001;

    if (feat & ADDR40) {
        tx64()[i].addr_hi = 0;
        tx64()[i].addr = phys(nic_txbuf);
        tx64()[i].vtag = 0;
        tx64()[i].len = len - 1;
        flags = &tx64()[i].flags;
    } else {
        tx32()[i].addr = phys(nic_txbuf);
        tx32()[i].len = len - 1;
        flags = &tx32()[i].flags;
    }
    barrier();
    *flags = TX_VALID | last;
    txi = (txi + 1) % NTX;
    barrier();
    wr(RXTX_CTL, 0x0001 | ctl);                     /* kick */
    return WAIT_FOR(!(*flags & TX_VALID), 100);
}

static int recv(void *frame, uint32_t max)
{
    uint16_t flags, len;
    if (feat & ADDR40) {
        flags = rx64()[rxi].flags;
        len = rx64()[rxi].len;
    } else {
        flags = rx32()[rxi].flags;
        len = rx32()[rxi].len;
    }
    if (flags & RX_READY)
        return 0;
    barrier();
    len &= 0x3FFF;

    int v2 = (feat & (JUMBO | ADDR40)) != 0;
    uint16_t valid = v2 ? 0x2000 : 0x0001, fixme = v2 ? 0x4300 : 0x6004;
    int ok = (flags & valid) != 0;
    if (ok && (flags & fixme) == fixme) {           /* one byte too long */
        flags &= ~0x4000;
        len--;
    }
    int n = 0;
    if (ok && !(flags & 0x4000) && len && len <= 1536)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    return n;
}

const struct nic_driver nfe_driver = { "nfe (NVIDIA nForce)", match, init, send, recv };
