/*
 * Copyright (c) 2006-2019, RT-Thread Development Team
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date           Author       Notes
 * 2021-05-24                  the first version
 */

#include <rthw.h>
#include <rtthread.h>

#include "main.h"

#if defined(RT_USING_USER_MAIN) && defined(RT_USING_HEAP)
/*
 * Please modify RT_HEAP_SIZE if you enable RT_USING_HEAP
 * the RT_HEAP_SIZE max value = (sram size - ZI size), 1024 means 1024 bytes
 */
#define RT_HEAP_SIZE (16*1024)  /* 修复：1KB不足以分配main线程栈(1024B)+控制块，系统启动断言失败；改为16KB (2026-08-06) */
static rt_uint8_t rt_heap[RT_HEAP_SIZE];

RT_WEAK void *rt_heap_begin_get(void)
{
    return rt_heap;
}

RT_WEAK void *rt_heap_end_get(void)
{
    return rt_heap + RT_HEAP_SIZE;
}
#endif

void SysTick_Handler(void)
{
    rt_interrupt_enter();
    
    rt_tick_increase();

    rt_interrupt_leave();
}

#ifdef RT_USING_FINSH
#include <finsh.h>
static void reboot(uint8_t argc, char **argv)
{
    rt_hw_cpu_reset();
}
MSH_CMD_EXPORT(reboot, Reboot System);
#endif /* RT_USING_FINSH */

/**
 * This function will initial your board.
 */
void rt_hw_board_init(void)
{
    extern void SystemClock_Config(void);

    /* 初始化SEGGER RTT用于早期调试 (2026-03-04) */
    SEGGER_RTT_Init();
    SEGGER_RTT_WriteString(0, "\n=== RT-Thread Board Init Start ===\n");

    HAL_Init();
    SEGGER_RTT_WriteString(0, "HAL_Init done\n");

    SystemClock_Config();
    SEGGER_RTT_WriteString(0, "SystemClock_Config done\n");

    SystemCoreClockUpdate();
    SEGGER_RTT_WriteString(0, "SystemCoreClockUpdate done\n");

    /*
     * 1: OS Tick Configuration
     * Enable the hardware timer and call the rt_os_tick_callback function
     * periodically with the frequency RT_TICK_PER_SECOND.
     */
    HAL_SYSTICK_Config(HAL_RCC_GetHCLKFreq()/RT_TICK_PER_SECOND);
    SEGGER_RTT_WriteString(0, "HAL_SYSTICK_Config done\n");

    /* Call components board initial (use INIT_BOARD_EXPORT()) */
#ifdef RT_USING_COMPONENTS_INIT
    SEGGER_RTT_WriteString(0, "Calling rt_components_board_init...\n");
    rt_components_board_init();  /* 取消注释以支持INIT_BOARD_EXPORT宏 (2026-03-04) */
    SEGGER_RTT_WriteString(0, "rt_components_board_init done\n");
#endif

#if defined(RT_USING_USER_MAIN) && defined(RT_USING_HEAP)
    SEGGER_RTT_WriteString(0, "Initializing heap...\n");
    rt_system_heap_init(rt_heap_begin_get(), rt_heap_end_get());
    SEGGER_RTT_WriteString(0, "Heap init done\n");
#endif

    SEGGER_RTT_WriteString(0, "=== RT-Thread Board Init Complete ===\n");
}

#ifdef RT_USING_CONSOLE

static UART_HandleTypeDef UartHandle;
static int uart_init(void)
{
    return 0;
}
INIT_BOARD_EXPORT(uart_init);

void rt_hw_console_output(const char *str)
{ 
    rt_size_t i = 0, size = 0;
    char a = '\r';

    size = rt_strlen(str);

    for (i = 0; i < size; i++)
    {
        if (*(str + i) == '\n')
        {
            SEGGER_RTT_Write(0, &a, 1);
        }
        SEGGER_RTT_Write(0, str + i, 1);
    }
}
#endif

#ifdef RT_USING_FINSH
char rt_hw_console_getchar(void)
{
		/* Note: the initial value of ch must < 0 */
    int ch = -1;
    SEGGER_RTT_Read(0, &ch, 1);
    return ch;
}
#endif
