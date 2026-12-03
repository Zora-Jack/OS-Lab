#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#define FRAME_SIZE 2048

struct receiver
{
    int port;
    int row;
    uint8_t frame[FRAME_SIZE];
};

static struct receiver receivers[2]=
{
    {.port = 50001, .row = 4},
    {.port = 58688, .row = 5},
};

static void recv_thread(void *arg){
    struct receiver *rx = arg;
    unsigned int received = 0;
    unsigned int mismatches = 0;

    sys_move_cursor(0, rx->row);
    printf("[recvport] port=%d received=0 mismatches=0", rx->port);

    for (;;){
        int len = 0;
        int ret = sys_net_recv_port(rx->frame,1,&len,rx->port);
        if (ret <= 0 || ret != len || len < 54 || len > FRAME_SIZE) {
            sys_move_cursor(0, rx->row);
            printf("[recvport] port=%d receive error: ret=%d len=%d\n",
                   rx->port, ret, len);
            return;
        }

        int actual_port = ((int)rx->frame[36]<<8)|rx->frame[37];
        received++;

        if (actual_port!=rx->port){
            mismatches++;
            sys_move_cursor(0, rx->row + 3);
            printf("[recvport] mismatch: listening=%d actual=%d\n",
                   rx->port, actual_port);
        }
        if(received==1||received%16==0){
            sys_move_cursor(0, rx->row);
            printf("[recvport] port=%d received=%u mismatches=%u",
                   rx->port, received, mismatches);
        }
    }
}


int main(void){
    pthread_t first,second;

    pthread_create(&first,recv_thread,&receivers[0]);
    pthread_create(&second,recv_thread,&receivers[1]);

    pthread_join(first);
    pthread_join(second);

    return 0;
}