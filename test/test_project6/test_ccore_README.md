# Project 6 文件系统互测手册

[test_ccore.c](test_ccore.c) 覆盖指导书表 P6-6 和 Lecture 6 第 23–26 页的 T1–T7。**A-core 只跑 T1–T6，C-core 需要再完成 T7 的冷启动验证。**

| 测试目标 | 在操作系统 Shell 中输入 |
|---|---|
| A-core，只有 `test_ccore` | 逐条运行 `exec test_ccore 1` 到 `exec test_ccore 6` |
| A-core，本项目已打包 `test_acore` | `exec test_acore` 一次跑完原版 A-core 套件 |
| C-core，提供 `sys_vm_apply()` 或支持自动生效 | `exec test_ccore` 跑全部项目，或 `exec test_ccore 7` 单测缓存 |
| C-core，需要轮询或手动重载配置 | 先逐条跑 T1–T6，再按下文使用 `arm` 和 `switch` |

## 运行前准备

- 把 `test_ccore.c` 加入被测系统的用户程序镜像。移植到其他项目时，使用对方的用户库编译，程序名保留为 `test_ccore`。运行它不需要同时打包 `test_acore.c`。
- 使用独立测试盘，从操作系统根目录运行。确认没有同名的 `c6tests` 和 `c7check` 目录，测试期间避免其他进程修改文件系统。
- **仅 T7 会改写 `/proc/sys/vm` 并要求中断测试机。** 先单独记下原配置，保留可恢复的镜像副本。若被测系统漏刷，盘内的备份也可能丢失。

本项目的 Makefile 会自动收录 `test/test_project6/*.c`。如需新建独立测试镜像，可在宿主机项目根目录使用以下命令。请选择未存放重要镜像的构建目录。

```sh
make DIR_BUILD=./build-ccore-test image
make DIR_BUILD=./build-ccore-test run-smp-persist
```

在 U-Boot 的 `=>` 提示符下输入 `loadbootm` 进入系统。下文的 `exec` 命令均在操作系统 Shell 中运行。

## A-core 与 C-core 共用的 T1–T6

逐条运行，每条结束后再输入下一条。**只测 A-core 时要带编号**，无参数的 `exec test_ccore` 会继续进入 T7。

```text
exec test_ccore 1
exec test_ccore 2
exec test_ccore 3
exec test_ccore 4
exec test_ccore 5
exec test_ccore 6
```

| 项目 | 检查内容 |
|---|---|
| T1 | 从偏移 13 开始写入 8705 字节，跨块覆盖后逐字节核对相邻数据 |
| T2 | 重复 10 次创建、写入、删除文件和目录，核对资源回收 |
| T3 | 打开不存在的文件、重复创建、删除不存在的目录、访问非法或已关闭的 fd |
| T4 | 连续创建三级目录，解析 `.` 和 `..`，拒绝删除非空目录 |
| T5 | 建立两个硬链接，删除原名，通过一个链接写入并从另一个读回，删除最后一个链接后核对回收 |
| T6 | 在 0、64 KiB、128 MiB 处写入并读回，检查 64 MiB 处空洞读零和删除后的资源回收 |

看到 `[PASS] Tn` 表示该项程序断言通过。出现 `[FAIL]` 时，记录第一条失败信息和源码行号。程序在首个失败处停止，可能留下测试目录或改变当前目录。

**T2、T5、T6 还要核对已用块数和 inode 数。** 若用户库提供 `HAVE_SYS_STATFS_USAGE`，程序自动比较操作前、分配后、删除后的计数。只有打印式 `sys_statfs()` 时，请逐项比较 `Before` 和 `After`，两项计数都应恢复原值。不同系统的初始数字可以不同。

## C-core 专项 T7

T7 要求能通过普通文件接口读写 `/proc/sys/vm`。程序也会从根目录尝试相对路径 `proc/sys/vm`。配置示例如下。

```text
page_cache_policy = write back
write_back_freq = 30
```

程序将原配置和本轮六位编号保存在 `c7check/saved`，临时把写回间隔调到 300 秒，以减少周期刷盘对测试的干扰。配置需只包含上述两项，长度不超过 192 字节。策略可以是 `write back`（WB）或 `write through`（WT）。

### 1. 根据配置生效方式选择一条路径

默认使用统一接口 `int sys_vm_apply(void)`。每次完整写入配置后，程序关闭 fd、读回并核对两项值，再调用该接口。应用失败会中止测试。对没有该符号的系统，编译测试文件时定义 `P6_VM_EXTERNAL_APPLY`，再按被测系统的自动、轮询或手动生效方式运行。关闭文件不保证脏页已落盘。

**提供统一接口或写入后自动生效**

1. 在根目录运行 `exec test_ccore 7`。如果已经通过无参数命令进入 T7，继续当前轮即可。
2. 记下 `[T7] ID` 后的六位编号。看到 `[PASS] T7 live data and metadata consistency` 表示运行中的一致性检查通过，落盘验证仍处于 `[PENDING]`。
3. 看到 `CUT NOW` 后**立即中断测试机运行**。程序会保持写入端打开 8 秒，避免提前关闭文件引发刷盘。出现 `[EXPIRED]` 后本轮失效，应先恢复配置再重测。

**轮询或手动重载后生效**

1. 运行 `exec test_ccore arm`，记下编号，等待轮询或使用被测系统自己的配置重载命令，确认 WB 和 300 秒写回间隔已生效。
2. 运行 `exec test_ccore switch`。程序检查运行中的一致性，写入最后一批数据和目录项变更，再请求切换到 WT。
3. 看到 `Apply WT now` 后，按被测系统的机制使 WT 生效，随即中断测试机运行。此路径没有自动模式的 8 秒超时标记，操作者需要确认实际切换和中断时机。

### 2. 保留原盘冷启动

只中断测试用的 QEMU 客户机或专用测试板。不要额外执行 `sync`、正常关机刷盘、重新打包镜像或执行 `mkfs`。不要在同一次启动中直接运行 `verify`。

如果使用前面的独立构建目录，重启时在宿主机**只执行**以下命令，再进入系统 Shell。

```sh
make DIR_BUILD=./build-ccore-test run-smp-persist
```

其他项目请使用各自复用原盘的启动方式。新建镜像或退出时丢弃写入的临时快照都无法完成这项验证。

### 3. 验证并恢复

回到根目录，用本轮编号替换下面的示例数字。

```text
exec test_ccore verify 223456
```

程序会按编号重新生成期望数据，检查两个硬链接的完整内容和文件长度、同名新文件的独立内容，以及已删除的目录项是否仍然消失。成功时清理测试文件、恢复原策略和写回间隔，并输出 `[PASS] T7 readback`。若系统需要手动重载，请再次应用恢复后的配置。在本项目看到读回通过后，可执行 `statfs -s` 保存恢复为 WB 后产生的清理操作。

**结果判读**　公共文件接口无法直接查询实际缓存策略。只有确认 WB 生效、切换后立即中断、复用原盘冷启动这三个前提，才能用读回结果评估本次切换。若始终直写、提前周期刷盘或正常关机时刷盘，读回正确也无法单独证明是策略切换触发了落盘。

## 失败与恢复

| 现象 | 处理 |
|---|---|
| `T7 needs /proc/sys/vm` | 检查当前目录及配置文件。若只评估 A-core，按编号跑完 T1–T6 即可 |
| `need fresh c6tests directory` | 回到根目录，检查上次失败遗留的文件。确认归属后清理或换一份干净测试盘 |
| `need fresh c7check`、`[EXPIRED]` | 有待验证的有效轮次先做冷启动验证。放弃该轮时使用下方恢复命令 |
| `wrong T7 run ID` | 检查是否为原盘，并核对屏幕记录的六位编号 |
| `missing or invalid T7 record` | 检查是否重打包、用了临时快照或发生漏刷。备份无效时按事先记下的配置手动恢复 |
| `WB payload or inode size lost`、`last hard link not persisted`、`deleted link resurrected` | 保留失败输出和测试盘，分别排查文件数据、inode 大小及目录项的写回 |

放弃本轮时，从根目录运行 `exec test_ccore restore`。该命令需要有效的 `c7check/saved`，会删除本轮 T7 测试文件并恢复原配置。**需要继续验证或保留现场时，先不要运行它。** 它不会清理 T1–T6 的 `c6tests` 目录。
