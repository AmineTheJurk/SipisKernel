/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_wb.c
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
 * $FreeBSD: src/sys/pci/if_wb.c,v 1.26 1999/09/25 17:29:02 wpaul Exp $
 */

/*
 * Winbond fast ethernet PCI NIC driver
 *
 * Supports various cheap network adapters based on the Winbond W89C840F
 * fast ethernet controller chip. This includes adapters manufactured by
 * Winbond itself and some made by Linksys.
 *
 * Written by Bill Paul <wpaul@ctr.columbia.edu>
 * Electrical Engineering Department
 * Columbia University, New York City
 */

/*
 * The Winbond W89C840F chip is a bus master; in some ways it resembles
 * a DEC 'tulip' chip, only not as complicated. Unfortunately, it has
 * one major difference which is that while the registers do many of
 * the same things as a tulip adapter, the offsets are different: where
 * tulip registers are typically spaced 8 bytes apart, the Winbond
 * registers are spaced 4 bytes apart. The receiver filter is also
 * programmed differently.
 * 
 * Like the tulip, the Winbond chip uses small descriptors containing
 * a status word, a control word and 32-bit areas that can either be used
 * to point to two external data blocks, or to point to a single block
 * and another descriptor in a linked list. Descriptors can be grouped
 * together in blocks to form fixed length rings or can be chained
 * together in linked lists. A single packet may be spread out over
 * several descriptors if necessary.
 *
 * For the receive ring, this driver uses a linked list of descriptors,
 * each pointing to a single mbuf cluster buffer, which us large enough
 * to hold an entire packet. The link list is looped back to created a
 * closed ring.
 *
 * For transmission, the driver creates a linked list of 'super descriptors'
 * which each contain several individual descriptors linked together.
 * Each 'super descriptor' contains WB_MAXFRAGS descriptors, which we
 * abuse as fragment pointers. This allows us to use a buffer management
 * scheme very similar to that used in the ThunderLAN and Etherlink XL
 * drivers.
 *
 * Autonegotiation is performed using the external PHY via the MII bus.
 * The sample boards I have all use a Davicom PHY.
 *
 * Note: the author of the Linux driver for the Winbond chip alludes
 * to some sort of flaw in the chip's design that seems to mandate some
 * drastic workaround which significantly impairs transmit performance.
 * I have no idea what he's on about: transmit performance with all
 * three of my test boards seems fine.
 */

#include "net.h"

#define BUSCTL  0x00
#define TXSTART 0x04
#define RXSTART 0x08
#define RXADDR  0x0C
#define TXADDR  0x10
#define ISR     0x14
#define NETCFG  0x18
#define IMR     0x1C
#define SIO     0x24
#define NODE0   0x40

#define OWN     0x80000000u
#define EE_CS   0x0801          /* EEPROM selected, chip select */
#define EE_CLK  0x0002
#define EE_DI   0x0004
#define EE_DO   0x0008
#define RX_ON   0x0002
#define BROAD   0x0020
#define TX_ON   0x2000

struct desc { uint32_t status, ctl, data, next; };

static uint32_t io, rxi, txi;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);

static int match(const struct pci_dev *d)
{
    return (d->vendor == 0x1050 && d->device == 0x0840) ||
           (d->vendor == 0x11F6 && d->device == 0x2011);    /* Compex RL100ATX */
}

static void ee_out(uint32_t v)
{
    outl(io + SIO, v);
    delay_100us();
}

static uint16_t eeprom_read(int addr)
{
    uint16_t word = 0;
    ee_out(EE_CS);
    for (int i = 0x400; i; i >>= 1) {
        uint32_t bit = ((addr | 0x180) & i) ? EE_DI : 0;
        ee_out(EE_CS | bit);
        ee_out(EE_CS | bit | EE_CLK);
        ee_out(EE_CS | bit);
    }
    ee_out(EE_CS);
    for (int i = 0x8000; i; i >>= 1) {
        ee_out(EE_CS | EE_CLK);
        if (inl(io + SIO) & EE_DO)
            word |= i;
        ee_out(EE_CS);
    }
    ee_out(0);
    return word;
}

static void give_rx(uint32_t i)
{
    rx[i].ctl = 0x01000000 | 1536;          /* chained */
    rx[i].data = phys(nic_rxbuf[i]);
    barrier();
    rx[i].status = OWN | 0x0300;
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    outl(io + NETCFG, 0);
    outl(io + BUSCTL, 0);
    outl(io + TXADDR, 0);
    outl(io + RXADDR, 0);
    outl(io + BUSCTL, 0x01);                        /* reset */
    outl(io + BUSCTL, inl(io + BUSCTL) | 0x01);
    if (WAIT_FOR(!(inl(io + BUSCTL) & 0x01), 100))
        return -1;
    delay_ms(1);

    for (int i = 0; i < 3; i++) {
        uint16_t w = eeprom_read(i);
        mac[2 * i] = w & 0xFF;
        mac[2 * i + 1] = w >> 8;
    }
    /* must-be-one, arbitration, 16-long bursts */
    outl(io + BUSCTL, 0x00400000 | 0x02 | 0x1000);
    for (int i = 0; i < 6; i++)
        outb(io + NODE0 + i, mac[i]);

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++) {
        rx[i].next = phys((const void *)&rx[(i + 1) % NIC_RING]);
        give_rx(i);
    }
    for (uint32_t i = 0; i < 4; i++)
        tx[i].next = phys((const void *)&tx[(i + 1) % 4]);
    rxi = txi = 0;

    outl(io + NETCFG, BROAD);
    outl(io + RXADDR, phys((const void *)rx));
    outl(io + IMR, 0);
    outl(io + ISR, 0xFFFFFFFF);
    outl(io + NETCFG, BROAD | RX_ON);
    outl(io + RXSTART, 0xFFFFFFFF);
    outl(io + TXADDR, phys((const void *)tx));
    outl(io + NETCFG, BROAD | RX_ON | TX_ON);
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct desc *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->data = phys(nic_txbuf);
    t->ctl = 0x61000000u | len;             /* first, last, chained */
    barrier();
    t->status = OWN;
    txi = (txi + 1) % 4;
    barrier();
    outl(io + TXSTART, 0xFFFFFFFF);
    return WAIT_FOR(!(t->status & OWN), 100);
}

static int recv(void *frame, uint32_t max)
{
    uint32_t s = rx[rxi].status;
    if (s & OWN)
        return 0;
    barrier();
    uint32_t len = (s >> 16) & 0x3FFF;      /* includes the CRC */
    int n = 0;
    if (!(s & 0x8000) && (s & 0x0100) && len > 4 && len <= 1536)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len - 4);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    outl(io + RXSTART, 0xFFFFFFFF);
    return n;
}

const struct nic_driver wb_driver = { "wb (Winbond W89C840F)", match, init, send, recv };
