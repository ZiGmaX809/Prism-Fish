/**
 * @file af_ble_internal.h
 * @brief BLE 模块的内部接口：只供 af_ble.c（连接 / Notify / 队列）和
 *        af_ble_cmd.c（指令解析）两个文件互相调用。
 *
 * 模块外请只用 af_ble.h 里的公开接口，不要 include 本文件。
 */

#ifndef AF_BLE_INTERNAL_H
#define AF_BLE_INTERNAL_H

#include <stddef.h>

#include "af_ble.h"

#if CONFIG_AF_BLE_ENABLE

/** 一条指令的最大长度（字节，含结尾 '\0'）。af_ble.c 收包、af_ble_cmd.c 解析都以此为准 */
#define AF_BLE_CMD_BUF_MAX 128

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 解析手机写入 CMD 特征的一条指令（JSON 或纯文本），必要时塞进命令队列。
 *        运行在 NimBLE Host 任务上，只做"解析 + 入队"。实现见 af_ble_cmd.c。
 */
void af_ble_cmd_handle(const char *raw, size_t len);

/**
 * @brief 把一条指令放进命令队列（队列满则丢弃并告警），并请求尽快推送一次状态。
 *        实现见 af_ble.c。
 */
void af_ble_enqueue_cmd(const af_ble_cmd_t *cmd);

#ifdef __cplusplus
}
#endif

#endif /* CONFIG_AF_BLE_ENABLE */

#endif /* AF_BLE_INTERNAL_H */
