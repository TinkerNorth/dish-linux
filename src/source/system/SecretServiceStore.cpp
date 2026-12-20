// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/SecretServiceStore.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QEventLoop>
#include <QLoggingCategory>
#include <QMap>
#include <QTimer>
#include <QVariant>
#include <QVariantList>

#include <mutex>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcSecret, "dish.secret", QtInfoMsg)

constexpr const char* kService = "org.freedesktop.secrets";
constexpr const char* kServicePath = "/org/freedesktop/secrets";
constexpr const char* kServiceIface = "org.freedesktop.Secret.Service";
constexpr const char* kCollectionIface = "org.freedesktop.Secret.Collection";
constexpr const char* kItemIface = "org.freedesktop.Secret.Item";
constexpr const char* kPromptIface = "org.freedesktop.Secret.Prompt";
constexpr const char* kDefaultCollection = "/org/freedesktop/secrets/aliases/default";

// "plain" sends the secret over the session bus unencrypted. The bus socket is
// mode 0600 in the user's own runtime directory, so the alternative — the
// dh-ietf1024 handshake — would be encrypting a channel only this user can read
// against an attacker who, by then, is already this user.
constexpr const char* kPlainAlgorithm = "plain";

// A local D-Bus round trip is sub-millisecond. This bound exists only so a wedged
// or half-dead keyring cannot hang the connect path forever.
constexpr int kCallTimeoutMs = 1500;
// Longer: an unlock can legitimately be waiting for the user's password prompt.
constexpr int kPromptTimeoutMs = 120000;

// Distinguishes our items from every other application's in a shared keyring, and
// "xdg:schema" is the convention libsecret and every keyring UI expect.
constexpr const char* kSchema = "com.tinkernorth.Dish.PairingKey";

using StringMap = QMap<QString, QString>;

// org.freedesktop.Secret.Item.GetSecret returns (oayays).
struct SecretValue {
    QDBusObjectPath session;
    QByteArray parameters;
    QByteArray value;
    QString contentType;
};

QDBusArgument& operator<<(QDBusArgument& arg, const SecretValue& s) {
    arg.beginStructure();
    arg << s.session << s.parameters << s.value << s.contentType;
    arg.endStructure();
    return arg;
}

// Returning the const reference parameter is the shape QtDBus documents for a
// demarshalling operator, and the one its own container operators chain on.
// A temporary argument would leave that reference dangling, so the rvalue
// overload is deleted: streaming from anything but an lvalue does not compile.
const QDBusArgument& operator>>(QDBusArgument&& arg, SecretValue& s) = delete;
const QDBusArgument& operator>>(const QDBusArgument& arg, SecretValue& s) {
    arg.beginStructure();
    arg >> s.session >> s.parameters >> s.value >> s.contentType;
    arg.endStructure();
    return arg;
}

// Once per process, and safe to reach from two threads at once, which the plain
// `static bool` this replaces was not.
void registerTypes() {
    static std::once_flag once;
    std::call_once(once, [] {
        qDBusRegisterMetaType<SecretValue>();
        qDBusRegisterMetaType<StringMap>();
    });
}

StringMap attributesFor(const QString& id) {
    StringMap attrs;
    attrs.insert(QStringLiteral("xdg:schema"), QLatin1String(kSchema));
    attrs.insert(QStringLiteral("application"), QStringLiteral("dish"));
    attrs.insert(QStringLiteral("satellite"), id);
    return attrs;
}

bool isNullPath(const QDBusObjectPath& path) {
    return path.path().isEmpty() || path.path() == QLatin1String("/");
}

// Direct D-Bus method call without QDBusInterface, avoiding the synchronous
// 25-second XML Introspect() round-trip on every object path.
QDBusMessage callSecretMethod(const QDBusConnection& bus, const QString& path, const QString& iface,
                              const QString& method, const QVariantList& args = {},
                              int timeoutMs = kCallTimeoutMs) {
    QDBusMessage msg =
        QDBusMessage::createMethodCall(QString::fromLatin1(kService), path, iface, method);
    msg.setArguments(args);
    return bus.call(msg, QDBus::Block, timeoutMs);
}

// Blocks on a Prompt object until it completes, is dismissed, or the bound
// expires. Returns false on dismissal and on timeout alike: both mean "we did not
// get what we asked for", and the caller's response to each is the same.
bool awaitPrompt(const QDBusObjectPath& promptPath) {
    if (isNullPath(promptPath)) { return true; }

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return false; }

    QEventLoop loop;
    bool dismissed = true;
    const bool connected = bus.connect(QString::fromLatin1(kService), promptPath.path(),
                                       QString::fromLatin1(kPromptIface),
                                       QStringLiteral("Completed"), &loop, SLOT(quit()));
    if (!connected) { return false; }

    // The signal carries (bool dismissed, variant result); a second connection
    // reads the flag, since the SLOT(quit()) above cannot.
    QObject context;
    bus.connect(QString::fromLatin1(kService), promptPath.path(), QString::fromLatin1(kPromptIface),
                QStringLiteral("Completed"), &context, SLOT(deleteLater()));

    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    guard.start(kPromptTimeoutMs);

    const QDBusMessage reply =
        callSecretMethod(bus, promptPath.path(), QString::fromLatin1(kPromptIface),
                         QStringLiteral("Prompt"), {QString()});
    if (reply.type() != QDBusMessage::ReplyMessage) { return false; }

    loop.exec();
    dismissed = !guard.isActive(); // fired == timed out
    return !dismissed;
}

} // namespace

SecretServiceStore::SecretServiceStore() {
    registerTypes();

    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        qCInfo(lcSecret) << "no session bus; pairing keys stay in the config file";
        return;
    }

    // OpenSession is also the liveness probe: a service that is absent gets an
    // immediate ServiceUnknown error without a 25 s XML Introspect() wait, and
    // an activatable service starts on demand within kCallTimeoutMs.
    const QDBusMessage reply = callSecretMethod(
        bus, QString::fromLatin1(kServicePath), QString::fromLatin1(kServiceIface),
        QStringLiteral("OpenSession"),
        {QString::fromLatin1(kPlainAlgorithm), QVariant::fromValue(QDBusVariant(QString()))});
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().size() < 2) {
        qCInfo(lcSecret) << "no Secret Service on the bus or session refused:"
                         << reply.errorMessage();
        return;
    }

    const auto path = qdbus_cast<QDBusObjectPath>(reply.arguments().at(1));
    if (isNullPath(path)) { return; }

    sessionPath_ = path.path();
    available_ = true;
    qCInfo(lcSecret) << "pairing keys are stored in the desktop keyring";
}

namespace {

// The item paths a search found, unlocked. A locked keyring is asked to unlock, which may put a
// password prompt on screen; empty when nothing matched or the unlock was refused.
QList<QDBusObjectPath> unlockedItems(const QDBusConnection& bus, const QDBusMessage& found) {
    auto unlocked = qdbus_cast<QList<QDBusObjectPath>>(found.arguments().at(0));
    if (!unlocked.isEmpty() || found.arguments().size() < 2) { return unlocked; }
    const auto locked = qdbus_cast<QList<QDBusObjectPath>>(found.arguments().at(1));
    if (locked.isEmpty()) { return {}; }

    const QDBusMessage unlockReply =
        callSecretMethod(bus, QString::fromLatin1(kServicePath), QString::fromLatin1(kServiceIface),
                         QStringLiteral("Unlock"), {QVariant::fromValue(locked)});
    if (unlockReply.type() != QDBusMessage::ReplyMessage || unlockReply.arguments().size() < 2) {
        return {};
    }
    if (!awaitPrompt(qdbus_cast<QDBusObjectPath>(unlockReply.arguments().at(1)))) { return {}; }
    unlocked = qdbus_cast<QList<QDBusObjectPath>>(unlockReply.arguments().at(0));
    return unlocked.isEmpty() ? locked : unlocked;
}

} // namespace

// The secret one item holds, read through the session opened at construction.
std::optional<QString> SecretServiceStore::secretAt(const QDBusObjectPath& itemPath) const {
    const QDBusMessage secret = callSecretMethod(
        QDBusConnection::sessionBus(), itemPath.path(), QString::fromLatin1(kItemIface),
        QStringLiteral("GetSecret"), {QVariant::fromValue(QDBusObjectPath(sessionPath_))});
    if (secret.type() != QDBusMessage::ReplyMessage || secret.arguments().isEmpty()) {
        return std::nullopt;
    }
    SecretValue value;
    const auto arg = secret.arguments().at(0).value<QDBusArgument>();
    arg >> value;
    if (value.value.isEmpty()) { return std::nullopt; }
    return QString::fromUtf8(value.value);
}

std::optional<QString> SecretServiceStore::read(const QString& id) const {
    if (!available_) { return std::nullopt; }

    const QDBusConnection bus = QDBusConnection::sessionBus();
    const QDBusMessage found =
        callSecretMethod(bus, QString::fromLatin1(kServicePath), QString::fromLatin1(kServiceIface),
                         QStringLiteral("SearchItems"), {QVariant::fromValue(attributesFor(id))});
    if (found.type() != QDBusMessage::ReplyMessage || found.arguments().isEmpty()) {
        return std::nullopt;
    }
    const auto items = unlockedItems(bus, found);
    if (items.isEmpty()) { return std::nullopt; }
    return secretAt(items.first());
}

bool SecretServiceStore::write(const QString& id, const QString& secretHex) {
    if (!available_) { return false; }

    QVariantMap properties;
    properties.insert(QStringLiteral("org.freedesktop.Secret.Item.Label"),
                      QStringLiteral("Dish pairing key — %1").arg(id));
    properties.insert(QStringLiteral("org.freedesktop.Secret.Item.Attributes"),
                      QVariant::fromValue(attributesFor(id)));

    SecretValue value;
    value.session = QDBusObjectPath(sessionPath_);
    value.value = secretHex.toUtf8();
    value.contentType = QStringLiteral("text/plain");

    // replace=true: re-pairing must overwrite, not accumulate a second item that
    // SearchItems could then return in either order.
    const QDBusMessage reply =
        callSecretMethod(QDBusConnection::sessionBus(), QString::fromLatin1(kDefaultCollection),
                         QString::fromLatin1(kCollectionIface), QStringLiteral("CreateItem"),
                         {properties, QVariant::fromValue(value), true});
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().size() < 2) {
        qCWarning(lcSecret) << "keyring write failed:" << reply.errorMessage();
        return false;
    }
    if (!awaitPrompt(qdbus_cast<QDBusObjectPath>(reply.arguments().at(1)))) { return false; }
    return !isNullPath(qdbus_cast<QDBusObjectPath>(reply.arguments().at(0)));
}

bool SecretServiceStore::erase(const QString& id) {
    if (!available_) { return false; }

    const QDBusConnection bus = QDBusConnection::sessionBus();
    const QDBusMessage found =
        callSecretMethod(bus, QString::fromLatin1(kServicePath), QString::fromLatin1(kServiceIface),
                         QStringLiteral("SearchItems"), {QVariant::fromValue(attributesFor(id))});
    if (found.type() != QDBusMessage::ReplyMessage || found.arguments().isEmpty()) { return false; }

    auto paths = qdbus_cast<QList<QDBusObjectPath>>(found.arguments().at(0));
    if (found.arguments().size() > 1) {
        paths += qdbus_cast<QList<QDBusObjectPath>>(found.arguments().at(1));
    }
    // Nothing stored is already the desired end state.
    if (paths.isEmpty()) { return true; }

    bool ok = true;
    for (const auto& path : paths) {
        const QDBusMessage reply = callSecretMethod(
            bus, path.path(), QString::fromLatin1(kItemIface), QStringLiteral("Delete"));
        if (reply.type() != QDBusMessage::ReplyMessage) {
            ok = false;
            continue;
        }
        if (!reply.arguments().isEmpty()) {
            ok = awaitPrompt(qdbus_cast<QDBusObjectPath>(reply.arguments().at(0))) && ok;
        }
    }
    return ok;
}

std::vector<QString> SecretServiceStore::ids() const {
    std::vector<QString> out;
    if (!available_) { return out; }

    const QDBusConnection bus = QDBusConnection::sessionBus();

    // Every Dish item, without the per-satellite attribute.
    StringMap attrs;
    attrs.insert(QStringLiteral("xdg:schema"), QLatin1String(kSchema));
    attrs.insert(QStringLiteral("application"), QStringLiteral("dish"));

    const QDBusMessage found =
        callSecretMethod(bus, QString::fromLatin1(kServicePath), QString::fromLatin1(kServiceIface),
                         QStringLiteral("SearchItems"), {QVariant::fromValue(attrs)});
    if (found.type() != QDBusMessage::ReplyMessage || found.arguments().isEmpty()) { return out; }

    auto paths = qdbus_cast<QList<QDBusObjectPath>>(found.arguments().at(0));
    if (found.arguments().size() > 1) {
        paths += qdbus_cast<QList<QDBusObjectPath>>(found.arguments().at(1));
    }
    out.reserve(static_cast<std::size_t>(paths.size()));
    for (const auto& path : paths) {
        // The id is read back off the item's attributes rather than its label:
        // the label is a human string and a keyring UI lets the user edit it.
        const QDBusMessage reply = callSecretMethod(
            bus, path.path(), QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("Get"), {QString::fromLatin1(kItemIface), QStringLiteral("Attributes")});
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) { continue; }
        const auto variant = reply.arguments().at(0).value<QDBusVariant>().variant();
        const auto map = qdbus_cast<StringMap>(variant);
        const auto it = map.find(QStringLiteral("satellite"));
        if (it != map.end() && !it.value().isEmpty()) { out.push_back(it.value()); }
    }
    return out;
}

} // namespace dish::source
