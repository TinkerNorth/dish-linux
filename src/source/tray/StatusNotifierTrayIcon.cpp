// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/tray/StatusNotifierTrayIcon.h"

#include "Util/LocalizedCopy.h"
#include "source/tray/SniIcon.h"

#include <QCoreApplication>
#include <QDBusAbstractAdaptor>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QGuiApplication>
#include <QIcon>
#include <QLoggingCategory>
#include <QStringLiteral>

#include <mutex>
#include <utility>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishTray, "dish.tray")

constexpr auto kWatcherService = "org.kde.StatusNotifierWatcher";
constexpr auto kWatcherPath = "/StatusNotifierWatcher";
constexpr auto kItemInterface = "org.kde.StatusNotifierItem";
constexpr auto kItemPath = "/StatusNotifierItem";
constexpr auto kMenuInterface = "com.canonical.dbusmenu";
constexpr auto kMenuPath = "/MenuBar";
constexpr auto kNewIconSignal = "NewIcon";
constexpr auto kNewToolTipSignal = "NewToolTip";
constexpr auto kLayoutUpdatedSignal = "LayoutUpdated";

constexpr int kRegisterTimeoutMs = 2000;
constexpr int kRootItemId = 0;
constexpr int kStatusItemId = 1;
constexpr int kStatusSeparatorId = 2;
constexpr int kShowItemId = 3;
constexpr int kToggleMicItemId = 4;
constexpr int kStopStreamingItemId = 5;
constexpr int kScanAgainItemId = 6;
constexpr int kDiagnosticsItemId = 7;
constexpr int kSettingsItemId = 8;
constexpr int kQuitSeparatorId = 9;
constexpr int kQuitItemId = 10;
constexpr int kSoundStatusItemId = 11;
constexpr int kStopSoundItemId = 12;
constexpr uint kMenuVersion = 3;

// Once per process: Qt's type registry is process-wide by definition, so this is
// the kind of static the no-singletons rule allows.
void registerDbusTypes() {
    static std::once_flag once;
    std::call_once(once, [] {
        qDBusRegisterMetaType<SniIconPixmap>();
        qDBusRegisterMetaType<SniIconPixmapList>();
        qDBusRegisterMetaType<SniToolTip>();
        qDBusRegisterMetaType<DbusMenuLayoutItem>();
        qDBusRegisterMetaType<DbusMenuItemProperties>();
        qDBusRegisterMetaType<DbusMenuItemPropertiesList>();
    });
}

int nextConnectionIndex() {
    static int sIndex = 0;
    ++sIndex;
    return sIndex;
}

bool watcherOnBus() {
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return false; }
    QDBusConnectionInterface* iface = bus.interface();
    if (iface == nullptr) { return false; }
    return iface->isServiceRegistered(QLatin1String(kWatcherService)).value();
}

QVariantMap filterProperties(const QVariantMap& properties, const QStringList& names) {
    if (names.isEmpty()) { return properties; }
    QVariantMap filtered;
    for (const QString& name : names) {
        const auto found = properties.constFind(name);
        if (found != properties.constEnd()) { filtered.insert(name, found.value()); }
    }
    return filtered;
}

} // namespace

// The demarshalling operators return their const reference parameter; the
// header explains the shape and deletes the rvalue overload that could dangle.
QDBusArgument& operator<<(QDBusArgument& argument, const SniIconPixmap& pixmap) {
    argument.beginStructure();
    argument << pixmap.width << pixmap.height << pixmap.data;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, SniIconPixmap& pixmap) {
    argument.beginStructure();
    argument >> pixmap.width >> pixmap.height >> pixmap.data;
    argument.endStructure();
    return argument;
}

QDBusArgument& operator<<(QDBusArgument& argument, const SniToolTip& tip) {
    argument.beginStructure();
    argument << tip.iconName << tip.iconPixmap << tip.title << tip.description;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, SniToolTip& tip) {
    argument.beginStructure();
    argument >> tip.iconName >> tip.iconPixmap >> tip.title >> tip.description;
    argument.endStructure();
    return argument;
}

// The children of (ia{sv}av) are variants each wrapping a whole (ia{sv}av), not
// a nested array of structs; a host handed a(ia{sv}av) opens an empty menu.
QDBusArgument& operator<<(QDBusArgument& argument, const DbusMenuLayoutItem& item) {
    argument.beginStructure();
    argument << item.id << item.properties;
    argument.beginArray(QMetaType::fromType<QDBusVariant>());
    for (const DbusMenuLayoutItem& child : item.children) {
        argument << QDBusVariant(QVariant::fromValue(child));
    }
    argument.endArray();
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, DbusMenuLayoutItem& item) {
    argument.beginStructure();
    argument >> item.id >> item.properties;
    argument.beginArray();
    item.children.clear();
    while (!argument.atEnd()) {
        QDBusVariant child;
        argument >> child;
        item.children.append(qdbus_cast<DbusMenuLayoutItem>(child.variant()));
    }
    argument.endArray();
    argument.endStructure();
    return argument;
}

QDBusArgument& operator<<(QDBusArgument& argument, const DbusMenuItemProperties& entry) {
    argument.beginStructure();
    argument << entry.id << entry.properties;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, DbusMenuItemProperties& entry) {
    argument.beginStructure();
    argument >> entry.id >> entry.properties;
    argument.endStructure();
    return argument;
}

class StatusNotifierItemAdaptor final : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierItem")
    Q_PROPERTY(QString Category READ category)
    Q_PROPERTY(QString Id READ id)
    Q_PROPERTY(QString Title READ title)
    Q_PROPERTY(QString Status READ status)
    Q_PROPERTY(int WindowId READ windowId)
    Q_PROPERTY(QString IconName READ iconName)
    Q_PROPERTY(dish::source::SniIconPixmapList IconPixmap READ iconPixmap)
    Q_PROPERTY(QString OverlayIconName READ overlayIconName)
    Q_PROPERTY(dish::source::SniIconPixmapList OverlayIconPixmap READ overlayIconPixmap)
    Q_PROPERTY(QString AttentionIconName READ attentionIconName)
    Q_PROPERTY(dish::source::SniIconPixmapList AttentionIconPixmap READ attentionIconPixmap)
    Q_PROPERTY(QString AttentionMovieName READ attentionMovieName)
    Q_PROPERTY(dish::source::SniToolTip ToolTip READ toolTip)
    Q_PROPERTY(QString IconThemePath READ iconThemePath)
    Q_PROPERTY(bool ItemIsMenu READ itemIsMenu)
    Q_PROPERTY(QDBusObjectPath Menu READ menu)
  public:
    StatusNotifierItemAdaptor(QObject* host, StatusNotifierTrayIcon* owner)
        : QDBusAbstractAdaptor(host), owner_(owner) {}

    QString category() const { return QStringLiteral("ApplicationStatus"); }
    QString id() const { return QLatin1String(kSniIconName); }
    QString title() const { return QStringLiteral("Dish"); }
    // Pinned Active: a Passive item may be hidden by the host, and a hidden
    // item is a running Dish the user can neither reach nor quit.
    QString status() const { return QStringLiteral("Active"); }
    int windowId() const { return 0; }
    QString iconName() const { return owner_->iconName(); }
    SniIconPixmapList iconPixmap() const { return owner_->iconPixmap(); }
    QString overlayIconName() const { return {}; }
    SniIconPixmapList overlayIconPixmap() const { return {}; }
    QString attentionIconName() const { return {}; }
    SniIconPixmapList attentionIconPixmap() const { return {}; }
    QString attentionMovieName() const { return {}; }
    SniToolTip toolTip() const { return owner_->toolTip(); }
    QString iconThemePath() const { return {}; }
    // False so a left click still activates on hosts that honour it; GNOME
    // ignores the property and routes every click to the menu regardless.
    bool itemIsMenu() const { return false; }
    QDBusObjectPath menu() const { return QDBusObjectPath(owner_->menuObjectPath()); }

  public slots:
    void Activate(int, int) { owner_->requestShowWindow(); }
    void SecondaryActivate(int, int) { owner_->requestShowWindow(); }
    void ContextMenu(int, int) {}
    void Scroll(int, const QString&) {}
    void ProvideXdgActivationToken(const QString& token) {
        owner_->provideXdgActivationToken(token);
    }

  signals:
    void NewTitle();
    void NewIcon();
    void NewAttentionIcon();
    void NewOverlayIcon();
    void NewToolTip();
    void NewStatus(const QString&);

  private:
    StatusNotifierTrayIcon* owner_;
};

class DbusMenuAdaptor final : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "com.canonical.dbusmenu")
    Q_PROPERTY(uint Version READ version)
    Q_PROPERTY(QString TextDirection READ textDirection)
    Q_PROPERTY(QString Status READ status)
    Q_PROPERTY(QStringList IconThemePath READ iconThemePath)
  public:
    DbusMenuAdaptor(QObject* host, StatusNotifierTrayIcon* owner)
        : QDBusAbstractAdaptor(host), owner_(owner) {}

    uint version() const { return kMenuVersion; }
    QString textDirection() const {
        return QGuiApplication::isRightToLeft() ? QStringLiteral("rtl") : QStringLiteral("ltr");
    }
    QString status() const { return QStringLiteral("normal"); }
    QStringList iconThemePath() const { return {}; }

  public slots:
    uint GetLayout(int parentId, int recursionDepth, const QStringList& propertyNames,
                   dish::source::DbusMenuLayoutItem& layout) {
        layout = owner_->menuLayout(parentId, recursionDepth, propertyNames);
        return owner_->menuRevision();
    }
    dish::source::DbusMenuItemPropertiesList GetGroupProperties(const QList<int>& ids,
                                                                const QStringList& propertyNames) {
        return owner_->menuGroupProperties(ids, propertyNames);
    }
    QDBusVariant GetProperty(int id, const QString& name) {
        return QDBusVariant(owner_->menuItemProperties(id).value(name));
    }
    // Called synchronously from the shell's own thread, so it queues and
    // returns rather than doing the work here.
    void Event(int id, const QString& eventId, const QDBusVariant&, uint) {
        owner_->handleMenuEvent(id, eventId);
    }
    bool AboutToShow(int) { return false; }

  signals:
    void ItemActivationRequested(int, uint);
    void LayoutUpdated(uint, int);

  private:
    StatusNotifierTrayIcon* owner_;
};

StatusNotifierTrayIcon::StatusNotifierTrayIcon(QObject* parent)
    : TrayIcon(parent), iconPixmap_(sniTrayPixmaps(reducer::TrayActivity::Idle)) {
    registerDbusTypes();
}

StatusNotifierTrayIcon::~StatusNotifierTrayIcon() { teardown(); }

bool StatusNotifierTrayIcon::isAvailable() const { return available_; }

bool StatusNotifierTrayIcon::isWatcherPresent() const { return watcherPresent_; }

QString StatusNotifierTrayIcon::iconName() const {
    return sniIconNameForActivity(themeHasSymbolicIcon_, themeHasBrandIcon_,
                                  presentation_.activity);
}

SniIconPixmapList StatusNotifierTrayIcon::iconPixmap() const { return iconPixmap_; }

QString StatusNotifierTrayIcon::menuObjectPath() const { return QLatin1String(kMenuPath); }

uint StatusNotifierTrayIcon::menuRevision() const { return menuRevision_; }

SniToolTip StatusNotifierTrayIcon::toolTip() const {
    SniToolTip tip;
    tip.iconName = iconName();
    tip.iconPixmap = iconPixmap_;
    tip.title = QStringLiteral("Dish");
    switch (presentation_.activity) {
    case reducer::TrayActivity::Idle:
        if (!presentation_.soundAlonePcName.empty()) {
            tip.description = util::localizedCopy(
                util::CopyKey::TraySoundOn, QString::fromStdString(presentation_.soundAlonePcName));
        } else if (presentation_.troublePcs > 0) {
            tip.description = util::localizedCopy(util::CopyKey::TrayPcsNeedAttention, {}, {},
                                                  presentation_.troublePcs);
        } else if (presentation_.onlinePcs > 0) {
            tip.description =
                util::localizedCopy(util::CopyKey::TrayPcsOnline, {}, {}, presentation_.onlinePcs);
        } else {
            tip.description = util::localizedCopy(util::CopyKey::TrayIdle);
        }
        return tip;
    case reducer::TrayActivity::Streaming:
        tip.description = util::localizedCopy(util::CopyKey::TrayStreamingTooltip, {}, {},
                                              presentation_.streamingSlots);
        return tip;
    }
    return tip;
}

QString StatusNotifierTrayIcon::menuStatusLabel() const {
    if (presentation_.activity == reducer::TrayActivity::Streaming) {
        return util::localizedCopy(util::CopyKey::TrayStreamingStatus, {}, {},
                                   presentation_.streamingSlots);
    }
    if (presentation_.onlinePcs > 0) {
        return util::localizedCopy(util::CopyKey::TrayPcsOnline, {}, {}, presentation_.onlinePcs);
    }
    return util::localizedCopy(util::CopyKey::TrayIdle);
}

QList<int> StatusNotifierTrayIcon::menuChildIds() const {
    QList<int> ids;
    ids.reserve(12);
    ids << kStatusItemId;
    if (!presentation_.soundAlonePcName.empty()) { ids << kSoundStatusItemId; }
    ids << kStatusSeparatorId << kShowItemId;
    if (!presentation_.soundAlonePcName.empty()) { ids << kStopSoundItemId; }
    if (presentation_.micState != reducer::MicIndicatorState::Hidden) { ids << kToggleMicItemId; }
    if (presentation_.activity == reducer::TrayActivity::Streaming) { ids << kStopStreamingItemId; }
    ids << kScanAgainItemId << kDiagnosticsItemId << kSettingsItemId << kQuitSeparatorId
        << kQuitItemId;
    return ids;
}

QVariantMap StatusNotifierTrayIcon::menuItemProperties(int id) const {
    QVariantMap properties;
    switch (id) {
    case kRootItemId:
        properties.insert(QStringLiteral("children-display"), QStringLiteral("submenu"));
        return properties;
    case kStatusItemId:
        properties.insert(QStringLiteral("label"), menuStatusLabel());
        properties.insert(QStringLiteral("enabled"), false);
        properties.insert(QStringLiteral("visible"), true);
        return properties;
    case kSoundStatusItemId: {
        const bool active = !presentation_.soundAlonePcName.empty();
        properties.insert(
            QStringLiteral("label"),
            active ? util::localizedCopy(util::CopyKey::TraySoundOn,
                                         QString::fromStdString(presentation_.soundAlonePcName))
                   : QString());
        properties.insert(QStringLiteral("enabled"), false);
        properties.insert(QStringLiteral("visible"), active);
        return properties;
    }
    case kStopSoundItemId:
        properties.insert(QStringLiteral("label"),
                          util::localizedCopy(util::CopyKey::TrayStopSound));
        properties.insert(QStringLiteral("enabled"), !presentation_.soundAlonePcName.empty());
        properties.insert(QStringLiteral("visible"), !presentation_.soundAlonePcName.empty());
        return properties;
    case kStatusSeparatorId:
    case kQuitSeparatorId:
        properties.insert(QStringLiteral("type"), QStringLiteral("separator"));
        properties.insert(QStringLiteral("visible"), true);
        return properties;
    case kShowItemId:
        properties.insert(QStringLiteral("label"), util::localizedCopy(util::CopyKey::ShowDish));
        properties.insert(QStringLiteral("enabled"), true);
        properties.insert(QStringLiteral("visible"), true);
        return properties;
    case kToggleMicItemId: {
        const bool muted = presentation_.micState == reducer::MicIndicatorState::Muted;
        const bool armed = presentation_.micState != reducer::MicIndicatorState::Hidden;
        properties.insert(QStringLiteral("label"),
                          muted ? util::localizedCopy(util::CopyKey::TrayUnmuteMic)
                                : util::localizedCopy(util::CopyKey::TrayMuteMic));
        properties.insert(QStringLiteral("enabled"), armed);
        properties.insert(QStringLiteral("visible"), armed);
        return properties;
    }
    case kStopStreamingItemId:
        properties.insert(QStringLiteral("label"),
                          util::localizedCopy(util::CopyKey::TrayStopStreaming));
        properties.insert(QStringLiteral("enabled"), true);
        properties.insert(QStringLiteral("visible"),
                          presentation_.activity == reducer::TrayActivity::Streaming);
        return properties;
    case kScanAgainItemId:
        properties.insert(QStringLiteral("label"),
                          presentation_.scanning
                              ? util::localizedCopy(util::CopyKey::TrayScanning)
                              : util::localizedCopy(util::CopyKey::TrayScanAgain));
        properties.insert(QStringLiteral("enabled"), !presentation_.scanning);
        properties.insert(QStringLiteral("visible"), true);
        return properties;
    case kDiagnosticsItemId:
        properties.insert(QStringLiteral("label"),
                          util::localizedCopy(util::CopyKey::TrayDiagnostics));
        properties.insert(QStringLiteral("enabled"), true);
        properties.insert(QStringLiteral("visible"), true);
        return properties;
    case kSettingsItemId:
        properties.insert(QStringLiteral("label"),
                          util::localizedCopy(util::CopyKey::TraySettings));
        properties.insert(QStringLiteral("enabled"), true);
        properties.insert(QStringLiteral("visible"), true);
        return properties;
    case kQuitItemId:
        properties.insert(QStringLiteral("label"), util::localizedCopy(util::CopyKey::TrayQuit));
        properties.insert(QStringLiteral("enabled"), true);
        properties.insert(QStringLiteral("visible"), true);
        return properties;
    default:
        return properties;
    }
}

DbusMenuLayoutItem StatusNotifierTrayIcon::menuLayout(int parentId, int recursionDepth,
                                                      const QStringList& propertyNames) const {
    DbusMenuLayoutItem item;
    item.id = parentId;
    item.properties = filterProperties(menuItemProperties(parentId), propertyNames);
    if (parentId != kRootItemId || recursionDepth == 0) { return item; }
    for (const int childId : menuChildIds()) {
        DbusMenuLayoutItem child;
        child.id = childId;
        child.properties = filterProperties(menuItemProperties(childId), propertyNames);
        item.children.append(child);
    }
    return item;
}

DbusMenuItemPropertiesList
StatusNotifierTrayIcon::menuGroupProperties(const QList<int>& ids,
                                            const QStringList& propertyNames) const {
    QList<int> wanted = ids;
    if (wanted.isEmpty()) {
        wanted.append(kRootItemId);
        wanted.append(menuChildIds());
    }
    DbusMenuItemPropertiesList entries;
    entries.reserve(wanted.size());
    for (const int id : wanted) {
        DbusMenuItemProperties entry;
        entry.id = id;
        entry.properties = filterProperties(menuItemProperties(id), propertyNames);
        entries.append(entry);
    }
    return entries;
}

void StatusNotifierTrayIcon::provideXdgActivationToken(const QString& token) {
    pendingActivationToken_ = token;
}

QString StatusNotifierTrayIcon::takeActivationToken() {
    return std::exchange(pendingActivationToken_, QString{});
}

void StatusNotifierTrayIcon::handleMenuEvent(int id, const QString& eventId) {
    if (eventId != QLatin1String("clicked")) { return; }
    switch (id) {
    case kShowItemId:
        requestShowWindow();
        return;
    case kToggleMicItemId:
        requestToggleMic();
        return;
    case kStopStreamingItemId:
        requestStopStreaming();
        return;
    case kStopSoundItemId:
        requestStopScreenSound();
        return;
    case kScanAgainItemId:
        requestScanAgain();
        return;
    case kDiagnosticsItemId:
        requestOpenDiagnostics();
        return;
    case kSettingsItemId:
        requestOpenSettings();
        return;
    case kQuitItemId:
        requestQuit();
        return;
    default:
        return;
    }
}

void StatusNotifierTrayIcon::requestShowWindow() {
    const QString token = takeActivationToken();
    QMetaObject::invokeMethod(
        this, [this, token] { emit showWindowRequested(token); }, Qt::QueuedConnection);
}

void StatusNotifierTrayIcon::requestOpenDiagnostics() {
    const QString token = takeActivationToken();
    QMetaObject::invokeMethod(
        this, [this, token] { emit openDiagnosticsRequested(token); }, Qt::QueuedConnection);
}

void StatusNotifierTrayIcon::requestOpenSettings() {
    const QString token = takeActivationToken();
    QMetaObject::invokeMethod(
        this, [this, token] { emit openSettingsRequested(token); }, Qt::QueuedConnection);
}

void StatusNotifierTrayIcon::requestToggleMic() {
    pendingActivationToken_.clear();
    QMetaObject::invokeMethod(this, [this] { emit toggleMicRequested(); }, Qt::QueuedConnection);
}

void StatusNotifierTrayIcon::requestStopStreaming() {
    pendingActivationToken_.clear();
    QMetaObject::invokeMethod(
        this, [this] { emit stopStreamingRequested(); }, Qt::QueuedConnection);
}

void StatusNotifierTrayIcon::requestStopScreenSound() {
    pendingActivationToken_.clear();
    QMetaObject::invokeMethod(
        this, [this] { emit stopScreenSoundRequested(); }, Qt::QueuedConnection);
}

void StatusNotifierTrayIcon::requestScanAgain() {
    pendingActivationToken_.clear();
    QMetaObject::invokeMethod(this, [this] { emit scanAgainRequested(); }, Qt::QueuedConnection);
}

void StatusNotifierTrayIcon::requestQuit() {
    const QString token = takeActivationToken();
    QMetaObject::invokeMethod(
        this, [this, token] { emit quitRequested(token); }, Qt::QueuedConnection);
}

void StatusNotifierTrayIcon::show() {
    if (shown_) { return; }
    if (!QDBusConnection::sessionBus().isConnected()) {
        qCDebug(lcDishTray) << "no session bus; tray item disabled";
        emit registrationCompleted(false);
        return;
    }
    shown_ = true;
    if (watcher_ == nullptr) {
        watcher_ =
            new QDBusServiceWatcher(QLatin1String(kWatcherService), QDBusConnection::sessionBus(),
                                    QDBusServiceWatcher::WatchForOwnerChange, this);
        connect(watcher_, &QDBusServiceWatcher::serviceOwnerChanged, this,
                [this](const QString&, const QString&, const QString& newOwner) {
                    handleWatcherOwner(newOwner);
                });
    }
    watcherPresent_ = watcherOnBus();
    ensureExported();
    registerItem();
    refreshAvailability();
}

void StatusNotifierTrayIcon::hide() {
    if (!shown_) { return; }
    shown_ = false;
    registered_ = false;
    teardown();
    refreshAvailability();
}

void StatusNotifierTrayIcon::ensureExported() {
    if (exported_) { return; }
    const QString key = QStringLiteral("org.kde.StatusNotifierItem-%1-%2")
                            .arg(QCoreApplication::applicationPid())
                            .arg(nextConnectionIndex());
    connection_ = QDBusConnection::connectToBus(QDBusConnection::SessionBus, key);
    if (!connection_.isConnected()) {
        qCWarning(lcDishTray) << "tray bus connection failed:" << connection_.lastError().message();
        connection_ = QDBusConnection(QString());
        QDBusConnection::disconnectFromBus(key);
        return;
    }
    if (itemHost_ == nullptr) {
        itemHost_ = new QObject(this);
        menuHost_ = new QObject(this);
        new StatusNotifierItemAdaptor(itemHost_, this);
        new DbusMenuAdaptor(menuHost_, this);
    }
    updateIcon();
    connection_.registerObject(QLatin1String(kItemPath), itemHost_,
                               QDBusConnection::ExportAdaptors);
    connection_.registerObject(QLatin1String(kMenuPath), menuHost_,
                               QDBusConnection::ExportAdaptors);
    // Best effort only: the name helps hosts that still scan for it, and the
    // Flatpak portal proxy denies it without harming the unique-name path.
    connection_.registerService(key);
    exported_ = true;
}

void StatusNotifierTrayIcon::teardown() {
    if (!exported_) { return; }
    exported_ = false;
    connection_.unregisterObject(QLatin1String(kMenuPath));
    connection_.unregisterObject(QLatin1String(kItemPath));
    const QString key = connection_.name();
    // Drop this handle before disconnecting, or QtDBus warns that the
    // connection is still referenced and leaves it open.
    connection_ = QDBusConnection(QString());
    QDBusConnection::disconnectFromBus(key);
}

// Async with a short cap: this runs on the startup path and the default 25s
// blocking timeout would stall it behind an unresponsive shell.
void StatusNotifierTrayIcon::registerItem() {
    if (!exported_ || !connection_.isConnected()) {
        emit registrationCompleted(false);
        return;
    }
    QDBusMessage message = QDBusMessage::createMethodCall(
        QLatin1String(kWatcherService), QLatin1String(kWatcherPath), QLatin1String(kWatcherService),
        QStringLiteral("RegisterStatusNotifierItem"));
    message << connection_.baseService();
    auto* pending =
        new QDBusPendingCallWatcher(connection_.asyncCall(message, kRegisterTimeoutMs), this);
    connect(pending, &QDBusPendingCallWatcher::finished, this,
            [this](QDBusPendingCallWatcher* call) {
                const QDBusPendingReply<> reply = *call;
                registered_ = !reply.isError();
                if (!registered_) {
                    qCWarning(lcDishTray)
                        << "RegisterStatusNotifierItem failed:" << reply.error().message();
                }
                refreshAvailability();
                emit registrationCompleted(available_);
                call->deleteLater();
            });
}

void StatusNotifierTrayIcon::handleWatcherOwner(const QString& newOwner) {
    watcherPresent_ = !newOwner.isEmpty();
    registered_ = false;
    refreshAvailability();
    if (!watcherPresent_ || !shown_) { return; }
    // A restarted shell has forgotten every item, so the export is rebuilt and
    // re-announced rather than assumed to have survived.
    teardown();
    ensureExported();
    registerItem();
}

void StatusNotifierTrayIcon::refreshAvailability() {
    const bool nowAvailable = watcherPresent_ && registered_;
    if (nowAvailable == available_) { return; }
    available_ = nowAvailable;
    emit availabilityChanged(available_);
}

// Theme lookup misses entirely under Flatpak, Snap and AppImage, so IconPixmap
// always ships alongside IconName instead of only when the theme fails.
void StatusNotifierTrayIcon::updateIcon() {
    const QString prevName = iconName();
    themeHasSymbolicIcon_ = QIcon::hasThemeIcon(QLatin1String(kSniSymbolicIconName));
    themeHasBrandIcon_ = QIcon::hasThemeIcon(QLatin1String(kSniIconName));
    SniIconPixmapList pixmaps = sniTrayPixmaps(presentation_.activity);
    const bool changed = (pixmaps != iconPixmap_) || (iconName() != prevName);
    if (!changed) { return; }
    iconPixmap_ = std::move(pixmaps);
    if (exported_) { emitItemSignal(kNewIconSignal); }
}

void StatusNotifierTrayIcon::setPresentation(const reducer::TrayPresentation& presentation) {
    if (presentation_ == presentation) { return; }
    const auto previous = presentation_;
    const QString previousStatus = menuStatusLabel();
    const bool activityChanged = previous.activity != presentation.activity;
    const bool soundChanged = previous.soundAlonePcName != presentation.soundAlonePcName;
    const bool tooltipChanged = activityChanged || soundChanged ||
                                previous.streamingSlots != presentation.streamingSlots ||
                                previous.onlinePcs != presentation.onlinePcs ||
                                previous.troublePcs != presentation.troublePcs;

    presentation_ = presentation;
    const bool menuChanged =
        activityChanged || soundChanged || previous.scanning != presentation.scanning ||
        previous.micState != presentation.micState || previousStatus != menuStatusLabel();

    // Emit NewIcon strictly on Idle <-> Streaming transitions.
    if (activityChanged) {
        iconPixmap_ = sniTrayPixmaps(presentation_.activity);
        if (exported_) { emitItemSignal(kNewIconSignal); }
    }
    if (tooltipChanged && exported_) { emitItemSignal(kNewToolTipSignal); }
    if (menuChanged) {
        ++menuRevision_;
        if (exported_) { emitMenuLayoutUpdated(); }
    }
}

void StatusNotifierTrayIcon::emitItemSignal(const char* name) {
    if (!connection_.isConnected()) { return; }
    const QDBusMessage signal = QDBusMessage::createSignal(
        QLatin1String(kItemPath), QLatin1String(kItemInterface), QLatin1String(name));
    connection_.send(signal);
}

void StatusNotifierTrayIcon::emitMenuLayoutUpdated() {
    if (!connection_.isConnected()) { return; }
    QDBusMessage signal =
        QDBusMessage::createSignal(QLatin1String(kMenuPath), QLatin1String(kMenuInterface),
                                   QLatin1String(kLayoutUpdatedSignal));
    signal << menuRevision_ << kRootItemId;
    connection_.send(signal);
}

std::unique_ptr<TrayIcon> makeSystemTrayIcon() {
    return std::make_unique<StatusNotifierTrayIcon>();
}

} // namespace dish::source

#include "StatusNotifierTrayIcon.moc"
