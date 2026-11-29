/*
 * Small polled driver for SipisKernel, based on OpenBSD sys/dev/pci/if_vmx.c
 * (openbsd/src a10059475680). Simplified rewrite, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 * Copyright (c) 2013 Tsubai Masanari
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/* VMware vmxnet3, one queue each way */
#include "net.h"

#define BAR0_IMASK 0x000
#define BAR0_TXH   0x600
#define BAR0_RXH1  0x800
#define VRRS 0x00
#define UVRS 0x08
#define DSL  0x10
#define DSH  0x18
#define CMD  0x20
#define MACL 0x28
#define MACH 0x30

#define CMD_ENABLE     0xCAFE0000u
#define CMD_RESET      0xCAFE0002u
#define CMD_SET_RXMODE 0xCAFE0003u
#define CMD_GET_MACL   0xF00D0003u
#define CMD_GET_MACH   0xF00D0004u

struct txdesc { uint64_t addr; uint32_t word2, word3; };
struct rxdesc { uint64_t addr; uint32_t word2, word3; };
struct compdesc { uint32_t word0, word1, word2, word3; };

struct driver_shared {
    uint32_t magic, pad1, version, guest, revision, upt_version;
    uint64_t upt_features, driver_data, queue_shared;
    uint32_t driver_data_len, queue_shared_len, mtu;
    uint16_t nrxsg_max;
    uint8_t ntxqueue, nrxqueue;
    uint32_t reserved1[4];
    uint8_t automask, nintr, evintr, modlevel[25];
    uint32_t ictrl, reserved2[2];
    uint32_t rxmode;
    uint16_t mcast_tablelen, pad2;
    uint64_t mcast_table;
    uint32_t vlan_filter[4096 / 32];
    struct { uint32_t version, len; uint64_t paddr; } rss, pm, plugin;
    uint32_t event, reserved3[5];
} __attribute__((packed));

struct txq_shared {
    uint32_t npending, intr_threshold;
    uint64_t reserved1, cmd_ring, data_ring, comp_ring, driver_data, reserved2;
    uint32_t cmd_ring_len, data_ring_len, comp_ring_len, driver_data_len;
    uint8_t intr_idx, pad1[7], stopped, pad2[3];
    uint32_t error;
    uint64_t stats[10];
    uint8_t pad3[88];
} __attribute__((packed));

struct rxq_shared {
    uint8_t update_rxhead, pad1[7];
    uint64_t reserved1, cmd_ring[2], comp_ring, driver_data, reserved2;
    uint32_t cmd_ring_len[2], comp_ring_len, driver_data_len;
    uint8_t intr_idx, pad2[7], stopped, pad3[3];
    uint32_t error;
    uint64_t stats[10];
    uint8_t pad4[88];
} __attribute__((packed));

_Static_assert(sizeof(struct driver_shared) == 720, "driver_shared layout");
_Static_assert(sizeof(struct txq_shared) == 256, "txq_shared layout");
_Static_assert(sizeof(struct rxq_shared) == 256, "rxq_shared layout");

#define QS   ((struct txq_shared *)(nic_ringmem))
#define RS   ((struct rxq_shared *)(nic_ringmem + sizeof(struct txq_shared)))
#define DS   ((struct driver_shared *)(nic_ringmem + 1024))
#define TXR  ((volatile struct txdesc *)(nic_ringmem + 4096))
#define TXC  ((volatile struct compdesc *)(nic_ringmem + 4608))
#define RXR1 ((volatile struct rxdesc *)(nic_ringmem + 8192))
#define RXR2 ((volatile struct rxdesc *)(nic_ringmem + 8704))
#define RXC  ((volatile struct compdesc *)(nic_ringmem + 9216))   /* 64 entries */

static uint32_t bar0, bar1;
static uint32_t txi, txci, rxci, txgen, txcgen, rxcgen;
static uint8_t rxgen[NIC_RING];

static int match(const struct pci_dev *d)
{
    return d->vendor == 0x15AD && d->device == 0x07B0;
}

static uint32_t command(uint32_t c)
{
    mmio_w32(bar1 + CMD, c);
    return mmio_r32(bar1 + CMD);
}

static void give_rx(uint32_t i)
{
    RXR1[i].addr = phys(nic_rxbuf[i]);
    barrier();
    RXR1[i].word2 = 1600 | ((uint32_t)rxgen[i] << 31);
}

static int init(const struct pci_dev *d, uint8_t mac[6])
{
    bar0 = pci_mem_bar(d, 0);
    bar1 = pci_mem_bar(d, 1);
    if (!bar0 || !bar1)
        return -1;
    mmio_w32(bar1 + CMD, CMD_RESET);
    if (!(mmio_r32(bar1 + VRRS) & 1) || !(mmio_r32(bar1 + UVRS) & 1))
        return -1;
    mmio_w32(bar1 + VRRS, 1);
    mmio_w32(bar1 + UVRS, 1);

    uint32_t lo = command(CMD_GET_MACL), hi = command(CMD_GET_MACH);
    for (int i = 0; i < 4; i++)
        mac[i] = lo >> (8 * i);
    mac[4] = hi;
    mac[5] = hi >> 8;
    mmio_w32(bar1 + MACL, lo);
    mmio_w32(bar1 + MACH, hi);

    memset(nic_ringmem, 0, sizeof(nic_ringmem));
    txi = txci = rxci = 0;
    txgen = txcgen = rxcgen = 1;
    for (uint32_t i = 0; i < NIC_RING; i++) {
        rxgen[i] = 1;
        give_rx(i);
        RXR2[i].word2 = 1u << 14;       /* body buffers, left unowned */
    }

    QS->cmd_ring = phys((const void *)TXR);
    QS->comp_ring = phys((const void *)TXC);
    QS->cmd_ring_len = NIC_RING;
    QS->comp_ring_len = NIC_RING;
    QS->driver_data = ~0ULL;
    RS->cmd_ring[0] = phys((const void *)RXR1);
    RS->cmd_ring[1] = phys((const void *)RXR2);
    RS->comp_ring = phys((const void *)RXC);
    RS->cmd_ring_len[0] = NIC_RING;
    RS->cmd_ring_len[1] = NIC_RING;
    RS->comp_ring_len = NIC_RING * 2;
    RS->driver_data = ~0ULL;

    DS->magic = 0xBABEFEE1;
    DS->version = 0x00010000;
    DS->guest = 0x10 | 0x01;            /* FreeBSD-like, 32-bit */
    DS->revision = 1;
    DS->upt_version = 1;
    DS->driver_data = ~0ULL;
    DS->queue_shared = phys(QS);
    DS->queue_shared_len = sizeof(struct txq_shared) + sizeof(struct rxq_shared);
    DS->mtu = 1500;
    DS->nrxsg_max = 1;
    DS->ntxqueue = 1;
    DS->nrxqueue = 1;
    DS->automask = 1;
    DS->nintr = 1;
    DS->ictrl = 1;                      /* all interrupts disabled */
    DS->rxmode = 0x01 | 0x04;           /* unicast, broadcast */

    barrier();
    mmio_w32(bar1 + DSL, phys(DS));
    mmio_w32(bar1 + DSH, 0);
    if (command(CMD_ENABLE) != 0)
        return -1;
    mmio_w32(bar0 + BAR0_IMASK, 1);
    mmio_w32(bar0 + BAR0_RXH1, 0);
    mmio_w32(bar1 + CMD, CMD_SET_RXMODE);
    return 0;
}

static int send(const void *frame, uint32_t len)
{
    len = nic_fill_tx(nic_txbuf, frame, len);
    TXR[txi].addr = phys(nic_txbuf);
    TXR[txi].word3 = 0x1000 | 0x2000;   /* end of packet, report completion */
    barrier();
    TXR[txi].word2 = len | (txgen << 14);
    if (++txi == NIC_RING) {
        txi = 0;
        txgen ^= 1;
    }
    barrier();
    mmio_w32(bar0 + BAR0_TXH, txi);
    if (WAIT_FOR((TXC[txci].word3 >> 31) == txcgen, 100))
        return -1;
    if (++txci == NIC_RING) {
        txci = 0;
        txcgen ^= 1;
    }
    return 0;
}

static int recv(void *frame, uint32_t max)
{
    if ((RXC[rxci].word3 >> 31) != rxcgen)
        return 0;
    barrier();
    uint32_t w0 = RXC[rxci].word0, w2 = RXC[rxci].word2;
    uint32_t idx = w0 & 0x0FFF, len = w2 & 0x3FFF;
    int n = 0;
    if (idx < NIC_RING) {
        if ((w0 & 0xC000) == 0xC000 && !(w2 & 0x4000) && len <= 1600)
            n = nic_copy(frame, max, nic_rxbuf[idx], len);
        rxgen[idx] ^= 1;
        give_rx(idx);
        if (RS->update_rxhead)
            mmio_w32(bar0 + BAR0_RXH1, idx);
    }
    if (++rxci == NIC_RING * 2) {
        rxci = 0;
        rxcgen ^= 1;
    }
    return n;
}

const struct nic_driver vmx_driver = { "vmx (VMware vmxnet3)", match, init, send, recv };
