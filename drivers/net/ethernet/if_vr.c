/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_vr.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 * Copyright (c) 1997, 1998
 *	Bill Paul <wpaul@ctr.columbia.edu>.  All rights reserved.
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
 *
 * $FreeBSD: src/sys/pci/if_vr.c,v 1.73 2003/08/22 07:13:22 imp Exp $
 */

/* VIA Rhine */
#include "net.h"

#define PAR0    0x00
#define RXCFG   0x06
#define COMMAND 0x08
#define IMR     0x0E
#define RXADDR  0x18
#define TXADDR  0x1C

#define OWN  0x80000000u
#define NTX  4
/* start, receiver on, transmitter on, receive go, no TX polling */
#define RUN  (0x0002 | 0x0008 | 0x0010 | 0x0040 | 0x0800)

struct desc { uint32_t status, ctl, data, next; };

static uint32_t io, rxi, txi;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x1106 &&
           (d->device == 0x3043 || d->device == 0x3065 || d->device == 0x6100 ||
            d->device == 0x3106 || d->device == 0x3053);
}

static void give_rx(uint32_t i)
{
    rx[i].ctl = 1600;
    rx[i].data = phys(nic_rxbuf[i]);
    rx[i].next = phys((const void *)&rx[(i + 1) % NIC_RING]);
    barrier();
    rx[i].status = OWN;
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    outw(io + COMMAND, 0x8000);                 /* reset */
    if (WAIT_FOR(!(inw(io + COMMAND) & 0x8000), 100))
        return -1;
    delay_ms(5);                                /* address reloads */
    for (int i = 0; i < 6; i++)
        mac[i] = inb(io + PAR0 + i);

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++)
        give_rx(i);
    for (uint32_t i = 0; i < NTX; i++)
        tx[i].next = phys((const void *)&tx[(i + 1) % NTX]);
    rxi = txi = 0;

    outw(io + IMR, 0);
    outb(io + RXCFG, inb(io + RXCFG) | 0x08);   /* accept broadcast */
    outl(io + RXADDR, phys((const void *)rx));
    outl(io + TXADDR, phys((const void *)tx));
    outw(io + COMMAND, RUN);
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct desc *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->data = phys(nic_txbuf);
    t->ctl = len | 0x00E08000;      /* first, last, report, chained */
    barrier();
    t->status = OWN;
    txi = (txi + 1) % NTX;
    barrier();
    outw(io + COMMAND, RUN | 0x0020);           /* transmit go */
    return WAIT_FOR(!(t->status & OWN), 100);
}

static int recv(void *frame, uint32_t max)
{
    uint32_t s = rx[rxi].status;
    if (s & OWN)
        return 0;
    barrier();
    uint32_t len = (s >> 16) & 0x7FF;           /* includes the CRC */
    int n = 0;
    if ((s & 0x300) == 0x300 && len > 4 && len <= 1600)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len - 4);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    outw(io + COMMAND, RUN);
    return n;
}

const struct nic_driver vr_driver = { "vr (VIA Rhine)", match, init, send, recv };
