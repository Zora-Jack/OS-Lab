#ifndef KERNEL_FS_DCACHE_H
#define KERNEL_FS_DCACHE_H

#include <os/fs.h>

/* A miss needs a directory scan. Only a complete index can prove absence. */
enum { DIR_FOUND = 0, DIR_NOT_FOUND = 1, DCACHE_MISS = 2 };

void dcache_init(void);
void dcache_reset(void);
void dcache_reset_stats(void);
void dcache_print_stats(void);
int dcache_lookup(uint32_t parent, const char *name, dentry_t *out);
bool dcache_insert(uint32_t parent, const dentry_t *entry);
void dcache_set_complete(uint32_t parent, bool complete);
void dcache_remove(uint32_t parent, const char *name);
void dcache_invalidate_dir(uint32_t parent);

#endif
