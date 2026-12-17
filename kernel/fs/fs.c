#include <os/fs.h>
#include <os/kernel.h>
#include <os/string.h>
#include <printk.h>


static superblock_t sb;
static int fs_mounted = 0;
static uint32_t cwd_ino = 0;

static uint8_t block_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));


static int fs_read_block(uint32_t block_no,void *buf){
    if (block_no >= FS_TOTAL_BLOCKS){
        return -1;
    }
    uint32_t sector = FS_START_SECTOR + block_no*FS_SECTOR_PER_BLOCK;
    bios_sd_read((unsigned)kva2pa((uintptr_t)buf),FS_SECTOR_PER_BLOCK,sector);
    return 0;
}

static int fs_write_block(uint32_t block_no,const void *buf){
    if (block_no >= FS_TOTAL_BLOCKS){
        return -1;
    }
    uint32_t sector = FS_START_SECTOR + block_no*FS_SECTOR_PER_BLOCK;
    bios_sd_write((unsigned)kva2pa((uintptr_t)buf),FS_SECTOR_PER_BLOCK,sector);
    return 0;
}

static void bitmap_set(uint8_t *buf,uint32_t bit){
    buf[bit/8]|=(uint8_t)(1U<<(bit%8));
}

static uint32_t calc_sb_checksum(const superblock_t *s){
    const uint32_t *words = (const uint32_t*)s;
    uint32_t checksum = 0;
    for (int i=0;i<19;i++){
        checksum+=words[i];
    }
    return checksum^0xffffffff;
}
int init_fs(void)
{
    fs_read_block(FS_SB_OFFSET, block_buf);
    memcpy((uint8_t *)&sb, block_buf, sizeof(superblock_t));
    if (sb.magic != FS_MAGIC || sb.check_sum != calc_sb_checksum(&sb)) {
        fs_read_block(FS_BACKUP_SB_OFFSET, block_buf);
        memcpy((uint8_t *)&sb, block_buf, sizeof(superblock_t));
        if (sb.magic != FS_MAGIC || sb.check_sum != calc_sb_checksum(&sb)) {
            do_mkfs();
            return 0;
        } else {
            fs_write_block(FS_SB_OFFSET, block_buf);
            printk("[FS] Recovered primary superblock from backup.\n");
        }
    }
    cwd_ino = sb.root_ino;
    fs_mounted = 1;
    printk("[FS] Mounted existing filesystem (used blocks: %u/%u, used inodes: %u/%u).\n",
           sb.used_blocks, sb.fs_total_blocks, sb.used_inodes, sb.total_inodes);

    return 0;
}

int do_mkfs(void)
{
    const uint32_t bits_per_block = FS_BLOCK_SIZE * 8U;

    printk("[FS] Start initialize filesystem!\n");

    /* 1. 构造内存中的 superblock，并计算校验和 */
    memset(&sb, 0, sizeof(sb));
    sb.magic = FS_MAGIC;
    sb.block_size = FS_BLOCK_SIZE;
    sb.inode_size = FS_INODE_SIZE;
    sb.dentry_size = FS_DENTRY_SIZE;

    sb.fs_start_sector = FS_START_SECTOR;
    sb.bmap_offset = FS_BMAP_OFFSET;
    sb.imap_offset = FS_IMAP_OFFSET;
    sb.itable_offset = FS_ITABLE_OFFSET;
    sb.data_offset = FS_DATA_OFFSET;
    sb.backup_sb_offset = FS_BACKUP_SB_OFFSET;

    sb.bmap_blocks = FS_BMAP_BLOCKS;
    sb.imap_blocks = FS_IMAP_BLOCKS;
    sb.itable_blocks = FS_ITABLE_BLOCKS;
    sb.data_blocks = FS_DATA_BLOCKS;

    sb.fs_total_blocks = FS_TOTAL_BLOCKS;
    sb.used_blocks = FS_INIT_USED_BLOCKS;
    sb.total_inodes = FS_NUM_INODES;
    sb.used_inodes = 1;
    sb.root_ino = FS_ROOT_INO;
    sb.check_sum = calc_sb_checksum(&sb);

    printk("[FS] Setting superblock...\n");
    printk("     magic : 0x%x\n", sb.magic);
    printk("     num blocks : %u (%u sectors), start sector : %u\n",
           sb.fs_total_blocks, sb.fs_total_blocks * FS_SECTOR_PER_BLOCK, sb.fs_start_sector);
    printk("     block map offset : %u (%u blocks)\n", sb.bmap_offset, sb.bmap_blocks);
    printk("     inode map offset : %u (%u blocks)\n", sb.imap_offset, sb.imap_blocks);
    printk("     inode table offset : %u (%u blocks)\n", sb.itable_offset, sb.itable_blocks);
    printk("     data offset : %u (%u blocks)\n", sb.data_offset, sb.data_blocks);
    printk("     backup superblock : %u (1 block)\n", sb.backup_sb_offset);
    printk("     inode entry size : %uB, dir entry size : %uB\n", sb.inode_size, sb.dentry_size);

    /* 2. 初始化 block bitmap（4 块，每块管理 32,768 个块） */
    printk("[FS] Setting block-map...\n");
    /* 2.1 第 0 块（磁盘块 1）：标记元数据区 [0, 517] 与根目录数据块 518 */
    memset(block_buf, 0, FS_BLOCK_SIZE);
    for (uint32_t b = 0; b <= FS_DATA_OFFSET; b++) {
        bitmap_set(block_buf, b);
    }
    fs_write_block(FS_BMAP_OFFSET + 0, block_buf);

    /* 2.2 第 1、2 块（磁盘块 2、3）：全空闲，整块写 0 */
    memset(block_buf, 0, FS_BLOCK_SIZE);
    for (uint32_t i = 1; i < FS_BMAP_BLOCKS - 1; i++) {
        fs_write_block(FS_BMAP_OFFSET + i, block_buf);
    }

    /* 2.3 第 3 块（磁盘块 4）：仅标记末尾备份 superblock（取块内相对 bit 序号） */
    memset(block_buf, 0, FS_BLOCK_SIZE);
    bitmap_set(block_buf, FS_BACKUP_SB_OFFSET % bits_per_block);
    fs_write_block(FS_BMAP_OFFSET + FS_BMAP_BLOCKS - 1, block_buf);

    /* 3. 初始化 inode bitmap（磁盘块 5）：仅标记根目录 inode #0 已用 */
    printk("[FS] Setting inode-map...\n");
    memset(block_buf, 0, FS_BLOCK_SIZE);
    bitmap_set(block_buf, FS_ROOT_INO);
    fs_write_block(FS_IMAP_OFFSET, block_buf);

    /* 4. 初始化 inode table（磁盘块 6 ~ 517）：首块写入根目录 inode #0，其余清零 */
    printk("[FS] Setting inode...\n");
    inode_t root_inode;
    memset(&root_inode, 0, sizeof(root_inode));
    root_inode.ino = FS_ROOT_INO;
    root_inode.type = INODE_DIR;
    root_inode.nlinks = 2;
    root_inode.allocated_blocks = 1;
    root_inode.size = 2 * sizeof(dentry_t);
    root_inode.direct[0] = FS_DATA_OFFSET;

    memset(block_buf, 0, FS_BLOCK_SIZE);
    memcpy(block_buf, (const uint8_t *)&root_inode, sizeof(root_inode));
    fs_write_block(FS_ITABLE_OFFSET, block_buf);

    memset(block_buf, 0, FS_BLOCK_SIZE);
    for (uint32_t i = 1; i < FS_ITABLE_BLOCKS; i++) {
        fs_write_block(FS_ITABLE_OFFSET + i, block_buf);
    }

    /* 5. 初始化根目录数据块（磁盘块 518）：写入 "." 和 ".." 目录项 */
    memset(block_buf, 0, FS_BLOCK_SIZE);
    dentry_t *entries = (dentry_t *)block_buf;
    strcpy(entries[0].name, ".");
    entries[0].ino = FS_ROOT_INO;
    entries[0].type = INODE_DIR;
    entries[0].valid = 1;

    strcpy(entries[1].name, "..");
    entries[1].ino = FS_ROOT_INO;
    entries[1].type = INODE_DIR;
    entries[1].valid = 1;
    fs_write_block(FS_DATA_OFFSET, block_buf);

    /* 6. 最后落盘主/备 superblock，避免中途异常留下有魔数但元数据不全的脏盘 */
    memset(block_buf, 0, FS_BLOCK_SIZE);
    memcpy(block_buf, (const uint8_t *)&sb, sizeof(sb));
    fs_write_block(FS_SB_OFFSET, block_buf);
    fs_write_block(FS_BACKUP_SB_OFFSET, block_buf);

    cwd_ino = FS_ROOT_INO;
    fs_mounted = 1;
    printk("[FS] Initialize filesystem finished!\n");
    return 0;
}


int do_statfs(void)
{
    if (!fs_mounted) {
        printk("[FS] Error: filesystem is not mounted.\n");
        return -1;
    }

    superblock_t disk_sb;
    fs_read_block(FS_SB_OFFSET, block_buf);
    memcpy((uint8_t *)&disk_sb, block_buf, sizeof(superblock_t));
    if (disk_sb.magic != FS_MAGIC || disk_sb.check_sum != calc_sb_checksum(&disk_sb)) {
        printk("[FS] Error: invalid superblock on disk.\n");
        return -1;
    }

    printk("magic : 0x%x\n", disk_sb.magic);
    printk("used block : %u/%u (used sector : %u/%u), start sector : %u (0x%x)\n",
           disk_sb.used_blocks, disk_sb.fs_total_blocks,
           disk_sb.used_blocks * FS_SECTOR_PER_BLOCK,
           disk_sb.fs_total_blocks * FS_SECTOR_PER_BLOCK,
           disk_sb.fs_start_sector, disk_sb.fs_start_sector * 512U);
    printk("block map offset : %u, occupied block : %u\n",
           disk_sb.bmap_offset, disk_sb.bmap_blocks);
    printk("inode map offset : %u, occupied block : %u, used : %u/%u\n",
           disk_sb.imap_offset, disk_sb.imap_blocks,
           disk_sb.used_inodes, disk_sb.total_inodes);
    printk("inode table offset : %u, occupied block : %u\n",
           disk_sb.itable_offset, disk_sb.itable_blocks);
    printk("data offset : %u, occupied block : %u\n",
           disk_sb.data_offset, disk_sb.data_blocks);
    printk("backup superblock offset : %u, occupied block : 1\n",
           disk_sb.backup_sb_offset);
    printk("block size : %uB, inode entry size : %uB, dir entry size : %uB\n",
           disk_sb.block_size, disk_sb.inode_size, disk_sb.dentry_size);
    return 0;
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
