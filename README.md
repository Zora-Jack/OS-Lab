# Project 1 启动与应用加载

本分支实现从 U-Boot 引导教学 OS、加载内核和按名称运行应用。内核通过 BIOS 读取串口输入，应用返回后可以继续输入下一个名称。

## 在 QEMU 中运行

准备宿主机 GCC、Make、Python 3 和 `riscv64-unknown-linux-gnu-` 交叉工具链。[Makefile](Makefile) 默认从 `~/OSLab-RISC-V` 下的 `qemu` 和 `u-boot` 目录读取课程版模拟器和固件。其他安装位置可在 make 命令后加 `DIR_OSLAB=/实际路径`。

在项目根目录执行以下命令。分支中已有构建产物，使用单独的目录可避免复用旧镜像或改动已跟踪的文件。

```sh
make -B run DIR_BUILD=./build-p1
```

在 U-Boot 的 `=>` 提示符输入 `loadboot`。本分支默认启动单核 QEMU，`loadbootm` 会等待第二个核。看到 `Hello OS!` 和 `bss check: t` 后，直接输入应用名并回车，无需输入 `exec`，也无需等待 Shell 提示符。

| 输入 | 观察结果 |
|---|---|
| `bss` | 输出 `passed bss check!`，检查未初始化数据是否为零 |
| `data` | 输出 `checking data ---  [OK]!`，检查已初始化数据 |
| `auipc` | 打印当前指令地址，本次构建为 `0x52010038`，重新链接后可能变化 |
| `2048` | 按回车开始，用 WASD 或 HJKL 移动，按 `n` 重新开始，按 `q` 返回内核 |
| `missing` | 提示找不到或无法加载应用，随后可继续输入其他名称 |

输入支持退格，名称最长 31 字节。退出 QEMU 可按 `Ctrl+A`，松开后再按 `X`。

## 镜像生成与启动流程

1. [createimage.c](tools/createimage.c) 提取 ELF 的 `PT_LOAD` 段。引导块、内核和应用信息表写入 `kernel_image`，应用内容紧凑排列在 `app_image` 中。每条[应用记录](include/os/task.h)保存名称、相对应用镜像的字节偏移、文件大小和入口地址。
2. [packimage.py](tools/packimage.py) 从首扇区偏移 `0x1f2` 读取应用起始扇区，核对内核镜像长度，按 512 字节对齐后拼成 QEMU 使用的 `image`。
3. [bootblock.S](arch/riscv/boot/bootblock.S) 从 `0x50200000` 开始执行，将内核读到 `0x50201000`，把应用信息表读到暂存区。[head.S](arch/riscv/kernel/head.S) 清零内核 BSS、设置栈并进入 [main.c](init/main.c)。
4. [loader.c](kernel/loader/loader.c) 按名称查表。应用可能从扇区中间开始，因此先读出覆盖它的完整扇区，再跳过扇区内偏移，复制恰好 `app_size` 字节到入口地址。[crt0.S](arch/riscv/crt0/crt0.S) 初始化应用 BSS、调用应用的 `main` 并返回内核。

## 构建与调试

| 命令 | 用途 |
|---|---|
| `make -B image DIR_BUILD=./build-p1` | 仅生成 QEMU 镜像和两份分离镜像 |
| `make -B board-image DIR_BUILD=./build-p1` | 仅生成实板用的 `kernel_image` 和 `app_image`，不写卡 |
| `make -B debug DIR_BUILD=./build-p1` | 启动 QEMU 并等待 GDB 连接 |
| `readelf -lW build-p1/auipc` | 查看入口地址和可加载段，和运行时打印的 PC 对照 |

新增应用时，将 C 文件放入 [test/test_project1](test/test_project1)，用文件名去掉 `.c` 后的部分启动。当前任务表最多容纳 16 个应用。链接地址从 `0x52000000` 起，每个应用间隔 64 KiB。Makefile 在执行链接规则时递增地址，增删或修改应用后建议使用 `-B` 全量重建，避免增量链接时复用地址。

实板写卡前先核对 `DISK` 和 `OS_PARTITION`。目标 `make floppy` 会使用 `dd` 写入指定分区，覆盖对应位置的原有数据。
