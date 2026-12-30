#include <assert.h>
#include <elf.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define KERNEL_IMAGE_FILE "./kernel_image"
#define APP_IMAGE_FILE "./app_image"
#define ARGS "[--extended] [--vm] <bootblock> <executable-file> ..."

#define SECTOR_SIZE 512
#define BOOT_LOADER_SIG_OFFSET 0x1fe
#define OS_SIZE_LOC (BOOT_LOADER_SIG_OFFSET - 2)
#define APP_NUM_LOC (OS_SIZE_LOC-2)
#define APP_INFO_LOC (APP_NUM_LOC-4)
#define BOOT_LOADER_SIG_1 0x55
#define BOOT_LOADER_SIG_2 0xaa
#define APP_BASE_LOC (APP_INFO_LOC-4)
#define TASK_SIZE 0x40000ULL

#define NBYTES2SEC(nbytes) (((nbytes) / SECTOR_SIZE) + ((nbytes) % SECTOR_SIZE != 0))

/* TODO: [p1-task4] design your own task_info_t */
typedef struct {
    char name[32];
    uint32_t imageoffset;
    uint32_t app_size;
    uint64_t app_entry_loc;

    uint64_t mem_size;
} task_info_t;

#define TASK_MAXNUM 16
static task_info_t taskinfo[TASK_MAXNUM];

/* structure to store command line options */
static struct {
    int vm;
    int extended;
} options;

/* prototypes of local functions */
static void create_image(int nfiles, char *files[]);
static void error(char *fmt, ...);
static void read_ehdr(Elf64_Ehdr *ehdr, FILE *fp);
static void read_phdr(Elf64_Phdr *phdr, FILE *fp, int ph, Elf64_Ehdr ehdr);
static uint64_t get_entrypoint(Elf64_Ehdr ehdr);
static uint32_t get_filesz(Elf64_Phdr phdr);
static uint32_t get_memsz(Elf64_Phdr phdr);
static void write_segment(Elf64_Phdr phdr, FILE *fp, FILE *img, int *phyaddr);
static void write_padding(FILE *img, int *phyaddr, int new_phyaddr);
static void write_img_info(int nbytes_kernel, task_info_t *taskinfo,
                           short tasknum, FILE *img);

int main(int argc, char **argv)
{
    char *progname = argv[0];

    /* process command line options */
    options.vm = 0;
    options.extended = 0;
    while ((argc > 1) && (argv[1][0] == '-') && (argv[1][1] == '-')) {
        char *option = &argv[1][2];

        if (strcmp(option, "vm") == 0) {
            options.vm = 1;
        } else if (strcmp(option, "extended") == 0) {
            options.extended = 1;
        } else {
            error("%s: invalid option\nusage: %s %s\n", progname,
                  progname, ARGS);
        }
        argc--;
        argv++;
    }
    if (options.vm == 1) {
        error("%s: option --vm not implemented\n", progname);
    }
    if (argc < 3) {
        /* at least 3 args (createimage bootblock main) */
        error("usage: %s %s\n", progname, ARGS);
    }
    create_image(argc - 1, argv + 1);
    return 0;
}

/* TODO: [p1-task4] assign your task_info_t somewhere in 'create_image' */
static void create_image(int nfiles, char *files[])
{
    int tasknum = nfiles - 2;

    if (tasknum > TASK_MAXNUM) {
        error("too many applications\n");
    }
    int nbytes_kernel = 0;
    int kernel_offset = 0;
    int app_offset = 0;
    FILE *fp = NULL;
    FILE *kernel_img;
    FILE *app_img;
    Elf64_Ehdr ehdr;
    Elf64_Phdr phdr;

    /* open the image file */
    kernel_img = fopen(KERNEL_IMAGE_FILE,"wb");
    assert(kernel_img != NULL);
    app_img = fopen(APP_IMAGE_FILE,"wb");
    assert(app_img != NULL);

    /* for each input file */
    for (int fidx = 0; fidx < nfiles; ++fidx) {

        int taskidx = fidx - 2;

        /* open input file */
        fp = fopen(*files, "r");
        assert(fp != NULL);

        /* read ELF header */
        read_ehdr(&ehdr, fp);
        printf("0x%04lx: %s\n", ehdr.e_entry, *files);
        

        if (taskidx>=0){
            taskinfo[taskidx].app_entry_loc=ehdr.e_entry;
            taskinfo[taskidx].imageoffset=app_offset;
            if (strlen(*files) >= sizeof(taskinfo[taskidx].name)) {
                error("application name too long: %s\n", *files);
            }

            strcpy(taskinfo[taskidx].name, *files);
            /* for each program header */
            for (int ph = 0; ph < ehdr.e_phnum; ph++) {

                /* read program header */
                read_phdr(&phdr, fp, ph, ehdr);

                if (phdr.p_type != PT_LOAD || phdr.p_memsz == 0) continue;

                /* load_task_img maps from e_entry through the last byte of BSS. */
                if (phdr.p_vaddr < ehdr.e_entry) {
                    error("%s: load segment starts below application entry\n", *files);
                }
                uint64_t offset = phdr.p_vaddr - ehdr.e_entry;
                if (offset >= TASK_SIZE || phdr.p_memsz > TASK_SIZE - offset) {
                    error("%s: application memory size exceeds task slot\n", *files);
                }
                uint64_t end = offset + phdr.p_memsz;
                if (end > taskinfo[taskidx].mem_size) {
                    taskinfo[taskidx].mem_size = end;
                }
                /* write segment to the image */
                write_segment(phdr, fp, app_img, &app_offset);

            }
            taskinfo[taskidx].app_size=app_offset-taskinfo[taskidx].imageoffset;
            
        }
        else {
            /* for each program header */
            for (int ph = 0; ph < ehdr.e_phnum; ph++) {

                /* read program header */
                read_phdr(&phdr, fp, ph, ehdr);

                if (phdr.p_type != PT_LOAD) continue;

                /* write segment to the image */
                write_segment(phdr, fp, kernel_img, &kernel_offset);

                /* update nbytes_kernel */
                if (strcmp(*files, "main") == 0) {
                    nbytes_kernel += get_filesz(phdr);
                }
            }
        }
        

        /* write padding bytes */
        /**
         * TODO:
         * 1. [p1-task3] do padding so that the kernel and every app program
         *  occupies the same number of sectors
         * 2. [p1-task4] only padding bootblock is allowed!
         */
        if (fidx == 0) {
            if (kernel_offset > APP_BASE_LOC) {
                error("bootblock overlaps image metadata\n");
            }

            write_padding(kernel_img, &kernel_offset, SECTOR_SIZE);
        }
        

        fclose(fp);
        files++;
    }
    write_img_info(nbytes_kernel, taskinfo, tasknum, kernel_img);
    fclose(kernel_img);
    fclose(app_img);
}

static void read_ehdr(Elf64_Ehdr * ehdr, FILE * fp)
{
    int ret;

    ret = fread(ehdr, sizeof(*ehdr), 1, fp);
    assert(ret == 1);
    assert(ehdr->e_ident[EI_MAG1] == 'E');
    assert(ehdr->e_ident[EI_MAG2] == 'L');
    assert(ehdr->e_ident[EI_MAG3] == 'F');
}

static void read_phdr(Elf64_Phdr * phdr, FILE * fp, int ph,
                      Elf64_Ehdr ehdr)
{
    int ret;

    fseek(fp, ehdr.e_phoff + ph * ehdr.e_phentsize, SEEK_SET);
    ret = fread(phdr, sizeof(*phdr), 1, fp);
    assert(ret == 1);
    if (options.extended == 1) {
        printf("\tsegment %d\n", ph);
        printf("\t\toffset 0x%04lx", phdr->p_offset);
        printf("\t\tvaddr 0x%04lx\n", phdr->p_vaddr);
        printf("\t\tfilesz 0x%04lx", phdr->p_filesz);
        printf("\t\tmemsz 0x%04lx\n", phdr->p_memsz);
    }
}

static uint64_t get_entrypoint(Elf64_Ehdr ehdr)
{
    return ehdr.e_entry;
}

static uint32_t get_filesz(Elf64_Phdr phdr)
{
    return phdr.p_filesz;
}

static uint32_t get_memsz(Elf64_Phdr phdr)
{
    return phdr.p_memsz;
}

static void write_segment(Elf64_Phdr phdr, FILE *fp, FILE *img, int *phyaddr)
{
    if (phdr.p_memsz != 0 && phdr.p_type == PT_LOAD) {
        /* write the segment itself */
        /* NOTE: expansion of .bss should be done by kernel or runtime env! */
        if (options.extended == 1) {
            printf("\t\twriting 0x%04lx bytes\n", phdr.p_filesz);
        }
        fseek(fp, phdr.p_offset, SEEK_SET);
        while (phdr.p_filesz-- > 0) {
            fputc(fgetc(fp), img);
            (*phyaddr)++;
        }
    }
}

static void write_padding(FILE *img, int *phyaddr, int new_phyaddr)
{
    if (options.extended == 1 && *phyaddr < new_phyaddr) {
        printf("\t\twrite 0x%04x bytes for padding\n", new_phyaddr - *phyaddr);
    }

    while (*phyaddr < new_phyaddr) {
        fputc(0, img);
        (*phyaddr)++;
    }
}

static void write_img_info(int nbytes_kernel, task_info_t *taskinfo,
                           short tasknum, FILE * img)
{
    // TODO: [p1-task3] & [p1-task4] write image info to some certain places
    // NOTE: os size, infomation about app-info sector(s) ...

    //写入app_info
    long app_info_offset = ftell(img);
    if (app_info_offset<0){
        error("cannot get app info offset\n");
    }
    if ((uint64_t)app_info_offset > UINT32_MAX) {
        error("app info offset exceeds 32-bit field\n");
    }


    fwrite(taskinfo,sizeof(task_info_t),tasknum,img);

    long kernel_img_size = ftell(img);

    if (kernel_img_size < 0){
        error("cannot get kernel image size\n");
    }

    uint64_t app_base = NBYTES2SEC((uint64_t)kernel_img_size);

    if (app_base>UINT32_MAX){
        error("application base sector exceeds 32-bit field\n");
    }
    //加载app_base动态位置
    uint32_t app_base_sector = (uint32_t)app_base;
    fseek(img,APP_BASE_LOC,SEEK_SET);
    for (int i=0;i<4;i++){
        fputc((app_base_sector>>(8*i))&0xff,img);
    }
    //加载app_info偏移
    fseek(img, APP_INFO_LOC, SEEK_SET);

    uint32_t offset = (uint32_t)app_info_offset;
    for (int i = 0; i < 4; ++i) {
        fputc((offset >> (8 * i)) & 0xff, img);
    }


    //加载应用数量
    fseek(img,APP_NUM_LOC,SEEK_SET);
    fputc(tasknum & 0xff,img);
    fputc((tasknum >> 8) &0xff,img);

    //加载内核占用扇区
    int kernel_sectors=NBYTES2SEC(nbytes_kernel);
    fseek(img,OS_SIZE_LOC,SEEK_SET);
    fputc(kernel_sectors&0xff,img);
    fputc((kernel_sectors>>8)&0xff,img);

    fseek(img,BOOT_LOADER_SIG_OFFSET,SEEK_SET);
    fputc(BOOT_LOADER_SIG_1,img);
    fputc(BOOT_LOADER_SIG_2,img);
    
}

/* print an error message and exit */
static void error(char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    if (errno != 0) {
        perror(NULL);
    }
    exit(EXIT_FAILURE);
}
