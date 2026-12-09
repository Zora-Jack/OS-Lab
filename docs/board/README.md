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

默认开启广播，普通接收会交付 DHCP 广播帧。进行固定单播测试时，每次复位后先执行 `bam off` 再接网线，避免旧帧进入硬件环。两种镜像都支持该命令。切换不会清除已到达的帧。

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

**首轮未返回时先留证。** 等约 5 秒，先在板端执行 `ps`，保存进程状态和补发前的抓包。再逐批补发 `send 40`，每次观察是否返回，记录补发次数。补发后完成单独标注，不计为首次发送通过。随后复位，继续分批对照。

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

`bam off` 关闭以太网广播接收，`bam on` 恢复。Shell 在 RCTL 回读成功后显示 `BAM=OFF` 或 `BAM=ON`。两者都不重置描述符环。该开关同时影响 DHCP 和 ARP 广播，无法停止发送源。Wireshark 仍能抓到线上广播。测试时确认 pktRxTx 使用目的 MAC `00:0a:35:00:1e:53` 的单播帧。

### RXDMT0 重复唤醒诊断

1. 复位后先执行 `bam off` 再接网线，启动 `exec recv2 -n1 -l80 -c &`。保持接收程序运行。
2. Windows 发 `send 30`，板端 `ps` 确认接收进程为阻塞状态，首轮暂未返回。
3. 在 Windows 每次输入 `send 1`，共四次。每次等待板端打印稳定再发下一帧。无残留和干扰帧时，预期 iteration 从 1 增至 4。每轮取走一帧后留下 30 个已完成描述符。
4. 如需查看旧版 SNAP、EVNT 和故障注入命令，参阅[历史排障记录](rx-debug.md)及提交 `c744269`。当前普通版 `ps` 仅显示进程状态，测试版额外显示 TX 统计。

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
