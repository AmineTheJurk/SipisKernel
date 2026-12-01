/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_sis.c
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
 * $FreeBSD: src/sys/pci/if_sis.c,v 1.30 2001/02/06 10:11:47 phk Exp $
 */

/*
 * SiS 900/SiS 7016 fast ethernet PCI NIC driver. Datasheets are
 * available from http://www.sis.com.tw.
 *
 * This driver also supports the NatSemi DP83815. Datasheets are
 * available from http://www.national.com.
 *
 * Written by Bill Paul <wpaul@ee.columbia.edu>
 * Electrical Engineering Department
 * Columbia University, New York City
 */

/*
 * The SiS 900 is a fairly simple chip. It uses bus master DMA with
 * simple TX and RX descriptors of 3 longwords in size. The receiver
 * has a single perfect filter entry for the station address and a
 * 128-bit multicast hash table. The SiS 900 has a built-in MII-based
 * transceiver while the 7016 requires an external transceiver chip.
 * Both chips offer the standard bit-bang MII interface as well as
 * an enhanced PHY interface which simplifies accessing MII registers.
 *
 * The only downside to this chipset is that RX descriptors must be
 * longword aligned.
 */

#include "net.h"

#define CSR         0x00
#define EECTL       0x08
#define IMR         0x14
#define IER         0x18
#define TXLIST      0x20
#define TXCFG       0x24
#define RXLIST      0x30
#define RXCFG       0x34
#define RXFILT      0x48
#define RXFILT_DATA 0x4C
#define NS_SRR      0x58

#define OWN     0x80000000u
#define PKT_OK  0x08000000u
#define EE_DIN  0x01
#define EE_DOUT 0x02
#define EE_CLK  0x04
#define EE_CSEL 0x08

struct desc { uint32_t next, cmdsts, ptr; };

static uint32_t io, rxi, txi;
static int is_ns;
static volatile struct desc *rx = (void *)nic_ringmem;
static volatile struct desc *tx = (void *)(nic_ringmem + 4096);

static int match(const struct pci_dev *d)
{
    return (d->vendor == 0x1039 && (d->device == 0x0900 || d->device == 0x7016)) ||
           (d->vendor == 0x100B && d->device == 0x0020);       /* DP83815 */
}

static void ee_out(uint32_t v)
{
    outl(io + EECTL, v);
    delay_100us();
}

/* Bit-banged serial EEPROM: 9-bit read command, 16 data bits. */
static uint16_t eeprom_read(int addr)
{
    uint16_t word = 0;
    ee_out(0);
    ee_out(EE_CSEL);
    for (int i = 0x400; i; i >>= 1) {
        uint32_t bit = ((addr | 0x180) & i) ? EE_DIN : 0;
        ee_out(EE_CSEL | bit);
        ee_out(EE_CSEL | bit | EE_CLK);
        ee_out(EE_CSEL | bit);
    }
    for (int i = 0x8000; i; i >>= 1) {
        ee_out(EE_CSEL | EE_CLK);
        if (inl(io + EECTL) & EE_DOUT)
            word |= i;
        ee_out(EE_CSEL);
    }
    ee_out(0);
    return word;
}

static uint16_t reverse16(uint16_t v)
{
    uint16_t r = 0;
    for (int i = 0; i < 16; i++)
        r |= ((v >> i) & 1) << (15 - i);
    return r;
}

static void put_mac(uint8_t *mac, const uint16_t w[3])
{
    for (int i = 0; i < 3; i++) {
        mac[2 * i] = w[i] & 0xFF;
        mac[2 * i + 1] = w[i] >> 8;
    }
}

static int read_mac(const struct pci_dev *d, uint8_t mac[6])
{
    uint16_t w[3];

    if (is_ns) {
        /* stored shifted by one bit and bit-reversed */
        uint16_t t[4];
        for (int i = 0; i < 4; i++)
            t[i] = eeprom_read(6 + i);
        for (int i = 0; i < 3; i++)
            w[i] = reverse16((uint16_t)((t[i + 1] >> 1) | (t[i] << 15)));
    } else if (d->revision == 0x81 || d->revision == 0x82) {
        return -1;          /* 630E/630S keep it in CMOS: not supported */
    } else if (d->revision == 0x90 || d->revision == 0x83 || d->revision == 0x84) {
        /* 635 and later 630: reload it into the receive filter */
        uint32_t csr = inl(io + CSR);
        outl(io + CSR, csr | 0x400);
        outl(io + CSR, 0);
        for (int i = 0; i < 3; i++) {
            outl(io + RXFILT, (uint32_t)i << 16);
            w[i] = inl(io + RXFILT_DATA) & 0xFFFF;
        }
        outl(io + CSR, csr);
    } else {
        int shared = d->revision == 0x91;   /* 96x: ask for the EEPROM first */
        if (shared) {
            outl(io + EECTL, 0x400);
            if (WAIT_FOR(inl(io + EECTL) & 0x100, 200))
                return -1;
        }
        for (int i = 0; i < 3; i++)
            w[i] = eeprom_read(8 + i);
        if (shared)
            outl(io + EECTL, 0x200);
    }
    put_mac(mac, w);
    return 0;
}

static void give_rx(uint32_t i)
{
    rx[i].ptr = phys(nic_rxbuf[i]);
    barrier();
    rx[i].cmdsts = 1536;            /* OWN clear: the card may fill it */
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    is_ns = d->vendor == 0x100B;
    outl(io + IER, 0);
    outl(io + CSR, 0x100);          /* reset */
    if (WAIT_FOR(!(inl(io + CSR) & 0x100), 100))
        return -1;
    delay_ms(1);
    if (read_mac(d, mac))
        return -1;

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    for (uint32_t i = 0; i < NIC_RING; i++) {
        rx[i].next = phys((const void *)&rx[(i + 1) % NIC_RING]);
        give_rx(i);
    }
    for (uint32_t i = 0; i < 4; i++)
        tx[i].next = phys((const void *)&tx[(i + 1) % 4]);
    rxi = txi = 0;

    /* station address: filter words 0-2 (byte offsets 0, 2, 4 on NatSemi) */
    for (int i = 0; i < 3; i++) {
        outl(io + RXFILT, is_ns ? (uint32_t)i * 2 : (uint32_t)i << 16);
        outl(io + RXFILT_DATA, mac[2 * i] | (mac[2 * i + 1] << 8));
    }
    /* enable, broadcast; NatSemi also needs "perfect match" and ARP */
    outl(io + RXFILT, is_ns ? 0xC8400000u : 0xC0000000u);

    outl(io + RXLIST, phys((const void *)rx));
    outl(io + TXLIST, phys((const void *)tx));
    outl(io + RXCFG, 0x08500010);   /* 64-byte bursts, accept jabber */
    outl(io + TXCFG, 0x1050022F);   /* 64-byte bursts, auto pad */
    outl(io + IMR, 0);
    outl(io + CSR, 0x05);           /* receiver and transmitter on */
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    volatile struct desc *t = &tx[txi];
    len = nic_fill_tx(nic_txbuf, frame, len);
    t->ptr = phys(nic_txbuf);
    barrier();
    t->cmdsts = OWN | len;
    txi = (txi + 1) % 4;
    barrier();
    outl(io + CSR, 0x01);
    return WAIT_FOR(!(t->cmdsts & OWN), 100);
}

static int recv(void *frame, uint32_t max)
{
    uint32_t s = rx[rxi].cmdsts;
    if (!(s & OWN))
        return 0;
    barrier();
    uint32_t len = s & 0xFFF;           /* includes the CRC */
    int n = 0;
    if ((s & PKT_OK) && len > 4 && len <= 1536)
        n = nic_copy(frame, max, nic_rxbuf[rxi], len - 4);
    give_rx(rxi);
    rxi = (rxi + 1) % NIC_RING;
    outl(io + CSR, 0x04);
    return n;
}

const struct nic_driver sis_driver = { "sis (SiS 900 / NS DP83815)", match, init, send, recv };
