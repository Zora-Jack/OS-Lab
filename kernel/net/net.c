#include <e1000.h>
#include <type.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/list.h>
#include <os/smp.h>
#include <e1000.h>
#include <printk.h>

static LIST_HEAD(send_block_queue);
static LIST_HEAD(recv_block_queue);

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

int do_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens)
{
    // TODO: [p5-task2] Receive one network packet via e1000 device
    if (e1000 == NULL||rxbuffer==NULL||pkt_lens==NULL||pkt_num<=0){
        return 0;
    }
    uint8_t *bytes=rxbuffer;
    int total=0;
    int received = 0;

    while (received<pkt_num){
        while(!e1000_rx_half_ready()){
            do_block(&current_thread->sched_node,&recv_block_queue);
        }
        while (received<pkt_num){
            int length=e1000_poll(bytes+total);
            if (length==0){
                break;
            }
            pkt_lens[received]=length;
            total+=length;
            received++;
        }
        
    }
    // TODO: [p5-task3] Call do_block when there is no packet on the way

    return total;  // Bytes it has received
}

void net_handle_irq(void)
{
    // TODO: [p5-task4] Handle interrupts from network device
    uint32_t cause = e1000_read_reg(e1000,E1000_ICR);

    if (cause & E1000_ICR_RXDMT0){
        printk("RXDMT0");
        while(!list_empty(&recv_block_queue)){
            do_unblock(recv_block_queue.next);
        }
    }
    if (cause & E1000_ICR_TXQE){
        printk("TXQE");
        e1000_write_reg(e1000,E1000_IMC,E1000_IMC_TXQE);
        while(!list_empty(&send_block_queue)){
            do_unblock(send_block_queue.next);
        }
    }
}