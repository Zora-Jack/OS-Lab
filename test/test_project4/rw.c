#include <stdio.h>
#include <stdint.h>
#include <stdint.h>
#include <time.h>
#include <stdlib.h>
#include <unistd.h>
#include <assert.h>
#include <string.h>

int main(int argc, char* argv[])
{
	assert(argc > 1);
	srand(clock());
	long mem2 = 0;
	uintptr_t mem1 = 0;
	int curs = 0;
	int i;
	sys_move_cursor(2, 2);
	//加入swap测试
	if (argc==2 && strcmp(argv[1],"swap")==0){
		volatile unsigned long *a = (volatile unsigned long *)0x10800000UL;
		volatile unsigned long *b = (volatile unsigned long *)0x80200000UL;
		volatile unsigned long *c = (volatile unsigned long *)0xa0000320UL;

		*a = 0x1111;
		*b = 0x2222;
		*c = 0x3333;
		printf("C written, reading A\n");
		unsigned long value= *a;
		if (value!=0x1111){
			printf("swap-in failed: A=%lu\n",value);
			return 1;
		}
		printf("swap-in passed\n");
		return 0;
	}
	
	for (i = 1; i < argc; i++)
	{
		mem1 = atol(argv[i]);
		// sys_move_cursor(2, curs+i);
		mem2 = rand();
		*(long*)mem1 = mem2;
		printf("0x%lx, %ld\n", mem1, mem2);
		long actual = *(long *)mem1;
		if (actual != mem2) {
			printf("Error! addr=0x%lx expected=%ld actual=%ld\n",mem1,mem2,actual);
			return 1;
		}
	}
	//Only input address.
	//Achieving input r/w command is recommended but not required.
	printf("Success!\n");
	return 0;
}
