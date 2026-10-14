# RISC-V 操作系统实验记录：进程调度与系统调用

> 实验状态：最终验收通过（由实验完成者确认）。本文依据当前工作区实现整理，记录实现方法、构建运行方式和调试经验；验收结论不等同于本文整理过程中重新执行了一次完整验收。
>
> 本文为脱敏记录：不记录个人姓名、学号、账号、本机绝对路径或含身份信息的原始启动日志。文件链接使用仓库相对路径，命令默认在项目根目录执行。脱敏范围为本 README，不代表整个仓库及 Git 历史已完成脱敏；课程框架的版权声明保持原样。

## 1. 实验目标与最终进度

本实验在已有镜像制作、引导和应用加载机制上，实现多个进程的创建、上下文切换、互斥同步、用户态系统调用、睡眠、时钟抢占和基于进度反馈的调度。

| 阶段 | 实现内容 | 当前状态 |
| --- | --- | --- |
| 镜像与启动基础 | ELF 提取、双镜像布局、任务表、按名字加载应用 | 已实现，作为本实验基础 |
| Task 1 | PCB、初始栈、就绪队列、主动让出与上下文切换 | 已实现；最终版本已演进为用户态与抢占式调度 |
| Task 2 | 自旋锁、同 key 互斥锁、阻塞与唤醒 | 已实现 |
| Task 3 | 异常现场、U 模式启动、ecall、系统调用分发、睡眠 | 已实现 |
| Task 4 | 定时器中断、抢占调度、空闲进程与到期唤醒 | 已实现 |
| Task 5 | 工作量反馈、每步开销估计、加权虚拟运行时间调度 | 已实现 |
| 最终验收 | 本次实验整体验收 | 已通过，依据实验完成者确认 |

当前代码快照的配置：

- `PROJECT_IDX = 2`，测试程序来自 `test/test_project2/`。
- Makefile 默认编译并打包该目录中的全部 `.c` 应用。
- `init_pcb()` 当前只为 `fly1`～`fly5` 创建进程；其他程序即使在镜像里也不会启动。
- `TIMER_INTERVAL = 20000`，单位为硬件时间计数 tick，不能直接当作毫秒。
- 五架小飞机的起点均为 `0`，`CYCLE_PER_MOVE` 分别为 `10、20、30、40、50`。
- 小飞机测试中的主动 `sys_yield()` 保持注释，依靠时钟抢占推进。

这些是记录整理时的配置，不代表每个阶段的验收都使用同一组参数。文中不补写未保存的评分、精确速度或验收截图。

## 2. 环境、构建与关键文件

使用 Linux 主机、GNU Make、主机 GCC、Python 3、RISC-V 交叉工具链，以及课程配套 QEMU/U-Boot。交叉工具链前缀为 `riscv64-unknown-linux-gnu-`。编译选项包括 `-O0`、`-ggdb3`、`-mcmodel=medany`，便于源码调试。

QEMU 使用 `virt` 机器、256 MiB 内存及 VirtIO 块设备。Makefile 含课程专用参数 `-d oslab`，应使用匹配的课程 QEMU。可通过 `DIR_OSLAB`、`QEMU`、`UBOOT` 等 Make 变量适配本机环境，无需在记录中公开个人目录。

| 文件 | 作用 |
| --- | --- |
| [Makefile](./Makefile) | 编译、镜像、运行与调试入口 |
| [tools/createimage.c](./tools/createimage.c) | 提取 ELF 可加载段，生成镜像和任务表 |
| [tools/packimage.py](./tools/packimage.py) | 合并 QEMU 磁盘镜像 |
| [bootblock.S](./arch/riscv/boot/bootblock.S) | 加载内核、读取任务表、传递启动参数 |
| [head.S](./arch/riscv/kernel/head.S) | 清零内核 BSS，设置栈并进入 C 入口 |
| [init/main.c](./init/main.c) | 任务信息、PCB、初始现场和内核初始化 |
| [loader.c](./kernel/loader/loader.c) | 根据任务名读盘加载应用 |
| [sched.h](./include/os/sched.h)、[list.h](./include/os/list.h) | PCB、现场结构与双向循环链表 |
| [sched.c](./kernel/sched/sched.c)、[time.c](./kernel/sched/time.c) | 调度、运行时间统计、阻塞、睡眠与唤醒 |
| [entry.S](./arch/riscv/kernel/entry.S)、[trap.S](./arch/riscv/kernel/trap.S) | 上下文切换、异常入口与恢复 |
| [irq.c](./kernel/irq/irq.c) | 异常/中断分发和定时器处理 |
| [lock.c](./kernel/locking/lock.c) | 自旋锁和阻塞式互斥锁 |
| [内核 syscall.c](./kernel/syscall/syscall.c)、[用户 syscall.c](./tiny_libc/syscall.c) | 系统调用两端 |
| [screen.c](./drivers/screen.c)、[printf.c](./tiny_libc/printf.c) | 屏幕缓冲、串口刷新与格式化输出 |

基本命令：

```bash
make image          # 生成 QEMU 使用的 build/image
make run            # 重新制作镜像并启动 QEMU
make debug          # 重新制作镜像，启动并暂停 CPU，等待 GDB
make gdb            # 另一个终端执行，加载内核符号并连接 :1234
make board-image    # 生成上板用的 kernel_image 和 app_image
```

`make board-image` 仅制作镜像。写入实体磁盘是另外的部署步骤，需要按实际设备配置，本文不记录个人设备标识或提供固定磁盘写入命令。

## 3. 镜像制作与应用加载

### 3.1 从 ELF 到磁盘镜像

构建先生成 `bootblock`、内核 ELF `main` 和各个应用 ELF，然后在构建目录执行类似命令：

```bash
./createimage --extended bootblock main fly print1 print2
```

`createimage` 只处理命令行传入的文件，不扫描测试目录，也不读取 `init_pcb()` 的运行名单。前两个文件属于引导和内核，后面的文件依次对应任务表下标 `0、1、2……`。

处理过程：

1. 读取 `Elf64_Ehdr`，取得 `e_entry`、`e_phoff`、`e_phnum`、`e_phentsize`。
2. 通过 `e_phoff + ph * e_phentsize` 定位每个程序头。
3. 仅处理 `PT_LOAD` 段，从 ELF 的 `p_offset` 处复制 `p_filesz` 字节。
4. bootblock 和内核写入 `kernel_image`；bootblock 补齐到 512 字节。
5. 应用内容连续写入 `app_image`，应用之间不逐个做扇区对齐。
6. 将应用信息表追加到 `kernel_image` 尾部，再回填首扇区元数据。
7. `packimage.py` 在内核镜像后补齐到扇区边界，追加应用镜像，最后补齐整个磁盘镜像。

ELF 调试信息不被完整复制进磁盘镜像，所以 GDB 调试要保留原 ELF 文件。BSS 不按 `p_memsz - p_filesz` 写入镜像，由内核和用户启动代码分别清零。

```text
build/image
┌────────────────────────────────┐
│ bootblock + 元数据，合计512字节 │
├────────────────────────────────┤
│ 内核可加载内容                 │
├────────────────────────────────┤
│ task_info_t 数组               │
├────────────────────────────────┤
│ 补零至扇区边界                 │
├────────────────────────────────┤ ← app_base_sector × 512
│ 应用0、应用1、应用2……          │
├────────────────────────────────┤
│ 末尾扇区补零                   │
└────────────────────────────────┘
```

首扇区元数据按小端写入：

| 偏移 | 字节数 | 含义 |
| --- | --- | --- |
| `0x1f2` | 4 | 应用镜像起始扇区 |
| `0x1f6` | 4 | 任务表相对镜像起点的字节偏移 |
| `0x1fa` | 2 | 应用数量 |
| `0x1fc` | 2 | 内核内容占用扇区数，向上取整 |
| `0x1fe` | 2 | `55 aa` 引导签名 |

### 3.2 任务表和 ID

每条 `task_info_t` 为 48 字节：

```c
char name[32];
uint32_t imageoffset;
uint32_t app_size;
uint64_t app_entry_loc;
```

`imageoffset` 相对 `app_image` 起点；`app_size` 是实际打包字节数；`app_entry_loc` 来自 ELF 入口，当前加载器也将其用作目标加载地址。

任务表下标由打包顺序决定，不是程序的永久编号。当前 PCB 使用 `pcb[i].pid = i + 1`，因此表下标与 PID 也不能混为一谈。按默认文件集合和排序，`fly` 是下标 0，`fly1`～`fly5` 是下标 1～5；当前仅启动五架小飞机时，PID 为 2～6。改变构建列表后应重新检查任务表。

### 3.3 启动后从磁盘到内存

bootblock 从扇区 1 读取内核到 `0x50201000`，把任务表所在扇区读到 `0x50400000` 暂存区，并通过 `a0/a1/a2` 传递有效任务表地址、任务数量和应用起始扇区。`head.S` 清零 BSS、设置内核栈后调用 `main()`；`init_task_info()` 校验范围并复制任务表。

`load_task_img(name)` 按名称查表，计算：

```text
起始扇区 = app_base_sector + imageoffset / 512
扇区内偏移 = imageoffset % 512
读取扇区数 = ceil((扇区内偏移 + app_size) / 512)
```

先整扇区读入临时缓冲区，再从扇区内偏移处复制 `app_size` 字节到入口地址。之后建立 PCB 和初始现场，真正执行应用由调度器完成。

当前镜像生成器连续拼接段，没有按每段 `p_vaddr` 重建任意地址间隙，因此依赖本实验链接布局；这不是通用 ELF 加载器。

## 4. Task 1：PCB、队列与上下文切换

`init_pcb()` 加载选中的应用，为每个应用分配独立的内核栈和用户栈，设置 PID、READY 状态、光标和调度统计字段，并加入就绪队列。`pid0_pcb` 表示初始内核执行流，也作为没有普通就绪进程时的空闲后备。

队列采用双向循环链表，运行中的普通进程不留在就绪队列。`list_del()` 删除节点后将其恢复为自环，便于安全复用。调度时只把仍为 RUNNING 的普通进程重新置为 READY 并入队，BLOCKED 进程不重新加入就绪队列。

`switch_to(prev, next)` 在旧内核栈保存 `ra、sp、s0～s11`，将现场地址写入旧 PCB 的 `kernel_sp`，再恢复新进程的栈和寄存器，设置 `tp = next` 并返回。切换现场共 14 个 64 位槽位，即 112 字节。

`current_running` 绑定在 `tp` 寄存器。各进程的栈保留在原内存位置，切换时不复制整份栈。最终版本的进程首次启动还需要异常现场，见 Task 3。

![上下文切换原理](./docs/review/switch-context.svg)

早期非抢占式阶段依赖应用主动 yield；最终版本已经加入时钟抢占和反馈策略。不能只取消一行 `sys_yield()` 注释，就把最终版本等同于早期阶段。

## 5. Task 2：锁、阻塞与唤醒

自旋锁使用 `atomic_swap()` 实现尝试获取和释放。互斥锁按 key 查找或分配，同一 key 返回同一个索引，锁表满时返回 `-1`。

获取互斥锁时循环尝试原子获取：失败就调用 `do_block()`，进入该锁的等待队列并让出 CPU。释放时先解锁，再唤醒一个等待者。当前策略是“唤醒后重新竞争”，不是把锁直接交给等待者，因此恢复后必须继续检查获取结果。

```text
RUNNING → 获取失败 → BLOCKED / 锁等待队列
                         ↓ 释放者唤醒
                       READY / 就绪队列
                         ↓ 被调度
                       再次尝试获取锁
```

`do_unblock()` 删除等待队列节点、设置 READY 并加入就绪队列。唤醒不代表立即执行，也不代表已经持锁。加入反馈调度后，唤醒还会把过小的 `vruntime` 提升到 `min_vruntime`，避免长期睡眠或阻塞的进程携带过低历史值。

![阻塞与唤醒](./docs/review/block-wakeup.svg)

## 6. Task 3：异常、用户态、系统调用与睡眠

### 6.1 两层初始现场

最终版本在内核栈上构造两层现场：

- `regs_context_t`：32 个通用寄存器槽位和 4 个 CSR 字段，共 288 字节。
- `switchto_context_t`：14 个槽位，共 112 字节。

若内核栈顶为 `K`，异常现场在 `K - 288`，切换现场在 `K - 400`。用户栈单独分配。

初始设置：用户 `sp` 指向用户栈顶，`sepc` 指向应用入口，`sstatus = SR_SPIE`，即 SPP 清零、SPIE 置位；切换现场的 `ra` 指向 `ret_from_exception`。首次被调度后沿以下路径启动：

```text
switch_to → ret_from_exception → 恢复用户现场 → sret → 应用 _start → 用户 main
```

![用户态首次启动](./docs/review/user-start.svg)

### 6.2 异常入口和恢复

`setup_exception()` 设置 `stvec`，初始化 `sscratch` 并开启 `sstatus.SIE`。汇编入口通过 `tp/sscratch` 配合区分用户陷入与内核陷入，准备合适的栈，保存通用寄存器以及 `sstatus、sepc、stval、scause`，再进入 C 分发函数。

在内核执行期间 `sscratch` 为 0；返回用户态之前，将 PCB 指针写入 `sscratch`，以便下次从用户态陷入时找到内核栈。返回时恢复现场并执行 `sret`。硬件不会替软件自动压入所有通用寄存器，也不会自动完成本实验所需的栈切换。

### 6.3 系统调用链

```text
用户 sys_* → invoke_syscall → ecall
    → exception_handler_entry → interrupt_helper
    → handle_syscall → syscall[] 对应服务
    → 返回值写入保存的 a0 → 恢复现场 → sret
```

用户通过 `a7` 传递编号，`a0～a4` 传递五个参数。内核从异常现场的 `regs[17]` 读取编号，检查范围与空表项，从 `regs[10]～regs[14]` 读取参数，并将返回值写回 `regs[10]`。

当前处理函数在服务调用前将保存的 `sepc` 加 4，避免返回后再次执行同一条 ecall；这个规则仅用于 ecall，不适用于所有中断或异常。非法编号或未注册调用返回 `-1`。

已接通让出 CPU、屏幕操作、互斥锁、tick/时钟频率查询、睡眠和调度工作量反馈接口。

### 6.4 睡眠

`do_sleep()` 设置 `wakeup_time = get_timer() + sleep_time`，将进程加入睡眠队列并阻塞。`check_sleeping()` 在调度器中遍历睡眠队列，唤醒到期者；遍历前保存下一个节点，避免删除节点破坏遍历。

当前时间以 `get_ticks() / time_base` 的整数秒表示，存在秒边界取整误差。验收通过不意味着已经实现严格“至少睡满指定秒数”的高精度计时；如需该语义，可进一步使用 tick 级截止时间。

## 7. Task 4：时钟抢占

初始化阶段设置第一次事件：

```c
bios_set_timer(get_ticks() + TIMER_INTERVAL);
```

定时器中断处理先安排下一次事件，再调用 `do_scheduler()`。先重设再切换，避免处理函数因切到其他进程而迟迟不能安排后续中断。

调度流程为：

1. 保存当前 PCB 指针，累计本段运行时间和虚拟运行时间。
2. 检查并唤醒到期睡眠进程。
3. 将仍为 RUNNING 的普通进程放回就绪队列。
4. 就绪队列为空时选择 pid0，否则由 `pick_next()` 选出进程并出队。
5. 设置新进程 RUNNING，记录本次运行起点。
6. 新旧进程不同时调用 `switch_to()`；相同时继续执行。

pid0 在主循环中开启中断源并执行 `wfi`，没有普通就绪进程时等待后续中断。当前 `enable_preempt()` 使用全 1 掩码设置 `sie`，不能把它描述成只设置 STIE；`sstatus.SIE` 与 `sie` 是不同层次的中断控制。

当前间隔为 20000 ticks，对应秒数为 `20000 / time_base`。修改间隔影响抢占频率和开销，但不会自动保证终端动画均匀刷新。

## 8. Task 5：基于反馈的加权调度

### 8.1 反馈含义与测量

五架小飞机在每步移动前上报 `sys_set_sche_workload(60 - i)`，表示本轮剩余步数。PCB 增加：

| 字段 | 用途 |
| --- | --- |
| `workload`、`round_steps` | 上次反馈和本轮步数 |
| `period_ticks`、`total_ticks` | 当前运行段起点和采样周期累计运行 tick |
| `step_cost` | 平滑后的每步开销 |
| `vruntime` | 加权虚拟运行时间 |
| `sched_weight` | 当前权重 |

在调度或上报反馈时调用 `account_running()`，按本进程实际运行段累计时间，不把它等待其他进程的整个墙钟时间计入。测量仍可能包含相关内核服务和刷新成本，不能把它当作纯用户计算指令耗时。

首次上报建立采样周期。当反馈从 `1` 跳回大于 `1` 时，判断上一轮结束，计算：

```text
sample = max(1, total_ticks / round_steps)
首次：step_cost = sample
后续：step_cost = (3 × old_step_cost + sample) / 4
```

这种平滑降低单轮测量波动。反馈不下降等其他重置情况会重建采样计数；实现主要针对当前测试的递减及回绕模式，不声称支持任意业务进度协议。

### 8.2 权重与选择规则

从就绪进程中找最小非零 `step_cost` 作为 `base`：

```text
unit = max(base / 16, 1)
有有效测量：weight = clamp(step_cost / unit, 1, 256)
没有有效测量：weight = 16
vruntime += elapsed × (1 << 20) / weight
```

`pick_next()` 每次选择 `vruntime` 最小的就绪进程。每步更耗时的进程获得较大权重，虚拟时间增长较慢，因而有更多运行机会；该方法调整长期 CPU 分配，而不是保证每一帧同时完成。整数取整、权重上限和显示开销都会影响精确比例。

调度器没有读取应用源码中的 `CYCLE_PER_MOVE` 来预先分配权重。当前测试参数为：

| 程序 | 起点 | 每步循环次数 | 绘制行坐标 |
| --- | --- | --- | --- |
| `fly1` | 0 | 10 | 5～7 |
| `fly2` | 0 | 20 | 8～10 |
| `fly3` | 0 | 30 | 11～13 |
| `fly4` | 0 | 40 | 14～16 |
| `fly5` | 0 | 50 | 17～19 |

默认权重的进程仍参与同一调度器。大飞机 `fly` 不上报反馈，所以保持默认权重，但仍会被抢占，其 CPU 份额也会受到其他进程权重和就绪状态影响。

## 9. 选择编译、打包和运行的程序

这三个动作需要区分：Makefile 决定编译与打包列表；`init_pcb()` 决定从镜像中启动哪些应用。

### 9.1 控制最终镜像内容

当前 Makefile 支持直接覆盖 `SRC_USER`，尚未增加 `APPS` 变量。仅传入 `APPS=...` 不会改变当前规则。

例如只打包五架小飞机，与当前内核运行名单一致：

```bash
make clean
make image SRC_USER="test/test_project2/fly1.c test/test_project2/fly2.c test/test_project2/fly3.c test/test_project2/fly4.c test/test_project2/fly5.c"
```

后续运行时继续传相同列表：

```bash
make run SRC_USER="test/test_project2/fly1.c test/test_project2/fly2.c test/test_project2/fly3.c test/test_project2/fly4.c test/test_project2/fly5.c"
```

`make run` 和 `make debug` 都会制作镜像，不带覆盖参数就恢复默认全部应用列表。

切换应用组合时先清理重编译：当前规则在执行应用链接配方时递增入口地址，混用旧 ELF 和新链接 ELF 可能造成地址重叠。修改头文件后也建议清理，因为 Makefile 没有完整的自动头文件依赖跟踪。本记录使用串行构建，不依赖并行规则的地址分配顺序。

### 9.2 只控制启动名单

当前 `init_pcb()` 使用名字白名单。切换到其他测试时，应同时修改或移除现有五架小飞机的筛选，不能只改镜像名单。

例如只启动大飞机和两个打印程序，可将当前筛选替换为：

```c
if (strcmp(tasks[i].name, "fly") != 0 &&
    strcmp(tasks[i].name, "print1") != 0 &&
    strcmp(tasks[i].name, "print2") != 0) {
    continue;
}
```

表达的是“所有名字都不匹配才跳过”，必须使用 `&&`。如果误写成 `||`，任何程序都会至少与某个候选名字不同，导致所有应用被跳过。这是调试过程中发现并修正的一处选择逻辑问题。

如果只想验证某个 ELF 能否生成，可执行 `make build/fly`；这不等于已经制作了包含它的新镜像。

## 10. 可复现的 GDB 调试过程

先确认镜像名单与内核筛选匹配。以下命令使用当前默认构建列表和五架小飞机启动名单。

终端 A：

```bash
make debug
```

QEMU 的 `-s -S` 表示开启 1234 端口的 GDB 服务，并暂停 CPU。暂时没有系统输出是正常现象。

终端 B：

```bash
make gdb
```

进入 GDB：

```gdb
set pagination off
b main
c
b init_pcb
c
p tasknum
set $i = 0
while $i < tasknum
    printf "index=%u name=%s entry=0x%lx\n", $i, tasks[$i].name, tasks[$i].app_entry_loc
    set $i = $i + 1
end
```

在 `init_pcb()` 返回后检查 PCB 和就绪队列：

```gdb
finish
p ready_queue
p pcb[1]
p/x $tp
p *(pcb_t *)$tp
```

`pcb[1]` 仅是默认全部应用打包时 `fly1` 的例子，应根据刚打印的任务表选择下标。内核初始化完成后的稳定位置可以将 `$tp` 解释为 PCB 指针；用户态的 `$tp` 不保证是内核 PCB。

跟踪调度与切换：

```gdb
b do_scheduler
c
p ((pcb_t *)$tp)->pid
b *switch_to
c
p ((pcb_t *)$a0)->pid
p ((pcb_t *)$a1)->pid
info registers pc sp ra tp a0 a1
x/12i $pc
si
```

在 `switch_to` 第一条指令处，`a0/a1` 分别是旧/新 PCB。跨进程切换使用指令单步更容易观察；`finish` 可能要等旧进程重新被调度才完成。

调试应用时加载对应 ELF 的符号：

```gdb
add-symbol-file build/fly1
b fly1.c:main
c
```

应在应用进入目标位置前设置断点；错过首次 `main()` 后，可重启或在循环中设断点。应用 ELF 已按运行地址链接，符号与正在执行的镜像必须来自同一次构建。

异常定位：

```gdb
b handle_other
c
p/x scause
p/x stval
p/x regs->sepc
p/x regs->sstatus
x/8i regs->sepc
bt
```

常用断点还包括 `handle_syscall`、`handle_irq_timer`、`do_sleep`、`check_sleeping`、`do_block`、`do_unblock`。按问题启用，不必一次设置全部高频断点。

修改代码后退出 GDB 和旧 QEMU，再重新 `make debug`、`make gdb`。终端版 QEMU 可以按 `Ctrl+A` 后按 `X` 退出。若课程 U-Boot 停在命令提示符，可按课程启动方式执行 `loadbootd`；若 GDB 正在暂停 CPU，应先继续执行，避免把暂停误认为启动失败。

## 11. 调试问题与实验观察

### 11.1 程序筛选后没有任何应用运行

原因是将多个“不等于”条件用 `||` 连接，导致每次都执行 `continue`。修正为 `&&` 后，只有不在白名单中的程序被跳过。排查时在 `init_pcb()` 查看任务表及 READY 队列，比只看终端画面更直接。

### 11.2 任务 ID 与程序名称对应不明确

任务表下标取决于打包顺序，PID 又由内核分配。解决方式是按名字筛选，并用 GDB 打印 `tasks[i].name`，不依赖固定编号。

### 11.3 大飞机出现顿挫

实验中观察到大飞机移动不连续。代码分析得到三个相关因素，但没有记录各因素的独立耗时测量，不能断言全部顿挫都来自调度算法：

1. 不上报反馈只表示默认权重，不表示不被抢占或独占 CPU。
2. 大飞机占用行 5～11，与小飞机的部分绘制区域重叠；混跑时可能互相擦除。
3. 大飞机每步分七次 `printf`，每次输出路径会刷新屏幕；串口刷新不是原子整帧显示，行与行之间可能切换进程。

因此将“只运行大飞机”“运行大飞机和打印程序”“仅运行五架小飞机”分组观察，才有助于分离显示覆盖和调度竞争。当前工作区选择了五架小飞机，避免大小飞机重叠绘制。没有将主观流畅度换算成未经测量的性能指标。

### 11.4 镜像生成与运行名单不一致

只改 `main.c` 不会减少镜像中的应用；只改 `SRC_USER` 也不会自动调整内核白名单。调试前同时检查两端配置。重新构建镜像后，还必须重新启动 QEMU，运行中的内存不会自动替换为新代码。

## 12. 验证范围与验收记录

最终验收已通过。下表记录各功能对应的检查方法，便于后续复现；不将这次文档整理描述成重新跑完所有测试。

| 检查范围 | 测试或观察方式 | 关注点 |
| --- | --- | --- |
| 引导与加载 | 镜像生成输出、启动、任务表断点 | 数量、名称、入口、内核和应用区域一致 |
| 多进程切换 | `print1`、`print2`、`fly` 分组 | 多个进程持续推进，恢复后不从入口重启 |
| 互斥与阻塞 | `lock1`、`lock2` | 同 key 互斥、等待者阻塞、释放后继续 |
| 系统调用 | `handle_syscall` 与用户代码断点 | a7 编号、参数、返回值、sepc 前进 |
| 睡眠与计时 | `sleep`、`timer` | 睡眠者阻塞，其他进程运行，到期重新就绪 |
| 抢占 | 不主动 yield 的小飞机 | 时钟中断持续发生，多个进程推进 |
| 反馈调度 | `fly1`～`fly5` | 反馈回绕、step_cost 更新、权重和 vruntime 变化 |
| 异常诊断 | `handle_other` | 保存的 sepc、scause、stval 可定位问题 |

已有历史启动日志可作为曾经进入引导和内核初始化的旁证，但日志没有与当前完整源码快照绑定，且包含身份相关输出，因此本文不复制原始日志，也不用它单独证明所有最终功能。

## 13. Review 要点与实现边界

1. **为什么切换只保存部分寄存器？** `switch_to` 经正常调用进入，保存调用约定要求的被调用者寄存器及返回、栈信息；异步异常则需要完整整数寄存器现场。
2. **新进程怎样首次运行？** 构造切换现场和异常现场，经 `switch_to → ret_from_exception → sret` 进入用户入口。
3. **PCB 与栈是什么关系？** PCB 保存栈指针和调度元数据，实际寄存器现场在独立栈中，不在 PCB 中保存整份栈。
4. **最终调度器如何选进程？** 运行者出队，调度时按状态回队，选择最小 vruntime；不是简单取队首轮转。
5. **阻塞和唤醒是否直接转移 CPU 或锁？** 阻塞触发调度；唤醒只恢复 READY。当前互斥锁唤醒后要重新竞争。
6. **系统调用如何传参？** a7 为编号，a0～a4 为参数，异常现场中的 a0 接收返回值。
7. **中断相关寄存器有什么分工？** stvec 定入口，sie 控制来源，sstatus 控制状态和返回特权级，sepc/scause/stval 描述现场。
8. **用户态陷入怎样找到内核栈？** 通过 sscratch 中的 PCB 指针与 tp 交换，再读取 PCB 的 kernel_sp。
9. **睡眠何时恢复？** 调度器检查到期并唤醒，之后还需再次被选中；到期、READY、实际运行是三个时刻。
10. **CPU 公平是否等于进度一致？** 不等于。每步成本不同，需要反馈权重调整；长期份额也不保证逐帧同步。

本实现面向课程单核实验场景。虽然包含原子自旋锁，但不据此声称调度队列和互斥锁完整支持 SMP。当前互斥锁索引边界、持有者校验，返回型系统调用适配，以及进程正常退出等通用内核能力仍有扩展空间。用户启动代码在 `main()` 返回后尚未接入完整退出系统调用，现有测试主要使用持续运行的循环。

最终版本完成了从磁盘镜像到用户进程、从异常入口到调度返回的整体路径，并通过本次实验验收。后续优化可围绕 tick 级睡眠、稳定的应用链接地址分配、整帧显示与更系统的调度测量展开。
