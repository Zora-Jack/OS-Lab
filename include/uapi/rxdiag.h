#ifndef RXDIAG_H
#define RXDIAG_H

/* Available only in the RX_DIAG kernel and its matching shell. */
#define SYSCALL_RX_DIAG 66
enum rx_diag_command {
    RX_SNAPSHOT,
    RX_LOG,
    RX_INJECT_IRQ,
    RX_WAKE,
    RX_DRAIN,
    RX_BAM_STATUS,
    RX_BAM_ON,
    RX_BAM_OFF,
};

#endif
