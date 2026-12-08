// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2017 SiFive
 * Copyright (C) 2018 Christoph Hellwig
 */

/*
 * This driver implements a version of the RISC-V PLIC with the actual layout
 * specified in chapter 8 of the SiFive U5 Coreplex Series Manual:
 *
 *     https://static.dev.sifive.com/U54-MC-RVCoreIP.pdf
 *
 * The largest number supported by devices marked as 'sifive,plic-1.0.0', is
 * 1024, of which device 0 is defined as non-existent by the RISC-V Privileged
 * Spec.
 */

#include <type.h>
#include <io.h>
#include <csr.h>
#include <os/irq.h>
#include <os/net.h>
#include <printk.h>

#include <plic.h>

static void *plic_regs;
static struct plic_handler plic_handlers;

#ifdef RX_DIAG
/* Only read the bitmap, never the side-effecting claim register, for ps. */
#define PENDING_BASE 0x1000
static unsigned net_irq, net_claims, net_completes, empty_claims, other_claims;

void plic_rx_snapshot(struct plic_rx_snapshot *snapshot)
{
    unsigned offset = (net_irq / 32) * sizeof(uint32_t);
    unsigned bit = 1U << (net_irq % 32);
    unsigned pending = readl(plic_regs + PENDING_BASE + offset);
    unsigned enable = readl(plic_handlers.enable_base + offset);
    unsigned priority = readl(plic_regs + PRIORITY_BASE + net_irq * PRIORITY_PER_ID);
    unsigned threshold = readl(plic_handlers.hart_base + CONTEXT_THRESHOLD);
    *snapshot = (struct plic_rx_snapshot) {
        .id = net_irq, .enabled = !!(enable & bit), .pending = !!(pending & bit),
        .priority = priority, .threshold = threshold, .claims = net_claims,
        .completes = net_completes, .zero = empty_claims, .other = other_claims,
    };
}
#endif


static void plic_toggle(struct plic_handler *handler, int hwirq, int enable)
{
	uint32_t *reg = handler->enable_base + (hwirq / 32) * sizeof(uint32_t);
	uint32_t hwirq_mask = 1 << (hwirq % 32);

	if (enable)
		writel(readl(reg) | hwirq_mask, reg);
	else
		writel(readl(reg) & ~hwirq_mask, reg);
}

static void plic_irq_unmask(int hwirq)
{
#ifdef RX_DIAG
    net_irq = hwirq;
#endif
	int enable = 1;
	writel(enable, plic_regs + PRIORITY_BASE + hwirq * PRIORITY_PER_ID);
    struct plic_handler *handler = &plic_handlers;

    if (handler->present) plic_toggle(handler, hwirq, enable);
}

/*
 * Handling an interrupt is a two-step process: first you claim the interrupt
 * by reading the claim register, then you complete the interrupt by writing
 * that source ID back to the same claim register.  This automatically enables
 * and disables the interrupt, so there's nothing else to do.
 */
uint32_t plic_claim(void)
{
	struct plic_handler *handler = &plic_handlers;
	void *claim = handler->hart_base + CONTEXT_CLAIM;

    uint32_t id = readl(claim);
#ifdef RX_DIAG
    if (id == net_irq)
        ++net_claims;
    else if (id == 0)
        ++empty_claims;
    else
        ++other_claims;
#endif
    return id;
}

void plic_complete(int hwirq)
{
	struct plic_handler *handler = &plic_handlers;

    writel(hwirq, handler->hart_base + CONTEXT_CLAIM);
#ifdef RX_DIAG
    if ((unsigned)hwirq == net_irq)
        ++net_completes;
#endif
}

int plic_init(uint64_t plic_regs_addr, uint32_t nr_irqs)
{
    plic_regs = (void *)plic_regs_addr;

    struct plic_handler *handler;
    int hwirq;
    uint32_t threshold = 0;

    handler = &plic_handlers;
    if (handler->present) {
        printk("handler already present.\n");
        threshold = 0xffffffff;
        goto done;
    }

    handler->present     = true;
    handler->hart_base   = plic_regs + CONTEXT_BASE;
    handler->enable_base = plic_regs + ENABLE_BASE;

done:
    /* priority must be > threshold to trigger an interrupt */
    writel(threshold, handler->hart_base + CONTEXT_THRESHOLD);
    for (hwirq = 1; hwirq <= nr_irqs; hwirq++) plic_toggle(handler, hwirq, 0);

	if (hwirq > PLIC_E1000_QEMU_IRQ)
	{
		// Set the priority for PLIC_E1000_IRQ on QEMU
		plic_irq_unmask(PLIC_E1000_QEMU_IRQ);		
	}
	else
	{
		// Set the priority for PLIC_E1000_IRQ on PYNQ
		plic_irq_unmask(PLIC_E1000_PYNQ_IRQ);		
	}

    return 0;
}
