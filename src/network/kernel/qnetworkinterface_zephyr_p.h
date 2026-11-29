// Copyright (C) 2026 Signal Slot Inc.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#ifndef QNETWORKINTERFACE_ZEPHYR_P_H
#define QNETWORKINTERFACE_ZEPHYR_P_H

//
//  W A R N I N G
//  -------------
//
// This file is not part of the Qt API. It exists purely as an
// implementation detail. This header file may change from version to
// version without notice, or even be removed.
//
// We mean it.
//

// The interface list that QNetworkInterface reads on Zephyr.
//
// QtNetwork is compiled without Zephyr's headers (Stage 1), so it cannot ask
// Zephyr's network stack itself.  qnetworkinterface_zephyr.cpp calls
// qzephyr_netif_list() instead, which the Zephyr application build provides
// (qt6-for-zephyr: zephyr-module/src/qzephyr_netif.c, compiled with
// CONFIG_QT_NETWORK).  Both sides include this header, so the structs are
// defined once.  It is plain C and uses no Qt or Zephyr type.

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QZEPHYR_NETIF_NAME_MAX 16     // including the terminating NUL
#define QZEPHYR_NETIF_HWADDR_MAX 8
#define QZEPHYR_NETIF_ADDR_MAX 8      // IPv4 and IPv6 together, per interface

// qzephyr_netif.flags
#define QZEPHYR_NETIF_UP            0x01u   // administratively up
#define QZEPHYR_NETIF_RUNNING       0x02u   // up and the carrier is there
#define QZEPHYR_NETIF_BROADCAST     0x04u
#define QZEPHYR_NETIF_LOOPBACK      0x08u
#define QZEPHYR_NETIF_POINTTOPOINT  0x10u
#define QZEPHYR_NETIF_MULTICAST     0x20u

// qzephyr_netif.type
#define QZEPHYR_NETIF_TYPE_UNKNOWN    0
#define QZEPHYR_NETIF_TYPE_ETHERNET   1
#define QZEPHYR_NETIF_TYPE_LOOPBACK   2
#define QZEPHYR_NETIF_TYPE_PPP        3
#define QZEPHYR_NETIF_TYPE_IEEE802154 4
#define QZEPHYR_NETIF_TYPE_CANBUS     5
#define QZEPHYR_NETIF_TYPE_VIRTUAL    6
#define QZEPHYR_NETIF_TYPE_WIFI       7

// qzephyr_netif_addr.family
#define QZEPHYR_NETIF_IPV4 4
#define QZEPHYR_NETIF_IPV6 6

// Prefix length not known (for example an IPv6 address without a prefix).
#define QZEPHYR_NETIF_PREFIX_UNKNOWN 0xffu

struct qzephyr_netif_addr {
    uint8_t family;         // QZEPHYR_NETIF_IPV4 or QZEPHYR_NETIF_IPV6
    uint8_t prefix_len;     // 0 to 32 or 0 to 128, or QZEPHYR_NETIF_PREFIX_UNKNOWN
    uint8_t addr[16];       // network byte order; IPv4 uses the first 4 bytes
};

struct qzephyr_netif {
    uint32_t index;         // Zephyr's interface index (1 and up)
    uint32_t flags;         // QZEPHYR_NETIF_*
    uint32_t type;          // QZEPHYR_NETIF_TYPE_*
    uint32_t mtu;
    char name[QZEPHYR_NETIF_NAME_MAX];     // NUL-terminated, empty if not known
    uint8_t hwaddr_len;     // 0 when there is none
    uint8_t hwaddr[QZEPHYR_NETIF_HWADDR_MAX];
    uint8_t addr_count;     // entries used in addrs; more addresses are left out
    struct qzephyr_netif_addr addrs[QZEPHYR_NETIF_ADDR_MAX];
};

// Fills up to max entries of out and returns the number of interfaces, which
// can be larger than max (call again with a larger array to get all).
// struct_size is sizeof(struct qzephyr_netif) of the caller; when it differs
// from the callee's, nothing is written and -1 is returned.  This catches a Qt
// build and an application built from versions of this header whose struct
// sizes differ, not a change that keeps the size.
int qzephyr_netif_list(struct qzephyr_netif *out, int max, uint32_t struct_size);

#ifdef __cplusplus
}
#endif

#endif // QNETWORKINTERFACE_ZEPHYR_P_H
