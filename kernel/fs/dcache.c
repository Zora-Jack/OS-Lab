#include "dcache.h"
#include <os/mm.h>
#include <os/string.h>
#include <printk.h>

#define DCACHE_BUCKETS 8192U
#define DCACHE_ENTRIES 8192U

/* All directory operations run under the kernel lock. No pointers into dir_buf. */
typedef struct {
    uint32_t parent;
    dentry_t entry;
    int next;
} dcache_entry_t;

typedef struct {
    int buckets[DCACHE_BUCKETS];
    dcache_entry_t entries[DCACHE_ENTRIES];
    /* Set only after a successful scan in which every live name was cached. */
    uint8_t complete[(FS_NUM_INODES + 7) / 8];
    int free_head;
    uint32_t used;
} dcache_t;

static dcache_t *cache;
static uint64_t hits, misses, negative_hits;

void dcache_reset_stats(void)
{
    hits = misses = negative_hits = 0;
}

void dcache_print_stats(void)
{
    uint64_t total = hits + misses;
    printk("[DCACHE] used=%u/%u hits=%lu misses=%lu rate=%lu%% negative=%lu\n",
           cache ? cache->used : 0, DCACHE_ENTRIES, hits, misses,
           total ? hits * 100 / total : 0, negative_hits);
}

void dcache_reset(void)
{
    dcache_reset_stats();
    if (!cache) return;
    memset(cache->buckets, 0xff, sizeof(cache->buckets));
    memset(cache->complete, 0, sizeof(cache->complete));
    cache->used = 0;
    cache->free_head = -1;
}

void dcache_init(void)
{
    if (!cache) {
        cache = (dcache_t *)allocKernelPage((sizeof(*cache) + PAGE_SIZE - 1) / PAGE_SIZE);
        if (!cache) printk("[DCACHE] No memory, using directory scans\n");
    }
    dcache_reset();
}

static uint32_t dcache_hash(uint32_t parent, const char *name)
{
    uint32_t hash = (2166136261U ^ parent) * 16777619U;
    while (*name) {
        hash = (hash ^ (uint8_t)*name++) * 16777619U;
    }
    return hash % DCACHE_BUCKETS;
}

/* Return the link to the matching entry, or the final empty link in its chain. */
static int *find_link(uint32_t parent, const char *name)
{
    int *link = &cache->buckets[dcache_hash(parent, name)];
    while (*link >= 0) {
        dcache_entry_t *node = &cache->entries[*link];
        if (node->parent == parent && strcmp(node->entry.name, name) == 0) break;
        link = &node->next;
    }
    return link;
}

int dcache_lookup(uint32_t parent, const char *name, dentry_t *out)
{
    if (cache && parent < FS_NUM_INODES) {
        int slot = *find_link(parent, name);
        if (slot >= 0) {
            *out = cache->entries[slot].entry;
            hits++;
            return DIR_FOUND;
        }
        if (cache->complete[parent / 8] & (1U << (parent % 8))) {
            hits++;
            negative_hits++;
            return DIR_NOT_FOUND;
        }
    }
    misses++;
    return DCACHE_MISS;
}

bool dcache_insert(uint32_t parent, const dentry_t *entry)
{
    if (!cache || parent >= FS_NUM_INODES) return false;
    int *link = find_link(parent, entry->name);
    if (*link >= 0) {
        cache->entries[*link].entry = *entry;
        return true;
    }

    int slot;
    if (cache->free_head >= 0) {
        slot = cache->free_head;
        cache->free_head = cache->entries[slot].next;
    } else if (cache->used < DCACHE_ENTRIES) {
        slot = cache->used;
    } else {
        /* The backing directory is authoritative when a new name cannot fit. */
        dcache_set_complete(parent, false);
        return false;
    }
    cache->entries[slot] = (dcache_entry_t){parent, *entry, -1};
    *link = slot;
    cache->used++;
    return true;
}

void dcache_set_complete(uint32_t parent, bool complete)
{
    if (!cache || parent >= FS_NUM_INODES) return;
    uint8_t mask = 1U << (parent % 8);
    if (complete) cache->complete[parent / 8] |= mask;
    else cache->complete[parent / 8] &= ~mask;
}

void dcache_remove(uint32_t parent, const char *name)
{
    if (!cache) return;
    int *link = find_link(parent, name);
    int slot = *link;
    if (slot < 0) return;
    *link = cache->entries[slot].next;
    cache->entries[slot].next = cache->free_head;
    cache->free_head = slot;
    cache->used--;
}

void dcache_invalidate_dir(uint32_t parent)
{
    if (!cache || parent >= FS_NUM_INODES) return;
    /* rmdir only accepts empty directories. Every other name has been removed. */
    dcache_set_complete(parent, false);
    dcache_remove(parent, ".");
    dcache_remove(parent, "..");
}
