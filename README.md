# RISC-V 操作系统实验

本仓库记录了在 RISC-V 教学框架上逐步实现操作系统的过程。从启动内核、按名称加载第一个应用开始，六个实验依次加入进程调度、多核同步、虚拟内存、网络驱动和文件系统。

`main` 以 Project 6 为基础，保留前五个阶段积累的实现。想运行某一阶段的测试，可以从下表进入对应分支，按该分支的 README 构建。

| 实验分支 | 主要内容 |
| --- | --- |
| [Project 1](https://github.com/Zora-Jack/OS-Lab/tree/Project1) | 制作启动镜像、加载内核、按名称运行应用 |
| [Project 2](https://github.com/Zora-Jack/OS-Lab/tree/Project2) | 进程调度、上下文切换与系统调用 |
| [Project 3](https://github.com/Zora-Jack/OS-Lab/tree/Project3) | 交互式 Shell、进程管理、多核同步与进程间通信 |
| [Project 4](https://github.com/Zora-Jack/OS-Lab/tree/Project4) | 独立页表、按需分页、页面换入换出与共享内存 |
| [Project 5](https://github.com/Zora-Jack/OS-Lab/tree/Project5) | E1000 网卡驱动、数据包收发与中断唤醒 |
| [Project 6](https://github.com/Zora-Jack/OS-Lab/tree/Project6) | 多级目录、硬链接、稀疏文件、页缓存与写回策略 |

在课程环境中运行当前版本，执行 `make run-smp`，在 U-Boot 提示符输入 `loadbootm`。进入 Shell 后可用 `ls` 查看目录，用 `statfs` 查看文件系统用量。已有测试磁盘请用 `make run-smp-persist` 启动，避免重新打包覆盖数据。

---

## Project 6 文件系统

`Project6` 基于 `Project5`（`1f733c5`）创建。当前实现基础文件系统、A-core、读写缓存、定时刷盘和统一接口中的动态策略切换。

[Project 6 实板测试手册](docs/board/project6.md) · [Project 6 设计评审文档](docs/review/project6-design-review.md)

## C-core 新增功能

Shell 支持 `echo Hello > note` 覆盖写入和 `echo World >> note` 追加写入。用 `cat note` 查看结果，在双核环境执行 `exec test_echo` 运行专项测试。

[AI 辅助开发记录（模型版本、原始提示词、代码与验证结果）](docs/project6-echo-ai.md) · [echo 测试手册](test/test_project6/test_echo.md)

## 构建与启动

- 执行 `make image` 生成包含 Shell 和 `test/test_project6/` 下全部测试程序的 `1 GiB` 稀疏 QEMU 镜像（前 `512 MiB` 保留给内核、用户程序与 swap，后 `512 MiB` 预留给文件系统）。[构建配置](Makefile) · [镜像打包](tools/packimage.py) · [测试程序](test/test_project6)
- 执行 `make run-smp` 重新打包镜像并启动双核 QEMU；测试重启持久化时，执行 `make run-smp-persist` 直接复用现有 `build/image`，避免重新打包覆盖磁盘数据。
- 到 U-Boot 的 `=>` 提示符输入 `loadbootm`，等待 Shell 提示符出现后即可输入命令。
- 主核初始化阶段在调用 `e1000_init()` 前检测 `E1000_ICR == 0xffffffffu` 以跳过无网卡环境的初始化，兼顾无网卡 QEMU 调试与实板网卡启动。[主核初始化](init/main.c)

## P6 统一接口

- 对外声明见 [unistd.h](tiny_libc/include/unistd.h)。路径使用 `const char *`，读写缓冲区分别使用 `void *` 和 `const void *`。`sys_close(fd)` 无返回值，`sys_ls(NULL, 1)` 显示当前目录详情。
- 工作目录由同进程线程共享，子进程继承后可独立切换。执行 `exec test_api` 检查目录隔离、占用目录保护、无参数路径列表和二进制读写。
- `mkfs` 会复用已有的有效文件系统。启动时自动为新盘或缺少配置的旧盘创建 `/proc/sys/vm`。新盘默认使用写回策略，周期为 30 秒。
- 从偏移 0 写入完整的两行配置，例如 `page_cache_policy = write through` 和 `write_back_freq = 10`，每行以换行结束。检查写入字节数后调用 `sys_vm_apply()`。解析失败或从写回切换写穿时刷盘失败会返回 -1，保留原策略和周期。写回期间从首个脏页开始计时，由主核空闲线程执行到期刷盘。
- `statfs -c` 显示当前策略、周期及缓存状态，`statfs -r` 只重置计数，`statfs -s` 手动刷盘。普通重启前需要保存数据时先刷盘。T7 必须遵循[互测手册](test/test_project6/test_ccore_README.md)的冷启动验证流程，在切换后到中断前不能手动同步。

## P6 互测与问题修复

在教学 OS 的 Shell 中执行 `exec p6_mutual_test`。程序使用专用目录 `/mt_p6`，开始和结束时都会清理其中的已知测试文件。七项检查覆盖非对齐读写、反复分配与回收、错误处理、多级路径、硬链接、128 MiB 稀疏文件，以及当前缓存策略下的数据和目录项一致性。成功时显示 `[Summary] 7/7 PASS, cleanup PASS`，无需重启。

### 写入 VM 配置后策略未生效

原版 [p6_mutual_test](test/test_project6/p6_mutual_test.c) 的第 7 项写入 `/proc/sys/vm` 后只回读字符串，没有调用 `sys_vm_apply()`。文件里出现 `write through` 时，内核仍可能按 `write back` 运行。此时断电后丢失标记文件，无法据此判断写穿是否可靠。

现在第 7 项沿用当前策略，重复五轮跨块覆盖、建立硬链接、删除原名、通过别名校验内容和目录创建删除。已移除 VM 配置改写、断电标记及旧的 `verify`、`clean` 子命令。需要验证 WB 切换到 WT 时的脏页写回，请按 [test_ccore T7 流程](test/test_project6/test_ccore_README.md) 操作。该流程显式应用配置并在冷启动后检查持久化结果。

### 多个 LOAD 段导致应用内存映射不足

P3 引入 `mem_size` 时，[createimage.c](tools/createimage.c) 在遍历每个 `PT_LOAD` 时直接赋值 `p_memsz`，只保留了最后一段的长度。复建当时的提交 `1e7930a` 后，15 个用户程序均为单段，旧算法恰好算对。P4 起，[加载器](kernel/loader/loader.c) 按 `mem_size` 逐页建立映射，少算的空间会导致部分 BSS 缺少初始映射。

原版互测程序的第二段从 `0x16000` 开始，恰好落在 4 KiB 页边界。程序入口为 `0x10000`，第二段长 `0x6050`，所以实际跨度为 `0x16000 - 0x10000 + 0x6050 = 0xc050`。旧值 `0x6050` 只覆盖 7 页，完整映射需要 13 页。

打包时现在跳过空段，检查各段起点和结束位置是否在任务槽内，取所有有效段的 `(p_vaddr - e_entry) + p_memsz` 最大值作为 `mem_size`。镜像仍顺序存放各段的文件内容，段间存在虚拟地址空洞的布局尚需单独处理。

**验证结果**　双核 QEMU 中连续运行两次互测，均通过 7 项并清理成功。第一轮前后，`cat /proc/sys/vm` 和 `statfs -c` 均显示写回策略、周期 30 秒。删去策略测试后重新链接的程序只有一个 LOAD 段，因此另外用原版双段 ELF 验证打包结果，任务表中 `app_size = 0x604c`、`mem_size = 0xc050`。已有磁盘镜像不会随源码自动更新，重新打包前请备份需要保留的文件系统数据。

## A-core 回归测试

在没有其他进程修改文件系统的空目录中执行 `exec test_acore`，也可用 `exec test_acore 5` 这样的命令单独运行第 1–6 项。测试只使用相对路径，正常结束后会清理测试文件。

- T1、T3 检查跨块覆盖、相邻字节、零长度读写、权限、无效 fd 和偏移边界。读写各有独立偏移，`SEEK_CUR` 以最近一次成功读写或定位结束的位置为准。定位成功会同步两个偏移，失败时保持原位。可返回的最大偏移为 `INT32_MAX`。
- T4 检查多级目录、`.`、`..` 及非空目录删除保护。
- T2、T5、T6 分别检查反复创建删除、硬链接和 128 MiB 稀疏文件。每项通过现有 `statfs` 调用的计数模式取得操作前、分配后和删除后的块数与 inode 数，回收后必须恢复到各自的初始值。T5 还会通过一个硬链接写入并从另一个读回，`ls -l` 应显示同一 inode 的链接数从 3 降到 2 再降到 1。
- 将 [test_acore.c](test/test_project6/test_acore.c) 移植到只有打印式 `sys_statfs()` 的环境时，不需要额外的系统调用。分别运行第 2、5、6 项，人工比较 `Before` 和 `After` 两组统计。

inode 的时间字段使用内核 tick，创建时初始化，文件成功写入和目录项增删会更新对应的 `mtime`。不同启动周期的 tick 不可直接比较。

## 文件删除与进程退出

同一进程的线程共享 fd。删除最后一个硬链接后，原文件名立即失效，已打开的 fd 仍可读写。最后一个 fd 关闭时，内核回收 inode、数据块和间接索引块。进程正常退出或被 `kill` 时会自动关闭自己的 fd。断电重启后的孤立 inode 恢复尚未实现。

在双核 QEMU 的空闲文件系统中，依次执行 `statfs`、`exec test_unlink`、`statfs`。运行前确保当前目录没有 `p6_unlink`，且其他进程未占用 fd。[专项测试](test/test_project6/test_unlink.c) 会检查同名文件重建、跨进程访问、线程共享、退出和跨核终止，并验证全部 32 个 fd 槽位都能再次分配。正常结束时会打印 `ALL UNLINK TESTS PASSED` 并删除测试目录。在空根目录下，两次统计的已用块数和 inode 数应相同。

## 初始骨架与系统调用规划

- 原屏幕输出系统调用 `SYSCALL_WRITE (20)` / `sys_write` 已重命名为 `SYSCALL_SCREEN_WRITE (20)` / `sys_screen_write`，并同步更新屏幕系统调用判定与 `printf`。[系统调用分发](kernel/syscall/syscall.c) · [用户态 printf](tiny_libc/printf.c)
- 文件系统调用号使用 `67`–`82`，内核与用户库保持一致。
  - 任务一（`67`–`72`）：`MKFS`、`STATFS`、`CD`、`MKDIR`、`RMDIR`、`LS`
  - 任务二（`73`–`78`）：`TOUCH`、`CAT`、`OPEN`、`READ`、`WRITE`、`CLOSE`
  - A-core（`79`–`81`）：`LN`、`RM`、`LSEEK`
  - C-core（`82`）：`VM_APPLY`
- `init_fs()` 挂载在主核撤离低地址恒等映射之后、`init_pcb()` 启动 `shell` 之前，便于在运行态虚拟内存环境下统一验证磁盘读写。[内核 FS 头文件](include/os/fs.h) · [内核 FS 骨架](kernel/fs/fs.c) · [内核调用号](arch/riscv/include/asm/unistd.h) · [用户库调用号](tiny_libc/include/syscall.h) · [用户态接口](tiny_libc/include/unistd.h) · [用户态封装](tiny_libc/syscall.c)

## 开发进度

| 阶段 | 内容 | 状态 |
|---|---|---|
| 初始骨架 | 镜像扩容至 `1 GiB`、`sys_screen_write` 改名、FS 系统调用接线、无网卡 QEMU 兼容 | 已完成 |
| 任务一 | 磁盘布局与元数据结构、`init_fs`/`mkfs`/`statfs`、目录操作（`cd`/`mkdir`/`rmdir`/`ls`）与 shell 命令 | 已完成 |
| 任务二 | 文件描述符表、`touch`/`cat`/`open`/`read`/`write`/`close`、`rwfile.c` 与重启持久化验证 | 已完成 |
| A-core | 多级目录与相对路径、`ln`/`ls -l`/`rm`、间接索引大文件（≥ 128 MiB 空洞）与 `lseek` | 已完成 |
| 任务三 | 页缓存、定时刷盘、写穿与写回、`/proc/sys/vm` 与 T7 冷启动验证 | 已实现 |
| C-core 扩展 | 大目录、dentry 哈希、缓存对比评测、`echo` 覆盖与追加 | 已完成 QEMU 验证 |
