/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/ic/mtd8xx.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 * Copyright (c) 2003 Oleg Safiullin <form@pdp11.org.ru>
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
 *
 */

#include "net.h"

#define PAR0   0x00
#define TCRRCR 0x18
#define BCR    0x1C
#define TXPDR  0x20
#define RXPDR  0x24
#define TXLBA  0x2C
#define RXLBA  0x30
#define ISR    0x34
#define IMR    0x38

#define OWN    0x80000000u

struct desc { uint32_t status, ctl, buf, next; };

static uint32_t io, rxi, txi;
static int is_891;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x1516 &&
           (d->device == 0x0800 || d->device == 0x0803 || d->device == 0x0891);
}

static void give_rx(uint32_t i)
{
    rx[i].ctl = 1536;
    rx[i].buf = phys(nic_rxbuf[i]);
    barrier();
    rx[i].status = OWN;
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    is_891 = d->device == 0x0891;
    outl(io + BCR, 0x01);                           /* software reset */
    if (WAIT_FOR(!(inl(io + BCR) & 0x01), 100))
        return -1;
    delay_ms(1);
    for (int i = 0; i < 6; i++)
        mac[i] = inb(io + PAR0 + i);

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++) {
        rx[i].next = phys((const void *)&rx[(i + 1) % NIC_RING]);
        give_rx(i);
    }
    for (uint32_t i = 0; i < 4; i++)
        tx[i].next = phys((const void *)&tx[(i + 1) % 4]);
    rxi = txi = 0;

    outl(io + BCR, 0x10 | (is_891 ? 0x200 : 0));    /* 8-dword bursts */
    /* store and forward, rx bursts, broadcast */
    uint32_t cfg = 0x00E00000 | 0x0800 | 0x0700 | 0x0040;
    if (is_891)
        cfg |= 0x02000000;                          /* enhanced transmit */
    outl(io + TCRRCR, cfg);
    outl(io + RXLBA, phys((const void *)rx));
    outl(io + TXLBA, phys((const void *)tx));
    outl(io + IMR, 0);
    outl(io + ISR, 0xFFFFFFFF);
    outl(io + TCRRCR, cfg | 0x00040000 | 0x0001);   /* tx and rx enable */
    outl(io + RXPDR, 0xFFFFFFFF);
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct desc *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->buf = phys(nic_txbuf);
    /* first, last, add CRC, pad; total and buffer length */
    t->ctl = 0x3C000000u | (len << 11) | len | (is_891 ? 0x42000000u : 0);
    barrier();
    t->status = OWN;
    txi = (txi + 1) % 4;
    barrier();
    outl(io + TXPDR, 0xFFFFFFFF);
    return WAIT_FOR(!(t->status & OWN), 100);
}

static int recv(void *frame, uint32_t max)
{
    uint32_t s = rx[rxi].status;
    if (s & OWN)
        return 0;
    barrier();
    uint32_t len = (s >> 16) & 0xFFF;               /* includes the CRC */
    int n = 0;
    if (!(s & 0x04) && len > 4 && len <= 1536)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len - 4);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    outl(io + RXPDR, 0xFFFFFFFF);
    return n;
}

const struct nic_driver mtd_driver = { "mtd (Myson MTD8xx)", match, init, send, recv };
