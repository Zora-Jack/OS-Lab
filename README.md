# Project 6 文件系统

`Project6` 基于 `Project5`（`1f733c5`）创建。当前已完成 Project 6 初始骨架接线、任务一（物理文件系统布局、自动挂载/`mkfs`/`statfs` 及多级目录操作 `cd`/`mkdir`/`rmdir`/`ls`/`ls -l`）与任务二（文件描述符、`touch`/`cat`/`open`/`read`/`write`/`close` 及 `rwfile` 两次重启持久化验证），后续按任务书增量实现 A-core 扩展与 C-core 页缓存。

[Project 6 设计评审文档](docs/review/project6-design-review.md)

## 构建与启动

- 执行 `make image` 生成包含 `shell` 与 `rwfile` 的 `1 GiB` 稀疏 QEMU 镜像（前 `512 MiB` 保留给内核、用户程序与 swap，后 `512 MiB` 预留给文件系统）。[构建配置](Makefile) · [镜像打包](tools/packimage.py) · [测试程序](test/test_project6)
- 执行 `make run-smp` 重新打包镜像并启动双核 QEMU；测试重启持久化时，执行 `make run-smp-persist`（或单核 `make run-persist`）直接复用现有 `build/image`，避免重新打包覆盖磁盘数据。
- 到 U-Boot 的 `=>` 提示符输入 `loadbootm`，看到 `root@UCAS_OS:` 即可进入 shell。
- 主核初始化阶段在调用 `e1000_init()` 前检测 `E1000_ICR == 0xffffffffu` 以跳过无网卡环境的初始化，兼顾无网卡 QEMU 调试与实板网卡启动。[主核初始化](init/main.c)

## 初始骨架与系统调用规划

- 原屏幕输出系统调用 `SYSCALL_WRITE (20)` / `sys_write` 已重命名为 `SYSCALL_SCREEN_WRITE (20)` / `sys_screen_write`，并同步更新屏幕系统调用判定与 `printf`。[系统调用分发](kernel/syscall/syscall.c) · [用户态 printf](tiny_libc/printf.c)
- 在 `67`–`81` 连续预留了 15 个文件系统调用号（内核与用户库保持镜像一致）：
  - 任务一（`67`–`72`）：`MKFS`、`STATFS`、`CD`、`MKDIR`、`RMDIR`、`LS`
  - 任务二（`73`–`78`）：`TOUCH`、`CAT`、`OPEN`、`READ`、`WRITE`、`CLOSE`
  - A-core（`79`–`81`）：`LN`、`RM`、`LSEEK`
- `init_fs()` 挂载在主核撤离低地址恒等映射之后、`init_pcb()` 启动 `shell` 之前，便于在运行态虚拟内存环境下统一验证磁盘读写。[内核 FS 头文件](include/os/fs.h) · [内核 FS 骨架](kernel/fs/fs.c) · [内核调用号](arch/riscv/include/asm/unistd.h) · [用户库调用号](tiny_libc/include/syscall.h) · [用户态接口](tiny_libc/include/unistd.h) · [用户态封装](tiny_libc/syscall.c)

## 开发进度

| 阶段 | 内容 | 状态 |
|---|---|---|
| 初始骨架 | 镜像扩容至 `1 GiB`、`sys_screen_write` 改名、FS 系统调用接线、无网卡 QEMU 兼容 | 已完成 |
| 任务一 | 磁盘布局与元数据结构、`init_fs`/`mkfs`/`statfs`、目录操作（`cd`/`mkdir`/`rmdir`/`ls`）与 shell 命令 | 已完成 |
| 任务二 | 文件描述符表、`touch`/`cat`/`open`/`read`/`write`/`close`、`rwfile.c` 与重启持久化验证 | 已完成 |
| A-core | 多级目录与相对路径、`ln`/`ls -l`/`rm`、间接索引大文件（≥ 128 MiB 空洞）与 `lseek` | 待实现 |
| 任务三 & C-core | 页缓存与 dentry 哈希表、`write back`/`write through` 与 `/proc/sys/vm`、对比评测、互测与扩展功能 | 待实现 |
