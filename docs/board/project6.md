# Project 6 C-core 实板测试手册

适用于 `Project6` 分支的课程双核开发板。首次上板按第 1–4 节验证启动、读写与重启，再做回归和断电测试。已烧录当前版本时直接从第 2 节开始。下文数值为当前实现的预期值，实板结果请填在文末。

| 终端 | 识别方式 | 在这里做什么 |
|---|---|---|
| Ubuntu | 宿主机或虚拟机的 Bash | 编译、确认设备、写卡、打开串口 |
| U-Boot | `=>` | 输入 `loadbootm` 启动双核 |
| 教学 OS | `> root@UCAS_OS:` | 运行文件系统命令和 `exec` 测试 |

> **看提示决定何时断电。** 普通重启前执行 `statfs -s`，确认 `remaining=0`。第 7 节的 `[READY]` 表示程序已经同步，可以正常重启。第 7 节 WB、WT 断电实验和第 8 节 T7 出现 `CUT NOW` 时立即断电，禁止手动同步。所有重启都保留原卡，不重新烧录。

## 1. Ubuntu 上编译与写卡

### 1.1 编译实板镜像

```bash
cd ~/OSLab-RISC-V/Project/Project1
git status -sb
git log -1 --oneline
make -j4 DIR_BUILD=./build-p6-board MODE=board board-image
ls -lh build-p6-board/kernel_image build-p6-board/app_image
```

记录提交号。应看到 `Board images ready` 和两个非空文件。当前 [Makefile](../../Makefile#L142) 将内核和应用分别写入同一 OS 分区，自动计算应用起始扇区。不要将 QEMU 的 `build/image` 整盘写到课程卡上。

### 1.2 确认写入目标

**先备份卡中需要保留的数据，使用允许写入和断电的课程测试卡。** 开发板断电后取卡。先在 Ubuntu 执行一次下面的命令，再插入读卡器并重新执行。使用 VirtualBox 时，把读卡器连接到 Ubuntu 虚拟机。

```bash
lsblk -o NAME,TYPE,SIZE,MODEL,TRAN,FSTYPE,MOUNTPOINTS
```

按新增设备、容量和分区表确认 SD 卡。下例仅适用于整卡为 `/dev/sdb`、课程 OS 分区为 `/dev/sdb3` 的情况。**请先替换为本机实际设备，不能选到挂载 `/`、`/boot` 的系统盘，也不能把整卡当成 OS 分区。**

```bash
disk=/dev/sdb
part=/dev/sdb3
sudo fdisk -l "$disk"
lsblk -o NAME,PKNAME,TYPE,SIZE,MOUNTPOINTS "$part"
```

- 确认 `part` 的类型是 `part`，父设备是上面确认的 SD 卡，分区用途与课程制卡布局一致。若已挂载，先执行 `sudo umount "$part"`，重新检查挂载点为空。
- [文件系统布局](../../include/os/fs.h#L29) 从逻辑扇区 1048576 开始，占 512 MiB。课程固件提供给 OS 的存储范围须覆盖偏移 512 MiB 至 1 GiB。不能仅凭整卡容量推断可用范围。布局不清楚时先停止写卡。
- 首次启动若主备超级块均无效，内核会自动初始化文件系统。即使只更新了两个程序镜像，也要事先确认文件系统区域可以写入。

### 1.3 写卡

**`make floppy` 打印分区表后会直接执行两次 `dd`，不会再次询问。** 在上一步的同一个 Bash 终端确认变量和设备仍然匹配后，单独执行：

```bash
make DIR_BUILD=./build-p6-board MODE=board floppy DISK="${disk:?}" OS_PARTITION="${part:?}" && sync
```

检查 `Writing kernel_image` 和 `Writing app_image` 两行的目标分区。两次写入都应成功，且没有 `Input/output error`、`No space left on device` 等错误。等 `sync` 返回后安全弹出 SD 卡，在开发板断电时插回。

## 2. 串口与双核启动

连接 USB 串口。在 Ubuntu 项目根目录执行：

```bash
ls -l /dev/ttyUSB*
make minicom
```

默认串口为 `/dev/ttyUSB1`。若实际端口为 `/dev/ttyUSB0`，改用 `make minicom TTYUSB1=/dev/ttyUSB0`。串口使用 **115200、8N1、关闭硬件流控**。建议终端至少 80 列、50 行。打开串口后给开发板上电。

在 U-Boot 的 `=>` 提示符下输入：

```text
loadbootm
```

如果已自动进入教学 OS，直接继续。检查启动输出：

- 新盘通常显示 `[FS] Start initialize filesystem!`，依次初始化位图和 inode 表。首次写入 512 个 inode 表块可能较慢，在 `Setting inode...` 阶段先等待。
- 已有有效文件系统时应显示 `[FS] Mounted existing filesystem`。若每次重启都重新初始化，暂停测试并保留日志。
- 检查 CPU 0、CPU 1 的启动信息和 `root@UCAS_OS:` 提示符。出现 `[INIT] Filesystem initialization failed.` 时，即使能输入命令也应先排障。

## 3. 首次进入教学 OS

以下命令均在教学 OS 中逐条执行。先拍下启动日志和初始统计。

```text
ps
statfs
ls -l
cat /proc/sys/vm
statfs -c
```

| 检查项 | 正常表现 |
|---|---|
| 文件系统 | 魔数 `0x1234abcd`，共 131072 块，块大小 4096 B，inode 128 B，目录项 64 B |
| 新盘资源 | 已用 523 块、4 个 inode。旧盘记录实际值，后续比较增减量 |
| 根目录 | 至少能看到 `.`、`..` 和 `proc` |
| 新盘配置 | `page_cache_policy = write back` 和 `write_back_freq = 30` |
| 缓存统计 | `[CACHE]` 容量 2048 页，`[DCACHE]` 容量 8192 项。`policy`、`freq` 是内核当前生效值 |

`mkfs` 在本项目中复用有效文件系统。`statfs -c` 查看缓存，`statfs -r` 清计数并保留缓存，`statfs -s` 主动刷盘。修改 `/proc/sys/vm` 后，运行中的内核需要调用 `sys_vm_apply()` 才会应用新配置。T7 程序会自行调用。

## 4. 基础操作、持久化与冷热读

### 4.1 创建目录并运行 rwfile

确认根目录中没有 `p6board`。如果任何创建或 `cd` 意外失败，先停下检查，避免在错误目录继续执行。

```text
cd /
mkdir p6board
cd p6board
mkdir a
mkdir a/b
mkdir a/b/c
cd a/b/c
ls -l
cd ../../..
rmdir a
```

`ls -l` 应显示 `.` 和 `..`。最后一条应输出 `rmdir failed`，因为 `a` 非空。继续从内向外清理并读写文件：

```text
rmdir a/b/c
rmdir a/b
rmdir a
touch 1.txt
exec rwfile
cat 1.txt
ls -l 1.txt
statfs
statfs -s
statfs -c
```

`exec rwfile` 和 `cat 1.txt` 应各打印 10 行 `hello world!`。文件大小为 130 字节，链接数为 1。新盘通常由 523 块、4 个 inode 增至 525 块、6 个 inode。

**看到 `Sync complete`、`remaining=0` 和 `dirty=0` 后再复位或断电重启。** 保留原卡，在 U-Boot 再次输入 `loadbootm`。

### 4.2 冷启动后第一次与第二次读

进入 Shell 后先不要查看 `1.txt`，直接执行：

```text
statfs -r
cat /p6board/1.txt
statfs -c
statfs -r
cat /p6board/1.txt
statfs -c
```

两次均应完整输出 10 行。第一次通常需要读盘，第二次在没有其他程序访问文件系统的情况下应看到 `disk reads=0`，目录项查询也应命中。若文件已经被访问过，第一次也可能命中。

确认读回成功后只清理本轮创建的文件：

```text
cd /
rm p6board/1.txt
rmdir p6board
statfs -s
statfs
```

比较第 3 节记录的块数和 inode 数，确认均已恢复。

## 5. 基础回归与大目录

在独立测试盘根目录逐条运行，不加 `&`，等当前程序退出后再开始下一项。确保测试目录、文件名没有与原有数据重名。可用 `clear` 清屏，先保存上一项结果。

| 命令 | 通过标志 |
|---|---|
| `exec test_api` | `[PASS] P6 API` |
| `exec test_acore` | `ALL A-CORE TESTS (T1-T6) PASSED!` |
| `exec test_unlink` | `ALL UNLINK TESTS PASSED` |
| `exec test_dcache` | `[PASS] dcache` |
| `exec mutual_test` | `checks=93 passed=93 failed=0` 和 `RESULT: ALL TESTS PASSED` |
| `exec test_bigdir` | 766 个文件占 12 个目录块，767 个占 14 个，最后打印 `[PASS] bigdir holes, lookup, rmdir and reclamation` |

C-core 互测程序单项检查如下。**此处务必带编号**，无参数的 `exec test_ccore` 会在 T1–T6 后直接进入 T7。

```text
exec test_ccore 1
exec test_ccore 2
exec test_ccore 3
exec test_ccore 4
exec test_ccore 5
exec test_ccore 6
```

依次检查跨块读写、资源回收、异常边界、多级路径、硬链接、128 MiB 稀疏文件。每项应输出对应的 `[PASS] Tn`。T2、T5、T6 的块数和 inode 数应首尾相同，如 `T6 blocks 524 -> 530 -> 524`。T6 的文件大小应为 134217745 字节。

可选压力测试在目录 `bigdir` 不存在时运行：

```text
statfs -r
exec test_bigdir 5000
statfs -c
statfs -s
statfs
```

等待 `[PASS] 5000 files, 80 directory blocks incl. index` 和最终回收通过提示。创建到删除之间可能长时间无输出，不要中途复位。此项验证目录扩容、查找和回收。缓存性能对照实验及课程公共库随机 5 份互测需另外记录。

## 6. 新增功能 echo

在根目录确认 `note`、`alias`、`other`、`echo_test` 均不存在。以下命令中 `>` 会清空已有目标文件。

```text
echo Hello UCAS > note
echo World >> note
ln note alias
ls -l note
ls -l alias
echo Hi > alias
echo there >> note
echo bad > note > other
cat note
cat alias
ls -l note
```

两个名字应共享 inode，链接数为 2。文件大小从 17 字节变为 9 字节。重复重定向应提示用法，两个文件都应读回 `Hi` 和 `there` 两行。

```text
rm note
rm alias
statfs
exec test_echo
statfs
```

在双核、无其他进程占用文件描述符的环境运行。应出现 3 条 `[PASS] echo`，最后一条为 `[PASS] echo concurrent append and cleanup`。核对资源用量恢复。详见 [echo 专项手册](../../test/test_project6/test_echo.md)。

## 7. 独立缓存实验 test_cache

[测试程序](../../test/test_project6/test_cache.c) 与第 8 节的 T7 分开运行。请在备份过的专用测试卡上以前台方式逐项执行，期间不运行其他文件系统任务。首次使用前在根目录执行 `ls -l`，确认没有同名的 `/cachebench`，也没有未完成的 `c7check`。先在板外记录 `cat /proc/sys/vm`、`statfs -c` 和 `statfs` 的输出，确认文件配置与生效策略相符。

| 教学 OS 命令 | 作用 | 何时重启 |
|---|---|---|
| `exec test_cache read` | 两个进程先后读取同一份 256 KiB 数据 | 首次出现 `[READY]` 后正常重启，再执行同一条命令 |
| `exec test_cache meta` | 在 5000 个空文件中重复同一批随机 `ls -l` 查询 | 首次出现 `[READY]` 后正常重启，再执行同一条命令 |
| `exec test_cache write` | 比较 WB 和 WT 各 128 次小写入的耗时 | 全程不断电 |
| `exec test_cache wb` | 观察 WB 写入后、定时刷盘前中断的结果 | 见 `CUT NOW` 立即断电 |
| `exec test_cache wt` | 观察 WT 写入返回后中断的结果 | 见 `CUT NOW` 立即断电 |
| `exec test_cache verify` | 自动识别上轮是 WB 还是 WT，校验数据并恢复 | 每次断电后在原卡冷启动执行，无需编号 |
| `exec test_cache restore` | 放弃当前实验，按有效记录清理和恢复 | 不需要重启 |

### 7.1 数据读与元数据对照

先执行 `exec test_cache read`。看到 `[READY]` 表示样本已创建并同步。保持原卡正常复位，进入 U-Boot 后输入 `loadbootm`，回到教学 OS 立即再次执行 `exec test_cache read`。等到 `[PASS] read comparison complete` 后，再对 `exec test_cache meta` 重复同样的两步。

**不要跳过中间的重启。** 写入样本本身就会填充缓存，`statfs -r` 只清计数。在同一次启动中再次执行命令仍会完成测量并清理，但不能把第一轮当成冷缓存数据。重新启动后不要先访问样本。

- `read` 逐块检查 64 个 4 KiB 数据块和 EOF。第一个进程完成读取，再启动子进程重读。只累计 `sys_read` 耗时。首轮一般有 65 次读盘，重复读取预期为 0。
- `meta` 每创建 1000 个文件打印进度。两轮各用相同种子选择 16 个文件，统计 `sys_ls(name, 1)` 调用时间，包含详细输出开销。屏幕第一行复用来显示查询结果。重复查询预期 `[DCACHE] hits=16 misses=0`，磁盘读为 0。请等待 5000 个文件清理完毕后再继续。
- 分别记录 `first`、`repeat` 下的 `disk reads`、`hits`、`misses` 和汇总时间。毫秒数等于 `ticks × 1000 / hz`。`[PASS]` 表示操作校验及资源检查通过。性能要结合计数和时间判断，单次耗时可能有波动。两组对比都是冷、热访问，内核缓存始终开启。

### 7.2 写入性能

执行 `exec test_cache write`。程序保存原配置，分别应用 WB 和 WT，写回周期临时设为 300 秒。在已分配的同一个 4 KiB 块上，每轮用 128 次 32 字节写入覆盖旧内容，检查写入长度和读回内容，然后同步。

记录两组 `disk writes`、`dirty` 和最终 `[PASS] write WB=... WT=... ticks hz=...`。计时只包含写入循环，排除策略切换和最后的集中刷盘。WB 通常写盘较少且有脏页，WT 会同步写入数据和 inode，预期无脏页。这里比较写入返回速度，不代表 WB 已经持久化。

### 7.3 单独验证 WB 和 WT 断电

每轮只选一种策略。程序先将一个全为 `O` 的 4096 字节块、配置和测试记录同步到磁盘，再用一次写入将该块覆盖为全 `N`。在 `CUT NOW` 前显示的是覆盖前的基线统计。

1. 执行 `exec test_cache wb`。看到 `CUT NOW` 后在 8 秒内立即切断开发板电源，不要同步或带电拔卡。
2. 原卡重新上电，必要时执行 `loadbootm`。进入 Shell 后运行 `exec test_cache verify`。查看 `[wb] readback` 及最终判定。
3. 确认已恢复原策略、周期和空间用量，再执行 `exec test_cache wt`。同样在 `CUT NOW` 后立即断电，原卡冷启动再执行 `exec test_cache verify`。

| 读回结果 | 判读与处理 |
|---|---|
| `[wb] readback=OLD` 且 `[PASS]` | 已同步的旧数据保留，观察到未刷盘的新数据丢失 |
| `[wb] readback=NEW` 且 `[INCONCLUSIVE]` | WB 的新数据已经落盘，不能据此判定 WB 失败。现场已清理，可重新实验 |
| `[wt] readback=NEW` 且 `[PASS]` | 写入返回后断电，全部新内容仍在 |
| WT 读回旧数据、长度不对或新旧混杂 | 验证失败，保留输出和测试盘，先排查 |
| `[EXPIRED]` | 错过窗口，当前轮次无效。执行 `exec test_cache restore` 后重测 |

### 7.4 恢复与检查

- 仅在看到 `CUT NOW` 后确实断电重启，才用 `verify` 的结果判断可靠性。请勿后台运行、同一次启动验证，或把 `test_cache verify` 和 T7 的带编号命令混用。
- `[BUSY]` 表示仍有实验未完成。按上表完成原测试，或确定放弃后执行 `exec test_cache restore`。它会删除本程序的样本并恢复写测试前保存的 VM 配置。`[FAIL] Finish T7 first` 时按第 8 节先处理 T7。
- 测试使用 `/cachebench/state` 保存阶段、策略、资源基线和校验值。若记录缺失或损坏，程序拒绝自动清理。此时保留现场，按板外记录核查配置，不要直接删除测试目录。
- 正常结束后执行 `statfs -c`、`cat /proc/sys/vm`、`statfs` 和 `ls -l /`。策略和周期应与原记录一致，`dirty=0`，已用块与 inode 数回到基线，`cachebench` 不再存在。随后再开始 T7。

## 8. T7 策略切换与断电验证

**把 T7 放在最后。** 本项会修改 `/proc/sys/vm` 并要求实板断电。只用已备份的专用测试卡。准备好拍照或录屏，提前找到电源开关。

### 8.1 断电前

```text
cd /
ls
cat /proc/sys/vm
statfs -s
statfs -c
```

在板外记下原策略和周期，确认同步成功、没有遗留的 `c7check` 和 `c6tests`。准备好立即断电后，单独执行：

```text
exec test_ccore 7
```

| 串口输出 | 操作 |
|---|---|
| `[T7] ID` 后跟六位数字 | 立即记录本轮编号，重启后需要使用 |
| `[PASS] T7 live` | 运行中的数据和元数据检查通过，继续等 |
| `[PENDING]` | 尚未完成持久化验证 |
| **`CUT NOW`** | **立即切断开发板电源。不要输入任何命令，不要先同步，不要在带电时拔 SD 卡** |
| `[EXPIRED]` | 已超过 8 秒窗口，本轮无效。保留输出，按下方恢复流程处理 |

### 8.2 保留原卡冷启动

重新上电，必要时在 U-Boot 输入 `loadbootm`。不要重新写卡或执行 `mkfs`。进入教学 OS 后先执行 `statfs -c`，预期看到 `policy=write through`、`dirty=0`、`freq=300s`。

**将下面的 `123456` 换成本轮实际编号**，只在冷启动后执行：

```text
exec test_ccore verify 123456
```

通过标志是 `[PASS] T7 readback` 后跟本轮编号。确认成功后再执行：

```text
statfs -s
statfs -c
cat /proc/sys/vm
statfs
ls -l
```

确认原策略和周期已经恢复，`dirty=0`，临时目录已清理，块数与 inode 数回到初始值。

**如果验证失败，先保留现场。** 编号错误时核对记录和原卡。只有确定放弃该轮、且 `c7check/saved` 有效时，才在根目录执行 `exec test_ccore restore`，成功后执行 `statfs -s`。该命令会清理本轮文件。详细流程见 [T7 互测手册](../../test/test_project6/test_ccore_README.md)。

## 9. 故障排查与实测记录

| 现象 | 优先检查 |
|---|---|
| 无串口输出或乱码 | USB 是否已转交 Ubuntu、串口设备、115200 8N1、硬件流控、供电 |
| `loadbootm` 后没有进入 Shell | 是否为课程启动卡、两个镜像是否写入同一正确分区、双核启动输出 |
| `SD read failed` 或 `SD write failed` | 拍下首条错误的 `block`、`sector` 和 `rc`，核对卡、写保护、分区布局和固件寻址 |
| 每次重启都重新格式化 | 暂停反复启动，核对主备超级块位置及 SD 卡持久化 |
| `Failed to start task` | 应用是否打进镜像、两次写入是否成功、应用起始扇区是否匹配 |
| `[FAIL]`、异常或卡死 | 保留首条错误、源码行号、最后一条命令和串口截图。不要用重刷覆盖现场 |
| T7 live 通过但 readback 失败 | 核对编号、原卡、切换后中断时机，保留 `c7check` 和原始配置 |

| 实板检查项 | 实测结果或截图编号 |
|---|---|
| 日期、板卡、Git 提交号、SD 卡分区、串口 | |
| 双核启动、初始块数 / inode 数、原策略 / 周期 | |
| rwfile 重启读回行数、冷读 / 热读磁盘读取次数 | |
| T1–T6、test_api、test_unlink、mutual_test | |
| test_dcache、831 / 5000 文件、echo | |
| test_cache read、meta 两轮耗时与读盘次数 | |
| test_cache write 的 WB / WT 耗时、写盘次数和脏页数 | |
| test_cache wb / wt 断电时机、读回 OLD / NEW、恢复状态 | |
| T7 六位 ID、CUT NOW、冷启动策略、readback | |
| 最终块数 / inode 数、脏页数、恢复后的策略 / 周期 | |
| 首条异常及复现步骤 | |
