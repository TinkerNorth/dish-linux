// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/DeepLinkCodec.h"

#include <QByteArray>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QString>
#include <QUrl>
#include <QUrlQuery>

#include <charconv>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace dish::net {

namespace {

using reducer::DeepLink;
using reducer::DeepLinkTarget;
using reducer::kMaxDeepLinkAddressLength;
using reducer::kMaxDeepLinkIdLength;
using reducer::kMaxDeepLinkLength;
using reducer::kMaxDeepLinkNameLength;

bool hasControlChar(std::string_view sv) noexcept {
    for (const char c : sv) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20U || u == 0x7FU) { return true; }
    }
    return false;
}

bool isHexDigit(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Decodes RFC 3986 percent-escapes strictly via QByteArray::fromPercentEncoding, rejecting
// malformed `%` sequences and any control byte (< 0x20 or 0x7F) before or after decoding.
std::optional<std::string> decodeStrict(const QString& encoded, bool plusAsSpace) {
    QByteArray raw = encoded.toUtf8();
    if (hasControlChar(std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())))) {
        return std::nullopt;
    }
    for (qsizetype i = 0; i < raw.size(); ++i) {
        if (raw[i] == '%') {
            if (i + 2 >= raw.size() || !isHexDigit(raw[i + 1]) || !isHexDigit(raw[i + 2])) {
                return std::nullopt;
            }
            i += 2;
        } else if (plusAsSpace && raw[i] == '+') {
            raw[i] = ' ';
        }
    }
    const QByteArray decoded = QByteArray::fromPercentEncoding(raw);
    std::string out(decoded.constData(), static_cast<std::size_t>(decoded.size()));
    if (hasControlChar(out)) { return std::nullopt; }
    return out;
}

bool isSafeObjectId(std::string_view id) noexcept {
    if (id.empty() || id.size() > kMaxDeepLinkIdLength || id == "." || id == "..") { return false; }
    for (const char c : id) {
        if (c == '/' || c == '\\') { return false; }
    }
    return !hasControlChar(id);
}

std::optional<int> parseStrictPort(std::string_view sv) noexcept {
    if (sv.empty() || sv.size() > 5U) { return std::nullopt; }
    int value = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (ec != std::errc{} || ptr != sv.data() + sv.size() || value < 1 || value > 65535) {
        return std::nullopt;
    }
    return value;
}

bool isStrictPinDigits(std::string_view sv) noexcept {
    if (sv.size() < 4U || sv.size() > 8U) { return false; }
    for (const char c : sv) {
        if (c < '0' || c > '9') { return false; }
    }
    return true;
}

std::optional<std::string> extractQuerySlotId(const QUrlQuery& query) {
    for (const auto& [rawKey, rawVal] : query.queryItems(QUrl::FullyEncoded)) {
        if (rawKey.compare(QLatin1String("slot"), Qt::CaseInsensitive) == 0) {
            const auto decoded = decodeStrict(rawVal, /*plusAsSpace=*/false);
            if (decoded.has_value() && isSafeObjectId(*decoded)) { return decoded; }
        }
    }
    return std::nullopt;
}

std::optional<DeepLink> parsePairRelay(const QUrlQuery& query) {
    DeepLink link;
    link.target = DeepLinkTarget::PairRelay;
    link.transport = "satellite";
    for (const auto& [rawKey, rawVal] : query.queryItems(QUrl::FullyEncoded)) {
        const auto val = decodeStrict(rawVal, /*plusAsSpace=*/true);
        if (!val.has_value() || val->size() > 255U) { return std::nullopt; }
        const QString key = rawKey.toLower();
        if (key == QLatin1String("v")) {
            if (*val != "1") { return std::nullopt; }
        } else if (key == QLatin1String("host") || key == QLatin1String("address")) {
            if (val->size() <= kMaxDeepLinkAddressLength) { link.address = *val; }
        } else if (key == QLatin1String("name") || key == QLatin1String("pc")) {
            if (val->size() <= kMaxDeepLinkNameLength) { link.name = *val; }
        } else if (key == QLatin1String("pin") || key == QLatin1String("code")) {
            if (!isStrictPinDigits(*val)) { return std::nullopt; }
            link.pin = *val;
        } else if (key == QLatin1String("protocol") || key == QLatin1String("transport")) {
            const std::string p = QString::fromStdString(*val).toLower().toStdString();
            if (p != "satellite" && p != "moonlight") { return std::nullopt; }
            link.transport = p;
        }
    }
    if (link.pin.empty() || (link.address.empty() && link.name.empty())) { return std::nullopt; }
    return link;
}

std::optional<DeepLink> parseCustomConnectionLink(const QUrlQuery& query) {
    DeepLink link;
    link.target = DeepLinkTarget::CustomConnection;
    std::string hostParam;
    std::string portParam;
    for (const auto& [rawKey, rawVal] : query.queryItems(QUrl::FullyEncoded)) {
        const auto val = decodeStrict(rawVal, /*plusAsSpace=*/true);
        if (!val.has_value()) { return std::nullopt; }
        const QString key = rawKey.toLower();
        if (key == QLatin1String("address")) {
            if (val->size() <= kMaxDeepLinkAddressLength) { link.address = *val; }
        } else if (key == QLatin1String("host")) {
            if (val->size() <= kMaxDeepLinkAddressLength) { hostParam = *val; }
        } else if (key == QLatin1String("port")) {
            if (parseStrictPort(*val).has_value()) { portParam = *val; }
        } else if (key == QLatin1String("udp") || key == QLatin1String("udpport")) {
            if (const auto p = parseStrictPort(*val); p.has_value()) { link.udpPort = *p; }
        } else if (key == QLatin1String("transport") || key == QLatin1String("protocol")) {
            const std::string t = QString::fromStdString(*val).toLower().toStdString();
            if (t == "auto" || t == "satellite" || t == "moonlight") { link.transport = t; }
        } else if (key == QLatin1String("name")) {
            if (val->size() <= kMaxDeepLinkNameLength) { link.name = *val; }
        }
    }
    if (link.address.empty() && !hostParam.empty()) { link.address = hostParam; }
    if (!link.address.empty() && !portParam.empty()) {
        const std::size_t firstColon = link.address.find(':');
        const std::size_t lastColon = link.address.rfind(':');
        const bool isBareIpv6 = firstColon != std::string::npos && firstColon != lastColon &&
                                link.address.front() != '[';
        if (isBareIpv6) {
            const std::string combined = "[" + link.address + "]:" + portParam;
            if (combined.size() <= kMaxDeepLinkAddressLength) { link.address = combined; }
        } else if (firstColon == std::string::npos || link.address.back() == ']') {
            const std::string combined = link.address + ":" + portParam;
            if (combined.size() <= kMaxDeepLinkAddressLength) { link.address = combined; }
        }
    }
    return link;
}

DeepLink staticLink(DeepLinkTarget target) {
    DeepLink link;
    link.target = target;
    return link;
}

std::optional<DeepLink> parseSingleIdRoute(DeepLinkTarget target, const QString& cleanPath) {
    if (cleanPath.isEmpty() || cleanPath.contains(QLatin1Char('/'))) { return std::nullopt; }
    const auto decoded = decodeStrict(cleanPath, /*plusAsSpace=*/false);
    if (!decoded.has_value() || !isSafeObjectId(*decoded)) { return std::nullopt; }
    return DeepLink{target, *decoded, {}, "auto", {}, {}, 0};
}

} // namespace

std::optional<DeepLink> parseDeepLink(std::string_view rawUri) {
    if (rawUri.empty() || rawUri.size() > kMaxDeepLinkLength || hasControlChar(rawUri)) {
        return std::nullopt;
    }
    const QByteArray rawBytes(rawUri.data(), static_cast<qsizetype>(rawUri.size()));
    if (!rawBytes.startsWith("dish://") &&
        !QString::fromLatin1(rawBytes.left(7))
             .startsWith(QLatin1String("dish://"), Qt::CaseInsensitive)) {
        return std::nullopt;
    }

    // Reject authority userinfo or port syntax (e.g. dish://user@home, dish://home:8080).
    const std::string_view rest = rawUri.substr(7U);
    const std::size_t authEnd = rest.find_first_of("/?#");
    const std::string_view authority =
        authEnd == std::string_view::npos ? rest : rest.substr(0U, authEnd);
    if (authority.find('@') != std::string_view::npos ||
        authority.find(':') != std::string_view::npos) {
        return std::nullopt;
    }

    const QUrl url = QUrl::fromEncoded(rawBytes, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("dish")) { return std::nullopt; }

    const QString route = url.host().toLower();
    QString cleanPath = url.path(QUrl::FullyEncoded);
    if (cleanPath.startsWith(QLatin1Char('/'))) { cleanPath.remove(0, 1); }
    while (cleanPath.endsWith(QLatin1Char('/'))) { cleanPath.chop(1); }
    const QUrlQuery query(url);

    if (route.isEmpty() || route == QLatin1String("home")) {
        return cleanPath.isEmpty() ? std::optional<DeepLink>{staticLink(DeepLinkTarget::Home)}
                                   : std::nullopt;
    }
    if (route == QLatin1String("bindings")) {
        if (!cleanPath.isEmpty()) {
            return parseSingleIdRoute(DeepLinkTarget::BindingDetail, cleanPath);
        }
        if (const auto slot = extractQuerySlotId(query)) {
            return DeepLink{DeepLinkTarget::BindingDetail, *slot, {}, "auto", {}, {}, 0};
        }
        return staticLink(DeepLinkTarget::Home);
    }
    if (route == QLatin1String("controllers")) {
        if (!cleanPath.isEmpty()) {
            return parseSingleIdRoute(DeepLinkTarget::ControllerDetail, cleanPath);
        }
        if (const auto slot = extractQuerySlotId(query)) {
            return DeepLink{DeepLinkTarget::ControllerDetail, *slot, {}, "auto", {}, {}, 0};
        }
        return staticLink(DeepLinkTarget::Controllers);
    }
    if (route == QLatin1String("connections")) {
        return cleanPath.isEmpty()
                   ? std::optional<DeepLink>{staticLink(DeepLinkTarget::Connections)}
                   : parseSingleIdRoute(DeepLinkTarget::PcDetail, cleanPath);
    }
    if (route == QLatin1String("settings")) {
        return cleanPath.isEmpty() ? std::optional<DeepLink>{staticLink(DeepLinkTarget::Settings)}
                                   : std::nullopt;
    }
    if (route == QLatin1String("diagnostics")) {
        return cleanPath.isEmpty()
                   ? std::optional<DeepLink>{staticLink(DeepLinkTarget::Diagnostics)}
                   : std::nullopt;
    }
    if (route == QLatin1String("setup")) {
        return cleanPath.isEmpty() ? std::optional<DeepLink>{staticLink(DeepLinkTarget::Setup)}
                                   : std::nullopt;
    }
    if (route == QLatin1String("scan")) {
        return cleanPath.isEmpty() ? std::optional<DeepLink>{staticLink(DeepLinkTarget::Scan)}
                                   : std::nullopt;
    }
    if (route == QLatin1String("binding")) {
        return parseSingleIdRoute(DeepLinkTarget::BindingDetail, cleanPath);
    }
    if (route == QLatin1String("controller")) {
        return parseSingleIdRoute(DeepLinkTarget::ControllerDetail, cleanPath);
    }
    if (route == QLatin1String("pc")) {
        return parseSingleIdRoute(DeepLinkTarget::PcDetail, cleanPath);
    }
    if (route == QLatin1String("pair-relay")) {
        return cleanPath.isEmpty() ? parsePairRelay(query) : std::nullopt;
    }
    if (route == QLatin1String("custom-connection")) {
        return cleanPath.isEmpty() ? parseCustomConnectionLink(query) : std::nullopt;
    }
    return std::nullopt;
}

reducer::LaunchOptions parseLaunchArgs(const QStringList& args) {
    reducer::LaunchOptions out;
    if (args.size() <= 1) { return out; }

    QCommandLineParser parser;
    const QCommandLineOption backgroundOpt(QStringLiteral("background"));
    const QCommandLineOption handheldOpt(
        QStringList{QStringLiteral("handheld"), QStringLiteral("gamescope")});
    parser.addOption(backgroundOpt);
    parser.addOption(handheldOpt);
    // Tolerate unknown desktop/Qt flags without exiting; inspect known options & positional URI.
    (void)parser.parse(args);

    out.startInBackground = parser.isSet(backgroundOpt);
    out.handheldMode = parser.isSet(handheldOpt);
    for (const QString& pos : parser.positionalArguments()) {
        if (pos.startsWith(QLatin1String("dish://"), Qt::CaseInsensitive)) {
            out.rawUri = pos.toStdString();
            out.deepLink = parseDeepLink(out.rawUri);
            break;
        }
    }
    return out;
}

} // namespace dish::net
