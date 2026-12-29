// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/SteamShortcutInstaller.h"

#include "Util/Sandbox.h"
#include "core/steam/SteamShortcutVdf.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QSaveFile>
#include <QStandardPaths>

#include <cstdlib>

namespace dish::source::system {

namespace {

QStringList findSteamUserdataConfigDirs(const QString& steamRootOverride) {
    QStringList roots;
    if (!steamRootOverride.isEmpty()) {
        roots.append(steamRootOverride);
    } else {
        const QString home = QDir::homePath();
        roots << (home + QStringLiteral("/.local/share/Steam"))
              << (home + QStringLiteral("/.steam/steam"))
              << (home + QStringLiteral("/.var/app/com.valvesoftware.Steam/.local/share/Steam"));
    }

    QStringList configs;
    QSet<QString> canonicalSeen;
    for (const QString& root : roots) {
        const QDir userdataDir(root + QStringLiteral("/userdata"));
        if (!userdataDir.exists()) { continue; }
        const QStringList subdirs =
            userdataDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QString& uid : subdirs) {
            bool numeric = false;
            uid.toULongLong(&numeric);
            if (!numeric || uid == QLatin1String("0")) { continue; }
            const QString cfgPath = userdataDir.filePath(uid + QStringLiteral("/config"));
            const QString canon = QFileInfo(cfgPath).canonicalFilePath();
            const QString key = canon.isEmpty() ? cfgPath : canon;
            if (canonicalSeen.contains(key)) { continue; }
            canonicalSeen.insert(key);
            configs.append(cfgPath);
        }
    }
    return configs;
}

void writeGridArtwork(const QString& configDir, std::uint32_t gridId) {
    QDir gridDir(configDir + QStringLiteral("/grid"));
    if (!gridDir.exists() && !gridDir.mkpath(QStringLiteral("."))) { return; }

    QImage baseIcon(QStringLiteral(":/icons/dish-512.png"));
    if (baseIcon.isNull()) {
        baseIcon = QImage(512, 512, QImage::Format_ARGB32);
        baseIcon.fill(QColor(0x0B, 0x0E, 0x14));
        QPainter p(&baseIcon);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setBrush(QColor(0x88, 0x6F, 0xFF));
        p.setPen(Qt::NoPen);
        p.drawEllipse(QRectF(128.0, 128.0, 256.0, 256.0));
    }

    const auto saveCard = [&](const QString& filename, int w, int h) {
        QImage canvas(w, h, QImage::Format_ARGB32);
        canvas.fill(QColor(0x0B, 0x0E, 0x14));
        QPainter p(&canvas);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const int side = std::min(w, h) * 6 / 10;
        const QImage scaled =
            baseIcon.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        p.drawImage((w - scaled.width()) / 2, (h - scaled.height()) / 2, scaled);
        p.end();
        QSaveFile out(gridDir.filePath(filename));
        if (out.open(QIODevice::WriteOnly)) {
            canvas.save(&out, "PNG");
            out.commit();
        }
    };

    const QString id = QString::number(gridId);
    saveCard(id + QStringLiteral("p.png"), 600, 900);      // Vertical capsule
    saveCard(id + QStringLiteral(".png"), 920, 430);       // Horizontal capsule
    saveCard(id + QStringLiteral("_hero.png"), 1920, 620); // Hero banner
    {
        QSaveFile logoOut(gridDir.filePath(id + QStringLiteral("_logo.png")));
        if (logoOut.open(QIODevice::WriteOnly)) {
            baseIcon.save(&logoOut, "PNG");
            logoOut.commit();
        }
    }
}

void writeSteamInputTemplate(const QString& configDir) {
    QDir tplDir(configDir + QStringLiteral("/controller_configs"));
    if (!tplDir.exists() && !tplDir.mkpath(QStringLiteral("."))) { return; }
    QSaveFile out(tplDir.filePath(QStringLiteral("dish_gamepad_template.vdf")));
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return; }
    const std::string vdf = steam::buildSteamInputTemplateVdf();
    out.write(vdf.data(), static_cast<qint64>(vdf.size()));
    out.commit();
}

} // namespace

bool isSteamInstalledLocally() { return !findSteamUserdataConfigDirs(QString()).isEmpty(); }

SteamShortcutInstallResult installDishSteamShortcut(const QString& steamRootOverride,
                                                    const QString& executableOverride) {
    SteamShortcutInstallResult result;
    const QStringList configs = findSteamUserdataConfigDirs(steamRootOverride);
    if (configs.isEmpty()) {
        const bool inFlatpak = steamRootOverride.isEmpty() && util::runningInFlatpak();
        result.error = classifySteamShortcutMissingError(inFlatpak);
        if (result.error == SteamShortcutError::SandboxPermissionRequired) {
            result.detail = QCoreApplication::translate(
                "dish::source::system::SteamShortcutInstaller",
                "Flatpak sandbox blocked Steam access. Run: flatpak override --user "
                "--filesystem=xdg-data/Steam:rw com.tinkernorth.Dish");
        } else {
            result.detail =
                QCoreApplication::translate("dish::source::system::SteamShortcutInstaller",
                                            "No local Steam profile was found.");
        }
        return result;
    }

    steam::ShortcutEntry entry;
    entry.appName = "Dish";
    if (!executableOverride.isEmpty()) {
        entry.exe = "\"" + executableOverride.toStdString() + "\"";
        entry.startDir = "\"" + QFileInfo(executableOverride).absolutePath().toStdString() + "\"";
        entry.launchOptions = "--handheld";
    } else if (util::runningInFlatpak()) {
        entry.exe = "\"/usr/bin/flatpak\"";
        entry.startDir = "\"/usr/bin\"";
        entry.launchOptions = "run com.tinkernorth.Dish --handheld";
    } else if (const char* appImage = std::getenv("APPIMAGE");
               appImage != nullptr && appImage[0] != '\0') {
        const QString path = QString::fromUtf8(appImage);
        entry.exe = "\"" + path.toStdString() + "\"";
        entry.startDir = "\"" + QFileInfo(path).absolutePath().toStdString() + "\"";
        entry.launchOptions = "--handheld";
    } else {
        const QString exePath = QCoreApplication::applicationFilePath();
        entry.exe = "\"" + exePath.toStdString() + "\"";
        entry.startDir = "\"" + QFileInfo(exePath).absolutePath().toStdString() + "\"";
        entry.launchOptions = "--handheld";
    }
    entry.tags = {"Remote Play"};
    entry.appId = steam::computeShortcutAppId(entry.exe, entry.appName);

    bool anyAdded = false;
    for (const QString& cfgDir : configs) {
        QDir dir(cfgDir);
        if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) { continue; }
        const QString vdfPath = dir.filePath(QStringLiteral("shortcuts.vdf"));

        std::vector<steam::ShortcutEntry> entries;
        if (QFile existing(vdfPath); existing.exists() && existing.open(QIODevice::ReadOnly)) {
            const QByteArray raw = existing.readAll();
            existing.close();
            if (!raw.isEmpty()) {
                // Keep a safe backup before modifying user's shortcuts.vdf.
                const QString bakPath = vdfPath + QStringLiteral(".dish.bak");
                if (!QFile::exists(bakPath)) { QFile::copy(vdfPath, bakPath); }
                const auto parsed =
                    steam::parseShortcutsVdf(reinterpret_cast<const std::uint8_t*>(raw.constData()),
                                             static_cast<std::size_t>(raw.size()));
                if (!parsed.has_value()) { continue; }
                entries = *parsed;
            }
        }

        if (steam::upsertDishShortcut(entries, entry)) { anyAdded = true; }
        const std::vector<std::uint8_t> serialized = steam::serializeShortcutsVdf(entries);

        QSaveFile out(vdfPath);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) { continue; }
        out.write(reinterpret_cast<const char*>(serialized.data()),
                  static_cast<qint64>(serialized.size()));
        if (!out.commit()) { continue; }

        writeGridArtwork(cfgDir, entry.appId);
        writeSteamInputTemplate(cfgDir);
        ++result.profilesUpdated;
    }

    result.ok = result.profilesUpdated > 0;
    result.alreadyPresent = result.ok && !anyAdded;
    if (result.ok) {
        result.detail =
            result.alreadyPresent
                ? QCoreApplication::translate(
                      "dish::source::system::SteamShortcutInstaller",
                      "Dish shortcut updated. Restart Steam to see changes in Gaming Mode.")
                : QCoreApplication::translate(
                      "dish::source::system::SteamShortcutInstaller",
                      "Dish added to Steam. Restart Steam to launch it from Gaming Mode.");
    } else {
        result.error = SteamShortcutError::WriteFailed;
        result.detail = QCoreApplication::translate("dish::source::system::SteamShortcutInstaller",
                                                    "Couldn’t write to Steam’s shortcuts file.");
    }
    return result;
}

} // namespace dish::source::system
