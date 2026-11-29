/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_pcn.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 * Copyright (c) 2001 Wasabi Systems, Inc.
 * All rights reserved.
 *
 * Written by Jason R. Thorpe for Wasabi Systems, Inc.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. All advertising materials mentioning features or use of this software
 *    must display the following acknowledgement:
 *	This product includes software developed for the NetBSD Project by
 *	Wasabi Systems, Inc.
 * 4. The name of Wasabi Systems, Inc. may not be used to endorse
 *    or promote products derived from this software without specific prior
 *    written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY WASABI SYSTEMS, INC. ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL WASABI SYSTEMS, INC
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

/* AMD PCnet-PCI, 32-bit software style 2 */
#include "net.h"

#define RDP   0x10
#define RAP   0x14
#define RESET 0x18
#define BDP   0x1C

#define OWN 0x80000000u
#define TXLOG 2
#define NTX (1 << TXLOG)

struct desc { uint32_t addr, flags, misc, reserved; };
struct initblock {
    uint16_t mode;
    uint8_t rlen, tlen, padr[6];
    uint16_t reserved;
    uint32_t ladrf[2], rdra, tdra;
};

static uint32_t io, rxi, txi;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);
static struct initblock *ib = (void *)(nic_ringmem + 8192);

static void wcsr(uint32_t r, uint32_t v) { outl(io + RAP, r); outl(io + RDP, v); }
static uint32_t rcsr(uint32_t r) { outl(io + RAP, r); return inl(io + RDP); }

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x1022 && d->device == 0x2000;
}

static void give_rx(uint32_t i)
{
    rx[i].addr = phys(nic_rxbuf[i]);
    rx[i].misc = 0;
    barrier();
    rx[i].flags = OWN | 0xF000 | ((-1600) & 0x0FFF);
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    inl(io + RESET);                /* resets whichever width is active */
    inw(io + 0x14);
    delay_ms(1);
    outl(io + RDP, 0);              /* switch to 32-bit I/O */
    for (int i = 0; i < 6; i++)
        mac[i] = inb(io + i);
    outl(io + RAP, 20);
    outl(io + BDP, 2);              /* 32-bit structures */

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++)
        give_rx(i);
    rxi = txi = 0;
    ib->rlen = 5 << 4;              /* 2^5 = 32 receive descriptors */
    ib->tlen = TXLOG << 4;
    memcpy(ib->padr, mac, 6);
    ib->rdra = phys((const void *)rx);
    ib->tdra = phys((const void *)tx);

    wcsr(4, 0x0915);                /* auto-pad, mask extra interrupts */
    wcsr(1, phys(ib) & 0xFFFF);
    wcsr(2, phys(ib) >> 16);
    barrier();
    wcsr(0, 0x0001);                /* initialise */
    if (WAIT_FOR(rcsr(0) & 0x0100, 100))
        return -1;
    wcsr(0, 0x0102);                /* clear IDON, start; interrupts off */
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct desc *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->addr = phys(nic_txbuf);
    t->misc = 0;
    barrier();
    t->flags = OWN | 0x03000000 | 0xF000 | ((-len) & 0x0FFF);
    txi = (txi + 1) % NTX;
    barrier();
    wcsr(0, 0x0008);                /* transmit demand */
    return WAIT_FOR(!(t->flags & OWN), 100);
}

static int recv(void *frame, uint32_t max)
{
    uint32_t f = rx[rxi].flags;
    if (f & OWN)
        return 0;
    barrier();
    uint32_t len = rx[rxi].misc & 0x0FFF;
    int n = 0;
    if (!(f & 0x40000000) && (f & 0x03000000) == 0x03000000 && len > 4 && len <= 1600)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len - 4);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    return n;
}

const struct nic_driver pcn_driver = { "pcn (AMD PCnet)", match, init, send, recv };
