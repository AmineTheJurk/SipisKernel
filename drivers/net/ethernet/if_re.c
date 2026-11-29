/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/ic/re.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 * Copyright (c) 1997, 1998-2003
 *	Bill Paul <wpaul@windriver.com>.  All rights reserved.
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
 *	This product includes software developed by Bill Paul.
 * 4. Neither the name of the author nor the names of any co-contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY Bill Paul AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL Bill Paul OR THE VOICES IN HIS HEAD
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
 * THE POSSIBILITY OF SUCH DAMAGE.
 */

/* Realtek 8139C+ (descriptor mode). Gigabit 8169/8168 are not supported. */
#include "net.h"

#define TNPDS  0x20
#define CMD    0x37
#define IMR    0x3C
#define TCR    0x40
#define RCR    0x44
#define TPPOLL 0xD9
#define CPCR   0xE0
#define RDSAR  0xE4

#define OWN 0x80000000u
#define EOR 0x40000000u

struct desc { uint32_t opts1, opts2, addr, addr_hi; };

static uint32_t io, rxi, txi;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x10EC && d->device == 0x8139 && d->revision >= 0x20;
}

static void give_rx(uint32_t i)
{
    rx[i].addr = phys(nic_rxbuf[i]);
    rx[i].opts2 = 0;
    barrier();
    rx[i].opts1 = OWN | (i == NIC_RING - 1 ? EOR : 0) | 1600;
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    outb(io + CMD, 0x10);
    if (WAIT_FOR(!(inb(io + CMD) & 0x10), 100))
        return -1;
    for (int i = 0; i < 6; i++)
        mac[i] = inb(io + i);

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++)
        give_rx(i);
    rxi = txi = 0;

    outw(io + CPCR, 0x0003);                    /* C+ transmit and receive */
    outw(io + IMR, 0);
    outl(io + TNPDS, phys((const void *)tx));
    outl(io + TNPDS + 4, 0);
    outl(io + RDSAR, phys((const void *)rx));
    outl(io + RDSAR + 4, 0);
    outb(io + CMD, 0x0C);
    outl(io + TCR, 0x03000700);
    outl(io + RCR, 0x0000E70A);                 /* own MAC, broadcast */
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct desc *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->addr = phys(nic_txbuf);
    t->addr_hi = 0;
    t->opts2 = 0;
    barrier();
    t->opts1 = OWN | 0x30000000 | (txi == NIC_RING - 1 ? EOR : 0) | len;
    txi = (txi + 1) % NIC_RING;
    barrier();
    outb(io + TPPOLL, 0x40);
    return WAIT_FOR(!(t->opts1 & OWN), 100);
}

static int recv(void *frame, uint32_t max)
{
    uint32_t s = rx[rxi].opts1;
    if (s & OWN)
        return 0;
    barrier();
    uint32_t len = s & 0x1FFF;
    int n = 0;
    if ((s & 0x30000000) == 0x30000000 && len > 4 && len <= 1600)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len - 4);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    return n;
}

const struct nic_driver re_driver = { "re (Realtek 8139C+)", match, init, send, recv };
