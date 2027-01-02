// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/InstallIdentity.h"

#include "repository/AppSettings.h"
#include "repository/MoonlightHostRepository.h"
#include "repository/MoonlightIdentityRepository.h"
#include "repository/SettingsKeys.h"

#include <QLoggingCategory>
#include <QStringList>
#include <QUuid>

#include <utility>
#include <vector>

namespace dish::repository {

namespace {

Q_LOGGING_CATEGORY(lcIdentity, "dish.identity", QtInfoMsg)

// Blocks reading pre-existing keyring items AND refuses writes when a cloned
// install could not complete its identity reset, preventing new pairings that
// would be wiped and orphaned when the next launch retries Renew.
class MixedStandingSecretStore final : public SecretStorePort {
  public:
    explicit MixedStandingSecretStore(std::shared_ptr<SecretStorePort> backing)
        : backing_(std::move(backing)) {}

    bool available() const override { return backing_ != nullptr && backing_->available(); }

    std::optional<QString> read(const QString&) const override { return std::nullopt; }

    bool write(const QString&, const QString&) override { return false; }

    bool erase(const QString& id) override { return available() ? backing_->erase(id) : false; }

    std::vector<QString> ids() const override { return {}; }

    std::optional<std::vector<QString>> tryIds() const override { return std::vector<QString>{}; }

  private:
    std::shared_ptr<SecretStorePort> backing_;
};

bool hasSettingsSatelliteKeys(const QSettings& settings) {
    const QString prefix = QLatin1String(keys::kSharedKeyPrefix);
    const QString legacyPrefix = QLatin1String(keys::kLegacySharedKeyPrefix);
    for (const QString& key : settings.allKeys()) {
        if (key.startsWith(prefix) || key.startsWith(legacyPrefix)) { return true; }
    }
    return false;
}

bool hasSettingsMoonlightIdentity(const QSettings& settings) {
    return settings.contains(QLatin1String(keys::kMoonlightCertKey)) ||
           settings.contains(QLatin1String(keys::kMoonlightKeyKey)) ||
           settings.contains(QLatin1String(keys::kMoonlightUniqueIdKey));
}

void removeSettingsSatelliteSecrets(QSettings& settings) {
    const QString prefix = QLatin1String(keys::kSharedKeyPrefix);
    const QString legacyPrefix = QLatin1String(keys::kLegacySharedKeyPrefix);
    QStringList toRemove;
    for (const QString& key : settings.allKeys()) {
        if (key.startsWith(prefix) || key.startsWith(legacyPrefix)) { toRemove.append(key); }
    }
    for (const QString& key : toRemove) { settings.remove(key); }
    settings.remove(QLatin1String(keys::kScreenGrantsKey));
}

} // namespace

InstallIdentity::InstallIdentity(std::shared_ptr<QSettings> settings,
                                 std::shared_ptr<SecretStorePort> secrets,
                                 std::shared_ptr<IMachineAnchorPort> machineAnchor)
    : settings_(settings ? std::move(settings) : repository::makeSettings()),
      secrets_(std::move(secrets)), machineAnchor_(std::move(machineAnchor)) {}

QString InstallIdentity::generateDeviceId(const QString& avoidExisting) {
    for (int attempt = 0; attempt < 4; ++attempt) {
        const QString fresh =
            QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-')).toLower();
        if (fresh != avoidExisting) { return fresh; }
    }
    return QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-')).toLower();
}

std::shared_ptr<SecretStorePort>
InstallIdentity::effectiveSecretStore(InstallStanding standing,
                                      std::shared_ptr<SecretStorePort> backing) {
    if (standing == InstallStanding::Mixed && backing != nullptr) {
        return std::make_shared<MixedStandingSecretStore>(std::move(backing));
    }
    return backing;
}

InstallSettleResult InstallIdentity::settle() {
    if (settled_) { return result_; }
    settled_ = true;

    const bool settingsReadable = settings_->status() == QSettings::NoError;
    bool secretStoreHealthy = true;
    std::optional<std::vector<QString>> keyringIds;
    const bool keyringActive = secrets_ != nullptr && secrets_->available();
    if (keyringActive) {
        keyringIds = secrets_->tryIds();
        if (!keyringIds.has_value()) { secretStoreHealthy = false; }
    }

    const std::optional<std::string> rawMachineId =
        machineAnchor_ != nullptr ? machineAnchor_->readMachineId() : std::nullopt;

    QString storedDeviceId;
    QString storedAnchor;
    bool hasSatKeys = keyringIds.has_value() && !keyringIds->empty();
    bool hasMoonlight = false;
    if (settingsReadable) {
        storedDeviceId = settings_->value(QLatin1String(keys::kDeviceIdKey)).toString().trimmed();
        storedAnchor =
            settings_->value(QLatin1String(keys::kInstallAnchorKey)).toString().trimmed();
        if (!hasSatKeys) {
            hasSatKeys = hasSettingsSatelliteKeys(*settings_) ||
                         settings_->contains(QLatin1String(keys::kScreenGrantsKey));
        }
        hasMoonlight = hasSettingsMoonlightIdentity(*settings_);
        if (!hasMoonlight) {
            const MoonlightHostRepository hostRepo(settings_);
            hasMoonlight = hostRepo.hasPairedHosts();
        }
    }

    reducer::InstallIdentitySnapshot snapshot;
    snapshot.settingsReadable = settingsReadable;
    snapshot.secretStoreHealthy = secretStoreHealthy;
    snapshot.machineId = rawMachineId;
    snapshot.storedDeviceId = storedDeviceId.toStdString();
    snapshot.storedAnchor = storedAnchor.toStdString();
    snapshot.hasSatelliteKeys = hasSatKeys;
    snapshot.hasMoonlightIdentity = hasMoonlight;

    const reducer::InstallIdentityVerdict verdict =
        reducer::resolveInstallIdentityVerdict(snapshot);

    if (verdict == reducer::InstallIdentityVerdict::PreserveUnavailable) {
        qCWarning(lcIdentity)
            << "install identity anchor unavailable; preserving existing identity and pairings";
        deferPersistence_ = true;
        result_.verdict = verdict;
        result_.standing = InstallStanding::Own;
        result_.renewed = false;
        result_.deviceId =
            !storedDeviceId.isEmpty() ? std::move(storedDeviceId) : generateDeviceId();
        return result_;
    }

    const auto canonicalMachineId =
        rawMachineId.has_value() ? reducer::normalizeMachineId(*rawMachineId) : std::nullopt;
    if (!canonicalMachineId.has_value()) {
        deferPersistence_ = true;
        result_.verdict = reducer::InstallIdentityVerdict::PreserveUnavailable;
        result_.standing = InstallStanding::Own;
        result_.renewed = false;
        result_.deviceId =
            !storedDeviceId.isEmpty() ? std::move(storedDeviceId) : generateDeviceId();
        return result_;
    }

    if (verdict == reducer::InstallIdentityVerdict::Keep) {
        deferPersistence_ = false;
        result_.verdict = verdict;
        result_.standing = InstallStanding::Own;
        result_.renewed = false;
        result_.deviceId = std::move(storedDeviceId);
        return result_;
    }

    if (verdict == reducer::InstallIdentityVerdict::Adopt) {
        const QString adoptedId = !storedDeviceId.isEmpty() ? storedDeviceId : generateDeviceId();
        const QString anchor = QString::fromStdString(
            reducer::computeInstallAnchor(*canonicalMachineId, adoptedId.toStdString()));
        if (anchor.isEmpty()) {
            deferPersistence_ = true;
            result_.verdict = reducer::InstallIdentityVerdict::PreserveUnavailable;
            result_.standing = InstallStanding::Own;
            result_.renewed = false;
            result_.deviceId = adoptedId;
            return result_;
        }
        if (storedDeviceId.isEmpty()) {
            settings_->setValue(QLatin1String(keys::kDeviceIdKey), adoptedId);
        }
        settings_->setValue(QLatin1String(keys::kInstallAnchorKey), anchor);
        settings_->sync();
        if (settings_->status() != QSettings::NoError) {
            qCWarning(lcIdentity)
                << "failed to persist install anchor while adopting existing install";
            deferPersistence_ = true;
        } else {
            deferPersistence_ = false;
        }
        result_.verdict = verdict;
        result_.standing = InstallStanding::Own;
        result_.renewed = false;
        result_.deviceId = adoptedId;
        return result_;
    }

    if (verdict == reducer::InstallIdentityVerdict::FirstRun) {
        const QString freshId = generateDeviceId();
        const QString anchor = QString::fromStdString(
            reducer::computeInstallAnchor(*canonicalMachineId, freshId.toStdString()));
        if (anchor.isEmpty()) {
            deferPersistence_ = true;
            result_.verdict = reducer::InstallIdentityVerdict::PreserveUnavailable;
            result_.standing = InstallStanding::Own;
            result_.renewed = false;
            result_.deviceId = freshId;
            return result_;
        }
        settings_->setValue(QLatin1String(keys::kDeviceIdKey), freshId);
        settings_->setValue(QLatin1String(keys::kInstallAnchorKey), anchor);
        settings_->sync();
        if (settings_->status() != QSettings::NoError) { deferPersistence_ = true; }
        result_.verdict = verdict;
        result_.standing = InstallStanding::Own;
        result_.renewed = false;
        result_.deviceId = freshId;
        return result_;
    }

    // Renew: copied/cloned install detected (valid 64-hex anchor mismatches this
    // machine or lacks a deviceId). Clear device-bound Satellite and Moonlight
    // secrets while keeping remembered host lists so Satellites reconcile into
    // Found / NotPaired without auto-dialing. Never overwrite deviceId or anchor
    // on disk until every secret clear + sync succeeds.
    const QString freshId = generateDeviceId(storedDeviceId);
    const QString anchor = QString::fromStdString(
        reducer::computeInstallAnchor(*canonicalMachineId, freshId.toStdString()));

    bool keyringCleared = true;
    if (keyringActive) {
        if (!keyringIds.has_value()) {
            keyringCleared = false;
        } else {
            for (const QString& id : *keyringIds) {
                if (!secrets_->erase(id)) { keyringCleared = false; }
            }
        }
    }

    removeSettingsSatelliteSecrets(*settings_);
    MoonlightIdentityRepository moonlightIdentity(settings_);
    moonlightIdentity.clear();
    MoonlightHostRepository moonlightHosts(settings_);
    const bool moonHostsCleared = moonlightHosts.clearPairingTrust();
    settings_->sync();

    const bool settingsCleared = settings_->status() == QSettings::NoError &&
                                 !hasSettingsSatelliteKeys(*settings_) &&
                                 !settings_->contains(QLatin1String(keys::kScreenGrantsKey)) &&
                                 !hasSettingsMoonlightIdentity(*settings_);

    if (!keyringCleared || !moonHostsCleared || !settingsCleared || anchor.isEmpty()) {
        qCWarning(lcIdentity)
            << "copied install detected; could not complete secret cleanup or anchor update — "
               "entering Mixed standing (blocking copied secrets and new pairings until next "
               "start)";
        deferPersistence_ = true;
        result_.verdict = verdict;
        result_.standing = InstallStanding::Mixed;
        result_.renewed = false;
        result_.deviceId = freshId;
        return result_;
    }

    settings_->setValue(QLatin1String(keys::kDeviceIdKey), freshId);
    settings_->setValue(QLatin1String(keys::kInstallAnchorKey), anchor);
    settings_->sync();
    if (settings_->status() != QSettings::NoError) {
        qCWarning(lcIdentity) << "copied install detected; failed to persist renewed device "
                                 "identity and anchor — entering Mixed standing";
        deferPersistence_ = true;
        result_.verdict = verdict;
        result_.standing = InstallStanding::Mixed;
        result_.renewed = false;
        result_.deviceId = freshId;
        return result_;
    }

    qCInfo(lcIdentity) << "copied install detected; minted fresh device identity and cleared "
                          "device-bound pairing secrets";
    deferPersistence_ = false;
    result_.verdict = verdict;
    result_.standing = InstallStanding::Own;
    result_.renewed = true;
    result_.deviceId = freshId;
    return result_;
}

} // namespace dish::repository
