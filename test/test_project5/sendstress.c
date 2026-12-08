#include <stdio.h>
#include <unistd.h>
#include <string.h>

/* Experimental EtherType 0x88b5. Payload starts with TX followed by
 * a six-digit sequence number so captures can be checked for gaps. */
static unsigned char frame[1514] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0x02, 0x0a, 0x35, 0x00, 0x1e, 0x53,
    0x88, 0xb5, 'T', 'X'
};

int main(int argc, char **argv)
{
    if (argc == 2 && (!strcmp(argv[1], "hold") || !strcmp(argv[1], "release"))) {
        int ok = sys_net_send(0, !strcmp(argv[1], "hold") ? -1 : -2);
        printf("[TX test] %s %s\n", argv[1], ok == 1 ? "OK" : "failed");
        return ok != 1;
    }
    if (argc != 2 || strcmp(argv[1], "80")) {
        printf("Usage: sendstress hold|80|release\n");
        return 1;
    }

    const int count = 80;
    int submitted = 0;
    for (; submitted < count; ++submitted) {
        int n = submitted;
        for (int i = 21; i >= 16; --i) {
            frame[i] = '0' + n % 10;
            n /= 10;
        }
        if (sys_net_send(frame, sizeof(frame)) != sizeof(frame))
            break;
    }
    sys_move_cursor(0, 0);
    printf("[TX] submitted %d/%d frames\n", submitted, count);
    return submitted != count;
}
