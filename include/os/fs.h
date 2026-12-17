#ifndef __INCLUDE_OS_FS_H__
#define __INCLUDE_OS_FS_H__

#include <type.h>

/* File open modes (keep in sync with tiny_libc/include/unistd.h) */
#define O_RDONLY 1
#define O_WRONLY 2
#define O_RDWR   3

/* lseek whence options (keep in sync with tiny_libc/include/unistd.h) */
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

/* TODO: [P6-task1] define filesystem layout macros, superblock_t, inode_t, dentry_t */
/* TODO: [P6-task2] define fdesc_t */

/* Kernel filesystem initialization (called at boot before starting shell) */
int init_fs(void);

/* Task 1: physical filesystem & directory syscalls */
int do_mkfs(void);
int do_statfs(void);
int do_cd(char *path);
int do_mkdir(char *path);
int do_rmdir(char *path);
int do_ls(char *path, int option);

/* Task 2: file operation syscalls */
int do_touch(char *path);
int do_cat(char *path);
int do_fopen(char *path, int mode);
int do_fread(int fd, char *buff, int length);
int do_fwrite(int fd, char *buff, int length);
int do_fclose(int fd);

/* A-core: hard link, unlink, lseek syscalls */
int do_ln(char *src_path, char *dst_path);
int do_rm(char *path);
int do_lseek(int fd, int offset, int whence);

#endif /* __INCLUDE_OS_FS_H__ */
