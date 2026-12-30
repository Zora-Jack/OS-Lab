#ifndef __INCLUDE_OS_FS_H__
#define __INCLUDE_OS_FS_H__

#include <type.h>

/* File open modes (keep in sync with tiny_libc/include/unistd.h) */
#define O_RDONLY 1
#define O_WRONLY 2
#define O_RDWR   3
#define O_ACCMODE 0x0003
#define O_APPEND  0x0100
#define O_TRUNC   0x0200

/* lseek whence options (keep in sync with tiny_libc/include/unistd.h) */
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

/* Project 6 Task 3: page cache policy */
typedef enum
{
    CACHE_WRITE_THROUGH = 0,
    CACHE_WRITE_BACK = 1

} cache_policy_t;

#define DEFAULT_WRITE_BACK_FREQ 30U

#define FS_MAGIC              0x1234ABCDU
#define FS_START_SECTOR       1048576U
#define FS_BLOCK_SIZE         4096U
#define FS_SECTOR_PER_BLOCK   8U
#define FS_TOTAL_BLOCKS       131072U

#define FS_SB_OFFSET          0U
#define FS_SB_BLOCKS          1U
#define FS_BMAP_OFFSET        1U
#define FS_BMAP_BLOCKS        4U
#define FS_IMAP_OFFSET        5U
#define FS_IMAP_BLOCKS        1U
#define FS_ITABLE_OFFSET      6U
#define FS_ITABLE_BLOCKS      512U
#define FS_DATA_OFFSET        518U
#define FS_DATA_BLOCKS        130553U
#define FS_BACKUP_SB_OFFSET   131071U

#define FS_NUM_INODES         16384U
#define FS_INODE_SIZE         128U
#define FS_INODES_PER_BLOCK   (FS_BLOCK_SIZE / FS_INODE_SIZE)
#define FS_DENTRY_SIZE        64U
#define FS_DENTRIES_PER_BLOCK (FS_BLOCK_SIZE / FS_DENTRY_SIZE)
#define FS_MAX_NAME_LEN       56U
#define FS_ROOT_INO           0U
#define FS_DIRECT_BLOCKS      12U
#define FS_PTRS_PER_BLOCK     (FS_BLOCK_SIZE / sizeof(uint32_t))
#define FS_DIR_MAX_BLOCKS     (FS_DIRECT_BLOCKS + FS_PTRS_PER_BLOCK)
#define FS_INIT_USED_BLOCKS   (FS_DATA_OFFSET + 2U)

#define INODE_FREE            0U
#define INODE_FILE            1U
#define INODE_DIR             2U

#define NUM_FDESCS            32U

typedef struct superblock
{
    uint32_t magic;
    uint32_t block_size;
    uint32_t inode_size;
    uint32_t dentry_size;

    uint32_t fs_start_sector;
    uint32_t bmap_offset;
    uint32_t imap_offset;
    uint32_t itable_offset;
    uint32_t data_offset;
    uint32_t backup_sb_offset;

    uint32_t bmap_blocks;
    uint32_t imap_blocks;
    uint32_t itable_blocks;
    uint32_t data_blocks;

    uint32_t fs_total_blocks;
    uint32_t used_blocks;
    uint32_t total_inodes;
    uint32_t used_inodes;

    uint32_t root_ino;
    uint32_t check_sum;


}superblock_t;

typedef struct inode
{
    uint32_t ino;
    uint16_t type;
    uint16_t mode;
    uint32_t nlinks;
    uint32_t allocated_blocks;
    uint64_t size;
    uint64_t ctime;
    uint64_t mtime;
    uint64_t atime;
    uint32_t direct[12];
    uint32_t indirect1;
    uint32_t indirect2;
    uint32_t indirect3;
    uint32_t reserved[5];
}inode_t;

typedef struct dentry
{
    char name[FS_MAX_NAME_LEN];
    uint32_t ino;
    uint16_t type;
    uint16_t valid;
}dentry_t;

typedef struct fdest
{
    uint32_t ino;
    uint16_t mode;
    uint16_t valid;
    pid_t owner_pid;
    bool unlinked;      /* Last directory entry removed, fd still usable. */
    bool append;        /* Resolve EOF on every write through this descriptor. */
    uint64_t r_pos;
    uint64_t w_pos;
    uint64_t cur_pos;   /* SEEK_CUR follows the last successful read, write or seek. */
}fdesc_t;


/* 编译期校验落盘结构体尺寸，防止字段修改或编译器对齐 padding 导致磁盘布局错位 */
_Static_assert(sizeof(superblock_t) <= 512, "superblock_t must fit within one 512B sector");
_Static_assert(sizeof(inode_t) == FS_INODE_SIZE, "inode_t must be exactly 128 bytes");
_Static_assert(sizeof(dentry_t) == FS_DENTRY_SIZE, "dentry_t must be exactly 64 bytes");

/* Kernel filesystem initialization (called at boot before starting shell) */
int init_fs(void);
int fs_cache_flush_all(void);
bool fs_writeback_due(void);
void fs_close_all_for_process(pid_t pid);

extern cache_policy_t page_cache_policy;
extern uint32_t write_back_freq;


/* Task 1: physical filesystem & directory syscalls */
int do_mkfs(void);
int do_vm_apply(void);
long do_statfs(int mode);
int do_cd(const char *path);
int do_mkdir(const char *path);
int do_rmdir(const char *path);
int do_ls(const char *path, int option);

/* Task 2: file operation syscalls */
int do_touch(const char *path);
int do_cat(const char *path);
int do_fopen(const char *path, int mode);
int do_fread(int fd, void *buff, int length);
int do_fwrite(int fd, const void *buff, int length);
int do_fclose(int fd);

/* A-core: hard link, unlink, lseek syscalls */
int do_ln(const char *src_path, const char *dst_path);
int do_rm(const char *path);
int do_lseek(int fd, int offset, int whence);

#endif /* __INCLUDE_OS_FS_H__ */
