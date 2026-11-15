#include <os/task.h>
#include <os/string.h>
#include <os/kernel.h>
#include <type.h>
#include <os/mm.h>

static uint8_t task_loaded[TASK_MAXNUM];

uint64_t load_task_img(const char *taskname, uintptr_t pgdir)
{
    /**
     * TODO:
     * 1. [p1-task3] load task from image via task id, and return its entrypoint
     * 2. [p1-task4] load task via task name, thus the arg should be 'char *taskname'
     */
    int taskid = -1;

    for (int i=0;i<tasknum;i++){
        if (strcmp(tasks[i].name,taskname)==0){
            taskid = i;
            break;
        }
    }
    if (taskid==-1){
        return 0;
    }
    uint32_t app_size = tasks[taskid].app_size;
    uint64_t mem_size = tasks[taskid].mem_size;
    if (mem_size==0||mem_size > TASK_SIZE) {
        bios_putstr("Invalid application size.\n\r");
        return 0;
    }
    uint32_t start_sector = app_base_sector+(tasks[taskid].imageoffset)/SECTOR_SIZE;
    uint32_t offset_in_sector = (tasks[taskid].imageoffset)%SECTOR_SIZE;
    uint32_t sector_count = NBYTES2SEC(offset_in_sector+tasks[taskid].app_size);
    uint64_t dest_memory = tasks[taskid].app_entry_loc;


    static uint8_t app_buffer[NBYTES2SEC(TASK_SIZE+SECTOR_SIZE-1)*SECTOR_SIZE]__attribute__((aligned(512)));
    int ret=bios_sd_read((unsigned)(uintptr_t)app_buffer,sector_count,start_sector);
    if (ret!=0){
        bios_putstr("Failed to load app.\n\r");
        return 0;
    }
    for (uint64_t offset = 0; offset < mem_size; offset += PAGE_SIZE) {
        uintptr_t page_kva = alloc_page_helper(dest_memory + offset, pgdir);
        if (page_kva == 0) {
            return 0;
        }

        if (offset < app_size) {
            uint64_t bytes = app_size - offset;
            if (bytes > PAGE_SIZE) {
                bytes = PAGE_SIZE;
            }
            memcpy((void *)page_kva, app_buffer + offset_in_sector + offset, bytes);
        }
    }
    asm volatile("fence rw,rw" ::: "memory");
    task_loaded[taskid] = 1;
    return dest_memory;
}