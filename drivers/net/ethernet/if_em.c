/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_em.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/**************************************************************************

Copyright (c) 2001-2003, Intel Corporation
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

 1. Redistributions of source code must retain the above copyright notice,
    this list of conditions and the following disclaimer.

 2. Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in the
    documentation and/or other materials provided with the distribution.

 3. Neither the name of the Intel Corporation nor the names of its
    contributors may be used to endorse or promote products derived from
    this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.

***************************************************************************/

/* Intel PRO/1000 (legacy descriptors) */
#include "net.h"

#define CTRL   0x0000
#define IMC    0x00D8
#define RCTL   0x0100
#define TCTL   0x0400
#define TIPG   0x0410
#define RDBAL  0x2800
#define TDBAL  0x3800
#define MTA    0x5200
#define RAL    0x5400
#define RAH    0x5404

struct rxd { uint32_t addr, addr_hi; uint16_t len, csum; uint8_t status, err; uint16_t special; };
struct txd { uint32_t addr, addr_hi; uint16_t len; uint8_t cso, cmd, status, css; uint16_t special; };

static uint32_t regs, rxi, txi;
static volatile struct rxd *rx = (void *)nic_ringmem;
static volatile struct txd *tx = (void *)(nic_ringmem + 4096);

static void wr(uint32_t r, uint32_t v) { mmio_w32(regs + r, v); }
static uint32_t rd(uint32_t r) { return mmio_r32(regs + r); }

static int match(const struct pci_dev *d)
{
    static const uint16_t ids[] = { 0x1004, 0x100E, 0x100F, 0x1010, 0x1019, 0x1026, 0x10D3 };
    for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
        if (d->vendor == 0x8086 && d->device == ids[i])
            return 1;
    return 0;
}

static void ring_setup(uint32_t base, const volatile void *ring, uint32_t tail)
{
    wr(base + 0x00, phys((const void *)ring));
    wr(base + 0x04, 0);
    wr(base + 0x08, NIC_RING * 16);
    wr(base + 0x10, 0);             /* head */
    wr(base + 0x18, tail);
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    regs = pci_mem_bar(d, 0);
    if (!regs)
        return -1;
    wr(IMC, 0xFFFFFFFF);
    wr(CTRL, rd(CTRL) | 0x04000000);            /* reset */
    delay_ms(10);
    wr(IMC, 0xFFFFFFFF);
    wr(CTRL, rd(CTRL) | 0x60);                  /* set link up, auto speed */

    uint32_t lo = rd(RAL), hi = rd(RAH);        /* loaded from the EEPROM */
    for (int i = 0; i < 4; i++)
        mac[i] = lo >> (8 * i);
    mac[4] = hi;
    mac[5] = hi >> 8;
    wr(RAH, (hi & 0xFFFF) | 0x80000000);        /* address valid */
    for (int i = 0; i < 128; i++)
        wr(MTA + i * 4, 0);

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (int i = 0; i < NIC_RING; i++)
        rx[i].addr = phys(nic_rxbuf[i]);
    rxi = txi = 0;
    ring_setup(RDBAL, rx, NIC_RING - 1);
    ring_setup(TDBAL, tx, 0);
    wr(TIPG, 0x0060200A);
    wr(TCTL, 0x0004010A | (0x0F << 4));         /* enable, pad short frames */
    wr(RCTL, 0x04008002);                       /* enable, broadcast, strip CRC */
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct txd *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->addr = phys(nic_txbuf);
    t->len = len;
    t->status = 0;
    t->cmd = 0x0B;                              /* EOP, add FCS, report status */
    barrier();
    txi = (txi + 1) % NIC_RING;
    wr(TDBAL + 0x18, txi);
    return WAIT_FOR(t->status & 1, 100);
}

static int recv(void *frame, uint32_t max)
{
    volatile struct rxd *r = &rx[rxi];
    if (!(r->status & 1))
        return 0;
    int n = 0;
    if ((r->status & 2) && !r->err)
        n = nic_copy(frame, max, nic_rxbuf[rxi], r->len);
    r->status = 0;
    barrier();
    wr(RDBAL + 0x18, rxi);
    rxi = (rxi + 1) % NIC_RING;
    return n;
}

const struct nic_driver em_driver = { "em (Intel PRO/1000)", match, init, send, recv };
