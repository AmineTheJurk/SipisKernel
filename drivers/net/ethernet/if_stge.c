/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_stge.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*-
 * Copyright (c) 2001 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * This code is derived from software contributed to The NetBSD Foundation
 * by Jason R. Thorpe.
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
 * Device driver for the Sundance Tech. TC9021 10/100/1000
 * Ethernet controller.
 */

#include "net.h"

#define DMACTRL      0x00
#define TFDLIST_LO   0x10
#define TFDLIST_HI   0x14
#define TXPOLL       0x1A
#define RFDLIST_LO   0x1C
#define RFDLIST_HI   0x20
#define RXPOLL       0x26
#define DEBUGCTRL    0x2C
#define ASICCTRL     0x30
#define TXSTARTTHR   0x44
#define EEPROMDATA   0x48
#define EEPROMCTRL   0x4A
#define INTENABLE    0x5C
#define INTSTATUS    0x5E
#define MACCTRL      0x6C
#define STATION      0x78
#define MAXFRAME     0x86
#define RXMODE       0x88

#define DONE   0x80000000u

/* 64-bit fields kept as pairs; one fragment per descriptor */
struct desc { uint32_t next, next_hi, ctl, ctl_hi, addr, len; };

static uint32_t io, rxi, txi;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);

static int match(const struct pci_dev *d)
{
    uint16_t v = d->vendor, p = d->device;
    return (v == 0x1754 && p == 0x1021) || (v == 0x1186 && p == 0x4000) ||
           (v == 0x13F0 && (p == 0x1023 || p == 0x2021 || p == 0x1021 || p == 0x9021)) ||
           (v == 0x143D && (p == 0x1021 || p == 0x9021));
}

static void give_rx(uint32_t i)
{
    rx[i].addr = phys(nic_rxbuf[i]);
    rx[i].len = 1536u << 16;            /* length lives in bits 48-63 */
    barrier();
    rx[i].ctl = 0;
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    outl(io + ASICCTRL, inl(io + ASICCTRL) | 0x00FF0000);   /* reset */
    delay_ms(50);
    if (WAIT_FOR(!(inl(io + ASICCTRL) & 0x04000000), 1000))
        return -1;
    delay_ms(1);

    for (int i = 0; i < 3; i++) {
        uint16_t w;
        if (d->vendor == 0x13F0 && d->device == 0x1023) {   /* EEPROM only */
            if (WAIT_FOR(!(inw(io + EEPROMCTRL) & 0x8000), 100))
                return -1;
            outw(io + EEPROMCTRL, (0x10 + i) | (2 << 8));
            if (WAIT_FOR(!(inw(io + EEPROMCTRL) & 0x8000), 100))
                return -1;
            w = inw(io + EEPROMDATA);
        } else {                        /* loaded by the reset */
            w = inw(io + STATION + 2 * i);
        }
        mac[2 * i] = w & 0xFF;
        mac[2 * i + 1] = w >> 8;
    }
    for (int i = 0; i < 3; i++)
        outw(io + STATION + 2 * i, mac[2 * i] | (mac[2 * i + 1] << 8));

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++) {
        rx[i].next = phys((const void *)&rx[(i + 1) % NIC_RING]);
        give_rx(i);
    }
    for (uint32_t i = 0; i < 4; i++) {
        tx[i].next = phys((const void *)&tx[(i + 1) % 4]);
        tx[i].ctl = DONE;
    }
    rxi = txi = 0;

    outw(io + RXMODE, 0x0005);          /* unicast, broadcast */
    outl(io + TFDLIST_HI, 0);
    outl(io + TFDLIST_LO, phys((const void *)tx));
    outl(io + RFDLIST_HI, 0);
    outl(io + RFDLIST_LO, phys((const void *)rx));
    outb(io + TXPOLL, 127);
    outb(io + RXPOLL, 64);
    outw(io + TXSTARTTHR, 0x0FFF);
    outb(io + 0x24, 0x30);              /* rx burst */
    outb(io + 0x25, 0x30);              /* rx urgent */
    outb(io + 0x18, 0x30);              /* tx burst */
    outb(io + 0x19, 0x04);              /* tx urgent */
    outw(io + INTENABLE, 0);
    outw(io + INTSTATUS, 0xFFFF);
    outl(io + DMACTRL, 3u << 20);
    outw(io + MAXFRAME, 1518);
    outl(io + MACCTRL, 0);
    if (d->revision >= 6) {             /* errata for rev B.2 and later */
        outw(io + DEBUGCTRL, inw(io + DEBUGCTRL) | 0x0200);
        outw(io + DEBUGCTRL, inw(io + DEBUGCTRL) | 0x0010);
        outw(io + DEBUGCTRL, inw(io + DEBUGCTRL) | 0x0020);
    }
    outl(io + MACCTRL, (1u << 24) | (1u << 27));    /* tx and rx enable */
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct desc *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->addr = phys(nic_txbuf);
    t->len = len << 16;
    barrier();
    t->ctl = txi | (1u << 16) | (1u << 24);     /* id, no align, 1 fragment */
    txi = (txi + 1) % 4;
    barrier();
    outl(io + DMACTRL, (3u << 20) | (1u << 12));    /* poll now */
    return WAIT_FOR(t->ctl & DONE, 100);
}

static int recv(void *frame, uint32_t max)
{
    uint32_t s = rx[rxi].ctl;
    if (!(s & DONE))
        return 0;
    barrier();
    uint32_t len = s & 0xFFFF;
    int n = 0;
    /* whole frame in this descriptor, no error bits */
    if ((s & 0x60000000) == 0x60000000 && !(s & 0x003F0000) && len && len <= 1536)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    return n;
}

const struct nic_driver stge_driver = { "stge (Sundance TC9021)", match, init, send, recv };
