/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/ic/ne2000.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*-
 * Copyright (c) 1997, 1998 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Jason R. Thorpe of the Numerical Aerospace Simulation Facility,
 * NASA Ames Research Center.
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

/*
 * Device driver for National Semiconductor DS8390/WD83C690 based ethernet
 * adapters.
 *
 * Copyright (c) 1994, 1995 Charles M. Hannum.  All rights reserved.
 *
 * Copyright (C) 1993, David Greenman.  This software may be used, modified,
 * copied, distributed, and sold, in both source and binary form provided that
 * the above copyright and these terms are retained.  Under no circumstances is
 * the author responsible for the proper functioning of this software, nor does
 * the author assume any responsibility for damages incurred with its use.
 */

/* NE2000-compatible PCI cards (DP8390), programmed I/O */
#include "net.h"

#define CR     0x00
#define PSTART 0x01
#define PSTOP  0x02
#define BNRY   0x03
#define TPSR   0x04
#define TBCR0  0x05
#define ISR    0x07
#define CURR   0x07     /* page 1 */
#define RSAR0  0x08
#define RBCR0  0x0A
#define RCR    0x0C
#define TCR    0x0D
#define DCR    0x0E
#define IMR    0x0F
#define DATA   0x10
#define RESET  0x1F

#define TXPAGE  0x40
#define RXSTART 0x46
#define RXSTOP  0x80

static uint32_t io;

static int match(const struct pci_dev *d)
{
    return (d->vendor == 0x10EC && d->device == 0x8029) ||
           (d->vendor == 0x1050 && d->device == 0x0940);
}

static void remote(uint16_t addr, uint16_t len, uint8_t cmd)
{
    outb(io + CR, 0x22);
    outb(io + ISR, 0x40);
    outb(io + RBCR0, len & 0xFF);
    outb(io + RBCR0 + 1, len >> 8);
    outb(io + RSAR0, addr & 0xFF);
    outb(io + RSAR0 + 1, addr >> 8);
    outb(io + CR, cmd);
}

static void read_mem(uint16_t addr, uint8_t *dst, uint16_t len)
{
    uint16_t even = (len + 1) & ~1;
    remote(addr, even, 0x0A);
    for (uint16_t i = 0; i < even; i += 2) {
        uint16_t w = inw(io + DATA);
        if (i < len)
            dst[i] = w;
        if (i + 1 < len)
            dst[i + 1] = w >> 8;
    }
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    uint8_t prom[32];

    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    outb(io + RESET, inb(io + RESET));
    if (WAIT_FOR(inb(io + ISR) & 0x80, 100))
        return -1;
    outb(io + CR, 0x21);                /* stop, page 0 */
    outb(io + DCR, 0x49);               /* 16-bit transfers */
    outb(io + RBCR0, 0);
    outb(io + RBCR0 + 1, 0);
    outb(io + RCR, 0x20);               /* monitor mode */
    outb(io + TCR, 0x02);               /* loopback while setting up */
    outb(io + IMR, 0);
    outb(io + ISR, 0xFF);

    read_mem(0, prom, sizeof(prom));    /* each address byte appears twice */
    for (int i = 0; i < 6; i++)
        mac[i] = prom[i * 2];

    outb(io + CR, 0x21);
    outb(io + PSTART, RXSTART);
    outb(io + PSTOP, RXSTOP);
    outb(io + BNRY, RXSTART);
    outb(io + TPSR, TXPAGE);
    outb(io + CR, 0x61);                /* page 1 */
    for (int i = 0; i < 6; i++)
        outb(io + 1 + i, mac[i]);
    for (int i = 0; i < 8; i++)
        outb(io + 8 + i, 0);
    outb(io + CURR, RXSTART + 1);
    outb(io + CR, 0x22);                /* start, page 0 */
    outb(io + TCR, 0);
    outb(io + RCR, 0x04);               /* own MAC and broadcast */
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    len = nic_fill_tx(nic_txbuf, frame, len);
    nic_txbuf[len] = 0;
    remote(TXPAGE << 8, (len + 1) & ~1u, 0x12);
    for (uint32_t i = 0; i < len; i += 2)
        outw(io + DATA, nic_txbuf[i] | (nic_txbuf[i + 1] << 8));
    if (WAIT_FOR(inb(io + ISR) & 0x40, 100))
        return -1;
    outb(io + ISR, 0x0A);
    outb(io + TPSR, TXPAGE);
    outb(io + TBCR0, len & 0xFF);
    outb(io + TBCR0 + 1, len >> 8);
    outb(io + CR, 0x26);                /* transmit */
    return WAIT_FOR(inb(io + ISR) & 0x0A, 100);
}

static int recv(void *frame, uint32_t max)
{
    outb(io + CR, 0x62);
    uint8_t curr = inb(io + CURR);
    outb(io + CR, 0x22);

    uint8_t page = inb(io + BNRY) + 1;
    if (page >= RXSTOP)
        page = RXSTART;
    if (page == curr)
        return 0;

    uint8_t hdr[4];                     /* status, next page, length */
    read_mem(page << 8, hdr, 4);
    uint8_t next = hdr[1];
    uint32_t len = hdr[2] | (hdr[3] << 8);
    int n = 0;

    if (next < RXSTART || next >= RXSTOP) {
        next = curr;                    /* ring is corrupt: skip it all */
    } else if ((hdr[0] & 1) && len > 4 && len <= 1522) {
        len -= 4;
        if (len > max)
            len = max;
        uint32_t addr = (page << 8) + 4;
        uint32_t first = (RXSTOP << 8) - addr;
        if (first > len)
            first = len;
        read_mem(addr, frame, first);
        if (len > first)
            read_mem(RXSTART << 8, (uint8_t *)frame + first, len - first);
        n = len;
    }
    outb(io + BNRY, next == RXSTART ? RXSTOP - 1 : next - 1);
    return n;
}

const struct nic_driver ne_driver = { "ne (NE2000 PCI)", match, init, send, recv };
