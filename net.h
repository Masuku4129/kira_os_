#ifndef KIRA_NET_H
#define KIRA_NET_H
#include <stdint.h>

/* Сеть: драйвер карты (e1000 и др.) даёт кадры Ethernet, стек ядра - ARP, IPv4, ICMP (ping), UDP, клиент DHCP.
   Обработка входящих кадров и DHCP - в потоке «net»; консоль только спрашивает. */

typedef struct netdev {
    char name[12];
    uint8_t mac[6];
    int  (*send)(struct netdev* d, const void* frame, uint32_t len);   /* 0 - кадр отдан карте */
    int  (*recv)(struct netdev* d, void* buf, uint32_t max);           /* длина кадра или 0 - пусто */
    int  (*link)(struct netdev* d);                                     /* 1 - кабель/канал есть */
    void* priv;
    struct irqwait* iw;                                                 /* прерывание приёма (0 - опрос по тику) */
    int  (*mcast_add)(struct netdev* d, const uint8_t mac[6]);          /* принимать и этот групповой MAC; 0 у карт, берущих всё */
} netdev_t;

void net_register(netdev_t* d);       /* драйвер нашёл карту; первая карта становится основной */
netdev_t* net_dev(void);              /* основная карта (0 - нет): драйвер Ring 3 не регистрирует вторую */
int  net_start(void);                 /* поток «net» и DHCP, если карта есть; число карт */

/* Чистые функции (проверяются на хосте) */
uint16_t net_csum(const void* data, uint32_t len);                 /* интернет-контрольная сумма (RFC 1071) */
int      net_parse_ip(const char* s, uint32_t* ip);                /* «10.0.2.2» -> адрес в порядке хоста; 0 - ok */

/* Команды консоли */
void netcmd_net(const char* arg);     /* состояние: карта, канал, адрес, шлюз, счётчики */
void netcmd_ping(const char* arg);    /* ping адрес [число] */
void netcmd_dns(const char* arg);     /* dns имя */
void netcmd_http(const char* arg);    /* http адрес[:порт] [путь] */
void netcmd_ping6(const char* arg);   /* ping6 адрес [число] */

/* Opaque generation-tagged TCP handles. Low three bits select one of 8 TCB slots. */
#define NET_TCP_HANDLE_SLOTS 8u
#define NET_TCP_HANDLE_SLOT_BITS 3u
#define NET_TCP_HANDLE_SLOT_MASK (NET_TCP_HANDLE_SLOTS - 1u)
#define NET_TCP_LISTEN_SLOTS 4u
#define NET_TCP_LISTEN_HANDLE_BASE 0x40000000u

static inline int net_tcp_ref_acquire(uint32_t* refs) {
    if (!refs || *refs == UINT32_MAX) return -1;
    (*refs)++;
    return 0;
}
static inline int net_tcp_ref_release(uint32_t* refs) {
    if (!refs || !*refs) return -1;
    (*refs)--;
    return 0;
}
static inline int net_tcp_slot_reusable(int is_free, uint32_t refs, uint8_t retired) {
    return is_free && refs == 0 && !retired;
}
static inline int net_tcp_generation_advance(uint16_t* generation, uint8_t* retired) {
    if (!generation || !retired || *retired) return -1;
    if (*generation == UINT16_MAX) { *retired = 1; return -1; }
    (*generation)++;
    return *generation ? 0 : -1;
}
static inline int net_tcp_handle_make(unsigned slot, uint16_t generation) {
    if (slot >= NET_TCP_HANDLE_SLOTS || !generation) return -1;
    return (int)(((uint32_t)generation << NET_TCP_HANDLE_SLOT_BITS) | slot);
}
static inline int net_tcp_handle_decode(int handle, unsigned* slot, uint16_t* generation) {
    if (handle <= 0 || !slot || !generation) return -1;
    uint32_t raw = (uint32_t)handle;
    uint32_t gen = raw >> NET_TCP_HANDLE_SLOT_BITS;
    unsigned idx = raw & NET_TCP_HANDLE_SLOT_MASK;
    if (!gen || gen > UINT16_MAX || idx >= NET_TCP_HANDLE_SLOTS) return -1;
    *slot = idx; *generation = (uint16_t)gen;
    return 0;
}
static inline int net_tcp_handle_matches(int handle, unsigned current_slot, uint16_t current_generation,
                                         int active, int closing) {
    unsigned slot; uint16_t generation;
    return !net_tcp_handle_decode(handle, &slot, &generation) && slot == current_slot &&
           generation == current_generation && active && !closing;
}
static inline int net_tcp_listener_handle_make(unsigned slot, uint16_t generation) {
    if (slot >= NET_TCP_LISTEN_SLOTS || !generation) return -1;
    return (int)(NET_TCP_LISTEN_HANDLE_BASE | ((uint32_t)generation << 2) | slot);
}
static inline int net_tcp_listener_handle_decode(int handle, unsigned* slot, uint16_t* generation) {
    if (handle < (int)NET_TCP_LISTEN_HANDLE_BASE || !slot || !generation) return -1;
    uint32_t raw = (uint32_t)handle - NET_TCP_LISTEN_HANDLE_BASE;
    if (raw > (((uint32_t)UINT16_MAX << 2) | (NET_TCP_LISTEN_SLOTS - 1u))) return -1;
    uint32_t gen = raw >> 2;
    unsigned idx = raw & 3u;
    if (!gen || idx >= NET_TCP_LISTEN_SLOTS) return -1;
    *slot = idx; *generation = (uint16_t)gen;
    return 0;
}

static inline int net_tcp_listener_handle_matches(int handle, unsigned current_slot, uint16_t current_generation,
                                                  int active, int closing) {
    unsigned slot; uint16_t generation;
    return !net_tcp_listener_handle_decode(handle, &slot, &generation) && slot == current_slot &&
           generation == current_generation && active && !closing;
}

/* Для ядра (и будущих сокетов программ): DNS и соединения TCP. Блокирующие, зовутся из потоков (не из «net»). */
int  net_dns(const char* name, uint32_t* ip);                     /* 0 - адрес найден (или name - уже адрес) */
int  tcp_connect(uint32_t ip, uint16_t port);                     /* непрозрачный дескриптор соединения или <0 */
int  tcp_connect6(const uint8_t ip[16], uint16_t port);           /* то же по IPv6 (адрес - 16 байт) */
int  tcp_listen6(uint16_t port);                                  /* непрозрачный дескриптор слушателя IPv6 */
int  tcp_peer(int h, uint8_t addr[16], uint16_t* port);           /* opaque handle; собеседник: семейство 4/6 */
int  tcp_send(int h, const void* data, uint32_t len);             /* opaque handle; отправлено байт (подтверждено) или <0 */
int  tcp_recv(int h, void* buf, uint32_t max, uint32_t timeout_ticks);   /* opaque handle; 0 - собеседник закрыл; <0 - сброс/срок */
void tcp_close(int h);                                                /* закрывает только совпадающее поколение */
int  tcp_listen(uint16_t port);                                   /* дескриптор слушателя IPv4 или <0 (-3 порт занят) */
int  tcp_accept(int l, uint32_t timeout_ticks);                   /* дескриптор соединения или <0 (-5 срок) */
void tcp_unlisten(int l);                                            /* закрывает только совпадающее поколение слушателя */

/* Системные вызовы сети для программ (syscall.c): соединение принадлежит открывшему процессу. */
enum { NET_SYS_DNS = 0, NET_SYS_CONNECT = 1, NET_SYS_SEND = 2, NET_SYS_RECV = 3, NET_SYS_CLOSE = 4,
       NET_SYS_LISTEN = 6, NET_SYS_ACCEPT = 7,            /* 5 - вызов ARGS (не сеть) */
       NET_SYS_CONNECT_SA = 8, NET_SYS_PEER = 9 };        /* вызовы 44 и 47: адрес сокета любого семейства */
int64_t net_sys(unsigned op, uint64_t a1, uint64_t a2, uint64_t a3);
void net_proc_gone(uint32_t pid);       /* процесс завершён: его соединения закрыть */
/* UDP для программ: вызовы 38-41 (open, send, recv, close); получатель/отправитель - в аргументах и заголовке
   из 8 байт перед данными при приёме (адрес 4, порт 2, длина 2 - большой порядок).
   SEND/SENDTO возвращает длину только если драйвер принял все кадры (0 для пустой датаграммы);
   отрицательный результат означает ошибку, а не подтверждение получения другой стороной. */
enum { NET_UDP_OPEN = 0, NET_UDP_SEND = 1, NET_UDP_RECV = 2, NET_UDP_CLOSE = 3,
       NET_UDP_SENDTO = 4, NET_UDP_RECVFROM = 5 };       /* вызовы 45 и 46: адрес сокета любого семейства */
/* Адрес сокета для вызовов 44-47: family 4 (адрес - первые 4 байта) или 6; порт - в порядке хоста, адрес - сетевой порядок. */
typedef struct { uint16_t family, port; uint8_t addr[16]; } ksockaddr_t;
/* Вызов 46 кладёт в буфер перед данными: ksockaddr_t отправителя (20 байт) и uint32 полной длины датаграммы (итого 24).
   Семейство сокета задаёт открытие: порт | семейство << 16 (0 или 4 - IPv4, 6 - IPv6); старые вызовы 39-40 - только IPv4. */
int64_t net_udp_sys(unsigned op, uint64_t a1, uint64_t a2, uint64_t a3);
#endif
