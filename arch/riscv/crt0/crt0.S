#include <asm.h>

.section ".entry_function","ax"
ENTRY(_start)

    /* TODO: [p1-task3] setup C runtime environment for the user program */
    addi sp,sp,-16
    sd ra,0(sp)
    la t0,__bss_start
    la t1,__BSS_END__

    bss_zero:
     bgeu t0,t1,bss_zero_over
     sb zero,0(t0)
     addi t0,t0,1
     j bss_zero

    
    /* TODO: [p1-task3] enter main function */
    bss_zero_over:
     call main
     call sys_exit
    /************************************************************/
    /* TODO: [P3] call sys_exit */
    /************************************************************/
// while(1) loop, unreachable here
loop:
    wfi
    j loop

END(_start)
