# Project 1 Bootloader：Code Review 答案

> 当前源码已写入任务一的打印，以及任务二的内核加载、BSS 清零、栈设置和字符回显逻辑；本文不代表运行验证。应用加载和任务信息表仍待实现，下文相关内容说明目标设计。

## 1. P1 的代码框架，以及相关文件和目录

P1 分为镜像制作和目标机运行两个阶段。开发机先将 bootblock、内核和应用编译、链接成各自的 ELF 文件，再由 createimage 生成 image。启动时，固件加载 bootblock，bootblock 加载内核，内核再按用户选择加载应用。

| 文件或目录 | 职责 |
|---|---|
| [Makefile](/home/stu/OSLab-RISC-V/Project/Project1/Makefile) | 编译、链接、生成镜像和启动 QEMU；指定程序链接地址 |
| [riscv.lds](/home/stu/OSLab-RISC-V/Project/Project1/riscv.lds) | 安排代码和数据布局，定义程序入口、BSS 起止符号 |
| [bootblock.S](/home/stu/OSLab-RISC-V/Project/Project1/arch/riscv/boot/bootblock.S) | 打印提示，通过 BIOS 加载内核，然后跳转到内核入口 |
| [head.S](/home/stu/OSLab-RISC-V/Project/Project1/arch/riscv/kernel/head.S) | 清零内核 BSS，设置内核栈，调用内核 main |
| [init/main.c](/home/stu/OSLab-RISC-V/Project/Project1/init/main.c) | 初始化跳转表、输出启动信息、处理输入；后续组织应用选择与执行 |
| [common.c](/home/stu/OSLab-RISC-V/Project/Project1/arch/riscv/bios/common.c) | 包装对 BIOS 固定入口的调用 |
| [include/os/kernel.h](/home/stu/OSLab-RISC-V/Project/Project1/include/os/kernel.h) | 提供经过内核跳转表的 bios_* 接口 |
| [loader.c](/home/stu/OSLab-RISC-V/Project/Project1/kernel/loader/loader.c) | 加载选中的应用，返回入口地址 |
| [crt0.S](/home/stu/OSLab-RISC-V/Project/Project1/arch/riscv/crt0/crt0.S) | 准备应用运行环境，调用应用 main，结束后返回内核 |
| [task.h](/home/stu/OSLab-RISC-V/Project/Project1/include/os/task.h) | 应用地址常量及任务信息结构 |
| [tiny_libc/include/kernel.h](/home/stu/OSLab-RISC-V/Project/Project1/tiny_libc/include/kernel.h) | 应用通过跳转表调用字符输入输出服务 |
| [test/test_project1](/home/stu/OSLab-RISC-V/Project/Project1/test/test_project1) | 2048、auipc、bss、data 等测试应用 |
| [tools/createimage.c](/home/stu/OSLab-RISC-V/Project/Project1/tools/createimage.c) | 读取 ELF 的可加载内容，组织镜像布局并写入定位信息 |

```text
制作：源码 → 编译、链接 → 各程序的 ELF → createimage → image
运行：固件 → bootblock → head.S → 内核 main
      → loader 加载应用 → crt0.S → 应用 main → 返回内核
```

任务一、二使用根目录提供的现成 createimage；任务三起补全 tools/createimage.c，使用构建出的工具。

## 2. bootblock 和内核分别如何调用 BIOS

### bootblock

bootblock 直接按约定设置寄存器，调用 BIOS 固定入口 `0x50150000`。`a7` 保存功能编号，`a0`、`a1`、`a2` 等依次保存参数。

| 操作 | a0 | a1 | a2 | a7 |
|---|---|---|---|---|
| 打印字符串 | 字符串地址 | — | — | BIOS_PUTSTR，即 9 |
| 读取磁盘 | 目标内存地址 | 扇区数量 | 起始扇区编号 | BIOS_SDREAD，即 11 |

当前 bootblock 从内存 `0x502001fc` 读取两字节的内核扇区数，从镜像相对扇区 1 开始读取内核到 `0x50201000`，然后跳到该地址。固件此前已经把首个扇区加载到 `0x50200000`，因此内核大小字段随 bootblock 一起进入了内存。

### 内核

内核先调用 `init_jmptab()`，把服务函数地址填入从 `0x51ffff00` 开始的跳转表。例如打印路径为：

```text
bios_putstr(str)
    → call_jmptab 查询 CONSOLE_PUTSTR 表项
    → 取得并调用 port_write(str)
    → call_bios 将参数和功能编号传给 BIOS
    → BIOS 固定入口 0x50150000
```

`0x50150000` 是可调用的 BIOS 入口；`0x51ffff00` 是保存函数地址的表，调用前要先读取对应表项。应用的字符输入输出接口也使用这张表。

**App Info 与跳转表不同：**App Info 记录应用在镜像中的位置、大小等信息，用于加载；跳转表记录内存中的服务函数地址，用于调用服务。

## 3. 内核如何加载并启动一个应用

1. 内核接收用户选择：任务三输入 task id，任务四输入应用名称，并检查输入是否合法。
2. loader 确定应用在镜像中的位置、内容大小、目标内存地址和入口。任务三按固定布局计算；任务四按名称查应用信息表。
3. 通过 BIOS 读取应用，将有效内容放到与链接安排一致的内存位置，返回入口地址。
4. 内核调用应用入口，先执行 crt0.S，准备应用栈并清零应用 BSS，再调用应用 main。
5. 应用 main 返回 crt0.S，后者恢复返回内核所需的地址和状态；若切换了栈，也要恢复内核栈，然后返回内核。

当前 Makefile 从 `0x52000000` 开始安排应用链接地址，按 `0x10000` 递增。这个内存地址间隔不等于应用在磁盘中的占用大小。

当前 loader.c、crt0.S 和应用信息初始化仍未实现；main.c 目前执行字符回显循环，任务三需要调整该循环以接入应用选择和执行。

## 4. image 文件的组成和内部布局

image 存放程序的可加载内容及必要的定位信息。源码版 createimage 解析 ELF 程序头，提取 PT_LOAD 段的文件内容；BSS 所需的零值由内核或应用启动代码在内存中建立。

### 任务三：固定大小

```text
[bootblock：1 扇区][内核：K 扇区][应用 0：K 扇区][应用 1：K 扇区]……
```

每个扇区为 512 字节，内核和各应用不足固定大小的部分补零。应用从 0 编号，则其相对镜像起点的起始扇区为 `1 + K × (i + 1)`。这种布局定位简单，但会浪费填充空间。

前期约定首个扇区偏移 `0x1fc` 保存两字节的内核扇区数；任务三还需记录应用数量。大小字段的宽度、单位、位置必须在制镜像工具和读取代码之间保持一致。

### 任务四：紧密排列

一种可选布局是：

```text
[bootblock：512 字节][内核实际内容][应用 0 实际内容][应用 1 实际内容]……[App Info]
```

App Info 的具体格式和位置由实现者设计，上图选择放在末尾。每条记录包含名称、镜像字节偏移、内容大小及加载所需地址信息；加载地址、入口也可由一致的规则推导。表的位置和长度等定位信息保存在约定位置，经启动流程提供给内核，再读取到 tasks[] 中。

紧密排列后，应用可能从扇区中间开始。设应用字节偏移为 O、大小为 L：

```text
起始扇区   = O / 512，向下取整
扇区内偏移 = O % 512
读取扇区数 = ceil((扇区内偏移 + L) / 512)
```

可先将完整扇区读入临时缓冲区，再跳过扇区内偏移，只复制 L 字节到应用目标地址。

**磁盘位置与内存位置分开：**镜像中的位置决定从哪里读，链接和加载地址决定放到哪里、从哪里执行。改变镜像排列，并不意味着应用的内存地址必须改变。

## 5. 各任务内容概览

| 任务 | 主要内容 | 完成目标 |
|---|---|---|
| 任务一：引导程序打印 | 在 bootblock.S 中按寄存器约定调用 BIOS，输出包含自己名字的提示语 | 验证 bootblock 能启动并调用 BIOS |
| 任务二：加载并启动内核 | bootblock 读取内核并跳到入口；head.S 设置栈、清零 BSS、进入 main；内核输出启动信息并接收、回显字符 | 内核能运行 C 代码，通过 BSS 检查并完成字符交互 |
| 任务三：按编号运行应用 | 完善 createimage，让内核和各应用占相同的固定扇区数；内核接收并检查 task id，loader 加载应用，crt0.S 初始化应用环境并安排返回 | 能按编号选择应用，运行结束后返回内核，继续选择 |
| 任务四：紧密布局与按名称运行 | 取消内核和应用的固定大小填充，设计并写入 App Info；内核按名称查找，处理非扇区对齐读取；按要求启用 -O2（当前 Makefile 已包含） | 减少镜像填充空间，并支持按应用名称加载运行 |
| 任务五：双镜像与动态加载 | 将内核部分和应用部分分为两个镜像，修改制镜像、写盘及定位逻辑；启动时只加载内核，选中应用时再读取该应用 | 从独立的应用镜像所在磁盘区域按需加载应用 |

选档范围：**S-core 完成任务一至三；A-core 完成任务一至四；C-core 完成任务一至五。**
