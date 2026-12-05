/*
 * Small polled virtio-gpu (2D) driver for SipisKernel, based on OpenBSD
 * sys/dev/pv/viogpu.c and viogpu.h (openbsd/src a10059475680). Simplified
 * rewrite for the modern virtio PCI interface, not the full driver.
 * The original copyright and licence notices follow.
 */

/*
 * Copyright (c) 2021-2023 joshua stein <jcs@openbsd.org>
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

/*
 * Virtio GPU Device (command layouts, from viogpu.h)
 *
 * Copyright Red Hat, Inc. 2013-2014
 *
 * Authors:
 *     Dave Airlie <airlied@redhat.com>
 *     Gerd Hoffmann <kraxel@redhat.com>
 *
 * This header is BSD licensed so anyone can use the definitions
 * to implement compatible drivers/servers:
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. Neither the name of IBM nor the names of its contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
 * FOR A PARTICULAR PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL IBM OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF
 * USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 * ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT
 * OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

/* virtio-gpu, 2D only: one resource shown on scanout 0 and re-sent on flush */
#include "drivers.h"
#include "kernel.h"
#include "pcilite.h"

#define W 800
#define H 600

#define CMD_RESOURCE_CREATE_2D     0x0101
#define CMD_SET_SCANOUT            0x0103
#define CMD_RESOURCE_FLUSH         0x0104
#define CMD_TRANSFER_TO_HOST_2D    0x0105
#define CMD_RESOURCE_ATTACH_BACKING 0x0106
#define RESP_OK_NODATA             0x1100
#define FORMAT_B8G8R8X8            2

#define QSIZE 8

struct hdr { uint32_t type, flags; uint64_t fence; uint32_t ctx, pad; } __attribute__((packed));
struct rect { uint32_t x, y, w, h; } __attribute__((packed));
struct vdesc { uint64_t addr; uint32_t len; uint16_t flags, next; } __attribute__((packed));

static uint8_t fb_mem[W * H * 4] __attribute__((aligned(4096)));
static uint8_t queue_mem[8192] __attribute__((aligned(4096)));
static uint8_t cmd[256] __attribute__((aligned(16)));
static uint8_t resp[64] __attribute__((aligned(16)));

static volatile uint8_t *common;
static volatile uint16_t *notify;
static volatile struct vdesc *desc;
static volatile uint16_t *avail;      /* flags, idx, ring[] */
static volatile uint16_t *used;       /* flags, idx, ring[] */
static uint16_t last_used;
static int ready;

static void wr32(uint32_t off, uint32_t v) { *(volatile uint32_t *)(common + off) = v; }
static void wr16(uint32_t off, uint16_t v) { *(volatile uint16_t *)(common + off) = v; }
static void wr64(uint32_t off, uint32_t v) { wr32(off, v); wr32(off + 4, 0); }

static int send_cmd(uint32_t len)
{
    ((struct hdr *)cmd)->flags = 0;
    memset(resp, 0, sizeof(resp));
    desc[0].addr = (uint32_t)(uintptr_t)cmd;
    desc[0].len = len;
    desc[0].flags = 1;                      /* next */
    desc[0].next = 1;
    desc[1].addr = (uint32_t)(uintptr_t)resp;
    desc[1].len = sizeof(struct hdr);
    desc[1].flags = 2;                      /* device writes */
    desc[1].next = 0;
    avail[2 + (avail[1] % QSIZE)] = 0;
    __asm__ volatile("" : : : "memory");
    avail[1]++;
    __asm__ volatile("" : : : "memory");
    *notify = 0;
    for (uint32_t i = 0; i < 20000000 && used[1] == last_used; i++)
        __asm__ volatile("pause");
    if (used[1] == last_used)
        return -1;
    last_used++;
    return ((struct hdr *)resp)->type == RESP_OK_NODATA ? 0 : -1;
}

static void fill(uint32_t type)
{
    memset(cmd, 0, sizeof(cmd));
    ((struct hdr *)cmd)->type = type;
}

void virtio_gpu_flush(void)
{
    if (!ready)
        return;
    fill(CMD_TRANSFER_TO_HOST_2D);
    struct rect *r = (struct rect *)(cmd + sizeof(struct hdr));
    r->w = W; r->h = H;
    *(uint32_t *)(cmd + 40 + 8) = 1;            /* resource id after the offset */
    send_cmd(56);
    fill(CMD_RESOURCE_FLUSH);
    r = (struct rect *)(cmd + sizeof(struct hdr));
    r->w = W; r->h = H;
    *(uint32_t *)(cmd + 40) = 1;
    send_cmd(48);
}

int virtio_gpu_init(void)
{
    for (uint32_t bus = 0; bus < 256; bus++)
        for (uint32_t dev = 0; dev < 32; dev++) {
            if ((pcil_read(bus, dev, 0, 0) & 0xFFFF) == 0xFFFF)
                continue;
            for (uint32_t fn = 0; fn < 8; fn++) {
                if (pcil_read(bus, dev, fn, 0) != 0x10501AF4u)
                    continue;               /* modern virtio-gpu */
                if (!(pcil_read(bus, dev, fn, 0x04) >> 16 & 0x10))
                    return -1;
                pcil_write(bus, dev, fn, 0x04, (pcil_read(bus, dev, fn, 0x04) & 0xFFFF) | 6);

                uint32_t c_base = 0, n_base = 0, mult = 0, n_off = 0;
                for (uint32_t p = pcil_read(bus, dev, fn, 0x34) & 0xFC, n = 0; p && n < 48; n++) {
                    uint32_t w0 = pcil_read(bus, dev, fn, p);
                    if ((w0 & 0xFF) == 0x09) {
                        uint32_t type = w0 >> 24, bar = pcil_read(bus, dev, fn, p + 4) & 0xFF;
                        uint32_t off = pcil_read(bus, dev, fn, p + 8);
                        uint32_t base = bar < 6 ? pcil_mem_bar(bus, dev, fn, bar) : 0;
                        if (type == 1 && base)
                            c_base = base + off;
                        if (type == 2 && base) {
                            n_base = base;
                            n_off = off;
                            mult = pcil_read(bus, dev, fn, p + 16);
                        }
                    }
                    p = (w0 >> 8) & 0xFC;
                }
                if (!c_base || !n_base)
                    return -1;
                common = (volatile uint8_t *)(uintptr_t)c_base;

                common[0x14] = 0;                       /* reset */
                common[0x14] = 1;                       /* acknowledge */
                common[0x14] = 1 | 2;                   /* driver */
                wr32(0x08, 1);                          /* features 32-63: VERSION_1 */
                wr32(0x0C, 1);
                wr32(0x08, 0);
                wr32(0x0C, 0);
                common[0x14] = 1 | 2 | 8;               /* features ok */
                if (!(common[0x14] & 8))
                    return -1;

                wr16(0x16, 0);                          /* queue 0 */
                if (*(volatile uint16_t *)(common + 0x18) < QSIZE)
                    return -1;
                wr16(0x18, QSIZE);
                memset(queue_mem, 0, sizeof(queue_mem));
                desc = (void *)queue_mem;
                avail = (void *)(queue_mem + 16 * QSIZE);
                used = (void *)(queue_mem + 4096);
                avail[0] = 1;                           /* no interrupts */
                wr64(0x20, (uint32_t)(uintptr_t)desc);
                wr64(0x28, (uint32_t)(uintptr_t)avail);
                wr64(0x30, (uint32_t)(uintptr_t)used);
                uint16_t noff = *(volatile uint16_t *)(common + 0x1E);
                notify = (volatile uint16_t *)(uintptr_t)(n_base + n_off + noff * mult);
                wr16(0x1C, 1);                          /* enable queue */
                common[0x14] = 1 | 2 | 8 | 4;           /* driver ok */
                last_used = 0;

                fill(CMD_RESOURCE_CREATE_2D);
                uint32_t *a = (uint32_t *)(cmd + sizeof(struct hdr));
                a[0] = 1; a[1] = FORMAT_B8G8R8X8; a[2] = W; a[3] = H;
                if (send_cmd(sizeof(struct hdr) + 16))
                    return -1;

                fill(CMD_RESOURCE_ATTACH_BACKING);
                a = (uint32_t *)(cmd + sizeof(struct hdr));
                a[0] = 1; a[1] = 1;                     /* resource, one entry */
                a[2] = (uint32_t)(uintptr_t)fb_mem; a[3] = 0;
                a[4] = sizeof(fb_mem); a[5] = 0;
                if (send_cmd(sizeof(struct hdr) + 8 + 16))
                    return -1;

                fill(CMD_SET_SCANOUT);
                struct rect *r = (struct rect *)(cmd + sizeof(struct hdr));
                r->w = W; r->h = H;
                a = (uint32_t *)(cmd + sizeof(struct hdr) + 16);
                a[0] = 0; a[1] = 1;                     /* scanout 0, resource 1 */
                if (send_cmd(sizeof(struct hdr) + 24))
                    return -1;

                ready = 1;
                if (fb_setup(fb_mem, W, H, W * 4, 32)) {
                    ready = 0;
                    return -1;
                }
                fb_set_flush(virtio_gpu_flush);
                virtio_gpu_flush();
                return 0;
            }
        }
    return -1;
}
