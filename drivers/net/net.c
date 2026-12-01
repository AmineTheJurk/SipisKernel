/* Finds one supported network card and checks it with an ARP request */
#include "net.h"

uint8_t nic_ringmem[32768] __attribute__((aligned(4096)));
uint8_t nic_rxbuf[NIC_RING][NIC_BUFSIZE] __attribute__((aligned(16)));
uint8_t nic_txbuf[NIC_BUFSIZE] __attribute__((aligned(16)));

/* Order matters: re must come before rl (both match the RTL8139 family). */
static const struct nic_driver *const drivers[] = {
#ifdef CONFIG_ETH_EM
    &em_driver,
#endif
#ifdef CONFIG_ETH_RE
    &re_driver,
#endif
#ifdef CONFIG_ETH_RL
    &rl_driver,
#endif
#ifdef CONFIG_ETH_PCN
    &pcn_driver,
#endif
#ifdef CONFIG_ETH_NE
    &ne_driver,
#endif
#ifdef CONFIG_ETH_DC
    &dc_driver,
#endif
#ifdef CONFIG_ETH_FXP
    &fxp_driver,
#endif
#ifdef CONFIG_ETH_VIO
    &vio_driver,
#endif
#ifdef CONFIG_ETH_VMX
    &vmx_driver,
#endif
#ifdef CONFIG_ETH_HME
    &hme_driver,
#endif
#ifdef CONFIG_ETH_GEM
    &gem_driver,
#endif
#ifdef CONFIG_ETH_VR
    &vr_driver,
#endif
#ifdef CONFIG_ETH_SIS
    &sis_driver,
#endif
#ifdef CONFIG_ETH_STE
    &ste_driver,
#endif
#ifdef CONFIG_ETH_VTE
    &vte_driver,
#endif
#ifdef CONFIG_ETH_MTD
    &mtd_driver,
#endif
#ifdef CONFIG_ETH_WB
    &wb_driver,
#endif
#ifdef CONFIG_ETH_NFE
    &nfe_driver,
#endif
#ifdef CONFIG_ETH_SE
    &se_driver,
#endif
#ifdef CONFIG_ETH_STGE
    &stge_driver,
#endif
    NULL
};

/* Timed with PIT channel 2, so it works with interrupts off. */
void delay_100us(void)
{
    uint8_t gate = (inb(0x61) & ~0x02) | 0x01;   /* speaker off, gate on */
    outb(0x61, gate & ~0x01);
    outb(0x43, 0xB0);                            /* channel 2, mode 0 */
    outb(0x42, 119);
    outb(0x42, 0);
    outb(0x61, gate);
    for (uint32_t i = 0; i < 100000 && !(inb(0x61) & 0x20); i++)
        ;
}

void delay_ms(uint32_t ms)
{
    for (uint32_t i = 0; i < ms * 10; i++)
        delay_100us();
}

static void print_mac(const uint8_t *mac)
{
    for (int i = 0; i < 6; i++) {
        console_putc("0123456789abcdef"[mac[i] >> 4]);
        console_putc("0123456789abcdef"[mac[i] & 15]);
        if (i < 5)
            console_putc(':');
    }
}

/* Ask for 10.0.2.2, the gateway of QEMU's user-mode network. */
static void arp_test(const struct nic_driver *nic, const uint8_t *mac)
{
    static uint8_t frame[NIC_FRAMEMAX];
    static const uint8_t body[10] = { 0x08, 0x06, 0, 1, 0x08, 0, 6, 4, 0, 1 };
    static const uint8_t my_ip[4] = { 10, 0, 2, 15 }, gw_ip[4] = { 10, 0, 2, 2 };

    memset(frame, 0, 60);
    memset(frame, 0xFF, 6);
    memcpy(frame + 6, mac, 6);
    memcpy(frame + 12, body, 10);
    memcpy(frame + 22, mac, 6);
    memcpy(frame + 28, my_ip, 4);
    memcpy(frame + 38, gw_ip, 4);

    if (nic->send(frame, 42)) {
        console_write("Ethernet: send failed\n");
        return;
    }
    for (int t = 0; t < 20000; t++) {            /* about 2 seconds */
        int len = nic->recv(frame, sizeof(frame));
        if (len >= 42 && frame[12] == 0x08 && frame[13] == 0x06 &&
            frame[21] == 2 && !memcmp(frame + 28, gw_ip, 4)) {
            console_write("Ethernet: ARP reply from 10.0.2.2 at ");
            print_mac(frame + 22);
            console_write(" - send and receive work\n");
            return;
        }
        delay_100us();
    }
    console_write("Ethernet: no ARP reply (expected outside QEMU user networking)\n");
}

void net_init(void)
{
    struct pci_dev dev;
    uint32_t cursor = 0;

    while (pci_next(&dev, &cursor)) {
        for (int i = 0; drivers[i]; i++) {
            if (!drivers[i]->match(&dev))
                continue;
            uint8_t mac[6];
            console_write("Ethernet: found ");
            console_write(drivers[i]->name);
            console_write("\n");
            pci_enable(&dev);
            if (drivers[i]->init(&dev, mac)) {
                console_write("Ethernet: initialisation failed\n");
                break;
            }
            console_write("Ethernet: MAC ");
            print_mac(mac);
            console_write("\n");
            arp_test(drivers[i], mac);
            return;
        }
    }
    console_write("Ethernet: no working card for the enabled drivers\n");
}
