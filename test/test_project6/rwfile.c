#include <stdio.h>
#include <string.h>
#include <unistd.h>

static char buff[64];

int main(void)
{
    int fd = sys_open("1.txt", O_RDWR);
    if (fd < 0) {
        printf("Cannot open 1.txt. Create it with touch first.\n");
        return 1;
    }

    // write 'hello world!' * 10
    for (int i = 0; i < 10; i++)
    {
        if (sys_write(fd, "hello world!\n", 13) != 13) {
            printf("Short write to 1.txt\n");
            sys_close(fd);
            return 1;
        }
    }

    // read
    for (int i = 0; i < 10; i++)
    {
        if (sys_read(fd, buff, 13) != 13 || strncmp(buff, "hello world!\n", 13)) {
            printf("Readback failed at line %d\n", i + 1);
            sys_close(fd);
            return 1;
        }
        for (int j = 0; j < 13; j++)
        {
            printf("%c", buff[j]);
        }
    }

    sys_close(fd);

    return 0;
}
