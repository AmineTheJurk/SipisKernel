/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/ic/gem.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 *
 * Copyright (C) 2001 Eduardo Horvath.
 * All rights reserved.
 *
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR  ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR  BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 */

/* Sun GEM and Apple GMAC */
#include "net.h"

#define RESET       0x1010          /* second register bank */
#define INTMASK     0x0010
#define TX_KICK     0x2000
#define TX_CONFIG   0x2004
#define TX_RING     0x2008
#define RX_CONFIG   0x4000
#define RX_RING     0x4004
#define RX_KICK     0x4100
#define MAC_TXMASK  0x6020
#define MAC_RXMASK  0x6024
#define MAC_CMASK   0x6028
#define MAC_TXCFG   0x6030
#define MAC_RXCFG   0x6034
#define MAC_XIF     0x603C
#define MAC_MINFRM  0x6050
#define MAC_MAXFRM  0x6054
#define MAC_ADDR0   0x6080
#define MAC_FILTER0 0x60A4
#define MAC_HASH0   0x60C0
#define MAC_SEED    0x6130

#define OWN 0x80000000u

struct desc { uint32_t flags, flags_hi, addr, addr_hi; };

static uint32_t regs, rxi, txi;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);

static void wr(uint32_t r, uint32_t v) { mmio_w32(regs + r, v); }
static uint32_t rd(uint32_t r) { return mmio_r32(regs + r); }

static int match(const struct pci_dev *d)
{
    if (d->vendor == 0x108E)
        return d->device == 0x1101 || d->device == 0x2BAD;
    if (d->vendor == 0x106B)        /* Apple */
        return d->device == 0x0021 || d->device == 0x0024 || d->device == 0x0032;
    return 0;
}

static void give_rx(uint32_t i)
{
    rx[i].addr = phys(nic_rxbuf[i]);
    rx[i].addr_hi = 0;
    rx[i].flags_hi = 0;
    barrier();
    rx[i].flags = OWN | (1600 << 16);
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    /* The real address lives in ROM or firmware tables, which are not parsed
     * here, so a locally administered address is used instead. */
    static const uint8_t fixed[6] = { 0x02, 0x53, 0x49, 0x50, 0x00, 0x02 };

    regs = pci_mem_bar(d, 0);
    if (!regs)
        return -1;
    memcpy(mac, fixed, 6);
    wr(RESET, 3);
    if (WAIT_FOR(!(rd(RESET) & 3), 100))
        return -1;
    wr(INTMASK, 0xFFFFFFFF);
    wr(MAC_TXMASK, 0xFFFF);
    wr(MAC_RXMASK, 0xFFFF);
    wr(MAC_CMASK, 0xFF);

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++)
        give_rx(i);
    rxi = txi = 0;

    for (int i = 0; i < 3; i++) {       /* ADDR0 holds the last two bytes */
        wr(MAC_ADDR0 + i * 4, (mac[4 - 2 * i] << 8) | mac[5 - 2 * i]);
        wr(MAC_FILTER0 + i * 4, 0);
    }
    for (int i = 0; i < 16; i++)
        wr(MAC_HASH0 + i * 4, 0);
    wr(MAC_SEED, 0x1234);
    wr(MAC_MINFRM, 64);
    wr(MAC_MAXFRM, 1518 | (0x2000 << 16));

    wr(TX_RING, phys((const void *)tx));
    wr(TX_RING + 4, 0);
    wr(RX_RING, phys((const void *)rx));
    wr(RX_RING + 4, 0);
    wr(TX_CONFIG, 1 | (0x4FF << 10));   /* DMA on, 32 entries */
    wr(RX_CONFIG, 1 | (6 << 24));
    wr(MAC_XIF, 1);
    wr(MAC_TXCFG, 1);
    wr(MAC_RXCFG, 1);
    wr(RX_KICK, NIC_RING - 4);          /* must be a multiple of 4 */
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct desc *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->addr = phys(nic_txbuf);
    t->addr_hi = 0;
    t->flags_hi = 0;
    barrier();
    t->flags = len | 0xC0000000;        /* start and end of packet */
    txi = (txi + 1) % NIC_RING;
    barrier();
    wr(TX_KICK, txi);
    return WAIT_FOR(rd(0x2100) == txi, 100);    /* TX completion index */
}

static int recv(void *frame, uint32_t max)
{
    uint32_t f = rx[rxi].flags;
    if (f & OWN)
        return 0;
    barrier();
    uint32_t len = (f >> 16) & 0x7FFF;
    int n = 0;
    if (!(rx[rxi].flags_hi & 0x40000000) && len > 4 && len <= 1600)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len - 4);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    if (rxi % 4 == 0)
        wr(RX_KICK, (rxi + NIC_RING - 4) % NIC_RING);
    return n;
}

const struct nic_driver gem_driver = { "gem (Sun GEM / Apple GMAC)", match, init, send, recv };
