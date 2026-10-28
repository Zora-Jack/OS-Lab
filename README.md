# UCAS OS：RISC-V 交互式操作系统与进程管理

本仓库基于 UCAS 操作系统实验框架，当前已推进到 **Project 3：Interactive OS and Process Management**。目录仍沿用 `Project1` 名称，但 Makefile 默认 `PROJECT_IDX=3`，编译交互式 Shell 和 `test/test_project3/` 下的用户程序；Project 1、Project 2 的测试源码仍保留。

## 当前功能与代码入口

| 功能 | 当前内容 | 主要入口 |
| --- | --- | --- |
| 启动与镜像 | RISC-V 启动、内核初始化、应用装载；拆分内核与应用镜像 | `arch/riscv/boot/`、`init/main.c`、`kernel/loader/`、`tools/createimage.c` |
| 交互式 Shell | `ps`、`clear`、`exec`、`kill`、`taskset`，前台等待与后台执行 | `test/shell.c` |
| 进程与调度 | 创建、退出、等待、终止、睡眠、时钟抢占、PCB 与栈回收 | `kernel/sched/`、`kernel/mm/` |
| 双核运行 | 每核 idle、共享就绪队列、CPU 亲和性、跨核退出请求 | `kernel/smp/`、`arch/riscv/kernel/`、`include/os/sched.h` |
| 同步与通信 | mutex、barrier、condition、semaphore、mailbox | `kernel/locking/lock.c` |
| 系统调用与显示 | 用户态调用封装、异常处理、屏幕缓冲与刷新 | `tiny_libc/`、`kernel/irq/`、`kernel/syscall/`、`drivers/screen.c` |

当前实现对其他核正在运行的目标设置 `kill_pending`，由目标的内核处理路径处理退出；`kill` 返回成功并不表示目标已经完成回收。原 README 中的进程、同步和双核设计讨论已保留到 [Project 3 设计问答](docs/project3-design-notes.md)。

## 环境准备

需要 Linux、GNU Make、宿主 GCC、Python 3，以及 `riscv64-unknown-linux-gnu-` 交叉工具链。运行使用课程提供的 QEMU 与 U-Boot，默认路径为：

```text
~/OSLab-RISC-V/qemu/riscv64-softmmu/qemu-system-riscv64
~/OSLab-RISC-V/u-boot/u-boot
```

Makefile 使用课程 QEMU 的 `-d oslab` 和 U-Boot 的 `loadbootm`；普通上游版本未必支持。可在 make 命令行覆盖 `CROSS_PREFIX`、`QEMU`、`UBOOT`、`DIR_BUILD` 等变量。自动化终端采样额外需要 Python 包 `pyte`。

## 构建与 QEMU 启动

在项目根目录执行：

```bash
make -j1 clean
make -j1 image
make run-smp
```

进入 U-Boot 后依次输入：

```text
virtio read 50200000 0 2
loadbootm
```

内核初始化后进入 Shell。退出 QEMU：先按 `Ctrl+A`，再按 `X`。

**用户程序的链接地址按构建顺序分配，因此完整镜像应顺序构建。** 修改应用程序后建议清理再构建，或使用全新的 `DIR_BUILD`，避免部分增量构建产生地址冲突。默认构建目录为 `build/`，独立构建示例：

```bash
make -j1 image DIR_BUILD=build-validation
make run-smp DIR_BUILD=build-validation
```

| 命令 | 用途 |
| --- | --- |
| `make image` | 默认 `MODE=qemu`，生成拆分镜像并打包 QEMU 镜像 |
| `make image MODE=board` | 仅生成开发板使用的拆分镜像 |
| `make elf` | 编译 bootblock、内核、用户程序及用户库 |
| `make` | 执行 `elf image asm`，另在项目根目录生成反汇编 `.txt` |
| `make run` / `make run-smp` | 启动单核 / 双核 QEMU |
| `make debug-smp` | 启动双核 QEMU，等待 GDB 连接 |
| `make gdb` | 加载内核符号并连接 `localhost:1234` |
| `make clean` | 删除当前 `DIR_BUILD` 指定的目录 |

默认 QEMU monitor 使用端口 `45454`；调试端口为 `1234`。不要同时启动使用相同端口的实例。

## 镜像与开发板部署

构建目录中的主要产物：

| 文件 | 用途 |
| --- | --- |
| `bootblock`、`main`、各用户程序 | ELF 文件，供镜像生成及调试使用 |
| `kernel_image` | 启动块与内核等启动数据 |
| `app_image` | 应用镜像 |
| `image` | 将上述拆分镜像打包后的 QEMU 磁盘镜像 |
| `.lock-mode` | 记录锁模式，模式切换时触发内核重编译 |

开发板使用同一对 `kernel_image` / `app_image`。`make floppy` 会重新生成板端镜像，把两份文件写入同一个 OS 分区，应用偏移从内核镜像元数据读取。

以下为命令模板，替换为实际实验 SD 卡及 OS 分区后执行；该目标会实际写盘：

```text
make -j1 floppy MODE=board DISK=<实际SD卡设备> OS_PARTITION=<实际OS分区>
make minicom TTYUSB1=<实际串口设备>
```

不要直接依赖 Makefile 中 `/dev/sdb`、`/dev/sdb3` 的默认值。详细部署、串口采样与固定版本对照步骤见 [三种锁方案对照文档](tools/task5_compare.md)。

## Shell 使用

| 命令 | 行为 |
| --- | --- |
| `ps` | 显示进程信息 |
| `clear` | 清屏并恢复命令区 |
| `exec <name> [args...]` | 创建进程并等待其退出 |
| `exec <name> [args...] &` | 后台创建进程，立即返回提示符 |
| `kill <pid>` | 请求终止指定进程 |
| `taskset <mask> <name> [args...]` | 按 CPU 亲和性创建进程，立即返回提示符 |
| `taskset -p <mask> <pid>` | 修改已有进程的 CPU 亲和性 |

亲和性掩码使用十进制：`1` 表示核 0，`2` 表示核 1，`3` 表示允许两个核。Shell 按空格分词，后台标记 `&` 必须独立成词；`taskset` 创建形式无需添加 `&`。

例如：

```text
ps
exec multicore
exec test_barrier
exec condition &
exec fly &
```

当前 `condition` 启动一个 producer 和一个 consumer，用于持续吞吐量测量。`fly` 可用于观察屏幕输出负载对吞吐量的影响。测试会复用显示行，建议不同测试组使用新的 QEMU 实例。

## 当前锁模式

默认 `LOCK_MODE=split`。两种模式都使用 `sched_lock` 保护调度和同步，区别是屏幕保护方式：

| 参数 | 当前含义 |
| --- | --- |
| `LOCK_MODE=split` | 使用 `sched_lock`、`kernel_lock` 和独立 `screen_lock` |
| `LOCK_MODE=biglock` | 保留 `sched_lock`，屏幕操作使用 `kernel_lock` |

因此，当前版本的 `biglock` 不能作为历史“单锁版本”的替代。比较历史单锁、双锁、三锁实现时，请使用 [tools/task5_compare.md](tools/task5_compare.md) 中固定 Git 版本的构建流程。

对当前源码分别构建两种模式：

```bash
bash tools/task5.sh build both
bash tools/task5.sh run split
```

脚本使用 `build-task5-biglock/` 和 `build-task5-split/`，保存构建记录并检查两份应用镜像一致。旧 [Task 5 操作说明](tools/task5.md) 中的单锁／双锁称呼对应早期阶段，当前语义以本节和 Makefile 为准。

## 测试与性能工具

双核自动化脚本使用独立 QEMU、串口输入和 ANSI 终端解析。以下示例使用新的构建目录，选择仍适合当前测试程序的测试组：

```bash
python3 -m venv /tmp/p3-test-venv
/tmp/p3-test-venv/bin/pip install pyte
make -j1 image DIR_BUILD=/tmp/p3-smp-build
/tmp/p3-test-venv/bin/python tools/test_smp.py \
  --image /tmp/p3-smp-build/image \
  --cases multicore barrier mailbox
```

`/tmp/p3-smp-build` 应为空或尚不存在。脚本不自动构建；可用 `--qemu`、`--uboot` 覆盖运行工具路径。

**当前不要直接运行脚本默认的全部测试组：** `test_smp.py` 的 `condition` 判定仍要求旧版“三个消费者共消费 30 件商品”，与当前一个消费者的持续 PERF 测试不匹配。上述命令显式排除了该组。脚本还不覆盖 taskset、跨核 kill 或所有并发时序；详细判定与输出文件见 [双核回归说明](tools/test_smp.md)。

| 文档 / 工具 | 用途 |
| --- | --- |
| [三种锁方案对照](tools/task5_compare.md) / `tools/task5_compare.py` | 固定版本构建、QEMU / 开发板采样与报告 |
| [吞吐量日志](tools/perf_log.md) / `tools/perf_log.py` | 解析 PERF 窗口、比较有无 fly 的吞吐量 |
| [开发板采样说明](tools/task5_board.md) / `tools/board_capture.py` | 原始串口采集及板端实验流程 |
| [设计问答](docs/project3-design-notes.md) / `docs/review/` | 进程管理、同步机制和上下文切换学习资料 |

性能结果依赖代码版本、核数、时间片、打印频率和宿主负载；吞吐量采样不能代替并发正确性验证。

## 构建产物管理

根目录下的 `build/`、`build-*/` 和性能输出目录 `perf-logs/`、`perf-results/` 由 `.gitignore` 忽略，不纳入源码版本管理。已有构建文件可留在本地使用；需要重建时执行对应目录的 `make clean`。自定义其他构建目录名时，建议放到 `/tmp` 或补充忽略规则。
