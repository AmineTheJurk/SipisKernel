/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/ic/rtl81x9.c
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
 */

/* Realtek 8139, original ring-buffer mode */
#include "net.h"

#define TSD0    0x10
#define TSAD0   0x20
#define RBSTART 0x30
#define CMD     0x37
#define CAPR    0x38
#define IMR     0x3C
#define TCR     0x40
#define RCR     0x44
#define CONFIG1 0x52
#define RXLEN   8192

static uint32_t io, rxoff, txi;
static uint8_t rxring[RXLEN + 16 + 2048] __attribute__((aligned(16)));

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x10EC && d->device == 0x8139;
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    outb(io + CONFIG1, 0);                      /* wake up */
    outb(io + CMD, 0x10);                       /* reset */
    if (WAIT_FOR(!(inb(io + CMD) & 0x10), 100))
        return -1;
    for (int i = 0; i < 6; i++)
        mac[i] = inb(io + i);
    rxoff = txi = 0;
    outw(io + IMR, 0);
    outl(io + RBSTART, phys(rxring));
    outb(io + CMD, 0x0C);                       /* receiver and transmitter on */
    outl(io + TCR, 0x03000700);
    outl(io + RCR, 0x0000E78A);                 /* own MAC, broadcast, WRAP */
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    uint32_t slot = txi;
    txi = (txi + 1) & 3;
    len = nic_fill_tx(nic_txbuf, frame, len);
    barrier();
    outl(io + TSAD0 + slot * 4, phys(nic_txbuf));
    outl(io + TSD0 + slot * 4, len);            /* clearing OWN starts it */
    return WAIT_FOR(inl(io + TSD0 + slot * 4) & 0x8000, 100);
}

static int recv(void *frame, uint32_t max)
{
    if (inb(io + CMD) & 0x01)                   /* buffer empty */
        return 0;
    barrier();
    const uint8_t *p = rxring + rxoff;
    uint16_t status = p[0] | (p[1] << 8);
    uint16_t len = p[2] | (p[3] << 8);          /* includes the CRC */
    if (!(status & 1) || len < 8 || len > 1522) {
        outb(io + CMD, 0x04);                   /* restart the receiver */
        rxoff = 0;
        outl(io + RBSTART, phys(rxring));
        outb(io + CMD, 0x0C);
        outl(io + RCR, 0x0000E78A);
        return 0;
    }
    int n = nic_copy(frame, max, p + 4, len - 4);
    rxoff = ((rxoff + len + 4 + 3) & ~3u) % RXLEN;
    outw(io + CAPR, (uint16_t)(rxoff - 16));
    return n;
}

const struct nic_driver rl_driver = { "rl (Realtek 8139)", match, init, send, recv };
