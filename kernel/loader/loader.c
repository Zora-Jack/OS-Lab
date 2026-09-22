#include <os/task.h>
#include <os/string.h>
#include <os/kernel.h>
#include <type.h>

uint64_t load_task_img(const char *taskname)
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
    if (app_size > TASK_SIZE) {
        bios_putstr("Application image is too large.\n\r");
        return 0;
    }
    uint32_t start_sector = app_base_sector+(tasks[taskid].imageoffset)/SECTOR_SIZE;
    uint32_t offset_in_sector = (tasks[taskid].imageoffset)%SECTOR_SIZE;
    uint32_t sector_count = NBYTES2SEC(offset_in_sector+tasks[taskid].app_size);
    uint64_t dest_memory = tasks[taskid].app_entry_loc;

    static uint8_t app_buffer[NBYTES2SEC(TASK_SIZE+SECTOR_SIZE-1)*SECTOR_SIZE]__attribute__((aligned(512)));
    bios_sd_read((unsigned)(uintptr_t)app_buffer,sector_count,start_sector);

    memcpy((uint8_t *)(uintptr_t)dest_memory,app_buffer+offset_in_sector,app_size);

    return dest_memory;
}