#include <os/fs.h>
#include <printk.h>

int init_fs(void)
{
    /* TODO: [P6-task1] read superblock from SD card; mount if valid, else do_mkfs() */
    return 0;
}

int do_mkfs(void)
{
    /* TODO: [P6-task1] initialize filesystem metadata and root directory */
    return -1;
}

int do_statfs(void)
{
    /* TODO: [P6-task1] print superblock, block usage and inode usage */
    return -1;
}

int do_cd(char *path)
{
    /* TODO: [P6-task1] change current working directory */
    (void)path;
    return -1;
}

int do_mkdir(char *path)
{
    /* TODO: [P6-task1] create directory */
    (void)path;
    return -1;
}

int do_rmdir(char *path)
{
    /* TODO: [P6-task1] remove empty directory */
    (void)path;
    return -1;
}

int do_ls(char *path, int option)
{
    /* TODO: [P6-task1] list directory entries (option != 0 for ls -l) */
    (void)path;
    (void)option;
    return -1;
}

int do_touch(char *path)
{
    /* TODO: [P6-task2] create an empty regular file */
    (void)path;
    return -1;
}

int do_cat(char *path)
{
    /* TODO: [P6-task2] print file content */
    (void)path;
    return -1;
}

int do_fopen(char *path, int mode)
{
    /* TODO: [P6-task2] open file and allocate a file descriptor */
    (void)path;
    (void)mode;
    return -1;
}

int do_fread(int fd, char *buff, int length)
{
    /* TODO: [P6-task2] read bytes from open file descriptor */
    (void)fd;
    (void)buff;
    (void)length;
    return -1;
}

int do_fwrite(int fd, char *buff, int length)
{
    /* TODO: [P6-task2] write bytes to open file descriptor */
    (void)fd;
    (void)buff;
    (void)length;
    return -1;
}

int do_fclose(int fd)
{
    /* TODO: [P6-task2] release file descriptor */
    (void)fd;
    return -1;
}

int do_ln(char *src_path, char *dst_path)
{
    /* TODO: [P6-A-core] create hard link */
    (void)src_path;
    (void)dst_path;
    return -1;
}

int do_rm(char *path)
{
    /* TODO: [P6-A-core] unlink file and free resources when nlinks == 0 */
    (void)path;
    return -1;
}

int do_lseek(int fd, int offset, int whence)
{
    /* TODO: [P6-A-core] reposition file offset */
    (void)fd;
    (void)offset;
    (void)whence;
    return -1;
}
