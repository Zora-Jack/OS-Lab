# Task 5：单锁、双锁、三锁 QEMU / 开发板对照

本工具是 `tools/task5_compare.py`，提供固定版本构建、QEMU 自动测试、开发板原始串口采样和三模式报告。它不烧写磁盘、不修改当前检出、不修改内核或测试程序，不代替并发正确性测试。

**交付时仅编写脚本和文档，没有执行脚本、构建、QEMU、串口访问或板端测试。首次使用应先完成一轮冒烟测试，再进行正式三轮采样。**

## 1. 三种模式的准确含义

| 标签 | 默认提交 | 构建参数 | 实际方案 |
|---|---|---|---|
| single | `404896a` | `LOCK_MODE=biglock` | 早期大内核锁，屏幕也在大锁内 |
| double | `404896a` | `LOCK_MODE=split` | 大内核锁 + 独立屏幕锁 |
| triple | `94ba55f` | `LOCK_MODE=split` | 后续调度锁版本：kernel + screen + sched |

**不要用当前最新提交的 `LOCK_MODE=biglock` 冒充 single。** 最新代码即使关闭屏幕分离，调度和同步仍使用调度锁。

single/double 是相同代码中的锁范围对照；double/triple 是两个实现阶段的对照，后者包含调度、同步和生命周期修复，不能把所有差异只归因于增加一把锁。

构建器从 Git 提交导出源文件到独立目录，不创建分支、不修改 Git 索引、不包括未提交改动。默认引用可用 `--base-ref`、`--triple-ref` 覆盖，但调用者必须核实所选版本确实具有表中的锁语义。脚本不能自动判断任意提交的锁设计。

## 2. 环境与依赖

在仓库根目录操作：

```bash
cd /home/stu/OSLab-RISC-V/Project/Project1
```

需要 Linux、Python 3.9+、Git、make、gcc、课程 RISC-V 交叉编译器，以及课程 QEMU / U-Boot。构建和报告只使用 Python 标准库，采样需要 `pyte`。

可将依赖放在临时目录，避免修改系统 Python：

```bash
python3 -m pip install --target /tmp/p3-lock-test-libs pyte
```

以下采样命令使用 `PYTHONPATH` 指向该目录；若依赖目录被清理，需要重新安装。构建路径建议不含空格、逗号或 make 特殊字符，课程 Makefile 和 QEMU drive 参数并不全面支持这些路径。

## 3. 构建三个固定版本

```bash
python3 tools/task5_compare.py build \
  --output /tmp/p3-three-lock-build-01
```

输出目录必须不存在，失败的构建也保留，不自动删除或覆盖。需要重建时换一个目录。

脚本对每种模式：

1. 解析完整提交号，导出源码到 `<输出>/<模式>/source`。
2. 检查 producer/consumer 的 `PERF_DIAG=0`。
3. 使用 `make -j1 -B image MODE=qemu DIR_BUILD=build-compare LOCK_MODE=...` 完整顺序构建。
4. 保存 `build.log`、完整提交号、构建命令、TIMER 宏和镜像 SHA-256。
5. 检查三份 `app_image` 完全相同，TIMER 宏相同。
6. 仅在所有检查成功后发布顶层 `manifest.json`。

典型目录：

```text
/tmp/p3-three-lock-build-01/
  manifest.json
  single/
    manifest.json
    build.log
    source/build-compare/{image,kernel_image,app_image,...}
  double/...
  triple/...
```

不使用工作区现有的 `build/` 或 `build-task5-*`。应用镜像不同、诊断开关开启、时间片不同都使构建失败，不能跳过检查继续比较。独立目录可能影响某些工具链生成物；如应用哈希不一致，先检查镜像和构建日志，不自动替换应用镜像。

运行阶段会重新核对 manifest 中所有镜像的哈希。构建目录不要移动，manifest 保存的是绝对路径。复制实验时应保留路径或重新构建，不能手工改哈希掩盖镜像变化。

## 4. 测量协议

每次运行使用新的启动状态，只创建一组 condition 和一个 fly：

```text
exec condition &
    → 一个 producer、一个 consumer
    → 排除首个完整 PERF 窗口
    → 默认保留 8 个有效无飞机窗口
exec fly &
    → 排除命令发送后的首个新 PERF 窗口
    → 观察飞机图案，保留 8 个有效有飞机窗口
```

每个窗口约十秒，使用 guest 的实际 tick 差计算时间。每阶段通常约九十秒，默认宿主机超时为 300 秒；按样本数量切换阶段，不按固定睡眠时间强行结束。

为保守处理阶段边界，在发送命令前切换采样阶段，因此会排除下一条新 PERF 记录。事件时间保存在 `events.json`。飞机检测使用终端图案中的 `~~~~~`，是有限的启动可见性检查，不是对 fly 全部执行过程的证明。

保持相同负载、双核、时间片、打印频率和未额外绑核的条件。producer 每次生产一个单位、consumer 每次消费一个单位；正常关闭诊断输出。消费者每次读取 tick 的开销包含在结果中。

工具使用 `pyte` 重建 80×50 终端，而非直接从差分串口输出搜索文本。检查首尾序号、序号连续性、非零计数、计时频率和窗口时长；跳号/重置视为失败，重复序号忽略。少于 9.9 秒的窗口视为异常；大于 15 秒的窗口保留但发出警告，不自动删去慢样本。

每阶段至少允许设置两个有效窗口。正式测试保持默认八个或更多。这里测量 items/s，不是 mailbox bytes/s，也不独立校验库存守恒。

## 5. QEMU：自动执行三个模式

先确认没有同时运行其他重负载模拟器，然后：

```bash
PYTHONPATH=/tmp/p3-lock-test-libs \
python3 tools/task5_compare.py qemu \
  --manifest /tmp/p3-three-lock-build-01/manifest.json \
  --output perf-logs/three-lock-qemu-01 \
  --rounds 3
```

自动执行顺序：

```text
第 1 轮：single → double → triple
第 2 轮：double → triple → single
第 3 轮：triple → single → double
```

每个模式启动全新的双核 QEMU，使用磁盘 snapshot，不连接手动运行的 QEMU，不使用 guest kill 清理。串口使用标准输入输出，不占默认调试端口。脚本自动发送：

```text
virtio read 50200000 0 2
loadbootm
exec condition &
exec fly &
```

不要手动向自动化实例输入其他命令。默认三轮九次运行，仅采样约 27 分钟，另有启动时间。

默认二进制：

```text
~/OSLab-RISC-V/qemu/riscv64-softmmu/qemu-system-riscv64
~/OSLab-RISC-V/u-boot/u-boot
```

可通过 `--qemu /绝对路径` 和 `--uboot /绝对路径` 覆盖。脚本使用课程 QEMU 的 `-d oslab`，普通上游 QEMU 未必支持。

首次冒烟测试示例（单独目录，不作为正式实验结果）：

```bash
PYTHONPATH=/tmp/p3-lock-test-libs \
python3 tools/task5_compare.py qemu \
  --manifest /tmp/p3-three-lock-build-01/manifest.json \
  --output perf-logs/three-lock-smoke-01 \
  --rounds 1 --samples 2
```

可以使用 `--phase-timeout 600` 或 `--boot-timeout 180` 延长超时，但正式对照各模式应保持相同参数。

## 6. 开发板完整流程：make image → make floppy → 插卡上板 → 采样

以下命令都是**使用时由你执行的操作说明**。测试脚本不自动烧写 SD 卡。宿主机负责编译、烧写和串口采集；开发板负责运行 OS。

### 6.1 首次准备：生成三个版本的源码目录和 manifest

如果已经完成第 3 节构建，直接进入 6.2，不要对同一个输出目录重复执行 build。

```bash
cd /home/stu/OSLab-RISC-V/Project/Project1
python3 tools/task5_compare.py build \
  --output /tmp/p3-three-lock-build-01
```

这个命令已在三个独立源码目录中分别执行过完整 `make image`，并生成顶层 `manifest.json`。下面仍明确列出每种模式上板前的 `make image` 和 `make floppy`，避免在错误的源码目录或镜像目录操作。

后续所有路径都以本次构建目录 `/tmp/p3-three-lock-build-01` 为例。若你使用其他目录，必须统一替换，不能混用不同构建批次的 manifest 和镜像。

### 6.2 选择模式，在对应源码目录执行 make image

**每次只执行下面一种模式的命令。不要在当前最新项目根目录直接编译 single 或 double。**

单锁 single：

```bash
cd /tmp/p3-three-lock-build-01/single/source
make -j1 image MODE=qemu LOCK_MODE=biglock DIR_BUILD=build-compare
```

双锁 double：

```bash
cd /tmp/p3-three-lock-build-01/double/source
make -j1 image MODE=qemu LOCK_MODE=split DIR_BUILD=build-compare
```

三锁 triple：

```bash
cd /tmp/p3-three-lock-build-01/triple/source
make -j1 image MODE=qemu LOCK_MODE=split DIR_BUILD=build-compare
```

这里沿用初次构建的 `MODE=qemu`，一次生成完整镜像集合：

```text
当前源码目录/build-compare/kernel_image   ← 上板烧写使用
当前源码目录/build-compare/app_image      ← 上板烧写使用
当前源码目录/build-compare/image          ← QEMU 合并镜像，不直接用于本流程烧写
```

`MODE=qemu` 不表示这些拆分镜像不能上板：三个历史版本使用同一对 `kernel_image/app_image`，QEMU 额外将它们打包为 `image`。后面的 `make floppy` 会调用 `board-image`，将拆分镜像写入 SD 卡。

初次已完整构建，且没有改源码，所以这里无需 `-B` 或 `clean`。如果你改过导出的源码，或者镜像与 manifest 不符，应回到第 3 节建立新的构建批次，不要直接修改 manifest 中的哈希继续测量。

在当前模式的 source 目录确认文件：

```bash
ls -lh build-compare/kernel_image build-compare/app_image build-compare/image
sha256sum build-compare/kernel_image build-compare/app_image build-compare/image
cat ../manifest.json
```

核对三个 SHA-256 与该模式 manifest 的 `images` 字段一致。必须先确保 `make image` 成功，再烧写。

### 6.3 将 SD 卡插入宿主机，确认磁盘和 OS 分区

停止开发板运行，断电后取出 SD 卡，插入宿主机读卡器。查看：

```bash
lsblk -o NAME,PATH,SIZE,MODEL,TRAN,FSTYPE,MOUNTPOINTS
```

必须分清三个路径：

| 参数 | 示例，仅用于解释 | 含义 |
|---|---|---|
| `DISK` | `/dev/sdb` | 整张实验 SD 卡 |
| `OS_PARTITION` | `/dev/sdb3` | 实验既有布局中的 OS 分区，实际写入目标 |
| `--port` | `/dev/ttyUSB1` | 开发板串口，与磁盘烧写无关 |

示例设备名不能直接当成本机实际设备。根据容量、型号和已有实验分区布局确认实验卡，**本流程不重新分区，也不格式化 SD 卡**。若目标 OS 分区已挂载，先卸载它。以下尖括号都是占位符，替换后才能执行：

```text
sudo umount <实际OS分区>
```

如果该分区没有挂载，就无需执行卸载命令。不要依赖 Makefile 默认的 `/dev/sdb`、`/dev/sdb3`；烧写时显式指定设备。

### 6.4 在同一模式的 source 目录执行 make floppy

下面明确列出三种模式。**只烧写本轮准备测试的模式，设备占位符必须替换为上一步确认的实际路径。**

single：

```text
cd /tmp/p3-three-lock-build-01/single/source
make -j1 floppy MODE=board LOCK_MODE=biglock DIR_BUILD=build-compare DISK=<实际SD卡设备> OS_PARTITION=<实际OS分区>
```

double：

```text
cd /tmp/p3-three-lock-build-01/double/source
make -j1 floppy MODE=board LOCK_MODE=split DIR_BUILD=build-compare DISK=<实际SD卡设备> OS_PARTITION=<实际OS分区>
```

triple：

```text
cd /tmp/p3-three-lock-build-01/triple/source
make -j1 floppy MODE=board LOCK_MODE=split DIR_BUILD=build-compare DISK=<实际SD卡设备> OS_PARTITION=<实际OS分区>
```

`make floppy` 会先生成/更新 `board-image`，再执行：

1. 显示指定 SD 卡的分区信息。
2. 从 `kernel_image` 元数据读取应用起始扇区。
3. 把 `kernel_image` 写入 **OS 分区相对扇区 0**。
4. 把 `app_image` 写入同一 OS 分区的应用起始扇区。

因此，不需要手工计算第二个镜像的偏移，也不要把合并的 `image` 替代这两份文件。`floppy` 是会实际写盘的目标，不是仅生成镜像的目标。

等待命令成功结束，无 `dd` 或构建错误后执行：

```bash
sync
```

再次核对本地 `kernel_image/app_image` 的哈希与 manifest 一致。然后按宿主机的安全移除流程移除 SD 卡。哈希检查确认的是本地镜像；脚本不会自动回读整张 SD 卡验证烧写内容。

### 6.5 插卡上板，连接串口，准备采样

1. 保持开发板断电，将已烧写的 SD 卡插回开发板。
2. 接好开发板串口线，按课程环境配置 SD 启动方式。
3. 在宿主机关闭 minicom 及其他串口读取程序。
4. 确认实际串口路径，并保证当前用户具有读写权限：

```bash
ls -l /dev/ttyUSB*
ls -l /dev/serial/by-id/
```

下面使用 `/dev/ttyUSB1` 举例，应替换为实际设备，也可使用稳定的 `/dev/serial/by-id/...`。采样器配置为 115200、8N1、无流控。

首次使用需要安装解析依赖；已安装且目录还在时不必重复：

```bash
python3 -m pip install --target /tmp/p3-lock-test-libs pyte
```

### 6.6 回到项目根目录，启动对应模式的采样脚本

**构建和烧写在历史 source 目录；采样脚本在当前项目根目录。**

single 第 1 轮：

```bash
cd /home/stu/OSLab-RISC-V/Project/Project1
PYTHONPATH=/tmp/p3-lock-test-libs \
python3 tools/task5_compare.py board \
  --manifest /tmp/p3-three-lock-build-01/manifest.json \
  --output perf-logs/three-lock-board-01 \
  --mode single --round 1 \
  --port /dev/ttyUSB1 \
  --deployment-note '已执行 single/source 的 make image 和 make floppy，核对构建01镜像'
```

若本轮烧写的是 double，则使用：

```bash
cd /home/stu/OSLab-RISC-V/Project/Project1
PYTHONPATH=/tmp/p3-lock-test-libs \
python3 tools/task5_compare.py board \
  --manifest /tmp/p3-three-lock-build-01/manifest.json \
  --output perf-logs/three-lock-board-01 \
  --mode double --round 1 \
  --port /dev/ttyUSB1 \
  --deployment-note '已执行 double/source 的 make image 和 make floppy，核对构建01镜像'
```

若本轮烧写的是 triple，则使用：

```bash
cd /home/stu/OSLab-RISC-V/Project/Project1
PYTHONPATH=/tmp/p3-lock-test-libs \
python3 tools/task5_compare.py board \
  --manifest /tmp/p3-three-lock-build-01/manifest.json \
  --output perf-logs/three-lock-board-01 \
  --mode triple --round 1 \
  --port /dev/ttyUSB1 \
  --deployment-note '已执行 triple/source 的 make image 和 make floppy，核对构建01镜像'
```

`--mode` 必须与刚烧写的目录对应，不能只改标签而不换镜像。双锁和三锁都使用 `LOCK_MODE=split`，区别在源码提交，不能仅凭启动输出中的 `split` 区分。

### 6.7 看到采样器提示后，再上电或复位开发板

看到：

```text
Serial ready. Reset board now; waiting for fresh U-Boot prompt.
```

再给开发板上电；若为识别串口已经上电，则此时按复位键，产生新的启动输出。脚本打开串口时会清除之前遗留的输入，所以不要先启动 OS，再指望脚本接着测。

脚本自动完成以下板端命令：

```text
等待 U-Boot 的 => 提示符
    → loadbootm
等待 OS shell
    → exec condition &
完成无飞机采样
    → exec fly &
完成有飞机采样
    → 关闭采集并生成报告
```

**你不需要手动输入 `loadbootm`、`exec condition &` 或 `exec fly &`。** 也不要同时打开 minicom。板端不用输入 QEMU 的 `virtio read` 命令。

本流程要求 U-Boot 停留在可交互提示符。如果板子自动启动且不留下提示符，需先按已有实验方法调整启动方式；采样脚本不修改 U-Boot 环境。

宿主机显示采样进度，完整终端画面保存在实验目录。每阶段默认八个有效窗口，连同排除窗口通常约九十秒；一轮约三分钟。若超时，不要手动补启动第二组 condition，先保留失败日志排查。

### 6.8 看报告，再换下一种模式

成功后可查看汇总，或手动重新生成：

```bash
cd /home/stu/OSLab-RISC-V/Project/Project1
python3 tools/task5_compare.py report \
  --output perf-logs/three-lock-board-01
```

报告位置：

```text
perf-logs/three-lock-board-01/report.md
perf-logs/three-lock-board-01/results.csv
perf-logs/three-lock-board-01/board/round-01/<模式>/result.json
```

采样结束只关闭宿主机串口，**板上的程序仍在运行**。切换模式需要：

```text
停止板端运行、断电取卡
    → SD 卡接回宿主机
    → 进入下一模式 source 目录
    → make image
    → 确认 SD 卡设备，make floppy
    → sync、安全移除
    → 插卡上板
    → 启动匹配 --mode 的采样命令
    → 按提示上电/复位
```

同一模式、同一镜像连续重测，不必重复烧写，但每轮必须重新启动 OS。使用 `--round 2`、`--round 3`；已有模式/轮次目录不允许覆盖。建议三轮顺序分别为 single/double/triple、double/triple/single、triple/single/double。

部署记录是人工确认，工具只校验宿主机镜像与 manifest，不会从开发板自动读取正在运行的镜像哈希。本流程没有修改内核来增加身份标识。

## 7. 结果目录与报告

```text
<实验目录>/
  qemu/ 或 board/
    round-01/
      single/
        result.json       模式、提交、镜像哈希、状态、统计、错误
        serial.log        原始串口（含 ANSI）
        events.json       宿主机命令和阶段事件
        samples.csv       每个被接受的窗口，包括异常长窗口
        boot.txt          启动后画面
        no_fly.txt        无飞机阶段结束画面
        with_fly.txt      有飞机阶段结束画面
        final.txt         正常结束或异常时的最终画面
        qemu.log          仅 QEMU
      double/...
      triple/...
  report.md
  results.json
  results.csv
```

成功结束自动生成汇总。失败会停止本次批量运行，不自动重试；可以对已有结果手动生成报告：

```bash
python3 tools/task5_compare.py report \
  --output perf-logs/three-lock-qemu-01
```

每个模式每轮显示无飞机速度、有飞机速度、下降比例及运行状态。CSV 还包含 retained。分环境、分模式计算干净成功轮次的中位数和范围；`ok_with_warnings` 显示但不加入聚合，需要人工查看长窗口原因。同组构建 manifest、QEMU/U-Boot 哈希或采样参数不一致时拒绝聚合。不要把不同 QEMU 二进制、不同机器或不同参数的实验混入同一个输出目录。

计算方式：

```text
阶段吞吐量 = 窗口消费总数 / 窗口实际总秒数
retained = with_fly / no_fly
decrease = 1 - retained
```

double/triple 的 `performance_threshold_met` 表示该轮是否满足下降不超过 50%；single 不设置性能门槛。`status=ok` 只表示采样成功，不等于性能达标或并发完全正确。

QEMU 和开发板分别比较。下降比例之外必须同时观察绝对吞吐量，低基线上的低下降率不能单独证明方案更好。

## 8. 失败、重跑和边界

- 已存在的模式/轮次目录拒绝覆盖。QEMU 重跑使用新的实验目录；板端可换新轮次或新实验目录。
- 超时、PERF 序号跳变、异常输出、启动失败均返回非零；保留串口和失败的 result.json。Ctrl+C 同样保留已经采集的数据，并停止 QEMU 或关闭串口，不终止板上任务。
- 原始日志可能较大，实验前检查磁盘余量。不要去除 ANSI 序列或使用普通文本过滤后的日志替代 serial.log。
- 不自动烧写、复位硬件、安装依赖、调整 CPU affinity、关闭诊断开关或修改计时器。
- 生产消费统计不能证明无丢失唤醒、无死锁、无内存回收问题。正式结果应配合独立功能回归。
- 首尾 PERF 序号是终端重绘完整性提示，不是 CRC；遇到可疑数据应回看原始日志。极长运行造成计数字段超宽时解析会失败，本流程用于有限时长实验。
- 本工具新增文件，不覆盖已有未跟踪的 `task5_compare_qemu.py`，也不改变旧 `task5.sh` 的双模式含义。
