// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/moonlight/MoonlightXmlParser.h"

#include <QByteArray>
#include <QString>
#include <QUrl>
#include <QXmlStreamReader>

#include <cctype>
#include <charconv>
#include <system_error>

namespace dish::moonxml {
namespace {

constexpr int kDefaultOk = 200;

std::optional<int> parseSignedInt(std::string_view text) {
    if (text.empty()) { return std::nullopt; }
    int value = 0;
    const auto [stop, ec] = std::from_chars(text.data(), text.data() + text.size(), value, 10);
    if (ec != std::errc() || stop != text.data() + text.size()) { return std::nullopt; }
    return value;
}

std::optional<std::uint32_t> parseU32(std::string_view text) {
    if (text.empty()) { return std::nullopt; }
    std::uint32_t value = 0U;
    const auto [stop, ec] = std::from_chars(text.data(), text.data() + text.size(), value, 10);
    if (ec != std::errc() || stop != text.data() + text.size()) { return std::nullopt; }
    return value;
}

bool containsNoCase(std::string_view haystack, std::string_view needle) {
    if (needle.size() > haystack.size()) { return false; }
    const auto lower = [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    };
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        std::size_t j = 0;
        while (j < needle.size() && lower(haystack[i + j]) == lower(needle[j])) { ++j; }
        if (j == needle.size()) { return true; }
    }
    return false;
}

QByteArray toByteArray(std::string_view sv) {
    return QByteArray::fromRawData(sv.data(), static_cast<qsizetype>(sv.size()));
}

bool advanceToRoot(QXmlStreamReader& reader) {
    while (reader.readNextStartElement()) {
        if (reader.name() == u"root") { return true; }
        reader.skipCurrentElement();
    }
    return false;
}

std::optional<int> rootStatusCode(const QXmlStreamReader& reader) {
    const QXmlStreamAttributes attrs = reader.attributes();
    if (!attrs.hasAttribute(u"status_code")) { return std::nullopt; }
    const std::string raw = attrs.value(u"status_code").toString().toStdString();
    return parseSignedInt(raw);
}

std::optional<std::string> rootStatusMessage(const QXmlStreamReader& reader) {
    const QXmlStreamAttributes attrs = reader.attributes();
    if (!attrs.hasAttribute(u"status_message")) { return std::nullopt; }
    return attrs.value(u"status_message").toString().toStdString();
}

} // namespace

std::optional<std::string> tagValue(std::string_view xml, std::string_view tag) {
    QXmlStreamReader reader(toByteArray(xml));
    const QString target = QString::fromUtf8(tag.data(), static_cast<qsizetype>(tag.size()));
    while (!reader.atEnd()) {
        if (reader.readNext() == QXmlStreamReader::StartElement && reader.name() == target) {
            const QString text = reader.readElementText(QXmlStreamReader::SkipChildElements);
            if (reader.hasError()) { return std::nullopt; }
            return text.toStdString();
        }
    }
    return std::nullopt;
}

std::optional<int> tagInt(std::string_view xml, std::string_view tag) {
    const auto val = tagValue(xml, tag);
    return val ? parseSignedInt(*val) : std::nullopt;
}

std::optional<int> statusCode(std::string_view xml) {
    QXmlStreamReader reader(toByteArray(xml));
    return advanceToRoot(reader) ? rootStatusCode(reader) : std::nullopt;
}

std::optional<std::string> statusMessage(std::string_view xml) {
    QXmlStreamReader reader(toByteArray(xml));
    return advanceToRoot(reader) ? rootStatusMessage(reader) : std::nullopt;
}

std::optional<Status> parseStatus(std::string_view xml) {
    QXmlStreamReader reader(toByteArray(xml));
    if (!advanceToRoot(reader)) { return std::nullopt; }
    Status status;
    status.code = rootStatusCode(reader).value_or(kDefaultOk);
    status.message = rootStatusMessage(reader).value_or("");
    while (reader.readNextStartElement()) {
        if (reader.name() == u"resume") {
            const std::string raw =
                reader.readElementText(QXmlStreamReader::SkipChildElements).toStdString();
            status.resume = parseSignedInt(raw).value_or(0) == 1;
        } else {
            reader.skipCurrentElement();
        }
    }
    if (reader.hasError()) { return std::nullopt; }
    return status;
}

moonproto::HostVendor detectHostVendor(std::string_view xml, const ServerInfo& info) {
    if (containsNoCase(xml, "punktfunk") || containsNoCase(info.state, "PUNKTFUNK")) {
        return moonproto::HostVendor::Punktfunk;
    }
    if (containsNoCase(xml, "vibepollo") || containsNoCase(info.state, "VIBEPOLLO") ||
        tagValue(xml, "PyroWave").has_value()) {
        return moonproto::HostVendor::Vibepollo;
    }
    if (containsNoCase(xml, "apollo") || containsNoCase(info.state, "APOLLO") ||
        tagValue(xml, "Permission").has_value() || tagValue(xml, "OtpPair").has_value() ||
        containsNoCase(xml, "SudoVDA")) {
        return moonproto::HostVendor::Apollo;
    }
    if (containsNoCase(xml, "wolf") || containsNoCase(info.state, "WOLF")) {
        return moonproto::HostVendor::Wolf;
    }
    if (containsNoCase(xml, "sunshine") || containsNoCase(info.state, "SUNSHINE") ||
        info.appVersion.rfind("7.1.431", 0) == 0) {
        return moonproto::HostVendor::Sunshine;
    }
    return moonproto::HostVendor::Unknown;
}

std::optional<ServerInfo> parseServerInfo(std::string_view xml) {
    QXmlStreamReader reader(toByteArray(xml));
    if (!advanceToRoot(reader)) { return std::nullopt; }
    if (rootStatusCode(reader).value_or(kDefaultOk) != 200) { return std::nullopt; }

    ServerInfo info;
    int otpPair = 0;
    while (reader.readNextStartElement()) {
        const QStringView name = reader.name();
        if (name == u"SupportedDisplayMode") {
            while (reader.readNextStartElement()) {
                if (reader.name() == u"DisplayMode") {
                    DisplayMode mode;
                    while (reader.readNextStartElement()) {
                        const QStringView f = reader.name();
                        const std::string val =
                            reader.readElementText(QXmlStreamReader::SkipChildElements)
                                .toStdString();
                        if (f == u"Width") {
                            mode.width = parseSignedInt(val).value_or(0);
                        } else if (f == u"Height") {
                            mode.height = parseSignedInt(val).value_or(0);
                        } else if (f == u"RefreshRate") {
                            mode.refreshRate = parseSignedInt(val).value_or(0);
                        }
                    }
                    if (mode.width > 0 && mode.height > 0) { info.displayModes.push_back(mode); }
                } else {
                    reader.skipCurrentElement();
                }
            }
            continue;
        }

        const std::string val =
            reader.readElementText(QXmlStreamReader::SkipChildElements).toStdString();
        if (name == u"hostname") {
            info.hostname = val;
        } else if (name == u"uniqueid") {
            info.uuid = val;
        } else if (name == u"appversion") {
            info.appVersion = val;
        } else if (name == u"state") {
            info.state = val;
        } else if (name == u"HttpsPort") {
            info.httpsPort = parseSignedInt(val).value_or(0);
        } else if (name == u"ExternalPort") {
            info.externalPort = parseSignedInt(val).value_or(0);
        } else if (name == u"PairStatus") {
            info.pairStatus = parseSignedInt(val).value_or(0);
        } else if (name == u"currentgame") {
            info.currentGame = parseSignedInt(val).value_or(0);
        } else if (name == u"mac") {
            info.mac = val;
        } else if (name == u"ServerCodecModeSupport") {
            info.serverCodecModeSupport = parseU32(val).value_or(0U);
        } else if (name == u"Permission") {
            info.permission = parseU32(val).value_or(0U);
        } else if (name == u"OtpPair") {
            otpPair = parseSignedInt(val).value_or(0);
        }
    }
    if (reader.hasError() || info.hostname.empty()) { return std::nullopt; }

    info.vendor = detectHostVendor(xml, info);
    info.supportsOtpPair = info.vendor == moonproto::HostVendor::Apollo ||
                           info.vendor == moonproto::HostVendor::Vibepollo || otpPair != 0;
    info.supportsVirtualDisplay = info.vendor == moonproto::HostVendor::Apollo ||
                                  info.vendor == moonproto::HostVendor::Vibepollo ||
                                  containsNoCase(xml, "SudoVDA");
    info.supportsDoubleRefresh = info.vendor == moonproto::HostVendor::Apollo ||
                                 info.vendor == moonproto::HostVendor::Vibepollo;
    return info;
}

std::optional<std::vector<AppEntry>> parseAppList(std::string_view xml) {
    QXmlStreamReader reader(toByteArray(xml));
    if (!advanceToRoot(reader)) { return std::nullopt; }
    if (rootStatusCode(reader).value_or(kDefaultOk) != 200) { return std::nullopt; }

    std::vector<AppEntry> apps;
    while (reader.readNextStartElement()) {
        if (reader.name() != u"App") {
            reader.skipCurrentElement();
            continue;
        }
        AppEntry entry;
        bool hasTitle = false;
        while (reader.readNextStartElement()) {
            const QStringView name = reader.name();
            const std::string val =
                reader.readElementText(QXmlStreamReader::SkipChildElements).toStdString();
            if (name == u"AppTitle") {
                entry.title = val;
                hasTitle = true;
            } else if (name == u"ID") {
                entry.id = val;
            } else if (name == u"IsHdrSupported") {
                entry.hdrSupported = parseSignedInt(val).value_or(0) != 0;
            }
        }
        if (reader.hasError()) { return std::nullopt; }
        if (hasTitle && !entry.id.empty()) { apps.push_back(std::move(entry)); }
    }
    if (reader.hasError()) { return std::nullopt; }
    return apps;
}

std::optional<LaunchResult> parseLaunch(std::string_view xml) {
    const auto status = parseStatus(xml);
    if (!status || !status->ok()) { return std::nullopt; }
    const auto rawUrl = tagValue(xml, "sessionUrl0");
    if (!rawUrl || rawUrl->empty()) { return std::nullopt; }

    QString urlText = QString::fromStdString(*rawUrl).trimmed();
    if (!urlText.contains(QLatin1String("://"))) { urlText.prepend(QLatin1String("rtsp://")); }
    const QUrl parsed(urlText, QUrl::StrictMode);
    if (!parsed.isValid() || parsed.host().isEmpty()) { return std::nullopt; }
    const int port = parsed.port(-1);
    if (port == 0 || port > 65535) { return std::nullopt; }

    LaunchResult result;
    result.rtspHost = parsed.host().toStdString();
    result.rtspPort = port > 0 ? port : 0;
    result.launched =
        tagInt(xml, "gamesession").value_or(0) == 1 || tagInt(xml, "resume").value_or(0) == 1;
    return result;
}

bool pairedFlag(std::string_view xml) { return tagInt(xml, "paired").value_or(0) == 1; }

} // namespace dish::moonxml
