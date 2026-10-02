## Task 1～5 要完成什么？

这些任务建立在 Prj1 的启动与镜像加载功能之上。Prj1 让应用开始执行；Prj2 让多个进程能够暂停、恢复、等待资源，并最终由内核主动分配 CPU。以下是实验目标与待实现设计，不代表当前代码已完成。

### Task 1：实现非抢占式调度

**目标：** 让 `print1`、`print2`、`fly` 三个进程轮流运行。每个进程主动调用 `sys_yield()` 让出 CPU，再次被选中时从暂停的位置继续。

**需要完成：**

- 在 `init_pcb()` 中加载测试应用、分配栈、设置 PCB 状态和队列节点，初始化 `current_running`。
- 在 `init_pcb_stack()` 中构造第一次运行需要的现场，设置应用入口和栈位置。
- 实现链表操作、就绪队列和 `do_scheduler()`，处理普通进程轮转、首次调度、选回自己及空队列等情况。
- 实现 `switch_to()`，按统一布局保存和恢复寄存器、切换栈，并正确维护 `tp`。
- 通过跳转表实现 `sys_yield`、`sys_move_cursor`、`sys_write`、`sys_reflush`。这些接口此时还不是通过 ecall 实现的用户态系统调用。
- 在非抢占式测试中取消相应 `sys_yield()` 的注释，并为这一阶段选择合适的构建和加载任务。

代码入口：[main.c](./init/main.c)（第 94 行，初始现场；第 116 行，PCB 初始化）、[sched.c](./kernel/sched/sched.c)（第 24 行，调度器）、[entry.S](./arch/riscv/kernel/entry.S)（第 52 行，切换）、[用户 syscall.c](./tiny_libc/syscall.c)（第 17 行起，跳转表接口）。

**测试现象：** [print1.c](./test/test_project2/print1.c) 与 [print2.c](./test/test_project2/print2.c) 在各自位置持续打印，计数推进速度应基本接近；[fly.c](./test/test_project2/fly.c) 的飞机持续移动。不能只有第一个程序一直运行，也不能每次切换都从应用入口重新开始。

**对应 review 第 1～4 题：** PCB 和初始栈提供切换条件，保存规则定义现场布局，调度器选人，switch_to 真正切换。

### Task 2：实现锁、阻塞和唤醒

**目标：** 多个进程访问同一共享资源时，通过互斥锁保证临界区互斥。拿不到锁的进程进入等待队列，把 CPU 让给其他进程。

**需要完成：**

- 实现框架中的自旋锁相关操作及互斥锁初始化、获取、释放接口，理解两类锁的等待方式不同。
- 初始化锁表和每把锁的等待队列。按测试中相同 key 获取同一逻辑锁，不能给两个竞争者各分配一把互不关联的锁。
- 实现 `do_block()` 和 `do_unblock()`，维护状态和队列；调度器不得把已阻塞的进程重新放回就绪队列。
- 接通用户侧互斥锁接口；明确采用“唤醒后重新竞争”还是“直接交接”的规则。
- 在非抢占式测试中启用必要的 yield，使持锁者与等待者的交错执行能够被观察到。

代码入口：[lock.c](./kernel/locking/lock.c)（第 8 行起，锁操作）、[lock.h](./include/os/lock.h)（第 45 行，互斥锁和等待队列）、[sched.c](./kernel/sched/sched.c)（第 48 行，阻塞；第 53 行，唤醒）、[用户 syscall.c](./tiny_libc/syscall.c)（第 41 行起，锁接口）。

**测试现象：** [lock1.c](./test/test_project2/lock1.c) 与 [lock2.c](./test/test_project2/lock2.c) 使用同一个 key 竞争锁。一方持锁时，另一方不能同时进入临界区；释放后等待者最终能够继续。持锁者主动让出 CPU 也不应失去锁的互斥效果，其他就绪进程应能继续运行。

**对应 review 第 4、5 题：** task 1 只需处理“可运行进程之间轮转”；task 2 要区分“主动让出”和“暂时不能运行”，把调度器扩展为理解阻塞状态。

### Task 3：异常处理、系统调用与睡眠

**目标：** 对 A/C-Core，让应用在 U 模式运行，通过 ecall 请求内核服务，并支持阻塞式睡眠。此阶段还没有依靠时钟中断进行抢占。S-Core 的任务 3S 是简化要求：完成必要的异常入口和现场处理，能打印异常报错信息，不要求完成同样的系统调用切换。

**需要完成（A/C-Core）：**

- 设置异常入口，实现现场保存与恢复、原因分发及异常返回；通用寄存器和 CSR 不能被处理过程破坏。
- 调整 `init_pcb_stack()`，构造用户寄存器、用户栈、sepc 和 sstatus，使首次运行通过 `ret_from_exception` 和 sret 进入 U 模式。
- 实现 `invoke_syscall()`、系统调用表及 `handle_syscall()`，将之前的接口从跳转表调用升级为 ecall 路径。
- 正确传递编号、参数与返回值；正常返回的 ecall 将保存的 sepc 加 4。
- 实现时间查询、`do_sleep()` 和 `check_sleeping()`。睡眠进程进入等待队列，在调度等可执行检查的路径中唤醒到期者。

代码入口：[entry.S](./arch/riscv/kernel/entry.S)（第 5 行，异常保存；第 65 行，异常返回）、[irq.c](./kernel/irq/irq.c)（第 13 行，分发；第 36 行，诊断输出）、[内核 syscall.c](./kernel/syscall/syscall.c)（第 5 行，调用处理）、[用户 syscall.c](./tiny_libc/syscall.c)（第 8 行，调用入口）、[sched.c](./kernel/sched/sched.c)（第 39 行，睡眠）、[time.c](./kernel/sched/time.c)（第 34 行，到期检查）。

**测试现象：** 原有打印和锁接口经过系统调用后仍正确工作；[sleep.c](./test/test_project2/sleep.c) 睡眠期间不占用 CPU，其他进程继续运行，到期后能恢复；[timer.c](./test/test_project2/timer.c) 能查询时间。在此非抢占阶段，应保持测试所需的主动让出，否则不让出 CPU 的进程会阻止调度检查。S-Core 应能输出寄存器及异常原因等诊断信息。

**对应 review 第 6～9 题，以及第 5、10 题：** 异常入口提供进入内核的通道，现场保护保证返回正确，系统调用提供服务分发；睡眠复用 task 2 的阻塞／唤醒能力。

### Task 4：时钟中断与抢占式调度

**目标：** 即使某个普通进程不主动 yield，内核仍能定期获得控制权，进行时间片轮转和睡眠唤醒。

**需要完成：**

- 正确设置定时器事件和相关中断使能，将时钟中断接到相应处理函数。
- 在时钟处理路径中安排下一次定时器事件、检查到期睡眠进程，并执行调度。
- 确保任意指令边界被打断后能够恢复正确现场，处理全体普通进程阻塞时的空闲路径。
- 检查调度队列、锁等内核操作在新增抢占条件下是否仍保持一致，避免在关键数据修改到一半时被不恰当地重入。

代码入口：[trap.S](./arch/riscv/kernel/trap.S)（第 4 行，异常入口配置）、[entry.S](./arch/riscv/kernel/entry.S)（第 27 行，中断使能）、[irq.c](./kernel/irq/irq.c)（第 19 行，时钟处理）、[kernel.h](./include/os/kernel.h)（第 71 行，定时器接口）、[sched.c](./kernel/sched/sched.c)（第 24 行，调度）。

**测试现象：** 不依赖测试程序中的主动 yield，多个持续运行的程序仍能推进；睡眠进程能够由时钟路径检查并唤醒；锁的互斥与阻塞语义仍正确。CPU 时间公平不代表所有程序业务进度完全相同。课件还要求 A/C-Core 通过 `loadbootd` 检查，不能以同一特权级直接调用内核函数代替用户态系统调用。

**对应 review 第 7、8、10 题，并复用第 1、4、5 题：** task 3 已解决“如何保存现场并进入内核”，task 4 增加“程序不主动请求时也能进入内核”，继续调用同一个调度与切换机制。

### Task 5：根据进度动态调整调度策略

**目标：** 五个飞机测试的每步工作量和起点不同，要求通过内核调度让它们表现出接近的飞行速度，而不是只平均分配 CPU 时间。

**需要完成：**

- 为 `sys_set_sche_workload()` 补齐用户接口、系统调用编号、内核处理和必要的 PCB 信息。
- 根据程序上报的信息跟踪实际进度。当前测试传入 `60-i`，表示与当前位置相关的剩余距离，设计中要明确其含义。
- 根据一段时间内的进度反馈动态调整时间片、权重或优先级，给实际推进较慢的进程更多运行机会；具体算法由自己设计。
- 考虑不同初始位置、每轮重置及进度变化，不能只看某一刻的绝对位置，也不能依赖事先知道每个程序的 CYCLE_PER_MOVE。
- 避免饥饿和零时间片，让所有飞机持续推进；保留前面任务的系统调用、锁、睡眠等功能。

代码入口：[fly1.c](./test/test_project2/fly1.c)（第 27 行，进度上报）、[fly2.c](./test/test_project2/fly2.c)、[fly3.c](./test/test_project2/fly3.c)、[fly4.c](./test/test_project2/fly4.c)、[fly5.c](./test/test_project2/fly5.c)、[sched.c](./kernel/sched/sched.c)（第 24 行，策略入口）、[用户 syscall.c](./tiny_libc/syscall.c)、[内核 syscall.c](./kernel/syscall/syscall.c)。

**测试现象：** 五个飞机都持续移动，速度接近，不能用“快的飞一段就停下来等慢的”制造表面一致；改变起点或工作量后，策略仍能根据反馈调整。指导书说明 C-Core 的功能是叠加的，还要支持各项功能相关进程同时运行。

**对应 review 第 4、6、7、10 题的延伸：** 利用系统调用接收进度，利用时间和时钟获得运行机会，在已有调度器中改变选择及时间分配策略，无需重新发明上下文切换。

## 这些任务和 review 问题怎样连起来？

```text
Task 1：能切换
   ↓ 增加等待队列与状态转换
Task 2：能阻塞、能唤醒
   ↓ 增加用户态入口、异常现场和服务分发
Task 3：能通过系统调用请求服务，也能睡眠
   ↓ 增加周期性进入内核的机会
Task 4：能强制抢占，持续调度和检查睡眠
   ↓ 根据进度反馈改变 CPU 分配
Task 5：能针对工作负载调整调度策略
```

下面的问题编号对应后面的 10 个 review 问答：

| 想回答的整体问题 | 应连接哪些 review 问题 |
|---|---|
| 一个程序如何第一次运行？ | 第 2 题准备 PCB 和初始栈 → 第 3 题确定现场布局 → 第 4 题选中它 → 第 1 题恢复现场；任务 3 再接第 9 题进入 U 模式 |
| 已运行的进程如何暂停并继续？ | 第 4 题决定切换 → 第 1、3 题保护切换现场；如果由异常进入内核，还需第 8 题保护用户现场 |
| 没拿到锁或请求睡眠后怎么办？ | 第 5 题阻塞 → 第 4 题运行其他进程 → 锁释放或第 10 题检查到期 → 回到 READY → 再次调度 |
| 用户怎样请求内核服务？ | 第 7 题准备入口 → 第 8 题保存现场 → 第 6 题按编号和参数处理 → 恢复现场、返回用户 |
| 不主动 yield 的进程怎样被切走？ | 第 7 题设置时钟与使能 → 第 8 题保护中断现场 → 第 10 题检查睡眠 → 第 4、1 题调度与切换 |

以 `sys_sleep(3)` 为例，整套设计最终连成一条路径：

```text
用户请求 sleep（第 6 题）
    → 通过已配置的异常入口进入内核（第 7 题）
    → 保存用户现场（第 8 题）
    → 当前进程进入 BLOCKED 和睡眠队列（第 5、10 题）
    → 调度并切换到其他进程（第 4、1、3 题）
    → 调度检查或时钟路径发现时间到（第 10 题）
    → 原进程回到 READY，再次被调度
    → 恢复内核调用过程，完成 sleep
    → 将返回结果写入用户现场，恢复现场并 sret（第 6、8 题）
```

PPT 第 23 页主要考察“内核怎样管理并切换执行流”；第 46 页主要考察“怎样安全进入和离开内核，以及怎样获得调度时机”。两页讨论的是同一批进程、PCB、栈和调度器的不同侧面。任务 5 是利用这些机制进一步设计策略。

等级范围：S-Core 为 task 1、2 和简化的 3S；A-Core 为 task 1～4；C-Core 为 task 1～5。

## 1. switch_to 的工作机制是什么？如何支持两个进程的上下文切换？

代码定位：[entry.S](./arch/riscv/kernel/entry.S)（第 52 行，switch_to）、[sched.h](./include/os/sched.h)（第 65 行，PCB）、[regs.h](./arch/riscv/include/asm/regs.h)（第 93 行起，现场偏移）。

**Review 回答：** switch_to 接收旧进程和新进程的 PCB 指针，先在旧进程栈上保存 ra、sp、s0～s11，并把现场位置记录到旧 PCB 的 kernel_sp。然后从新 PCB 的 kernel_sp 找到并恢复目标现场，切换栈和寄存器，通过恢复后的 ra 继续目标进程。各进程的栈保留在原处，不复制整份栈；保存、恢复和初始化必须遵循相同布局，同时正确维护 tp/current_running。调度器决定选谁，switch_to 完成实际切换。

![保存 A 的现场，恢复 B 的现场，再沿 B 的调用链继续执行](./docs/review/switch-context.svg)

## 2. 初始化 PCB 和内核栈时需要做哪些事情？

代码定位：[main.c](./init/main.c)（第 116 行，init_pcb；第 94 行，init_pcb_stack）、[mm.c](./kernel/mm/mm.c)（第 6、14 行，栈分配）、[sched.c](./kernel/sched/sched.c)（第 10 行起，pcb 数组与 pid0_pcb）。

**Review 回答：** 先加载应用取得启动入口，为进程选择 PCB、分配独立且对齐的栈，设置 PID、READY 状态、队列节点、光标等字段。按 switch_to 的恢复布局在内核栈中构造初始现场：task 1 将初始 ra 设为应用 _start，按恢复约定准备 sp 和其他寄存器，并在 PCB.kernel_sp 中记录现场位置。准备成功后加入就绪队列，由调度器首次启动。同时初始化 pid0_pcb 和 current_running，使初始内核执行流也能正常切换。

PCB 存在内核全局数组中，栈另行分配。两种现场结构都预留在内核栈；用户异常现场中保存的用户 sp 指向独立用户栈。Task 3 的用户态启动设置见第 9 题。

![PCB、内核栈中的两层初始现场与独立用户栈的关系](./docs/review/initial-stack.svg)

## 3. switchto_context_t 保存哪些内容？为什么不保存所有寄存器？

代码定位：[sched.h](./include/os/sched.h)（第 51 行，switchto_context_t；第 38 行，regs_context_t）、[regs.h](./arch/riscv/include/asm/regs.h)（第 97 行起，切换现场布局）。

**Review 回答：** switchto_context_t 保存 ra、sp、s0～s11，共14个槽位，在 RV64 下占112字节。ra 和 sp 用于恢复执行位置与栈，s0～s11 是调用约定要求保留的被调用者保存寄存器。主动切换通过正常函数调用进入，调用者已经负责保留跨调用仍需要的 a、t 寄存器值，因此这里不重复保存全部通用寄存器。异步中断不能依赖提前保存，需要更完整的 regs_context_t。两种结构的 regs 数组布局不同，不能混用下标；tp/current_running 也需按框架约定维护。

![切换现场的寄存器布局，以及它与异常现场的区别](./docs/review/context-layout.svg)

## 4. do_scheduler 的工作流程是什么？

代码定位：[sched.c](./kernel/sched/sched.c)（第 24 行，do_scheduler；第 12、18 行起，pid0 和队列）、[sched.h](./include/os/sched.h)（第 97 行，current_running）、[list.h](./include/os/list.h)（第 43 行，链表节点）。

**Review 回答：** 我选择运行者出队的就绪队列轮转，pid0 单独作为空闲后备。调度器先保存 prev，task 3 起检查并唤醒到期睡眠者；若当前普通进程仍为 RUNNING，就改为 READY 并加入队尾，BLOCKED 和 EXITED 不重新排队。随后取队首作为 next，队列为空时选择 pid0，更新目标状态和 current_running/tp；仅当 prev 与 next 不同时调用 switch_to。被唤醒的进程加入队尾，不强制立即运行。加入抢占后，必须保护状态、队列和当前指针更新的一致性。

![已选择的队列轮转调度流程与空队列、自切换等边界](./docs/review/scheduler-flow.svg)

## 5. 当一个进程被阻塞时，内核进行哪些处理？

代码定位：[sched.c](./kernel/sched/sched.c)（第 48 行，do_block；第 53 行，do_unblock）、[lock.c](./kernel/locking/lock.c)（第 40、45 行，获取与释放锁）、[lock.h](./include/os/lock.h)（第 45 行，等待队列）。

**Review 回答：** 进程等待锁或时间等条件时，do_block 将其设为 BLOCKED，加入相应等待队列并调用调度器。调度器不把阻塞者重新排队，而是切换到其他就绪进程；队列为空则选择 pid0。条件满足后，do_unblock 将它移出等待队列，改为 READY 并加入就绪队列尾部。唤醒不等于立即运行，只有再次被选中才恢复现场，沿原来暂停的调用链继续执行。必须保证状态、队列一致，并防止检查条件与阻塞之间丢失唤醒。

锁的唤醒还需明确交接规则：若采用图中的“唤醒后重新竞争”，恢复后要重新检查锁，不能认为被唤醒就已经获得锁。持锁进程可以被调度出去，但其他进程不能绕过锁进入同一临界区。

![B 阻塞、被 A 唤醒、等待调度后恢复运行的区别](./docs/review/block-wakeup.svg)

## 6. syscall 的执行流程是什么？如何传递参数和返回值？

代码定位：[用户 syscall.c](./tiny_libc/syscall.c)（第 8 行，invoke_syscall）、[entry.S](./arch/riscv/kernel/entry.S)（第 70 行，异常入口）、[irq.c](./kernel/irq/irq.c)（第 13 行，interrupt_helper）、[内核 syscall.c](./kernel/syscall/syscall.c)（第 5 行，handle_syscall）、[main.c](./init/main.c)（第 125 行，init_syscall）。

**Review 回答：** Task 3 的用户封装函数通过 invoke_syscall 将调用编号放入 a7、五个参数放入 a0～a4，再执行 ecall。硬件记录陷入原因和返回位置，进入 stvec 指定的汇编入口。入口保护用户现场、准备内核栈，再调用 interrupt_helper，根据 scause 识别 U 模式 ecall。handle_syscall 从保存的 a7 读取编号、从保存的参数槽位取值，检查编号及表项后调用对应服务。正常返回时，将结果写入保存的用户 a0，将保存的 sepc 加4，再恢复现场并 sret。用户从 invoke_syscall 中 ecall 后继续，逐层返回应用；调用若阻塞，可以调度出去，恢复后再完成这条返回路径。

普通 C 调用 invoke_syscall 时，编号通常在 a0、参数在 a1～a5，必须转换成上述系统调用约定。用户 a0、a7 分别保存在 regs[10]、regs[17]，不能用内核当前参数寄存器代替；scause 区分陷入原因，a7 区分具体服务。ecall 固定长4字节，但不能给所有异常／中断的 sepc 统一加4。

![系统调用的用户传参、两级分发及现场返回](./docs/review/syscall-flow.svg)

## 7. 初始化中断处理时设置哪些寄存器，具体设置为什么值？

代码定位：[trap.S](./arch/riscv/kernel/trap.S)（第 4 行，setup_exception）、[irq.c](./kernel/irq/irq.c)（第 25 行，init_exception）、[entry.S](./arch/riscv/kernel/entry.S)（第 27、38 行，中断使能辅助函数）、[kernel.h](./include/os/kernel.h)（第 71 行，bios_set_timer）。

**Review 回答：** 在运行环境已正确将相关陷入路由到 S 模式的前提下，先准备当前进程、栈和现场保存／返回能力，初始化 exc_table、irq_table，再将 stvec 设置为正确对齐的 exception_handler_entry 地址，采用 Direct 模式。Task 4 将 sie.STIE 设为1，允许监督态定时器中断；在 S 模式需要响应时，将 sstatus.SIE 设为1。通过 bios_set_timer(get_ticks() + interval) 设置未来的绝对截止时间，后续每次时钟处理中在可能切走之前安排下一次事件。处理能力准备好后才能允许响应。scause、sepc、stval 主要由硬件在陷入时记录，处理函数表则是内存中的软件结构。

**名称与边界：** sie 是 Supervisor Interrupt Enable 寄存器，STIE 是其中的 Timer 类别开关；sip 是 Supervisor Interrupt Pending，记录待处理事件。sstatus.SIE 是 S 模式下的全局中断使能位，SPIE 保存先前的 SIE，SPP 记录先前特权级。U 模式下发往更高特权级 S 的中断不受 SIE 同样的屏蔽限制。中断由时钟或设备异步触发，同步异常由当前指令引起；关闭中断不能屏蔽 ecall。当前 enable_preempt 使用全1掩码，不能误称为只开启 STIE。

![异常入口、处理表、定时器和使能条件的初始化关系](./docs/review/trap-setup.svg)

## 8. 进程因异常进入内核时，需要保存哪些上下文？

代码定位：[entry.S](./arch/riscv/kernel/entry.S)（第 5、22 行，SAVE_CONTEXT 与 RESTORE_CONTEXT）、[sched.h](./include/os/sched.h)（第 38 行，regs_context_t）、[regs.h](./arch/riscv/include/asm/regs.h)（异常现场偏移）、[irq.c](./kernel/irq/irq.c)（第 36 行，诊断输出）。

**Review 回答：** 需要保护被打断程序的整数通用寄存器，包括 ra、sp、gp、tp、a、t、s 寄存器，并保存 sepc、sstatus 等返回所需状态，记录 scause、stval 供分发和诊断。框架的 regs_context_t 包含32个通用寄存器槽位及4个CSR槽位，在RV64下占288字节，存放在当前进程内核栈中。硬件不会自动保存全部寄存器或切换用户栈到内核栈，所以汇编入口必须先保护原值、准备内核栈，再以现场地址、stval、scause 为参数调用 C 函数。返回前恢复通用寄存器和所需 CSR，最后执行 sret；sret 不会自动从栈恢复寄存器。

异步中断前没有普通函数调用，不能依赖调用者提前保护 a、t。ra 保存函数调用返回信息，sepc 保存陷入返回位置，不能互相代替。x0 恒零，sbadaddr 字段用于记录 stval；scause、stval 不必全部写回才能返回。该结构不包含浮点／向量状态。若处理中再调度，还需另存 switchto_context_t：先恢复内核调用过程，再恢复用户异常现场。

![硬件记录陷入信息与软件保存内核栈现场的职责分界](./docs/review/trap-context.svg)

## 9. 任务 3 中，init_pcb_stack 需要完成哪些初始化？

代码定位：[main.c](./init/main.c)（第 94 行，init_pcb_stack）、[entry.S](./arch/riscv/kernel/entry.S)（第 52、65 行，switch_to 与 ret_from_exception）、[sched.h](./include/os/sched.h)（第 38、51 行，两种现场）、[regs.h](./arch/riscv/include/asm/regs.h)（现场偏移）。

**Review 回答：** Task 3 要通过异常返回首次进入 U 模式，因此需要构造两层现场。切换现场的 ra 设置为 ret_from_exception，PCB.kernel_sp 指向初始切换现场，sp 的恢复与栈调整必须保证异常返回代码能找到 pt_regs。异常现场的 sepc 设置为应用 _start，用户 sp 设置为有效且对齐的用户栈顶，sstatus.SPP 清零、SPIE 置一，其余寄存器按启动约定初始化，并正确维护 tp。调度选中进程后，switch_to 先返回 ret_from_exception，再恢复异常现场，通过 sret 进入 U 模式应用入口。

普通 ret 不改变特权级，所以不能继续仅把应用入口放在切换现场的 ra 中。初始两层现场均在内核栈：pt_regs=K−288，pt_switchto=K−400；用户栈另行分配。SPP=0 决定返回 U 模式，SPIE=1 使 sret 后 SIE 为1，但不代表已经配置好 STIE、定时器或异常入口。初始化和恢复须配套，避免重复调整 sp。

![新进程经两层初始现场从 switch_to 进入 U 模式](./docs/review/user-start.svg)

## 10. 任务 3 和任务 4 中，分别何时唤醒睡眠进程？

代码定位：[sched.c](./kernel/sched/sched.c)（第 39 行，do_sleep；第 24 行，do_scheduler；第 53 行，do_unblock）、[time.c](./kernel/sched/time.c)（第 8、16、34 行，时间读取与 check_sleeping）、[irq.c](./kernel/irq/irq.c)（第 19 行，handle_irq_timer）。

**Review 回答：** 睡眠时记录唤醒截止时间，将进程设为 BLOCKED 并加入睡眠队列，再调度其他进程。沿已选方案，task 3 在 do_scheduler 中调用 check_sleeping，将到期者移出睡眠队列、设为 READY 并加入就绪队列尾部；全部普通进程睡眠时，pid0 需要继续触发检查。如果某个进程持续运行且不主动让出，就无法保证及时检查。Task 4 由周期性时钟中断提供进入内核的机会，先重设下一次定时器，再经调度器检查和调度。唤醒不等于立即运行，只有重新选中该进程，才恢复内核调用并最终返回用户态。

时间到、被唤醒、实际运行是三个不同的时刻。当前 wakeup_time 注释用秒，记录与比较必须统一单位；若要至少等待指定时长，可用当前 tick + 秒数×time_base，避免整数秒取整造成提前到期。遍历时需安全移出节点，处理多个到期者，并保证状态与队列迁移一致。

![任务3与任务4的睡眠检查来源，以及到期、就绪、运行的区别](./docs/review/sleep-wakeup.svg)
