#include <asm.h>

.section ".entry_function","ax"
ENTRY(_start)

    /* TODO: [p1-task3] setup C runtime environment for the user program */
    addi sp,sp,-16
    sd ra,0(sp)
    // BSS 由内核在程序映像首次加载时初始化。
    // 同名实例共享映像，不能在每个实例启动时再次清零。
    //la t0,__bss_start
    //la t1,__BSS_END__

    //bss_zero:
     //bgeu t0,t1,bss_zero_over
     //sb zero,0(t0)
     //addi t0,t0,1
     //j bss_zero

    
    /* TODO: [p1-task3] enter main function */
    //bss_zero_over:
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
