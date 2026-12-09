#include <e1000.h>
#include <type.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/list.h>
#include <os/smp.h>
#include <os/net.h>
#include <printk.h>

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
        .waiters = {
            .next= &rx_channels[0].waiters,
            .prev= &rx_channels[0].waiters,
        },

    },
    [1]={
        .port = 58688,
        .packets = rx_packet_storage[1],
        .waiters = {
            .next= &rx_channels[1].waiters,
            .prev= &rx_channels[1].waiters,
        },
    },
};

static LIST_HEAD(send_block_queue);

#ifdef TXQE_TEST
static int tx_blocks, tx_irqs, tx_wakes;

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

void net_show_stats(void)
{
    if (e1000)
        printk("[TX test] held=%d TDH=%d TDT=%d IMS=0x%x\n", tx_held,
               e1000_read_reg(e1000, E1000_TDH), e1000_read_reg(e1000, E1000_TDT),
               e1000_read_reg(e1000, E1000_IMS));
    printk("[TX] block=%d TXQE=%d wake=%d\n", tx_blocks, tx_irqs, tx_wakes);
}
#endif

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
    if (len<=0||len>RX_PKT_SIZE||channel->count >= PORT_RX_CAPACITY){
        return;
    }
    struct rx_packet *packet = &channel->packets[channel->tail];
    memcpy(packet->data,frame,(uint32_t)len);
    packet->len = (uint16_t)len;
    channel->tail = (channel->tail+1)% PORT_RX_CAPACITY;
    channel->count++;
    if (!list_empty(&channel->waiters)) {
        do_unblock(channel->waiters.next);
    }
}

int do_net_send(void *txpacket, int length)
{
    if (e1000==NULL){
        return 0;
    }
#ifdef TXQE_TEST
    if (!txpacket && (length == -1 || length == -2))
        return tx_gate(length == -1);
#endif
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
#ifdef TXQE_TEST
        ++tx_blocks;
#endif
        do_block(&current_thread->sched_node, &send_block_queue);
    }
}

long do_net_bam(int enable)
{
    return e1000_set_bam(enable);
}

static void drain_port_packets(void)
{
    static uint8_t frame[RX_PKT_SIZE];
    int len;
    while ((len = e1000_poll(frame)) > 0) {
        struct rx_channel *channel = find_rx_channel(dport(frame, len));
        if (channel)
            enqueue_rx_packet(channel, frame, len);
    }
}

static int do_net_recv_raw(uint8_t *bytes, int pkt_num, int *pkt_lens)
{
    int total = 0, received = 0;
    while (received < pkt_num) {
        while (!e1000_rx_half_ready()) {
            do_block(&current_thread->sched_node, &recv_block_queue);
        }

        while (received < pkt_num) {
            int len = e1000_poll(bytes + total);
            if (!len)
                break;
            pkt_lens[received++] = len;
            total += len;
        }
    }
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
        channel->head = (channel->head + 1) % PORT_RX_CAPACITY;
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
    uint32_t cause = e1000_read_reg(e1000,E1000_ICR);

    if (cause & E1000_ICR_RXDMT0) {
        if (rx_mode == RX_RAW) {
            while (!list_empty(&recv_block_queue)) {
                do_unblock(recv_block_queue.next);
            }
        } else {
            drain_port_packets();
        }
    }
    if (cause & E1000_ICR_TXQE){
#ifdef TXQE_TEST
        ++tx_irqs;
#endif
        e1000_write_reg(e1000,E1000_IMC,E1000_IMC_TXQE);
        while(!list_empty(&send_block_queue)){
#ifdef TXQE_TEST
            ++tx_wakes;
#endif
            do_unblock(send_block_queue.next);
        }
    }
}
