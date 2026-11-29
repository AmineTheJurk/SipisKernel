/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/ic/hme.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*-
 * Copyright (c) 1999 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Paul Kranenburg.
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
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

/* Sun Happy Meal Ethernet (PCI) */
#include "net.h"

#define SEB_RESET   0x0000
#define SEB_CFG     0x0004
#define SEB_IMASK   0x0104
#define ETX_PENDING 0x2000
#define ETX_CFG     0x2004
#define ETX_RING    0x2008
#define ETX_RSIZE   0x202C
#define ERX_CFG     0x4000
#define ERX_RING    0x4004
#define MAC(x)      (0x6000 + (x) * 4)
#define MAC_XIF     MAC(0)
#define MAC_TXCFG   MAC(131)
#define MAC_TXSIZE  MAC(140)
#define MAC_SEED    MAC(148)
#define MAC_RXCFG   MAC(195)
#define MAC_RXSIZE  MAC(196)
#define MAC_ADDR2   MAC(198)
#define MAC_ADDR1   MAC(199)
#define MAC_ADDR0   MAC(200)
#define MAC_HASH(n) MAC(208 + (n))

#define OWN 0x80000000u
#define NTX 32                      /* ring sizes must be multiples of 16 */

struct xd { uint32_t flags, addr; };

static uint32_t regs, rxi, txi;
static volatile struct xd *rx = (void *)nic_ringmem;
static volatile struct xd *tx = (void *)(nic_ringmem + 4096);

static void wr(uint32_t r, uint32_t v) { mmio_w32(regs + r, v); }
static uint32_t rd(uint32_t r) { return mmio_r32(regs + r); }

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x108E && d->device == 0x1001;
}

static void give_rx(uint32_t i)
{
    rx[i].addr = phys(nic_rxbuf[i]);
    barrier();
    rx[i].flags = OWN | (1600 << 16);
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    /* The real address lives in the card's ROM, which is not parsed here,
     * so a locally administered address is used instead. */
    static const uint8_t fixed[6] = { 0x02, 0x53, 0x49, 0x50, 0x00, 0x01 };

    regs = pci_mem_bar(d, 0);
    if (!regs)
        return -1;
    memcpy(mac, fixed, 6);
    wr(SEB_RESET, 3);
    if (WAIT_FOR(!(rd(SEB_RESET) & 3), 100))
        return -1;

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++)
        give_rx(i);
    rxi = txi = 0;

    wr(MAC_TXSIZE, 1518);
    wr(MAC_ADDR0, (mac[0] << 8) | mac[1]);
    wr(MAC_ADDR1, (mac[2] << 8) | mac[3]);
    wr(MAC_ADDR2, (mac[4] << 8) | mac[5]);
    wr(MAC_SEED, ((mac[4] << 8) | mac[5]) & 0x3FFF);
    for (int i = 0; i < 4; i++)
        wr(MAC_HASH(i), 0);
    wr(ETX_RING, phys((const void *)tx));
    wr(ERX_RING, phys((const void *)rx));
    wr(MAC_RXSIZE, 1518);
    wr(SEB_IMASK, 0xFFFFFFFF);
    wr(SEB_CFG, 0);
    wr(ETX_CFG, rd(ETX_CFG) | 1);
    wr(ETX_RSIZE, NTX / 16 - 1);
    wr(ERX_CFG, 1);                 /* DMA on, 32 entries, no offset */
    wr(MAC_XIF, rd(MAC_XIF) | 1);
    wr(MAC_RXCFG, rd(MAC_RXCFG) | 0x0001);
    wr(MAC_TXCFG, rd(MAC_TXCFG) | 0x0401);
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct xd *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->addr = phys(nic_txbuf);
    barrier();
    t->flags = OWN | 0x60000000 | len;      /* start and end of packet */
    txi = (txi + 1) % NTX;
    barrier();
    wr(ETX_PENDING, 1);
    return WAIT_FOR(!(t->flags & OWN), 100);
}

static int recv(void *frame, uint32_t max)
{
    uint32_t f = rx[rxi].flags;
    if (f & OWN)
        return 0;
    barrier();
    uint32_t len = (f >> 16) & 0x3FFF;
    int n = 0;
    if (!(f & 0x40000000) && len <= 1600)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    return n;
}

const struct nic_driver hme_driver = { "hme (Sun Happy Meal)", match, init, send, recv };
