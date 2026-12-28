/**
 * @file wifi_udp_client.c
 * @brief 成员 2 Hi3861 Wi-Fi STA 联网、DHCP 取址与 lwIP UDP JSON 发送驱动
 * @note 严格实现冻结头文件 include/wifi_udp_client.h 中的两个对外接口：
 *       1) cane_wifi_udp_init(ssid, password, port)
 *       2) cane_udp_send_json(json_payload, len)
 * @note 支持后台自动重连：重复调用 cane_wifi_udp_init 不会重复注册事件回调或占满 Wi-Fi 配置槽
 */

#include "wifi_udp_client.h"    /* 冻结对外接口声明 */
#include <stdbool.h>            /* 引入 bool / true / false */
#include <stdio.h>              /* 引入 printf 串口日志输出 */
#include <string.h>             /* 引入 strlen / memcpy / memset */
#include <unistd.h>             /* 引入 sleep 秒级阻塞等待 */
#include "wifi_device.h"        /* OpenHarmony Wi-Fi STA 管理接口 (EnableWifi/AddDeviceConfig/ConnectTo/RemoveDevice) */
#include "wifi_event.h"         /* OpenHarmony Wi-Fi 事件回调结构体 WifiEvent */
#include "lwip/sockets.h"       /* lwIP BSD Socket 接口 (socket/setsockopt/sendto/close) */
#include "lwip/netifapi.h"      /* lwIP 线程安全网卡与 DHCP 接口 (netifapi_dhcp_start/stop/is_bound) */
#include "lwip/ip4_addr.h"      /* IPv4 地址类型 ip4_addr_t */
#include "lwip/inet.h"          /* htons / inet_addr / inet_ntop 字节序与地址转换 */

/* ==================== 1. 网络参数宏定义 ==================== */
#define CANE_WLAN_IFNAME        "wlan0"             /* Hi3861 Wi-Fi STA 网卡固定名称 */
/*
 * UDP 目标 IP 地址：
 * - 默认 "255.255.255.255" 全网段广播：电脑端换热点 IP 也免重烧，开箱即收；
 *   但在部分手机热点下 Wi-Fi 广播帧无 MAC 层重传，实测约有 15% 左右丢包。
 * - 正式答辩/录高精度轨迹时，可按现场电脑在 PathGuard_Net 热点下的实际单播 IP 临时替换（如 "<PC_IP>"），
 *   可将无线丢包率降至 < 1%。
 */
#define CANE_UDP_TARGET_IP      "255.255.255.255"
#define CANE_WIFI_TIMEOUT_S     15                  /* 连接热点或等待 DHCP 分配 IP 的最大超时秒数 */

/* ==================== 2. 模块私有持久化状态 ==================== */
/* volatile 不可省：s_wifi_connected 由 Wi-Fi 驱动回调线程修改，主发送线程与等待循环实时读取 */
static volatile int s_wifi_connected = 0;           /* 1=已关联热点, 0=未连接或已断开 */
static volatile int s_udp_sock = -1;                /* lwIP UDP 套接字描述符，-1 表示未就绪 */
static bool s_event_registered = false;             /* 标记事件回调是否已注册，防止重连时重复注册失败 */
static int s_net_id = -1;                           /* 记录上次 AddDeviceConfig 分配的配置槽 ID，重连前先清理 */
static WifiEvent s_wifi_event = {0};                /* 必须为 static：驱动只保存指针，局部变量离开作用域会变野指针 */
static struct sockaddr_in s_dest_addr;              /* 缓存目标主机 IPv4 地址与端口（网络大端字节序） */

/* ==================== 3. Wi-Fi 连接状态事件回调与等待辅助 ==================== */

/* OpenHarmony Wi-Fi 驱动在连接建立或断开时异步回调本函数 */
static void on_wifi_conn_changed(int state, WifiLinkedInfo *info) {
    if (info == NULL) {                             /* 防空指针保护 */
        return;
    }
    /* 注意：OpenHarmony Hi3861 SDK 头文件中的宏拼写确实是 WIFI_STATE_AVALIABLE（官方拼写如此，勿改） */
    if (state == WIFI_STATE_AVALIABLE) {
        s_wifi_connected = 1;                       /* 置位已关联热点标志 */
        printf("[WiFi] AP connected!\r\n");         /* 打印上线提示 */
    } else {
        s_wifi_connected = 0;                       /* 断线立即清零，阻止发送线程继续发无效包 */
        printf("[WiFi] AP disconnected (state=%d)\r\n", state);
    }
}

/* 阻塞轮询等待 Wi-Fi 关联热点成功，最多等待 timeout_sec 秒 */
static int wait_wifi_connected(int timeout_sec) {
    for (int i = 0; i < timeout_sec; ++i) {         /* 每秒检查一次连接标志 */
        if (s_wifi_connected == 1) {
            return 0;                               /* 已连上热点，立即返回成功 */
        }
        sleep(1);                                   /* 让出 CPU 1 秒，不阻塞 50Hz 主采集线程 */
    }
    return (s_wifi_connected == 1) ? 0 : -1;        /* 超时前做最后一次检查 */
}

/* 安全关闭并置空旧的 UDP Socket（先发布 -1 再 close，避免与 50Hz 发送线程并发竞争） */
static void close_udp_socket_safe(void) {
    const int old_sock = s_udp_sock;                /* 取出当前 socket 句柄 */
    s_udp_sock = -1;                                /* 先将全局句柄置无效，令 cane_udp_send_json 立刻短路返回 */
    if (old_sock >= 0) {
        (void)close(old_sock);                      /* 释放 lwIP 底层 socket 资源 */
    }
}

/* ==================== 4. 冻结对外接口实现 ==================== */

/* 连接指定 Wi-Fi 热点、通过 DHCP 获取 IP 并创建可广播的 UDP 发送 Socket（支持失败后反复重连调用） */
int cane_wifi_udp_init(const char *ssid, const char *password, uint16_t port) {
    /* 1. 入口参数合法性检查（防空指针、空 SSID、非法端口及字符串越界） */
    if (ssid == NULL || ssid[0] == '\0' || port == 0U) {
        return -1;
    }
    const size_t ssid_len = strlen(ssid);           /* 计算热点名长度 */
    if (ssid_len >= WIFI_MAX_SSID_LEN) {            /* 必须留出 '\0' 结尾，故用 >= */
        return -1;
    }
    if (password != NULL && strlen(password) >= WIFI_MAX_KEY_LEN) {
        return -1;                                  /* 密码长度超限 */
    }

    /* 2. 重连前清理上一轮可能遗留的 Socket 与连接标志 */
    close_udp_socket_safe();                        /* 关闭旧 UDP 套接字 */
    s_wifi_connected = 0;                           /* 重置关联状态 */

    /* 3. 仅首次初始化时向 Wi-Fi 协议栈注册状态变更回调，避免重连时重复注册报错 */
    if (!s_event_registered) {
        memset(&s_wifi_event, 0, sizeof(s_wifi_event));
        s_wifi_event.OnWifiConnectionChanged = on_wifi_conn_changed;
        if (RegisterWifiEvent(&s_wifi_event) != WIFI_SUCCESS) {
            printf("[WiFi] RegisterWifiEvent failed\r\n");
            return -1;
        }
        s_event_registered = true;                  /* 标记回调已注册成功 */
    }

    /* 4. 确保 Hi3861 Wi-Fi STA 射频模块已使能 */
    if (IsWifiActive() != WIFI_STA_ACTIVE) {
        if (EnableWifi() != WIFI_SUCCESS) {
            printf("[WiFi] EnableWifi failed\r\n");
            return -1;
        }
    }

    /* 5. 若此前已添加过热点配置，先断开并删除旧配置槽，防止多次重连占满 SDK 配置表 */
    if (s_net_id >= 0) {
        (void)Disconnect();                         /* 主动断开旧连接 */
        (void)RemoveDevice(s_net_id);               /* 释放旧配置槽位 */
        s_net_id = -1;
    }

    /* 6. 填充热点 SSID、密码与加密方式（支持 WPA/WPA2-PSK 与无密码 OPEN 热点） */
    WifiDeviceConfig cfg;
    memset(&cfg, 0, sizeof(cfg));                   /* 结构体全零初始化 */
    memcpy(cfg.ssid, ssid, ssid_len + 1U);          /* 拷贝热点名及结尾 '\0' */
    if (password != NULL && password[0] != '\0') {
        const size_t pwd_len = strlen(password);
        memcpy(cfg.preSharedKey, password, pwd_len + 1U); /* 拷贝热点密码 */
        cfg.securityType = WIFI_SEC_TYPE_PSK;       /* 常规个人热点 WPA/WPA2-PSK */
    } else {
        cfg.securityType = WIFI_SEC_TYPE_OPEN;      /* 无密码开放热点 */
    }

    /* 7. 写入热点配置并发起关联，随后等待回调置位 s_wifi_connected */
    int net_id = -1;
    if (AddDeviceConfig(&cfg, &net_id) != WIFI_SUCCESS) {
        printf("[WiFi] AddDeviceConfig failed\r\n");
        return -1;
    }
    s_net_id = net_id;                              /* 记录槽位 ID 以便下次重连释放 */
    if (ConnectTo(net_id) != WIFI_SUCCESS) {
        printf("[WiFi] ConnectTo(%d) failed\r\n", net_id);
        return -1;
    }
    if (wait_wifi_connected(CANE_WIFI_TIMEOUT_S) != 0) {
        printf("[WiFi] connect AP '%s' timeout\r\n", ssid);
        return -1;
    }

    /* 8. 查找 wlan0 网卡句柄并重启 DHCP 客户端获取局域网 IP */
    struct netif *iface = netifapi_netif_find(CANE_WLAN_IFNAME);
    if (iface == NULL) {
        printf("[WiFi] netif '%s' not found\r\n", CANE_WLAN_IFNAME);
        return -1;
    }
    (void)netifapi_dhcp_stop(iface);                /* 重连时先停掉旧 DHCP 租约状态机 */
    (void)netifapi_dhcp_start(iface);               /* 向热点路由器发起 DHCP 请求 */

    for (int i = 0; i < CANE_WIFI_TIMEOUT_S; ++i) {
        if (netifapi_dhcp_is_bound(iface) == ERR_OK) {
            break;                                  /* 已成功拿到局域网 IP */
        }
        if (s_wifi_connected == 0) {
            printf("[WiFi] AP dropped during DHCP\r\n");
            return -1;                              /* 等待期间若热点断开则提前退出，避免白等 */
        }
        sleep(1);                                   /* 每秒轮询一次 DHCP 绑定状态 */
    }
    if (netifapi_dhcp_is_bound(iface) != ERR_OK) {
        printf("[WiFi] DHCP timeout\r\n");
        return -1;
    }

    /* 9. 读取并串口打印本机获得的 IPv4 地址（便于核对局域网段） */
    ip4_addr_t ip = {0};
    ip4_addr_t mask = {0};
    ip4_addr_t gw = {0};
    char ip_str[16] = {0};
    if (netifapi_netif_get_addr(iface, &ip, &mask, &gw) == ERR_OK) {
        (void)inet_ntop(AF_INET, &ip, ip_str, (socklen_t)sizeof(ip_str));
        printf("[WiFi] DHCP IP: %s -> UDP %s:%u\r\n",
               ip_str, CANE_UDP_TARGET_IP, (unsigned int)port);
    }

    /* 10. 创建 IPv4 UDP 套接字（AF_INET=IPv4, SOCK_DGRAM=无连接 UDP 数据报） */
    int new_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (new_sock < 0) {
        printf("[WiFi] socket(AF_INET, SOCK_DGRAM) failed\r\n");
        return -1;
    }

    /* 11. 开启 SO_BROADCAST 广播权限（lwIP 开启了 IP_SOF_BROADCAST 校验，不设则发 255.255.255.255 会失败） */
    int broadcast_en = 1;
    if (setsockopt(new_sock, SOL_SOCKET, SO_BROADCAST,
                   &broadcast_en, (socklen_t)sizeof(broadcast_en)) < 0) {
        printf("[WiFi] setsockopt(SO_BROADCAST) failed\r\n");
        (void)close(new_sock);                      /* 释放刚申请的套接字防句柄泄漏 */
        return -1;
    }

    /* 12. 先填好目标地址结构体，最后再原子发布 s_udp_sock 供 50Hz 主线程安全发送 */
    memset(&s_dest_addr, 0, sizeof(s_dest_addr));   /* 清零地址结构 */
    s_dest_addr.sin_family = AF_INET;               /* IPv4 地址族 */
    s_dest_addr.sin_port = htons(port);             /* 主机字节序端口转网络大端字节序 (8888) */
    s_dest_addr.sin_addr.s_addr = inet_addr(CANE_UDP_TARGET_IP); /* 点分十进制字符串转 32 位网络 IP */
    s_udp_sock = new_sock;                          /* 全部配置就绪后再暴露句柄给发送函数 */
    return 0;                                       /* Wi-Fi + DHCP + UDP 全部初始化成功 */
}

/* 将一帧单行紧凑 JSON 字符串以 UDP 数据报发送到上位机端口 8888 */
int cane_udp_send_json(const char *json_payload, size_t len) {
    const int sock = s_udp_sock;                    /* 读取本地快照，避免中途被重连线程修改句柄 */
    if (sock < 0 || json_payload == NULL || len == 0U || s_wifi_connected == 0) {
        return -1;                                  /* 未联网、句柄无效或入参为空直接返回失败 */
    }
    const ssize_t sent = sendto(sock, json_payload, len, 0,
                                (const struct sockaddr *)&s_dest_addr,
                                (socklen_t)sizeof(s_dest_addr));
    return (sent < 0) ? -1 : (int)sent;             /* 返回实际发送字节数，失败返回 -1 */
}
