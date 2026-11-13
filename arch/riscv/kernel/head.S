/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2012 Regents of the University of California
 */

#include <asm.h>
#include <csr.h>

#define KERNEL_STACK		0xffffffc050500000
#define SECONDARY_KERNEL_STACK 0xffffffc050501000

.section ".entry_function","ax"
ENTRY(_start)
  /* Mask all interrupts */
  li t0,SR_SIE
  csrc CSR_SSTATUS,t0
  csrw CSR_SIE, zero
  csrw CSR_SIP, zero
  csrw CSR_SSCRATCH,zero

  bnez a3,secondary_start

  /* TODO: [p1-task2] clear BSS for flat non-ELF images */
  la t0,__bss_start
  la t1,__BSS_END__

  bss_zero:
   bgeu t0,t1,bss_zero_over
   sb zero,0(t0)
   addi t0,t0,1
   j bss_zero

  bss_zero_over:
   li sp,KERNEL_STACK
   j enter_main

  secondary_start:
    li sp,SECONDARY_KERNEL_STACK

  /* TODO: [p1-task2] setup C environment */
  enter_main:
    call main

loop:
  wfi
  j loop

END(_start)
