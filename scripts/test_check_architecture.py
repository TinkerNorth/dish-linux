#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Unit tests for scripts/check-architecture.py (ERR-R4-W01 & ERR-R4-W10)."""
from __future__ import annotations

import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT_PATH = Path(__file__).resolve().parent / "check-architecture.py"
SPEC = importlib.util.spec_from_file_location("check_architecture", SCRIPT_PATH)
assert SPEC is not None and SPEC.loader is not None
MOD = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MOD)


class TokenizerTests(unittest.TestCase):
    def test_cpp14_digit_separators_do_not_blind_scanner(self) -> None:
        src = (
            "constexpr int kA = 4'500;\n"
            "constexpr unsigned long long kB = 1'000'000ULL;\n"
            "constexpr unsigned kHex = 0xFF'AA;\n"
            "QVariantMap leaked;\n"
        )
        lines = MOD.strip_comments_and_strings(src)
        self.assertEqual(len(lines), 4)
        self.assertIn("4'500", lines[0])
        self.assertIn("1'000'000ULL", lines[1])
        self.assertIn("0xFF'AA", lines[2])
        self.assertIn("QVariantMap", lines[3])

    def test_char_literal_and_escaped_quote_preserved_line_count(self) -> None:
        src = "const char q = '\\'';\nconst char* s = \"QVariant tr(\\\"x\\\")\";\nQVariant real;\n"
        lines = MOD.strip_comments_and_strings(src)
        self.assertEqual(len(lines), 3)
        self.assertNotIn("QVariant", lines[1])
        self.assertIn("QVariant", lines[2])

    def test_raw_string_literals_stripped_with_line_preservation(self) -> None:
        src = (
            'const char* a = R"(QVariant tr("x")\nQString s;)";\n'
            'const char* b = R"delim(QVariantMap m;\n)delim";\n'
            "QVariantMap realHit;\n"
        )
        lines = MOD.strip_comments_and_strings(src)
        self.assertEqual(len(lines), 5)
        for idx in range(4):
            self.assertNotIn("QVariant", lines[idx])
            self.assertNotIn("QString", lines[idx])
        self.assertIn("QVariantMap", lines[4])


class ArchRuleTests(unittest.TestCase):
    def _make_repo(
        self,
        files: dict[str, str],
        ratchet: dict | None = None,
        privacy_md: str | None = "",
    ) -> tuple[Path, Path]:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        if privacy_md is not None and "PRIVACY.md" not in files:
            (root / "PRIVACY.md").write_text(privacy_md, encoding="utf-8")
        for rel, content in files.items():
            full = root / rel
            full.parent.mkdir(parents=True, exist_ok=True)
            full.write_text(content, encoding="utf-8")
        rpath = root / "scripts" / "architecture-ratchet.json"
        rpath.parent.mkdir(parents=True, exist_ok=True)
        rpath.write_text(json.dumps(ratchet or {}), encoding="utf-8")
        return root, rpath

    def test_arch1_catches_composer_violation_after_digit_separator(self) -> None:
        root, rpath = self._make_repo(
            {
                "src/composer/Foo.cpp": (
                    "constexpr int kDelay = 6'000;\n"
                    "void f() { QVariantMap m; }\n"
                )
            }
        )
        errs = MOD.check_repo(root, rpath)
        self.assertTrue(any("[ARCH-1]" in e and "QVariantMap" in e for e in errs), errs)

    def test_arch2_catches_qt_tokens_and_non_core_includes(self) -> None:
        root, rpath = self._make_repo(
            {
                "src/Models/Foo.h": "struct Foo {};\n",
                "src/core/Bad.h": '#include "Models/Foo.h"\nstruct S { QString x; };\n',
            }
        )
        errs = MOD.check_repo(root, rpath)
        self.assertTrue(any("[ARCH-2]" in e and "QString" in e for e in errs), errs)
        self.assertTrue(any("[ARCH-2]" in e and "Models/Foo.h" in e for e in errs), errs)

    def test_arch4_unknown_subdir_emits_clean_error_not_keyerror(self) -> None:
        root, rpath = self._make_repo({"src/mystery/Thing.h": "struct Thing {};\n"})
        errs = MOD.check_repo(root, rpath)
        self.assertTrue(any("[ARCH-4]" in e and "mystery" in e for e in errs), errs)

    def test_arch5_balanced_args_no_false_positive_and_catches_raw_captures(self) -> None:
        code = [
            "void okSync() {",
            "    const auto name = wifi_->serverName(id);",
            "    auto it = std::find_if(v.begin(), v.end(), [this](int x) { return x == m_; });",
            "    QTimer::singleShot(100, this, [this] { ping(); });",
            "    wifi_->fetchScreen(id, this, [self = QPointer<Foo>(this)](auto r) { (void)self; });",
            "}",
            "void badAsync() {",
            "    wifi_->fetchScreen(",
            "        id,",
            "        [this](auto r) { handle(r); });",
            "    moonlight_->probeAddress(h, 47989, [=](auto r) { handle(r); });",
            "    parallelProbe_->probe(h, [&](auto r) { handle(r); });",
            "    QTimer::singleShot(50, [this] { ping(); });",
            "}",
        ]
        bad = MOD.find_async_raw_this_lines(code)
        self.assertEqual(bad, [8, 11, 12, 13])

    def test_arch8_scopes_qml_cpp_cap_to_viewmodels_and_controllers(self) -> None:
        big = "// line\n" * 650
        root, rpath = self._make_repo(
            {
                "src/qml/ScreenVideoItem.cpp": big,
                "src/qml/FooViewModel.cpp": big,
            }
        )
        errs = MOD.check_repo(root, rpath)
        self.assertFalse(any("ScreenVideoItem.cpp" in e for e in errs), errs)
        self.assertTrue(any("[ARCH-8]" in e and "FooViewModel.cpp" in e for e in errs), errs)

    def test_arch9_only_main_takes_the_real_pc(self) -> None:
        root, rpath = self._make_repo(
            {
                "src/app/Model.h": "struct Parts {\n    static Parts ofThisPc();\n};\n",
                "src/app/Model.cpp": "Model::Parts Model::Parts::ofThisPc() {\n    return {};\n}\n",
                "src/main.cpp": "Model model(Parts::ofThisPc());\n",
                "src/app/Other.cpp": "Model model(Parts::ofThisPc());\n",
                "tests/test_model.cpp": "// never ofThisPc()\nauto real = &Parts::ofThisPc;\n",
                "tools/bench/bench.cpp": "Model model(Parts::ofThisPc());\n",
            }
        )
        errs = MOD.check_repo(root, rpath)
        taken = [e.split(": ")[0] for e in errs if "[ARCH-9]" in e]
        self.assertEqual(
            taken,
            [
                "[ARCH-9] src/app/Other.cpp:1",
                "[ARCH-9] tests/test_model.cpp:2",
                "[ARCH-9] tools/bench/bench.cpp:1",
            ],
        )

    def test_arch10_a_socket_to_a_host_in_the_house_has_one_maker(self) -> None:
        made = [
            "auto* s = new QSslSocket(this);",
            "QTcpSocket socket;",
            "QUdpSocket sock{};",
            "auto s = std::make_unique<QTcpSocket>();",
            "QUdpSocket().writeDatagram(data, host, port);",
            "auto* nam = new QNetworkAccessManager(parent);",
            "std::optional<QTcpSocket> maybe;",
            "using S = QTcpSocket;",
            "auto* a = new QAbstractSocket(QAbstractSocket::TcpSocket, this);",
            "QTcpServer server;",
            "QSslServer tlsServer;",
            "std::array<QUdpSocket, 2> socks;",
            "QUdpSocket pair[2];",
            "auto* s2 = new (std::nothrow) QTcpSocket(this);",
            "QWebSocket ws;",
            "socket->setProxy(proxy);",
            "QNetworkProxyFactory::setUseSystemConfiguration(false);",
        ]
        named = [
            "#include <QTcpSocket>",
            "#include <QAbstractSocket>",
            "class QUdpSocket;",
            "QSslSocket* socket_ = nullptr;",
            "const QTcpSocket& ref = *s;",
            "std::unique_ptr<QTcpSocket> socket(lanSocket<QTcpSocket>());",
            "std::shared_ptr<QTcpSocket> shared;",
            "QPointer<QSslSocket> weak;",
            "QObject::connect(socket_, &QSslSocket::connected, this, &Exchange::send);",
            "tls.setPeerVerifyMode(QSslSocket::VerifyNone);",
            "// QTcpSocket socket;",
        ]
        root, rpath = self._make_repo(
            {
                "src/Network/Client.cpp": "\n".join(made + named) + "\n",
                MOD.LAN_SOCKET: "socket->setProxy(QNetworkProxy::NoProxy);\n",
                "src/update/HttpGateways.cpp": "auto* nam = new QNetworkAccessManager(parent);\n",
            }
        )
        errs = MOD.check_repo(root, rpath)
        found = [e.split(": ")[0] for e in errs if "[ARCH-10]" in e]
        self.assertEqual(
            found, [f"[ARCH-10] src/Network/Client.cpp:{n}" for n in range(1, len(made) + 1)]
        )

    def test_arch10_a_gateway_that_makes_no_request_leaves_the_list(self) -> None:
        root, rpath = self._make_repo({"src/update/HttpGateways.cpp": "int nothing = 0;\n"})
        errs = MOD.check_repo(root, rpath)
        self.assertEqual(
            [e for e in errs if "INTERNET_GATEWAYS" in e],
            [
                "[RATCHET] Remove gateway that makes no request from INTERNET_GATEWAYS: "
                "src/update/HttpGateways.cpp"
            ],
        )

    def test_arch11_missing_privacy_md_fails_closed(self) -> None:
        root, rpath = self._make_repo(
            {"src/app/Clean.cpp": "void f() {}\n"},
            privacy_md=None,
        )
        errs = MOD.check_repo(root, rpath)
        self.assertTrue(any("[ARCH-11]" in e and "PRIVACY.md is missing" in e for e in errs), errs)

    def test_arch11_catches_direct_literals_arbitrary_constants_and_prose_only(self) -> None:
        root, rpath = self._make_repo(
            {
                "PRIVACY.md": (
                    "Documented keys: `good_key`, `pref:<id>`.\n"
                    "Mentioning prose_only_key in plain English prose does not count.\n"
                ),
                "src/app/SettingsUser.cpp": (
                    '#include <QSettings>\n'
                    '#include <string_view>\n'
                    'constexpr std::string_view kSv = "undoc_sv";\n'
                    'constexpr char kArr[] = "undoc_arr";\n'
                    'constexpr const char* kGood = "good_key";\n'
                    'constexpr const char* kPref = "pref:";\n'
                    'void save(QSettings* settings) {\n'
                    '    // settings->setValue("commented_out_key", 1);\n'
                    '    settings->setValue("direct_undoc", 1);\n'
                    '    settings->beginGroup("prose_only_key");\n'
                    '    settings->setValue(QString::fromUtf8(kSv), 2);\n'
                    '    settings->setValue(QLatin1String(kArr), 3);\n'
                    '    settings->setValue(QLatin1String(kGood), 4);\n'
                    '    settings->setValue(QLatin1String(kPref) + "x", 5);\n'
                    '    QSettings().setValue("temp_undoc", 6);\n'
                    '}\n'
                ),
            }
        )
        errs = [e for e in MOD.check_repo(root, rpath) if "[ARCH-11]" in e]
        joined = "\n".join(errs)
        for bad in ("direct_undoc", "prose_only_key", "undoc_sv", "undoc_arr", "temp_undoc"):
            self.assertIn(f"'{bad}'", joined, errs)
        for ok in ("good_key", "pref:", "commented_out_key"):
            self.assertNotIn(f"'{ok}'", joined, errs)

    def test_arch11_discovers_full_repo_qsettings_corpus(self) -> None:
        discovered = {k for _, _, k in MOD.discover_settings_keys(MOD.ROOT)}
        self.assertGreaterEqual(len(discovered), 60, sorted(discovered))
        for expected in (
            "controller_type_memory",
            "deviceId",
            "install_machine_anchor",
            "feature_lightbar_mode",
            "mic_preferences",
            "speaker_preferences",
            "updates_last_check_utc_ms",
            "joystick_remaps",
            "usb_path_choices",
            "libraryFavorites/",
        ):
            self.assertIn(expected, discovered)
        self.assertEqual(MOD.undocumented_settings_keys(MOD.ROOT), [])

    def test_arch12_install_identity_has_one_owner(self) -> None:
        root, rpath = self._make_repo(
            {
                "PRIVACY.md": "`deviceId` `install_machine_anchor` `device_id`\n",
                "src/repository/SettingsKeys.h": (
                    'inline constexpr const char* kDeviceIdKey = "deviceId";\n'
                    'inline constexpr const char* kInstallAnchorKey = "install_machine_anchor";\n'
                ),
                "src/repository/InstallIdentity.cpp": (
                    '#include <QSettings>\n'
                    '#include "repository/SettingsKeys.h"\n'
                    'void ok(QSettings* settings) {\n'
                    '    (void)settings->value(QLatin1String(kDeviceIdKey));\n'
                    '    settings->setValue(QLatin1String(kInstallAnchorKey), "abc");\n'
                    '}\n'
                ),
                "src/source/system/LinuxMachineAnchor.cpp": (
                    'const char* p = "/etc/machine-id";\n'
                    'const char* q = "/var/lib/dbus/machine-id";\n'
                    'struct LinuxMachineAnchor {};\n'
                ),
                "src/app/AppModel.cpp": (
                    '#include "source/system/LinuxMachineAnchor.h"\n'
                    'AppModel::Surroundings AppModel::Surroundings::ofThisPc() {\n'
                    '    Surroundings s;\n'
                    '    s.machineAnchor = std::make_shared<source::system::LinuxMachineAnchor>();\n'
                    '    return s;\n'
                    '}\n'
                ),
                # JSON/network wire field "deviceId" without QSettings is allowed:
                "src/Network/WirePayload.cpp": (
                    'void encode() { auto pair = std::make_pair("deviceId", 1); (void)pair; }\n'
                ),
                # Every one of these must be caught by ARCH-12:
                "src/repository/ConnectionStore.cpp": (
                    '#include <QSettings>\n'
                    '#include "repository/SettingsKeys.h"\n'
                    'void bad(QSettings* settings) {\n'
                    '    (void)settings->value(QLatin1String(kDeviceIdKey));\n'
                    '    (void)settings->value("deviceId");\n'
                    '    (void)settings->value("device_id");\n'
                    '    (void)settings->value("install_machine_anchor");\n'
                    '}\n'
                ),
                "src/Network/Leaky.cpp": (
                    'const char* a = "install_machine_anchor";\n'
                    'const char* b = "device_id";\n'
                    'const char* c = "/etc/machine-id";\n'
                    'void sneaky() { LinuxMachineAnchor x; (void)x; }\n'
                ),
            }
        )
        errs = [e for e in MOD.check_repo(root, rpath) if "[ARCH-12]" in e]
        joined = "\n".join(errs)
        self.assertIn("ConnectionStore.cpp:4", joined, errs)
        self.assertIn("ConnectionStore.cpp:5", joined, errs)
        self.assertIn("ConnectionStore.cpp:6", joined, errs)
        self.assertIn("ConnectionStore.cpp:7", joined, errs)
        self.assertIn("Leaky.cpp:1", joined, errs)
        self.assertIn("Leaky.cpp:2", joined, errs)
        self.assertIn("Leaky.cpp:3", joined, errs)
        self.assertIn("Leaky.cpp:4", joined, errs)
        self.assertNotIn("InstallIdentity.cpp", joined, errs)
        self.assertNotIn("LinuxMachineAnchor.cpp", joined, errs)
        self.assertNotIn("AppModel.cpp", joined, errs)
        self.assertNotIn("WirePayload.cpp", joined, errs)

    def test_arch12_catches_raw_literals_chained_qsettings_concat_and_appmodel_escape(self) -> None:
        root, rpath = self._make_repo(
            {
                "PRIVACY.md": "`deviceId` `install_machine_anchor` `device_id`\n",
                # Raw string literals across all keys + paths + adjacent concat:
                "src/Network/RawBypasses.cpp": (
                    'const char* r1 = R"(install_machine_anchor)";\n'
                    'const char* r2 = u8R"(install_machine_anchor)";\n'
                    'const char* r3 = R"(device_id)";\n'
                    'const char* r4 = R"(/etc/machine-id)";\n'
                    'const char* r5 = R"(/var/lib/dbus/machine-id)";\n'
                    'const char* r6 = R"x(/etc/machine-id)x";\n'
                    'const char* r7 = "install_machine" "_anchor";\n'
                    'const char* r8 = "device" R"(_id)";\n'
                ),
                # Dereferenced / chained / helper QSettings receivers, raw deviceId, std::string:
                "src/repository/QSettingsBypasses.cpp": (
                    '#include <QSettings>\n'
                    '#include <string>\n'
                    'QSettings& cfg();\n'
                    'void bypass(std::shared_ptr<QSettings> s) {\n'
                    '    (void)s->value(R"(deviceId)");\n'
                    '    (void)(*s).value("deviceId");\n'
                    '    (void)makeSettings()->value("deviceId");\n'
                    '    (void)s.get()->value("deviceId");\n'
                    '    cfg().setValue("deviceId", "x");\n'
                    '    const std::string kAlt = "deviceId";\n'
                    '    (void)s->value(\n'
                    '        QStringLiteral("deviceId"));\n'
                    '}\n'
                ),
                # LinuxMachineAnchor referenced in AppModel.cpp outside ofThisPc() (N3):
                "src/app/AppModel.cpp": (
                    '#include "source/system/LinuxMachineAnchor.h"\n'
                    'AppModel::Surroundings AppModel::Surroundings::ofThisPc() {\n'
                    '    Surroundings s;\n'
                    '    s.machineAnchor = std::make_shared<source::system::LinuxMachineAnchor>();\n'
                    '    return s;\n'
                    '}\n'
                    'void AppModel::sneakyHelper() {\n'
                    '    auto bad = std::make_shared<source::system::LinuxMachineAnchor>();\n'
                    '}\n'
                ),
            }
        )
        errs = [e for e in MOD.check_repo(root, rpath) if "[ARCH-12]" in e]
        joined = "\n".join(errs)
        for line in range(1, 9):
            self.assertIn(f"RawBypasses.cpp:{line}", joined, errs)
        for line in (5, 6, 7, 8, 9, 10, 12):
            self.assertIn(f"QSettingsBypasses.cpp:{line}", joined, errs)
        self.assertIn("AppModel.cpp:8", joined, errs)
        self.assertNotIn("AppModel.cpp:1", joined, errs)
        self.assertNotIn("AppModel.cpp:4", joined, errs)

    def test_stale_ratchets_fail_across_all_maps(self) -> None:
        root, rpath = self._make_repo(
            {
                "src/composer/Clean.cpp": "void f() {}\n",
                "src/qml/SmallViewModel.h": "class SmallViewModel {};\n",
            },
            ratchet={
                "allowed_upward_includes": ["src/a -> src/b"],
                "allowed_core_qt_files": ["src/core/Gone.h"],
                "allowed_composer_violations": ["src/composer/Clean.cpp"],
                "allowed_qml_io_files": ["src/qml/Gone.cpp"],
                "allowed_non_ui_tr_counts": {"src/composer/Clean.cpp": 2},
                "allowed_async_raw_this_files": ["src/composer/Clean.cpp"],
                "allowed_module_sccs": ["a <-> b"],
                "file_loc_ratchet": {"src/composer/Clean.cpp": 700},
                "facade_surface_ratchet": {
                    "src/qml/SmallViewModel.h": {"props": 40, "invokables": 50}
                },
            },
        )
        errs = MOD.check_repo(root, rpath)
        self.assertEqual(len([e for e in errs if e.startswith("[RATCHET]")]), 9, errs)


if __name__ == "__main__":
    unittest.main(verbosity=2)
