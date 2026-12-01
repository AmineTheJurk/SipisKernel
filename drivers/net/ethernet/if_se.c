/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_se.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*-
 * Copyright (c) 2009, 2010 Christopher Zimmermann <madroach@zakweb.de>
 * Copyright (c) 2008, 2009, 2010 Nikolay Denev <ndenev@gmail.com>
 * Copyright (c) 2007, 2008 Alexander Pohoyda <alexander.pohoyda@gmx.net>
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
 * THIS SOFTWARE IS PROVIDED BY Bill Paul AND CONTRIBUTORS ``AS IS''
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
 * PARTICULAR PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL AUTHORS OR
 * THE VOICES IN THEIR HEADS BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 * (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
 * STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED
 * OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * SiS 190/191 PCI Ethernet NIC driver.
 *
 * Adapted to SiS 190 NIC by Alexander Pohoyda based on the original
 * SiS 900 driver by Bill Paul, using SiS 190/191 Solaris driver by
 * Masayuki Murayama and SiS 190/191 GNU/Linux driver by K.M. Liu
 * <kmliu@sis.com>.  Thanks to Pyun YongHyeon <pyunyh@gmail.com> for
 * review and very useful comments.
 *
 * Ported to OpenBSD by Christopher Zimmermann 2009/10
 *
 * Adapted to SiS 191 NIC by Nikolay Denev with further ideas from the
 * Linux and Solaris drivers.
 */

#include "net.h"

#define TX_CTL      0x00
#define TX_DESC     0x04
#define RX_CTL      0x10
#define RX_DESC     0x14
#define INTSTATUS   0x20
#define INTMASK     0x24
#define INTCONTROL  0x28
#define ROMIF       0x3C
#define GMIICTL     0x44
#define TXMACCTL    0x50
#define RXMACCTL    0x60
#define RXMACADDR   0x62
#define RXHASH      0x68
#define RXHASH2     0x6C
#define RXWOL       0x70
#define RXWOLDATA   0x74
#define RXMPS       0x78

#define OWN      0x80000000u
#define RING_END 0x80000000u
#define RX_PAD   10

struct desc { uint32_t sts_size, cmdsts, ptr, flags; };

static uint32_t base, rxi, txi;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x1039 && (d->device == 0x0190 || d->device == 0x0191);
}

static void wr(uint32_t reg, uint32_t v) { mmio_w32(base + reg, v); }
static uint32_t rd(uint32_t reg) { return mmio_r32(base + reg); }

static uint16_t eeprom_read(uint32_t offset)
{
    wr(ROMIF, 0x80 | 0x200 | (offset << 10));       /* request, read */
    delay_ms(1);
    if (WAIT_FOR(!(rd(ROMIF) & 0x80), 100))
        return 0xFFFF;
    return rd(ROMIF) >> 16;
}

/* The SiS 190 keeps its address in CMOS, behind the SiS ISA bridge. */
static int mac_from_cmos(uint8_t mac[6])
{
    struct pci_dev b;
    uint32_t cursor = 0;
    while (pci_next(&b, &cursor)) {
        if (b.vendor != 0x1039 ||
            (b.device != 0x0965 && b.device != 0x0966 && b.device != 0x0968))
            continue;
        uint32_t reg = pci_read32(&b, 0x48);
        pci_write32(&b, 0x48, reg & ~0x02u);
        delay_100us();
        for (int i = 0; i < 6; i++) {
            outb(0x78, 0x09 + i);
            mac[i] = inb(0x79);
        }
        pci_write32(&b, 0x48, reg);
        return 0;
    }
    return -1;
}

static void give_rx(uint32_t i)
{
    rx[i].sts_size = 0;
    rx[i].ptr = phys(nic_rxbuf[i]);
    rx[i].flags = 2040 | (i == NIC_RING - 1 ? RING_END : 0);
    barrier();
    rx[i].cmdsts = OWN | 0x40000000;
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    base = pci_mem_bar(d, 0);
    if (!base)
        return -1;
    wr(INTMASK, 0);
    wr(INTSTATUS, 0xFFFFFFFF);
    wr(INTCONTROL, 0x8000);                         /* reset */
    (void)rd(INTCONTROL);
    delay_100us();
    wr(INTCONTROL, 0);
    wr(TX_CTL, 0x1A00);
    wr(RX_CTL, 0x1A00);
    wr(INTMASK, 0);
    wr(INTSTATUS, 0xFFFFFFFF);
    wr(GMIICTL, 0);

    if (d->device == 0x0190) {
        if (mac_from_cmos(mac))
            return -1;
    } else {
        uint16_t sig = eeprom_read(0);
        if (sig == 0 || sig == 0xFFFF)
            return -1;
        for (int i = 0; i < 3; i++) {
            uint16_t w = eeprom_read(3 + i);
            mac[2 * i] = w & 0xFF;
            mac[2 * i + 1] = w >> 8;
        }
    }

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++)
        give_rx(i);
    rxi = txi = 0;

    wr(TX_DESC, phys((const void *)tx));
    wr(RX_DESC, phys((const void *)rx));
    wr(TXMACCTL, 0x60);
    wr(RXWOL, 0);
    wr(RXWOLDATA, 0);
    mmio_w16(base + RXMPS, 1518 + 4 + RX_PAD);
    for (int i = 0; i < 6; i++)
        mmio_w8(base + RXMACADDR + i, mac[i]);
    wr(RXHASH, 0);
    wr(RXHASH2, 0);
    /* broadcast, our address; pad, strip the CRC */
    mmio_w16(base + RXMACCTL, 0x0800 | 0x0200 | 0x0010 | 0x0004);
    wr(INTSTATUS, 0xFFFFFFFF);
    wr(TX_CTL, 0x1A00 | 0x01);
    wr(RX_CTL, 0x1A00 | 0x000C | 0x10 | 0x01);
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct desc *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->sts_size = len;
    t->ptr = phys(nic_txbuf);
    t->flags = len | (txi == 3 ? RING_END : 0);
    barrier();
    /* own, interrupt, defer, add CRC, pad, burst */
    t->cmdsts = OWN | 0x40000000 | 0x00200000 | 0x00020000 | 0x00010000 | 0x00800000;
    txi = (txi + 1) % 4;
    barrier();
    wr(TX_CTL, 0x1A00 | 0x01 | 0x10);               /* poll */
    return WAIT_FOR(!(t->cmdsts & OWN), 100);
}

static int recv(void *frame, uint32_t max)
{
    if (rx[rxi].cmdsts & OWN)
        return 0;
    barrier();
    uint32_t s = rx[rxi].sts_size;
    uint32_t len = s & 0xFFFF;
    int n = 0;
    /* CRC good, no error bits, one descriptor */
    if ((s & 0x00010000) && !(s & 0x00FE0000) &&
        ((s >> 24) & 0x3F) == 1 && len > RX_PAD && len <= 2040)
        n = nic_copy(frame, max, nic_rxbuf[rxi] + RX_PAD, len - RX_PAD);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    wr(RX_CTL, 0x1A00 | 0x000C | 0x10 | 0x01);
    return n;
}

const struct nic_driver se_driver = { "se (SiS 190/191)", match, init, send, recv };
