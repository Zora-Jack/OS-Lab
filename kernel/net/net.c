#include <e1000.h>
#include <type.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/list.h>
#include <os/smp.h>
#include <e1000.h>
#include <printk.h>
#define RX_CHANNEL_CAPACITY 64U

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

/* The legacy receiver sees every valid frame in hardware delivery order. */
static struct rx_packet raw_packets[RX_CHANNEL_CAPACITY];
static struct rx_channel raw_channel = {
    .packets = raw_packets,
    .waiters = { &raw_channel.waiters, &raw_channel.waiters },
};

static struct rx_packet rx_packet_storage[2][RX_CHANNEL_CAPACITY];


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
    if (len<=0||len>RX_PKT_SIZE||channel->count==RX_CHANNEL_CAPACITY){
        return;
    }
    struct rx_packet *packet = &channel->packets[channel->tail];
    memcpy(packet->data,frame,(uint32_t)len);
    packet->len = (uint16_t)len;
    channel->tail = (channel->tail+1)%RX_CHANNEL_CAPACITY;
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
        do_block(&current_thread->sched_node, &send_block_queue);
    }
}

int do_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens,int port)
{
    // TODO: [p5-task2] Receive one network packet via e1000 device
    if (e1000 == NULL||rxbuffer==NULL||pkt_lens==NULL||pkt_num<=0){
        return 0;
    }
    struct rx_channel *channel = port == 0 ? &raw_channel : find_rx_channel(port);
    if (channel==NULL){
        return -1;
    }
    uint8_t *bytes=rxbuffer;
    int total=0;

    for (int i=0;i<pkt_num;i++){
        while(channel->count==0){
            do_block(&current_thread->sched_node,&channel->waiters);
        }
        const struct rx_packet *packet = &channel->packets[channel->head];
        int len = packet->len;
        memcpy(bytes+total,packet->data,(uint32_t)len);
        pkt_lens[i]=len;
        total+=len;
        channel->head = (channel->head+1)%RX_CHANNEL_CAPACITY;
        channel->count--;
        
    }
    // TODO: [p5-task3] Call do_block when there is no packet on the way

    return total;  // Bytes it has received
}

static void e1000_handle_rxdmt0(const uint8_t *frame,int len){
    struct rx_channel *channel = find_rx_channel(dport(frame,len));
    enqueue_rx_packet(&raw_channel, frame, len);
    if (channel != NULL) {
        enqueue_rx_packet(channel, frame, len);
    }
}
void net_handle_irq(void)
{
    // TODO: [p5-task4] Handle interrupts from network device
    uint32_t cause = e1000_read_reg(e1000,E1000_ICR);

    if (cause & E1000_ICR_RXDMT0){
        //printk("RXDMT0");
        static uint8_t frame[RX_PKT_SIZE];
        int len;
        while((len=e1000_poll(frame))>0){
            e1000_handle_rxdmt0(frame,len);
        }
    }
    if (cause & E1000_ICR_TXQE){
        //printk("TXQE");
        e1000_write_reg(e1000,E1000_IMC,E1000_IMC_TXQE);
        while(!list_empty(&send_block_queue)){
            do_unblock(send_block_queue.next);
        }
    }
}