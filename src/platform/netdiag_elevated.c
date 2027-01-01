/* 提权辅助进程：由主进程通过 ShellExecuteEx("runas") 以管理员身份拉起，
 * 只执行一次 ping / traceroute，把结果写回文件后退出。
 * 不启动 HTTP 服务、不拿单实例锁、不加载服务配置。 */
#include "platform/netdiag_elevated.h"
#include "platform/netdiag.h"
#include "core/log.h"
#include "core/util.h"
#include "platform/platform.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int write_result_file(const char *req_path, cJSON *res)
{
    char out[700];
    char *js;
    int rc;

    if (!res)
        return -1;
    snprintf(out, sizeof(out), "%s.out", req_path);
    js = cJSON_PrintUnformatted(res);
    if (!js)
        return -1;
    rc = nd_write_file(out, js, strlen(js));
    free(js);
    return rc;
}

static cJSON *build_ping_result(const char *host, int count, int size, int timeout_ms)
{
    nd_ping_reply replies[16];
    cJSON *res, *arr;
    int n, i, ok = 0;
    uint64_t total_us = 0, min_us = 0, max_us = 0;

    n = nd_net_ping(host, count, size, timeout_ms, replies, 16);
    if (n < 0) {
        res = cJSON_CreateObject();
        cJSON_AddStringToObject(res, "error", "ping 参数不合法");
        return res;
    }
    res = cJSON_CreateObject();
    cJSON_AddStringToObject(res, "host", host);
    cJSON_AddBoolToObject(res, "elevated", 1);
    arr = cJSON_CreateArray();
    for (i = 0; i < n; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "seq", replies[i].seq);
        cJSON_AddBoolToObject(o, "ok", replies[i].ok);
        cJSON_AddNumberToObject(o, "ttl", replies[i].ttl);
        cJSON_AddNumberToObject(o, "bytes", replies[i].bytes);
        cJSON_AddNumberToObject(o, "rtt_us", (double)replies[i].rtt_us);
        cJSON_AddStringToObject(o, "addr", replies[i].addr);
        if (replies[i].err[0])
            cJSON_AddStringToObject(o, "err", replies[i].err);
        cJSON_AddItemToArray(arr, o);
        if (replies[i].ok) {
            ok++;
            total_us += replies[i].rtt_us;
            if (!min_us || replies[i].rtt_us < min_us)
                min_us = replies[i].rtt_us;
            if (replies[i].rtt_us > max_us)
                max_us = replies[i].rtt_us;
        }
    }
    cJSON_AddItemToObject(res, "replies", arr);
    cJSON_AddNumberToObject(res, "sent", n);
    cJSON_AddNumberToObject(res, "recv", ok);
    cJSON_AddNumberToObject(res, "loss_pct", n ? (double)(n - ok) * 100.0 / n : 0.0);
    cJSON_AddNumberToObject(res, "min_us", (double)min_us);
    cJSON_AddNumberToObject(res, "avg_us", ok ? (double)total_us / ok : 0.0);
    cJSON_AddNumberToObject(res, "max_us", (double)max_us);
    return res;
}

static cJSON *build_trace_result(const char *host, int max_hops, int timeout_ms)
{
    nd_hop hops[64];
    cJSON *res, *arr;
    char err[256] = "";
    int n, i;

    n = nd_net_traceroute(host, max_hops, timeout_ms, hops, 64, err, sizeof(err));
    if (n < 0) {
        res = cJSON_CreateObject();
        cJSON_AddStringToObject(res, "error", err[0] ? err : "traceroute 失败");
        return res;
    }
    res = cJSON_CreateObject();
    cJSON_AddStringToObject(res, "host", host);
    cJSON_AddBoolToObject(res, "elevated", 1);
    arr = cJSON_CreateArray();
    for (i = 0; i < n; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "ttl", hops[i].ttl);
        cJSON_AddBoolToObject(o, "ok", hops[i].ok);
        cJSON_AddNumberToObject(o, "rtt_us", (double)hops[i].rtt_us);
        cJSON_AddStringToObject(o, "addr", hops[i].addr);
        if (hops[i].err[0])
            cJSON_AddStringToObject(o, "err", hops[i].err);
        cJSON_AddItemToArray(arr, o);
    }
    cJSON_AddItemToObject(res, "hops", arr);
    return res;
}

int nd_netdiag_elevated_main(const char *request_path)
{
    void *buf = NULL;
    size_t len = 0;
    cJSON *jb = NULL, *res = NULL;
    const char *action;
    int rc = 1;

    if (!request_path || !request_path[0])
        return 1;
    if (nd_read_file(request_path, &buf, &len) != 0)
        return 1;
    jb = cJSON_Parse((const char *)buf);
    free(buf);
    if (!jb)
        return 1;

    action = cJSON_GetStringValue(cJSON_GetObjectItem(jb, "action"));
    if (action && !strcmp(action, "ping")) {
        const char *host = cJSON_GetStringValue(cJSON_GetObjectItem(jb, "host"));
        int count = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(jb, "count"));
        int size = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(jb, "size"));
        int timeout = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(jb, "timeout_ms"));
        if (!host || !host[0]) {
            res = cJSON_CreateObject();
            cJSON_AddStringToObject(res, "error", "缺少目标地址");
        } else {
            res = build_ping_result(host, count > 0 ? count : 4, size > 0 ? size : 32,
                                    timeout > 0 ? timeout : 1000);
        }
    } else if (action && !strcmp(action, "trace")) {
        const char *host = cJSON_GetStringValue(cJSON_GetObjectItem(jb, "host"));
        int max_hops = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(jb, "max_hops"));
        int timeout = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(jb, "timeout_ms"));
        if (!host || !host[0]) {
            res = cJSON_CreateObject();
            cJSON_AddStringToObject(res, "error", "缺少目标地址");
        } else {
            res = build_trace_result(host, max_hops > 0 ? max_hops : 20,
                                     timeout > 0 ? timeout : 1000);
        }
    } else {
        res = cJSON_CreateObject();
        cJSON_AddStringToObject(res, "error", "不支持的诊断动作");
    }
    cJSON_Delete(jb);

    if (res && write_result_file(request_path, res) == 0)
        rc = 0;
    if (res)
        cJSON_Delete(res);
    return rc;
}
