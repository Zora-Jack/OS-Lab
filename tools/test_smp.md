# Project 3 双核自动回归

`test_smp.py` 使用独立 QEMU 进程、串口输入和 80×50 ANSI 终端解析运行已有测试程序，不修改内核或用户测试程序。每组使用新虚拟机和磁盘快照，不连接正在手动使用的 QEMU，不使用 guest `kill` 清理任务。

## 使用

在项目根目录执行：

```bash
python3 -m venv /tmp/p3-test-venv
/tmp/p3-test-venv/bin/pip install pyte
make elf image DIR_BUILD=/tmp/p3-smp-build
/tmp/p3-test-venv/bin/python tools/test_smp.py --image /tmp/p3-smp-build/image
```

建议使用全新构建目录，避免旧目标文件或头文件依赖遗漏影响结果。脚本不自动构建。

可选参数：

```bash
python tools/test_smp.py --image /tmp/p3-smp-build/image \
  --cases multicore barrier condition mailbox --runs 10 \
  --mailbox-seconds 25 --output /tmp/p3-smp-report
```

`--qemu`、`--uboot` 可覆盖默认的 `$HOME/OSLab-RISC-V` 下课程工具路径。

## 判定与边界

- multicore：每轮重新清屏，核对两个计算结果均为独立计算出的 630、计时为正，且前台 shell 提示符恢复。默认十轮累计创建 40 个进程，超过 16 个 PCB 槽位，验证创建/退出和槽位复用。保留所有耗时和加速比，不设置固定加速比门槛。这不能证明栈地址复用或排除内存泄漏。
- barrier：三个任务均显示第 9 轮退出屏障（零起始，共十轮），并且父任务退出、shell 恢复。
- condition：观察生产者累计生产 30 个商品、三个消费者累计消费 30 个，并确认 shell 仍可执行 ps。消费者设计为无限循环，测试结束时可能睡眠或等待条件，不把无法前台退出判为失败。
- mailbox：启动一个服务端和两个客户端，在指定时间内观察至少三次不同接收量，接收量增长，观察到的 errorBytes 都为 0，并确认 shell 仍可执行 ps。这是有限时间的终端可见抽样，不是逐包验证或长时间压力测试。

脚本通过终端画面而非简单删除 ANSI 转义码匹配结果，因为屏幕驱动会按坐标逐字重绘。输出严重错位也会导致测试失败，此时应阅读保存的画面和串口记录区分显示错误与内核错误。

每组目录保留 serial.log、qemu.log、关键屏幕快照及超时画面；总报告为 results.json。任一测试失败时进程返回非零。启动失败不会自动重试掩盖；需要检查后重新运行并保留原报告。

本脚本不验证 taskset、跨核 kill、细粒度锁，也不证明所有并发时序正确。性能测量应尽量减少其他 QEMU 和宿主负载，比较多次结果。
