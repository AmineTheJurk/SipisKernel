#pragma once
#include <stdint.h>
#include "io.h"
#include "kernel.h"

struct pci_dev {
    uint8_t bus, slot, func, revision;
    uint16_t vendor, device;
};

uint32_t pci_read32(const struct pci_dev *d, uint8_t reg);
void pci_write32(const struct pci_dev *d, uint8_t reg, uint32_t v);
int pci_next(struct pci_dev *d, uint32_t *cursor);       /* 1 while found */
void pci_enable(const struct pci_dev *d);                /* I/O, memory, DMA */
uint32_t pci_io_bar(const struct pci_dev *d, int bar);   /* 0 if not I/O */
uint32_t pci_mem_bar(const struct pci_dev *d, int bar);  /* 0 if not memory */

/* A polled network driver. recv returns the frame length, or 0 if none. */
struct nic_driver {
    const char *name;
    int (*match)(const struct pci_dev *d);
    int (*init)(const struct pci_dev *d, uint8_t mac[6]); /* 0 on success */
    int (*send)(const void *frame, uint32_t len);         /* 0 on success */
    int (*recv)(void *frame, uint32_t max);
};

extern const struct nic_driver em_driver, re_driver, rl_driver, pcn_driver,
    ne_driver, dc_driver, fxp_driver, vio_driver, vmx_driver, hme_driver,
    gem_driver, vr_driver,
    sis_driver, ste_driver, vte_driver, mtd_driver, wb_driver, nfe_driver,
    se_driver, stge_driver;

void net_init(void);

/* Only one card is driven at a time, so all drivers share this DMA memory.
 * There is no paging: pointers are physical addresses. */
#define NIC_RING     32
#define NIC_BUFSIZE  2048
#define NIC_FRAMEMAX 1514
extern uint8_t nic_ringmem[32768];                 /* 4 KiB aligned */
extern uint8_t nic_rxbuf[NIC_RING][NIC_BUFSIZE];
extern uint8_t nic_txbuf[NIC_BUFSIZE];

void delay_ms(uint32_t ms);

/* Poll until `cond` is true; evaluates to 0 on success, -1 after ~`ms`. */
#define WAIT_FOR(cond, ms)                                   \
    ({                                                       \
        int ok_ = 0;                                         \
        for (uint32_t t_ = 0; t_ < (ms) * 10u; t_++) {       \
            if (cond) { ok_ = 1; break; }                    \
            delay_100us();                                   \
        }                                                    \
        ok_ ? 0 : -1;                                        \
    })
void delay_100us(void);

static inline void barrier(void) { __asm__ volatile("" : : : "memory"); }
static inline uint32_t phys(const void *p) { return (uint32_t)(uintptr_t)p; }
static inline uint32_t mmio_r32(uint32_t a) { return *(volatile uint32_t *)(uintptr_t)a; }
static inline void mmio_w32(uint32_t a, uint32_t v) { *(volatile uint32_t *)(uintptr_t)a = v; }
static inline void mmio_w8(uint32_t a, uint8_t v) { *(volatile uint8_t *)(uintptr_t)a = v; }
static inline void mmio_w16(uint32_t a, uint16_t v) { *(volatile uint16_t *)(uintptr_t)a = v; }

/* Copy a received frame out, clamped to the caller's buffer. */
static inline int nic_copy(void *dst, uint32_t max, const void *src, uint32_t len)
{
    if (len > max)
        len = max;
    memcpy(dst, src, len);
    return (int)len;
}

/* Copy a frame into the transmit buffer, padded to the 60-byte minimum. */
static inline uint32_t nic_fill_tx(uint8_t *dst, const void *src, uint32_t len)
{
    if (len > NIC_FRAMEMAX)
        len = NIC_FRAMEMAX;
    memcpy(dst, src, len);
    if (len < 60) {
        memset(dst + len, 0, 60 - len);
        len = 60;
    }
    return len;
}
