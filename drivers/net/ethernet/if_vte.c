/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_vte.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*-
 * Copyright (c) 2010, Pyun YongHyeon <yongari@FreeBSD.org>
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice unmodified, this list of conditions, and the following
 *    disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

/* Driver for DM&P Electronics, Inc, Vortex86 RDC R6040 FastEthernet. */

#include "net.h"

#define MCR0    0x00
#define MCR1    0x04
#define MBCR    0x08
#define MTICR   0x0C
#define MRICR   0x10
#define TXPOLL  0x14
#define MRBSR   0x18
#define MRDCR   0x1A
#define MTDSA0  0x2C
#define MTDSA1  0x30
#define MRDSA0  0x34
#define MRDSA1  0x38
#define MISR    0x3C
#define MIER    0x40
#define MECIER  0x48
#define MID0    0x68
#define MACSM   0xAC
#define MDCSC   0xB6

#define OWN     0x8000
#define RX_OK   0x4000

/* the hardware descriptor plus the padding the driver adds */
struct rxd { uint16_t status, len; uint32_t buf, next; uint16_t hidx, r2, r3, pad; };
struct txd { uint16_t status, len; uint32_t buf, next, pad; };

static uint32_t io, rxi, txi;
static volatile struct rxd *rx = (void *)nic_ringmem;
static volatile struct txd *tx = (void *)(nic_ringmem + 4096);

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x17F3 && d->device == 0x6040;
}

static void give_rx(uint32_t i)
{
    rx[i].len = 1536;
    barrier();
    rx[i].status = OWN;
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    uint16_t mdcsc = inw(io + MDCSC);
    outw(io + MCR1, inw(io + MCR1) | 0x0001);       /* MAC reset */
    if (WAIT_FOR(!(inw(io + MCR1) & 0x0001), 100))
        return -1;
    outw(io + MACSM, 0x0002);
    outw(io + MACSM, 0);
    delay_ms(5);
    if (mdcsc != 0x0030)
        outw(io + MDCSC, mdcsc);

    for (int i = 0; i < 3; i++) {                   /* left by the BIOS */
        uint16_t w = inw(io + MID0 + 2 * i);
        mac[2 * i] = w & 0xFF;
        mac[2 * i + 1] = w >> 8;
    }
    for (int i = 0; i < 3; i++)
        outw(io + MID0 + 2 * i, mac[2 * i] | (mac[2 * i + 1] << 8));

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++) {
        rx[i].buf = phys(nic_rxbuf[i]);
        rx[i].next = phys((const void *)&rx[(i + 1) % NIC_RING]);
        give_rx(i);
    }
    for (uint32_t i = 0; i < 4; i++)
        tx[i].next = phys((const void *)&tx[(i + 1) % 4]);
    rxi = txi = 0;

    outw(io + MTDSA1, phys((const void *)tx) >> 16);
    outw(io + MTDSA0, phys((const void *)tx) & 0xFFFF);
    outw(io + MRDSA1, phys((const void *)rx) >> 16);
    outw(io + MRDSA0, phys((const void *)rx) & 0xFFFF);
    outw(io + MRDCR, NIC_RING | ((NIC_RING * 2 / 10) << 8));
    outw(io + MRBSR, 1536);
    outw(io + MBCR, 0x0002 | 0x0008 | 0x0010 | 0x1F00);
    outw(io + MCR1, 0);
    outw(io + MRICR, 0);
    outw(io + MTICR, 0);
    outw(io + MECIER, 0);
    outw(io + MIER, 0);
    outw(io + MISR, 0);
    outw(io + MCR0, 0x0008 | 0x0002 | 0x1000);      /* long, rx on, tx on */
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct txd *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->buf = phys(nic_txbuf);
    t->len = len;
    barrier();
    t->status = OWN;
    txi = (txi + 1) % 4;
    barrier();
    outw(io + TXPOLL, 1);
    return WAIT_FOR(!(t->status & OWN), 100);
}

static int recv(void *frame, uint32_t max)
{
    uint16_t s = rx[rxi].status;
    if (s & OWN)
        return 0;
    barrier();
    uint32_t len = rx[rxi].len & 0x7FF;             /* includes the CRC */
    int n = 0;
    if ((s & RX_OK) && len > 4 && len <= 1536)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len - 4);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    return n;
}

const struct nic_driver vte_driver = { "vte (RDC R6040)", match, init, send, recv };
