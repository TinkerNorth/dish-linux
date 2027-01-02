// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linked into every test executable that carries Dish's network code (tests/CMakeLists.txt adds
// it). A test talks to listeners of its own on loopback, through ports this process bound or
// Linux's ephemeral range (excluding un-picked well-known Satellite/Moonlight service ports).
// RFC 5737 documentation addresses are swallowed here so they never reach the router. Any other
// address, non-literal DNS lookup, or multicast group join ends the run immediately via abort()
// so Catch2/ASan/TSan name the offending test.

#include "HermeticNetwork.h"

#include "BeforeStaticObjects.h"
#include "HermeticProcess.h"

#ifdef QT_NETWORK_LIB
#include <QNetworkProxyFactory>
#endif

#include <arpa/inet.h>
#include <dlfcn.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

using dish::test::Reach;

namespace {

// Linux's default ip_local_port_range starts at 32768. Satellite's ports (5353, 9443, 9876..9880)
// are all below this floor; Moonlight's default ports fall inside it and are listed explicitly so
// an un-bound dial to an installed Sunshine/Apollo/Satellite on loopback is still refused, while
// a test that genuinely bound one via bind(port=0) marks it in gPickedPorts and passes.
constexpr std::uint16_t kLinuxEphemeralFloor = 32768U;
constexpr std::array<std::uint16_t, 7> kMoonlightReservedPorts = {
    47984U, 47989U, 47998U, 47999U, 48000U, 48002U, 48010U,
};

std::array<std::atomic<bool>, 65536> gPickedPorts{};

using ConnectFn = int (*)(int, const sockaddr*, socklen_t);
using BindFn = int (*)(int, const sockaddr*, socklen_t);
using SendToFn = ssize_t (*)(int, const void*, size_t, int, const sockaddr*, socklen_t);
using SendMsgFn = ssize_t (*)(int, const msghdr*, int);
using SendMMsgFn = int (*)(int, mmsghdr*, unsigned int, int);
using RecvFromFn = ssize_t (*)(int, void*, size_t, int, sockaddr*, socklen_t*);
using RecvMsgFn = ssize_t (*)(int, msghdr*, int);
using SetSockOptFn = int (*)(int, int, int, const void*, socklen_t);
using GetAddrInfoFn = int (*)(const char*, const char*, const addrinfo*, addrinfo**);
using GetNameInfoFn = int (*)(const sockaddr*, socklen_t, char*, socklen_t, char*, socklen_t, int);

std::atomic<ConnectFn> gRealConnect{nullptr};
std::atomic<BindFn> gRealBind{nullptr};
std::atomic<SendToFn> gRealSendTo{nullptr};
std::atomic<SendMsgFn> gRealSendMsg{nullptr};
std::atomic<SendMMsgFn> gRealSendMMsg{nullptr};
std::atomic<RecvFromFn> gRealRecvFrom{nullptr};
std::atomic<RecvMsgFn> gRealRecvMsg{nullptr};
std::atomic<SetSockOptFn> gRealSetSockOpt{nullptr};
std::atomic<GetAddrInfoFn> gRealGetAddrInfo{nullptr};
std::atomic<GetNameInfoFn> gRealGetNameInfo{nullptr};

template <typename Fn> Fn resolveReal(std::atomic<Fn>& slot, const char* symbol) noexcept {
    Fn fn = slot.load(std::memory_order_acquire);
    if (fn != nullptr) { return fn; }
    void* sym = ::dlsym(RTLD_NEXT, symbol);
    std::memcpy(&fn, &sym, sizeof(fn));
    slot.store(fn, std::memory_order_release);
    return fn;
}

[[noreturn]] void refuse(const char* what, const char* where) noexcept {
    std::fprintf(stderr, "HermeticNetwork: %s %s; a test must not reach a real host\n", what,
                 where != nullptr ? where : "(null)");
    std::fflush(stderr);
    std::abort();
}

bool isDocumentationAddress(std::uint32_t hostOrderIp) noexcept {
    const std::uint32_t network = hostOrderIp >> 8U;
    return network == 0xC00002U || network == 0xC63364U || network == 0xCB0071U;
}

bool isNetworkFamily(const sockaddr* addr) noexcept {
    return addr != nullptr && (addr->sa_family == AF_INET || addr->sa_family == AF_INET6);
}

std::uint16_t portOf(const sockaddr* addr) noexcept {
    if (addr->sa_family == AF_INET) {
        return ntohs(reinterpret_cast<const sockaddr_in*>(addr)->sin_port);
    }
    if (addr->sa_family == AF_INET6) {
        return ntohs(reinterpret_cast<const sockaddr_in6*>(addr)->sin6_port);
    }
    return 0U;
}

std::string formatAddress(const sockaddr* addr) {
    if (addr == nullptr) { return "(null)"; }
    std::array<char, INET6_ADDRSTRLEN> text{};
    if (addr->sa_family == AF_INET) {
        const auto* v4 = reinterpret_cast<const sockaddr_in*>(addr);
        ::inet_ntop(AF_INET, &v4->sin_addr, text.data(), static_cast<socklen_t>(text.size()));
        return std::string(text.data()) + ":" + std::to_string(ntohs(v4->sin_port));
    }
    if (addr->sa_family == AF_INET6) {
        const auto* v6 = reinterpret_cast<const sockaddr_in6*>(addr);
        ::inet_ntop(AF_INET6, &v6->sin6_addr, text.data(), static_cast<socklen_t>(text.size()));
        return "[" + std::string(text.data()) + "]:" + std::to_string(ntohs(v6->sin6_port));
    }
    if (addr->sa_family == AF_UNIX) {
        const auto* un = reinterpret_cast<const sockaddr_un*>(addr);
        const std::size_t len = ::strnlen(un->sun_path, sizeof(un->sun_path));
        return len > 0 ? std::string("unix:") + std::string(un->sun_path, len)
                       : std::string("unix:(abstract)");
    }
    return "af=" + std::to_string(addr->sa_family);
}

bool isWildcardBind(const sockaddr* addr) noexcept {
    if (addr->sa_family == AF_INET) {
        return reinterpret_cast<const sockaddr_in*>(addr)->sin_addr.s_addr == htonl(INADDR_ANY);
    }
    if (addr->sa_family == AF_INET6) {
        return IN6_IS_ADDR_UNSPECIFIED(&reinterpret_cast<const sockaddr_in6*>(addr)->sin6_addr) !=
               0;
    }
    return false;
}

bool isLoopbackAddress(const sockaddr* addr) noexcept {
    if (addr->sa_family == AF_INET) {
        return (ntohl(reinterpret_cast<const sockaddr_in*>(addr)->sin_addr.s_addr) >> 24U) == 127U;
    }
    if (addr->sa_family == AF_INET6) {
        const in6_addr& v6 = reinterpret_cast<const sockaddr_in6*>(addr)->sin6_addr;
        if (IN6_IS_ADDR_LOOPBACK(&v6) != 0) { return true; }
        if (IN6_IS_ADDR_V4MAPPED(&v6) != 0) {
            in_addr v4{};
            std::memcpy(&v4, &v6.s6_addr[12], sizeof(v4));
            return (ntohl(v4.s_addr) >> 24U) == 127U;
        }
    }
    return false;
}

void checkUnixSocketPath(const sockaddr* addr, socklen_t addrLen) {
    if (addr == nullptr || addr->sa_family != AF_UNIX) { return; }
    if (!dish::test::hermeticProcessReady()) { return; }
    const auto pathOffset = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path));
    if (addrLen <= pathOffset) { return; } // unnamed Unix socket
    const auto* un = reinterpret_cast<const sockaddr_un*>(addr);
    const std::string_view root = dish::test::hermeticProcessRootView();
    // Abstract Unix sockets (sun_path[0] == '\0') can reach desktop D-Bus/X11/compositors.
    if (un->sun_path[0] == '\0') { refuse("a unix socket to", "unix:(abstract)"); }
    const std::size_t maxPathLen =
        std::min<std::size_t>(sizeof(un->sun_path), static_cast<std::size_t>(addrLen - pathOffset));
    const std::size_t len = ::strnlen(un->sun_path, maxPathLen);
    const std::string_view path(un->sun_path, len);
    const bool insideRoot = path == root || (path.size() > root.size() && path.starts_with(root) &&
                                             (root.ends_with('/') || path[root.size()] == '/'));
    if (!insideRoot) {
        const std::string formatted = formatAddress(addr);
        refuse("a unix socket to", formatted.c_str());
    }
}

bool isForbiddenMulticastOpt(int level, int optname) noexcept {
    if (level == IPPROTO_IP) {
        return optname == IP_ADD_MEMBERSHIP || optname == IP_ADD_SOURCE_MEMBERSHIP ||
               optname == MCAST_JOIN_GROUP || optname == MCAST_JOIN_SOURCE_GROUP;
    }
    if (level == IPPROTO_IPV6) {
        return optname == IPV6_ADD_MEMBERSHIP || optname == MCAST_JOIN_GROUP ||
               optname == MCAST_JOIN_SOURCE_GROUP;
    }
    return false;
}

bool isLiteralOrLocalHost(const char* node) noexcept {
    if (node == nullptr || node[0] == '\0') { return true; }
    const std::string_view name(node);
    if (name == "localhost" || name == "ip6-localhost" || name == "ip6-loopback") { return true; }
    in_addr v4{};
    if (::inet_pton(AF_INET, node, &v4) == 1) { return true; }
    in6_addr v6{};
    if (::inet_pton(AF_INET6, node, &v6) == 1) { return true; }
    // Strip IPv6 zone suffix (e.g. "fe80::1%lo") before checking literalness.
    const std::size_t pct = name.find('%');
    if (pct != std::string_view::npos && pct < INET6_ADDRSTRLEN) {
        std::array<char, INET6_ADDRSTRLEN> bare{};
        std::memcpy(bare.data(), name.data(), pct);
        if (::inet_pton(AF_INET6, bare.data(), &v6) == 1) { return true; }
    }
    return false;
}

// Returns true to forward to the real syscall, false to swallow as RFC 5737 NeverAnswers.
bool judgeTarget(const sockaddr* to, socklen_t toLen, const char* verb) {
    if (to == nullptr) { return true; }
    if (to->sa_family == AF_UNIX) {
        checkUnixSocketPath(to, toLen);
        return true;
    }
    if (!isNetworkFamily(to)) { return true; } // AF_NETLINK (route/uevent) stays local to kernel.
    const Reach reach = dish::test::reachOf(to);
    if (reach == Reach::OffLimits) {
        const std::string formatted = formatAddress(to);
        refuse(verb, formatted.c_str());
    }
    return reach == Reach::OwnListener;
}

void recordLoopbackPeerPort(const sockaddr* from) noexcept {
    if (!isNetworkFamily(from) || !isLoopbackAddress(from)) { return; }
    const std::uint16_t port = portOf(from);
    if (port >= kLinuxEphemeralFloor) { gPickedPorts[port].store(true, std::memory_order_relaxed); }
}

void guardTheNetwork() {
    // Resolve every real libc/sanitizer symbol ahead of main so allocation-law tests never
    // allocate inside dlsym() on the hot path.
    static_cast<void>(resolveReal(gRealConnect, "connect"));
    static_cast<void>(resolveReal(gRealBind, "bind"));
    static_cast<void>(resolveReal(gRealSendTo, "sendto"));
    static_cast<void>(resolveReal(gRealSendMsg, "sendmsg"));
    static_cast<void>(resolveReal(gRealSendMMsg, "sendmmsg"));
    static_cast<void>(resolveReal(gRealRecvFrom, "recvfrom"));
    static_cast<void>(resolveReal(gRealRecvMsg, "recvmsg"));
    static_cast<void>(resolveReal(gRealSetSockOpt, "setsockopt"));
    static_cast<void>(resolveReal(gRealGetAddrInfo, "getaddrinfo"));
    static_cast<void>(resolveReal(gRealGetNameInfo, "getnameinfo"));
#ifdef QT_NETWORK_LIB
    // Qt's system proxy lookup would probe the desktop/environment proxy on the first socket.
    QNetworkProxyFactory::setUseSystemConfiguration(false);
#endif
}

} // namespace

Reach dish::test::reachOf(const sockaddr* to) noexcept {
    if (to == nullptr) { return Reach::OwnListener; }
    in_addr ip{};
    bool hasIp = false;
    std::uint16_t port = 0U;
    if (to->sa_family == AF_INET) {
        const auto* v4 = reinterpret_cast<const sockaddr_in*>(to);
        ip = v4->sin_addr;
        port = ntohs(v4->sin_port);
        hasIp = true;
    } else if (to->sa_family == AF_INET6) {
        const auto* v6 = reinterpret_cast<const sockaddr_in6*>(to);
        port = ntohs(v6->sin6_port);
        if (IN6_IS_ADDR_V4MAPPED(&v6->sin6_addr) != 0) {
            std::memcpy(&ip, &v6->sin6_addr.s6_addr[12], sizeof(ip));
            hasIp = true;
        } else if (IN6_IS_ADDR_LOOPBACK(&v6->sin6_addr) != 0) {
            ip.s_addr = htonl(INADDR_LOOPBACK);
            hasIp = true;
        }
    }
    if (!hasIp) { return Reach::OffLimits; }
    const std::uint32_t hostIp = ntohl(ip.s_addr);
    if (isDocumentationAddress(hostIp)) { return Reach::NeverAnswers; }
    if ((hostIp >> 24U) != 127U) { return Reach::OffLimits; }
    if (port == 0U || gPickedPorts[port].load(std::memory_order_relaxed)) {
        return Reach::OwnListener;
    }
    if (port < kLinuxEphemeralFloor) { return Reach::OffLimits; }
    if (std::find(kMoonlightReservedPorts.begin(), kMoonlightReservedPorts.end(), port) !=
        kMoonlightReservedPorts.end()) {
        return Reach::OffLimits;
    }
    return Reach::OwnListener;
}

extern "C" {

__attribute__((visibility("default"))) int connect(int fd, const sockaddr* addr, socklen_t len) {
    if (!judgeTarget(addr, len, "a connection to")) {
        errno = EHOSTUNREACH;
        return -1;
    }
    return resolveReal(gRealConnect, "connect")(fd, addr, len);
}

__attribute__((visibility("default"))) ssize_t sendto(int fd, const void* buf, size_t n, int flags,
                                                      const sockaddr* addr, socklen_t addrLen) {
    if (!judgeTarget(addr, addrLen, "a packet to")) { return static_cast<ssize_t>(n); }
    return resolveReal(gRealSendTo, "sendto")(fd, buf, n, flags, addr, addrLen);
}

__attribute__((visibility("default"))) ssize_t sendmsg(int fd, const msghdr* msg, int flags) {
    const auto* dest = msg != nullptr ? static_cast<const sockaddr*>(msg->msg_name) : nullptr;
    const socklen_t destLen = msg != nullptr ? msg->msg_namelen : 0U;
    if (!judgeTarget(dest, destLen, "a packet to")) {
        std::size_t total = 0U;
        for (std::size_t i = 0U; i < msg->msg_iovlen; ++i) { total += msg->msg_iov[i].iov_len; }
        return static_cast<ssize_t>(total);
    }
    return resolveReal(gRealSendMsg, "sendmsg")(fd, msg, flags);
}

__attribute__((visibility("default"))) int sendmmsg(int fd, mmsghdr* vmessages, unsigned int vlen,
                                                    int flags) {
    bool anySwallowed = false;
    for (unsigned int i = 0U; i < vlen; ++i) {
        const auto* dest = static_cast<const sockaddr*>(vmessages[i].msg_hdr.msg_name);
        if (!judgeTarget(dest, vmessages[i].msg_hdr.msg_namelen, "a packet to")) {
            anySwallowed = true;
        }
    }
    if (!anySwallowed) {
        return resolveReal(gRealSendMMsg, "sendmmsg")(fd, vmessages, vlen, flags);
    }
    // Handle swallowed/mixed batches entry-by-entry so RFC 5737 targets never reach the kernel.
    int sent = 0;
    for (unsigned int i = 0U; i < vlen; ++i) {
        const auto* dest = static_cast<const sockaddr*>(vmessages[i].msg_hdr.msg_name);
        if (!judgeTarget(dest, vmessages[i].msg_hdr.msg_namelen, "a packet to")) {
            unsigned int total = 0U;
            for (std::size_t j = 0U; j < vmessages[i].msg_hdr.msg_iovlen; ++j) {
                total += static_cast<unsigned int>(vmessages[i].msg_hdr.msg_iov[j].iov_len);
            }
            vmessages[i].msg_len = total;
            ++sent;
        } else {
            const ssize_t rc =
                resolveReal(gRealSendMsg, "sendmsg")(fd, &vmessages[i].msg_hdr, flags);
            if (rc < 0) { return sent > 0 ? sent : -1; }
            vmessages[i].msg_len = static_cast<unsigned int>(rc);
            ++sent;
        }
    }
    return sent;
}

// An unbound UDP socket (such as SatelliteClient's) receives an implicit kernel ephemeral port on
// its first sendto() without calling bind(). If that random port collides with one of
// kMoonlightReservedPorts (which fall inside Linux's 32768..60999 range), recording loopback peer
// ports received on this process's own lo-bound listeners lets the listener reply cleanly without
// adding extra syscalls to the sendto() hot path.
__attribute__((visibility("default"))) ssize_t recvfrom(int fd, void* buf, size_t n, int flags,
                                                        sockaddr* addr, socklen_t* addrLen) {
    const ssize_t rc = resolveReal(gRealRecvFrom, "recvfrom")(fd, buf, n, flags, addr, addrLen);
    if (rc >= 0 && addr != nullptr && addrLen != nullptr && *addrLen > 0U) {
        recordLoopbackPeerPort(addr);
    }
    return rc;
}

__attribute__((visibility("default"))) ssize_t recvmsg(int fd, msghdr* msg, int flags) {
    const ssize_t rc = resolveReal(gRealRecvMsg, "recvmsg")(fd, msg, flags);
    if (rc >= 0 && msg != nullptr && msg->msg_name != nullptr && msg->msg_namelen > 0U) {
        recordLoopbackPeerPort(static_cast<const sockaddr*>(msg->msg_name));
    }
    return rc;
}

__attribute__((visibility("default"))) int bind(int fd, const sockaddr* addr, socklen_t len) {
    if (addr != nullptr && addr->sa_family == AF_UNIX) { checkUnixSocketPath(addr, len); }
    const int savedErrno = errno;
    if (isNetworkFamily(addr)) {
        const std::uint16_t port = portOf(addr);
        const bool portAllowed = port == 0U || gPickedPorts[port].load(std::memory_order_relaxed);
        if (!portAllowed || (!isWildcardBind(addr) && !isLoopbackAddress(addr))) {
            const std::string formatted = formatAddress(addr);
            refuse("a bind on", formatted.c_str());
        }
        // Keep every network socket bound by a test pinned to loopback so nothing from another
        // machine can reach it and nothing it sends can leave this PC.
        static_cast<void>(
            resolveReal(gRealSetSockOpt, "setsockopt")(fd, SOL_SOCKET, SO_BINDTODEVICE, "lo", 3));
        errno = savedErrno;
    }
    const int rc = resolveReal(gRealBind, "bind")(fd, addr, len);
    const int bindErrno = errno;
    if (rc == 0 && isNetworkFamily(addr)) {
        sockaddr_storage bound{};
        socklen_t boundLen = sizeof(bound);
        auto* boundAddr = reinterpret_cast<sockaddr*>(&bound);
        if (::getsockname(fd, boundAddr, &boundLen) == 0) {
            const std::uint16_t actualPort = portOf(boundAddr);
            if (actualPort != 0U) {
                gPickedPorts[actualPort].store(true, std::memory_order_relaxed);
            }
        }
    }
    errno = bindErrno;
    return rc;
}

__attribute__((visibility("default"))) int setsockopt(int fd, int level, int optname,
                                                      const void* optval, socklen_t optlen) {
    if (isForbiddenMulticastOpt(level, optname)) { refuse("joining a multicast group", "LAN"); }
    return resolveReal(gRealSetSockOpt, "setsockopt")(fd, level, optname, optval, optlen);
}

__attribute__((visibility("default"))) int getaddrinfo(const char* node, const char* service,
                                                       const addrinfo* hints, addrinfo** res) {
    const bool numericOnly = hints != nullptr && (hints->ai_flags & AI_NUMERICHOST) != 0;
    if (!numericOnly && !isLiteralOrLocalHost(node)) { refuse("a name lookup for", node); }
    return resolveReal(gRealGetAddrInfo, "getaddrinfo")(node, service, hints, res);
}

__attribute__((visibility("default"))) int getnameinfo(const sockaddr* sa, socklen_t salen,
                                                       char* host, socklen_t hostlen, char* serv,
                                                       socklen_t servlen, int flags) {
    const bool wantsHostname = host != nullptr && hostlen > 0U && (flags & NI_NUMERICHOST) == 0;
    if (wantsHostname) {
        const std::string formatted = formatAddress(sa);
        refuse("a reverse lookup for", formatted.c_str());
    }
    return resolveReal(gRealGetNameInfo, "getnameinfo")(sa, salen, host, hostlen, serv, servlen,
                                                        flags);
}

__attribute__((visibility("default"))) struct hostent* gethostbyname(const char* name) {
    refuse("gethostbyname for", name);
}

__attribute__((visibility("default"))) struct hostent* gethostbyname2(const char* name,
                                                                      int /*af*/) {
    refuse("gethostbyname2 for", name);
}

__attribute__((visibility("default"))) int
gethostbyname_r(const char* name, struct hostent* /*ret*/, char* /*buf*/, size_t /*buflen*/,
                struct hostent** /*result*/, int* /*h_errnop*/) {
    refuse("gethostbyname_r for", name);
}

__attribute__((visibility("default"))) struct hostent*
gethostbyaddr(const void* /*addr*/, socklen_t /*len*/, int /*type*/) {
    refuse("gethostbyaddr", "on the network");
}

__attribute__((visibility("default"))) int
getaddrinfo_a(int /*mode*/, struct gaicb* /*list*/[], int /*nitems*/, struct sigevent* /*sevp*/) {
    refuse("getaddrinfo_a", "on the network");
}

__attribute__((visibility("default"))) int res_query(const char* dname, int /*cls*/, int /*type*/,
                                                     unsigned char* /*answer*/, int /*anslen*/) {
    refuse("res_query for", dname);
}

__attribute__((visibility("default"))) int res_search(const char* dname, int /*cls*/, int /*type*/,
                                                      unsigned char* /*answer*/, int /*anslen*/) {
    refuse("res_search for", dname);
}

__attribute__((visibility("default"))) int res_send(const unsigned char* /*msg*/, int /*msglen*/,
                                                    unsigned char* /*answer*/, int /*anslen*/) {
    refuse("res_send", "on the network");
}

__attribute__((visibility("default"))) int __res_nquery(void* /*statp*/, const char* dname,
                                                        int /*cls*/, int /*type*/,
                                                        unsigned char* /*answer*/, int /*anslen*/) {
    refuse("__res_nquery for", dname);
}

__attribute__((visibility("default"))) int __res_nsearch(void* /*statp*/, const char* dname,
                                                         int /*cls*/, int /*type*/,
                                                         unsigned char* /*answer*/,
                                                         int /*anslen*/) {
    refuse("__res_nsearch for", dname);
}

__attribute__((visibility("default"))) int res_nsend(void* /*statp*/, const unsigned char* /*msg*/,
                                                     int /*msglen*/, unsigned char* /*answer*/,
                                                     int /*anslen*/) {
    refuse("res_nsend", "on the network");
}

__attribute__((visibility("default"))) int __res_nsend(void* /*statp*/,
                                                       const unsigned char* /*msg*/, int /*msglen*/,
                                                       unsigned char* /*answer*/, int /*anslen*/) {
    refuse("__res_nsend", "on the network");
}

} // extern "C"

DISH_BEFORE_STATIC_OBJECTS_PRIO(guardTheNetwork, 103)
