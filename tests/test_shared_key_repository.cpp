// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "repository/SatelliteSharedKeyRepository.h"

#include "QSettingsFixture.h"
#include "RepositoryContract.h"
#include "repository/SecretStorePort.h"
#include "repository/SettingsKeys.h"

#include <catch2/catch_test_macros.hpp>

#include <QHash>
#include <QString>

#include <algorithm>
#include <memory>

using dish::repository::SatelliteSharedKeyRepository;
using dish::test::makeSharedSettings;
namespace keys = dish::repository::keys;

namespace {
bool contains(const std::vector<QString>& v, const QString& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}
} // namespace

TEST_CASE("SatelliteSharedKeyRepository satisfies the repository contract", "[repository][key]") {
    dish::test::runRepositoryContract<QString, QString>(
        [] { return std::make_unique<SatelliteSharedKeyRepository>(makeSharedSettings()); },
        [](int i) { return QStringLiteral("satellite:mid:%1").arg(i); },
        [](const QString& k) { return QStringLiteral("key-") + k; });
}

TEST_CASE("put then get round-trips by id", "[key]") {
    SatelliteSharedKeyRepository keysRepo(makeSharedSettings());
    keysRepo.put("satellite:mid:abc", "DEADBEEF");
    CHECK(keysRepo.get("satellite:mid:abc") == QStringLiteral("DEADBEEF"));
}

TEST_CASE("an unknown id has no key", "[key]") {
    SatelliteSharedKeyRepository keysRepo(makeSharedSettings());
    CHECK_FALSE(keysRepo.get("satellite:mid:nope").has_value());
}

TEST_CASE("keys survive into a fresh repo over the same store", "[key]") {
    auto store = makeSharedSettings();
    SatelliteSharedKeyRepository(store).put("satellite:mid:abc", "KEY1");
    CHECK(SatelliteSharedKeyRepository(store).get("satellite:mid:abc") == QStringLiteral("KEY1"));
}

TEST_CASE("remove drops one key and leaves the others", "[key]") {
    SatelliteSharedKeyRepository keysRepo(makeSharedSettings());
    keysRepo.put("satellite:mid:a", "A");
    keysRepo.put("satellite:mid:b", "B");
    keysRepo.remove("satellite:mid:a");
    CHECK_FALSE(keysRepo.get("satellite:mid:a").has_value());
    CHECK(keysRepo.get("satellite:mid:b") == QStringLiteral("B"));
}

TEST_CASE("all returns only shared-key values, ignoring co-tenant entries", "[key]") {
    auto store = makeSharedSettings();
    // Co-tenant entries that must NOT appear in all().
    store->setValue(QLatin1String(keys::kSatelliteListKey), "[]");
    store->setValue(QLatin1String(keys::kCertPinPrefix) + QStringLiteral("x"), "pin-value");
    SatelliteSharedKeyRepository keysRepo(store);
    keysRepo.put("satellite:mid:a", "A");
    keysRepo.put("satellite:mid:b", "B");
    const auto all = keysRepo.all();
    CHECK(all.size() == 2);
    CHECK(contains(all, QStringLiteral("A")));
    CHECK(contains(all, QStringLiteral("B")));
    CHECK_FALSE(contains(all, QStringLiteral("pin-value")));
}

TEST_CASE("clear removes every shared key but preserves co-tenant prefs", "[key]") {
    auto store = makeSharedSettings();
    store->setValue(QLatin1String(keys::kSatelliteListKey), "preserved");
    SatelliteSharedKeyRepository keysRepo(store);
    keysRepo.put("satellite:mid:a", "A");
    keysRepo.put("satellite:mid:b", "B");
    keysRepo.clear();
    CHECK(keysRepo.all().empty());
    CHECK(store->value(QLatin1String(keys::kSatelliteListKey)).toString() ==
          QStringLiteral("preserved"));
}

TEST_CASE("refuse drops the key and marks refusal until put or remove", "[key][trust]") {
    auto store = makeSharedSettings();
    SatelliteSharedKeyRepository keysRepo(store);
    const QString id = QStringLiteral("satellite:mid:refused");

    CHECK_FALSE(keysRepo.isRefused(id));
    keysRepo.put(id, QStringLiteral("KEY1"));
    CHECK_FALSE(keysRepo.isRefused(id));

    keysRepo.refuse(id);
    CHECK_FALSE(keysRepo.get(id).has_value());
    CHECK(keysRepo.isRefused(id));
    CHECK(keysRepo.all().empty());
    // Refusal persists into a fresh repository over the same store.
    CHECK(SatelliteSharedKeyRepository(store).isRefused(id));

    // A new key replaces the refusal.
    keysRepo.put(id, QStringLiteral("KEY2"));
    CHECK_FALSE(keysRepo.isRefused(id));
    CHECK(keysRepo.get(id) == QStringLiteral("KEY2"));

    // Forget clears refusal completely.
    keysRepo.refuse(id);
    REQUIRE(keysRepo.isRefused(id));
    keysRepo.remove(id);
    CHECK_FALSE(keysRepo.isRefused(id));
    CHECK_FALSE(keysRepo.get(id).has_value());
}

TEST_CASE("move carries keys and refusals, protects an existing target key, and guards self-move",
          "[key][trust]") {
    auto store = makeSharedSettings();
    SatelliteSharedKeyRepository keysRepo(store);

    SECTION("moves a key across ids") {
        keysRepo.put(QStringLiteral("old"), QStringLiteral("KEY_OLD"));
        keysRepo.move(QStringLiteral("old"), QStringLiteral("new"));
        CHECK_FALSE(keysRepo.get(QStringLiteral("old")).has_value());
        CHECK(keysRepo.get(QStringLiteral("new")) == QStringLiteral("KEY_OLD"));
    }

    SECTION("moves a refusal across ids") {
        keysRepo.refuse(QStringLiteral("old"));
        keysRepo.move(QStringLiteral("old"), QStringLiteral("new"));
        CHECK_FALSE(keysRepo.isRefused(QStringLiteral("old")));
        CHECK(keysRepo.isRefused(QStringLiteral("new")));
    }

    SECTION("does not overwrite an existing key on the target") {
        keysRepo.put(QStringLiteral("old"), QStringLiteral("KEY_OLD"));
        keysRepo.put(QStringLiteral("new"), QStringLiteral("KEY_NEW"));
        keysRepo.move(QStringLiteral("old"), QStringLiteral("new"));
        CHECK_FALSE(keysRepo.get(QStringLiteral("old")).has_value());
        CHECK(keysRepo.get(QStringLiteral("new")) == QStringLiteral("KEY_NEW"));
    }

    SECTION("self-move keeps both keys and refusals intact") {
        keysRepo.put(QStringLiteral("same"), QStringLiteral("KEEP"));
        keysRepo.move(QStringLiteral("same"), QStringLiteral("same"));
        CHECK(keysRepo.get(QStringLiteral("same")) == QStringLiteral("KEEP"));

        keysRepo.refuse(QStringLiteral("same-refused"));
        keysRepo.move(QStringLiteral("same-refused"), QStringLiteral("same-refused"));
        CHECK(keysRepo.isRefused(QStringLiteral("same-refused")));
    }
}

TEST_CASE("refuse and move stay consistent when a desktop keyring is active", "[key][trust]") {
    class MemorySecretStore final : public dish::repository::SecretStorePort {
      public:
        bool available() const override { return true; }
        std::optional<QString> read(const QString& id) const override {
            if (!items_.contains(id)) { return std::nullopt; }
            return items_.value(id);
        }
        bool write(const QString& id, const QString& secretHex) override {
            items_.insert(id, secretHex);
            return true;
        }
        bool erase(const QString& id) override {
            items_.remove(id);
            return true;
        }
        std::vector<QString> ids() const override {
            std::vector<QString> out;
            for (auto it = items_.cbegin(); it != items_.cend(); ++it) { out.push_back(it.key()); }
            return out;
        }

      private:
        QHash<QString, QString> items_;
    };

    auto store = makeSharedSettings();
    auto secrets = std::make_shared<MemorySecretStore>();
    SatelliteSharedKeyRepository keysRepo(store, secrets);

    keysRepo.put(QStringLiteral("a"), QStringLiteral("SECRET_A"));
    REQUIRE(secrets->read(QStringLiteral("a")) == QStringLiteral("SECRET_A"));

    keysRepo.refuse(QStringLiteral("a"));
    CHECK_FALSE(secrets->read(QStringLiteral("a")).has_value());
    CHECK_FALSE(keysRepo.get(QStringLiteral("a")).has_value());
    CHECK(keysRepo.isRefused(QStringLiteral("a")));

    keysRepo.move(QStringLiteral("a"), QStringLiteral("b"));
    CHECK_FALSE(keysRepo.isRefused(QStringLiteral("a")));
    CHECK(keysRepo.isRefused(QStringLiteral("b")));

    keysRepo.put(QStringLiteral("b"), QStringLiteral("SECRET_B"));
    CHECK_FALSE(keysRepo.isRefused(QStringLiteral("b")));
    CHECK(keysRepo.get(QStringLiteral("b")) == QStringLiteral("SECRET_B"));

    keysRepo.move(QStringLiteral("b"), QStringLiteral("b"));
    CHECK(keysRepo.get(QStringLiteral("b")) == QStringLiteral("SECRET_B"));
}
