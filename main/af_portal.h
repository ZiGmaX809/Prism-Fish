/**
 * @file af_portal.h
 * @brief 配网热点辅助模块：通配 DNS 应答器 + 内置配网页面（被 af_wifi.c 调用）。
 *
 * 为什么需要通配 DNS：手机连上设备热点后，系统会悄悄访问
 * connectivitycheck.gstatic.com / captive.apple.com 等探测地址判断是否
 * "需要登录"。把这些域名全部解析到设备自身（192.168.4.1），再配合 HTTP
 * 302 跳转（见 af_wifi.c 的 404 兜底处理器），手机就会自动弹出配网页，
 * 用户不用手动打开浏览器输地址。
 */

#ifndef AF_PORTAL_H
#define AF_PORTAL_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 启动通配 DNS 应答器（UDP 53 端口，所有查询都回应 A 记录 192.168.4.1）。
 *
 * 幂等：重复调用只会启动一个任务。停止用 @ref af_portal_stop_dns，
 * 应答任务会在 0.5 秒内自行退出。
 */
void af_portal_start_dns(void);

/** @brief 停止通配 DNS 应答器（离开配网模式时调用；非阻塞）。 */
void af_portal_stop_dns(void);

/** @return 配网页 HTML（静态字符串，含 WiFi 扫描列表与密码输入）。 */
const char *af_portal_setup_page(void);

#ifdef __cplusplus
}
#endif

#endif /* AF_PORTAL_H */
