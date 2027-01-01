#ifndef ND_NETDIAG_ELEVATED_H
#define ND_NETDIAG_ELEVATED_H

/* 提权辅助进程入口：读取请求 JSON（--netdiag-elevated <请求文件>），
 * 执行 ping / traceroute，把结果 JSON 写入 <请求文件>.out。
 * 返回 0 表示已成功处理并写出结果文件。 */
int nd_netdiag_elevated_main(const char *request_path);

#endif /* ND_NETDIAG_ELEVATED_H */
