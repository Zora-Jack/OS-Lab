#include <os/fs.h>
#include <os/kernel.h>
#include <os/sched.h>
#include <os/string.h>
#include <os/time.h>
#include <os/mm.h>
#include <printk.h>
#include "dcache.h"

#define BITS_PER_BLOCK (FS_BLOCK_SIZE * 8U)
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define FS_CACHE_PAGES 2048U

_Static_assert(FS_BLOCK_SIZE == PAGE_SIZE,
               "FS block size must equal page size");

_Static_assert(FS_CACHE_PAGES <= UINT16_MAX,
               "Cache slot must fit into uint16_t");


typedef struct fs_cache_entry
{
    uint32_t block_no;
    uint16_t valid;
    uint16_t dirty;
}fs_cache_entry_t;

typedef struct fs_cache_pool
{
    uint8_t data[FS_CACHE_PAGES][FS_BLOCK_SIZE];
    /* 文件系统块号 -> 缓存槽位编号 + 1 */
    uint16_t block_to_slot[FS_TOTAL_BLOCKS];
    /* 缓存页描述符 */
    fs_cache_entry_t entries[FS_CACHE_PAGES];
}fs_cache_pool_t;

static superblock_t sb;
static int fs_mounted = 0;
static fs_cache_pool_t *cache_pool = NULL;
static uint32_t cache_used = 0;

cache_policy_t page_cache_policy = CACHE_WRITE_BACK;
uint32_t write_back_freq = DEFAULT_WRITE_BACK_FREQ;
static uint64_t dirty_since;

/* Page cache statistics */
static uint64_t cache_read_hits = 0;
static uint64_t cache_read_misses = 0;
static uint64_t cache_write_hits = 0;
static uint64_t cache_write_misses = 0;

static uint64_t disk_read_count = 0;
static uint64_t disk_write_count = 0;
static uint64_t cache_writeback_count = 0;

static uint8_t block_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));
static uint8_t dir_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));
/* Keep the current directory's index separate from inode_get_block's scratch pages. */
static uint32_t dir_index_buf[FS_PTRS_PER_BLOCK] __attribute__((aligned(4096)));
static fdesc_t fdesc_array[NUM_FDESCS];
static uint8_t data_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));
static uint8_t ind1_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));
static uint8_t ind2_buf[FS_BLOCK_SIZE] __attribute__((aligned(4096)));

static int disk_read_block(uint32_t block_no,void *buf){
    if (block_no >= FS_TOTAL_BLOCKS || buf==NULL){
        return -1;
    }
    uint32_t sector = FS_START_SECTOR + block_no*FS_SECTOR_PER_BLOCK;
    disk_read_count++;
    int ret = bios_sd_read((unsigned)kva2pa((uintptr_t)buf),FS_SECTOR_PER_BLOCK,sector);
    if (ret != 0) {
        printk("[FS] SD read failed: block=%u sector=%u rc=%d\n", block_no, sector, ret);
        return -1;
    }
    return 0;
}

static int disk_write_block(uint32_t block_no,const void *buf){
    if (block_no >= FS_TOTAL_BLOCKS || buf==NULL){
        return -1;
    }
    uint32_t sector = FS_START_SECTOR + block_no*FS_SECTOR_PER_BLOCK;
    disk_write_count++;
    int ret = bios_sd_write((unsigned)kva2pa((uintptr_t)buf),FS_SECTOR_PER_BLOCK,sector);
    if (ret != 0) {
        printk("[FS] SD write failed: block=%u sector=%u rc=%d\n", block_no, sector, ret);
        return -1;
    }
    return 0;
}

/* A new measurement window must not discard cached blocks. */
static void fs_cache_reset_stats(void)
{
    dcache_reset_stats();
    cache_read_hits = 0;
    cache_read_misses = 0;
    cache_write_hits = 0;
    cache_write_misses = 0;
    disk_read_count = 0;
    disk_write_count = 0;
    cache_writeback_count = 0;
}

/* Dirty pages are live state, independent of the statistics window. */
static uint32_t fs_cache_dirty_count(void)
{
    uint32_t dirty = 0;
    for (uint32_t i = 0; i < cache_used; i++) {
        const fs_cache_entry_t *entry = &cache_pool->entries[i];
        if (entry->valid && entry->dirty) {
            dirty++;
        }
    }
    return dirty;
}

static uint64_t cache_hit_rate(uint64_t hits, uint64_t misses)
{
    uint64_t total = hits + misses;
    return total ? hits * 100 / total : 0;
}

static void fs_cache_print_stats(void)
{
    printk("[CACHE] pages=%u/%u hits=%lu misses=%lu hit_rate=%lu%%\n",
           cache_used, FS_CACHE_PAGES, cache_read_hits, cache_read_misses,
           cache_hit_rate(cache_read_hits, cache_read_misses));
    printk("[CACHE] disk reads=%lu writes=%lu\n", disk_read_count, disk_write_count);
    printk("[CACHE] write hits=%lu misses=%lu hit_rate=%lu%%\n",
           cache_write_hits, cache_write_misses,
           cache_hit_rate(cache_write_hits, cache_write_misses));
    printk("[CACHE] policy=%s dirty=%u writebacks=%lu freq=%us\n",
           page_cache_policy == CACHE_WRITE_BACK ? "write back" : "write through",
           fs_cache_dirty_count(), cache_writeback_count, write_back_freq);
    dcache_print_stats();
}

static void fs_cache_reset(void)
{
    if (cache_pool == NULL){
        return;
    }

    memset(cache_pool->block_to_slot, 0,
           sizeof(cache_pool->block_to_slot));

    memset(cache_pool->entries, 0,
           sizeof(cache_pool->entries));

    cache_used = 0;
    dirty_since = 0;
    fs_cache_reset_stats();
}

static int fs_cache_init(void)
{
    /* 避免重复申请缓存池 */
    if (cache_pool != NULL){
        return 0;
    }

    uint32_t pages =
        (sizeof(fs_cache_pool_t) + PAGE_SIZE - 1)
        / PAGE_SIZE;

    ptr_t base = allocKernelPage((int)pages);

    if (base == 0){
        printk("[CACHE] Failed to allocate cache pool.\n");
        return -1;
    }

    cache_pool = (fs_cache_pool_t *)base;

    fs_cache_reset();
    dcache_init();

    printk("[CACHE] Page cache initialized.\n");

    printk("[CACHE] Pool base: 0x%lx\n",
           (unsigned long)base);

    printk("[CACHE] Cache pages: %u\n",
           FS_CACHE_PAGES);

    printk("[CACHE] Allocated pages: %u\n",
           pages);

    return 0;
}


static int fs_cache_lookup(uint32_t block_no)
{
    if (cache_pool == NULL ||
        block_no >= FS_TOTAL_BLOCKS){

        return -1;
    }

    uint16_t value =
        cache_pool->block_to_slot[block_no];

    if (value == 0){
        return -1;
    }

    uint32_t slot = value - 1;

    if (slot >= FS_CACHE_PAGES){
        return -1;
    }

    fs_cache_entry_t *entry =
        &cache_pool->entries[slot];

    if (!entry->valid ||
        entry->block_no != block_no){

        return -1;
    }

    return (int)slot;
}

static int fs_cache_insert(uint32_t block_no,
                           const uint8_t *data)
{
    if (cache_pool == NULL ||
        data == NULL ||
        block_no >= FS_TOTAL_BLOCKS){

        return -1;
    }

    /* 避免同一个磁盘块重复占用缓存页 */
    int existing = fs_cache_lookup(block_no);

    if (existing >= 0){
        return existing;
    }

    /* 当前阶段不实现缓存替换 */
    if (cache_used >= FS_CACHE_PAGES){
        return -1;
    }

    uint32_t slot = cache_used;

    fs_cache_entry_t *entry =
        &cache_pool->entries[slot];

    /* 先复制完整的数据块 */
    memcpy(cache_pool->data[slot],
           data,
           FS_BLOCK_SIZE);

    /* 再初始化描述符 */
    entry->block_no = block_no;
    entry->dirty = 0;
    entry->valid = 1;

    /* 最后建立索引 */
    cache_pool->block_to_slot[block_no] =
        (uint16_t)(slot + 1);

    cache_used++;

    return (int)slot;
}

static int fs_cache_flush_slot(uint32_t slot){
    if (cache_pool == NULL || slot >= cache_used){
        return -1;
    }

    fs_cache_entry_t *entry = &cache_pool->entries[slot];

    if (!entry->valid || !entry->dirty){
        return 0;
    }

    if (disk_write_block(entry->block_no,cache_pool->data[slot])<0){
        printk("[CACHE] Flush failed: slot=%u block=%u\n",
               slot, entry->block_no);

        return -1;
    }
    entry->dirty = 0;
    cache_writeback_count++;
    return 0;
}

/* Called with the kernel lock held. Only the first dirty write starts the clock. */
bool fs_writeback_due(void)
{
    return fs_mounted && page_cache_policy == CACHE_WRITE_BACK && dirty_since &&
           time_base && get_ticks() - dirty_since >= time_base * write_back_freq;
}

/* 写回全部脏页，最后写回主备超级块 */
int fs_cache_flush_all(void)
{
    if (cache_pool == NULL){
        return -1;
    }
    /* On I/O failure keep dirty pages, but avoid retrying on every timer tick. */
    if (dirty_since) dirty_since = get_ticks();

    /* 第一阶段：普通块及其他元数据 */
    for (uint32_t i = 0; i < cache_used; i++){

        fs_cache_entry_t *entry =
            &cache_pool->entries[i];

        if (!entry->valid || !entry->dirty){
            continue;
        }

        if (entry->block_no == FS_SB_OFFSET ||
            entry->block_no == FS_BACKUP_SB_OFFSET){

            continue;
        }

        if (fs_cache_flush_slot(i) < 0){
            return -1;
        }
    }

    /* 第二阶段：备份超级块 */
    int slot = fs_cache_lookup(FS_BACKUP_SB_OFFSET);

    if (slot >= 0){
        if (fs_cache_flush_slot((uint32_t)slot) < 0){
            return -1;
        }
    }

    /* 第三阶段：主超级块 */
    slot = fs_cache_lookup(FS_SB_OFFSET);

    if (slot >= 0){
        if (fs_cache_flush_slot((uint32_t)slot) < 0){
            return -1;
        }
    }

    dirty_since = 0;
    return 0;
}

/* 文件系统统一块读取入口 */
static int fs_read_block(uint32_t block_no, void *buf)
{
    if (block_no >= FS_TOTAL_BLOCKS || buf==NULL){
        printk("[FS] Invalid read: block=%u buf=0x%lx\n", block_no, (uintptr_t)buf);
        return -1;
    }
    int slot = fs_cache_lookup(block_no);
    if (slot>=0){
        cache_read_hits++;
        memcpy((uint8_t *)buf,cache_pool->data[slot],FS_BLOCK_SIZE);
        return 0;
    }

    cache_read_misses++;

    if (disk_read_block(block_no,buf) <0){
        return -1;
    }
    if (cache_pool && cache_used < FS_CACHE_PAGES &&
        fs_cache_insert(block_no, (const uint8_t *)buf) < 0) {
        printk("[CACHE] Cannot cache block %u, using disk data\n", block_no);
    }
    return 0;
}

/* Write Through：先写磁盘，再更新缓存 */
static int fs_write_through(uint32_t block_no,
                            const void *buf,
                            int slot)
{
    if (disk_write_block(block_no, buf) < 0){
        return -1;
    }

    /* Write Hit */
    if (slot >= 0){

        memcpy(cache_pool->data[slot],
               (const uint8_t *)buf,
               FS_BLOCK_SIZE);

        cache_pool->entries[slot].dirty = 0;
    }

    /* Write Miss */
    else if (fs_mounted &&
             cache_pool != NULL &&
             cache_used < FS_CACHE_PAGES){

        int new_slot = fs_cache_insert(
            block_no,
            (const uint8_t *)buf
        );

        if (new_slot < 0){
            printk("[CACHE] Failed to cache written block %u\n",
                   block_no);
        }
    }

    return 0;
}


/* Write Back：先更新缓存，延迟写回磁盘 */
static int fs_write_back(uint32_t block_no,
                         const void *buf,
                         int slot)
{
    /* 1. Write Hit */
    if (slot >= 0){

        memcpy(cache_pool->data[slot],
               (const uint8_t *)buf,
               FS_BLOCK_SIZE);
    }

    /* 2. Write Miss */
    else{

        /* 缓存容量耗尽时安全降级 */
        if (cache_used >= FS_CACHE_PAGES){

            if (fs_cache_flush_all() < 0){
                return -1;
            }

            return disk_write_block(block_no, buf);
        }

        slot = fs_cache_insert(
            block_no,
            (const uint8_t *)buf
        );

        if (slot < 0){
            printk("[CACHE] Write-back insert failed: block=%u\n",
                   block_no);

            return -1;
        }
    }

    /* 3. 最新数据尚未落盘 */
    cache_pool->entries[slot].dirty = 1;
    if (!dirty_since) dirty_since = get_ticks();

    return 0;
}

/* 文件系统统一块写入入口 */
static int fs_write_block(uint32_t block_no,
                          const void *buf)
{
    /* 1. 参数检查 */
    if (block_no >= FS_TOTAL_BLOCKS ||
        buf == NULL){

        printk("[FS] Invalid write: block=%u buf=0x%lx\n",
               block_no,
               (uintptr_t)buf);

        return -1;
    }

    /* 2. 查询缓存 */
    int slot = fs_cache_lookup(block_no);

    int ret;

    /* 3. 初始化和格式化阶段强制同步写盘 */
    if (!fs_mounted || cache_pool == NULL){

        return fs_write_through(
            block_no, buf, slot
        );
    }

    /* 4. 根据当前缓存策略执行写入 */
    switch (page_cache_policy){

        case CACHE_WRITE_THROUGH:

            ret = fs_write_through(
                block_no, buf, slot
            );

            break;

        case CACHE_WRITE_BACK:

            ret = fs_write_back(
                block_no, buf, slot
            );

            break;

        default:

            printk("[CACHE] Invalid cache policy: %d\n",
                   page_cache_policy);

            return -1;
    }

    /* 5. 失败的写入不计入成功写缓存统计 */
    if (ret < 0){
        return -1;
    }

    /* 6. 使用插入前的查询结果进行统计 */
    if (slot >= 0){
        cache_write_hits++;
    }
    else{
        cache_write_misses++;
    }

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

static int fs_sync_superblock(void){
    sb.check_sum = calc_sb_checksum(&sb);
    memset(block_buf,0,FS_BLOCK_SIZE);
    memcpy(block_buf,(const uint8_t*)&sb,sizeof(sb));
    if (fs_write_block(FS_SB_OFFSET, block_buf) < 0 ||
        fs_write_block(FS_BACKUP_SB_OFFSET, block_buf) < 0) {
        printk("[FS] Could not sync both superblocks\n");
        return -1;
    }
    return 0;
}

static int free_block(uint32_t block_no);
static int free_inode(uint32_t ino);

static uint32_t alloc_block(const uint8_t *initial)
{
    static const uint8_t zero_block[FS_BLOCK_SIZE] __attribute__((aligned(4096)));
    for (uint32_t block_num = 0; block_num < FS_BMAP_BLOCKS; block_num++) {
        uint32_t base = block_num * BITS_PER_BLOCK;
        uint32_t start = (base < FS_DATA_OFFSET) ? (FS_DATA_OFFSET - base) : 0;
        uint32_t end = (base + BITS_PER_BLOCK > FS_BACKUP_SB_OFFSET)
                           ? (FS_BACKUP_SB_OFFSET - base)
                           : BITS_PER_BLOCK;

        if (fs_read_block(FS_BMAP_OFFSET + block_num, block_buf) < 0) {
            return 0;
        }
        for (uint32_t bit = start; bit < end; bit++) {
            if (bitmap_test(block_buf, bit) == 0) {
                uint32_t b = base + bit;
                /* Do not publish an allocation if initialising the block fails. */
                if (fs_write_block(b, initial ? initial : zero_block) < 0) {
                    return 0;
                }
                bitmap_set(block_buf, bit);
                if (fs_write_block(FS_BMAP_OFFSET + block_num, block_buf) < 0) {
                    return 0;
                }
                sb.used_blocks++;
                if (fs_sync_superblock() < 0) {
                    if (free_block(b) < 0) {
                        printk("[FS] Failed to roll back block %u\n", b);
                    }
                    return 0;
                }
                return b;
            }
        }
    }
    printk("[FS] No free data blocks\n");
    return 0;
}

static int free_block(uint32_t block_no)
{
    if (block_no < FS_DATA_OFFSET || block_no >= FS_BACKUP_SB_OFFSET) {
        return -1;
    }

    uint32_t bit = block_no % BITS_PER_BLOCK;
    uint32_t block_num = block_no / BITS_PER_BLOCK;
    if (fs_read_block(FS_BMAP_OFFSET + block_num, block_buf) < 0) {
        return -1;
    }
    if (bitmap_test(block_buf, bit) == 0) {
        return -1;
    }
    bitmap_clear(block_buf, bit);
    if (fs_write_block(FS_BMAP_OFFSET + block_num, block_buf) < 0) {
        return -1;
    }
    sb.used_blocks--;
    return fs_sync_superblock();
}

static int read_inode(uint32_t ino, inode_t *out)
{
    if (ino >= FS_NUM_INODES) {
        return -1;
    }
    uint32_t block_num = ino / FS_INODES_PER_BLOCK;
    uint32_t block_offset = (ino % FS_INODES_PER_BLOCK) * FS_INODE_SIZE;
    if (fs_read_block(FS_ITABLE_OFFSET + block_num, block_buf) < 0) {
        printk("[FS] Cannot read inode %u\n", ino);
        return -1;
    }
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
    if (fs_read_block(FS_ITABLE_OFFSET + block_num, block_buf) < 0) {
        printk("[FS] Cannot read table for inode %u update\n", ino);
        return -1;
    }
    memcpy(block_buf + block_offset, (const uint8_t *)in, sizeof(inode_t));
    if (fs_write_block(FS_ITABLE_OFFSET + block_num, block_buf) < 0) {
        printk("[FS] Cannot write inode %u\n", ino);
        return -1;
    }
    return 0;
}

static int alloc_inode(void)
{
    if (fs_read_block(FS_IMAP_OFFSET, block_buf) < 0) {
        return -1;
    }
    for (uint32_t ino = 1; ino < FS_NUM_INODES; ino++) {
        if (bitmap_test(block_buf, ino) == 0) {
            bitmap_set(block_buf, ino);
            if (fs_write_block(FS_IMAP_OFFSET, block_buf) < 0) {
                return -1;
            }
            sb.used_inodes++;
            if (fs_sync_superblock() < 0) {
                if (free_inode(ino) < 0) {
                    printk("[FS] Failed to roll back inode %u\n", ino);
                }
                return -1;
            }
            return (int)ino;
        }
    }
    printk("[FS] No free inodes\n");
    return -1;
}

static int free_inode(uint32_t ino)
{
    if (ino == FS_ROOT_INO || ino >= FS_NUM_INODES) {
        return -1;
    }
    if (fs_read_block(FS_IMAP_OFFSET, block_buf) < 0) {
        return -1;
    }
    if (bitmap_test(block_buf, ino) == 0) {
        return -1;
    }
    bitmap_clear(block_buf, ino);
    if (fs_write_block(FS_IMAP_OFFSET, block_buf) < 0) {
        return -1;
    }

    inode_t empty_inode;
    memset(&empty_inode, 0, sizeof(empty_inode));
    sb.used_inodes--;
    int cleared = write_inode(ino, &empty_inode);
    return fs_sync_superblock() < 0 ? -1 : cleared;
}

static void init_inode_times(inode_t *inode)
{
    inode->ctime = inode->mtime = inode->atime = get_ticks();
}

/* NULL only looks up. A full initial block lets us write before linking a new block.
 * Return a positive block number, zero for a hole, or -1 on error. */
static int inode_get_block(inode_t *inode, uint32_t bidx, const uint8_t *initial)
{
    bool create = initial != NULL;
    const uint32_t ind1_limit = FS_DIRECT_BLOCKS + FS_PTRS_PER_BLOCK;
    const uint32_t ind2_limit = ind1_limit + FS_PTRS_PER_BLOCK * FS_PTRS_PER_BLOCK;

    if (bidx < FS_DIRECT_BLOCKS) {
        if (inode->direct[bidx] == 0 && create != 0) {
            uint32_t blk = alloc_block(initial);
            if (blk == 0) {
                return -1;
            }
            inode->direct[bidx] = blk;
            inode->allocated_blocks++;
        }
        return inode->direct[bidx];
    }

    if (bidx >= ind2_limit) {
        return -1;
    }

    /* The leaf index is referenced either by the inode or by a double-indirect root. */
    bool two_levels = bidx >= ind1_limit;
    uint32_t *leaf = &inode->indirect1;
    uint32_t index = bidx - FS_DIRECT_BLOCKS;
    if (two_levels) {
        uint32_t rem = bidx - ind1_limit;
        if (inode->indirect2 != 0) {
            if (fs_read_block(inode->indirect2, ind1_buf) < 0) {
                return -1;
            }
        } else if (create) {
            memset(ind1_buf, 0, FS_BLOCK_SIZE);
        } else {
            return 0;
        }
        leaf = &((uint32_t *)ind1_buf)[rem / FS_PTRS_PER_BLOCK];
        index = rem % FS_PTRS_PER_BLOCK;
    }
    if (*leaf != 0) {
        if (fs_read_block(*leaf, ind2_buf) < 0) {
            return -1;
        }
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
        blocks[i] = alloc_block(i == 0 ? initial : NULL);
        if (blocks[i] == 0) {
            while (i > 0) {
                free_block(blocks[--i]);
            }
            return -1;
        }
    }
    entries[index] = blocks[0];
    if (fs_write_block(new_leaf ? blocks[1] : *leaf, ind2_buf) < 0) {
        goto rollback;
    }
    if (new_leaf) {
        *leaf = blocks[1];
    }
    if (two_levels && new_leaf) {
        if (fs_write_block(new_root ? blocks[2] : inode->indirect2, ind1_buf) < 0) {
            goto rollback;
        }
        if (new_root) {
            inode->indirect2 = blocks[2];
        }
    }
    inode->allocated_blocks += needed;
    return blocks[0];

rollback:
    while (needed > 0) {
        free_block(blocks[--needed]);
    }
    return -1;
}

static int inode_free_all_blocks(inode_t *inode){
    for (int i=0;i<FS_DIRECT_BLOCKS;i++){
        if (inode->direct[i]!=0){
            if (free_block(inode->direct[i]) < 0) return -1;
            inode->direct[i]=0;
        }
    }
    if (inode->indirect1!=0){
        if (fs_read_block(inode->indirect1, ind1_buf) < 0) return -1;
        uint32_t *ptrs1 = (uint32_t *)ind1_buf;
        for (int i=0;i<FS_PTRS_PER_BLOCK;i++){
            if (ptrs1[i]!=0){
                if (free_block(ptrs1[i]) < 0) return -1;
            }
        }
        if (free_block(inode->indirect1) < 0) return -1;
        inode->indirect1=0;
    }

    if (inode->indirect2!=0){
        if (fs_read_block(inode->indirect2, ind1_buf) < 0) return -1;
        uint32_t *ptrs1 = (uint32_t *)ind1_buf;
        for (int l1=0;l1<FS_PTRS_PER_BLOCK;l1++){
            if (ptrs1[l1]!=0){
                if (fs_read_block(ptrs1[l1], ind2_buf) < 0) return -1;
                uint32_t *ptrs2 = (uint32_t *)ind2_buf;
                for (int l2=0;l2<FS_PTRS_PER_BLOCK;l2++){
                    if (ptrs2[l2]!=0){
                        if (free_block(ptrs2[l2]) < 0) return -1;
                    }
                }
                if (free_block(ptrs1[l1]) < 0) return -1;
            }
        }
        if (free_block(inode->indirect2) < 0) return -1;
        inode->indirect2=0;
    }
    inode->allocated_blocks=0;
    inode->size=0;
    return 0;
}

/* Detach the old mapping before releasing any blocks. Keep all hard links
 * and existing descriptors attached to the same inode. */
static int inode_truncate_zero(inode_t *old)
{
    inode_t empty = *old;
    memset(empty.direct, 0, sizeof(empty.direct));
    empty.indirect1 = empty.indirect2 = empty.indirect3 = 0;
    empty.size = empty.allocated_blocks = 0;
    empty.mtime = empty.ctime = get_ticks();
    if (write_inode(empty.ino, &empty) < 0) return -1;

    /* Never restore pointers to blocks that may already have been freed. */
    if (inode_free_all_blocks(old) < 0) {
        printk("[FS] Truncated inode %u but failed to release all blocks\n", empty.ino);
        return -1;
    }
    return 0;
}

/* One index read per scan under the kernel lock. Holes may precede live blocks. */
static int dir_load_index(const inode_t *dir)
{
    if (dir->type != INODE_DIR || dir->indirect2 || dir->indirect3) {
        return -1;
    }
    if (!dir->indirect1) {
        return FS_DIRECT_BLOCKS;
    }
    if (fs_read_block(dir->indirect1, dir_index_buf) < 0) {
        return -1;
    }
    return FS_DIR_MAX_BLOCKS;
}

static uint32_t dir_block_at(const inode_t *dir, uint32_t bidx)
{
    if (bidx < FS_DIRECT_BLOCKS) {
        return dir->direct[bidx];
    }
    if (bidx < FS_DIR_MAX_BLOCKS && dir->indirect1) {
        return dir_index_buf[bidx - FS_DIRECT_BLOCKS];
    }
    return 0;
}

static int dir_lookup(const inode_t *dir, const char *name, dentry_t *out)
{
    int result = dcache_lookup(dir->ino, name, out);
    if (result != DCACHE_MISS) return result;

    int limit = dir_load_index(dir);
    if (limit < 0) return -1;

    bool complete = true;
    for (int bidx = 0; bidx < limit; bidx++) {
        uint32_t blk = dir_block_at(dir, bidx);
        if (!blk) continue;
        if (fs_read_block(blk, dir_buf) < 0) return -1;
        dentry_t *entries = (dentry_t *)dir_buf;
        for (uint32_t i = 0; i < FS_DENTRIES_PER_BLOCK; i++) {
            if (!entries[i].valid) continue;
            if (complete && !dcache_insert(dir->ino, &entries[i])) {
                complete = false;
            }
            if (strcmp(entries[i].name, name) == 0) {
                *out = entries[i];
                return DIR_FOUND;
            }
        }
    }
    if (complete) dcache_set_complete(dir->ino, true);
    return DIR_NOT_FOUND;
}

static int dir_add_entry(inode_t *dir_inode, const char *name, uint32_t child_ino,
                         uint16_t type)
{
    if (strlen(name) >= FS_MAX_NAME_LEN) {
        return -1;
    }
    int limit = dir_load_index(dir_inode);
    if (limit < 0) return -1;

    /* Prefer an existing slot to allocating a new block in an earlier hole. */
    uint32_t free_bidx = limit;
    uint32_t blk = 0;
    uint32_t slot = 0;
    dentry_t *entries = (dentry_t *)dir_buf;
    for (int bidx = 0; bidx < limit; bidx++) {
        uint32_t current = dir_block_at(dir_inode, bidx);
        if (!current) {
            if (free_bidx == (uint32_t)limit) free_bidx = bidx;
            continue;
        }
        if (fs_read_block(current, dir_buf) < 0) return -1;
        for (slot = 0; slot < FS_DENTRIES_PER_BLOCK; slot++) {
            if (!entries[slot].valid) {
                blk = current;
                break;
            }
        }
        if (blk) break;
    }

    bool extended = !blk;
    if (extended) {
        if (free_bidx >= FS_DIR_MAX_BLOCKS) return -1;
        memset(dir_buf, 0, FS_BLOCK_SIZE);
        slot = 0;
    }
    entries[slot].valid = 1;
    strcpy(entries[slot].name, name);
    entries[slot].ino = child_ino;
    entries[slot].type = type;

    inode_t next = *dir_inode;
    if (extended) {
        int allocated = inode_get_block(&next, free_bidx, dir_buf);
        if (allocated <= 0) return -1;
        blk = (uint32_t)allocated;
    } else if (fs_write_block(blk, dir_buf) < 0) {
        dcache_set_complete(dir_inode->ino, false);
        return -1;
    }
    next.size += sizeof(dentry_t);
    if (type == INODE_DIR) next.nlinks++;
    next.mtime = get_ticks();
    if (write_inode(next.ino, &next) == 0) {
        *dir_inode = next;
        dcache_insert(next.ino, &entries[slot]);
        return 0;
    }

    /* Restore the old mapping before returning any new blocks to the bitmap. */
    dcache_set_complete(dir_inode->ino, false);
    if (!extended) {
        entries[slot].valid = 0;
        if (fs_write_block(blk, dir_buf) < 0) {
            printk("[FS] Failed to restore directory inode %u\n", dir_inode->ino);
        }
    } else {
        if (free_bidx >= FS_DIRECT_BLOCKS && dir_inode->indirect1 &&
            fs_write_block(dir_inode->indirect1, dir_index_buf) < 0) {
            printk("[FS] Failed to restore directory index %u\n", dir_inode->indirect1);
            return -1;
        }
        free_block(blk);
        if (!dir_inode->indirect1 && next.indirect1) free_block(next.indirect1);
    }
    return -1;
}

/* Detach an empty extension. Keep block zero ('.' and '..') for the directory. */
static int dir_release_block(inode_t *dir, uint32_t bidx, uint32_t blk)
{
    inode_t next = *dir;
    uint32_t index_to_free = 0;
    if (bidx < FS_DIRECT_BLOCKS) {
        next.direct[bidx] = 0;
    } else {
        dir_index_buf[bidx - FS_DIRECT_BLOCKS] = 0;
        uint32_t i = 0;
        while (i < FS_PTRS_PER_BLOCK && !dir_index_buf[i]) i++;
        if (i == FS_PTRS_PER_BLOCK) {
            index_to_free = next.indirect1;
            next.indirect1 = 0;
            next.allocated_blocks--;
        } else if (fs_write_block(next.indirect1, dir_index_buf) < 0) {
            return -1;
        }
    }
    next.allocated_blocks--;
    if (write_inode(next.ino, &next) < 0) {
        if (bidx >= FS_DIRECT_BLOCKS && !index_to_free) {
            dir_index_buf[bidx - FS_DIRECT_BLOCKS] = blk;
            if (fs_write_block(dir->indirect1, dir_index_buf) < 0) {
                printk("[FS] Failed to restore directory index %u\n", dir->indirect1);
            }
        }
        return -1;
    }
    *dir = next;
    if (free_block(blk) < 0) return -1;
    return index_to_free ? free_block(index_to_free) : 0;
}

static int dir_unlink_entry(inode_t *dir_inode, const char *name)
{
    int limit = dir_load_index(dir_inode);
    if (limit < 0) return -1;
    for (int bidx = 0; bidx < limit; bidx++) {
        uint32_t blk = dir_block_at(dir_inode, bidx);
        if (!blk) {
            continue;
        }
        if (fs_read_block(blk, dir_buf) < 0) return -1;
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
            return dir_release_block(dir_inode, bidx, blk);
        }
        match->valid = 0;
        if (fs_write_block(blk, dir_buf) < 0) return -1;
        if (write_inode(dir_inode->ino, dir_inode) < 0) {
            match->valid = 1;
            if (fs_write_block(blk, dir_buf) < 0) {
                printk("[FS] Failed to restore directory inode %u\n", dir_inode->ino);
            }
            return -1;
        }
        return 0;
    }
    return -1;
}

static int dir_remove_entry(inode_t *dir, const char *name)
{
    int ret = dir_unlink_entry(dir, name);
    /* A failed metadata write may already have detached the entry. */
    dcache_remove(dir->ino, name);
    if (ret < 0) dcache_set_complete(dir->ino, false);
    return ret;
}

static int path_lookup(const char *path, uint32_t *out_ino)
{
    if (path == NULL || path[0] == '\0' || out_ino == NULL) {
        return -1;
    }

    uint32_t cur_ino = (path[0] == '/') ? FS_ROOT_INO : current_thread->process->cwd_ino;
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
        if (dir_lookup(&cur_inode, comp, &ent) != 0) {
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
        *parent_ino = current_thread->process->cwd_ino;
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


#define VM_PATH "/proc/sys/vm"
#define VM_DEFAULT "page_cache_policy = write back\nwrite_back_freq = 30\n"

static const char *skip_spaces(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r') p++;
    return p;
}

static const char *vm_value(const char *p, const char *key)
{
    p = skip_spaces(p);
    int n = strlen(key);
    if (strncmp(p, key, n) != 0) return NULL;
    p = skip_spaces(p + n);
    if (*p != '=') return NULL;
    return skip_spaces(p + 1);
}

static int parse_vm_config(const char *text, cache_policy_t *policy, uint32_t *freq)
{
    const char *p = vm_value(text, "page_cache_policy");
    if (!p) return -1;
    if (strncmp(p, "write back", 10) == 0) {
        *policy = CACHE_WRITE_BACK;
        p += 10;
    } else if (strncmp(p, "write through", 13) == 0) {
        *policy = CACHE_WRITE_THROUGH;
        p += 13;
    } else {
        return -1;
    }
    p = skip_spaces(p);
    if (*p != '\n') return -1;
    p = vm_value(p + 1, "write_back_freq");
    if (!p) return -1;
    uint32_t seconds = 0;
    while (*p >= '0' && *p <= '9') {
        uint32_t digit = *p++ - '0';
        if (seconds > (UINT32_MAX - digit) / 10U) return -1;
        seconds = seconds * 10 + digit;
    }
    /* Shorter replacements can pad the old tail with whitespace. */
    p = skip_spaces(p);
    while (*p == '\n') p = skip_spaces(p + 1);
    if (!seconds || *p) return -1;
    *freq = seconds;
    return 0;
}

int do_vm_apply(void)
{
    uint32_t ino;
    inode_t vm;
    if (!fs_mounted || path_lookup(VM_PATH, &ino) < 0 ||
        read_inode(ino, &vm) < 0 || vm.type != INODE_FILE ||
        vm.size == 0 || vm.size >= FS_BLOCK_SIZE || !vm.direct[0] ||
        fs_read_block(vm.direct[0], data_buf) < 0) {
        return -1;
    }
    /* Parse a complete snapshot without consuming a user fd or kernel stack page. */
    data_buf[vm.size] = '\0';
    cache_policy_t policy;
    uint32_t freq;
    if (strlen((char *)data_buf) != vm.size ||
        parse_vm_config((char *)data_buf, &policy, &freq) < 0) {
        return -1;
    }
    if (page_cache_policy == CACHE_WRITE_BACK && policy == CACHE_WRITE_THROUGH &&
        fs_cache_flush_all() < 0) {
        return -1;
    }
    page_cache_policy = policy;
    write_back_freq = freq;
    return 0;
}

/* Provision a fresh or pre-C-core disk without overwriting an existing file. */
static int init_vm_config(void)
{
    uint32_t ino;
    if (path_lookup("/proc", &ino) < 0 && do_mkdir("/proc") < 0) return -1;
    if (path_lookup("/proc/sys", &ino) < 0 && do_mkdir("/proc/sys") < 0) return -1;
    if (path_lookup(VM_PATH, &ino) == 0) {
        if (do_vm_apply() < 0) {
            printk("[FS] Cannot apply /proc/sys/vm, keeping current settings\n");
        }
        return 0;
    }
    if (do_touch(VM_PATH) < 0) return -1;
    int fd = do_fopen(VM_PATH, O_WRONLY);
    if (fd < 0) return -1;
    int n = do_fwrite(fd, VM_DEFAULT, sizeof(VM_DEFAULT) - 1);
    if (do_fclose(fd) < 0 || n != sizeof(VM_DEFAULT) - 1) return -1;
    return fs_cache_flush_all();
}

static int format_fs(void);

int init_fs(void)
{

    if (fs_cache_init() < 0){
        printk("[FS] Cache initialization failed.\n");
        return -1;
    }
    if (fs_read_block(FS_SB_OFFSET, block_buf) < 0){
        printk("[FS] Failed to read primary superblock.\n");
        return -1;
    }

    memcpy((uint8_t *)&sb,
        block_buf,
        sizeof(superblock_t));
    if (sb.magic != FS_MAGIC || sb.check_sum != calc_sb_checksum(&sb)) {
        if (fs_read_block(FS_BACKUP_SB_OFFSET, block_buf) < 0){
            printk("[FS] Failed to read backup superblock.\n");
            return -1;
        }

        memcpy((uint8_t *)&sb,
            block_buf,
            sizeof(superblock_t));
        if (sb.magic != FS_MAGIC || sb.check_sum != calc_sb_checksum(&sb)) {
            return format_fs();
        } else {
            if (fs_write_block(FS_SB_OFFSET, block_buf) < 0){
                printk("[FS] Failed to restore primary superblock.\n");
                return -1;
            }
        }
    }
    memset(fdesc_array, 0, sizeof(fdesc_array));
    current_thread->process->cwd_ino = sb.root_ino;
    fs_mounted = 1;
    if (init_vm_config() < 0) {
        /* An older disk may already have an unrelated file named /proc. */
        printk("[FS] Cannot provision /proc/sys/vm, preserving existing filesystem\n");
    }
    printk("[FS] Mounted existing filesystem (used blocks: %u/%u, used inodes: %u/%u).\n",
           sb.used_blocks, sb.fs_total_blocks, sb.used_inodes, sb.total_inodes);

    return 0;
}

int do_mkfs(void)
{
    if (!fs_mounted) {
        return init_fs();
    }
    printk("[FS] Reusing mounted filesystem.\n");
    return (int)do_statfs(0);
}

static int format_fs(void)
{

    fs_mounted = 0;
    fs_cache_reset();
    dcache_reset();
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
    if (fs_write_block(FS_BMAP_OFFSET, block_buf) < 0) goto failed;

    /* 2.2 第 1、2 块（磁盘块 2、3）：全空闲，整块写 0 */
    memset(block_buf, 0, FS_BLOCK_SIZE);
    for (uint32_t i = 1; i < FS_BMAP_BLOCKS - 1; i++) {
        if (fs_write_block(FS_BMAP_OFFSET + i, block_buf) < 0) goto failed;
    }

    /* 2.3 第 3 块（磁盘块 4）：仅标记末尾备份 superblock（取块内相对 bit 序号） */
    memset(block_buf, 0, FS_BLOCK_SIZE);
    bitmap_set(block_buf, FS_BACKUP_SB_OFFSET % bits_per_block);
    if (fs_write_block(FS_BMAP_OFFSET + FS_BMAP_BLOCKS - 1, block_buf) < 0) goto failed;

    /* 3. 初始化 inode bitmap（磁盘块 5）：仅标记根目录 inode #0 已用 */
    printk("[FS] Setting inode-map...\n");
    memset(block_buf, 0, FS_BLOCK_SIZE);
    bitmap_set(block_buf, FS_ROOT_INO);
    if (fs_write_block(FS_IMAP_OFFSET, block_buf) < 0) goto failed;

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
    if (fs_write_block(FS_ITABLE_OFFSET, block_buf) < 0) goto failed;

    memset(block_buf, 0, FS_BLOCK_SIZE);
    for (uint32_t i = 1; i < FS_ITABLE_BLOCKS; i++) {
        if (fs_write_block(FS_ITABLE_OFFSET + i, block_buf) < 0) goto failed;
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
    if (fs_write_block(FS_DATA_OFFSET, block_buf) < 0) goto failed;

    /* 6. 最后落盘主/备 superblock，避免中途异常留下有魔数但元数据不全的脏盘 */
    if (fs_sync_superblock() < 0) goto failed;

    memset(fdesc_array, 0, sizeof(fdesc_array));
    current_thread->process->cwd_ino = FS_ROOT_INO;
    fs_mounted = 1;
    if (init_vm_config() < 0) {
        fs_mounted = 0;
        return -1;
    }
    printk("[FS] Initialize filesystem finished!\n");
    return 0;

failed:
    printk("[FS] mkfs interrupted by I/O error, filesystem not mounted\n");
    return -1;
}


long do_statfs(int mode)
{
    if (!fs_mounted) {
        printk("[FS] Error: filesystem is not mounted.\n");
        return -1;
    }

    /* Cache-only queries must not count a superblock read of their own. */
    if (mode == 2) {
        fs_cache_print_stats();
        return 0;
    }
    if (mode == 3) {
        fs_cache_reset_stats();
        return 0;
    }
    if (mode == 4) {
        uint64_t before = cache_writeback_count;
        int ret = fs_cache_flush_all();
        printk("[CACHE] Sync %s: flushed=%lu remaining=%u\n",
               ret < 0 ? "failed" : "complete",
               cache_writeback_count - before, fs_cache_dirty_count());
        return ret;
    }

    superblock_t disk_sb;
    if (fs_read_block(FS_SB_OFFSET, block_buf) < 0) {
        printk("[FS] statfs could not read the superblock\n");
        return -1;
    }
    memcpy((uint8_t *)&disk_sb, block_buf, sizeof(superblock_t));
    if (disk_sb.magic != FS_MAGIC || disk_sb.check_sum != calc_sb_checksum(&disk_sb)) {
        printk("[FS] Error: invalid superblock or checksum.\n");
        return -1;
    }

    /* One RV64 result gives callers both counters from the same snapshot. */
    if (mode == 1) {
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

static int ls_print_entry(const dentry_t *ent, int option)
{
    if (option == 0) {
        printk("%s  ", ent->name);
        return 0;
    }

    inode_t child;
    if (read_inode(ent->ino, &child) < 0) {
        return -1;
    }
    char type_ch = (child.type == INODE_DIR) ? 'd' : '-';
    printk("%c  ino:%u  links:%u  size:%lu  %s\n",
           type_ch, child.ino, child.nlinks, child.size, ent->name);
    return 0;
}

int do_cd(const char *path)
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

    current_thread->process->cwd_ino = target_ino;
    return 0;
}

int do_mkdir(const char *path)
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
    if (dir_lookup(&parent, leaf_name, &tmp) != DIR_NOT_FOUND) {
        return -1;
    }

    int alloc_res = alloc_inode();
    if (alloc_res < 0) {
        return -1;
    }
    uint32_t new_ino = (uint32_t)alloc_res;

    uint32_t new_blk = alloc_block(NULL);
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
    if (write_inode(new_ino, &new_inode) < 0) {
        free_block(new_blk);
        free_inode(new_ino);
        return -1;
    }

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
    if (fs_write_block(new_blk, dir_buf) < 0 ||
        dir_add_entry(&parent, leaf_name, new_ino, INODE_DIR) < 0) {
        free_block(new_blk);
        free_inode(new_ino);
        return -1;
    }

    return 0;
}

int do_rmdir(const char *path)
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
    if (dir_lookup(&parent, leaf_name, &child_d) != 0) {
        return -1;
    }

    uint32_t target_ino = child_d.ino;
    if (target_ino == FS_ROOT_INO || process_uses_directory(target_ino)) {
        return -1;
    }

    inode_t child;
    if (read_inode(target_ino, &child) < 0 || child.type != INODE_DIR) {
        return -1;
    }

    int limit = dir_load_index(&child);
    if (limit < 0) return -1;
    for (int bidx = 0; bidx < limit; bidx++) {
        uint32_t blk = dir_block_at(&child, bidx);
        if (!blk) continue;
        if (fs_read_block(blk, dir_buf) < 0) return -1;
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

    dcache_invalidate_dir(target_ino);
    if (inode_free_all_blocks(&child) < 0) return -1;
    return free_inode(target_ino);
}

int do_ls(const char *path, int option)
{
    if (!fs_mounted || (option != 0 && option != 1)) {
        return -1;
    }

    uint32_t target_ino;
    if (path == NULL || path[0] == '\0') {
        target_ino = current_thread->process->cwd_ino;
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

    int limit = dir_load_index(&target);
    if (limit < 0) return -1;
    for (int bidx = 0; bidx < limit; bidx++) {
        uint32_t blk = dir_block_at(&target, bidx);
        if (!blk) continue;
        if (fs_read_block(blk, dir_buf) < 0) return -1;
        dentry_t *entries = (dentry_t *)dir_buf;
        for (uint32_t i = 0; i < FS_DENTRIES_PER_BLOCK; i++) {
            if (entries[i].valid == 0) {
                continue;
            }
            if (ls_print_entry(&entries[i], option) < 0) return -1;
        }
    }

    if (option == 0) {
        printk("\n");
    }
    return 0;
}

int do_touch(const char *path)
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
    if (dir_lookup(&parent, leaf_name, &tmp) != DIR_NOT_FOUND) {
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
    if (write_inode(new_ino, &new_inode) < 0 ||
        dir_add_entry(&parent, leaf_name, new_ino, INODE_FILE) < 0) {
        free_inode(new_ino);
        return -1;
    }

    return 0;
}

int do_cat(const char *path)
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
        int blk = inode_get_block(&target, bidx, NULL);
        if (blk < 0) return -1;
        if (blk != 0) {
            if (fs_read_block(blk, data_buf) < 0) return -1;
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

int do_fopen(const char *path, int mode)
{
    if (!fs_mounted) {
        return -1;
    }
    int access = mode & O_ACCMODE;
    bool append = (mode & O_APPEND) != 0;
    bool trunc = (mode & O_TRUNC) != 0;
    if ((mode & ~(O_ACCMODE | O_APPEND | O_TRUNC)) || !access ||
        (access == O_RDONLY && (append || trunc)) || (append && trunc)) {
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
            /* A full descriptor table must leave the file untouched. */
            if (trunc && inode_truncate_zero(&target) < 0) return -1;
            *fdesc = (fdesc_t){
                .ino = target_ino,
                .mode = (uint16_t)access,
                .append = append,
                .valid = 1,
                .owner_pid = do_getpid(),
            };
            return i;
        }
    }
    return -1;
}

int do_fread(int fd, void *buff, int length)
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
        int blk = inode_get_block(&inode, bidx, NULL);
        if (blk < 0 || (blk != 0 && fs_read_block(blk, data_buf) < 0)) {
            printk("[FS] read failed: fd=%d inode=%u offset=%lu\n",
                   fd, inode.ino, fdesc->r_pos);
            if (sum == 0) return -1;
            break;
        }
        if (blk == 0) {
            memset((uint8_t *)buff + sum, 0, (uint32_t)chunk);
        } else {
            memcpy((uint8_t *)buff + sum, data_buf + off, (uint32_t)chunk);
        }
        fdesc->r_pos += (uint64_t)chunk;
        sum += chunk;
        length -= chunk;
    }

    fdesc->cur_pos = fdesc->r_pos;
    return sum;
}

/* A complete two-line configuration replaces the old text even when shorter.
 * All other writes (including partial updates) retain ordinary file semantics. */
static bool replaces_vm_text(const inode_t *inode, const char *text, int len)
{
    if (inode->size >= FS_BLOCK_SIZE || (uint64_t)len >= inode->size ||
        len < 17 || strncmp(text, "page_cache_policy", 17) != 0) {
        return false;
    }
    int lines = 0;
    for (int i = 0; i < len; ++i) {
        if (text[i] == '\n') ++lines;
    }
    uint32_t ino;
    return lines == 1 + (text[len - 1] == '\n') &&
           path_lookup(VM_PATH, &ino) == 0 && inode->ino == ino;
}

int do_fwrite(int fd, const void *buff, int length)
{
    fdesc_t *fdesc = owned_fd(fd, do_getpid());
    if (!fdesc || fdesc->mode == O_RDONLY || length < 0 || (!buff && length)) {
        return -1;
    }
    if (length == 0) {
        return 0;
    }
    inode_t inode;
    if (read_inode(fdesc->ino, &inode) < 0) {
        return -1;
    }

    /* The kernel lock covers both EOF selection and the inode update. */
    uint64_t pos = fdesc->append ? inode.size : fdesc->w_pos;
    if (pos >= INT32_MAX) return -1;
    length = MIN(length, (int)(INT32_MAX - pos));

    int sum = 0;
    while (length > 0) {
        uint32_t bidx = (uint32_t)(pos / FS_BLOCK_SIZE);
        uint32_t off = (uint32_t)(pos % FS_BLOCK_SIZE);
        int chunk = MIN(length, (int)(FS_BLOCK_SIZE - off));
        int blk = inode_get_block(&inode, bidx, NULL);
        if (blk < 0) break;
        if (chunk < (int)FS_BLOCK_SIZE) {
            if (blk == 0) {
                memset(data_buf, 0, FS_BLOCK_SIZE);
            } else if (fs_read_block(blk, data_buf) < 0) {
                break;
            }
        }
        memcpy(data_buf + off, (const uint8_t *)buff + sum, (uint32_t)chunk);
        if (blk == 0) {
            if (inode_get_block(&inode, bidx, data_buf) < 0) break;
        } else if (fs_write_block(blk, data_buf) < 0) {
            break;
        }
        pos += (uint64_t)chunk;
        sum += chunk;
        length -= chunk;
    }

    if (length > 0) {
        printk("[FS] write stopped: fd=%d inode=%u offset=%lu written=%d\n",
               fd, inode.ino, pos, sum);
    }
    if (sum == 0) {
        return -1;
    }
    if (pos > inode.size ||
        (fdesc->w_pos == 0 && !length && replaces_vm_text(&inode, buff, sum))) {
        inode.size = pos;
    }
    inode.mtime = get_ticks();
    if (write_inode(fdesc->ino, &inode) < 0) return -1;
    fdesc->cur_pos = fdesc->w_pos = pos;

    return sum;
}

static int reclaim_file(inode_t *inode)
{
    if (inode_free_all_blocks(inode) < 0) {
        printk("[FS] Failed to release blocks of inode %u\n", inode->ino);
        return -1;
    }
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

int do_ln(const char *src_path, const char *dst_path)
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
    if (dir_lookup(&dst_parent, leaf_name, &tmp) != DIR_NOT_FOUND) {
        return -1;
    }
    if (dir_add_entry(&dst_parent, leaf_name, src_ino, INODE_FILE) < 0) {
        return -1;
    }
    src_inode.nlinks++;
    if (write_inode(src_ino, &src_inode) < 0) {
        if (dir_remove_entry(&dst_parent, leaf_name) < 0) {
            printk("[FS] Failed to undo link to inode %u\n", src_ino);
        }
        return -1;
    }
    return 0;
}

int do_rm(const char *path)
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
    if (dir_lookup(&parent, leaf_name, &child_d) != 0) {
        return -1;
    }

    uint32_t target_ino = child_d.ino;
    if (target_ino == FS_ROOT_INO) {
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
    if (write_inode(target_ino, &child) < 0) {
        if (child.nlinks == 0) {
            for (int i = 0; i < (int)NUM_FDESCS; i++) {
                if (fdesc_array[i].valid && fdesc_array[i].ino == target_ino) {
                    fdesc_array[i].unlinked = false;
                }
            }
        }
        if (dir_add_entry(&parent, leaf_name, target_ino, INODE_FILE) < 0) {
            printk("[FS] Failed to restore link to inode %u\n", target_ino);
        }
        return -1;
    }
    return 0;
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
