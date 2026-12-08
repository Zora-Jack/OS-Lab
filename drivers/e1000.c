#include <e1000.h>
#include <type.h>
#include <os/string.h>
#include <os/time.h>
#include <assert.h>
#include <pgtable.h>

// E1000 Registers Base Pointer
volatile uint8_t *e1000;  // use virtual memory address

// E1000 Tx & Rx Descriptors
static struct e1000_tx_desc tx_desc_array[TXDESCS] __attribute__((aligned(16)));
static struct e1000_rx_desc rx_desc_array[RXDESCS] __attribute__((aligned(16)));
bool rx_discard_until_eop;
#ifdef RX_DIAG
static unsigned rx_recycled, rx_invalid;

/* Match the half-ready test's starting slot. total also counts DDs beyond
 * the first hole. DMA can still advance during this non-consuming sample. */
void e1000_rx_snapshot(struct rx_ring_snapshot *ring)
{
    ring->tail = e1000_read_reg(e1000, E1000_RDT);
    ring->head = e1000_read_reg(e1000, E1000_RDH);
    ring->recycled = rx_recycled;
    ring->invalid = rx_invalid;
    ring->ready = ring->total = 0;
    local_flush_dcache();
    for (unsigned i = 0; i < RXDESCS; ++i) {
        unsigned slot = (ring->tail + 1 + i) % RXDESCS;
        if (rx_desc_array[slot].status & E1000_RXD_STAT_DD) {
            ++ring->total;
            if (ring->ready == i)
                ++ring->ready;
        }
    }
}
#endif

// E1000 Tx & Rx packet buffer
static char tx_pkt_buffer[TXDESCS][TX_PKT_SIZE];
static char rx_pkt_buffer[RXDESCS][RX_PKT_SIZE];

// Fixed Ethernet MAC Address of E1000
const uint8_t enetaddr[6] = {0x00, 0x0a, 0x35, 0x00, 0x1e, 0x53};

/**
 * e1000_reset - Reset Tx and Rx Units; mask and clear all interrupts.
 **/
static void e1000_reset(void)
{
	/* Turn off the ethernet interface */
    e1000_write_reg(e1000, E1000_RCTL, 0);
    e1000_write_reg(e1000, E1000_TCTL, 0);

	/* Clear the transmit ring */
    e1000_write_reg(e1000, E1000_TDH, 0);
    e1000_write_reg(e1000, E1000_TDT, 0);

	/* Clear the receive ring */
    e1000_write_reg(e1000, E1000_RDH, 0);
    e1000_write_reg(e1000, E1000_RDT, 0);

	/**
     * Delay to allow any outstanding PCI transactions to complete before
	 * resetting the device
	 */
    latency(1);

	/* Clear interrupt mask to stop board from generating interrupts */
    e1000_write_reg(e1000, E1000_IMC, 0xffffffff);

    /* Clear any pending interrupt events. */
    while (0 != e1000_read_reg(e1000, E1000_ICR)) ;
}

/**
 * e1000_configure_tx - Configure 8254x Transmit Unit after Reset
 **/
static void e1000_configure_tx(void)
{
    /* TODO: [p5-task1] Initialize tx descriptors */
    memset(tx_desc_array,0,sizeof(tx_desc_array));
    
    for (int i=0;i<TXDESCS;i++){
        tx_desc_array[i].addr = kva2pa((uintptr_t)&tx_pkt_buffer[i][0]);
        tx_desc_array[i].status = E1000_TXD_STAT_DD;
    }
    local_flush_dcache();

    /* TODO: [p5-task1] Set up the Tx descriptor base address and length */
    uintptr_t ring_pa = kva2pa((uintptr_t)&tx_desc_array[0]);
    e1000_write_reg(e1000,E1000_TDBAL,(uint32_t)ring_pa);
    e1000_write_reg(e1000,E1000_TDBAH,(uint32_t)(ring_pa>>32));
    e1000_write_reg(e1000,E1000_TDLEN,sizeof(tx_desc_array));

	/* TODO: [p5-task1] Set up the HW Tx Head and Tail descriptor pointers */
    /* Clear the transmit ring */
    e1000_write_reg(e1000, E1000_TDH, 0);
    e1000_write_reg(e1000, E1000_TDT, 0);
    /* TODO: [p5-task1] Program the Transmit Control Register */
    uint32_t tctl = E1000_TCTL_EN | E1000_TCTL_PSP
                    | (0x10u << 4)/*CT*/
                    | (0x40u << 12);/*COLD*/
    e1000_write_reg(e1000,E1000_TCTL,tctl);
}

/**
 * e1000_configure_rx - Configure 8254x Receive Unit after Reset
 **/
static void e1000_configure_rx(void)
{
    /* TODO: [p5-task2] Set e1000 MAC Address to RAR[0] */
    uint32_t ral = (uint32_t)enetaddr[0]
                    |((uint32_t)enetaddr[1]<<8)
                    |((uint32_t)enetaddr[2]<<16)
                    |((uint32_t)enetaddr[3]<<24);

    uint32_t rah = (uint32_t)enetaddr[4]
                    |((uint32_t)enetaddr[5]<<8)
                    |E1000_RAH_AV;

    e1000_write_reg_array(e1000,E1000_RA,0,ral);
    e1000_write_reg_array(e1000,E1000_RA,1,rah);

    /* TODO: [p5-task2] Initialize rx descriptors */
    memset(rx_desc_array,0,sizeof(rx_desc_array));
    rx_discard_until_eop = 0;
    
    for (int i=0;i<RXDESCS;i++){
        rx_desc_array[i].addr = kva2pa((uintptr_t)&rx_pkt_buffer[i][0]);
    }
    local_flush_dcache();

    /* TODO: [p5-task2] Set up the Rx descriptor base address and length */
    uintptr_t ring_pa = kva2pa((uintptr_t)&rx_desc_array[0]);
    e1000_write_reg(e1000,E1000_RDBAL,(uint32_t)ring_pa);
    e1000_write_reg(e1000,E1000_RDBAH,(uint32_t)(ring_pa>>32));
    e1000_write_reg(e1000,E1000_RDLEN,sizeof(rx_desc_array));
    /* TODO: [p5-task2] Set up the HW Rx Head and Tail descriptor pointers */
	/* Clear the receive ring */
    e1000_write_reg(e1000, E1000_RDH, 0);
    e1000_write_reg(e1000, E1000_RDT, RXDESCS-1);
    /* TODO: [p5-task2] Program the Receive Control Register */
    uint32_t rctl = E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_SZ_2048;
    e1000_write_reg(e1000,E1000_RCTL,rctl);
    /* TODO: [p5-task4] Enable RXDMT0 Interrupt */
    e1000_write_reg(e1000,E1000_IMS,E1000_IMS_RXDMT0);
}

/**
 * e1000_init - Initialize e1000 device and descriptors
 **/
void e1000_init(void)
{
    /* Reset E1000 Tx & Rx Units; mask & clear all interrupts */
    e1000_reset();

    /* Configure E1000 Tx Unit */
    e1000_configure_tx();

    /* Configure E1000 Rx Unit */
    e1000_configure_rx();
}

/**
 * e1000_transmit - Transmit packet through e1000 net device
 * @param txpacket - The buffer address of packet to be transmitted
 * @param length - Length of this packet
 * @return - Number of bytes that are transmitted successfully
 **/
int e1000_transmit(void *txpacket, int length)
{
    /* TODO: [p5-task1] Transmit one packet from txpacket */
    if (txpacket==NULL || length<=0 || length > TX_PKT_SIZE){
        return 0;
    }
    uint32_t tail = e1000_read_reg(e1000,E1000_TDT);
    uint32_t next_tail = (tail+1)%TXDESCS;
    uint32_t head = e1000_read_reg(e1000,E1000_TDH);
    if (next_tail==head){
        return E1000_TX_BUSY;
    }
    struct e1000_tx_desc *desc = &tx_desc_array[tail];

    local_flush_dcache();
    if((desc->status & E1000_TXD_STAT_DD)==0){
        return E1000_TX_BUSY;
    }

    memcpy((uint8_t *)tx_pkt_buffer[tail],txpacket,length);
    desc->length=(uint16_t)length;
    desc->cmd = E1000_TXD_CMD_EOP | E1000_TXD_CMD_RS | E1000_TXD_CMD_IFCS;
    desc->status = 0;

    local_flush_dcache();

    e1000_write_reg(e1000,E1000_TDT,next_tail);

    return length;
}

bool e1000_rx_half_ready(void){
    uint32_t tail = e1000_read_reg(e1000,E1000_RDT);
    uint32_t index = (tail+1)%RXDESCS;

    local_flush_dcache();
    for (uint32_t i=0;i<(RXDESCS - 1) / 2;i++){
        if ((rx_desc_array[index].status & E1000_RXD_STAT_DD)==0){
            return false;
        }
        index = (index+1)%RXDESCS;
    }
    return true;
}

/* Inspect valid frames before copying. Recycle rejected descriptors too,
 * and return zero only when no completed descriptor remains. */
int e1000_poll(void *rxbuffer, bool (*accept)(const uint8_t *, int))
{
    if (rxbuffer == NULL)
        return 0;

    uint32_t tail = e1000_read_reg(e1000, E1000_RDT);
    bool end_of_packet;
    const uint8_t frame_errors = E1000_RXD_ERR_CE | E1000_RXD_ERR_SE |
                                 E1000_RXD_ERR_SEQ | E1000_RXD_ERR_CXE |
                                 E1000_RXD_ERR_RXE;

    local_flush_dcache();
    
    for(;;){
        uint32_t index = (tail + 1) % RXDESCS;
        struct e1000_rx_desc *desc = &rx_desc_array[index];
        if ((desc->status & E1000_RXD_STAT_DD)==0){
            return 0;
        }
        end_of_packet = (desc->status & E1000_RXD_STAT_EOP) != 0;
        uint16_t length = desc->length;
        bool deliver = end_of_packet && length > 0 && length <= RX_PKT_SIZE &&
            (desc->errors & frame_errors) == 0 && !rx_discard_until_eop;
        // Deliver single-descriptor frames; drain all parts of a split frame.
#ifdef RX_DIAG
        ++rx_recycled;
        if (!deliver)
            ++rx_invalid;
#endif
        if (deliver && accept)
            deliver = accept((const uint8_t *)rx_pkt_buffer[index], length);
        if (deliver) {
            memcpy(rxbuffer, (const uint8_t *)rx_pkt_buffer[index], length);
        }
        rx_discard_until_eop = !end_of_packet;
        desc->length = 0;
        desc->errors = 0;
        desc->status = 0;
        local_flush_dcache();
        e1000_write_reg(e1000, E1000_RDT, index);
        tail = index;
        if (deliver){
            return length;
        }
    }


}