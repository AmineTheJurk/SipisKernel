/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/ic/dc.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 * Copyright (c) 1997, 1998, 1999
 *	Bill Paul <wpaul@ee.columbia.edu>.  All rights reserved.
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
 * $FreeBSD: src/sys/pci/if_dc.c,v 1.43 2001/01/19 23:55:07 wpaul Exp $
 */

/* DEC 21x4x "Tulip" */
#include "net.h"

#define BUSCTL  0x00
#define TXSTART 0x08
#define RXSTART 0x10
#define RXADDR  0x18
#define TXADDR  0x20
#define ISR     0x28
#define NETCFG  0x30
#define IMR     0x38
#define SIO     0x48

#define OWN     0x80000000u
#define ENDRING 0x02000000u
#define NTX     4

struct desc { uint32_t status, ctl, buf1, buf2; };

static uint32_t io, rxi, txi;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);
static uint32_t *setup = (void *)(nic_ringmem + 8192);

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x1011 && (d->device == 0x0009 || d->device == 0x0019);
}

/* Bit-banged 93C46 serial ROM */
static void sio(uint32_t v)
{
    outl(io + SIO, 0x4800 | v);
    delay_100us();
}

static void clock_out(int bit)
{
    uint32_t di = bit ? 4 : 0;
    sio(1 | di);
    sio(1 | di | 2);
    sio(1 | di);
}

static uint16_t srom_read(int word)
{
    uint16_t v = 0;
    sio(0);
    sio(1);                             /* chip select */
    clock_out(1);
    clock_out(1);
    clock_out(0);                       /* read command */
    for (int i = 5; i >= 0; i--)
        clock_out((word >> i) & 1);
    for (int i = 0; i < 16; i++) {
        sio(1 | 2);
        v = (v << 1) | ((inl(io + SIO) >> 3) & 1);
        sio(1);
    }
    sio(0);
    return v;
}

static int transmit(const void *buf, uint32_t len, uint32_t flags)
{
    volatile struct desc *t = &tx[txi];
    t->buf1 = phys(buf);
    t->buf2 = 0;
    t->ctl = flags | len | (txi == NTX - 1 ? ENDRING : 0);
    barrier();
    t->status = OWN;
    txi = (txi + 1) % NTX;
    barrier();
    outl(io + TXSTART, 1);
    return WAIT_FOR(!(t->status & OWN), 100);
}

static void give_rx(uint32_t i)
{
    rx[i].buf1 = phys(nic_rxbuf[i]);
    rx[i].buf2 = 0;
    rx[i].ctl = 1600 | (i == NIC_RING - 1 ? ENDRING : 0);
    barrier();
    rx[i].status = OWN;
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    pci_write32(d, 0x40, 0);            /* leave sleep mode */
    outl(io + BUSCTL, 1);               /* reset */
    delay_ms(2);
    outl(io + BUSCTL, 0);
    delay_ms(2);
    outl(io + IMR, 0);

    for (int i = 0; i < 3; i++) {       /* address is at SROM byte 20 */
        uint16_t w = srom_read(10 + i);
        mac[i * 2] = w;
        mac[i * 2 + 1] = w >> 8;
    }

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++)
        give_rx(i);
    rxi = txi = 0;
    outl(io + RXADDR, phys((const void *)rx));
    outl(io + TXADDR, phys((const void *)tx));
    outl(io + NETCFG, 0x00002200);      /* transmitter on, full duplex */

    /* Setup frame: 16 perfect-filter entries, one 16-bit word per longword */
    for (int e = 0; e < 16; e++)
        for (int w = 0; w < 3; w++)
            setup[e * 3 + w] = e == 15 ? 0xFFFF : mac[w * 2] | (mac[w * 2 + 1] << 8);
    if (transmit(setup, 192, 0x08000000))
        return -1;

    outl(io + NETCFG, 0x00002202);      /* receiver on */
    outl(io + RXSTART, 1);
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    len = nic_fill_tx(nic_txbuf, frame, len);
    return transmit(nic_txbuf, len, 0x60000000);    /* first and last */
}

static int recv(void *frame, uint32_t max)
{
    uint32_t s = rx[rxi].status;
    if (s & OWN)
        return 0;
    barrier();
    uint32_t len = (s >> 16) & 0x3FFF;
    int n = 0;
    if (!(s & 0x8000) && (s & 0x300) == 0x300 && len > 4 && len <= 1600)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len - 4);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    outl(io + RXSTART, 1);
    return n;
}

const struct nic_driver dc_driver = { "dc (DEC Tulip)", match, init, send, recv };
