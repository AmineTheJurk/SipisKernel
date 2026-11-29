/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/ic/fxp.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 * Copyright (c) 1995, David Greenman
 * All rights reserved.
 *
 * Modifications to support NetBSD:
 * Copyright (c) 1997 Jason R. Thorpe.  All rights reserved.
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
 *	Id: if_fxp.c,v 1.55 1998/08/04 08:53:12 dg Exp
 */

/* Intel PRO/100 (8255x), simple memory mode */
#include "net.h"

#define SCB_COMMAND 2
#define SCB_GENERAL 4
#define PORT        8
#define EEPROM      14

#define CB_C  0x8000
#define CB_EL 0x8000

struct cb_hdr { uint16_t status, command; uint32_t link; };
struct cb_tx {
    struct cb_hdr h;
    uint32_t tbd_array;
    uint16_t byte_count;
    uint8_t threshold, tbd_number;
    uint8_t data[NIC_FRAMEMAX];
};
struct rfa {
    uint16_t status, control;
    uint32_t link, rbd;
    uint16_t actual, size;
    uint8_t data[1600];
};

static const uint8_t config_template[22] = {
    0x16, 0x08, 0x00, 0x00, 0x00, 0x80, 0xb2, 0x03, 0x01, 0x00, 0x26,
    0x00, 0x60, 0x00, 0xf2, 0x48, 0x00, 0x40, 0xf3, 0x00, 0x3f, 0x05
};

static uint32_t io, rxi;

static struct rfa *rfa_at(uint32_t i) { return (struct rfa *)nic_rxbuf[i]; }

static int match(const struct pci_dev *d)
{
    static const uint16_t ids[] = { 0x1029, 0x1030, 0x1209, 0x1229, 0x2449 };
    for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
        if (d->vendor == 0x8086 && d->device == ids[i])
            return 1;
    return 0;
}

static int scb_command(uint8_t cmd, uint32_t arg)
{
    if (WAIT_FOR(inb(io + SCB_COMMAND) == 0, 100))
        return -1;
    outl(io + SCB_GENERAL, arg);
    barrier();
    outb(io + SCB_COMMAND, cmd);
    return 0;
}

/* Run one command block and wait for it to complete. */
static int run_cb(struct cb_hdr *cb, uint16_t command)
{
    cb->status = 0;
    cb->command = command | CB_EL;
    cb->link = 0xFFFFFFFF;
    barrier();
    if (scb_command(0x10, phys(cb)))                /* CU start */
        return -1;
    return WAIT_FOR(*(volatile uint16_t *)&cb->status & CB_C, 100);
}

static void eeprom_set(uint16_t v)
{
    outw(io + EEPROM, v);
    delay_100us();
}

static void eeprom_bit(int bit)
{
    uint16_t v = 0x02 | (bit ? 0x04 : 0);           /* CS, data in */
    eeprom_set(v);
    eeprom_set(v | 0x01);                           /* clock */
    eeprom_set(v);
}

static uint16_t eeprom_read(int word)
{
    static int abits = 8;
    uint16_t v = 0;
    eeprom_set(0x02);
    eeprom_bit(1);
    eeprom_bit(1);
    eeprom_bit(0);
    for (int i = abits - 1; i >= 0; i--) {
        eeprom_bit((word >> i) & 1);
        if (word == 0 && !(inw(io + EEPROM) & 0x08)) {
            abits -= i;                             /* learn the address width */
            break;
        }
    }
    for (int i = 0; i < 16; i++) {
        eeprom_set(0x03);
        v = (v << 1) | ((inw(io + EEPROM) >> 3) & 1);
        eeprom_set(0x02);
    }
    eeprom_set(0);
    return v;
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 1);
    if (!io)
        return -1;
    outl(io + PORT, 0);                             /* software reset */
    delay_ms(10);

    for (int i = 0; i < 3; i++) {
        uint16_t w = eeprom_read(i);
        mac[i * 2] = w;
        mac[i * 2 + 1] = w >> 8;
    }

    if (scb_command(0x60, 0) || scb_command(0x06, 0))   /* CU and RU base */
        return -1;

    struct cb_hdr *cb = (struct cb_hdr *)nic_ringmem;
    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    memcpy(cb + 1, config_template, sizeof(config_template));
    if (run_cb(cb, 0x0002))                         /* configure */
        return -1;
    memcpy(cb + 1, mac, 6);
    if (run_cb(cb, 0x0001))                         /* set address */
        return -1;

    for (uint32_t i = 0; i < NIC_RING; i++) {
        struct rfa *r = rfa_at(i);
        r->status = 0;
        r->control = i == NIC_RING - 1 ? CB_EL : 0;
        r->link = phys(rfa_at((i + 1) % NIC_RING));
        r->rbd = 0xFFFFFFFF;
        r->actual = 0;
        r->size = sizeof(r->data);
    }
    rxi = 0;
    barrier();
    return scb_command(0x01, phys(rfa_at(0)));      /* RU start */
}

static int send(const void *frame, uint32_t len)
{
    struct cb_tx *t = (struct cb_tx *)(nic_ringmem + 4096);
    len = nic_fill_tx(t->data, frame, len);
    t->tbd_array = 0xFFFFFFFF;
    t->byte_count = len | 0x8000;
    t->threshold = 0xE0;
    t->tbd_number = 0;
    return run_cb(&t->h, 0x0004);
}

static int recv(void *frame, uint32_t max)
{
    volatile struct rfa *r = rfa_at(rxi);
    if (!(r->status & CB_C))
        return 0;
    barrier();
    uint32_t len = r->actual & 0x3FFF;
    int n = 0;
    if ((r->status & 0x2000) && len <= sizeof(r->data))
        n = nic_copy(frame, max, rfa_at(rxi)->data, len);

    /* This buffer becomes the new end of the list. */
    r->status = 0;
    r->actual = 0;
    r->control = CB_EL;
    barrier();
    rfa_at((rxi + NIC_RING - 1) % NIC_RING)->control = 0;
    rxi = (rxi + 1) % NIC_RING;

    if ((inb(io) & 0x3C) != 0x10)                   /* receive unit not ready */
        scb_command(0x01, phys(rfa_at(rxi)));
    return n;
}

const struct nic_driver fxp_driver = { "fxp (Intel PRO/100)", match, init, send, recv };
