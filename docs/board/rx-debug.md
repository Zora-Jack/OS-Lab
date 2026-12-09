# P5 实板调试记录 · RXDMT0 在第 31 项触发

[返回实板验收手册](README.md) · Debug 基线 `d483eda` · 双核 RISC-V 开发板 / E1000 Lite · 2026-12-08

**结论**　旧版在第 31 个描述符完成时收到了 RXDMT0，却要等 32 个连续 DD 才取包。线程醒来后原地重新阻塞，后续第 32、33 帧到达时没有观察到新的通知。将软件就绪判断改为 31 后，连续四次单包输入都触发了自然唤醒，每次消费一帧后回到 30 项。实板证明无需排空整个接收环。

本文记录完整 Debug 版本的命令和读数，历史手册可用 `git show c744269:docs/board/README.md` 查看。精简版使用[当前手册](README.md#rxdmt0-重复唤醒诊断)。

以下数值来自随文保存的实板截图。各组有独立启动和计数基准，不能跨组相减。旧版的诊断过程早于本次提交。

## 1. 从停在第 10 轮到确认通知缺失

普通接收已恢复 Task 3 的直接取包方式，Task 4 仍在中断中按 TCP 目标端口分发到两个软件队列。旧版运行 `exec recv2 -n1 -l80 -c &`，Windows 的 pktRxTx 依次执行 `send 10`、`send 30`、`send 10`、`send 30`。首次唤醒后停在 `iteration = 10`。PID 2 仍在普通接收等待队列，`ready=all=63`，`DMT=wake=run=1`，`claim=done=1`，`IMS=0x10`。数据已经到达，内核没有处理到第二次 RXDMT0。

| 对照 | 实板观察 | 说明 |
|---|---|---|
| [人工中断 rx irq](rx-evidence/ics.png) | DMT、wake、run 均从 1 升到 2，pkt 从 10 升到 60，再次阻塞时 ready=31 | 软件写 ICS 后，网卡、PLIC、线程调度和收包路径能工作 |
| [切换 rx drain 后重复两轮](rx-evidence/drain.png) | pkt 从 80 到 120 再到 160，DMT 从 2 到 3 再到 4，ICS 和 kick 均保持 1 | 排空后连续自然唤醒成功。DRAIN 只用于对照 |
| [BAM 开关](rx-evidence/bam.png) | Windows 仍能捕获约每 21 秒一帧的 342 字节 DHCP Discover，关闭 BAM 后 RDH 保持 4 | 软件 DHCP 过滤发生在 DMA 之后，无法阻止广播占用描述符。关闭 BAM 不清除已入环的帧 |

QEMU 在每次成功收帧后重新检查环形距离，满足条件时会尝试设置 RXDMT0 原因位。实板在同一低水位区间没有表现出相同的重复通知行为。阈值对照能解释本次故障，无法据此确定 E1000 Lite 内部 RTL 的全部触发条件。

## 2. 关闭广播后逐帧定位

`rx bam off` 后保持 HALF。板端每次输入 `rx` 记录快照，`rx log` 看事件。Q 表示内核读到 RXDMT0，R 表示线程从阻塞返回，B 表示即将再次阻塞。下表是同一轮旧版实测。

| 阶段 | RDH | RDT | ready | DMT | pkt | 现场 |
|---|---:|---:|---:|---:|---:|---|
| 第一次到达 31 | 31 | 63 | 31 | 1 | 0 | [Q → R → B，未回收描述符](rx-evidence/old-31.png) |
| 再到 32、33 | 33 | 63 | 33 | 1 | 0 | [已满足软件条件，仍在等](rx-evidence/old-33.png) |
| 到 34 后执行 rx wake | 34 | 4 | 29 | 1 | 1 | [软件唤醒，过滤 4 帧旧 DHCP 并交付 1 帧](rx-evidence/old-rearm.png) |
| 从 29 重新增至 31 | 36 | 4 | 31 | 2 | 1 | [再次自然通知，仍然醒来即阻塞](rx-evidence/old-rearm.png) |

## 3. 单行修复和最小复现

[驱动 e1000_rx_half_ready()](../../drivers/e1000.c#L202) 从 `(RDT + 1) % RXDESCS` 开始检查连续 DD。初始化 RDH=0、RDT=63，稳定状态下按 `(RDT - RDH + 64) % 64` 算环形距离。第一次通知时 RDH=31、RDT=63，距离为 32，已完成 31 项。消费一帧后 RDT 回绕到 0，距离恢复到 33。硬件半环配置未变。

```diff
-    for (uint32_t i=0;i<RXDESCS/2;i++){
+    for (uint32_t i=0;i<(RXDESCS - 1) / 2;i++){
```

按[上板手册](README.md#rxdmt0-重复唤醒诊断)构建 `RX_DIAG=1`。复位后立即 `rx bam off`，用 `rx` 确认 ready=0。再启动 `exec recv2 -n1 -l80 -c &`。Windows 发 30 帧，再分四次各发 1 帧，每次等 PID 2 再次阻塞后再发。全程不执行人工中断、软件唤醒或 DRAIN。若启动时有旧帧，不能直接套用下表。

| [新版逐包实测](rx-evidence/new-31.png) | RDH | RDT | ready | DMT / wake / run | pkt |
|---|---:|---:|---:|---|---:|
| send 30 | 30 | 63 | 30 | 0 / 0 / 0 | 0 |
| 第一次 send 1 | 31 | 0 | 30 | 1 / 1 / 1 | 1 |
| 第二次 send 1 | 32 | 1 | 30 | 2 / 2 / 2 | 2 |
| 第三次 send 1 | 33 | 2 | 30 | 3 / 3 / 3 | 3 |
| 第四次 send 1 | 34 | 3 | 30 | 4 / 4 / 4 | 4 |
| 再 send 10 | 44 | 13 | 30 | 5 / 5 / 5 | 14 |

[批量复测](rx-evidence/new-batch.png)中初始已有 1 帧，累计交付 50 帧、过滤 1 帧 DHCP、回收 51 项，剩余 30 项。DMT、wake、run 均为 3，ICS、kick 均为 0。屏幕中板端的 `send 10` 报 Unknown command，不算一次发包，发包命令应在 Windows 工具中输入。

## 4. 同版实板回归

| 测试 | 首轮结果 | 寄存器与计数 |
|---|---|---|
| [recv2 72 帧](rx-evidence/recv72.png) | 5102 字节，末包 71，Requests 71 | RDH=40，RDT=7，ready=32，recycled=72 |
| [recv2 144 帧](rx-evidence/recv144.png) | 10258 字节，末包 143，Requests 143 | RDH=52，RDT=15，ready=36，recycled=144 |
| [recvport 与 fly](rx-evidence/recvport.png) | 50001 显示 192，58688 显示 224 | 两侧 mismatches=0，计数每 16 帧刷新 |

测试载荷从 0 连续编号时，长度随十进制位数增加，72 帧为 `10×70 + 62×71`，144 帧为 `10×70 + 90×71 + 44×72`。末帧和总长度吻合，不能代替逐帧查重和顺序校验。双端口截图也不能用于精确计算丢包数。

**验收边界**　指导书书内第 16 页要求初始化 BAM=1，第 22 页及 Lecture 5 第 24、27 页说明半环通知和阻塞。31 项是针对本板的实测实现。上述新版接收回归使用 BAM=OFF，复位默认仍为 ON。正式精简前保留这份对照，默认广播开启时的回归需另行记录。
