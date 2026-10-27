# Task 5 开发板单锁／双锁对照测试

本文与 [QEMU 锁模式切换和解析流程](task5.md) 对应。
每组对照先测 biglock，再测 split；每种模式分别记录“无飞机 → 有飞机”。
板端切换模式需要部署对应镜像并重新启动，不能在运行中的 OS 内切换。

## 1. 准备与构建（宿主机）

```bash
cd /home/stu/OSLab-RISC-V/Project/Project1
mkdir -p perf-logs
bash tools/task5.sh build both
```

脚本生成两种模式的全部镜像，并检查两份 app_image 完全一致：

| 模式 | 目录 | 保护方式 |
|---|---|---|
| biglock | build-task5-biglock | 屏幕操作也由大内核锁保护 |
| split | build-task5-split | 大内核锁 + 独立屏幕锁 |

开发板使用每个目录中的 kernel_image 和 app_image；image 是 QEMU 使用的合并镜像。
查看两份 task5-build.txt，确认时间片相同（当前 100 Hz），producer/consumer
都为 PERF_DIAG=0。脚本不会自动关闭诊断或烧写 SD 卡。源码变化后重新完整构建。

## 2. 确认串口和 SD 卡（宿主机）

连接开发板串口，插入需要烧写的 SD 卡，检查设备：

```bash
ls -l /dev/ttyUSB*
ls -l /dev/serial/by-id/
lsblk -o NAME,PATH,SIZE,MODEL,TRAN,FSTYPE,MOUNTPOINTS
```

本文采集命令以 /dev/ttyUSB1 为例，必须根据实际连接替换。可以使用
/dev/serial/by-id/ 下对应串口的稳定路径。终端至少准备 80 列、50 行。

烧写命令中的 `<SD卡设备>` 和 `<OS分区>` 是占位符，必须替换后才能执行。
确认 SD 卡及其 OS 分区；若目标分区已挂载，先卸载该分区。Makefile 默认
/dev/sdb 和 /dev/sdb3 不代表它们在本次连接中就是实验卡，不能盲用默认值。
串口设备和 SD 卡设备是两回事：串口用于交互，SD 卡用于部署镜像。

## 3. 部署单锁镜像（宿主机）

以下命令会实际写磁盘；替换占位符为已确认的设备：

```text
make floppy LOCK_MODE=biglock DIR_BUILD=build-task5-biglock DISK=<SD卡设备> OS_PARTITION=<OS分区>
```

该目标先生成开发板镜像，然后把 kernel_image 和 app_image 写入同一个
OS 分区的相应扇区。应用起始扇区从内核镜像元数据计算，不需要手工填写。
完成后按实验设备的既有流程安全移除 SD 卡，并装入开发板。

## 4. 采集单锁测试（宿主机 → 开发板）

先退出 minicom 和其他串口读取程序，再在宿主机项目目录启动采集：

```bash
sudo python3 tools/board_capture.py \
  --device /dev/ttyUSB1 \
  --output "$PWD/perf-logs/task5-biglock-board-01.log"
```

参数为 115200、8N1、无软硬件流控。该窗口同时显示串口输出、转发键盘输入、
保存原始字节，不需要另开 minicom，也不要通过管道运行采集工具。
不要使用普通 minicom -C 替代：此前捕获会丢失解析所需的 ANSI 光标定位序列。

启动采集后再复位开发板，在板端 U-Boot 提示符下执行：

```text
loadbootm
```

这里沿用开发板已有的 SD 启动流程；不要输入 QEMU 专用的 virtio read 命令。
确认启动标识：

```text
[LOCK] mode=biglock (kernel only)
```

进入 OS shell 后，只执行一次：

```text
exec condition &
```

确认 total 持续增加、PERF 格式正常且首尾序号一致；正式镜像不应出现
[P]、[C] 临时诊断输出。每个 PERF 窗口约十秒。

等序号达到 000009 左右（约 90 秒），在同一个 OS shell 输入：

```text
exec fly &
```

确认飞机实际启动，同时生产消费继续更新。再等约九个窗口，例如序号到
000018 左右。若在第 12 个窗口才启动飞机，则等到约第 21 个窗口。
序号在飞机启动后不会归零。

采集期间不 clear、不改绑核、不重复启动 condition/fly、不运行其他测试。
如果无飞机阶段长期没有统计或序号不推进，保留日志并先定位问题，不要靠启动
飞机“恢复”统计，也不能把缺少无飞机基线的一轮当成有效性能对照。

完成后按 **Ctrl+]** 退出采集，确认出现 Capture saved。
这只停止宿主机采集，不会停止板上的任务；下一轮必须重新启动开发板。

## 5. 部署并采集双锁测试

按设备既有流程停止开发板、取卡并连接宿主机。重新确认 SD 卡设备名，
替换以下占位符后部署另一对镜像：

```text
make floppy LOCK_MODE=split DIR_BUILD=build-task5-split DISK=<SD卡设备> OS_PARTITION=<OS分区>
```

完成后将 SD 卡装回开发板。在宿主机项目目录启动新的采集：

```bash
sudo python3 tools/board_capture.py \
  --device /dev/ttyUSB1 \
  --output "$PWD/perf-logs/task5-split-board-01.log"
```

再复位开发板，在 U-Boot 中输入 loadbootm，确认：

```text
[LOCK] mode=split (kernel + screen)
```

重复相同两个阶段：

1. OS shell 执行 exec condition &，采集约九个窗口。
2. 执行 exec fly &，确认飞机出现，再采集约九个窗口。
3. 按 Ctrl+] 结束采集。

两种模式必须使用相同时间片、测试源码、诊断开关及采样方法。

## 6. 解析两份日志（宿主机）

不需要虚拟环境或 python3-venv。首次使用，或 /tmp 依赖被清理后执行：

```bash
python3 -m pip install --target /tmp/p3-lock-test-libs pyte
```

在项目根目录解析单锁：

```bash
PYTHONPATH=/tmp/p3-lock-test-libs \
python3 tools/perf_log.py \
  perf-logs/task5-biglock-board-01.log \
  --output perf-logs/task5-biglock-board-01
```

解析双锁：

```bash
PYTHONPATH=/tmp/p3-lock-test-libs \
python3 tools/perf_log.py \
  perf-logs/task5-split-board-01.log \
  --output perf-logs/task5-split-board-01
```

查看结果：

```bash
cat perf-logs/task5-biglock-board-01/summary.log
cat perf-logs/task5-split-board-01/summary.log
```

每个目录含 summary.log（汇总）和 samples.csv（逐窗口数据）。解析器会排除
初始窗口和启动飞机后的第一个窗口；保留所有原始日志，便于核对缺失或异常窗口。

## 7. 判定与重复测试

| 字段 | 含义 |
|---|---|
| no_fly average | 无飞机阶段加权平均消费速度 |
| with_fly average | 有飞机阶段加权平均消费速度 |
| retained | 有飞机速度 / 无飞机速度 |
| decrease | 1 - retained |

两阶段都必须有有效样本。出现 no complete samples、PERF 异常字符或大量
异常长窗口时，应先核查，不能直接以该轮判定通过。
指导书性能要求为细粒度锁版本 decrease <= 50%，即 retained >= 50%。
单锁结果作为对照，不要求单锁也达到该门槛。当前 split 的实际拆分范围是
屏幕锁分离，应在报告中如实说明；吞吐量测试不能单独证明全部并发正确性。

建议各模式重复三轮，分别使用 01、02、03；每轮从重新启动开始。
采集工具拒绝覆盖同名日志，换新文件名即可。解析输入与输出目录的轮次同步修改。
同一版本且源码未变时，可以复用已构建镜像；切换模式仍需部署对应镜像。

| 环境 | 模式 | 轮次 | 无飞机 items/s | 有飞机 items/s | 下降比例 |
|---|---|---|---|---|---|
| 开发板 | biglock | 01 | | | |
| 开发板 | split | 01 | | | |

板端与 QEMU 分别比较，不能把两种环境的速度混算。保存原始日志、CSV、汇总、
两份 task5-build.txt 和对应源码版本。

## QEMU 与开发板操作对应

| 操作 | QEMU | 开发板 |
|---|---|---|
| 构建 | task5.sh build both | 同一命令，使用生成的拆分镜像 |
| 切换模式 | run biglock / run split | 部署相应目录的 kernel_image + app_image，重启 |
| 采集 | script 包住 QEMU 命令 | board_capture.py |
| 启动 | virtio read …，然后 loadbootm | 既有 SD 启动流程，loadbootm |
| 工作负载 | condition → fly | 相同 |
| 结束 | Ctrl+A，再 X | Ctrl+] 结束采集；下一轮重启板子 |
| 日志名 | task5-模式-qemu-轮次.log | task5-模式-board-轮次.log |
| 解析 | perf_log.py | 相同 |
