/**
 * X-HiBer NeoKeil Debug 板级测试固件（STM32F407ZGT6）
 *
 * 目的：不依赖任何外设，只提供可断点、可观察的全局变量/结构体/类对象，
 *       用于验证 GDB/MI 调试链路（断点、单步、表达式、结构体树、实例查询）。
 *
 * 构建：arm-none-eabi-gcc，见同目录 build.ps1 / README.md
 */

#include <stdint.h>

extern "C"
{
    /* 最小启动文件需要的系统初始化（HSI 16MHz，只开 FPU） */
    void SystemInit(void)
    {
        /* SCB->CPACR：不依赖 CMSIS 头文件，直接访问 */
        volatile uint32_t* cpacr = (volatile uint32_t*)0xE000ED88UL;
        *cpacr |= (0xFU << 20); /* CP10/CP11 full access */
    }

    void demo_step(void);
    void never_called(void);
}

/* ---------------- 被调试的全局对象 ---------------- */

volatile uint32_t g_counter = 0;       /* 简单计数器 */
volatile uint32_t g_heartbeat = 0;     /* 每秒 +1（近似） */

typedef struct
{
    uint32_t magic;
    float pitch;
    float kp;
    int32_t mode;
    char name[16];
} demo_t;

demo_t g_demo = {0xA5A5A5A5u, 0.25f, 1.5f, 1, "neo"};

class Controller
{
 public:
    float kp;
    float ki;
    float kd;
    int32_t state;
    float target;
    float feedback;
    float output;

    void step()
    {
        const float err = target - feedback;
        output = kp * err;
        feedback += output * 0.001f;
    }
};

Controller g_ctrl{2.0f, 0.1f, 0.01f, 1, 0.5f, 0.0f, 0.0f};

static void busy_delay(uint32_t loops)
{
    volatile uint32_t n = loops;
    while (n != 0U)
    {
        n = n - 1U;
        __asm volatile("nop");
    }
}

/* 断点目标 1：每轮循环调用 */
void demo_step(void)
{
    g_counter = g_counter + 1U;
    g_demo.pitch += 0.0001f;
    if (g_demo.pitch > 3.14f)
    {
        g_demo.pitch = -3.14f;
    }
    g_ctrl.step();
}

/* 断点目标 2：从不调用，用于验证“未命中”与函数入口断点 */
void never_called(void)
{
    g_demo.mode = 0xDEADBEEF;
}

extern "C" int main(void)
{
    for (;;)
    {
        demo_step();
        busy_delay(20000U);
        if ((g_counter % 5000U) == 0U)
        {
            g_heartbeat = g_heartbeat + 1U;
        }
    }
}
