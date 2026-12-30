# C14　echo 覆盖与追加写入

在 Project1 根目录用独立构建目录创建空白测试盘。以下命令中的目录名应当未被其他实验使用。

```sh
make DIR_BUILD=./build-echo image
make DIR_BUILD=./build-echo run-smp-persist
```

在 U-Boot 输入 `loadbootm`。以下命令均在教学 OS 的根目录执行。

## Shell 验证

```sh
echo Hello UCAS
mkdir docs
echo Hello UCAS > docs/note
echo World >> docs/note
cat docs/note
ln docs/note alias
ls -l docs/note
echo Hi > alias
echo there >> docs/note
cat alias
ls -l docs/note
```

第一条命令在屏幕打印 `Hello UCAS`。第一次 `cat` 应分两行打印 `Hello UCAS`、`World`。第二次应分两行打印 `Hi`、`there`，没有旧文件的尾部。两次 `ls -l` 的 inode 编号相同，链接数均为 2，大小从 17 字节变成 9 字节。

```sh
echo bad > alias > other
echo bad >>
echo bad > docs
echo bad > missing/file
cat docs/note
statfs -s
```

前两条应提示用法。向目录或父目录不存在的路径写入应报错。`docs/note` 仍应是 `Hi` 和 `there`。看到 `remaining=0` 后可退出 QEMU，只重复 `run-smp-persist` 和 `loadbootm`，保留原镜像。重启后再读回、清理并执行自动测试。

```sh
cat alias
rm alias
rm docs/note
rmdir docs
statfs
exec test_echo
statfs
```

## 自动测试

在双核环境单独运行，保证 32 个文件描述符槽位可用且当前目录没有 `echo_test`。成功时出现以下三行，测试前后的已用块数和 inode 数相同。

```text
[PASS] echo flags, fd exhaustion, hard links and seek
[PASS] echo cross-block append and sparse truncation
[PASS] echo concurrent append and cleanup
```

测试覆盖无效模式、FD 耗尽时保留原文件、硬链接可见性、定位后追加、跨块写入、稀疏文件截断和位置上限。最后两个进程各写 24 条记录，逐条检查写入顺序和完整性。

## 语义与范围

- 内置 `echo` 将各单词用一个空格连接并补一个换行。支持一个 `>` 或 `>>` 和一个目标路径。不解析引号、转义、管道或其他程序的重定向。
- 两种重定向都能创建缺失的普通文件。Shell 通过 `sys_touch` 创建，单独调用 `sys_open` 仍要求文件已存在。
- `O_TRUNC` 在打开时清空文件，保留 inode 和硬链接。`O_APPEND` 让每次写入从最新文件末尾开始。两者均须配合 `O_WRONLY` 或 `O_RDWR` 使用，不能同时指定。
- 覆盖打开和后续写入是两次操作。写入或回收发生 I/O 错误时，旧内容可能已经截断。WB 模式下需要等待刷盘或主动同步后再断电。
