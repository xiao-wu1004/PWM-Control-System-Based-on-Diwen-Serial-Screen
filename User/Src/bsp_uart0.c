#include "../Inc/bsp_uart0.h"

#include "CH59x_common.h"
#include <string.h>

/*********************************************************************
 * @fn      UART0_Init
 *
 * @brief   初始化 UART0 作为调试串口（TX only）
 *
 * @details
 *   - 使用 UART0 默认参数（UART0_DefInit）
 *   - 仅启用 TX（PB7），RX 未使用
 *   - 典型用途：调试日志 / 抓包 / 状态打印
 *
 *   ? 注意：
 *   - UART0_SendString 是阻塞式发送
 *   - 在“实时性要求高”的系统中（如 BLE / 触摸屏）
 *     建议限频或只在调试阶段开启
 *
 * @param   none
 *
 * @return  none
 *********************************************************************/
void UART0_Init (void)
{
    /* TXD0 默认拉高（空闲态） */
    GPIOB_SetBits (bTXD0);

    /* PB7 配置为推挽输出，5mA 驱动能力 */
    GPIOB_ModeCfg (bTXD0, GPIO_ModeOut_PP_5mA);  // PB7 TXD0

    /* RX 未使用（如需接收，可取消注释并配置 bRXD0） */
    // GPIOB_ModeCfg(bRXD0, GPIO_ModeIN_PU);

    /* 使用官方库的 UART0 默认初始化 */
    UART0_DefInit();
}

/*********************************************************************
 * @fn      U0_PrintStr
 *
 * @brief   通过 UART0 发送字符串（阻塞）
 *
 * @details
 *   - 内部调用 UART0_SendString
 *   - 会一直阻塞直到字符串全部写入 FIFO
 *
 *   ? 注意：
 *   - 不要在中断中调用
 *   - 不要在高频主循环中无节制调用
 *   - 建议只用于调试 / 低频日志
 *
 * @param   s   - 以 '\\0' 结尾的字符串指针
 *
 * @return  none
 *********************************************************************/
void U0_PrintStr (const char *s)
{
    UART0_SendString ((uint8_t *)s, (uint16_t)strlen (s));
}

/*********************************************************************
 * @fn      U0_PrintHex8
 *
 * @brief   以十六进制形式打印 1 个字节（格式："AB "）
 *
 * @details
 *   - 内部使用查表法转换为 ASCII
 *   - 每个字节打印 3 个字符：高4位、低4位、空格
 *   - 仅在本文件内部使用（static）
 *
 * @param   b   - 要打印的 8 位数据
 *
 * @return  none
 *********************************************************************/
static void U0_PrintHex8 (uint8_t b)
{
    static const char hex[] = "0123456789ABCDEF";
    uint8_t out[3];

    /* 高 4 位 */
    out[0] = hex[b >> 4];
    /* 低 4 位 */
    out[1] = hex[b & 0x0F];
    /* 分隔空格 */
    out[2] = ' ';

    UART0_SendString (out, 3);
}

/*********************************************************************
 * @fn      U0_PrintHexBuf
 *
 * @brief   以十六进制形式打印一段缓冲区
 *
 * @details
 *   - 常用于：
 *       * 打印协议帧（UART / SPI / I2C）
 *       * 抓包分析
 *       * 调试未知数据流
 *   - 每个字节调用一次 U0_PrintHex8
 *   - 输出格式示例：
 *       5A A5 05 82 08 00
 *
 *   ? 注意：
 *   - 这是阻塞 + O(n) 循环
 *   - 大数据量时请谨慎使用
 *
 * @param   buf - 数据缓冲区指针
 * @param   len - 缓冲区长度（字节）
 *
 * @return  none
 *********************************************************************/
void U0_PrintHexBuf (const uint8_t *buf, uint16_t len)
{
    for (uint16_t i = 0; i < len; i++)
    {
        U0_PrintHex8 (buf[i]);
    }
}
