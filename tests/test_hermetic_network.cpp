// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// HermeticNetwork.cpp from the inside: what the code under test sends stays in this process.

#include "HermeticNetwork.h"
#include "Network/ScopedSocket.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QCoreApplication>
#include <QHostAddress>
#include <QNetworkDatagram>
#include <QNetworkProxyFactory>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>

using dish::test::Reach;
using dish::test::reachOf;

namespace {

sockaddr_storage makeAddress(const char* ip, std::uint16_t port) {
    sockaddr_storage out{};
    auto* v6 = reinterpret_cast<sockaddr_in6*>(&out);
    if (::inet_pton(AF_INET6, ip, &v6->sin6_addr) == 1) {
        v6->sin6_family = AF_INET6;
        v6->sin6_port = htons(port);
        return out;
    }
    auto* v4 = reinterpret_cast<sockaddr_in*>(&out);
    REQUIRE(::inet_pton(AF_INET, ip, &v4->sin_addr) == 1);
    v4->sin_family = AF_INET;
    v4->sin_port = htons(port);
    return out;
}

sockaddr_in port9Loopback() {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(9U);
    ::inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
    return to;
}

extern "C" {
int res_query(const char*, int, int, unsigned char*, int);
int res_nsend(void*, const unsigned char*, int, unsigned char*, int);
}

// Executed in a child DishIsolationTests process (via DISH_TEST_NETWORK_PROBE) so every refusal is
// verified end-to-end without fork() or signal-handler hacks under ASan/TSan.
[[maybe_unused]] const bool kProbeDispatch = []() {
    const char* probe = std::getenv("DISH_TEST_NETWORK_PROBE");
    if (probe == nullptr || probe[0] == '\0') { return false; }
    // Prevent core dumps for intentional abort() probes.
    rlimit zeroCore{0, 0};
    ::setrlimit(RLIMIT_CORE, &zeroCore);

    const std::string_view kind(probe);
    const dish::net::ScopedSocket own;
    const sockaddr_in to9 = port9Loopback();
    const auto* addr9 = reinterpret_cast<const sockaddr*>(&to9);

    if (kind == "sendto_port9") {
        ::sendto(own.get(), "x", 1, 0, addr9, sizeof(to9));
    } else if (kind == "sendto_satellite9876") {
        sockaddr_in sat{};
        sat.sin_family = AF_INET;
        sat.sin_port = htons(9876U);
        ::inet_pton(AF_INET, "127.0.0.1", &sat.sin_addr);
        ::sendto(own.get(), "x", 1, 0, reinterpret_cast<const sockaddr*>(&sat), sizeof(sat));
    } else if (kind == "sendto_moonlight47989") {
        sockaddr_in moon{};
        moon.sin_family = AF_INET;
        moon.sin_port = htons(47989U);
        ::inet_pton(AF_INET, "127.0.0.1", &moon.sin_addr);
        ::sendto(own.get(), "x", 1, 0, reinterpret_cast<const sockaddr*>(&moon), sizeof(moon));
    } else if (kind == "sendmsg_port9") {
        sockaddr_in dst = to9;
        char c = 'x';
        iovec iov{&c, 1};
        msghdr msg{};
        msg.msg_name = &dst;
        msg.msg_namelen = sizeof(dst);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        ::sendmsg(own.get(), &msg, 0);
    } else if (kind == "sendmmsg_port9") {
        sockaddr_in dst = to9;
        char c = 'x';
        iovec iov{&c, 1};
        mmsghdr batch{};
        batch.msg_hdr.msg_name = &dst;
        batch.msg_hdr.msg_namelen = sizeof(dst);
        batch.msg_hdr.msg_iov = &iov;
        batch.msg_hdr.msg_iovlen = 1;
        ::sendmmsg(own.get(), &batch, 1, 0);
    } else if (kind == "connect_port9") {
        ::connect(own.get(), addr9, sizeof(to9));
    } else if (kind == "bind_fixed9876") {
        sockaddr_in sat{};
        sat.sin_family = AF_INET;
        sat.sin_port = htons(9876U);
        ::inet_pton(AF_INET, "127.0.0.1", &sat.sin_addr);
        ::bind(own.get(), reinterpret_cast<const sockaddr*>(&sat), sizeof(sat));
    } else if (kind == "getaddrinfo_host") {
        const std::string name(64, 'a');
        addrinfo* found = nullptr;
        if (::getaddrinfo(name.c_str(), nullptr, nullptr, &found) == 0) { ::freeaddrinfo(found); }
    } else if (kind == "getnameinfo_host") {
        std::array<char, NI_MAXHOST> host{};
        ::getnameinfo(addr9, sizeof(to9), host.data(), static_cast<socklen_t>(host.size()), nullptr,
                      0, 0);
    } else if (kind == "gethostbyname") {
        ::gethostbyname("example.invalid");
    } else if (kind == "res_query") {
        std::array<unsigned char, 64> buf{};
        res_query("example.invalid", 1, 1, buf.data(), static_cast<int>(buf.size()));
    } else if (kind == "res_nsend") {
        std::array<unsigned char, 64> buf{};
        res_nsend(nullptr, buf.data(), 1, buf.data(), static_cast<int>(buf.size()));
    } else if (kind == "unix_outside") {
        const int ufd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_un un{};
        un.sun_family = AF_UNIX;
        std::strncpy(un.sun_path, "/run/dbus/system_bus_socket", sizeof(un.sun_path) - 1);
        ::connect(ufd, reinterpret_cast<const sockaddr*>(&un), sizeof(un));
    } else if (kind == "mcast_ip_add") {
        ::setsockopt(own.get(), IPPROTO_IP, IP_ADD_MEMBERSHIP, nullptr, 0);
    } else if (kind == "mcast_ip_src") {
        ::setsockopt(own.get(), IPPROTO_IP, IP_ADD_SOURCE_MEMBERSHIP, nullptr, 0);
    } else if (kind == "mcast_ip_join") {
        ::setsockopt(own.get(), IPPROTO_IP, MCAST_JOIN_GROUP, nullptr, 0);
    } else if (kind == "mcast_v6_add") {
        ::setsockopt(own.get(), IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP, nullptr, 0);
    } else if (kind == "mcast_v6_join") {
        ::setsockopt(own.get(), IPPROTO_IPV6, MCAST_JOIN_GROUP, nullptr, 0);
    }
    std::_Exit(0);
}();

bool probeEndsRun(const char* probeName) {
    QProcess child;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("DISH_TEST_NETWORK_PROBE"), QString::fromLatin1(probeName));
    child.setProcessEnvironment(env);
    child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--libidentify")});
    REQUIRE(child.waitForFinished(10'000));
    const QByteArray err = child.readAllStandardError();
    const bool crashedOrFailed = child.exitStatus() == QProcess::CrashExit || child.exitCode() != 0;
    return crashedOrFailed && err.contains("HermeticNetwork:");
}

} // namespace

TEST_CASE("No test asks the network for a proxy", "[hermetic]") {
    CHECK_FALSE(QNetworkProxyFactory::usesSystemConfiguration());
}

TEST_CASE("An address is a test's own, one that never answers, or off limits", "[hermetic]") {
    struct Row {
        const char* ip;
        std::uint16_t port;
        Reach reach;
    };
    for (const auto& [ip, port, reach] : std::initializer_list<Row>{
             {"127.0.0.1", 0, Reach::OwnListener},
             {"127.0.0.1", 32768, Reach::OwnListener},
             {"127.255.255.255", 65535, Reach::OwnListener},
             {"::1", 50000, Reach::OwnListener},
             {"::ffff:127.0.0.1", 50000, Reach::OwnListener},
             // Services of this PC: Satellite and Moonlight well-known ports.
             {"127.0.0.1", 9, Reach::OffLimits},
             {"127.0.0.1", 5353, Reach::OffLimits},
             {"127.0.0.1", 9443, Reach::OffLimits},
             {"127.0.0.1", 9876, Reach::OffLimits},
             {"127.0.0.1", 9877, Reach::OffLimits},
             {"127.0.0.1", 9880, Reach::OffLimits},
             {"127.0.0.1", 32767, Reach::OffLimits},
             {"::1", 32767, Reach::OffLimits},
             {"::ffff:127.0.0.1", 9877, Reach::OffLimits},
             {"127.0.0.1", 47984, Reach::OffLimits},
             {"127.0.0.1", 47989, Reach::OffLimits},
             {"127.0.0.1", 48010, Reach::OffLimits},
             // The three networks of RFC 5737, on any port, and what lies beside them.
             {"192.0.2.0", 1, Reach::NeverAnswers},
             {"192.0.2.255", 65535, Reach::NeverAnswers},
             {"198.51.100.1", 47989, Reach::NeverAnswers},
             {"203.0.113.1", 50000, Reach::NeverAnswers},
             {"::ffff:198.51.100.1", 50000, Reach::NeverAnswers},
             {"192.0.1.255", 50000, Reach::OffLimits},
             {"192.0.3.0", 50000, Reach::OffLimits},
             // LAN, multicast, broadcast, unspecified, IPv6 link-local.
             {"10.0.0.1", 50000, Reach::OffLimits},
             {"192.168.68.98", 9877, Reach::OffLimits},
             {"224.0.0.251", 5353, Reach::OffLimits},
             {"255.255.255.255", 50000, Reach::OffLimits},
             {"0.0.0.0", 50000, Reach::OffLimits},
             {"::", 50000, Reach::OffLimits},
             {"fe80::1", 50000, Reach::OffLimits},
             {"::ffff:10.0.0.1", 50000, Reach::OffLimits},
         }) {
        CAPTURE(ip, port);
        const sockaddr_storage to = makeAddress(ip, port);
        CHECK(reachOf(reinterpret_cast<const sockaddr*>(&to)) == reach);
    }
    sockaddr_storage notAnIp = makeAddress("127.0.0.1", 50000);
    notAnIp.ss_family = AF_UNIX;
    CHECK(reachOf(reinterpret_cast<const sockaddr*>(&notAnIp)) == Reach::OffLimits);
    CHECK(reachOf(nullptr) == Reach::OwnListener);
}

TEST_CASE("A test may look up what nobody has to be asked for", "[hermetic]") {
    for (const char* name :
         std::initializer_list<const char*>{nullptr, "localhost", "127.0.0.1", "::1"}) {
        addrinfo* found = nullptr;
        CHECK(::getaddrinfo(name, "50000", nullptr, &found) == 0);
        if (found != nullptr) { ::freeaddrinfo(found); }
    }
    // Numeric-only getnameinfo stays local.
    const sockaddr_in to9 = port9Loopback();
    std::array<char, NI_MAXHOST> numeric{};
    CHECK(::getnameinfo(reinterpret_cast<const sockaddr*>(&to9), sizeof(to9), numeric.data(),
                        static_cast<socklen_t>(numeric.size()), nullptr, 0, NI_NUMERICHOST) == 0);
    CHECK(std::string_view(numeric.data()) == "127.0.0.1");
}

TEST_CASE("A test talks to its own listeners, through Qt and through POSIX sockets", "[hermetic]") {
    const QHostAddress here(QHostAddress::LocalHost);

    QTcpServer tcp;
    REQUIRE(tcp.listen(here));
    QTcpSocket caller;
    caller.connectToHost(here, tcp.serverPort());
    CHECK(caller.waitForConnected());

    QUdpSocket udp;
    REQUIRE(udp.bind(here));
    CHECK(QUdpSocket().writeDatagram("by Qt", here, udp.localPort()) == 5);
    const dish::net::ScopedSocket own;
    const sockaddr_storage to = makeAddress("127.0.0.1", udp.localPort());
    CHECK(::connect(own.get(), reinterpret_cast<const sockaddr*>(&to), sizeof(sockaddr_in)) == 0);
    CHECK(::sendto(own.get(), "by POSIX", 8, 0, nullptr, 0) == 8);
    REQUIRE(udp.waitForReadyRead());
    CHECK(udp.receiveDatagram().data() == "by Qt");
    REQUIRE((udp.hasPendingDatagrams() || udp.waitForReadyRead()));
    CHECK(udp.receiveDatagram().data() == "by POSIX");

    // An unbound POSIX UDP sender gets an implicit ephemeral source port; receiving it via
    // recvfrom records that loopback peer port so the listener can always reply safely.
    const dish::net::ScopedSocket listener;
    sockaddr_storage bindAddr = makeAddress("127.0.0.1", 0);
    REQUIRE(::bind(listener.get(), reinterpret_cast<const sockaddr*>(&bindAddr),
                   sizeof(sockaddr_in)) == 0);
    socklen_t bindLen = sizeof(sockaddr_in);
    REQUIRE(::getsockname(listener.get(), reinterpret_cast<sockaddr*>(&bindAddr), &bindLen) == 0);

    const dish::net::ScopedSocket unboundSender;
    CHECK(::sendto(unboundSender.get(), "hi", 2, 0, reinterpret_cast<const sockaddr*>(&bindAddr),
                   sizeof(sockaddr_in)) == 2);
    char pingBuf[8]{};
    sockaddr_storage peer{};
    socklen_t peerLen = sizeof(peer);
    REQUIRE(::recvfrom(listener.get(), pingBuf, sizeof(pingBuf), 0,
                       reinterpret_cast<sockaddr*>(&peer), &peerLen) == 2);
    CHECK(reachOf(reinterpret_cast<const sockaddr*>(&peer)) == Reach::OwnListener);
    CHECK(::sendto(listener.get(), "ok", 2, 0, reinterpret_cast<const sockaddr*>(&peer), peerLen) ==
          2);
}

TEST_CASE("Another host never hears from a test and never answers it", "[hermetic]") {
    const QHostAddress anotherHost(QStringLiteral("192.0.2.1"));

    const QByteArray tooBig(70'000, 'x'); // larger than any real UDP datagram
    QUdpSocket qt;
    CHECK(qt.writeDatagram(tooBig, anotherHost, 9) == tooBig.size());

    const dish::net::ScopedSocket own;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(anotherHost.toIPv4Address());
    to.sin_port = htons(9);
    CHECK(::sendto(own.get(), tooBig.constData(), static_cast<std::size_t>(tooBig.size()), 0,
                   reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == tooBig.size());

    errno = 0;
    const int rc = ::connect(own.get(), reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    const int err = errno;
    CHECK(rc == -1);
    CHECK(err == EHOSTUNREACH);
}

TEST_CASE("Whatever is not a test's own listener ends the run", "[hermetic]") {
    for (const char* probe :
         {"sendto_port9", "sendto_satellite9876", "sendto_moonlight47989", "sendmsg_port9",
          "sendmmsg_port9", "connect_port9", "bind_fixed9876", "getaddrinfo_host",
          "getnameinfo_host", "gethostbyname", "res_query", "res_nsend", "unix_outside"}) {
        CAPTURE(probe);
        CHECK(probeEndsRun(probe));
    }
}

TEST_CASE("Joining a multicast group ends the run, while other setsockopt levels pass",
          "[hermetic]") {
    for (const char* probe :
         {"mcast_ip_add", "mcast_ip_src", "mcast_ip_join", "mcast_v6_add", "mcast_v6_join"}) {
        CAPTURE(probe);
        CHECK(probeEndsRun(probe));
    }

    // Same option number or another level must not be mistaken for a multicast join.
    const int tcp = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP);
    REQUIRE(tcp >= 0);
    const int one = 1;
    CHECK(::setsockopt(tcp, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) == 0);
    ::close(tcp);
}
