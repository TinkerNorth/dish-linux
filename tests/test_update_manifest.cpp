// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// latest.json (schema 1) JSON parsing & semantic validation tests.

#include "core/update/UpdateManifest.h"
#include "update/UpdateManifestJson.h"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QString>

#include <cstdint>
#include <string>
#include <variant>

using dish::update::kLatestManifestUrl;
using dish::update::kManifestMaxBytes;
using dish::update::ManifestError;
using dish::update::parseUpdateManifestJson;
using dish::update::UpdateManifest;

namespace {

QByteArray golden() {
    return "{\n"
           "  \"schema\": 1,\n"
           "  \"product\": \"dish-linux\",\n"
           "  \"version\": \"0.2.0\",\n"
           "  \"channel\": \"stable\",\n"
           "  \"publishedAt\": \"2026-08-03T14:21:07Z\",\n"
           "  \"minimumSupportedVersion\": \"0.1.0\",\n"
           "  \"releaseNotesUrl\": \"https://github.com/TinkerNorth/dish-linux/releases/tag/"
           "0.2.0\"\n"
           "}\n";
}

QByteArray withField(const QByteArray& before, const QByteArray& after) {
    QByteArray json = golden();
    const qsizetype at = json.indexOf(before);
    REQUIRE(at >= 0);
    return json.replace(at, before.size(), after);
}

const UpdateManifest& ok(const std::variant<UpdateManifest, ManifestError>& r) {
    REQUIRE(std::holds_alternative<UpdateManifest>(r));
    return std::get<UpdateManifest>(r);
}

ManifestError err(const std::variant<UpdateManifest, ManifestError>& r) {
    REQUIRE(std::holds_alternative<ManifestError>(r));
    return std::get<ManifestError>(r);
}

} // namespace

TEST_CASE("the permalink is the release-latest pointer, not the API", "[update][manifest]") {
    const std::string url(kLatestManifestUrl);
    CHECK(url == "https://github.com/TinkerNorth/dish-linux/releases/latest/download/latest.json");
    CHECK(url.find("api.github.com") == std::string::npos);
    CHECK(kManifestMaxBytes == std::int64_t{64} * 1024);
}

TEST_CASE("the golden manifest parses to every field", "[update][manifest]") {
    const UpdateManifest m = ok(parseUpdateManifestJson(golden()));
    CHECK(m.schema == 1);
    CHECK(m.product == "dish-linux");
    CHECK(m.version == "0.2.0");
    CHECK(m.channel == "stable");
    CHECK(m.publishedAt == "2026-08-03T14:21:07Z");
    CHECK(m.minimumSupportedVersion == "0.1.0");
    CHECK(m.releaseNotesUrl == "https://github.com/TinkerNorth/dish-linux/releases/tag/0.2.0");
}

TEST_CASE("a body over the cap is rejected before the JSON parse", "[update][manifest]") {
    QByteArray big(static_cast<qsizetype>(kManifestMaxBytes) + 1, 'x');
    CHECK(err(parseUpdateManifestJson(big)) == ManifestError::Oversize);
}

TEST_CASE("a body of exactly the cap still parses", "[update][manifest]") {
    QByteArray atCap = golden();
    atCap.append(QByteArray(static_cast<qsizetype>(kManifestMaxBytes) - atCap.size(), ' '));
    REQUIRE(atCap.size() == kManifestMaxBytes);
    CHECK(ok(parseUpdateManifestJson(atCap)).version == "0.2.0");
}

TEST_CASE("a captive portal's HTML is BadJson, never a partial parse", "[update][manifest]") {
    CHECK(err(parseUpdateManifestJson("<html><body>Sign in to continue</body></html>")) ==
          ManifestError::BadJson);
    CHECK(err(parseUpdateManifestJson("\"dish\"")) == ManifestError::BadJson);
    CHECK(err(parseUpdateManifestJson("[]")) == ManifestError::BadJson);
    CHECK(err(parseUpdateManifestJson("null")) == ManifestError::BadJson);
    CHECK(err(parseUpdateManifestJson("{\"schema\": 1,")) == ManifestError::BadJson);
    CHECK(err(parseUpdateManifestJson(QByteArray())) == ManifestError::BadJson);
}

TEST_CASE("a newer schema is refused rather than guessed at", "[update][manifest]") {
    CHECK(err(parseUpdateManifestJson(withField("\"schema\": 1", "\"schema\": 2"))) ==
          ManifestError::UnsupportedSchema);
    CHECK(err(parseUpdateManifestJson(withField("\"schema\": 1", "\"schema\": 0"))) ==
          ManifestError::UnsupportedSchema);
    CHECK(err(parseUpdateManifestJson(withField("\"schema\": 1", "\"schema\": \"1\""))) ==
          ManifestError::UnsupportedSchema);
    CHECK(err(parseUpdateManifestJson(withField("\"schema\": 1", "\"notSchema\": 1"))) ==
          ManifestError::UnsupportedSchema);
}

TEST_CASE("another product's manifest is refused", "[update][manifest]") {
    CHECK(err(parseUpdateManifestJson(
              withField("\"product\": \"dish-linux\"", "\"product\": \"dish-windows\""))) ==
          ManifestError::WrongProduct);
    CHECK(err(parseUpdateManifestJson(withField(
              "\"product\": \"dish-linux\"", "\"product\": \"\""))) == ManifestError::WrongProduct);
}

TEST_CASE("a non-stable channel is refused", "[update][manifest]") {
    CHECK(err(parseUpdateManifestJson(withField(
              "\"channel\": \"stable\"", "\"channel\": \"beta\""))) == ManifestError::WrongChannel);
    CHECK(err(parseUpdateManifestJson(
              withField("\"channel\": \"stable\"", "\"channel\": \"Stable\""))) ==
          ManifestError::WrongChannel);
}

TEST_CASE("version must be a strict M.m.p triple", "[update][manifest]") {
    CHECK(err(parseUpdateManifestJson(withField(
              "\"version\": \"0.2.0\"", "\"version\": \"0.2\""))) == ManifestError::BadVersion);
    CHECK(err(parseUpdateManifestJson(
              withField("\"version\": \"0.2.0\"", "\"version\": \"0.2.0-rc1\""))) ==
          ManifestError::BadVersion);
    CHECK(err(parseUpdateManifestJson(withField(
              "\"version\": \"0.2.0\"", "\"version\": \"v0.2.0\""))) == ManifestError::BadVersion);
    CHECK(err(parseUpdateManifestJson(withField("\"version\": \"0.2.0\"", "\"version\": 2"))) ==
          ManifestError::BadVersion);
}

TEST_CASE("a minimum newer than the release itself is incoherent", "[update][manifest]") {
    CHECK(err(parseUpdateManifestJson(withField("\"minimumSupportedVersion\": \"0.1.0\"",
                                                "\"minimumSupportedVersion\": \"0.3.0\""))) ==
          ManifestError::BadMinimum);
    CHECK(err(parseUpdateManifestJson(withField("\"minimumSupportedVersion\": \"0.1.0\"",
                                                "\"minimumSupportedVersion\": \"nope\""))) ==
          ManifestError::BadMinimum);
    CHECK(ok(parseUpdateManifestJson(withField("\"minimumSupportedVersion\": \"0.1.0\"",
                                               "\"minimumSupportedVersion\": \"0.2.0\"")))
              .minimumSupportedVersion == "0.2.0");
}

TEST_CASE("releaseNotesUrl is advisory: a bad value is dropped, not fatal", "[update][manifest]") {
    const auto notes = [](const QByteArray& url) {
        return ok(parseUpdateManifestJson(withField(
                      "\"releaseNotesUrl\": \"https://github.com/TinkerNorth/dish-linux/releases/"
                      "tag/0.2.0\"",
                      "\"releaseNotesUrl\": \"" + url + "\"")))
            .releaseNotesUrl;
    };
    SECTION("another github link on the same host is kept verbatim") {
        CHECK(notes("https://github.com/TinkerNorth/dish-linux/releases") ==
              "https://github.com/TinkerNorth/dish-linux/releases");
    }
    SECTION("http is dropped") {
        CHECK(notes("http://github.com/TinkerNorth/dish-linux/releases").empty());
    }
    SECTION("a lookalike host is dropped") {
        CHECK(notes("https://github.com.evil.example/TinkerNorth").empty());
        CHECK(notes("https://evil.example/notes").empty());
    }
    SECTION("a scheme that is not https is dropped, so the UI can never be handed one") {
        CHECK(notes("javascript:alert(1)").empty());
    }
    SECTION("an unparsable value is dropped rather than failing the check") {
        CHECK(notes("not a url").empty());
    }
    SECTION("a missing key is not an error") {
        QByteArray json = golden();
        const qsizetype at = json.indexOf(",\n  \"releaseNotesUrl\"");
        REQUIRE(at >= 0);
        json = json.left(at) + "\n}\n";
        const UpdateManifest m = ok(parseUpdateManifestJson(json));
        CHECK(m.releaseNotesUrl.empty());
        CHECK(m.version == "0.2.0");
    }
}

TEST_CASE("the manifest the release workflow emits is one this parser accepts",
          "[update][manifest]") {
    const QByteArray emitted = "{\n"
                               "  \"schema\": 1,\n"
                               "  \"product\": \"dish-linux\",\n"
                               "  \"version\": \"0.1.0\",\n"
                               "  \"channel\": \"stable\",\n"
                               "  \"publishedAt\": \"2026-08-20T03:01:37Z\",\n"
                               "  \"minimumSupportedVersion\": \"0.1.0\",\n"
                               "  \"releaseNotesUrl\": "
                               "\"https://github.com/TinkerNorth/dish-linux/releases/tag/v0.1.0\"\n"
                               "}";
    const UpdateManifest m = ok(parseUpdateManifestJson(emitted));
    CHECK(m.schema == 1);
    CHECK(m.product == "dish-linux");
    CHECK(m.version == "0.1.0");
    CHECK(m.channel == "stable");
    CHECK(m.minimumSupportedVersion == "0.1.0");
    CHECK(m.releaseNotesUrl == "https://github.com/TinkerNorth/dish-linux/releases/tag/v0.1.0");
}

TEST_CASE("unknown fields are ignored, so the schema stays additive", "[update][manifest]") {
    QByteArray json = golden();
    const qsizetype at = json.indexOf("  \"schema\": 1,");
    REQUIRE(at >= 0);
    json.insert(at, "  \"somethingNewer\": { \"nested\": true },\n");
    const UpdateManifest m = ok(parseUpdateManifestJson(json));
    CHECK(m.version == "0.2.0");
}
