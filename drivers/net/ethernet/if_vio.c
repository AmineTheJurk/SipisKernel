/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pv/if_vio.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 * Copyright (c) 2012 Stefan Fritsch, Alexander Fiveg.
 * Copyright (c) 2010 Minoura Makoto.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/* virtio network device, legacy (transitional) PCI interface */
#include "net.h"

#define DEV_FEATURES 0x00
#define DRV_FEATURES 0x04
#define QUEUE_PFN    0x08
#define QUEUE_SIZE   0x0C
#define QUEUE_SEL    0x0E
#define QUEUE_NOTIFY 0x10
#define STATUS       0x12
#define CONFIG       0x14
#define HDR          10             /* virtio_net_hdr */
#define MAXQ         256

struct vdesc { uint32_t addr, addr_hi, len; uint16_t flags, next; };
struct avail { uint16_t flags, idx, ring[]; };
struct used_elem { uint32_t id, len; };
struct used { uint16_t flags, idx; struct used_elem ring[]; };

struct queue {
    volatile struct vdesc *desc;
    volatile struct avail *avail;
    volatile struct used *used;
    uint16_t size, last_used;
};

static uint32_t io;
static struct queue rxq, txq;

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x1AF4 && d->device == 0x1000;
}

static int setup_queue(struct queue *q, uint16_t index, uint8_t *mem)
{
    outw(io + QUEUE_SEL, index);
    q->size = inw(io + QUEUE_SIZE);
    if (!q->size || q->size > MAXQ)
        return -1;
    q->desc = (void *)mem;
    q->avail = (void *)(mem + 16 * q->size);
    uint32_t used_off = (16 * q->size + 6 + 2 * q->size + 4095) & ~4095u;
    q->used = (void *)(mem + used_off);
    q->last_used = 0;
    q->avail->flags = 1;            /* no interrupts */
    outl(io + QUEUE_PFN, phys(mem) >> 12);
    return 0;
}

static void offer(struct queue *q, uint16_t id)
{
    q->avail->ring[q->avail->idx % q->size] = id;
    barrier();
    q->avail->idx++;
    barrier();
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    io = pci_io_bar(d, 0);
    if (!io)
        return -1;
    outb(io + STATUS, 0);           /* reset */
    outb(io + STATUS, 1 | 2);       /* acknowledge, driver */
    uint32_t features = inl(io + DEV_FEATURES);
    if (!(features & (1 << 5)))     /* device must report a MAC */
        return -1;
    outl(io + DRV_FEATURES, 1 << 5);
    for (int i = 0; i < 6; i++)
        mac[i] = inb(io + CONFIG + i);

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    if (setup_queue(&rxq, 0, nic_ringmem) || setup_queue(&txq, 1, nic_ringmem + 16384))
        return -1;

    int count = rxq.size < NIC_RING ? rxq.size : NIC_RING;
    for (int i = 0; i < count; i++) {
        rxq.desc[i].addr = phys(nic_rxbuf[i]);
        rxq.desc[i].len = NIC_BUFSIZE;
        rxq.desc[i].flags = 2;      /* device writes */
        offer(&rxq, i);
    }
    outb(io + STATUS, 1 | 2 | 4);   /* driver OK */
    outw(io + QUEUE_NOTIFY, 0);
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    memset(nic_txbuf, 0, HDR);
    len = nic_fill_tx(nic_txbuf + HDR, frame, len);
    txq.desc[0].addr = phys(nic_txbuf);
    txq.desc[0].len = HDR + len;
    txq.desc[0].flags = 0;
    offer(&txq, 0);
    outw(io + QUEUE_NOTIFY, 1);
    if (WAIT_FOR(txq.used->idx != txq.last_used, 100))
        return -1;
    txq.last_used++;
    return 0;
}

static int recv(void *frame, uint32_t max)
{
    if (rxq.used->idx == rxq.last_used)
        return 0;
    barrier();
    uint32_t slot = rxq.last_used % rxq.size;
    uint32_t id = rxq.used->ring[slot].id;
    uint32_t len = rxq.used->ring[slot].len;
    int n = 0;
    if (id < NIC_RING) {
        if (len > HDR && len <= NIC_BUFSIZE)
            n = nic_copy(frame, max, nic_rxbuf[id] + HDR, len - HDR);
        offer(&rxq, id);
        outw(io + QUEUE_NOTIFY, 0);
    }
    rxq.last_used++;
    return n;
}

const struct nic_driver vio_driver = { "vio (virtio-net)", match, init, send, recv };
