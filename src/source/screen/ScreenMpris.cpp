// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenMpris.h"

#include <QCoreApplication>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QStringList>

#include <utility>

namespace dish::source::screen {

namespace detail {

constexpr auto kMprisServiceName = "org.mpris.MediaPlayer2.dish";
constexpr auto kMprisObjectPath = "/org/mpris/MediaPlayer2";
constexpr auto kMprisPlayerInterface = "org.mpris.MediaPlayer2.Player";
constexpr auto kDbusPropertiesInterface = "org.freedesktop.DBus.Properties";

class MprisRootAdaptor final : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2")

    Q_PROPERTY(bool CanQuit READ canQuit CONSTANT)
    Q_PROPERTY(bool CanRaise READ canRaise CONSTANT)
    Q_PROPERTY(bool HasTrackList READ hasTrackList CONSTANT)
    Q_PROPERTY(QString Identity READ identity CONSTANT)
    Q_PROPERTY(QString DesktopEntry READ desktopEntry CONSTANT)
    Q_PROPERTY(QStringList SupportedUriSchemes READ supportedUriSchemes CONSTANT)
    Q_PROPERTY(QStringList SupportedMimeTypes READ supportedMimeTypes CONSTANT)

  public:
    explicit MprisRootAdaptor(ScreenMpris* parent) : QDBusAbstractAdaptor(parent), owner_(parent) {}

    bool canQuit() const { return false; }
    bool canRaise() const { return true; }
    bool hasTrackList() const { return false; }
    QString identity() const { return QCoreApplication::translate("ScreenMpris", "Dish"); }
    QString desktopEntry() const { return QStringLiteral("com.tinkernorth.Dish"); }
    QStringList supportedUriSchemes() const { return {}; }
    QStringList supportedMimeTypes() const { return {}; }

  public Q_SLOTS:
    void Raise() { owner_->handleRaise(); }
    void Quit() {}

  private:
    ScreenMpris* owner_;
};

class MprisPlayerAdaptor final : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")

    Q_PROPERTY(QString PlaybackStatus READ playbackStatus NOTIFY playbackStatusChanged)
    Q_PROPERTY(double Rate READ rate CONSTANT)
    Q_PROPERTY(double MinimumRate READ minimumRate CONSTANT)
    Q_PROPERTY(double MaximumRate READ maximumRate CONSTANT)
    Q_PROPERTY(QVariantMap Metadata READ metadata NOTIFY metadataChanged)
    Q_PROPERTY(double Volume READ volume CONSTANT)
    Q_PROPERTY(qlonglong Position READ position CONSTANT)
    Q_PROPERTY(bool CanGoNext READ canGoNext CONSTANT)
    Q_PROPERTY(bool CanGoPrevious READ canGoPrevious CONSTANT)
    Q_PROPERTY(bool CanPlay READ canPlay CONSTANT)
    Q_PROPERTY(bool CanPause READ canPause CONSTANT)
    Q_PROPERTY(bool CanSeek READ canSeek CONSTANT)
    Q_PROPERTY(bool CanControl READ canControl CONSTANT)

  public:
    explicit MprisPlayerAdaptor(ScreenMpris* parent)
        : QDBusAbstractAdaptor(parent), owner_(parent) {}

    QString playbackStatus() const { return ScreenMpris::playbackStatusString(owner_->state()); }
    double rate() const { return 1.0; }
    double minimumRate() const { return 1.0; }
    double maximumRate() const { return 1.0; }
    QVariantMap metadata() const { return ScreenMpris::buildMetadata(); }
    double volume() const { return 1.0; }
    qlonglong position() const { return 0; }
    bool canGoNext() const { return false; }
    bool canGoPrevious() const { return false; }
    bool canPlay() const { return true; }
    bool canPause() const { return true; }
    bool canSeek() const { return false; }
    bool canControl() const { return true; }

  public Q_SLOTS:
    void Next() {}
    void Previous() {}
    void Pause() { owner_->handlePause(); }
    void PlayPause() { owner_->handlePlayPause(); }
    void Stop() { owner_->handleStop(); }
    void Play() { owner_->handlePlay(); }
    void Seek(qlonglong) {}
    void SetPosition(const QDBusObjectPath&, qlonglong) {}
    void OpenUri(const QString&) {}

  Q_SIGNALS:
    void playbackStatusChanged();
    void metadataChanged();

  private:
    ScreenMpris* owner_;
};

} // namespace detail

ScreenMpris::ScreenMpris(Callbacks callbacks, QObject* parent)
    : QObject(parent), callbacks_(std::move(callbacks)) {
    new detail::MprisRootAdaptor(this);
    playerAdaptor_ = new detail::MprisPlayerAdaptor(this);
}

ScreenMpris::~ScreenMpris() { unregisterFromBus(); }

QVariantMap ScreenMpris::buildMetadata() {
    QVariantMap meta;
    meta.insert(
        QStringLiteral("mpris:trackid"),
        QVariant::fromValue(QDBusObjectPath(QStringLiteral("/com/tinkernorth/Dish/sound"))));
    meta.insert(QStringLiteral("xesam:title"),
                QCoreApplication::translate("ScreenMpris", "PC sound"));
    meta.insert(QStringLiteral("xesam:artist"),
                QStringList{QCoreApplication::translate("ScreenMpris", "Dish")});
    return meta;
}

QString ScreenMpris::playbackStatusString(MprisSoundState state) {
    switch (state) {
    case MprisSoundState::Playing:
        return QStringLiteral("Playing");
    case MprisSoundState::Paused:
        return QStringLiteral("Paused");
    case MprisSoundState::Unregistered:
        return QStringLiteral("Stopped");
    }
    return QStringLiteral("Stopped");
}

void ScreenMpris::setState(MprisSoundState state) {
    if (state_ == state) { return; }
    state_ = state;
    if (state_ == MprisSoundState::Unregistered) {
        unregisterFromBus();
        return;
    }
    if (!registered_) {
        registerOnBus();
    } else {
        emitPlayerPropertiesChanged();
    }
}

void ScreenMpris::handlePlay() {
    if (callbacks_.onPlayRequested) { callbacks_.onPlayRequested(); }
}

void ScreenMpris::handlePause() {
    if (callbacks_.onPauseRequested) { callbacks_.onPauseRequested(); }
}

void ScreenMpris::handlePlayPause() {
    if (state_ == MprisSoundState::Playing) {
        handlePause();
    } else {
        handlePlay();
    }
}

void ScreenMpris::handleStop() { handlePause(); }

void ScreenMpris::handleRaise() {
    if (callbacks_.onRaiseRequested) { callbacks_.onRaiseRequested(); }
}

void ScreenMpris::registerOnBus() {
    if (registered_) { return; }
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }
    if (!bus.registerObject(QLatin1String(detail::kMprisObjectPath), this)) { return; }
    if (!bus.registerService(QLatin1String(detail::kMprisServiceName))) {
        bus.unregisterObject(QLatin1String(detail::kMprisObjectPath));
        return;
    }
    registered_ = true;
    emitPlayerPropertiesChanged();
}

void ScreenMpris::unregisterFromBus() {
    if (!registered_) { return; }
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        bus.unregisterObject(QLatin1String(detail::kMprisObjectPath));
        bus.unregisterService(QLatin1String(detail::kMprisServiceName));
    }
    registered_ = false;
}

void ScreenMpris::emitPlayerPropertiesChanged() {
    if (playerAdaptor_ != nullptr) {
        emit playerAdaptor_->playbackStatusChanged();
        emit playerAdaptor_->metadataChanged();
    }
    if (!registered_) { return; }
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }
    QVariantMap changed;
    changed.insert(QStringLiteral("PlaybackStatus"), playbackStatusString(state_));
    changed.insert(QStringLiteral("Metadata"), buildMetadata());
    QDBusMessage signal = QDBusMessage::createSignal(
        QLatin1String(detail::kMprisObjectPath), QLatin1String(detail::kDbusPropertiesInterface),
        QStringLiteral("PropertiesChanged"));
    signal << QLatin1String(detail::kMprisPlayerInterface) << changed << QStringList{};
    bus.send(signal);
}

} // namespace dish::source::screen

#include "ScreenMpris.moc"
