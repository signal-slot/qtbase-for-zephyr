// Copyright (C) 2025 Signal Slot Inc.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "qnetworkinterface.h"
#include "qnetworkinterface_p.h"
#include "qnetworkinterface_zephyr_p.h"

#include <QtCore/qvarlengtharray.h>

#ifndef Q_OS_ZEPHYR
#  error "This file is for Zephyr only"
#endif

// Provided by the Zephyr application build (see qnetworkinterface_zephyr_p.h).
// Weak, so that an application without it still links; it then has no
// interfaces, as before the hook existed.
extern "C" __attribute__((weak))
int qzephyr_netif_list(struct qzephyr_netif *out, int max, uint32_t struct_size);

QT_BEGIN_NAMESPACE

namespace {

// Zephyr's interfaces, or an empty list when the hook is not linked or fails.
QVarLengthArray<qzephyr_netif, 4> zephyrInterfaces()
{
    QVarLengthArray<qzephyr_netif, 4> list;
    if (!qzephyr_netif_list)
        return list;
    // Room for four interfaces first; with more, the call reports how many there
    // are and is made again with room for all.  The count is fixed at link time
    // in Zephyr v4.5.0 (net_if_foreach() walks a linker section); the loop does
    // not assume that and gives up after three calls.
    for (int attempt = 0; attempt < 3; ++attempt) {
        list.resize(list.capacity());
        const int n = qzephyr_netif_list(list.data(), int(list.size()),
                                         uint32_t(sizeof(qzephyr_netif)));
        if (n < 0) {
            list.clear();
            return list;
        }
        if (n <= list.size()) {
            list.resize(n);
            break;
        }
        // More interfaces than entries: the entries are filled, call again with room
        // for all (after the third call, keep what it filled).
        list.reserve(n);
    }
    for (qzephyr_netif &z : list)
        z.name[QZEPHYR_NETIF_NAME_MAX - 1] = '\0';
    return list;
}

QNetworkInterface::InterfaceFlags convertFlags(uint32_t flags)
{
    QNetworkInterface::InterfaceFlags result;
    if (flags & QZEPHYR_NETIF_UP)
        result |= QNetworkInterface::IsUp;
    if (flags & QZEPHYR_NETIF_RUNNING)
        result |= QNetworkInterface::IsRunning;
    if (flags & QZEPHYR_NETIF_BROADCAST)
        result |= QNetworkInterface::CanBroadcast;
    if (flags & QZEPHYR_NETIF_LOOPBACK)
        result |= QNetworkInterface::IsLoopBack;
    if (flags & QZEPHYR_NETIF_POINTTOPOINT)
        result |= QNetworkInterface::IsPointToPoint;
    if (flags & QZEPHYR_NETIF_MULTICAST)
        result |= QNetworkInterface::CanMulticast;
    return result;
}

QNetworkInterface::InterfaceType convertType(uint32_t type)
{
    switch (type) {
    case QZEPHYR_NETIF_TYPE_ETHERNET:
        return QNetworkInterface::Ethernet;
    case QZEPHYR_NETIF_TYPE_LOOPBACK:
        return QNetworkInterface::Loopback;
    case QZEPHYR_NETIF_TYPE_PPP:
        return QNetworkInterface::Ppp;
    case QZEPHYR_NETIF_TYPE_IEEE802154:
        return QNetworkInterface::Ieee802154;
    case QZEPHYR_NETIF_TYPE_CANBUS:
        return QNetworkInterface::CanBus;
    case QZEPHYR_NETIF_TYPE_VIRTUAL:
        return QNetworkInterface::Virtual;
    case QZEPHYR_NETIF_TYPE_WIFI:
        return QNetworkInterface::Wifi;
    }
    return QNetworkInterface::Unknown;
}

QNetworkAddressEntry makeEntry(const qzephyr_netif_addr &a, const QString &ifname)
{
    QNetworkAddressEntry entry;
    const bool prefixKnown = a.prefix_len != QZEPHYR_NETIF_PREFIX_UNKNOWN;
    if (a.family == QZEPHYR_NETIF_IPV4) {
        const quint32 ip = (quint32(a.addr[0]) << 24) | (quint32(a.addr[1]) << 16)
                | (quint32(a.addr[2]) << 8) | quint32(a.addr[3]);
        entry.setIp(QHostAddress(ip));
        // Zephyr keeps no broadcast address; postProcess() in
        // qnetworkinterface.cpp derives it from the netmask.
        if (prefixKnown && a.prefix_len <= 32)
            entry.setPrefixLength(a.prefix_len);
    } else {
        QHostAddress ip(a.addr);
        if (ip.isLinkLocal())
            ip.setScopeId(ifname);
        entry.setIp(ip);
        if (prefixKnown && a.prefix_len <= 128)
            entry.setPrefixLength(a.prefix_len);
    }
    return entry;
}

} // namespace

uint QNetworkInterfaceManager::interfaceIndexFromName(const QString &name)
{
    for (const qzephyr_netif &z : zephyrInterfaces()) {
        if (QLatin1StringView(z.name) == name)
            return z.index;
    }
    return 0;
}

QString QNetworkInterfaceManager::interfaceNameFromIndex(uint index)
{
    for (const qzephyr_netif &z : zephyrInterfaces()) {
        if (z.index == index)
            return QString::fromLatin1(z.name);
    }
    return QString();
}

QList<QNetworkInterfacePrivate *> QNetworkInterfaceManager::scan()
{
    QList<QNetworkInterfacePrivate *> interfaces;
    for (qzephyr_netif &z : zephyrInterfaces()) {
        auto *iface = new QNetworkInterfacePrivate;
        iface->index = int(z.index);
        iface->name = QString::fromLatin1(z.name);
        iface->flags = convertFlags(z.flags);
        iface->type = convertType(z.type);
        iface->mtu = int(z.mtu);
        if (z.hwaddr_len > 0 && z.hwaddr_len <= QZEPHYR_NETIF_HWADDR_MAX)
            iface->hardwareAddress = iface->makeHwAddress(z.hwaddr_len, z.hwaddr);
        const int count = qMin(int(z.addr_count), QZEPHYR_NETIF_ADDR_MAX);
        for (int i = 0; i < count; ++i) {
            const qzephyr_netif_addr &a = z.addrs[i];
            if (a.family == QZEPHYR_NETIF_IPV4 || a.family == QZEPHYR_NETIF_IPV6)
                iface->addressEntries << makeEntry(a, iface->name);
        }
        interfaces << iface;
    }
    return interfaces;
}

QT_END_NAMESPACE
