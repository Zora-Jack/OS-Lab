#include <os/mm.h>
#include <os/ioremap.h>
#include <os/smp.h>
#include <assert.h>
#include <printk.h>
#include <os/string.h>
#include <os/list.h>
#include <os/task.h>
#include <os/kernel.h>
#include <os/sched.h>
#define SHM_BASE 0x100000000UL
#define SHM_PAGE_COUNT 512
#define MAX_RESIDENT_PAGES 128
#define SWAP_SLOT_COUNT 128
#define SECTORS_PER_PAGE (PAGE_SIZE/SECTOR_SIZE)
#define RESIDENT_LIMIT_PER_PROCESS 2

typedef struct resident_page
{
    list_node_t node;
    uintptr_t pgdir;//所属进程的根页表
    uintptr_t va;//用户虚拟地址
    uintptr_t page_kva;//内核访问kva
}resident_page_t;

typedef struct sh_page
{
    int key;
    int map_count;
    uintptr_t page_kva;
}sh_page_t;

sh_page_t sh_page[MAX_RESIDENT_PAGES];

static resident_page_t resident_page[MAX_RESIDENT_PAGES];
static LIST_HEAD(resident_fifo);
static uint32_t swap_start_sector;
static bool swap_slot_used[SWAP_SLOT_COUNT];

static resident_page_t *find_free_resident_record(void){
    for (int i=0;i<MAX_RESIDENT_PAGES;i++){
        if (resident_page[i].pgdir==0){
            return &resident_page[i];
        }
    }

    return NULL;
}

static void register_resident_page(resident_page_t *record,
                                    uintptr_t pgdir,
                                    uintptr_t va,
                                    uintptr_t page_kva){
    record->pgdir=pgdir;
    record->va=va;
    record->page_kva=page_kva;
    list_add_tail(&record->node,&resident_fifo);
}

static void remove_resident_page(uintptr_t pgdir){
    for (int i=0;i<MAX_RESIDENT_PAGES;i++){
        resident_page_t *record = &resident_page[i];

        if (record->pgdir==pgdir){
            record->pgdir=0;
            record->page_kva=0;
            record->va=0;
            list_del(&record->node);
        }
    }
}



void init_swap(void){
    uint64_t app_end = 0;
    for (unsigned int i=0;i<tasknum;i++){
        uint64_t end = (uint64_t)tasks[i].imageoffset + tasks[i].app_size;
        if (end > app_end){
            app_end = end;
        }
    }
    swap_start_sector = app_base_sector + NBYTES2SEC(app_end);
}

static int alloc_swap_slot(void){
    for (int slot=0;slot<SWAP_SLOT_COUNT;slot++){
        if (!swap_slot_used[slot]){
            swap_slot_used[slot]=true;
            return slot;
        }
    }
    return -1;
}

static void free_swap_slot(int slot){
    if (slot>=0 && slot <SWAP_SLOT_COUNT){
        swap_slot_used[slot]=false;
    }
}

static uint32_t swap_slot_sector(int slot){
    return swap_start_sector + (uint32_t)slot*SECTORS_PER_PAGE;
}
// NOTE: A/C-core
static ptr_t kernMemCurr = FREEMEM_KERNEL;

ptr_t allocPage(int numPage)
{
    // align PAGE_SIZE
    if (numPage <= 0){
        return 0;
    }
    ptr_t ret = ROUND(kernMemCurr, PAGE_SIZE);
    if (ret >= KERNEL_DIRECT_MAP_END){
        return 0;
    }

    if ((uint64_t)numPage > (KERNEL_DIRECT_MAP_END-ret)/PAGE_SIZE){
        return 0;
    }
    
    kernMemCurr = ret + numPage * PAGE_SIZE;
    return ret;
}

// NOTE: Only need for S-core to alloc 2MB large page
#ifdef S_CORE
static ptr_t largePageMemCurr = LARGE_PAGE_FREEMEM;
ptr_t allocLargePage(int numPage)
{
    // align LARGE_PAGE_SIZE
    ptr_t ret = ROUND(largePageMemCurr, LARGE_PAGE_SIZE);
    largePageMemCurr = ret + numPage * LARGE_PAGE_SIZE;
    return ret;    
}
#endif

void freePage(ptr_t baseAddr)
{
    // TODO [P4-task1] (design you 'freePage' here if you need):
}

void *kmalloc(size_t size)
{
    // TODO [P4-task1] (design you 'kmalloc' here if you need):
}

//下面dt函数中一样的寻找
sh_page_t *find_shared_page(uintptr_t page_kva){
    for (int i = 0; i < MAX_RESIDENT_PAGES; i++) {
        sh_page_t *page = &sh_page[i];
        if (page->page_kva != page_kva) {
            continue;
        }
        return page;
    }
    return NULL;
}

void free_user_pgdir(uintptr_t pgdir){
    if (pgdir==0||pgdir==pa2kva(PGDIR_PA)){
        return;
    }
    remove_resident_page(pgdir);

    PTE *root=(PTE *)pgdir;

    for (unsigned int vpn2=0;vpn2<NUM_PTE_ENTRY/2;vpn2++){
        if (!get_attribute(root[vpn2],_PAGE_PRESENT)){
            continue;
        }

        PTE *middle = (PTE *)pa2kva(get_pa(root[vpn2]));

        for (unsigned int vpn1=0;vpn1<NUM_PTE_ENTRY;vpn1++){
            if (!get_attribute(middle[vpn1],_PAGE_PRESENT)){
                continue;
            }
            PTE *last = (PTE *)pa2kva(get_pa(middle[vpn1]));

            for (unsigned int vpn0=0;vpn0<NUM_PTE_ENTRY;vpn0++){
                PTE entry = last[vpn0];
                if (!get_attribute(entry,_PAGE_PRESENT)){
                    if (get_attribute(entry,_PAGE_SOFT)){
                        free_swap_slot((int)get_pfn(entry));
                    }
                    continue;
                }
                uintptr_t page_kva = pa2kva(get_pa(entry));
                sh_page_t *pages= find_shared_page(page_kva);
                if (pages==NULL){
                    freeUserPage(pa2kva(get_pa(entry)));
                }
                else if(pages->map_count>1){
                    pages->map_count--;
                }
                else if (pages->map_count==1){
                    pages->map_count--;
                    freeUserPage(pages->page_kva);
                    memset(pages,0,sizeof(sh_page_t));
                }
                else{
                    printk("free_user_pgdir: key %d, page 0x%lx has invalid map count %d; skipping release\n",
                           pages->key, pages->page_kva, pages->map_count);
                }

            }

            freeKernelPage((uintptr_t)last);
        }

        freeKernelPage((uintptr_t)middle);
    }

    freeKernelPage(pgdir);
}

/* this is used for mapping kernel virtual address into user page table */
void share_pgtable(uintptr_t dest_pgdir, uintptr_t src_pgdir)
{
    // TODO [P4-task1] share_pgtable:
    PTE *dest = (PTE *)dest_pgdir;
    const PTE *src = (const PTE *)src_pgdir;
    for (unsigned int i=0;i<NUM_PTE_ENTRY;i++){
        dest[i]=src[i];
    }
}

static PTE *get_next_table(PTE *entry, bool create){
    if (!get_attribute(*entry,_PAGE_PRESENT)){
        if (!create) {
            return NULL;
        }
        uintptr_t table_kva = allocKernelPage(1);
        if (table_kva==0){
            return NULL;
        }
        clear_pgdir(table_kva);
        *entry=0;
        set_pfn(entry,kva2pa(table_kva)>>NORMAL_PAGE_SHIFT);
        set_attribute(entry,_PAGE_PRESENT);
    }
    else if (get_attribute(*entry,_PAGE_READ | _PAGE_WRITE | _PAGE_EXEC)){
        return NULL;
    }

    return (PTE *)pa2kva(get_pa(*entry));
}

static PTE *walk_page_tables(uintptr_t va, uintptr_t pgdir, bool create){
    const uintptr_t mask = NUM_PTE_ENTRY -1;
    uintptr_t vpn2 = (va >> 30) & mask;
    uintptr_t vpn1 = (va >> 21) & mask;
    uintptr_t vpn0 = (va >> 12) & mask;
    
    PTE *root = (PTE*)pgdir;
    PTE *middle = get_next_table(&root[vpn2], create);
    if (middle==NULL){
        return 0;
    }

    PTE *last = get_next_table(&middle[vpn1], create);
    if (last==NULL){
        return 0;
    }

    return &last[vpn0];
}

static PTE *walk_leaf_slot(uintptr_t va, uintptr_t pgdir, bool create){
    if (va >= (1ULL << 38)){
        return NULL;
    }
    return walk_page_tables(va, pgdir, create);
}

static PTE *get_or_create_leaf_slot(uintptr_t va, uintptr_t pgdir){
    return walk_leaf_slot(va, pgdir, true);
}

static void map_zeroed_user_page(PTE *leaf,uintptr_t page_kva){
    memset((void *)page_kva,0,PAGE_SIZE);
    PTE entry = _PAGE_PRESENT | _PAGE_USER |
                        _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC |
                        _PAGE_ACCESSED | _PAGE_DIRTY;
    set_pfn(&entry,kva2pa(page_kva)>>NORMAL_PAGE_SHIFT);
    *leaf=entry;
}
static uintptr_t alloc_and_map_user_page(PTE *leaf){
    uintptr_t page_kva = allocUserPage(1);
    if (page_kva!=0){
        map_zeroed_user_page(leaf,page_kva);
    }
    return page_kva;
}

/* allocate physical page for `va`, mapping it into `pgdir`,
   return the kernel virtual address for the page
   */
uintptr_t alloc_page_helper(uintptr_t va, uintptr_t pgdir)
{
    // TODO [P4-task1] alloc_page_helper:

    PTE *leaf = get_or_create_leaf_slot(va,pgdir);
    if (leaf==NULL){
        return 0;
    }
    if (get_attribute(*leaf,_PAGE_PRESENT)){
        if (!get_attribute(*leaf,_PAGE_USER)||!get_attribute(*leaf,_PAGE_READ|_PAGE_EXEC)){
            return 0;
        }
        return pa2kva(get_pa(*leaf));
    }

    return alloc_and_map_user_page(leaf);
}

static resident_page_t *select_fifo_vitcim(uintptr_t pgdir){
    resident_page_t *oldest = NULL;
    unsigned int count=0;
    for (list_node_t *node = resident_fifo.next;node!=&resident_fifo;node=node->next){
        resident_page_t *record = (resident_page_t*)node;
        if (record->pgdir!=pgdir){
            continue;
        }
        if (oldest==NULL){
            oldest=record;
        }
        count++;
        if (count==RESIDENT_LIMIT_PER_PROCESS){
            return oldest;
        }
    }
    return NULL;
}

static bool swap_out_page(resident_page_t *victim){
    PTE *old_leaf = get_or_create_leaf_slot(victim->va,victim->pgdir);
    if (old_leaf==NULL||!get_attribute(*old_leaf,_PAGE_PRESENT)){
        return false;
    }
    uintptr_t page_pa = kva2pa(victim->page_kva);
    if (get_pa(*old_leaf)!=page_pa){
        return false;
    }

    int slot = alloc_swap_slot();
    if (slot<0){
        return false;
    }

    int ret = bios_sd_write((unsigned)page_pa,SECTORS_PER_PAGE,swap_slot_sector(slot));

    if (ret!=0){
        free_swap_slot(slot);
        return false;
    }
    PTE permissions = *old_leaf & (_PAGE_USER|_PAGE_READ|_PAGE_WRITE|_PAGE_EXEC);
    PTE swapped = permissions | _PAGE_SOFT;
    set_pfn(&swapped,(uint64_t)slot);
    *old_leaf = swapped;
    local_flush_tlb_page(victim->va);
    return true;

}

static bool swap_in_page(PTE *leaf,uintptr_t page_kva){
    PTE old_entry = *leaf;
    long slot = get_pfn(old_entry);
    if (get_attribute(old_entry,_PAGE_PRESENT)||
        !get_attribute(old_entry,_PAGE_SOFT)||
        slot <0 || slot>=SWAP_SLOT_COUNT||!swap_slot_used[slot]){
            return false;
    }

    uintptr_t page_pa = kva2pa(page_kva);
    int ret = bios_sd_read((unsigned)page_pa,SECTORS_PER_PAGE,swap_slot_sector((int)slot));
    if (ret!=0){
        return false;
    }

    PTE entry = old_entry & (_PAGE_USER | _PAGE_READ | _PAGE_WRITE |
                            _PAGE_EXEC);
    entry |= _PAGE_PRESENT | _PAGE_ACCESSED | _PAGE_DIRTY;
    set_pfn(&entry,page_pa >> NORMAL_PAGE_SHIFT);
    *leaf=entry;

    free_swap_slot((int)slot);
    return true;

}

uintptr_t alloc_page_on_fault(uintptr_t va,uintptr_t pgdir){

    va = ROUNDDOWN(va,PAGE_SIZE);
    PTE *leaf = get_or_create_leaf_slot(va,pgdir);

    if (leaf==NULL){
        return 0;
    }

    PTE old_entry = *leaf;
    bool swapped = get_attribute(old_entry,_PAGE_SOFT)!=0;
    if (get_attribute(old_entry,_PAGE_PRESENT)||
        (old_entry!=0 && !swapped)){
        return 0;
    }

    resident_page_t *record = select_fifo_vitcim(pgdir);
    uintptr_t page_kva;
    if (record!=NULL){
        if (!swap_out_page(record)){
            return 0;
        }
        page_kva=record->page_kva;
        list_del(&record->node);
        record->pgdir=0;

    }
    else{
        record=find_free_resident_record();
        if (record==NULL){
            return 0;
        }
        page_kva=allocUserPage(1);
        if (page_kva==0){
            return 0;
        }
    }

    if (swapped){
        if (!swap_in_page(leaf,page_kva)){
            freeUserPage(page_kva);
            return 0;
        }
    }
    else{
        map_zeroed_user_page(leaf,page_kva);
    }

    register_resident_page(record,pgdir,va,page_kva);

    return page_kva;
}

uintptr_t shm_page_get(int key)
{
    sh_page_t *page;
    uintptr_t va = SHM_BASE;
    PTE *leaf;

    for (int i = 0; i < MAX_RESIDENT_PAGES; i++) {
        if (sh_page[i].page_kva != 0 && sh_page[i].key == key) {
            page = &sh_page[i];
            goto find_va;
        }
    }
    for (int i = 0; i < MAX_RESIDENT_PAGES; i++) {
        if (sh_page[i].page_kva == 0) {
            page = &sh_page[i];
            goto find_va;
        }
    }
    printk("shm_page_get: key %d: shared page table is full\n", key);
    return 0;

find_va:
    for (int i = 0; i < SHM_PAGE_COUNT; i++) {
        leaf = get_or_create_leaf_slot(va, current_thread->process->pgdir);
        if (leaf == NULL) {
            printk("shm_page_get: key %d: cannot access leaf PTE for VA 0x%lx\n",
                   key, va);
            return 0;
        }
        if (*leaf == 0) {
            break;
        }
        va += PAGE_SIZE;
    }
    if (*leaf != 0) {
        printk("shm_page_get: key %d: no free VA in shared page window\n", key);
        return 0;
    }

    if (page->page_kva == 0) {
        uintptr_t page_kva = allocUserPage(1);
        if (page_kva == 0) {
            printk("shm_page_get: key %d: cannot allocate shared page\n", key);
            return 0;
        }
        memset((void *)page_kva, 0, PAGE_SIZE);
        page->key = key;
        page->page_kva = page_kva;
        page->map_count = 0;
    }

    PTE entry = _PAGE_PRESENT | _PAGE_USER | _PAGE_READ | _PAGE_WRITE |
                _PAGE_ACCESSED | _PAGE_DIRTY;
    set_pfn(&entry, kva2pa(page->page_kva) >> NORMAL_PAGE_SHIFT);
    *leaf = entry;
    page->map_count++;
    return va;
}

void shm_page_dt(uintptr_t addr)
{
    if (addr < SHM_BASE || addr >= SHM_BASE + SHM_PAGE_COUNT * PAGE_SIZE) {
        printk("shm_page_dt: VA 0x%lx outside shared window\n", addr);
        return;
    }
    if (addr % PAGE_SIZE != 0) {
        printk("shm_page_dt: VA 0x%lx is not page-aligned\n", addr);
        return;
    }

    pcb_t *process = current_thread->process;
    PTE *leaf = walk_leaf_slot(addr, process->pgdir, false);
    if (leaf == NULL || !get_attribute(*leaf, _PAGE_PRESENT)) {
        printk("shm_page_dt: no present mapping at VA 0x%lx\n", addr);
        return;
    }
    if (!get_attribute(*leaf, _PAGE_USER) || !get_attribute(*leaf, _PAGE_READ)) {
        printk("shm_page_dt: VA 0x%lx is not a readable user page\n", addr);
        return;
    }

    uintptr_t page_kva = pa2kva(get_pa(*leaf));
    for (int i = 0; i < MAX_RESIDENT_PAGES; i++) {
        sh_page_t *page = &sh_page[i];
        if (page->page_kva != page_kva) {
            continue;
        }
        if (page->map_count <= 0) {
            printk("shm_page_dt: key %d has invalid map count %d\n",
                   page->key, page->map_count);
            return;
        }
        *leaf = 0;
        local_flush_tlb_page(addr);
        flush_remote_tlbs(other_cpus_in_process(process));
        if (--page->map_count == 0) {
            freeUserPage(page_kva);
            memset(page, 0, sizeof(*page));
        }
        return;
    }
    printk("shm_page_dt: VA 0x%lx is not a shared page\n", addr);
}

static ptr_t userMemCurr = FREEMEM_USER;

typedef struct free_page
{
    struct free_page *next;
}free_page_t;


static free_page_t *kernel_free_list = NULL;
static free_page_t *user_free_list = NULL;
ptr_t allocKernelPage(int numPage)
{
    // align PAGE_SIZE
    if (numPage==1 && kernel_free_list!=NULL){
        free_page_t *page=kernel_free_list;
        kernel_free_list=page->next;
        return (ptr_t)page;
    }
    return allocPage(numPage);
}

ptr_t allocUserPage(int numPage)
{
    // align PAGE_SIZE
    if (numPage==1 && user_free_list!=NULL){
        free_page_t *page=user_free_list;
        user_free_list=page->next;
        return (ptr_t)page;
    }
    return allocPage(numPage);
}

void freeKernelPage(ptr_t base){
    free_page_t *page = (free_page_t *)base;
    page->next=kernel_free_list;
    kernel_free_list=page;

}

void freeUserPage(ptr_t base){
    free_page_t *page = (free_page_t *)base;
    page->next=user_free_list;
    user_free_list=page;
}

void free_thread_stack_page(uintptr_t va, uintptr_t pgdir, unsigned long other_cpus)
{
    // Thread stacks are eagerly mapped and never enter the demand-page FIFO.
    PTE *leaf = get_or_create_leaf_slot(va, pgdir);
    assert(leaf && get_attribute(*leaf, _PAGE_PRESENT));
    uintptr_t page = pa2kva(get_pa(*leaf));
    *leaf = 0;
    local_flush_tlb_page(va);
    flush_remote_tlbs(other_cpus);
    freeUserPage(page);
}

uintptr_t alloc_new_user_page(uintptr_t va,uintptr_t pgdir){
    if (va!=ROUNDDOWN(va,PAGE_SIZE)){
        return 0;
    }

    PTE *leaf = get_or_create_leaf_slot(va,pgdir);
    if (leaf==NULL || *leaf!=0){
        return 0;
    }

    return alloc_and_map_user_page(leaf);
}

bool map_io_page(uintptr_t va, uintptr_t device_pa)
{
    if (va < IO_ADDR_START || va - IO_ADDR_START >= IO_ADDR_SIZE ||
        va != ROUNDDOWN(va, PAGE_SIZE) || device_pa != ROUNDDOWN(device_pa, PAGE_SIZE)){
        return false;
    }

    PTE *leaf = walk_page_tables(va, pa2kva(PGDIR_PA), true);
    if (leaf == NULL || *leaf != 0){
        return false;
    }

    PTE entry = _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE | _PAGE_ACCESSED | _PAGE_DIRTY;
    set_pfn(&entry, device_pa >> NORMAL_PAGE_SHIFT);
    *leaf = entry;
    return true;
}

// Roll back a leaf installed by map_io_page during kernel initialization.
void unmap_io_page(uintptr_t va)
{
    PTE *leaf = walk_page_tables(va, pa2kva(PGDIR_PA), false);
    if (leaf != NULL)
        *leaf = 0;
}
