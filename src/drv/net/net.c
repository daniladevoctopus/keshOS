/**
 * 
 * @file : /src/drv/net/net.c
 * @brief : lwIP port glue - e1000 netif, DHCP with static fallback, TCP socket layer and DNS.
 * 
 * This file is a part of the Zen (ZenOS)
 * Operating System, and is released under
 * the terms of the MIT Licensing : Read
 * LICENSE at the root of the repository.
 * 
 * @copyright (c) 2026
 * @author : Rishies2010
 * 
 */

#include "net.h"
#include "e1000.h"
#include "rtl8168.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/tcp.h"
#include "lwip/dns.h"
#include "lwip/dhcp.h"
#include "lwip/timeouts.h"
#include "lwip/etharp.h"
#include "lwip/pbuf.h"
#include "netif/ethernet.h"
#include "lwip/ip4.h"
#include "lwip/icmp.h"
#include "lwip/inet_chksum.h"
#include "lwip/prot/ip.h"
#include "../../libk/core/mem.h"
#include "../../libk/string.h"
#include "../../libk/spinlock.h"
#include "../../libk/debug/log.h"
#include "../../kernel/sched.h"
#include "../hpet.h"

#define E_AGAIN 11
#define E_INTR 4
#define E_INVAL 22
#define E_ADDRINUSE 98
#define E_ADDRNOTAVAIL 99
#define E_ACCEPT_BACKLOG 16
#define E_NOMEM 12
#define E_PIPE 32
#define E_NOPROTOOPT 92
#define E_NETUNREACH 101
#define E_CONNABORTED 103
#define E_CONNRESET 104
#define E_ISCONN 106
#define E_NOTCONN 107
#define E_TIMEDOUT 110
#define E_CONNREFUSED 111
#define E_ALREADY 114
#define E_INPROGRESS 115

#define CONNECT_TIMEOUT_MS 30000
#define DHCP_FALLBACK_MS 6000
#define COPY_CHUNK 16384

enum
{
    Z_NEW = 0,
    Z_CONNECTING,
    Z_CONNECTED,
    Z_LISTENING,
    Z_DEAD
};

struct zsock
{
    struct tcp_pcb *pcb;
    int refs;
    int st;
    int err;
    int nonblock;
    int fin;
    int rd_shut;
    int wr_shut;
    struct pbuf *rx;
    uint8_t rip[4];
    uint16_t rport;
    unsigned accept_limit, accept_count;
    zsock_t *accept_head, *accept_tail, *accept_next;
};

static const struct ethernet_adapter {
    void (*mac)(uint8_t *);
    uint32_t (*link)(void);
    int (*send)(void *, size_t);
    int (*receive)(void *, size_t);
} adapters[] = {
    {e1000_get_mac_address, e1000_link_up, e1000_send_packet, e1000_receive_packet},
    {rtl8168_get_mac_address, rtl8168_link_up, rtl8168_send_packet, rtl8168_receive_packet}
};
static const struct ethernet_adapter *adapter;

static spinlock_t net_lock;
static struct netif zif;
static bool net_ready = false;
static bool addr_logged = false;
static bool fallback_done = false;
static uint32_t dhcp_started_at = 0;
static uint32_t rng_state = 0x9E3779B9u;
static uint8_t rx_scratch[2048];
static uint8_t tx_scratch[2048];

#define PING_ID 0x5A45
static uint16_t ping_seq;
static volatile uint16_t ping_got;
static uint64_t ping_rx_ns;

static void ping_snoop(const uint8_t *f, int len)
{
    if (len < 42 || f[12] != 0x08 || f[13] != 0x00 || f[23] != 1)
        return;
    int off = 14 + (f[14] & 0x0F) * 4;
    if (len < off + 8 || f[off] != 0)
        return;
    if (((f[off + 4] << 8) | f[off + 5]) != PING_ID)
        return;
    ping_rx_ns = hpet_monotonic_ns();
    ping_got = (uint16_t)((f[off + 6] << 8) | f[off + 7]);
    sched_wake_io();
}

long strtol(const char *s, char **end, int base)
{
    const char *p = s;
    int neg = 0;
    long v = 0;
    while (*p == ' ' || *p == '\t' || *p == '\n')
        p++;
    if (*p == '-' || *p == '+')
        neg = (*p++ == '-');
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
    {
        p += 2;
        base = 16;
    }
    else if (base == 0)
        base = (p[0] == '0') ? 8 : 10;
    for (;; p++)
    {
        int d;
        if (*p >= '0' && *p <= '9')
            d = *p - '0';
        else if (*p >= 'a' && *p <= 'z')
            d = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'Z')
            d = *p - 'A' + 10;
        else
            break;
        if (d >= base)
            break;
        v = v * base + d;
    }
    if (end)
        *end = (char *)p;
    return neg ? -v : v;
}

uint32_t sys_now(void)
{
    return (uint32_t)(hpet_monotonic_ns() / 1000000ULL);
}

uint32_t zen_net_rand(void)
{
    uint32_t x = rng_state;
    x ^= (uint32_t)hpet_monotonic_ns();
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x ? x : 0x9E3779B9u;
    return rng_state;
}

static uint64_t lock_net(void)
{
    return spinlock_acquire_irqsave(&net_lock);
}

static void unlock_net(uint64_t fl)
{
    spinlock_release_irqrestore(&net_lock, fl);
}

static bool addr_ready(void)
{
    return netif_is_up(&zif) && !ip4_addr_isany_val(*netif_ip4_addr(&zif));
}

bool net_is_up(void)
{
    uint64_t fl = lock_net();
    bool connected = net_ready && netif_is_link_up(&zif) && addr_ready();
    unlock_net(fl);
    return connected;
}

static err_t zif_output(struct netif *n, struct pbuf *p)
{
    (void)n;
    if (p->tot_len > sizeof(tx_scratch))
        return ERR_BUF;
    pbuf_copy_partial(p, tx_scratch, p->tot_len, 0);
    return adapter->send(tx_scratch, p->tot_len) < 0 ? ERR_IF : ERR_OK;
}

static err_t zif_init(struct netif *n)
{
    n->name[0] = 'z';
    n->name[1] = 'n';
    n->output = etharp_output;
    n->linkoutput = zif_output;
    n->mtu = 1500;
    n->hwaddr_len = 6;
    adapter->mac(n->hwaddr);
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_LINK_UP;
    return ERR_OK;
}

static int drain_rx(void)
{
    int n = 0;
    while (n < 64)
    {
        int got = adapter->receive(rx_scratch, sizeof(rx_scratch));
        if (got <= 0)
            break;
        n++;
        ping_snoop(rx_scratch, got);
        struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)got, PBUF_POOL);
        if (!p)
            continue;
        pbuf_take(p, rx_scratch, (u16_t)got);
        if (zif.input(p, &zif) != ERR_OK)
            pbuf_free(p);
    }
    return n;
}

static void apply_static(const uint8_t ip[4], const uint8_t gw[4])
{
    ip4_addr_t a, m, g;
    IP4_ADDR(&a, ip[0], ip[1], ip[2], ip[3]);
    IP4_ADDR(&m, 255, 255, 255, 0);
    IP4_ADDR(&g, gw[0], gw[1], gw[2], gw[3]);
    netif_set_addr(&zif, &a, &m, &g);
}

static void apply_fallback(void)
{
    static const uint8_t ip[4] = {10, 0, 2, 15};
    static const uint8_t gw[4] = {10, 0, 2, 2};
    ip_addr_t d0, d1;
    dhcp_stop(&zif);
    apply_static(ip, gw);
    IP_ADDR4(&d0, 10, 0, 2, 3);
    IP_ADDR4(&d1, 8, 8, 8, 8);
    dns_setserver(0, &d0);
    dns_setserver(1, &d1);
    fallback_done = true;
    log("net: DHCP timeout, using static 10.0.2.15", 2, 0);
}

static bool link_seen = false;
static bool dhcp_begun = false;

static void read_ipv4(uint8_t bytes[4], const ip4_addr_t *addr)
{
    bytes[0] = ip4_addr1(addr);
    bytes[1] = ip4_addr2(addr);
    bytes[2] = ip4_addr3(addr);
    bytes[3] = ip4_addr4(addr);
}

void net_get_info(zen_network_info_t *info)
{
    memset(info, 0, sizeof(*info));
    uint64_t fl = lock_net();
    if (net_ready)
    {
        info->flags = ZEN_NET_ADAPTER;
        if (netif_is_link_up(&zif))
            info->flags |= ZEN_NET_LINK;
        if (dhcp_begun && !fallback_done)
        {
            info->flags |= ZEN_NET_DHCP;
            if (dhcp_supplied_address(&zif))
                info->flags |= ZEN_NET_LEASE;
        }
        read_ipv4(info->ip, netif_ip4_addr(&zif));
        read_ipv4(info->mask, netif_ip4_netmask(&zif));
        read_ipv4(info->gateway, netif_ip4_gw(&zif));
        for (unsigned i = 0; i < 2; ++i)
        {
            const ip_addr_t *addr = dns_getserver(i);
            if (IP_IS_V4(addr))
                read_ipv4(info->dns[i], ip_2_ip4(addr));
        }
    }
    unlock_net(fl);
}

static void net_link_poll(void)
{
    bool up = adapter->link() != 0;
    if (up == link_seen)
        return;
    link_seen = up;
    if (!up)
    {
        netif_set_link_down(&zif);
        log("net: link down", 2, 0);
        return;
    }
    netif_set_link_up(&zif);
    log("net: link up", 1, 0);
    if (!dhcp_begun && !fallback_done)
    {
        dhcp_begun = true;
        dhcp_started_at = sys_now();
        dhcp_start(&zif);
        log("net: DHCP started", 1, 0);
    }
}

static void net_housekeeping(void)
{
    net_link_poll();
    if (!addr_logged && addr_ready())
    {
        const ip4_addr_t *a = netif_ip4_addr(&zif);
        const ip4_addr_t *g = netif_ip4_gw(&zif);
        addr_logged = true;
        log("net: IP %d.%d.%d.%d  GW %d.%d.%d.%d", 1, 0,
            ip4_addr1(a), ip4_addr2(a), ip4_addr3(a), ip4_addr4(a),
            ip4_addr1(g), ip4_addr2(g), ip4_addr3(g), ip4_addr4(g));
        sched_wake_io();
    }
    if (link_seen && dhcp_begun && !fallback_done && !addr_ready() && (uint32_t)(sys_now() - dhcp_started_at) > DHCP_FALLBACK_MS)
    {
        apply_fallback();
        sched_wake_io();
    }
}

void net_init(void)
{
    spinlock_init(&net_lock);
    uint8_t mac[6];
    adapters[0].mac(mac);
    if (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5])
        adapter = &adapters[0];
    else if (rtl8168_init() == 0)
    {
        adapter = &adapters[1];
        adapter->mac(mac);
    }
    if (!adapter)
    {
        log("net: no NIC, networking disabled", 2, 1);
        return;
    }
    rng_state ^= ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) | mac[5];

    lwip_init();
    ip4_addr_t a, m, g;
    IP4_ADDR(&a, 0, 0, 0, 0);
    IP4_ADDR(&m, 0, 0, 0, 0);
    IP4_ADDR(&g, 0, 0, 0, 0);
    netif_add(&zif, &a, &m, &g, NULL, zif_init, ethernet_input);
    netif_set_default(&zif);
    netif_set_up(&zif);
    netif_set_link_down(&zif);
    dhcp_started_at = sys_now();
    net_ready = true;
    log("net: lwIP up, MAC %02x:%02x:%02x:%02x:%02x:%02x, waiting for link", 1, 0,
        mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void net_daemon(void)
{
    if (!net_ready)
    {
        for (;;)
            sched_wait_io(sched_io_seq(), 1000);
    }
    for (;;)
    {
        uint32_t seq = sched_io_seq();
        uint64_t fl = lock_net();
        int n = drain_rx();
        sys_check_timeouts();
        net_housekeeping();
        unlock_net(fl);
        if (!n)
            sched_wait_io(seq, 5);
    }
}

void net_set_ip(const uint8_t ip[4], const uint8_t gw[4])
{
    if (!net_ready)
        return;
    uint64_t fl = lock_net();
    dhcp_stop(&zif);
    fallback_done = true;
    apply_static(ip, gw);
    unlock_net(fl);
}

static int map_err(err_t e, int connecting)
{
    switch (e)
    {
    case ERR_RST:
        return connecting ? E_CONNREFUSED : E_CONNRESET;
    case ERR_ABRT:
        return connecting ? E_TIMEDOUT : E_CONNABORTED;
    case ERR_CLSD:
        return E_PIPE;
    case ERR_CONN:
        return E_NOTCONN;
    case ERR_MEM:
        return E_NOMEM;
    case ERR_RTE:
        return E_NETUNREACH;
    default:
        return E_CONNABORTED;
    }
}

static err_t cb_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    zsock_t *z = (zsock_t *)arg;
    if (!z)
    {
        if (p)
            pbuf_free(p);
        return ERR_OK;
    }
    if (!p)
    {
        z->fin = 1;
        sched_wake_io();
        return ERR_OK;
    }
    if (err != ERR_OK)
    {
        pbuf_free(p);
        return err;
    }
    if (z->rd_shut)
    {
        tcp_recved(pcb, p->tot_len);
        pbuf_free(p);
        return ERR_OK;
    }
    if (z->rx)
        pbuf_cat(z->rx, p);
    else
        z->rx = p;
    sched_wake_io();
    return ERR_OK;
}

static err_t cb_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    (void)arg;
    (void)pcb;
    (void)len;
    sched_wake_io();
    return ERR_OK;
}

static void cb_err(void *arg, err_t err)
{
    zsock_t *z = (zsock_t *)arg;
    if (!z)
        return;
    z->err = map_err(err, z->st == Z_CONNECTING);
    z->pcb = NULL;
    z->st = Z_DEAD;
    sched_wake_io();
}

static err_t cb_connected(void *arg, struct tcp_pcb *pcb, err_t err)
{
    zsock_t *z = (zsock_t *)arg;
    (void)pcb;
    (void)err;
    if (z)
    {
        z->st = Z_CONNECTED;
        sched_wake_io();
    }
    return ERR_OK;
}

static void attach_tcp(zsock_t *z, struct tcp_pcb *pcb)
{
    z->pcb = pcb;
    z->refs = 1;
    tcp_arg(pcb, z);
    tcp_recv(pcb, cb_recv);
    tcp_sent(pcb, cb_sent);
    tcp_err(pcb, cb_err);
    tcp_nagle_disable(pcb);
}

static err_t cb_accept(void *arg, struct tcp_pcb *pcb, err_t error)
{
    zsock_t *listener = arg;
    if (!pcb)
        return error;
    if (!listener || error != ERR_OK || listener->accept_count >= listener->accept_limit)
    {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    zsock_t *child = kmalloc(sizeof(*child));
    if (!child)
    {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    memset(child, 0, sizeof(*child));
    attach_tcp(child, pcb);
    const ip4_addr_t *remote = ip_2_ip4(&pcb->remote_ip);
    read_ipv4(child->rip, remote);
    child->rport = pcb->remote_port;
    child->st = Z_CONNECTED;
    if (listener->accept_tail)
        listener->accept_tail->accept_next = child;
    else
        listener->accept_head = child;
    listener->accept_tail = child;
    ++listener->accept_count;
    sched_wake_io();
    return ERR_OK;
}

zsock_t *zsock_create(void)
{
    zsock_t *z = (zsock_t *)kmalloc(sizeof(zsock_t));
    if (!z)
        return NULL;
    memset(z, 0, sizeof(*z));
    uint64_t fl = lock_net();
    z->pcb = net_ready ? tcp_new() : NULL;
    if (!z->pcb)
    {
        unlock_net(fl);
        kfree(z);
        return NULL;
    }
    attach_tcp(z, z->pcb);
    unlock_net(fl);
    return z;
}

void zsock_retain(zsock_t *z)
{
    if (!z)
        return;
    uint64_t fl = lock_net();
    z->refs++;
    unlock_net(fl);
}

void zsock_release(zsock_t *z)
{
    if (!z)
        return;
    uint64_t fl = lock_net();
    z->refs--;
    if (z->refs > 0)
    {
        unlock_net(fl);
        return;
    }
    if (z->pcb)
    {
        tcp_arg(z->pcb, NULL);
        if (z->st == Z_LISTENING)
            tcp_accept(z->pcb, NULL);
        else
        {
            tcp_recv(z->pcb, NULL);
            tcp_sent(z->pcb, NULL);
            tcp_err(z->pcb, NULL);
        }
        if (tcp_close(z->pcb) != ERR_OK && z->st != Z_LISTENING)
            tcp_abort(z->pcb);
        z->pcb = NULL;
    }
    if (z->rx)
    {
        pbuf_free(z->rx);
        z->rx = NULL;
    }
    zsock_t *child = z->accept_head;
    unlock_net(fl);
    while (child)
    {
        zsock_t *next = child->accept_next;
        zsock_release(child);
        child = next;
    }
    kfree(z);
}

int zsock_bind(zsock_t *z, const uint8_t ip[4], uint16_t port)
{
    uint64_t fl = lock_net();
    int result = -E_INVAL;
    ip_addr_t addr;
    IP_ADDR4(&addr, ip[0], ip[1], ip[2], ip[3]);
    if (z->st == Z_NEW && z->pcb && !z->pcb->local_port)
    {
        if (!ip4_addr_isany(ip_2_ip4(&addr)) &&
            !ip4_addr_cmp(ip_2_ip4(&addr), netif_ip4_addr(&zif)))
            result = -E_ADDRNOTAVAIL;
        else
        {
            err_t rc = tcp_bind(z->pcb, &addr, port);
            result = rc == ERR_OK ? 0 : rc == ERR_USE ? -E_ADDRINUSE : -map_err(rc, 0);
        }
    }
    unlock_net(fl);
    return result;
}

int zsock_listen(zsock_t *z, int backlog)
{
    unsigned limit = backlog <= 0 ? 1 : backlog > E_ACCEPT_BACKLOG ? E_ACCEPT_BACKLOG : (unsigned)backlog;
    uint64_t fl = lock_net();
    int result = -E_INVAL;
    if (z->st == Z_LISTENING)
    {
        z->accept_limit = limit;
        result = 0;
    }
    else if (z->st == Z_NEW && z->pcb)
    {
        err_t error = ERR_OK;
        if (!z->pcb->local_port)
            error = tcp_bind(z->pcb, IP_ADDR_ANY, 0);
        if (error == ERR_OK)
        {
            struct tcp_pcb *pcb = tcp_listen_with_backlog_and_err(z->pcb, (u8_t)limit, &error);
            if (pcb)
            {
                z->pcb = pcb;
                z->st = Z_LISTENING;
                z->accept_limit = limit;
                tcp_accept(pcb, cb_accept);
                result = 0;
            }
        }
        if (error != ERR_OK)
            result = error == ERR_USE ? -E_ADDRINUSE : -map_err(error, 0);
    }
    unlock_net(fl);
    return result;
}

int zsock_accept(zsock_t *listener, zsock_t **connection, int nonblock)
{
    zsock_retain(listener);
    int result;
    for (;;)
    {
        uint32_t seq = sched_io_seq();
        uint64_t fl = lock_net();
        zsock_t *child = listener->accept_head;
        if (listener->st != Z_LISTENING)
            result = -E_INVAL;
        else if (child)
        {
            listener->accept_head = child->accept_next;
            if (!listener->accept_head)
                listener->accept_tail = NULL;
            --listener->accept_count;
            child->accept_next = NULL;
            child->nonblock = nonblock;
            *connection = child;
            result = 0;
        }
        else
            result = -E_AGAIN;
        int blocking = !listener->nonblock;
        unlock_net(fl);
        if (result != -E_AGAIN || !blocking)
            break;
        task_t *task = sched_current_task();
        if (task && (task->sig_pending & ~task->sig_mask))
        {
            result = -E_INTR;
            break;
        }
        sched_wait_io(seq, 100);
    }
    zsock_release(listener);
    return result;
}

static int wait_addr(uint32_t timeout_ms)
{
    uint32_t start = sys_now();
    for (;;)
    {
        uint32_t seq = sched_io_seq();
        uint64_t fl = lock_net();
        bool ok = addr_ready();
        unlock_net(fl);
        if (ok)
            return 0;
        if ((uint32_t)(sys_now() - start) > timeout_ms)
            return -1;
        sched_wait_io(seq, 50);
    }
}

int zsock_connect(zsock_t *z, const uint8_t ip[4], uint16_t port)
{
    if (!z)
        return -9;
    zsock_retain(z);
    int ret;

    uint64_t fl = lock_net();
    if (z->st == Z_CONNECTED)
    {
        unlock_net(fl);
        ret = -E_ISCONN;
        goto out;
    }
    if (z->st == Z_LISTENING)
    {
        unlock_net(fl);
        ret = -E_INVAL;
        goto out;
    }
    if (z->st == Z_CONNECTING)
    {
        unlock_net(fl);
        ret = -E_ALREADY;
        goto out;
    }
    if (z->st == Z_DEAD || !z->pcb)
    {
        int e = z->err ? z->err : E_CONNABORTED;
        z->err = 0;
        unlock_net(fl);
        ret = -e;
        goto out;
    }
    unlock_net(fl);

    if (!z->nonblock && wait_addr(DHCP_FALLBACK_MS + 4000) < 0)
    {
        ret = -E_NETUNREACH;
        goto out;
    }

    ip_addr_t a;
    IP_ADDR4(&a, ip[0], ip[1], ip[2], ip[3]);
    fl = lock_net();
    if (z->st != Z_NEW || !z->pcb)
    {
        unlock_net(fl);
        ret = -E_ALREADY;
        goto out;
    }
    memcpy(z->rip, ip, 4);
    z->rport = port;
    z->st = Z_CONNECTING;
    err_t e = tcp_connect(z->pcb, &a, port, cb_connected);
    if (e != ERR_OK)
    {
        z->st = Z_NEW;
        unlock_net(fl);
        ret = -(e == ERR_MEM ? E_NOMEM : E_NETUNREACH);
        goto out;
    }
    tcp_output(z->pcb);
    unlock_net(fl);

    if (z->nonblock)
    {
        ret = -E_INPROGRESS;
        goto out;
    }

    uint32_t start = sys_now();
    for (;;)
    {
        uint32_t seq = sched_io_seq();
        fl = lock_net();
        int st = z->st;
        int err = z->err;
        if (st == Z_DEAD)
            z->err = 0;
        unlock_net(fl);
        if (st == Z_CONNECTED)
        {
            ret = 0;
            goto out;
        }
        if (st == Z_DEAD)
        {
            ret = -(err ? err : E_CONNABORTED);
            goto out;
        }
        if ((uint32_t)(sys_now() - start) > CONNECT_TIMEOUT_MS)
        {
            fl = lock_net();
            if (z->pcb)
            {
                struct tcp_pcb *p = z->pcb;
                tcp_arg(p, NULL);
                tcp_err(p, NULL);
                z->pcb = NULL;
                z->st = Z_DEAD;
                tcp_abort(p);
            }
            unlock_net(fl);
            ret = -E_TIMEDOUT;
            goto out;
        }
        sched_wait_io(seq, 50);
    }
out:
    zsock_release(z);
    return ret;
}

int zsock_recv(zsock_t *z, void *buf, size_t len)
{
    if (!z)
        return -9;
    if (!len)
        return 0;
    size_t chunk = len > COPY_CHUNK ? COPY_CHUNK : len;
    uint8_t *tmp = (uint8_t *)kmalloc(chunk);
    if (!tmp)
        return -E_NOMEM;
    zsock_retain(z);
    int ret;
    for (;;)
    {
        uint32_t seq = sched_io_seq();
        uint64_t fl = lock_net();
        if (z->st == Z_LISTENING)
        {
            unlock_net(fl);
            ret = -E_NOTCONN;
            break;
        }
        if (z->rx)
        {
            size_t n = chunk < z->rx->tot_len ? chunk : z->rx->tot_len;
            pbuf_copy_partial(z->rx, tmp, (u16_t)n, 0);
            z->rx = pbuf_free_header(z->rx, (u16_t)n);
            if (z->pcb)
                tcp_recved(z->pcb, (u16_t)n);
            unlock_net(fl);
            memcpy(buf, tmp, n);
            ret = (int)n;
            break;
        }
        if (z->err)
        {
            ret = -z->err;
            z->err = 0;
            unlock_net(fl);
            break;
        }
        if (z->fin || z->rd_shut || z->st == Z_DEAD)
        {
            unlock_net(fl);
            ret = 0;
            break;
        }
        if (z->st != Z_CONNECTED)
        {
            unlock_net(fl);
            ret = -E_NOTCONN;
            break;
        }
        int nb = z->nonblock;
        unlock_net(fl);
        if (nb)
        {
            ret = -E_AGAIN;
            break;
        }
        sched_wait_io(seq, 50);
    }
    zsock_release(z);
    kfree(tmp);
    return ret;
}

int zsock_send(zsock_t *z, const void *buf, size_t len)
{
    if (!z)
        return -9;
    if (!len)
        return 0;
    size_t cap = len > COPY_CHUNK ? COPY_CHUNK : len;
    uint8_t *tmp = (uint8_t *)kmalloc(cap);
    if (!tmp)
        return -E_NOMEM;
    zsock_retain(z);
    size_t total = 0;
    int ret = 0;
    while (total < len)
    {
        size_t chunk = len - total;
        if (chunk > cap)
            chunk = cap;
        memcpy(tmp, (const uint8_t *)buf + total, chunk);
        uint32_t seq = sched_io_seq();
        uint64_t fl = lock_net();
        if (z->err)
        {
            int e = z->err;
            z->err = 0;
            unlock_net(fl);
            ret = total ? (int)total : -e;
            goto done;
        }
        if (z->st != Z_CONNECTED || z->wr_shut || !z->pcb)
        {
            int st = z->st;
            unlock_net(fl);
            ret = total ? (int)total : -(st == Z_DEAD || st == Z_CONNECTED ? E_PIPE : E_NOTCONN);
            goto done;
        }
        size_t avail = tcp_sndbuf(z->pcb);
        size_t n = chunk < avail ? chunk : avail;
        if (n && tcp_write(z->pcb, tmp, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK)
            n = 0;
        if (n)
            tcp_output(z->pcb);
        int nb = z->nonblock;
        unlock_net(fl);
        total += n;
        if (!n)
        {
            if (nb)
            {
                ret = total ? (int)total : -E_AGAIN;
                goto done;
            }
            sched_wait_io(seq, 50);
        }
    }
    ret = (int)total;
done:
    zsock_release(z);
    kfree(tmp);
    return ret;
}

int zsock_shutdown(zsock_t *z, int how)
{
    if (!z)
        return -9;
    uint64_t fl = lock_net();
    if (z->st != Z_CONNECTED)
    {
        unlock_net(fl);
        return -E_NOTCONN;
    }
    if (how == 0 || how == 2)
    {
        z->rd_shut = 1;
        if (z->rx)
        {
            if (z->pcb)
                tcp_recved(z->pcb, z->rx->tot_len);
            pbuf_free(z->rx);
            z->rx = NULL;
        }
    }
    if ((how == 1 || how == 2) && z->pcb && !z->wr_shut)
    {
        z->wr_shut = 1;
        tcp_shutdown(z->pcb, 0, 1);
    }
    unlock_net(fl);
    sched_wake_io();
    return 0;
}

uint32_t zsock_poll(zsock_t *z)
{
    uint32_t r = 0;
    if (!z)
        return ZS_ERR;
    uint64_t fl = lock_net();
    if (z->accept_head || z->rx || z->fin || z->rd_shut)
        r |= ZS_IN;
    if (z->err)
        r |= ZS_ERR | ZS_HUP | ZS_IN | ZS_OUT;
    if (z->st == Z_DEAD)
        r |= ZS_HUP | ZS_IN | ZS_OUT;
    if (z->st == Z_CONNECTED && z->pcb && tcp_sndbuf(z->pcb) > 0)
        r |= ZS_OUT;
    if (z->fin && z->wr_shut)
        r |= ZS_HUP;
    unlock_net(fl);
    return r;
}

void zsock_set_nonblock(zsock_t *z, int on)
{
    if (z)
    {
        uint64_t fl = lock_net();
        z->nonblock = on != 0;
        unlock_net(fl);
        sched_wake_io();
    }
}

int zsock_get_nonblock(zsock_t *z)
{
    uint64_t fl = lock_net();
    int enabled = z->nonblock;
    unlock_net(fl);
    return enabled;
}

int zsock_option(zsock_t *z, int level, int name, int *value, int setting)
{
    uint64_t fl = lock_net();
    struct tcp_pcb *pcb = z->pcb;
    int result = -E_NOPROTOOPT;
    if (pcb && level == 1 && (name == 2 || name == 9))
    {
        u8_t option = name == 2 ? SOF_REUSEADDR : SOF_KEEPALIVE;
        if (!setting)
            *value = !!ip_get_option(pcb, option);
        else if (*value)
            ip_set_option(pcb, option);
        else
            ip_reset_option(pcb, option);
        result = 0;
    }
    else if (pcb && z->st != Z_LISTENING && level == 6 && name == 1)
    {
        if (!setting)
            *value = !!tcp_nagle_disabled(pcb);
        else if (*value)
            tcp_nagle_disable(pcb);
        else
            tcp_nagle_enable(pcb);
        result = 0;
    }
    unlock_net(fl);
    return result;
}

int zsock_take_error(zsock_t *z)
{
    if (!z)
        return E_NOTCONN;
    uint64_t fl = lock_net();
    int e = z->err;
    z->err = 0;
    unlock_net(fl);
    return e;
}

int zsock_rx_avail(zsock_t *z)
{
    if (!z)
        return 0;
    uint64_t fl = lock_net();
    int n = z->rx ? z->rx->tot_len : 0;
    unlock_net(fl);
    return n;
}

int zsock_names(zsock_t *z, int peer, uint8_t ip[4], uint16_t *port)
{
    if (!z)
        return -9;
    uint64_t fl = lock_net();
    if (peer)
    {
        if (z->st != Z_CONNECTED)
        {
            unlock_net(fl);
            return -E_NOTCONN;
        }
        memcpy(ip, z->rip, 4);
        *port = z->rport;
    }
    else
    {
        if (z->pcb)
        {
            read_ipv4(ip, ip_2_ip4(&z->pcb->local_ip));
            *port = z->pcb->local_port;
        }
        else
        {
            memset(ip, 0, 4);
            *port = 0;
        }
    }
    unlock_net(fl);
    return 0;
}

int net_ping(const uint8_t ip[4], uint32_t timeout_ms)
{
    if (!net_ready || wait_addr(DHCP_FALLBACK_MS + 4000) < 0)
        return -E_NETUNREACH;

    ip4_addr_t dst;
    IP4_ADDR(&dst, ip[0], ip[1], ip[2], ip[3]);

    uint64_t fl = lock_net();
    struct pbuf *p = pbuf_alloc(PBUF_IP, sizeof(struct icmp_echo_hdr) + 32, PBUF_RAM);
    if (!p)
    {
        unlock_net(fl);
        return -E_NOMEM;
    }
    uint16_t seq_no = ++ping_seq;
    struct icmp_echo_hdr *h = (struct icmp_echo_hdr *)p->payload;
    memset(p->payload, 0, p->len);
    ICMPH_TYPE_SET(h, ICMP_ECHO);
    ICMPH_CODE_SET(h, 0);
    h->id = lwip_htons(PING_ID);
    h->seqno = lwip_htons(seq_no);
    h->chksum = inet_chksum(p->payload, p->len);
    uint64_t sent_ns = hpet_monotonic_ns();
    err_t e = ip4_output_if(p, netif_ip4_addr(&zif), &dst, ICMP_TTL, 0, IP_PROTO_ICMP, &zif);
    pbuf_free(p);
    unlock_net(fl);
    if (e != ERR_OK)
        return -E_NETUNREACH;

    uint32_t start = sys_now();
    for (;;)
    {
        uint32_t seq = sched_io_seq();
        if (ping_got == seq_no)
            return (int)((ping_rx_ns - sent_ns) / 1000ULL);
        if ((uint32_t)(sys_now() - start) > timeout_ms)
            return -E_TIMEDOUT;
        sched_wait_io(seq, 10);
    }
}

struct dns_wait
{
    volatile int done;
    int ok;
    ip_addr_t addr;
};

static void dns_cb(const char *name, const ip_addr_t *ip, void *arg)
{
    struct dns_wait *w = (struct dns_wait *)arg;
    (void)name;
    if (ip && IP_IS_V4(ip))
    {
        w->addr = *ip;
        w->ok = 1;
    }
    w->done = 1;
    sched_wake_io();
}

int dns_resolve(const char *hostname, uint8_t ip_out[4])
{
    if (!net_ready || !hostname || !*hostname)
        return -1;
    if (wait_addr(DHCP_FALLBACK_MS + 4000) < 0)
        return -1;
    struct dns_wait *w = (struct dns_wait *)kmalloc(sizeof(*w));
    if (!w)
        return -1;
    memset(w, 0, sizeof(*w));
    uint64_t fl = lock_net();
    err_t e = dns_gethostbyname(hostname, &w->addr, dns_cb, w);
    unlock_net(fl);
    if (e == ERR_OK)
        w->ok = 1;
    else if (e != ERR_INPROGRESS)
    {
        kfree(w);
        return -1;
    }
    uint32_t start = sys_now();
    while (!w->done && e == ERR_INPROGRESS)
    {
        uint32_t seq = sched_io_seq();
        if (w->done)
            break;
        if ((uint32_t)(sys_now() - start) > 20000)
            return -1;
        sched_wait_io(seq, 50);
    }
    if (!w->ok)
    {
        kfree(w);
        return -1;
    }
    ip_out[0] = ip4_addr1(ip_2_ip4(&w->addr));
    ip_out[1] = ip4_addr2(ip_2_ip4(&w->addr));
    ip_out[2] = ip4_addr3(ip_2_ip4(&w->addr));
    ip_out[3] = ip4_addr4(ip_2_ip4(&w->addr));
    kfree(w);
    log("DNS: %s -> %d.%d.%d.%d", 1, 0, hostname, ip_out[0], ip_out[1], ip_out[2], ip_out[3]);
    return 0;
}
