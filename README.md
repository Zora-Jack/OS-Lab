# Project 5 网络设备驱动

`Project5` 在 `a964f9a` 合入课程 P5 startcode（`9c2386a`）。**Task 1–3 已通过双核 QEMU 功能测试**，覆盖轮询发送、跨环接收，以及收发进程的阻塞与中断唤醒。

[P5 实板验收手册（Task 1–4）](docs/board/README.md)

## 构建与启动

在仓库根目录执行 `make run-smp`，到 U-Boot 的 `=>` 提示符输入 `loadbootm`。看到 `root@UCAS_OS` 即可使用 shell。默认镜像包含 shell 和 P5 的 `fly`、`send`、`recv`、`recv2`、`recvport`。[测试程序](test/test_project5)

`make run-net` 挂载 E1000，`make debug-net` 同时启用 GDB。两个目标默认使用课程 QEMU 的 TAP 脚本和 `tap0` 接口。[构建配置](Makefile)

## 开发记录

| 任务 | 实现 |
|---|---|
| Task 1 轮询发送（`e474af3`） | 映射 E1000 的 MMIO 寄存器，初始化发送描述符环，接通 `sys_net_send()`。 |
| Task 2 轮询接收（`bd68a05`） | 初始化 64 项接收描述符环，接收时记录每帧长度、回收描述符并更新 `RDT`。`sys_net_recv()` 可以一次接收多帧。 |
| Task 3 接收中断（`6be5da6`） | 接收环内就绪的描述符不足一半时阻塞进程。`RXDMT0` 到达后唤醒等待者，恢复接收。 |
| Task 3 发送中断（`6203c38`） | 发送环满时启用 `TXQE`，重试仍忙则阻塞。中断处理关闭 `TXQE` 并唤醒等待者，发送进程恢复后重试原帧。 |

主核从设备树取得 E1000 和 PLIC 地址并初始化设备。外部中断处理通过 PLIC claim 取得中断号，分发网卡中断后执行 completion。[设备映射](kernel/mm/ioremap.c) · [主核初始化](init/main.c) · [E1000 驱动](drivers/e1000.c) · [网络系统调用](kernel/net/net.c) · [外部中断入口](kernel/irq/irq.c) · [PLIC 驱动](drivers/plic.c)

合并时保留了课程网络系统调用号 `NET_SEND=63`、`NET_RECV=64`，`THREAD_JOIN` 调整为 `65`，广播开关使用 `NET_BAM=66`。使用 `pthread_join` 的程序需要用本分支的用户库重新编译。为容纳 `recv2` 的可加载段，镜像工具和内核加载器的单应用内存上限均从 64 KiB 调为 256 KiB。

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

普通接收和双端口监听分开运行。`recv`、`recv2` 等待半环就绪后直接取硬件帧。运行 `exec recvport &` 时，内核在中断中按 TCP 目标端口分发到两个各 64 项的软件队列。复位默认接收广播，普通接收会交付 DHCP 等广播帧。用 Shell 的 `bam off` 关闭广播，`bam on` 恢复。每次有效接收调用按端口参数选择模式。两种程序同时运行会互相切换接收路径，可能导致等待线程无法被唤醒。请分开测试，独立测试前可复位以清除残留帧。

启动 `pktRxTx` 时按名称选择 `tap0` 对应的编号。若启动 QEMU 时 `tap0` 报 `Device or resource busy`，可以在启动命令和 `ip link` 命令中换成空闲的 TAP 名称，并在工具里选择这个接口。每轮接收测试从空接收环开始，使用新启动的 QEMU 并只运行一个接收进程。

| 任务 | 操作 | 通过标志 |
|---|---|---|
| Task 1 发送 | 终端 B 运行 `sudo ./pktRxTx -m 3`。选好接口后，在终端 A 执行 `exec send`。 | QEMU 显示 `totally send package 4/4`，宿主机的接收计数增加 4 帧。 |
| Task 2 跨环接收 | 终端 A 执行 `exec recv2 -n72 -l80 -c &`。终端 B 运行 `sudo ./pktRxTx -m 1`，选好接口后在工具提示符输入 `send 104`。 | 第一次接收完成，显示 `packet 71`，载荷含 `Requests: 71`。72 帧超过一圈的 64 项描述符。多发的帧给当前版本的半环唤醒留出余量。 |
| Task 3 接收中断 | 终端 A 执行 `exec recv2 -n1 -l80 -c &`。终端 B 运行 `sudo ./pktRxTx -m 1`，选好接口后输入 `send 10`。回终端 A 执行 `ps`，再到终端 B 输入 `send 30`。 | 补发前，接收进程的首轮接收仍在等待，`ps` 的 `STATUS` 列为 `0`（`TASK_BLOCKED`）。补发后累计 40 帧，达到半环通知条件，原 `recv2` 在 `RXDMT0` 唤醒后开始显示 `iteration` 和收到的包。 |

### Task 3 发送环满测试记录

测试使用独立的双核 QEMU 和临时镜像，镜像里的发送程序连续提交 80 帧。先验证正常发送，再通过 QEMU qtest 暂停 E1000 的发送单元，使描述符环填满。实测 `ps` 显示发送进程 `STATUS=0`，`TDH=16`、`TDT=15`，`IMS=0x12`。恢复发送单元后，`TXQE` 唤醒原进程，宿主机按顺序收齐 80 帧，逐帧核对载荷且每帧只出现一次。最终 `IMS=0x10`，表示已关闭 `TXQE`，同时保持 `RXDMT0` 启用。
