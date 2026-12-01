#include <stdio.h>

typedef struct
{
    int a;
    float b;
    char name[8];
} Demo;

volatile int g_counter = 0;
Demo g_demo = {42, 3.5f, "neo"};
int g_array[4] = {1, 2, 3, 4};

int main(void)
{
    for (int i = 0; i < 1000000; ++i)
    {
        g_counter = i;
        if (i == 500000)
        {
            g_demo.a = 7;
        }
    }
    printf("done\n");
    return 0;
}
