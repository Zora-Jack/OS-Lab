#include <os/mm.h>
#include <os/string.h>

// NOTE: A/C-core
static ptr_t kernMemCurr = FREEMEM_KERNEL;

ptr_t allocPage(int numPage)
{
    // align PAGE_SIZE
    ptr_t ret = ROUND(kernMemCurr, PAGE_SIZE);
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

void free_user_pgdir(uintptr_t pgdir){
    if (pgdir==0||pgdir==pa2kva(PGDIR_PA)){
        return;
    }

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
                if (!get_attribute(last[vpn0],_PAGE_PRESENT)){
                    continue;
                }

                uintptr_t page_kva = pa2kva(get_pa(last[vpn0]));
                freeUserPage(page_kva);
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

static PTE *get_or_alloc_next_table(PTE *entry){
    if (!get_attribute(*entry,_PAGE_PRESENT)){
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

static PTE *get_or_create_leaf_slot(uintptr_t va,uintptr_t pgdir){
    if (va>=(1ULL<<38)){
        return 0;
    }

    const uintptr_t mask = NUM_PTE_ENTRY -1;
    uintptr_t vpn2 = (va >> 30) & mask;
    uintptr_t vpn1 = (va >> 21) & mask;
    uintptr_t vpn0 = (va >> 12) & mask;
    
    PTE *root = (PTE*)pgdir;
    PTE *middle = get_or_alloc_next_table(&root[vpn2]);
    if (middle==NULL){
        return 0;
    }

    PTE *last = get_or_alloc_next_table(&middle[vpn1]);
    if (last==NULL){
        return 0;
    }

    return &last[vpn0];
}

static uintptr_t alloc_and_map_user_page(PTE *leaf){
    uintptr_t page_kva = allocUserPage(1);
    if (page_kva==0){
        return 0;
    }

    memset((void *)page_kva,0,PAGE_SIZE);
    *leaf = 0;
    set_pfn(leaf,kva2pa(page_kva)>>NORMAL_PAGE_SHIFT);
    set_attribute(leaf,_PAGE_PRESENT | _PAGE_USER |
                        _PAGE_READ | _PAGE_WRITE | _PAGE_EXEC |
                        _PAGE_ACCESSED | _PAGE_DIRTY);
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

uintptr_t alloc_page_on_fault(uintptr_t va,uintptr_t pgdir){
    PTE *leaf = get_or_create_leaf_slot(va,pgdir);

    if (leaf==NULL||get_attribute(*leaf,_PAGE_PRESENT)){
        return 0;
    }

    return alloc_and_map_user_page(leaf);
}

uintptr_t shm_page_get(int key)
{
    // TODO [P4-task4] shm_page_get:
}

void shm_page_dt(uintptr_t addr)
{
    // TODO [P4-task4] shm_page_dt:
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
