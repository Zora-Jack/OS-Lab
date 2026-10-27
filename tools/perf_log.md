# Task 5 吞吐量日志

consumer 每秒显示瞬时速度，每十秒显示一次 avg10s 和 PERF 统计行。
平均速度使用该窗口消费量 / 实际经过时间；打印耗时包含在后续窗口中。
统计行在消费者下一行，不要让其他程序覆盖这两行。

## 采集

重新构建包含新 consumer 的镜像。QEMU 在宿主终端执行：

```bash
mkdir -p perf-logs
script -q -f -c 'make run-smp' perf-logs/biglock-qemu.log
```

开发板先部署新镜像，退出已有 minicom，再使用原始串口采集工具：

```bash
mkdir -p perf-logs
sudo python3 tools/board_capture.py --device /dev/ttyUSB1 \
  --output "$PWD/perf-logs/biglock-board-raw-01.log"
```

该工具只使用 Python 标准库，115200、8N1、无软硬件流控。按 Ctrl-] 退出。
不要同时运行 minicom 或其他串口读取程序。工具拒绝覆盖已有日志。
先启动采集，再复位开发板，从启动前开始记录；使用实际串口替换 /dev/ttyUSB1。
普通 minicom -C 在当前环境会丢失 ANSI 定位序列，不能用于本解析器。

两种环境启动 OS 后都执行：

```text
exec condition &
```

运行至少 40 秒后执行（保持此命令形式，以供日志脚本识别阶段）：

```text
exec fly &
```

再运行至少 40 秒后退出 QEMU 或按 Ctrl-] 退出板端采集。日志应从启动前开始记录；
一次日志只运行一组 condition，启动 fly 后不要关闭它，也不要清屏或覆盖 PERF 行。
脚本根据 shell 中的 exec fly & 自动区分阶段；须确认飞机确实启动成功。
初始十秒窗口及启动飞机后的第一个窗口会被排除，避免启动与跨阶段样本影响。
如果某窗口统计丢失，脚本仅汇总捕获到的完整窗口；samples.csv 保留序号供检查。

## 生成报告

在已有 Python 环境安装 pyte（例如 pip install --user pyte），运行：

```bash
python3 tools/perf_log.py perf-logs/biglock-qemu.log --output perf-logs/biglock-qemu
python3 tools/perf_log.py perf-logs/biglock-board-raw-01.log --output perf-logs/biglock-board
```

输出 samples.csv 和 summary.log，包含每个窗口、两个阶段的加权平均速度、
速度保留比例及下降比例。细粒度锁版本用不同文件名记录，并使用相同测试配置。
QEMU 和开发板分别比较，不能将两种环境的数据作为同一组对照。
本测试测吞吐量，不独立证明库存正确性或所有同步时序正确。
