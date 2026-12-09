# Project 5 网络设备驱动实板验收

[返回项目主页](../../README.md) · [实板排障记录与截图：RXDMT0 在第 31 项触发](rx-debug.md)

[准备](#实板准备) · [Task 1 发包](#task-1-发包) · [Task 2 收包](#task-2-收包) · [Task 3 接收中断](#task-3-接收中断) · [BAM 开关](#bam-广播过滤对照) · [RX 诊断](#rxdmt0-重复唤醒诊断) · [Task 3 发送中断](#task-3-发送中断) · [Task 4 双端口监听](#task-4-双端口监听)

**已烧录本轮 TXQE 测试镜像时可直接从 Task 1 开始。** 普通接收与双端口监听分开测试，不要同时运行。每次复位后重新进入系统，若停在 `=>`，输入 `loadbootm`。文中的历史实板记录来自此前镜像，本轮结果需重新记录。 每组重新抓包。切换接收程序、开始独立中断测试前复位板卡，避免旧进程和队列残留影响结果。下表中的命令按从左到右执行。

| 项目 | 开发板 Shell | Windows | 现场检查 |
|---|---|---|---|
| 1 发包 | `exec fly &` → `exec send` | Wireshark 抓包 | 新增 4 帧，每帧 88 字节 |
| 2 基本接收 | 保留 fly，执行 `exec recv &` | `send 40` | 接收 32 帧，飞机继续运动 |
| 2 跨环 72 | `exec recv2 -n72 -l80 -c &` | `send 104` | 出现 `iteration = 1` 和 `packet 71` |
| 2 跨环 144 | `exec recv2 -n144 -l80 -c &` | `send 180` | 出现 `iteration = 1` 和 `packet 143` |
| 2 分批对照 | 分别复位并重跑上面两条命令 | 72 包发两轮 `send 40`，144 包发四轮，每轮间隔约 1 秒 | 同一次接收调用完成，分别记录结果 |
| 3 接收 | `exec recv2 -n1 -l80 -c &` → `ps` | `send 10`，观察后再 `send 30` | 先阻塞，后轮次增加 |
| 3 发送 | `hold` → 后台发 80 帧 → `ps` → `release` → `ps`，完整命令见下文 | Wireshark 抓包 | 阻塞、中断、唤醒计数增加，收到 80 帧 |
| 4 双端口 | `exec recvport &` → `exec fly &` | 多轮 `send 40`、`send 100` | 两行持续增长，误投均为 0 |

## 实板准备

网线直连开发板和 Windows 物理以太网口，速度与双工保持自动协商。USB 串口连接 Ubuntu。Wireshark 和 pktRxTx 选择同一有线网卡，本机为 Realtek PCIe GbE，此前编号为 4，重启后按名称确认。

**仅在需要写卡时执行。** 在 Ubuntu 项目根目录运行 `lsblk -o NAME,SIZE,MODEL,FSTYPE,MOUNTPOINTS`。写卡会覆盖指定分区。以下示例仅适用于 SD 卡为 `/dev/sdb`、课程 OS 分区为 `/dev/sdb3` 的情况。

```bash
make TXQE_TEST=1 floppy DISK=/dev/sdb OS_PARTITION=/dev/sdb3 && sync
```

安全弹出 SD 卡，断电插卡。Ubuntu 运行 `make minicom` 后上电。若停在 U-Boot 的 `=>`，输入 `loadbootm`。进入 `root@UCAS_OS` 后执行 `ps`，测试版应显示 `[TX test]`。普通版 `make floppy` 不包含 `sendstress`。

在 Windows 管理员 PowerShell 中启动发包工具，选择上述网卡。下文的 `send 数量` 都在工具的 `>` 提示符输入。

```powershell
cd D:\ost\tools\pkt-rx-tx-master
.\pktRxTx.exe -m 1
```

## Task 1 发包

Wireshark 显示过滤器为 `ip.src == 192.168.1.1 && ip.dst == 224.0.0.251 && frame.len == 88`。开始抓包后在板端执行

```sh
exec fly &
exec send
```

**实测** 串口显示 `4/4`，Windows 新增 4 个 88 字节的 MDNS 报文，飞机继续运动。重复发包时按每次新增的帧数核对。

## Task 2 收包

内核在分发前过滤源 MAC 为本板地址的 IPv4 DHCP Discover 广播（UDP 68 → 67），不按长度丢包。所有接收程序沿用原命令。用 `ps` 比较测试前后的 `[RX] dhcp_filtered`，它只统计内核实际取到并过滤的帧。Wireshark 仍能看到线上广播，硬件 RX 阈值仍可能受影响。下方实测数据来自过滤前的镜像。

1. **原始程序与 fly 联合运行（待补测）。** 保留飞机，板端执行 `exec recv &`，Windows 输入 `send 40`。检查 `recv` 完成 32 帧接收、打印十六进制数据且飞机仍在运动。

### recv2 跨环测试

做四次独立测试，每次先复位、重新抓包、启动对应的板端命令，看到 `start recv` 后再在 Windows 发包。分批测试期间保持同一个接收进程，每批间隔约 1 秒。不要在批次之间复位或重启程序。

| 测试 | 板端命令 | Windows pktRxTx | 首轮末帧 | 返回字节数、载荷序号、是否补发 |
|---|---|---|---|---|
| 72 单次 | `exec recv2 -n72 -l80 -c &` | `send 104` | `packet 71` | |
| 72 分批 | `exec recv2 -n72 -l80 -c &` | `send 40` 两次 | `packet 71` | |
| 144 单次 | `exec recv2 -n144 -l80 -c &` | `send 180` | `packet 143` | |
| 144 分批 | `exec recv2 -n144 -l80 -c &` | `send 40` 四次 | `packet 143` | |

`-l80` 使用小写 L，限制每帧打印长度，`-c` 按字符显示。普通接收直接复用 64 项硬件环。检查 `iteration = 1` 和末帧。本轮实板从 0 连续编号，序号为一、二、三位时帧长分别为 70、71、72 字节。72 帧返回 5102 字节，144 帧返回 10258 字节。仅当发送端从 0 连续编号时，末帧载荷才应为 `Requests: 71` 或 `Requests: 143`。若工具每次发送重新编号，按抓包中的实际批次核对。总字节数与末帧编号不能单独证明中间未丢包。

**首轮未返回时先留证。** 等约 5 秒，先在板端执行 `ps`，保存进程状态、`dhcp_filtered` 和补发前的抓包。再逐批补发 `send 40`，每次观察是否返回，记录补发次数。补发后完成单独标注，不计为首次发送通过。随后复位，继续分批对照。

**QEMU 对照结果。** 本轮每帧约间隔 3 ms 和每批 40 帧分开发送时，72、144 帧都逐帧通过。无主动间隔连续注入时，两组都只在首轮结果中看到原批次的 0～63 号帧，其余来自补发。Windows 实际发包时序可能不同，实板需独立验证。

**历史实板记录。** 过滤前的镜像返回 `5373, iteration = 1`，末帧为 `packet 71: len 71`、`Requests: 70`，与混入一帧 342 字节 DHCP 的推算吻合。

## Task 3 接收中断

复位后在板端执行

```sh
exec recv2 -n1 -l80 -c &
ps
```

1. Windows 输入 `send 10`，板端再次执行 `ps`。实测接收进程保持 `STATUS=0`，没有新轮次。
2. 保留同一个接收进程，再输入 `send 30`。检查原进程是否开始输出接收结果。旧镜像曾显示 `iteration = 43`，本轮不要求达到固定轮次。

RXDMT0 根据硬件可用描述符是否低于半环阈值触发。背景帧会影响时机。普通接收线程再次检查半环条件时可重新阻塞，观察轮次变化。轮次是接收调用次数，不等于中断次数。

### BAM 广播过滤对照

先按下节烧录 `RX_DIAG=1` 镜像。复位后默认开启 BAM。板端 Shell 可直接输入 `rx bam` 查看状态，`rx bam off` 关闭广播接收，`rx bam on` 恢复。无需先启动接收线程。命令显示 RCTL 写入前后的回读值。若出现 `READBACK MISMATCH`，保存该行并停止按预期状态推断。每次切换后等两秒再输入 `rx` 刷新快照，SNAP 最右列记录采样时的 BAM。

1. 暂不启动 `recv`、`recv2` 或 `recvport`。停止 Windows 主动发包，Wireshark 持续抓包。显示过滤器可用 `eth.src == 00:0a:35:00:1e:53 && eth.dst == ff:ff:ff:ff:ff:ff && udp.srcport == 68 && udp.dstport == 67`。
2. **开启基线**。输入 `rx bam`、`rx`。等 Wireshark 捕获一两帧新的 Discover 后再输入 `rx`，记录 RDH、ready、all 是否增长。
3. **关闭对照**。输入 `rx bam off`，预期 `0x8002 -> 0x2`。等两秒输入 `rx` 保存基准。等抓到至少两帧新的 Discover 再输入 `rx`。若无其他流量且接收环仍有空位，三个数应保持不变。切换不会清除旧描述符，不能要求 ready 归零。
4. **单播对照**。保持 OFF，Windows 输入 `send 1`，确认目的 MAC 为 `00:0a:35:00:1e:53`。板端输入 `rx`，预期 RDH 推进一项、ready 增加 1。若单播也不增长，不能据此认定广播过滤有效。
5. **恢复验证**。输入 `rx bam on`，预期 `0x2 -> 0x8002`。等两秒采样，再比较新广播到达前后 RDH 与 ready 是否恢复增长。保存 SNAP 截图和同一时段抓包。

此测试中不启动接收线程，软件 DHCP 计数可以始终不变。BAM 影响所有以太网广播，包括 ARP。它不停止 DHCP 发送源。若接收环已满，复位重做。若要在干净环境复测半环，复位后立即 `rx bam off`，查看 `rx` 实际初值，再进入下节测试。

### RXDMT0 重复唤醒诊断

**版本说明**　下方流程记录修复前的 32 项判断。提交 `d483eda` 已改用 31 项。复测新版请先看[边界测试与实板记录](rx-debug.md)。诊断面板的英文提示仍按 32 项判断，遇到 `ready=31` 时以事件表、等待 PID 和计数变化为准。

适用于 `recv2 -n1` 首次有输出，再发包却一直停在同一轮的情况。使用独立的 `build-rxdiag/` 镜像，包含 TXQE 测试功能。普通版和单独的 `TXQE_TEST=1` 镜像没有 `rx` 命令。先按上方「实板准备」核对 SD 卡与分区。下列写卡命令仅适用于已确认的 `/dev/sdb3`，会覆盖该分区。

```bash
make -B RX_DIAG=1 board-image
make RX_DIAG=1 floppy DISK=/dev/sdb OS_PARTITION=/dev/sdb3 && sync
```

**第一步，记录原始故障。** 复位后只启动一个普通接收进程，避免 `recvport` 更改模式。串口窗口至少 80 列、50 行。Wireshark 在物理网卡抓包，保留背景帧。每一批只发送一次，等显示稳定再输入板端命令，下一批等 Shell 提示符恢复后再发。以下所有步骤保持同一 PID，不复位、不补发。

| 顺序 | Windows 工具 | 板端 Shell |
|---|---|---|
| 0 | 暂停发包 | `exec recv2 -n1 -l80 -c &`，再输入 `rx`，确认 HALF 和 waitPID |
| 1 | `send 10` | `rx` |
| 2 | `send 30` | `rx`，记录首次返回后还剩多少 ready |
| 3 | `send 10` | `rx`。若 ready 已达 32 且仍等待，停发约 2 秒再 `rx`，保存现场 |
| 4 | `send 30` | `rx`，停发约 2 秒再 `rx`。保存 SNAP 全屏 |
| 5 | 停发 | `rx log` 保存 EVNT 全屏，最后 `ps` 核对 PID 和状态 |

`rx` 在屏幕上半部显示最近 8 次手工快照。每行的 PID 是普通等待队列队首，0 表示此刻无人等待。`rx log` 显示最近 8 条事件，连续的无人等待中断仅展示最后一次，累计计数仍保留每一次。两个面板互相覆盖，切换前截图。`ps` 只显示摘要，不挤掉快照。三者均不读取 ICR 或 PLIC claim，不代替接收线程取包。网卡在采样期间仍可 DMA，请比较停发后的连续读数。

- `B` 进入阻塞前，`Q` 中断处理函数已读到 RXDMT0、尚未唤醒线程，`R` 接收线程已从阻塞返回。`S` 是手工快照。`ms` 是启动后毫秒数，`cpu` 是记录该事件的核。
- `RDH/RDT` 是环下标，会回绕。`ready` 从 RDT 下一项起数连续的 DD，`all` 数整个环的 DD。两者长期不同要检查描述符空洞、DMA 写回或可见性。它们均包含尚未过滤的帧。
- `claim/done` 是网卡源被认领和执行完成写入的次数，包含其他网卡中断。`pend` 为 PLIC 待处理位，`en` 为使能位，应有 `prio > thr`。实板通常 id=3，QEMU id=33。`zero/other` 分别为无源和其他源认领。
- `DMT` 是原中断入口读到 RXDMT0 的次数，`emptyIRQ` 是其中 RAW 无等待者的次数。`lastICR` 只保留最近一次网卡中断原因，十六进制。`RXO` 仅统计该入口实际读到的溢出原因，0 不能排除丢帧。
- `block/wake/run` 分别为普通接收阻塞、中断唤醒、从阻塞返回次数。`pkt/ret` 为普通接收交付帧数和完整调用返回次数。`recycled` 为两条路径归还的描述符数，`bad` 为不符合单描述符交付条件的数量，`dhcp` 为另行过滤的本板 Discover 数。所有计数均从启动累计。

**第二步，先保存上述截图，再做主动对照。** 仅在 HALF、原线程仍在等待时操作。每个命令单独执行并等待几秒，直到计数稳定。无需重新启动 recv2。

1. 若 `ready >= 32` 且 `waitPID` 持续非零，停发并输入 `rx irq`，再输入 `rx log` 截图。它写一次 ICS.RXDMT0，经原网卡、PLIC 和中断入口投递，不直接唤醒。若 IMS 未使能 RXDMT0 则拒绝。事件 `I` 和计数 `ICS` 表示发出请求，后来的 DMT 可能含人工通知，不能算作自然触发证据。
2. 若仍有至少 32 项就绪、线程仍在等待，输入 `rx wake`，再 `rx log` 截图。事件 `W` 直接唤醒队首，保留软件半环判断。直接唤醒计入 `kick`，不计入 `wake`。
3. 最后输入 `rx drain`，等 `rx` 显示 DRAIN、ready=0、waitPID 非零后，重新做两轮 `send 10`、`send 30`，每批后都输入 `rx`。事件 `D` 直接唤醒一次并切换为有 DD 就取、无帧再睡。硬件半环中断配置不变，已经睡眠时只发 10 帧仍可能没有通知。**仅用于对照，复位后恢复课程 HALF 条件。**

| 停发后对比 | 优先排查 |
|---|---|
| 发包后 RDH、DD 和 recycled 都不变 | 对照物理抓包、目的 MAC、接收使能与环资源。先排除正好回绕 |
| ready 不足 32 且 waitPID 非零 | HALF 仍应等待。若事件为 Q → R → B 且 pkt 没增加，检查唤醒时是否刚好不足半环 |
| ready ≥ 32 且 waitPID 持续非零，DMT 不增 | 对比 claim、pend、IMS。若人工 IRQ 能恢复，优先检查自然阈值通知时机及描述符归还量 |
| pend 持续为 1、claim 不增 | 检查 PLIC 使能、优先级、门槛和接收外部中断的 CPU。done 只说明已执行写入 |
| DMT 增加、wake 不增 | 看 Q 行 PID 是否为 0、emptyIRQ 是否增加、模式是否为 PORT |
| wake 增加但 run 长期不增 | 检查就绪队列、CPU 调度与锁等待 |
| 人工 IRQ 无效，直接唤醒后 pkt 增加 | 数据可读，进一步定位网卡通知、PLIC 或 CPU 投递路径 |
| HALF 重复卡住、DRAIN 多轮正常 | 支持半环边界与描述符回收量有关，不能单独证明具体硬件内部机制 |

原件依据为指导书书内第 19～22 页及 Lecture 5 第 27 页。HALF 是默认实验策略，DRAIN 只用于定位问题。留存原始 SNAP、EVNT、主动对照截图与同一时间的抓包。

## Task 3 发送中断

复位后使用 TXQE 测试版。Wireshark 新开抓包，过滤器为 `eth.type == 0x88b5`。Windows 无需主动发包。

**第一步，保存阻塞现场。** 板端逐行执行。确认初始 `held=0`，记录计数。只有看到 `hold OK` 才继续。后台符号 `&` 必须保留，否则 Shell 无法输入恢复命令。

```sh
ps
exec sendstress hold
exec sendstress 80 &
ps
```

检查发送进程 `STATUS=0`。64 项环保留一个空槽，环满时 `(TDT + 1) % 64 == TDH`，预期 `held=1`、`IMS=0x12`。保存截图后立即恢复发送。

**第二步，核对唤醒和实际到达。** 在板端执行恢复命令，等 `submitted 80/80` 后再执行 `ps`。

```sh
exec sendstress release
ps
```

| 检查项 | 历史实板记录 |
|---|---|
| 恢复前 | 发送进程 `STATUS=0` |
| 恢复后 | `held=0 TDH=16 TDT=16 IMS=0x10` |
| 启动以来累计计数 | `block=2 TXQE=2 wake=2` |
| Windows | 捕获 80 帧。核对顺序时检查载荷 `TX000000` 至 `TX000079` |

重点检查三个计数相对初值均增加，无需恰好为 2。测试版的 `sendstress` 仅支持 `hold`、`80` 和 `release`。测试命令只控制发送单元，阻塞、中断及唤醒仍走原有路径。若无法恢复发送，复位板卡。

## Task 4 双端口监听

复位后在 Wireshark 使用 `tcp.dstport == 50001 || tcp.dstport == 58688`。板端执行

```sh
exec recvport &
ps
exec fly &
```

Windows 在同一个 pktRxTx 窗口执行 `send 40` 三轮，再执行 `send 100` 三轮，每轮间隔约两秒。工具随机选择两个目的端口。每轮观察两个线程是否都在持续接收、飞机是否继续运动。

```text
[recvport] port=50001 received=400 mismatches=0
[recvport] port=58688 received=400 mismatches=0
```

以上为历史实板截图记录，不是本轮目标值。两个计数不必相等，程序只在首帧和每 16 帧刷新显示。两侧 `mismatches` 都应为 0，且无 `receive error`。若一侧长期不增长，分别用 `tcp.dstport == 50001` 和 `tcp.dstport == 58688` 核对输入流量。主线程等待 `pthread_join` 时，`ps` 显示阻塞与两个工作线程正常接收可以同时发生。

| 现场记录 | 50001 收包 | 58688 收包 | 两侧误投 | 飞机与 Shell |
|---|---|---|---|---|
| 第 1 轮 | | | | |
| 第 2 轮 | | | | |
| 第 3 轮 | | | | |
| 第 4 轮 | | | | |
| 第 5 轮 | | | | |
| 第 6 轮 | | | | |

**留档** 保存收发抓包、跨环末帧、接收轮次变化、发送恢复前后两次 `ps` 和双端口连续计数。当前镜像演示中断版收发，若需单独展示早期轮询实现，另备对应版本。

**课程依据** 2026 年《Project 5 指导书》原件 PDF 第 11–12、14、19–20、25–26 页及 Lecture 5 第 24、27–30 页。发包批次为本项目复现步骤，历史实测值仅供对照。
