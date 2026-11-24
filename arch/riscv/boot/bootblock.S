#include <asm/biosdef.h>
#include <csr.h>

// os size location (os_size could be sectors [p1-task3] or bytes [p1-task4])
.equ os_size_loc, 0x502001fc

// kernel address (move kernel to here, and jmp here to start kernel)
.equ kernel, 0x50202000
.equ max_read_sectors, 64

// BIOS function entry (jump here to use BIOS APIs)
.equ bios_func_entry, 0x50150000

// app info 暂存区
.equ app_info_buffer,0x50400000

.text
.global main

main:
	// fence on all memory and I/O
	fence
    // a0 is mhartid
    mv s3,a0
	bnez s3, secondary

	// TODO: [p1-task1] call BIOS to print string "It's bootblock!"
	la a0,msg
	li a7,BIOS_PUTSTR
	jal bios_func_entry

	// s0: 下一批的目标地址，s1: 剩余扇区数，s2: 下一批的起始扇区
	li s0, kernel
	li t0, os_size_loc
	lhu s1, 0(t0)
	beqz s1, stop
	li s2, 1
read_kernel_batch:
	li s4, max_read_sectors
	bgeu s1, s4, read_kernel_sectors
	mv s4, s1
read_kernel_sectors:
	mv a0, s0
	mv a1, s4
	mv a2, s2
	li a7, BIOS_SDREAD
	jal bios_func_entry
	bnez a0, stop

	sub s1, s1, s4
	add s2, s2, s4
	slli t0, s4, 9       // 每个扇区占 512 字节
	add s0, s0, t0
	bnez s1, read_kernel_batch
	//--------------------------------------------------------------------
	// TODO: [p1-task4] load task-related arguments and pass them to kernel
	// 首扇区元数据：
    // +0：应用镜像起始扇区，4 字节
    // +4：App Info 字节偏移，4 字节
    // +8：应用数量，2 字节
    li t0, 0x502001f2

    // s1 保存应用数量；在计算长度和读盘之前检查上限
    lhu s1, 8(t0)
    li t1, 16
    bgtu s1, t1, stop

    // s0 保存 App Info 在磁盘镜像中的字节偏移
    // 字段只保证 2 字节对齐，因此用两个 lhu 拼成 32 位
    lhu s0, 4(t0)
    lhu t1, 6(t0)
    slli t1, t1, 16
    or s0, s0, t1

    // s2 保存应用镜像起始扇区
    lhu s2, 0(t0)
    lhu t1, 2(t0)
    slli t1, t1, 16
    or s2, s2, t1

    // BIOS 参数 a2：App Info 的起始扇区
    srli a2, s0, 9

    // s0 改为保存扇区内偏移，BIOS 返回后还需要使用
    andi s0, s0, 511

    // info_size = tasknum * sizeof(task_info_t)
    // 当前每条 task_info_t 为 56 字节
    li t1, 56
    mul t1, s1, t1

    // a1 = ceil((扇区内偏移 + info_size) / 512)
    add a1, s0, t1
    addi a1, a1, 511
    srli a1, a1, 9

    // 暂存区只能容纳 3 个扇区
    li t1, 3
    bgtu a1, t1, stop

    // 没有应用时不需要读表
    beqz s1, pass_task_args

    // 将覆盖 App Info 的完整扇区读入暂存区
    li a0, app_info_buffer
    li a7, BIOS_SDREAD
    jal bios_func_entry

    // 当前课程 QEMU 固件：返回 0 表示成功
    bnez a0, stop

pass_task_args:
    // 设置传给内核的参数，必须在最后一次 BIOS 调用之后设置
    li a0, app_info_buffer
    add a0, a0, s0       // a0：有效任务表地址
    mv a1, s1           // a1：应用数量
    mv a2, s2           // a2：应用镜像起始扇区
    mv a3, s3           // a3:核id


	// TODO: [p1-task2] jump to kernel to start UCAS-OS
	j kernel
	/************************************************************/
secondary:
	/* TODO [P3-task3]: 
	 * 1. Mask all interrupts
	 * 2. let stvec pointer to kernel_main
	 * 3. enable software interrupt for ipi
	 */
    li t0,SR_SIE
    csrc CSR_SSTATUS,t0
    csrw CSR_SIE,zero

    li t0,kernel
    csrw CSR_STVEC,t0

    li t0,SIE_SSIE
    csrw CSR_SIE,t0

    li a0,0
    li a1,0
    li a2,0
    mv a3,s3

    li t0,SR_SIE
    csrs CSR_SSTATUS,t0
wait_for_wakeup:
	wfi
	j wait_for_wakeup

	/************************************************************/
// while(1) --> stop here
stop:
	j stop
	nop

.data

msg: .string "It's jizekai's bootloader...\n\r"

