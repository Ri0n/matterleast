#include "LinuxRouteChangeObserver.h"

#include <QSocketNotifier>
#include <cerrno>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <sys/socket.h>
#include <unistd.h>

namespace Mattermost {

LinuxRouteChangeObserver::LinuxRouteChangeObserver()
{
    // VPN changes may not affect global network reachability.
    const int fd = ::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK,
                            NETLINK_ROUTE);
    if (fd < 0)
        return;

    sockaddr_nl address {};
    address.nl_family = AF_NETLINK;
    address.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR
        | RTMGRP_IPV6_IFADDR | RTMGRP_IPV4_ROUTE | RTMGRP_IPV6_ROUTE;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        ::close(fd);
        return;
    }

    _fd = fd;
    _notifier = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
    connect(_notifier.get(), &QSocketNotifier::activated, this, [this, fd] {
        char buffer[8192];
        bool changed = false;
        for (;;) {
            const auto received = ::recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
            if (received > 0) { changed = true; continue; }
            if (received < 0 && errno == EINTR) continue;
            break;
        }
        if (changed) emit routesChanged();
    });
}

LinuxRouteChangeObserver::~LinuxRouteChangeObserver()
{
    // Unregister the notifier before releasing its file descriptor.
    _notifier.reset();
    if (_fd >= 0)
        ::close(_fd);
}

} // namespace Mattermost
