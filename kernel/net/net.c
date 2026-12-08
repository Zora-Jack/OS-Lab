#include <e1000.h>
#include <type.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/list.h>
#include <os/smp.h>
#include <os/net.h>
#include <printk.h>
#include "rx_diag.h"

#define PORT_RX_CAPACITY 64U

struct rx_packet
{
    uint16_t len;
    uint8_t data[RX_PKT_SIZE];
};

struct rx_channel
{
    uint16_t port;
    struct rx_packet *packets;
    unsigned int capacity;
    unsigned int head;
    unsigned int tail;
    unsigned int count;
    list_head waiters;
};

/* The caller selects the RX path. Run raw and port tests separately. */
enum rx_mode { RX_RAW, RX_PORT };
static enum rx_mode rx_mode = RX_RAW;
static LIST_HEAD(recv_block_queue);

static struct rx_packet rx_packet_storage[2][PORT_RX_CAPACITY];


static struct rx_channel rx_channels[2]={
    [0]={
        .port = 50001,
        .packets = rx_packet_storage[0],
        .capacity = PORT_RX_CAPACITY,
        .waiters = {
            .next= &rx_channels[0].waiters,
            .prev= &rx_channels[0].waiters,
        },

    },
    [1]={
        .port = 58688,
        .packets = rx_packet_storage[1],
        .capacity = PORT_RX_CAPACITY,
        .waiters = {
            .next= &rx_channels[1].waiters,
            .prev= &rx_channels[1].waiters,
        },
    },
};



static LIST_HEAD(send_block_queue);

/* Cumulative since boot. Keep serial output out of the TX hot path. */
static int rx_dhcp_filtered;
static int tx_blocks, tx_irqs, tx_wakes;

#ifdef TXQE_TEST
/* Only gate hardware consumption. Leave descriptor submission, blocking,
 * IRQ delivery and wakeup on their normal paths. */
static int tx_held;
static int tx_gate(int hold)
{
    if (hold && (tx_held || e1000_read_reg(e1000, E1000_TDH) !=
                            e1000_read_reg(e1000, E1000_TDT)))
        return -1;
    uint32_t ctl = e1000_read_reg(e1000, E1000_TCTL);
    e1000_write_reg(e1000, E1000_TCTL, hold ? ctl & ~E1000_TCTL_EN
                                            : ctl | E1000_TCTL_EN);
    tx_held = !(e1000_read_reg(e1000, E1000_TCTL) & E1000_TCTL_EN);
    return tx_held == hold ? 1 : -1;
}
#endif

void net_show_stats(void)
{
#ifdef TXQE_TEST
    if (e1000)
        printk("[TX test] held=%d TDH=%d TDT=%d IMS=0x%x\n", tx_held,
               e1000_read_reg(e1000, E1000_TDH), e1000_read_reg(e1000, E1000_TDT),
               e1000_read_reg(e1000, E1000_IMS));
#endif
#ifdef RX_DIAG
    rx_report(rx_mode == RX_RAW, &recv_block_queue, rx_dhcp_filtered, RX_SUMMARY);
#else
    printk("[RX] dhcp_filtered=%d\n", rx_dhcp_filtered);
#endif
    printk("[TX] block=%d TXQE=%d wake=%d\n", tx_blocks, tx_irqs, tx_wakes);
}

static int dport(const uint8_t* frame,int len){
    if (len<54||frame[12]!=0x8||frame[13]!=0x00||frame[14]!=0x45||frame[23]!=6){
        return -1;
    }
    return ((uint16_t)frame[36]<<8)|frame[37];
}

static struct rx_channel *find_rx_channel(int port){
    for (unsigned int i=0;i<sizeof(rx_channels)/sizeof(rx_channels[0]);i++){
        if (rx_channels[i].port==port){
            return &rx_channels[i];
        }
    }
    return NULL;
}

static void enqueue_rx_packet(struct rx_channel *channel,const uint8_t *frame,int len){
    if (len<=0||len>RX_PKT_SIZE||channel->count >= channel->capacity){
        return;
    }
    struct rx_packet *packet = &channel->packets[channel->tail];
    memcpy(packet->data,frame,(uint32_t)len);
    packet->len = (uint16_t)len;
    channel->tail = (channel->tail+1)% channel->capacity;
    channel->count++;
    if (!list_empty(&channel->waiters)) {
        do_unblock(channel->waiters.next);
    }
}

int do_net_send(void *txpacket, int length)
{
    // TODO: [p5-task1] Transmit one network packet via e1000 device
    if (e1000==NULL){
        return 0;
    }
#ifdef TXQE_TEST
    if (!txpacket && (length == -1 || length == -2))
        return tx_gate(length == -1);
#endif
    // TODO: [p5-task3] Call do_block when e1000 transmit queue is full
    // TODO: [p5-task4] Enable TXQE interrupt if transmit queue is full
    for(;;){
        int ret = e1000_transmit(txpacket,length);  // Bytes it has transmitted
        if (ret != E1000_TX_BUSY){
            return ret;
        }
        e1000_write_reg(e1000,E1000_IMS,E1000_IMS_TXQE);
        ret = e1000_transmit(txpacket, length);
        if (ret != E1000_TX_BUSY) {
            if (list_empty(&send_block_queue)) {
                e1000_write_reg(e1000, E1000_IMC, E1000_IMC_TXQE);
            }
            return ret;
        }
        ++tx_blocks;
        do_block(&current_thread->sched_node, &send_block_queue);
    }
}

/* Filter before copying out of the DMA buffer in either receive mode. */
static int is_board_discover(const uint8_t *frame, int len)
{
    if (len < 14 + 20 || frame[12] != 0x08 || frame[13] != 0x00)
        return 0;
    for (int i = 0; i < 6; ++i)
        if (frame[i] != 0xff || frame[6 + i] != enetaddr[i])
            return 0;

    const uint8_t *ip = frame + 14;
    int ihl = (ip[0] & 15) * 4;
    int total = (ip[2] << 8) | ip[3];
    if ((ip[0] >> 4) != 4 || ihl < 20 || ip[9] != 17 ||
        (ip[6] & 0x3f) || ip[7] || total > len - 14 || total < ihl + 8)
        return 0;

    const uint8_t *udp = ip + ihl;
    int size = (udp[4] << 8) | udp[5];
    if (udp[0] || udp[1] != 68 || udp[2] || udp[3] != 67 ||
        size > total - ihl || size < 8 + 240)
        return 0;

    /* BOOTP fixed header (236 bytes), DHCP cookie, then TLV options. */
    const uint8_t *cookie = udp + 8 + 236;
    if (udp[8] != 1 || cookie[0] != 99 || cookie[1] != 130 ||
        cookie[2] != 83 || cookie[3] != 99)
        return 0;
    for (int i = 8 + 240; i < size; ) {
        int code = udp[i++];
        if (code == 0)
            continue;
        if (code == 255 || i == size)
            break;
        int n = udp[i++];
        if (n > size - i)
            break;
        if (code == 53)
            return n == 1 && udp[i] == 1;
        i += n;
    }
    return 0;
}

static bool accept_frame(const uint8_t *frame, int len)
{
    if (!is_board_discover(frame, len))
        return true;
    ++rx_dhcp_filtered;
    return false;
}

static void drain_port_packets(void)
{
    static uint8_t frame[RX_PKT_SIZE];
    int len;
    while ((len = e1000_poll(frame, accept_frame)) > 0) {
        struct rx_channel *channel = find_rx_channel(dport(frame, len));
        if (channel)
            enqueue_rx_packet(channel, frame, len);
    }
}

#ifdef RX_DIAG
long do_rx_diag(int command)
{
    if (!e1000) {
        printk("[RX] No E1000 device.\n");
        return -1;
    }
    /* BAM can be set before any receiver starts, or while one waits. */
    if (command == RX_BAM_STATUS || command == RX_BAM_ON || command == RX_BAM_OFF)
        return rx_bam(command);
    if (command == RX_SNAPSHOT || command == RX_LOG) {
        rx_report(rx_mode == RX_RAW, &recv_block_queue, rx_dhcp_filtered, command);
        return 0;
    }
    int pid = rx_waiter_pid(&recv_block_queue);
    if (rx_mode != RX_RAW || !pid) {
        printk("[RX] Need a blocked raw receiver. No action.\n");
        return -1;
    }
    if (command == RX_INJECT_IRQ) {
        if (!(e1000_read_reg(e1000, E1000_IMS) & E1000_IMS_RXDMT0)) {
            printk("[RX] RXDMT0 masked. No injection.\n");
            return -1;
        }
        rx_record('I', pid);
        ++rx_diag.injections;
        e1000_write_reg(e1000, E1000_ICS, E1000_ICS_RXDMT0);
        return 0;
    }
    if (command != RX_WAKE && command != RX_DRAIN)
        return -1;

    rx_record(command == RX_DRAIN ? 'D' : 'W', pid);
    if (command == RX_DRAIN)
        rx_diag.drain = true;
    ++rx_diag.kicks;
    do_unblock(recv_block_queue.next);
    return 0;
}
#endif

static void wait_raw_rx(void)
{
#ifdef RX_DIAG
    ++rx_diag.blocks;
    rx_record('B', current_thread->process->pid);
#endif
    do_block(&current_thread->sched_node, &recv_block_queue);
#ifdef RX_DIAG
    ++rx_diag.resumes;
    rx_record('R', current_thread->process->pid);
#endif
}

static bool raw_batch_ready(void)
{
#ifdef RX_DIAG
    if (rx_diag.drain)
        return true;  /* A/B test: poll first, block only on an empty ring. */
#endif
    return e1000_rx_half_ready();
}

static int do_net_recv_raw(uint8_t *bytes, int pkt_num, int *pkt_lens)
{
    int total = 0, received = 0;
    while (received < pkt_num) {
        while (!raw_batch_ready())
            wait_raw_rx();

        while (received < pkt_num) {
            int len = e1000_poll(bytes + total, accept_frame);
            if (!len) {
#ifdef RX_DIAG
                if (rx_diag.drain)
                    wait_raw_rx();
#endif
                break;
            }
#ifdef RX_DIAG
            ++rx_diag.packets;
#endif
            pkt_lens[received++] = len;
            total += len;
        }
    }
#ifdef RX_DIAG
    ++rx_diag.returns;
#endif
    return total;
}

static int do_net_recv_port(uint8_t *bytes, int pkt_num, int *pkt_lens,
                            struct rx_channel *channel)
{
    int total = 0;
    for (int i = 0; i < pkt_num; ++i) {
        while (!channel->count)
            do_block(&current_thread->sched_node, &channel->waiters);

        const struct rx_packet *packet = &channel->packets[channel->head];
        memcpy(bytes + total, packet->data, packet->len);
        pkt_lens[i] = packet->len;
        total += packet->len;
        channel->head = (channel->head + 1) % channel->capacity;
        --channel->count;
    }
    return total;
}

int do_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens, int port)
{
    if (!e1000 || !rxbuffer || !pkt_lens || pkt_num <= 0)
        return 0;

    if (port == 0) {
        rx_mode = RX_RAW;
        return do_net_recv_raw(rxbuffer, pkt_num, pkt_lens);
    }

    struct rx_channel *channel = find_rx_channel(port);
    if (!channel)
        return -1;

    if (rx_mode != RX_PORT) {
        rx_mode = RX_PORT;
        /* A previous RXDMT0 may already have been acknowledged. */
        drain_port_packets();
    }
    return do_net_recv_port(rxbuffer, pkt_num, pkt_lens, channel);
}

void net_handle_irq(void)
{
    // TODO: [p5-task4] Handle interrupts from network device
    uint32_t cause = e1000_read_reg(e1000,E1000_ICR);

#ifdef RX_DIAG
    rx_diag.last_cause = cause;
    if (cause & E1000_ICR_RXO)
        ++rx_diag.overruns;
#endif
    if (cause & E1000_ICR_RXDMT0) {
#ifdef RX_DIAG
        ++rx_diag.interrupts;
        if (rx_mode == RX_RAW && list_empty(&recv_block_queue))
            ++rx_diag.no_waiter;
        rx_record('Q', rx_waiter_pid(&recv_block_queue));
#endif
        if (rx_mode == RX_RAW) {
            while (!list_empty(&recv_block_queue)) {
#ifdef RX_DIAG
                ++rx_diag.wakes;
#endif
                do_unblock(recv_block_queue.next);
            }
        } else {
            drain_port_packets();
        }
    }
    if (cause & E1000_ICR_TXQE){
        ++tx_irqs;
        e1000_write_reg(e1000,E1000_IMC,E1000_IMC_TXQE);
        while(!list_empty(&send_block_queue)){
            ++tx_wakes;
            do_unblock(send_block_queue.next);
        }
    }
}
