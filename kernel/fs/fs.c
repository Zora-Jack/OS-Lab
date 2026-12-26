#include <os/fs.h>
#include <os/kernel.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/time.h>
#include <printk.h>

#define BITS_PER_BLOCK (FS_BLOCK_SIZE * 8U)
#define MIN(a, b) ((a) < (b) ? (a) : (b))

static superblock_t sb;
static int fs_mounted = 0;
static uint32_t cwd_ino = 0;

static uint8_t block_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));
static uint8_t dir_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));
static fdesc_t fdesc_array[NUM_FDESCS];
static uint8_t data_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));
static uint8_t ind1_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));
static uint8_t ind2_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));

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

static void bitmap_clear(uint8_t *buf,uint32_t bit){
    buf[bit/8]&=((uint8_t)~(1U<<(bit%8)));
}

static int  bitmap_test(uint8_t *buf,uint32_t bit){
    return (buf[bit/8]>>(bit%8))&1U;
}

static uint32_t calc_sb_checksum(const superblock_t *s){
    const uint32_t *words = (const uint32_t*)s;
    uint32_t checksum = 0;
    for (int i=0;i<19;i++){
        checksum+=words[i];
    }
    return checksum^0xffffffff;
}

static void fs_sync_superblock(void){
    sb.check_sum = calc_sb_checksum(&sb);
    memset(block_buf,0,FS_BLOCK_SIZE);
    memcpy(block_buf,(const uint8_t*)&sb,sizeof(sb));
    fs_write_block(FS_SB_OFFSET,block_buf);
    fs_write_block(FS_BACKUP_SB_OFFSET,block_buf);
}

static uint32_t alloc_block(void)
{
    for (uint32_t block_num = 0; block_num < FS_BMAP_BLOCKS; block_num++) {
        uint32_t base = block_num * BITS_PER_BLOCK;
        uint32_t start = (base < FS_DATA_OFFSET) ? (FS_DATA_OFFSET - base) : 0;
        uint32_t end = (base + BITS_PER_BLOCK > FS_BACKUP_SB_OFFSET)
                           ? (FS_BACKUP_SB_OFFSET - base)
                           : BITS_PER_BLOCK;

        fs_read_block(FS_BMAP_OFFSET + block_num, block_buf);
        for (uint32_t bit = start; bit < end; bit++) {
            if (bitmap_test(block_buf, bit) == 0) {
                uint32_t b = base + bit;
                bitmap_set(block_buf, bit);
                fs_write_block(FS_BMAP_OFFSET + block_num, block_buf);
                memset(block_buf, 0, FS_BLOCK_SIZE);
                fs_write_block(b, block_buf);
                sb.used_blocks++;
                fs_sync_superblock();
                return b;
            }
        }
    }
    return 0;
}

static int free_block(uint32_t block_no)
{
    if (block_no < FS_DATA_OFFSET || block_no >= FS_BACKUP_SB_OFFSET) {
        return -1;
    }

    uint32_t bit = block_no % BITS_PER_BLOCK;
    uint32_t block_num = block_no / BITS_PER_BLOCK;
    fs_read_block(FS_BMAP_OFFSET + block_num, block_buf);
    if (bitmap_test(block_buf, bit) == 0) {
        return -1;
    }
    bitmap_clear(block_buf, bit);
    fs_write_block(FS_BMAP_OFFSET + block_num, block_buf);
    sb.used_blocks--;
    fs_sync_superblock();
    return 0;
}

static int read_inode(uint32_t ino, inode_t *out)
{
    if (ino >= FS_NUM_INODES) {
        return -1;
    }
    uint32_t block_num = ino / FS_INODES_PER_BLOCK;
    uint32_t block_offset = (ino % FS_INODES_PER_BLOCK) * FS_INODE_SIZE;
    fs_read_block(FS_ITABLE_OFFSET + block_num, block_buf);
    memcpy((uint8_t *)out, block_buf + block_offset, sizeof(inode_t));
    return 0;
}

static int write_inode(uint32_t ino, const inode_t *in)
{
    if (ino >= FS_NUM_INODES) {
        return -1;
    }
    uint32_t block_num = ino / FS_INODES_PER_BLOCK;
    uint32_t block_offset = (ino % FS_INODES_PER_BLOCK) * FS_INODE_SIZE;
    fs_read_block(FS_ITABLE_OFFSET + block_num, block_buf);
    memcpy(block_buf + block_offset, (const uint8_t *)in, sizeof(inode_t));
    fs_write_block(FS_ITABLE_OFFSET + block_num, block_buf);
    return 0;
}

static int alloc_inode(void)
{
    fs_read_block(FS_IMAP_OFFSET, block_buf);
    for (uint32_t ino = 1; ino < FS_NUM_INODES; ino++) {
        if (bitmap_test(block_buf, ino) == 0) {
            bitmap_set(block_buf, ino);
            fs_write_block(FS_IMAP_OFFSET, block_buf);
            sb.used_inodes++;
            fs_sync_superblock();
            return (int)ino;
        }
    }
    return -1;
}

static int free_inode(uint32_t ino)
{
    if (ino == FS_ROOT_INO || ino >= FS_NUM_INODES) {
        return -1;
    }
    fs_read_block(FS_IMAP_OFFSET, block_buf);
    if (bitmap_test(block_buf, ino) == 0) {
        return -1;
    }
    bitmap_clear(block_buf, ino);
    fs_write_block(FS_IMAP_OFFSET, block_buf);

    inode_t empty_inode;
    memset(&empty_inode, 0, sizeof(empty_inode));
    write_inode(ino, &empty_inode);

    sb.used_inodes--;
    fs_sync_superblock();
    return 0;
}

static void init_inode_times(inode_t *inode)
{
    inode->ctime = inode->mtime = inode->atime = get_ticks();
}

static uint32_t inode_get_block(inode_t *inode, uint32_t bidx, int create)
{
    const uint32_t ind1_limit = FS_DIRECT_BLOCKS + FS_PTRS_PER_BLOCK;
    const uint32_t ind2_limit = ind1_limit + FS_PTRS_PER_BLOCK * FS_PTRS_PER_BLOCK;

    if (bidx < FS_DIRECT_BLOCKS) {
        if (inode->direct[bidx] == 0 && create != 0) {
            uint32_t blk = alloc_block();
            if (blk == 0) {
                return 0;
            }
            inode->direct[bidx] = blk;
            inode->allocated_blocks++;
        }
        return inode->direct[bidx];
    }

    if (bidx >= ind2_limit) {
        return 0;
    }

    /* The leaf index is referenced either by the inode or by a double-indirect root. */
    bool two_levels = bidx >= ind1_limit;
    uint32_t *leaf = &inode->indirect1;
    uint32_t index = bidx - FS_DIRECT_BLOCKS;
    if (two_levels) {
        uint32_t rem = bidx - ind1_limit;
        if (inode->indirect2 != 0) {
            fs_read_block(inode->indirect2, ind1_buf);
        } else if (create) {
            memset(ind1_buf, 0, FS_BLOCK_SIZE);
        } else {
            return 0;
        }
        leaf = &((uint32_t *)ind1_buf)[rem / FS_PTRS_PER_BLOCK];
        index = rem % FS_PTRS_PER_BLOCK;
    }
    if (*leaf != 0) {
        fs_read_block(*leaf, ind2_buf);
    } else if (create) {
        memset(ind2_buf, 0, FS_BLOCK_SIZE);
    } else {
        return 0;
    }
    uint32_t *entries = (uint32_t *)ind2_buf;
    if (entries[index] != 0 || !create) {
        return entries[index];
    }

    /* Reserve the data block and all missing indexes before publishing any pointer. */
    bool new_leaf = *leaf == 0;
    bool new_root = two_levels && inode->indirect2 == 0;
    uint32_t needed = 1 + new_leaf + new_root;
    uint32_t blocks[3];
    for (uint32_t i = 0; i < needed; i++) {
        blocks[i] = alloc_block();
        if (blocks[i] == 0) {
            while (i > 0) {
                free_block(blocks[--i]);
            }
            return 0;
        }
    }
    if (new_leaf) {
        *leaf = blocks[1];
    }
    entries[index] = blocks[0];
    fs_write_block(*leaf, ind2_buf);
    if (two_levels && new_leaf) {
        if (new_root) {
            inode->indirect2 = blocks[2];
        }
        fs_write_block(inode->indirect2, ind1_buf);
    }
    inode->allocated_blocks += needed;
    return blocks[0];
}

static void inode_free_all_blocks(inode_t *inode){
    for (int i=0;i<FS_DIRECT_BLOCKS;i++){
        if (inode->direct[i]!=0){
            free_block(inode->direct[i]);
            inode->direct[i]=0;
        }
    }
    if (inode->indirect1!=0){
        fs_read_block(inode->indirect1,ind1_buf);
        uint32_t *ptrs1 = (uint32_t *)ind1_buf;
        for (int i=0;i<FS_PTRS_PER_BLOCK;i++){
            if (ptrs1[i]!=0){
                free_block(ptrs1[i]);
            }
        }
        free_block(inode->indirect1);
        inode->indirect1=0;
    }

    if (inode->indirect2!=0){
        fs_read_block(inode->indirect2,ind1_buf);
        uint32_t *ptrs1 = (uint32_t *)ind1_buf;
        for (int l1=0;l1<FS_PTRS_PER_BLOCK;l1++){
            if (ptrs1[l1]!=0){
                fs_read_block(ptrs1[l1],ind2_buf);
                uint32_t *ptrs2 = (uint32_t *)ind2_buf;
                for (int l2=0;l2<FS_PTRS_PER_BLOCK;l2++){
                    if (ptrs2[l2]!=0){
                        free_block(ptrs2[l2]);
                    }
                }
                free_block(ptrs1[l1]);
            }
        }
        free_block(inode->indirect2);
        inode->indirect2=0;
    }
    inode->allocated_blocks=0;
    inode->size=0;

}

static int dir_lookup(const inode_t *dir_inode,const char *name,dentry_t *out){
    for (int bidx=0;bidx<FS_DIRECT_BLOCKS;bidx++){
        if (dir_inode->direct[bidx]!=0){
            fs_read_block(dir_inode->direct[bidx],dir_buf);
            dentry_t *entries = (dentry_t *)dir_buf;
            for (int i=0;i<FS_DENTRIES_PER_BLOCK;i++){
                if (entries[i].valid==1 && strcmp(entries[i].name,name)==0){
                    memcpy((uint8_t *)out,(const uint8_t *)&entries[i],sizeof(dentry_t));
                    return 0;
                }
            }
        }
    }
    return -1;
}

static int dir_add_entry(inode_t *dir_inode, const char *name, uint32_t child_ino,
                         uint16_t type)
{
    if (strlen(name) >= FS_MAX_NAME_LEN) {
        return -1;
    }
    for (uint32_t bidx = 0; bidx < FS_DIRECT_BLOCKS; bidx++) {
        uint32_t blk = dir_inode->direct[bidx];
        if (blk != 0) {
            fs_read_block(blk, dir_buf);
        } else {
            blk = inode_get_block(dir_inode, bidx, 1);
            if (blk == 0) {
                return -1;  /* Allocation failed. Block zero is the superblock. */
            }
            memset(dir_buf, 0, FS_BLOCK_SIZE);
        }

        dentry_t *entries = (dentry_t *)dir_buf;
        for (uint32_t i = 0; i < FS_DENTRIES_PER_BLOCK; i++) {
            if (entries[i].valid) {
                continue;
            }
            entries[i].valid = 1;
            strcpy(entries[i].name, name);
            entries[i].ino = child_ino;
            entries[i].type = type;
            dir_inode->size += sizeof(dentry_t);
            if (type == INODE_DIR) {
                dir_inode->nlinks++;  /* Child's ".." entry. */
            }
            dir_inode->mtime = get_ticks();
            fs_write_block(blk, dir_buf);
            return write_inode(dir_inode->ino, dir_inode);
        }
    }
    return -1;
}

static int dir_remove_entry(inode_t *dir_inode, const char *name)
{
    for (uint32_t bidx = 0; bidx < FS_DIRECT_BLOCKS; bidx++) {
        uint32_t blk = dir_inode->direct[bidx];
        if (!blk) {
            continue;
        }
        fs_read_block(blk, dir_buf);
        dentry_t *entries = (dentry_t *)dir_buf;
        dentry_t *match = NULL;
        uint32_t used = 0;
        for (uint32_t i = 0; i < FS_DENTRIES_PER_BLOCK; i++) {
            if (entries[i].valid) {
                used++;
                if (strcmp(entries[i].name, name) == 0) {
                    match = &entries[i];
                }
            }
        }
        if (!match) {
            continue;
        }
        if (match->type == INODE_DIR) {
            dir_inode->nlinks--;
        }
        dir_inode->size -= sizeof(dentry_t);
        dir_inode->mtime = get_ticks();
        if (used == 1 && bidx != 0) {
            /* Release an empty extension and keep directory block pointers dense. */
            for (uint32_t j = bidx + 1; j < FS_DIRECT_BLOCKS; j++) {
                dir_inode->direct[j - 1] = dir_inode->direct[j];
            }
            dir_inode->direct[FS_DIRECT_BLOCKS - 1] = 0;
            dir_inode->allocated_blocks--;
            write_inode(dir_inode->ino, dir_inode);
            return free_block(blk);
        }
        match->valid = 0;
        fs_write_block(blk, dir_buf);
        return write_inode(dir_inode->ino, dir_inode);
    }
    return -1;
}

static int path_lookup(const char *path, uint32_t *out_ino)
{
    if (path == NULL || path[0] == '\0' || out_ino == NULL) {
        return -1;
    }

    uint32_t cur_ino = (path[0] == '/') ? FS_ROOT_INO : cwd_ino;
    const char *p = path;

    while (*p != '\0') {
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }

        char comp[FS_MAX_NAME_LEN];
        uint32_t len = 0;
        while (*p != '\0' && *p != '/') {
            if (len >= FS_MAX_NAME_LEN - 1) {
                return -1;
            }
            comp[len++] = *p++;
        }
        comp[len] = '\0';

        inode_t cur_inode;
        if (read_inode(cur_ino, &cur_inode) < 0 || cur_inode.type != INODE_DIR) {
            return -1;
        }

        dentry_t ent;
        if (dir_lookup(&cur_inode, comp, &ent) < 0) {
            return -1;
        }
        cur_ino = ent.ino;
    }

    *out_ino = cur_ino;
    return 0;
}

static int path_resolve_parent(const char *path, uint32_t *parent_ino, char *leaf_name)
{
    if (path == NULL || path[0] == '\0' || parent_ino == NULL || leaf_name == NULL) {
        return -1;
    }

    int len = strlen(path);
    while (len > 0 && path[len - 1] == '/') {
        len--;
    }
    if (len == 0) {
        return -1;
    }

    int slash = len - 1;
    while (slash >= 0 && path[slash] != '/') {
        slash--;
    }

    int leaf_len = len - (slash + 1);
    if (leaf_len <= 0 || leaf_len >= (int)FS_MAX_NAME_LEN) {
        return -1;
    }
    memcpy((uint8_t *)leaf_name, (const uint8_t *)(path + slash + 1), (uint32_t)leaf_len);
    leaf_name[leaf_len] = '\0';

    if (slash < 0) {
        *parent_ino = cwd_ino;
    } else if (slash == 0) {
        *parent_ino = FS_ROOT_INO;
    } else {
        char parent_path[256];
        if (slash >= (int)sizeof(parent_path)) {
            return -1;
        }
        memcpy((uint8_t *)parent_path, (const uint8_t *)path, (uint32_t)slash);
        parent_path[slash] = '\0';
        if (path_lookup(parent_path, parent_ino) < 0) {
            return -1;
        }
    }

    inode_t p_inode;
    if (read_inode(*parent_ino, &p_inode) < 0 || p_inode.type != INODE_DIR) {
        return -1;
    }
    return 0;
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
    memset(fdesc_array, 0, sizeof(fdesc_array));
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
    init_inode_times(&root_inode);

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

    memset(fdesc_array, 0, sizeof(fdesc_array));
    cwd_ino = FS_ROOT_INO;
    fs_mounted = 1;
    printk("[FS] Initialize filesystem finished!\n");
    return 0;
}


long do_statfs(int usage_only)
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

    /* One RV64 result gives callers both counters from the same snapshot. */
    if (usage_only == 1) {
        return ((uint64_t)disk_sb.used_blocks << 32) | disk_sb.used_inodes;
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

static void ls_print_entry(const dentry_t *ent, int option)
{
    if (option == 0) {
        printk("%s  ", ent->name);
        return;
    }

    inode_t child;
    if (read_inode(ent->ino, &child) < 0) {
        return;
    }
    char type_ch = (child.type == INODE_DIR) ? 'd' : '-';
    printk("%c  ino:%u  links:%u  size:%lu  %s\n",
           type_ch, child.ino, child.nlinks, child.size, ent->name);
}

int do_cd(char *path)
{
    if (!fs_mounted) {
        return -1;
    }

    uint32_t target_ino;
    if (path_lookup(path, &target_ino) < 0) {
        return -1;
    }

    inode_t target;
    if (read_inode(target_ino, &target) < 0 || target.type != INODE_DIR) {
        return -1;
    }

    cwd_ino = target_ino;
    return 0;
}

int do_mkdir(char *path)
{
    if (!fs_mounted) {
        return -1;
    }

    uint32_t parent_ino;
    char leaf_name[FS_MAX_NAME_LEN];
    if (path_resolve_parent(path, &parent_ino, leaf_name) < 0) {
        return -1;
    }
    if (strcmp(leaf_name, ".") == 0 || strcmp(leaf_name, "..") == 0) {
        return -1;
    }

    inode_t parent;
    if (read_inode(parent_ino, &parent) < 0 || parent.type != INODE_DIR) {
        return -1;
    }

    dentry_t tmp;
    if (dir_lookup(&parent, leaf_name, &tmp) == 0) {
        return -1;
    }

    int alloc_res = alloc_inode();
    if (alloc_res < 0) {
        return -1;
    }
    uint32_t new_ino = (uint32_t)alloc_res;

    uint32_t new_blk = alloc_block();
    if (new_blk == 0) {
        free_inode(new_ino);
        return -1;
    }

    inode_t new_inode;
    memset(&new_inode, 0, sizeof(new_inode));
    new_inode.ino = new_ino;
    new_inode.type = INODE_DIR;
    new_inode.nlinks = 2;
    new_inode.allocated_blocks = 1;
    new_inode.size = 2 * sizeof(dentry_t);
    new_inode.direct[0] = new_blk;
    init_inode_times(&new_inode);
    write_inode(new_ino, &new_inode);

    memset(dir_buf, 0, FS_BLOCK_SIZE);
    dentry_t *entries = (dentry_t *)dir_buf;
    strcpy(entries[0].name, ".");
    entries[0].ino = new_ino;
    entries[0].type = INODE_DIR;
    entries[0].valid = 1;

    strcpy(entries[1].name, "..");
    entries[1].ino = parent_ino;
    entries[1].type = INODE_DIR;
    entries[1].valid = 1;
    fs_write_block(new_blk, dir_buf);

    if (dir_add_entry(&parent, leaf_name, new_ino, INODE_DIR) < 0) {
        free_block(new_blk);
        free_inode(new_ino);
        return -1;
    }

    return 0;
}

int do_rmdir(char *path)
{
    if (!fs_mounted) {
        return -1;
    }

    uint32_t parent_ino;
    char leaf_name[FS_MAX_NAME_LEN];
    if (path_resolve_parent(path, &parent_ino, leaf_name) < 0) {
        return -1;
    }
    if (strcmp(leaf_name, ".") == 0 || strcmp(leaf_name, "..") == 0) {
        return -1;
    }

    inode_t parent;
    if (read_inode(parent_ino, &parent) < 0 || parent.type != INODE_DIR) {
        return -1;
    }

    dentry_t child_d;
    if (dir_lookup(&parent, leaf_name, &child_d) < 0) {
        return -1;
    }

    uint32_t target_ino = child_d.ino;
    if (target_ino == FS_ROOT_INO || target_ino == cwd_ino) {
        return -1;
    }

    inode_t child;
    if (read_inode(target_ino, &child) < 0 || child.type != INODE_DIR) {
        return -1;
    }

    for (uint32_t bidx = 0; bidx < FS_DIRECT_BLOCKS; bidx++) {
        if (child.direct[bidx] == 0) {
            continue;
        }
        fs_read_block(child.direct[bidx], dir_buf);
        dentry_t *entries = (dentry_t *)dir_buf;
        for (uint32_t i = 0; i < FS_DENTRIES_PER_BLOCK; i++) {
            if (entries[i].valid == 0) {
                continue;
            }
            if (strcmp(entries[i].name, ".") != 0 &&
                strcmp(entries[i].name, "..") != 0) {
                return -1;
            }
        }
    }

    if (dir_remove_entry(&parent, leaf_name) < 0) {
        return -1;
    }

    for (uint32_t bidx = 0; bidx < FS_DIRECT_BLOCKS; bidx++) {
        if (child.direct[bidx] != 0) {
            free_block(child.direct[bidx]);
        }
    }
    free_inode(target_ino);
    return 0;
}

int do_ls(char *path, int option)
{
    if (!fs_mounted) {
        return -1;
    }

    uint32_t target_ino;
    if (path == NULL || path[0] == '\0') {
        target_ino = cwd_ino;
    } else if (path_lookup(path, &target_ino) < 0) {
        return -1;
    }

    inode_t target;
    if (read_inode(target_ino, &target) < 0) {
        return -1;
    }

    if (target.type == INODE_FILE) {
        if (option == 0) {
            printk("%s\n", path);
        } else {
            printk("-  ino:%u  links:%u  size:%lu  %s\n",
                   target.ino, target.nlinks, target.size, path);
        }
        return 0;
    }

    for (uint32_t bidx = 0; bidx < FS_DIRECT_BLOCKS; bidx++) {
        if (target.direct[bidx] == 0) {
            continue;
        }
        fs_read_block(target.direct[bidx], dir_buf);
        dentry_t *entries = (dentry_t *)dir_buf;
        for (uint32_t i = 0; i < FS_DENTRIES_PER_BLOCK; i++) {
            if (entries[i].valid == 0) {
                continue;
            }
            ls_print_entry(&entries[i], option);
        }
    }

    if (option == 0) {
        printk("\n");
    }
    return 0;
}

int do_touch(char *path)
{
    if (!fs_mounted) {
        return -1;
    }

    uint32_t parent_ino;
    char leaf_name[FS_MAX_NAME_LEN];
    if (path_resolve_parent(path, &parent_ino, leaf_name) < 0) {
        return -1;
    }
    if (strcmp(leaf_name, ".") == 0 || strcmp(leaf_name, "..") == 0) {
        return -1;
    }

    inode_t parent;
    if (read_inode(parent_ino, &parent) < 0 || parent.type != INODE_DIR) {
        return -1;
    }

    dentry_t tmp;
    if (dir_lookup(&parent, leaf_name, &tmp) == 0) {
        return -1;
    }

    int alloc_res = alloc_inode();
    if (alloc_res < 0) {
        return -1;
    }
    uint32_t new_ino = (uint32_t)alloc_res;

    inode_t new_inode;
    memset(&new_inode, 0, sizeof(new_inode));
    new_inode.ino = new_ino;
    new_inode.type = INODE_FILE;
    new_inode.nlinks = 1;
    new_inode.allocated_blocks = 0;
    new_inode.size = 0;
    init_inode_times(&new_inode);
    write_inode(new_ino, &new_inode);

    if (dir_add_entry(&parent, leaf_name, new_ino, INODE_FILE) < 0) {
        free_inode(new_ino);
        return -1;
    }

    return 0;
}

int do_cat(char *path)
{
    if (!fs_mounted) {
        return -1;
    }

    uint32_t target_ino;
    if (path_lookup(path, &target_ino) < 0) {
        return -1;
    }

    inode_t target;
    if (read_inode(target_ino, &target) < 0 || target.type != INODE_FILE) {
        return -1;
    }

    uint64_t remain = target.size;
    uint32_t bidx = 0;
    while (remain > 0) {
        uint32_t chunk = (remain > FS_BLOCK_SIZE) ? FS_BLOCK_SIZE : (uint32_t)remain;
        uint32_t blk = inode_get_block(&target, bidx, 0);
        if (blk != 0) {
            fs_read_block(blk, data_buf);
            for (uint32_t i = 0; i < chunk; i++) {
                printk("%c", data_buf[i]);
            }
        }
        remain -= chunk;
        bidx++;
    }
    return 0;
}

/* Threads in a process share its descriptors. The kernel lock protects the table. */
static fdesc_t *owned_fd(int fd, pid_t pid)
{
    if (!fs_mounted || fd < 0 || fd >= (int)NUM_FDESCS) {
        return NULL;
    }
    fdesc_t *file = &fdesc_array[fd];
    return file->valid && file->owner_pid == pid ? file : NULL;
}

int do_fopen(char *path, int mode)
{
    if (!fs_mounted) {
        return -1;
    }
    if (mode != O_RDONLY && mode != O_WRONLY && mode != O_RDWR) {
        return -1;
    }

    uint32_t target_ino;
    if (path_lookup(path, &target_ino) < 0) {
        return -1;
    }

    inode_t target;
    if (read_inode(target_ino, &target) < 0 || target.type != INODE_FILE) {
        return -1;
    }

    for (int i = 0; i < (int)NUM_FDESCS; i++) {
        fdesc_t *fdesc = &fdesc_array[i];
        if (fdesc->valid == 0) {
            *fdesc = (fdesc_t){
                .ino = target_ino,
                .mode = (uint16_t)mode,
                .valid = 1,
                .owner_pid = do_getpid(),
            };
            return i;
        }
    }
    return -1;
}

int do_fread(int fd, char *buff, int length)
{
    fdesc_t *fdesc = owned_fd(fd, do_getpid());
    if (!fdesc || fdesc->mode == O_WRONLY || length < 0 || (!buff && length)) {
        return -1;
    }
    if (length == 0) {
        return 0;
    }

    inode_t inode;
    if (read_inode(fdesc->ino, &inode) < 0) {
        return -1;
    }
    if (fdesc->r_pos >= inode.size) {
        return 0;
    }

    uint64_t avail = inode.size - fdesc->r_pos;
    if ((uint64_t)length > avail) {
        length = (int)avail;
    }

    int sum = 0;
    while (length > 0) {
        uint32_t bidx = (uint32_t)(fdesc->r_pos / FS_BLOCK_SIZE);
        uint32_t off = (uint32_t)(fdesc->r_pos % FS_BLOCK_SIZE);
        int chunk = MIN(length, (int)(FS_BLOCK_SIZE - off));
        uint32_t blk = inode_get_block(&inode, bidx, 0);
        if (blk == 0) {
            memset(buff + sum, 0, (uint32_t)chunk);
        } else {
            fs_read_block(blk, data_buf);
            memcpy((uint8_t *)(buff + sum), data_buf + off, (uint32_t)chunk);
        }
        fdesc->r_pos += (uint64_t)chunk;
        sum += chunk;
        length -= chunk;
    }

    fdesc->cur_pos = fdesc->r_pos;
    return sum;
}

int do_fwrite(int fd, char *buff, int length)
{
    fdesc_t *fdesc = owned_fd(fd, do_getpid());
    if (!fdesc || fdesc->mode == O_RDONLY || length < 0 || (!buff && length)) {
        return -1;
    }
    if (length == 0) {
        return 0;
    }
    /* A successful write must leave an offset representable by sys_lseek. */
    if (fdesc->w_pos >= INT32_MAX) {
        return -1;
    }
    length = MIN(length, (int)(INT32_MAX - fdesc->w_pos));

    inode_t inode;
    if (read_inode(fdesc->ino, &inode) < 0) {
        return -1;
    }

    int sum = 0;
    while (length > 0) {
        uint32_t bidx = (uint32_t)(fdesc->w_pos / FS_BLOCK_SIZE);
        uint32_t off = (uint32_t)(fdesc->w_pos % FS_BLOCK_SIZE);
        int chunk = MIN(length, (int)(FS_BLOCK_SIZE - off));
        uint32_t blk = inode_get_block(&inode, bidx, 1);
        if (blk == 0) {
            break;
        }
        if (off != 0 || chunk < (int)FS_BLOCK_SIZE) {
            fs_read_block(blk, data_buf);
        }
        memcpy(data_buf + off, (const uint8_t *)(buff + sum), (uint32_t)chunk);
        fs_write_block(blk, data_buf);
        fdesc->w_pos += (uint64_t)chunk;
        sum += chunk;
        length -= chunk;
    }

    if (sum == 0) {
        return -1;
    }
    fdesc->cur_pos = fdesc->w_pos;
    if (fdesc->w_pos > inode.size) {
        inode.size = fdesc->w_pos;
    }
    inode.mtime = get_ticks();
    write_inode(fdesc->ino, &inode);

    return sum;
}

static int reclaim_file(inode_t *inode)
{
    inode_free_all_blocks(inode);
    return free_inode(inode->ino);
}

/* Called after checking ownership, including when a different process calls kill. */
static int close_fd_internal(fdesc_t *file)
{
    file->valid = 0;
    if (!file->unlinked) {
        return 0;
    }

    /* An open in any process keeps the unlinked inode alive. */
    for (int i = 0; i < (int)NUM_FDESCS; i++) {
        if (fdesc_array[i].valid && fdesc_array[i].ino == file->ino) {
            return 0;
        }
    }

    /* An existing fd may have extended the file since unlink. */
    inode_t inode;
    if (read_inode(file->ino, &inode) < 0 || inode.type != INODE_FILE ||
        inode.nlinks != 0) {
        return -1;
    }
    return reclaim_file(&inode);
}

int do_fclose(int fd)
{
    fdesc_t *file = owned_fd(fd, do_getpid());
    return file ? close_fd_internal(file) : -1;
}

void fs_close_all_for_process(pid_t pid)
{
    for (int i = 0; i < (int)NUM_FDESCS; i++) {
        fdesc_t *file = owned_fd(i, pid);
        if (file && close_fd_internal(file) < 0) {
            printk("[FS] Failed to reclaim inode %u on exit of pid %d\n", file->ino, pid);
        }
    }
}

int do_ln(char *src_path, char *dst_path)
{
    if (!fs_mounted) {
        return -1;
    }

    uint32_t src_ino;
    uint32_t dst_parent_ino;
    char leaf_name[FS_MAX_NAME_LEN];
    inode_t src_inode;
    inode_t dst_parent;

    if (path_lookup(src_path, &src_ino) < 0) {
        return -1;
    }
    if (read_inode(src_ino, &src_inode) < 0 || src_inode.type != INODE_FILE) {
        return -1;
    }
    if (path_resolve_parent(dst_path, &dst_parent_ino, leaf_name) < 0) {
        return -1;
    }
    if (strcmp(leaf_name, ".") == 0 || strcmp(leaf_name, "..") == 0) {
        return -1;
    }
    if (read_inode(dst_parent_ino, &dst_parent) < 0 || dst_parent.type != INODE_DIR) {
        return -1;
    }
    dentry_t tmp;
    if (dir_lookup(&dst_parent, leaf_name, &tmp) == 0) {
        return -1;
    }
    if (dir_add_entry(&dst_parent, leaf_name, src_ino, INODE_FILE) < 0) {
        return -1;
    }
    src_inode.nlinks++;
    write_inode(src_ino, &src_inode);
    return 0;
}

int do_rm(char *path)
{
    if (!fs_mounted) {
        return -1;
    }

    uint32_t parent_ino;
    char leaf_name[FS_MAX_NAME_LEN];
    if (path_resolve_parent(path, &parent_ino, leaf_name) < 0) {
        return -1;
    }
    if (strcmp(leaf_name, ".") == 0 || strcmp(leaf_name, "..") == 0) {
        return -1;
    }

    inode_t parent;
    if (read_inode(parent_ino, &parent) < 0 || parent.type != INODE_DIR) {
        return -1;
    }

    dentry_t child_d;
    if (dir_lookup(&parent, leaf_name, &child_d) < 0) {
        return -1;
    }

    uint32_t target_ino = child_d.ino;
    if (target_ino == FS_ROOT_INO || target_ino == cwd_ino) {
        return -1;
    }

    inode_t child;
    if (read_inode(target_ino, &child) < 0 || child.type != INODE_FILE || !child.nlinks) {
        return -1;
    }

    if (dir_remove_entry(&parent, leaf_name) < 0) {
        return -1;
    }
    child.nlinks--;
    if (child.nlinks == 0) {
        /* The name is gone. Keep the blocks until the last open fd closes. */
        bool open = false;
        for (int i = 0; i < (int)NUM_FDESCS; i++) {
            fdesc_t *file = &fdesc_array[i];
            if (file->valid && file->ino == target_ino) {
                file->unlinked = true;
                open = true;
            }
        }
        if (!open) {
            return reclaim_file(&child);
        }
    }
    return write_inode(target_ino, &child);
}

int do_lseek(int fd, int offset, int whence)
{
    fdesc_t *fdesc = owned_fd(fd, do_getpid());
    if (!fdesc) {
        return -1;
    }
    int64_t new_pos = offset;
    switch (whence) {
    case SEEK_SET:
        break;
    case SEEK_CUR:
        new_pos += (int64_t)fdesc->cur_pos;
        break;
    case SEEK_END: {
        inode_t target;
        if (read_inode(fdesc->ino, &target) < 0) {
            return -1;
        }
        new_pos += (int64_t)target.size;
        break;
    }
    default:
        return -1;
    }
    if (new_pos < 0 || new_pos > INT32_MAX) {
        return -1;
    }
    fdesc->r_pos = fdesc->w_pos = fdesc->cur_pos = (uint64_t)new_pos;
    return (int)new_pos;
}
