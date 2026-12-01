/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_ste.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 * Copyright (c) 1997, 1998, 1999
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
 * $FreeBSD: src/sys/pci/if_ste.c,v 1.14 1999/12/07 20:14:42 wpaul Exp $
 */

#include "net.h"

#define DMACTL       0x00
#define TXLIST       0x04
#define TXPOLL       0x0A
#define RXLIST       0x10
#define RXPOLL       0x16
#define ASICCTL      0x30
#define EE_DATA      0x34
#define EE_CTL       0x36
#define TXTHRESH     0x3C
#define TXSTATUS     0x46
#define IMR          0x4C
#define ISR          0x4E
#define MACCTL0      0x50
#define MACCTL1      0x52
#define PAR0         0x54
#define MAXLEN       0x5A
#define RXMODE       0x5C

#define RXDMA_STALL   0x0100
#define RXDMA_UNSTALL 0x0200
#define TXDMA_STALL   0x0400
#define TXDMA_UNSTALL 0x0800
#define HALTING       0x8000
#define DMADONE_TX    0x00010000
#define DMADONE_RX    0x00008000
#define FRAME_ERR     0x00004000
#define LAST          0x80000000u

struct desc { uint32_t next, status, addr, len; };

static uint32_t io, rxi, txi;
static int tx_started;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);

static int match(const struct pci_dev *d)
{
    return (d->vendor == 0x1186 && d->device == 0x1002) ||
           (d->vendor == 0x13F0 && (d->device == 0x0200 || d->device == 0x0201));
}

static void dma_command(uint32_t bits)
{
    outl(io + DMACTL, inl(io + DMACTL) | bits);
    WAIT_FOR(!(inl(io + DMACTL) & HALTING), 100);
}

static int eeprom_wait(void)
{
    delay_ms(1);
    return WAIT_FOR(!(inw(io + EE_CTL) & 0x1000), 100);
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    outl(io + ASICCTL, inl(io + ASICCTL) | 0x01FF0000);  /* reset everything */
    delay_ms(100);
    if (WAIT_FOR(!(inl(io + ASICCTL) & 0x04000000), 100))
        return -1;

    for (int i = 0; i < 3; i++) {
        if (eeprom_wait())
            return -1;
        outw(io + EE_CTL, 0x0200 | (0x10 + i));     /* read */
        if (eeprom_wait())
            return -1;
        uint16_t w = inw(io + EE_DATA);
        mac[2 * i] = w & 0xFF;
        mac[2 * i + 1] = w >> 8;
    }
    for (int i = 0; i < 6; i++)
        outb(io + PAR0 + i, mac[i]);

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++) {
        rx[i].next = phys((const void *)&rx[(i + 1) % NIC_RING]);
        rx[i].addr = phys(nic_rxbuf[i]);
        rx[i].len = LAST | 1536;
    }
    rxi = txi = 0;
    tx_started = 0;

    outb(io + 0x08, 1514 >> 8);                     /* tx DMA burst */
    outw(io + TXTHRESH, 0x1FFC);                    /* store and forward */
    outb(io + 0x5D, 1514 >> 4);                     /* tx reclaim */
    outb(io + RXMODE, 0x05);                        /* unicast, broadcast */

    dma_command(RXDMA_STALL);
    outl(io + RXLIST, phys((const void *)rx));
    outb(io + RXPOLL, 64);
    dma_command(RXDMA_UNSTALL);
    outb(io + TXPOLL, 0);
    dma_command(TXDMA_STALL);
    outl(io + TXLIST, 0);
    dma_command(TXDMA_UNSTALL);

    outw(io + MAXLEN, 1522);
    outw(io + IMR, 0);
    outw(io + ISR, 0xFFFF);
    outw(io + MACCTL0, 0);
    outw(io + MACCTL1, 0x0900);                     /* tx and rx enable */
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct desc *t = &tx[txi], *prev = &tx[(txi + 3) % 4];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->next = 0;
    t->addr = phys(nic_txbuf);
    t->len = LAST | len;
    t->status = 0x80000001u;                        /* DMA interrupt, no align */
    barrier();
    if (!tx_started) {
        dma_command(TXDMA_STALL);
        outl(io + TXLIST, phys((const void *)t));
        outb(io + TXPOLL, 64);
        dma_command(TXDMA_UNSTALL);
        tx_started = 1;
    } else {
        prev->next = phys((const void *)t);
    }
    txi = (txi + 1) % 4;
    int r = WAIT_FOR(t->status & DMADONE_TX, 100);
    for (int i = 0; i < 32 && (inb(io + TXSTATUS) & 0x80); i++)
        outb(io + TXSTATUS, inb(io + TXSTATUS));    /* pop completion */
    return r;
}

static int recv(void *frame, uint32_t max)
{
    uint32_t s = rx[rxi].status;
    if (!(s & DMADONE_RX))
        return 0;
    barrier();
    uint32_t len = s & 0x1FFF;
    int n = 0;
    if (!(s & FRAME_ERR) && len && len <= 1536)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len);
    rx[rxi].status = 0;
    rxi = (rxi + 1) % NIC_RING;
    outl(io + DMACTL, inl(io + DMACTL) | RXDMA_UNSTALL);
    return n;
}

const struct nic_driver ste_driver = { "ste (Sundance ST201)", match, init, send, recv };
