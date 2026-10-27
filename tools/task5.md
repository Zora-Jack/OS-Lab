# Task 5 锁模式切换

本文包含 QEMU 测试与解析命令。开发板的镜像部署、串口采集和重复对照流程见
[Task 5 开发板单锁／双锁对照测试](task5_board.md)。

在项目根目录运行：

```bash
bash tools/task5.sh build both       # 构建两份并检查 app_image 完全一致
bash tools/task5.sh run biglock      # 构建并运行双核 QEMU，大内核锁
bash tools/task5.sh run split        # 构建并运行双核 QEMU，大内核锁 + 屏幕锁
```

`biglock` 中屏幕系统调用不释放大内核锁，屏幕驱动不获取独立屏幕锁。
`split` 中屏幕系统调用暂时释放大内核锁，屏幕驱动使用 screen_lock；
返回时重新取得大内核锁。其他调度和同步路径保持原样。
普通 make 默认 LOCK_MODE=split，保留此前的行为。

输出目录为 build-task5-biglock 和 build-task5-split。每个目录同时包含
QEMU 的 image、开发板的 kernel_image/app_image 和 task5-build.txt。
启动串口会打印 [LOCK] mode=...；构建记录包括提交号、计时/诊断配置及
镜像 SHA-256。提交号不代表工作区无未提交修改，应保存对应源码版本。

脚本不改测试程序、不切换 PERF_DIAG、不烧写 SD 卡。两份镜像使用当前
相同的测试源码和 time.h。正式采样前应关闭两处临时 PERF_DIAG；若仍需
诊断则保持开启，但将这轮明确记录为诊断运行。

脚本每次完整顺序重编译：现有 Makefile 按用户程序编译顺序分配链接地址，
因此不能把部分应用增量重编译当成可靠的镜像构建方式。两份输出同时保留，
不需要 clean 或 git checkout。若源码没有变化，也可以直接启动已有镜像：

```bash
make run-smp LOCK_MODE=biglock DIR_BUILD=build-task5-biglock
make run-smp LOCK_MODE=split DIR_BUILD=build-task5-split
```

不要混用目录和模式。Makefile 的 .lock-mode 记录会在模式改变时重编内核；
应用源码修改后请重新使用脚本完整构建。不要同时运行默认端口的两个 QEMU。

QEMU 的 U-Boot 中依次输入：

```text
virtio read 50200000 0 2
loadbootm
```

每轮只启动一次 exec condition &，形成稳定无飞机统计后，再 exec fly &。
每阶段建议约 90 秒，期间不清屏、不改绑核，完整流程见 perf_log.md。
退出 QEMU：Ctrl+A 后按 X。要记录串口：

```bash
mkdir -p perf-logs
script -q -f -c 'bash tools/task5.sh run biglock' perf-logs/task5-biglock-qemu-01.log
script -q -f -c 'bash tools/task5.sh run split' perf-logs/task5-split-qemu-01.log
```

两条命令分别运行、退出一轮后再执行另一条，下一轮换新日志名。
开发板切换时重新部署对应目录下的一对镜像；不能只替换一个文件。
这两种模式是具体的锁范围对照，不代表已把所有内核资源全部拆锁。

## 解析单锁和双锁日志

在宿主机的项目根目录执行，先结束对应轮次的采集。
以下方法不需要创建虚拟环境，也不需要安装 python3-venv：

```bash
cd /home/stu/OSLab-RISC-V/Project/Project1

# 首次使用，或者 /tmp 下依赖被清理后，执行一次。
python3 -m pip install --target /tmp/p3-lock-test-libs pyte
```

解析单锁日志（以已完成的第 02 轮为例）：

```bash
PYTHONPATH=/tmp/p3-lock-test-libs \
python3 tools/perf_log.py \
  perf-logs/task5-biglock-qemu-02.log \
  --output perf-logs/task5-biglock-qemu-02
```

解析双锁日志：

```bash
PYTHONPATH=/tmp/p3-lock-test-libs \
python3 tools/perf_log.py \
  perf-logs/task5-split-qemu-02.log \
  --output perf-logs/task5-split-qemu-02
```

查看两份汇总报告：

```bash
cat perf-logs/task5-biglock-qemu-02/summary.log
cat perf-logs/task5-split-qemu-02/summary.log
```

每个输出目录包含 `summary.log`（平均速度与下降比例）和 `samples.csv`
（逐窗口统计）。后续轮次将输入文件和输出目录中的 `02` 同步换成实际编号。
开发板日志使用相同解析命令，替换为对应板端原始日志和独立输出目录即可。

`no_fly` 是无飞机阶段，`with_fly` 是有飞机阶段；`retained` 为有飞机速度
除以无飞机速度，`decrease = 1 - retained`。指导书性能指标要求细粒度锁
版本的 `decrease <= 50%`。两阶段都必须有有效样本，不能用缺少某阶段的
报告判定通过。QEMU 与开发板分别比较。

如果提示 `No module named 'pyte'`，先确认执行命令带有上面的 `PYTHONPATH`；
如果临时依赖目录已经被清理，则重新执行安装命令。无需使用此前创建失败的
`/tmp/p3-task5-venv/bin/python`。
