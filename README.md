# Project 5 网络设备驱动

`Project5` 从 P4 的双核虚拟内存版本（`6b5b8b1`）起步，在 `a964f9a` 合入课程 P5 startcode（`9c2386a`）。**Task 1–3 已通过双核 QEMU 功能测试**，覆盖轮询发送、跨环接收，以及收发进程的阻塞与中断唤醒。

## 构建与启动

在仓库根目录执行 `make run-smp`，到 U-Boot 的 `=>` 提示符输入 `loadbootm`。看到 `root@UCAS_OS` 即可使用 shell。默认镜像包含 shell 和 P5 的 `fly`、`send`、`recv`、`recv2`。[测试程序](test/test_project5)

`make run-net` 挂载 E1000，`make debug-net` 同时启用 GDB。两个目标默认使用课程 QEMU 的 TAP 脚本和 `tap0` 接口。[构建配置](Makefile)

## 开发记录

| 任务 | 实现 |
|---|---|
| Task 1 轮询发送（`e474af3`） | 映射 E1000 的 MMIO 寄存器，初始化发送描述符环，接通 `sys_net_send()`。 |
| Task 2 轮询接收（`bd68a05`） | 初始化 64 项接收描述符环，接收时记录每帧长度、回收描述符并更新 `RDT`。`sys_net_recv()` 可以一次接收多帧。 |
| Task 3 接收中断（`6be5da6`） | 接收环内就绪的描述符不足一半时阻塞进程。`RXDMT0` 到达后唤醒等待者，恢复接收。 |
| Task 3 发送中断（`6203c38`） | 发送环满时启用 `TXQE`，重试仍忙则阻塞。中断处理关闭 `TXQE` 并唤醒等待者，发送进程恢复后重试原帧。 |

主核从设备树取得 E1000 和 PLIC 地址并初始化设备。外部中断处理通过 PLIC claim 取得中断号，分发网卡中断后执行 completion。[设备映射](kernel/mm/ioremap.c) · [主核初始化](init/main.c) · [E1000 驱动](drivers/e1000.c) · [网络系统调用](kernel/net/net.c) · [外部中断入口](kernel/irq/irq.c) · [PLIC 驱动](drivers/plic.c)

合并时保留了课程网络系统调用号 `NET_SEND=63`、`NET_RECV=64`，P4 的 `THREAD_JOIN` 调整为 `65`。复用调用线程等待的 P4 用户程序时，需要用本分支的用户库重新编译。为容纳 `recv2` 的可加载段，镜像工具和内核加载器的单应用内存上限均从 64 KiB 调为 256 KiB。

## 双核 QEMU 网络测试

宿主机上的 `pktRxTx` 可以通过 TAP 和 QEMU 收发以太网帧。用两个终端进行测试。终端 A 在仓库根目录启动 QEMU，此处关闭桥接脚本，直接在宿主机上收发。[课程工具说明](tools/pkt-rx-tx-master/README.md)

```bash
make run-net QEMU_NET_OPT='-netdev tap,id=mytap,ifname=tap0,script=no,downscript=no -device e1000,netdev=mytap'
```

在终端 A 的 U-Boot 提示符 `=>` 输入 `loadbootm`，等待 `root@UCAS_OS`。在终端 B 的宿主机 shell 中，从仓库根目录执行下面两行。

```bash
sudo ip link set dev tap0 up
cd tools/pkt-rx-tx-master
```

启动 `pktRxTx` 时按名称选择 `tap0` 对应的编号。若启动 QEMU 时 `tap0` 报 `Device or resource busy`，可以在启动命令和 `ip link` 命令中换成空闲的 TAP 名称，并在工具里选择这个接口。每轮接收测试从空接收环开始，使用新启动的 QEMU 并只运行一个接收进程。

| 任务 | 操作 | 通过标志 |
|---|---|---|
| Task 1 发送 | 终端 B 运行 `sudo ./pktRxTx -m 3`。选好接口后，在终端 A 执行 `exec send`。 | QEMU 显示 `totally send package 4/4`，宿主机的接收计数增加 4 帧。 |
| Task 2 跨环接收 | 终端 A 执行 `exec recv2 -n72 -l80 -c &`。终端 B 运行 `sudo ./pktRxTx -m 1`，选好接口后在工具提示符输入 `send 104`。 | 第一次接收完成，显示 `packet 71`，载荷含 `Requests: 71`。72 帧超过一圈的 64 项描述符。多发的帧给当前版本的半环唤醒留出余量。 |
| Task 3 接收中断 | 终端 A 执行 `exec recv2 -n1 -l80 -c &`。终端 B 运行 `sudo ./pktRxTx -m 1`，选好接口后输入 `send 10`。回终端 A 执行 `ps`，再到终端 B 输入 `send 30`。 | 补发前，接收进程的首轮接收仍在等待，`ps` 的 `STATUS` 列为 `0`（`TASK_BLOCKED`）。补发后累计 40 帧，超过 32 帧半环阈值，原 `recv2` 在 `RXDMT0` 唤醒后开始显示 `iteration` 和收到的包。 |

### Task 3 发送环满测试记录

测试使用独立的双核 QEMU 和临时镜像，镜像里的发送程序连续提交 80 帧。先验证正常发送，再通过 QEMU qtest 暂停 E1000 的发送单元，使描述符环填满。实测 `ps` 显示发送进程 `STATUS=0`，`TDH=16`、`TDT=15`，`IMS=0x12`。恢复发送单元后，`TXQE` 唤醒原进程，宿主机按顺序收齐 80 帧，逐帧核对载荷且每帧只出现一次。最终 `IMS=0x10`，表示已关闭 `TXQE`，同时保持 `RXDMT0` 启用。

---

# Project 4 虚拟内存开发记录

**Task 1–5 的主测试用例均已通过双核 QEMU 和开发板验证。** 五项板测覆盖分页启动与用户进程、按需分页与内核锁、页面换出与换入、多线程邮箱和跨进程共享页。bootblock 改为分批读取内核后，已再次通过开发板启动测试。

## Task 1 在双核上开启分页并运行用户程序

本次实验在 P3 的双核调度、shell 和系统调用上加入 Sv39。开发分成两段：先让两个核都能在高地址执行内核，再给每个进程建立独立页表，从 shell 启动 fly。对应课程材料为《guide_book_p4.pdf》第 14–23 页和《操作系统研讨课-Lecture 4.pdf》第 17–20、23–24 页。下文的寄存器值和页表地址取自双核 QEMU 调试。

### 双核启动和临时恒等映射

按指导书正文第 15 页的建议，bootblock 每次调用 `BIOS_SDREAD` 最多读取 64 个扇区。本次构建的内核共 87 个扇区，先从第 1 扇区读 64 个到 `0x50202000`，再从第 65 扇区读余下 23 个到 `0x5020a000`。两次读取在内存中首尾相接。[内核读盘循环](arch/riscv/boot/bootblock.S)

P3 的 bootblock 直接跳到内核的 `_start`。P4 增加了分页前的入口 `_boot`，装载地址也从 `0x50201000` 移到 `0x50202000`，前面一页留给临时启动栈。启动顺序如下。

```text
bootblock.S              把内核读到 0x50202000，准备 a0～a3，跳入内核
kernel/start.S  _boot    设置临时栈，调用 boot_kernel
kernel/boot.c            主核建页表并开启分页，副核被唤醒后启用同一张根表
kernel/head.S   _start   从高地址执行，按核号切换到各自的高地址栈
init/main.c     main     主核初始化共享资源，双核同步，撤掉恒等映射
```

合并 P4 框架时，bootblock 仍按 P3 的约定，通过 `a0～a3` 传任务表地址、任务数、应用起始扇区和核号。框架里的 `_boot` 却用核号覆盖了 `a0`，而 `boot_kernel()` 也只向下传一个参数。修正时保留这四个寄存器，并让 C 函数和入口函数指针都显式传递四项，最后 `head.S` 仍从 `a3` 取核号。[bootblock](arch/riscv/boot/bootblock.S) · [分页前入口](arch/riscv/kernel/start.S) · [建表与传参](arch/riscv/kernel/boot.c)

早期根表在物理地址 `0x51000000`。开启分页时，PC 和临时栈还在低地址，因此先用 2 MiB 大页把 `[0x50000000, 0x51000000)` 恒等映射；同时建立高地址直接映射。以物理地址 `0x50202000` 为例，低地址通过 `root[1]`，高地址 `0xffffffc050202000` 通过 `root[0x101]`，两条路径访问同一份代码。

调试时在 GDB 中断在 `*main`，分别查看两核的 `a3 pc sp`。核 0 的栈顶为 `0xffffffc050500000`，核 1 为 `0xffffffc050501000`。确认两核的栈都已切换后，副核用 release 写入 `vm_ready_flag = 1`，主核用 acquire 读到后清零 `root[1]`。第一阶段用 `kernel_brake()` 暂停检查；接通用户进程后，主核在撤映射后创建一次 shell，再发布状态 2。两核随后各自刷新本核 TLB、设置定时器并进入调度。GDB 验证过低地址根项为零，高地址根项仍然有效。[高地址栈](arch/riscv/kernel/head.S) · [双核初始化](init/main.c)

### 从一张用户页到 shell

C-core 的用户入口改为 `0x10000`。shell 和 fly 可以链接到同一个入口，因为 CPU 调度它们时使用不同的根表。创建进程时按以下顺序准备资源。

1. **分配根表。** 从内核页分配器取一张 4 KiB 页，PCB 的 `pgdir` 保存它的内核虚拟地址（KVA）。`share_pgtable()` 将已经撤掉恒等映射的内核根表复制过来。各进程的根表独立，高地址根项指向同一张内核下级表。系统调用进入内核时仍使用当前进程的页表，所以要保留这条高地址取指路径。
2. **建映射、装镜像。** `alloc_page_helper(0x10000, pgdir)` 依次查 `root[0] → middle[0] → last[0x10]`。缺下级表时分配页表页，缺叶子时分配并清零用户页。PTE 填物理页号，返回给 loader 的是用户页对应的 KVA。loader 按 `mem_size` 建页，按 `app_size` 逐页复制镜像，其余字节保持为零。此前直接向用户入口 `0x200000` 写数据，曾在内核 `memset()` 触发写缺页。
3. **准备栈和参数。** 在 `0xf00010000` 下方映射一张用户栈页。内核用 `stack_kva + off` 写字符串和指针数组，写入数组的指针值取 `stack_va + off`。第一次启动 shell 的 GDB 实测为 `a0 = 1`、`a1 = 0xf0000fff0`、`argv[0] = 0xf0000ffea`，该处内容为 `"shell\0"`；初始 `sp = 0xf0000ffe0`，按 16 字节对齐。资源和初始现场准备成功后才分配 PID 并加入就绪队列。
4. **切换到用户态。** 调度器取 `kva2pa(next->pgdir) >> 12` 写入本核的 `satp`，刷新 TLB，随后调用 `switch_to()`。首次从 idle 切到 shell 时，GDB 看到 `satp` 从 `0x8000000000051000` 变为 `0x8000000000052001`，并命中用户入口 `0x10000` 的硬件断点。这两个寄存器数值是该次分配的结果。

[页分配与三级页表](kernel/mm/mm.c) · [用户程序装载](kernel/loader/loader.c) · [PCB、用户栈与调度切换](kernel/sched/sched.c)

### 创建失败和退出时的页回收

创建途中失败时，进程尚未运行，可以马上回收。退出进程的内核栈可能仍在使用，因此沿用 P3 的延后回收。两条路径都调用 `free_user_pgdir()`，只遍历根表用户半区的 0～255 项，按用户数据页、末级表、中间表、私有根表的顺序归还。用户栈已经包含在叶子项内；内核栈由 PCB 单独归还。

最初回收代码把 `middle[vpn1]` 写成 `root[vpn1]`，会走错一层并重复释放；根表若遍历全部 512 项，还会进入共享的内核分支。修正后用 GDB 记录释放函数收到的每个页地址，并和释放前的私有页表逐项核对。

| 验证场景 | 实际归还 |
|---|---|
| loader 一开始失败 | 1 张私有根表 |
| shell 第一页装好后，第二页失败 | 1 张程序页、2 张下级页表、1 张根表 |
| 程序装好，但用户栈映射失败 | 7 张页，包含已单独分配的内核栈 |
| 完整创建 shell，终止就绪进程后回收 | 4 张用户页、5 张私有页表、1 张内核栈，共 10 张 |

各场景中每张私有页只归还一次，共享内核根表和下级表内容保持一致。创建失败时 PID 和空闲 PCB 槽位也未被占用。

### 调试中遇到的问题

| 现象 | 定位与处理 |
|---|---|
| 输入 `loadbootm` 后连 bootloader 的提示都没有 | 当时用的是 `make run`，只启动了一个核。固件在等待副核回应。退出 QEMU 后改用 `make run-smp`，确认命令行带 `-smp 2`。 |
| 两个核的提示顺序和预想不同，部分字符重叠 | 每核 idle PCB 的光标独立。初始化中还混用了直接写终端的 `printv()` 和走屏幕缓冲区的 `printk()`。将 SMP 提示统一交给 `printk()`；判断启动进度时查看各核 PC、SP 和同步状态。 |
| shell 已经处于 RUNNING，却没有提示符，输入 ps 也没有回应 | GDB 定位到 `screen_write()` 中的 `strlen(buff)`，`scause=13`、`stval=0xf0000fd20`。字符串在 shell 栈上，陷阱入口清掉 SUM 后，S 态无法读取这个用户页。故障发生时已持有屏幕锁，异常诊断再次打印又会等待该锁。 |
| 在 `sret` 上单步，PC 先进入异常入口 | 该次 `scause=0x8000000000000005` 为时钟中断，`sepc=0x10000`。继续运行后命中了用户入口断点；只看一次单步的位置容易误判为取指缺页。 |

本阶段按指导书第 23 页处理 SUM：在陷阱入口先保存原 `sstatus`，随后给当前核设置 `SR_SUM`，返回时恢复保存值。这样 `sys_write` 可以读取当前用户页里的字符串。此实现的开放范围是整个陷阱处理期间。[陷阱入口](arch/riscv/kernel/entry.S) · [屏幕输出](drivers/screen.c)

### 双核 QEMU 验收

在 Linux 终端运行 `make run-smp`，到 U-Boot 的 `=>` 提示符执行 `loadbootm`。看到 shell 提示符后依次输入：

```text
ps
exec fly &
ps
kill 2
ps
clear
ps
```

这次实测中，启动后只有 PID 1 的 shell；后台启动 fly 后，七行 ASCII 小飞机在屏幕上移动，shell 仍能接收命令。一次 ps 采样看到 shell 在核 1、PID 2 的 fly 在核 0。kill 后飞机停止更新，进程表只剩 shell。clear 后旧图案和命令输出被清除，随后仍能执行 ps。复测时，kill 的参数取本次 ps 显示的 fly PID。

## Task 2 用户页按需分配

Task 1 在装载程序时为代码、数据和用户栈建立映射。Task 2 处理进程运行后首次访问的用户数据页。以指导书 §5.3 的 `rw` 为例，第一次写 `0xa0000320` 时，CPU 报写缺页（`scause=15`），`stval` 保存数据地址 `0xa0000320`，`sepc` 保存发起写操作的指令地址。

### 从缺页到重试原指令

1. `init_exception()` 将读缺页（13）和写缺页（15）注册到同一个 `handle_page_fault()`。处理函数检查保存的 `sstatus.SPP`，确认异常来自用户态，再将 `stval` 向下对齐到 4 KiB 页首。上例对应 `0xa0000000`。
2. `alloc_page_on_fault()` 使用当前进程的根页表。`get_or_create_leaf_slot()` 检查地址位于 Sv39 用户低半区，按三级 VPN 查找叶槽位，途中按需创建下级页表。叶项的 V 位为 0 时，`alloc_and_map_user_page()` 分配并清零物理页，将物理页号和属性填入该槽位。
3. 映射成功后，内核用 `local_flush_tlb_page()` 刷新本核该虚拟页的 TLB 项。异常返回路径恢复原 `sepc` 并执行 `sret`，CPU 重试刚才的访存指令。同一页内的后续访问直接使用已有映射。[异常处理](kernel/irq/irq.c) · [页表操作](kernel/mm/mm.c) · [异常返回](arch/riscv/kernel/entry.S)

Task 1 和 Task 2 共用查页表和分配物理页的代码。两者在遇到有效叶项时行为不同。装载器调用的 `alloc_page_helper()` 可以返回已有用户页的内核地址，供装载器继续写入。缺页入口 `alloc_page_on_fault()` 遇到有效叶项就返回 0。例如用户写只读页时，硬件也会报告写缺页，此时另分一页会覆盖原映射。当前内核将这类失败交给 `handle_other()` 打印现场并停机。

### 双核 QEMU 与 GDB 验收

分别在两个终端执行 `make debug-smp` 和 `make gdb`。在 GDB 设置下列断点并继续运行，在 QEMU 的 U-Boot 提示符执行 `loadbootm`，进入实验 shell 后输入 `exec rw 0x10800000 0x10800008`。

```gdb
break handle_page_fault if stval >= 0x10800000 && stval < 0x10801000
continue
```

断点覆盖整页，因此第二个地址如果也触发缺页，同样会被计数。第一次停住时用 `p/d scause`、`p/x stval` 和 `x/i regs->sepc` 查看原因、数据地址和指令，再用 `continue` 让程序完成。待两行结果均输出、确认没有 `Error!` 后，在 GDB 按 Ctrl-C，用 `info breakpoints` 查看命中次数。复测跨页场景时，去掉整页过滤条件以记录三个地址。[rw 测试程序](test/test_project4/rw.c)

| 场景 | 实测结果 |
|---|---|
| 同一进程写 `0x10800000` 和 `0x10800008` | 整页断点只命中 1 次。首次写的 `scause=15`、`stval=0x10800000`，本次构建的故障指令为 `0x100d2: sd a4,0(a5)`。两处写入均成功读回。 |
| `exec fly &` 后运行 `exec rw 0x10800000 0x80200000 0xa0000320` | 新启动的 rw 在这三个地址各触发 1 次写缺页，随后完成读回并输出 `Success!`。运行期间可见 fly 的飞机图案。 |
| 临时程序首次读取 `0x10900000` | 触发 1 次读缺页（`scause=13`）。页首两个字初值均为 0，随后在同页写入 `1234567` 并读回，全程只触发这一次缺页。该程序只加入了验收用临时镜像。 |

表中的缺页次数和寄存器值来自双核 QEMU 与 GDB。

## Task 3 进程内 FIFO 换出与换入

已实现按需数据页的 FIFO 换出、缺页换入和退出回收。每个进程最多保留两个按需数据页。第三个不同的页首次缺页时，内核沿驻留队列找到当前页表最早入队的页，将其整页写入交换槽。写盘成功后，旧叶项清除有效位，保留访问权限，用软件位标记已换出，并在原页框号字段记录槽号。内核刷新旧虚拟地址的本核 TLB，清零并复用原页框，把新页登记到队尾。进程退出时同时回收驻留页和已占用的交换槽。[缺页及回收实现](kernel/mm/mm.c)

QEMU 镜像在应用区末尾按扇区对齐后预留 128 个槽，每槽 4 KiB（8 个扇区）。主核初始化任务表后，根据应用在镜像中的末尾偏移计算交换区起点，因此起始扇区会随镜像内容变化。[镜像打包](tools/packimage.py) · [主核初始化](init/main.c)

双核 QEMU 中执行 `exec rw 0x10800000 0x80200000 0xa0000320`，程序输出 `Success!`。GDB 观察到第三次缺页选中了队首的 `0x10800000`。该次 GDB 验证使用的镜像中，槽 0 占第 197～204 扇区，磁盘上的 4096 字节与换出前保存的整页内容逐字节相同。旧 PTE 从 `0x148058df` 变成 `0x11e`，新虚拟页 `0xa0000000` 复用物理页框 `0x52016000`。退出回收后，槽 0 恢复空闲，该进程的驻留队列清空。

再次访问已换出的页时，缺页处理从无效叶项的 `_PAGE_SOFT` 标记识别换入请求。如果驻留页已满，先换出队首页以取得页框。`swap_in_page()` 从目标页的叶项取出槽号，将整页读入准备好的页框。读盘成功后才恢复原访问权限、写入新页框号并释放交换槽，随后将换入页登记到 FIFO 队尾。[换入实现](kernel/mm/mm.c)

### 双核 QEMU 换入测试

换入测试在同一进程中依次向 A（`0x10800000`）、B（`0x80200000`）、C（`0xa0000320`）写入不同值。写 C 会换出 A，随后直接读取 A，检查能否取回最初写入的 `0x1111`。以下三条命令在同一次启动中依次执行。[rw 测试程序](test/test_project4/rw.c)

| 顺序 | shell 命令 | 实测结果 |
|---|---|---|
| 1 | `exec rw swap` | 打印 `C written, reading A`，随后打印 `swap-in passed`。 |
| 2 | `exec rw 0x10800000 0x80200000 0xa0000320` | 三个地址均完成写入和读回，输出 `Success!`。 |
| 3 | `exec rw swap` | 新启动的 rw 再次输出 `swap-in passed`，返回 shell。 |

## Task 4 多线程邮箱

调度器以 TCB 为单位调度和阻塞线程。同一进程的线程共用页表，各自拥有用户栈和内核栈。双核 QEMU 中，三个邮箱进程各用一个线程发送、一个线程接收，六个线程的收发计数持续增长。邮箱程序的收发循环不会自然结束，另用短线程验证了先等待后退出、先退出后等待，以及连续 64 轮创建和回收。[线程创建与回收](kernel/sched/sched.c) · [邮箱测试](test/test_project4/mailbox.c)

## Task 5 跨进程共享页

`sys_shmpageget(key)` 在调用进程的页表中寻找空闲虚拟页。首次申请某个 key 时分配并清零物理页，后续申请同一 key 时映射到已有页框。显式解除映射和进程退出都会按映射数回收，最后一条映射消失时才释放页框并清空共享记录。[共享页管理与进程退出回收](kernel/mm/mm.c)

| 双核 QEMU 测试 | 实测结果 |
|---|---|
| 在实验 shell 中运行 `exec consensus` | 解除映射并写入旧地址后，程序能再次取得共享页。初始进程及其创建的 8 个进程完成选举，9 个 PID 均打印了 `exited!`。[课程测试](test/test_project4/consensus.c) |
| 临时父子进程测试 | 子进程写入 `73` 后直接退出，父进程等待结束后仍读到 `73`。父进程解除最后一条映射并重新申请同一 key，读到初值 `0`，测试输出 `REAP_OK`。 |
