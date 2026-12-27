// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/http/HttpExchange.h"

#include <QMetaObject>
#include <QObject>
#include <QSslCertificate>
#include <QSslSocket>
#include <QTimer>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace dish::http {
namespace {

std::string_view viewOf(const QByteArray& bytes) {
    return {bytes.constData(), static_cast<std::size_t>(bytes.size())};
}

// The origin form, "/path?query", encoded the way QNetworkAccessManager encoded it.
std::string targetOf(const QUrl& url) {
    const QUrl::FormattingOptions originForm = QUrl::RemoveScheme | QUrl::RemoveAuthority |
                                               QUrl::RemoveFragment | QUrl::NormalizePathSegments;
    return url.toEncoded(originForm).toStdString();
}

quint16 portOf(const QUrl& url) { return static_cast<quint16>(url.port()); }

// Scans complete HTTP/1.x response header blocks (skipping 1xx interim replies)
// and returns true if Content-Length alone or headers + Content-Length exceeds
// `maxBytes`. Sets `headersComplete` once the final response headers arrived.
bool exceedsDeclaredContentLength(std::string_view received, std::size_t maxBytes,
                                  bool& headersComplete) {
    std::size_t pos = 0U;
    while (pos < received.size()) {
        std::size_t endPos = std::string_view::npos;
        std::size_t delimLen = 0U;
        const std::size_t crlfEnd = received.find("\r\n\r\n", pos);
        const std::size_t lfEnd = received.find("\n\n", pos);
        if (crlfEnd != std::string_view::npos &&
            (lfEnd == std::string_view::npos || crlfEnd < lfEnd)) {
            endPos = crlfEnd;
            delimLen = 4U;
        } else if (lfEnd != std::string_view::npos) {
            endPos = lfEnd;
            delimLen = 2U;
        } else {
            return false;
        }

        const std::string_view headerBlock = received.substr(pos, endPos - pos);
        const std::size_t blockEnd = endPos + delimLen;

        const std::size_t firstNl = headerBlock.find('\n');
        std::string_view statusLine =
            firstNl == std::string_view::npos ? headerBlock : headerBlock.substr(0U, firstNl);
        if (statusLine.ends_with('\r')) { statusLine.remove_suffix(1U); }
        if (statusLine.starts_with("HTTP/1.") && statusLine.size() >= 12U && statusLine[8] == ' ' &&
            statusLine[9] == '1') {
            pos = blockEnd;
            continue;
        }

        headersComplete = true;
        std::size_t linePos = firstNl == std::string_view::npos ? headerBlock.size() : firstNl + 1U;
        while (linePos < headerBlock.size()) {
            const std::size_t nl = headerBlock.find('\n', linePos);
            std::string_view line = nl == std::string_view::npos
                                        ? headerBlock.substr(linePos)
                                        : headerBlock.substr(linePos, nl - linePos);
            if (line.ends_with('\r')) { line.remove_suffix(1U); }
            linePos = nl == std::string_view::npos ? headerBlock.size() : nl + 1U;

            const std::size_t colon = line.find(':');
            if (colon == std::string_view::npos) { continue; }
            const std::string_view name = line.substr(0U, colon);
            constexpr std::string_view kContentLength = "content-length";
            if (name.size() != kContentLength.size()) { continue; }
            bool match = true;
            for (std::size_t i = 0U; i < kContentLength.size(); ++i) {
                if (std::tolower(static_cast<unsigned char>(name[i])) != kContentLength[i]) {
                    match = false;
                    break;
                }
            }
            if (!match) { continue; }

            std::string_view val = line.substr(colon + 1U);
            const std::size_t first = val.find_first_not_of(" \t");
            if (first == std::string_view::npos) { continue; }
            const std::size_t last = val.find_last_not_of(" \t");
            val = val.substr(first, last - first + 1U);

            std::size_t contentLen = 0U;
            const auto [stop, ec] =
                std::from_chars(val.data(), val.data() + val.size(), contentLen, 10);
            if (ec == std::errc::result_out_of_range) { return true; }
            if (ec == std::errc() && stop == val.data() + val.size()) {
                if (contentLen > maxBytes || blockEnd > maxBytes - contentLen) { return true; }
            }
        }
        return false;
    }
    return false;
}

class Exchange : public QObject {
  public:
    Exchange(HttpRequest request, PeerCheck peerCheck, HttpDone done, QObject* owner);

    void start();

  private:
    void dialPlain();
    void dialEncrypted(const QSslConfiguration& tls);
    void onEncrypted();
    void send();
    bool drainSocketBounded();
    void onReadyRead();
    void onDisconnected();
    void onError(QAbstractSocket::SocketError error);
    void onDeadline();
    void readResponse(bool peerClosed);
    void fail(reducer::TransportFailure failure, const QString& error);
    void finish(HttpResult result);
    void deliver();

    HttpRequest request_;
    std::size_t maxResponseBytes_ = kDefaultMaxResponseBytes;
    bool headersChecked_ = false;
    PeerCheck peerCheck_;
    HttpDone done_;
    QSslSocket* socket_;
    QTimer* deadline_;
    QByteArray received_;
    HttpResult result_;
};

Exchange::Exchange(HttpRequest request, PeerCheck peerCheck, HttpDone done, QObject* owner)
    : QObject(owner), request_(std::move(request)),
      maxResponseBytes_(request_.maxResponseBytes > 0U ? request_.maxResponseBytes
                                                       : kDefaultMaxResponseBytes),
      peerCheck_(std::move(peerCheck)), done_(std::move(done)), socket_(new QSslSocket(this)),
      deadline_(new QTimer(this)) {
    deadline_->setSingleShot(true);
    QObject::connect(deadline_, &QTimer::timeout, this, &Exchange::onDeadline);
    QObject::connect(socket_, &QSslSocket::readyRead, this, &Exchange::onReadyRead);
    QObject::connect(socket_, &QSslSocket::disconnected, this, &Exchange::onDisconnected);
    QObject::connect(socket_, &QSslSocket::errorOccurred, this, &Exchange::onError);
}

void Exchange::start() {
    deadline_->start(request_.timeoutMs);
    if (request_.tls.has_value()) {
        dialEncrypted(*request_.tls);
        return;
    }
    dialPlain();
}

void Exchange::dialPlain() {
    QObject::connect(socket_, &QSslSocket::connected, this, &Exchange::send);
    socket_->connectToHost(request_.url.host(), portOf(request_.url));
}

// Every caller's configuration turns peer verification off, the certificates being self-signed,
// so no certificate error stops the handshake; trust is the pin onEncrypted checks.
void Exchange::dialEncrypted(const QSslConfiguration& tls) {
    QObject::connect(socket_, &QSslSocket::encrypted, this, &Exchange::onEncrypted);
    socket_->setSslConfiguration(tls);
    socket_->connectToHostEncrypted(request_.url.host(), portOf(request_.url));
}

// The first moment the peer's certificate can be checked, and still before a byte of the request,
// secrets included, has been written.
void Exchange::onEncrypted() {
    const bool trusted = !peerCheck_ || peerCheck_(socket_->peerCertificate().toDer());
    if (!trusted) {
        fail(reducer::TransportFailure::Aborted,
             QStringLiteral("the peer certificate was refused"));
        return;
    }
    send();
}

void Exchange::send() {
    const std::string bytes =
        wire::formatHttpRequest(viewOf(request_.method), targetOf(request_.url),
                                request_.url.authority(QUrl::FullyEncoded).toStdString(),
                                request_.headers, viewOf(request_.body));
    socket_->write(bytes.data(), static_cast<qint64>(bytes.size()));
}

bool Exchange::drainSocketBounded() {
    while (socket_->bytesAvailable() > 0) {
        const auto currentSize = static_cast<std::size_t>(received_.size());
        if (currentSize > maxResponseBytes_) {
            received_.clear();
            received_.squeeze();
            fail(reducer::TransportFailure::Aborted,
                 QStringLiteral("response exceeded %1-byte limit").arg(maxResponseBytes_));
            return false;
        }
        const std::size_t remainingBudget = (maxResponseBytes_ - currentSize) + 1U;
        const auto chunkLimit = static_cast<qint64>(std::min<std::size_t>(remainingBudget, 65536U));
        const QByteArray chunk = socket_->read(std::max<qint64>(1, chunkLimit));
        if (chunk.isEmpty()) { break; }
        received_.append(chunk);
        if (static_cast<std::size_t>(received_.size()) > maxResponseBytes_) {
            received_.clear();
            received_.squeeze();
            fail(reducer::TransportFailure::Aborted,
                 QStringLiteral("response exceeded %1-byte limit").arg(maxResponseBytes_));
            return false;
        }
        if (!headersChecked_ &&
            exceedsDeclaredContentLength(viewOf(received_), maxResponseBytes_, headersChecked_)) {
            received_.clear();
            received_.squeeze();
            fail(reducer::TransportFailure::Aborted,
                 QStringLiteral("Content-Length exceeded %1-byte limit").arg(maxResponseBytes_));
            return false;
        }
    }
    return true;
}

void Exchange::onReadyRead() {
    if (!drainSocketBounded()) { return; }
    readResponse(false);
}

void Exchange::onDisconnected() {
    if (!drainSocketBounded()) { return; }
    readResponse(true);
}

// A peer that hangs up is judged by what it sent before it did, in onDisconnected: that is how a
// body with no declared length ends.
void Exchange::onError(QAbstractSocket::SocketError error) {
    if (error == QAbstractSocket::RemoteHostClosedError) { return; }
    fail(transportFailureOf(error), socket_->errorString());
}

void Exchange::onDeadline() {
    fail(reducer::TransportFailure::TimedOut,
         QStringLiteral("no answer within %1 ms").arg(request_.timeoutMs));
}

void Exchange::readResponse(bool peerClosed) {
    wire::HttpParse parse = wire::parseHttpResponse(viewOf(received_), peerClosed);
    switch (parse.state) {
    case wire::HttpParse::State::Incomplete:
        return;
    case wire::HttpParse::State::Malformed:
        fail(reducer::TransportFailure::Other,
             QStringLiteral("the answer was not a whole HTTP response"));
        return;
    case wire::HttpParse::State::Complete:
        finish(HttpResult{std::move(parse.response), reducer::TransportFailure::None, QString()});
        return;
    }
}

void Exchange::fail(reducer::TransportFailure failure, const QString& error) {
    finish(HttpResult{wire::HttpResponse{}, failure, error});
}

// The socket stops talking to this the moment the outcome is settled, so nothing can arrive after
// it; the socket is closed, and the outcome handed over, from the event loop rather than from
// inside one of the socket's own signals.
void Exchange::finish(HttpResult result) {
    deadline_->stop();
    socket_->disconnect(this);
    result_ = std::move(result);
    QMetaObject::invokeMethod(this, &Exchange::deliver, Qt::QueuedConnection);
}

// `done` goes last and nothing of this is touched after it: it may destroy the owner, and this
// with it.
void Exchange::deliver() {
    socket_->abort();
    const HttpDone done = std::move(done_);
    const HttpResult result = std::move(result_);
    deleteLater();
    done(result);
}

} // namespace

void exchangeHttp(QObject* owner, HttpRequest request, PeerCheck peerCheck, HttpDone done) {
    auto* exchange = new Exchange(std::move(request), std::move(peerCheck), std::move(done), owner);
    exchange->start();
}

reducer::TransportFailure transportFailureOf(QAbstractSocket::SocketError error) {
    switch (error) {
    case QAbstractSocket::ConnectionRefusedError:
        return reducer::TransportFailure::Refused;
    case QAbstractSocket::SslHandshakeFailedError:
        return reducer::TransportFailure::Tls;
    default:
        // Host not found, no route, and the other ways a dial comes to nothing.
        return reducer::TransportFailure::Unreachable;
    }
}

} // namespace dish::http
