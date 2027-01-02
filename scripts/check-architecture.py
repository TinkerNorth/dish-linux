#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Unified Round-4 fail-fast architectural, layering & lifetime guard for dish-linux."""
from __future__ import annotations

import json
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
RATCHET_PATH = ROOT / "scripts" / "architecture-ratchet.json"

LAYER_RANK: dict[str, int] = {
    "architecture": 0,
    "core": 1,
    "Models": 2,
    "Util": 2,
    "repository": 3,
    "source": 4,
    "Network": 4,
    "Input": 4,
    "update": 4,
    "composer": 5,
    "app": 6,
    "src_root": 6,
    "UI": 7,
    "qml": 7,
    "main": 8,
}

CAPS = {
    "composer_cpp": 600,
    "composer_h": 300,
    "qml_cpp": 600,
    "qml_h": 300,
    "qml_page": 550,
}
FACADE_PROP_CAP = 25
FACADE_INVOKABLE_CAP = 40

INC_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
QT_HDR_RE = re.compile(r"^(?:Q[A-Z]|Qt[A-Z]|q[a-z]+(?:global|qml|object|string|variant)\.h)")
CORE_QT_TOKEN_RE = re.compile(
    r"\b(QString|QStringList|QStringView|QLatin1String|QLatin1StringView|QLatin1Char"
    r"|QChar|QList|QVector|QHash|QMap|QSet|QByteArray|QVariant|QVariantMap|QVariantList"
    r"|QObject|QJsonDocument|QJsonObject|QJsonValue|QJsonArray|QUrl|QDateTime|QTimer"
    r"|QSettings|QColor|QImage|QScreen|QWindow|qint64|quint64|qsizetype)\b"
)
COMPOSER_BAN_RE = re.compile(
    r"\b(QVariantMap|QVariantList|QVariant|QQml\w*|QQuick\w*|QSG\w*"
    r"|QGuiApplication|QScreen|QWindow|QColor|QNetworkAccessManager"
    r"|QSettings|QProcess|QDBusConnection|Q_PROPERTY|Q_INVOKABLE"
    r"|QT_TR(?:_NOOP|ANSLATE_NOOP))\b"
    r"|\b(?:QObject::)?tr\s*\(|QCoreApplication::translate\s*\(|::socket\s*\("
)
QML_IO_BAN_RE = re.compile(
    r"\b(QSettings|QProcess|QDBusConnection|QNetworkAccessManager"
    r"|QTcpSocket|QUdpSocket|QFutureWatcher)\b|::socket\s*\("
)
TR_RE = re.compile(
    r"\b(?:QObject::)?tr\s*\(|QCoreApplication::translate\s*\(|\bQT_TR(?:_NOOP|ANSLATE_NOOP)\b"
)
ASYNC_CALL_RE = re.compile(
    r"(?:(?:wifi_|moonlight_|http_|parallelProbe_|transport_|prober)\s*->\s*\w+"
    r"|(?:wifi|moonlight|parallelProbe)\(\)\s*->\s*\w+"
    r"|QTimer::singleShot)\s*\("
)
# ARCH-9: where a class declares or defines what hands out the real PC. Any other mention takes it.
REAL_PC = "ofThisPc"
REAL_PC_OFFER_RE = re.compile(
    rf"static\s+[\w:<>]+\s+{REAL_PC}\(\);|^[\w:<>]+\s+[\w:]+::{REAL_PC}\(\)\s*\{{"
)
# ARCH-10: what asks Qt for a proxy, made in src/. A socket to a host in the house has one
# maker, which keeps it off the proxy; these make requests to the internet, which go through one.
LAN_SOCKET = "src/source/net/LanSocket.h"
INTERNET_GATEWAYS = {
    "src/source/controllerdb/ControllerDbGateway.cpp",
    "src/update/HttpGateways.cpp",
}
PROXIED_SOCKET_RE = re.compile(
    r"\b(?:QTcpSocket|QSslSocket|QUdpSocket|QNetworkAccessManager"
    r"|QAbstractSocket|QTcpServer|QSslServer|QWebSocket)\b"
)
_SOCKET_INCLUDE_RE = re.compile(r"^\s*#\s*include\b")
_SOCKET_FWD_DECL_RE = re.compile(r"^\s*class\s+" + PROXIED_SOCKET_RE.pattern + r"\s*;\s*$")
_SOCKET_PTR_REF_SCOPE_RE = re.compile(r"^\s*(?:(?:const\s+)?(?:\*|&)|::)")
_SOCKET_WRAPPER_BEFORE_RE = re.compile(
    r"\b(?:unique_ptr|shared_ptr|QPointer|lanSocket)\s*<\s*(?:const\s+)?$"
)
_SOCKET_WRAPPER_AFTER_RE = re.compile(r"^\s*(?:const\s*)?>")
PROXY_POLICY_RE = re.compile(r"\bQNetworkProxy(?:Factory)?\s*::|\bsetProxy(?:Factory)?\s*\(")
HEX_DIGIT_CHARS = frozenset("0123456789abcdefABCDEF")
RAW_STR_PREFIXES = ("u8", "u", "U", "L")


def _match_raw_string_start(text: str, pos: int) -> tuple[int, str] | None:
    """If text[pos:] begins a C++ raw string literal, return (body_start_index, closing_delim)."""
    n = len(text)
    if text[pos] != "R" or pos + 1 >= n or text[pos + 1] != '"':
        return None
    if pos > 0 and (text[pos - 1].isalnum() or text[pos - 1] == "_"):
        # Allow u8R", uR", UR", LR" prefixes only.
        prefix_ok = False
        for pref in RAW_STR_PREFIXES:
            start = pos - len(pref)
            if start >= 0 and text[start:pos] == pref:
                if start == 0 or not (text[start - 1].isalnum() or text[start - 1] == "_"):
                    prefix_ok = True
                    break
        if not prefix_ok:
            return None
    paren = text.find("(", pos + 2)
    if paren == -1 or paren - (pos + 2) > 16:
        return None
    delim = text[pos + 2 : paren]
    if any(c in delim for c in " \t\r\n()\\"):
        return None
    return paren + 1, f"){delim}\""


def strip_comments_and_strings(text: str) -> list[str]:
    """Replace comments & string/char contents with spaces while preserving exact line count.

    Handles C++14 digit separators (e.g. 4'500, 1'000'000ULL, 0xFF'AA) and C++ raw string
    literals (R"delim(...)delim") so neither can blind downstream regex scanners.
    """
    out: list[str] = []
    i = 0
    n = len(text)
    in_block = False
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if in_block:
            if ch == "*" and nxt == "/":
                out.extend([" ", " "])
                in_block = False
                i += 2
            else:
                out.append("\n" if ch == "\n" else " ")
                i += 1
            continue

        if ch == "/" and nxt == "*":
            out.extend([" ", " "])
            in_block = True
            i += 2
            continue
        if ch == "/" and nxt == "/":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
            continue

        raw_info = _match_raw_string_start(text, i)
        if raw_info is not None:
            body_start, closing = raw_info
            out.append('"')
            for _ in range(i + 1, body_start):
                out.append(" ")
            i = body_start
            end_pos = text.find(closing, i)
            if end_pos == -1:
                end_pos = n
                close_len = 0
            else:
                close_len = len(closing)
            while i < end_pos:
                out.append("\n" if text[i] == "\n" else " ")
                i += 1
            if close_len > 0:
                for _ in range(close_len - 1):
                    out.append(" ")
                out.append('"')
                i += close_len
            continue

        if ch == "'" and i > 0 and i + 1 < n:
            if text[i - 1] in HEX_DIGIT_CHARS and text[i + 1] in HEX_DIGIT_CHARS:
                out.append(ch)
                i += 1
                continue

        if ch in ('"', "'"):
            quote = ch
            out.append(quote)
            i += 1
            while i < n and text[i] != quote:
                if text[i] == "\\" and i + 1 < n:
                    out.append(" ")
                    out.append("\n" if text[i + 1] == "\n" else " ")
                    i += 2
                else:
                    out.append("\n" if text[i] == "\n" else " ")
                    i += 1
            if i < n:
                out.append(quote)
                i += 1
            continue

        out.append(ch)
        i += 1
    return "".join(out).splitlines()


def layer_of(rel: str) -> str:
    if rel == "src/main.cpp":
        return "main"
    parts = rel.split("/")
    return "src_root" if len(parts) == 2 else parts[1]


def is_qml_facade_file(rel: str) -> bool:
    p = Path(rel)
    if layer_of(rel) != "qml" or p.suffix not in {".h", ".cpp"}:
        return False
    return p.stem.endswith("ViewModel") or p.stem.endswith("Controller")


def default_loc_cap(rel: str) -> int | None:
    p = Path(rel)
    lay = layer_of(rel)
    if lay == "composer" and p.suffix == ".cpp":
        return CAPS["composer_cpp"]
    if lay == "composer" and p.suffix == ".h":
        return CAPS["composer_h"]
    if is_qml_facade_file(rel) and p.suffix == ".cpp":
        return CAPS["qml_cpp"]
    if is_qml_facade_file(rel) and p.suffix == ".h":
        return CAPS["qml_h"]
    if lay == "qml" and p.suffix == ".qml" and "/kit/" not in rel:
        return CAPS["qml_page"]
    return None


def _extract_balanced_call_args(code: str, open_paren_idx: int) -> str | None:
    """Return the substring inside (...) starting at open_paren_idx, or None if unbalanced."""
    depth = 0
    for idx in range(open_paren_idx, len(code)):
        ch = code[idx]
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth == 0:
                return code[open_paren_idx + 1 : idx]
    return None


def _split_top_level_commas(text: str) -> list[str]:
    """Split text on commas outside nested (), [], {}, and <>."""
    parts: list[str] = []
    depth_paren = depth_brack = depth_brace = depth_angle = 0
    start = 0
    for i, ch in enumerate(text):
        if ch == "(":
            depth_paren += 1
        elif ch == ")":
            depth_paren = max(0, depth_paren - 1)
        elif ch == "[":
            depth_brack += 1
        elif ch == "]":
            depth_brack = max(0, depth_brack - 1)
        elif ch == "{":
            depth_brace += 1
        elif ch == "}":
            depth_brace = max(0, depth_brace - 1)
        elif ch == "<":
            depth_angle += 1
        elif ch == ">":
            depth_angle = max(0, depth_angle - 1)
        elif ch == "," and (depth_paren | depth_brack | depth_brace | depth_angle) == 0:
            parts.append(text[start:i].strip())
            start = i + 1
    tail = text[start:].strip()
    if tail:
        parts.append(tail)
    return parts


def _capture_list_has_raw_this_or_default(capture_text: str) -> bool:
    """Return True if a lambda capture list captures raw `this`, `*this`, `=`, or `&`."""
    for item in _split_top_level_commas(capture_text):
        tok = item.strip()
        if not tok:
            continue
        if tok in ("this", "*this", "=", "&"):
            return True
    return False


def _arg_contains_unsafe_lambda(arg: str) -> bool:
    """Inspect a single call argument for a C++ lambda capturing raw this / = / &."""
    # Match `[captures]` followed eventually by `(` or `{` (lambda introducer), avoiding array indexing.
    i = 0
    n = len(arg)
    while i < n:
        if arg[i] == "[":
            # Skip array subscripts (preceded by identifier, `)`, or `]`).
            prev_idx = i - 1
            while prev_idx >= 0 and arg[prev_idx].isspace():
                prev_idx -= 1
            if prev_idx >= 0 and (arg[prev_idx].isalnum() or arg[prev_idx] in "_)]"):
                i += 1
                continue
            # Find matching `]`.
            depth = 1
            j = i + 1
            while j < n and depth > 0:
                if arg[j] == "[":
                    depth += 1
                elif arg[j] == "]":
                    depth -= 1
                j += 1
            if depth == 0:
                capture_body = arg[i + 1 : j - 1]
                k = j
                while k < n and arg[k].isspace():
                    k += 1
                if k < n and arg[k] in "({":
                    if _capture_list_has_raw_this_or_default(capture_body):
                        return True
                i = j
                continue
        i += 1
    return False


def find_async_raw_this_lines(code_lines: list[str]) -> list[int]:
    """Return 1-based line numbers of async calls carrying raw [this]/[=]/[&] lambdas."""
    joined = "\n".join(code_lines)
    bad_lines: list[int] = []
    for match in ASYNC_CALL_RE.finditer(joined):
        open_paren = match.end() - 1
        args_text = _extract_balanced_call_args(joined, open_paren)
        if args_text is None:
            continue
        call_name = match.group(0)
        args = _split_top_level_commas(args_text)
        # Qt's 3+ arg QTimer::singleShot(delay, receiver, callable) is receiver-scoped.
        if call_name.startswith("QTimer::singleShot") and len(args) >= 3:
            receiver = args[1].strip()
            if receiver and not receiver.startswith("["):
                continue
        if any(_arg_contains_unsafe_lambda(arg) for arg in args):
            lineno = joined.count("\n", 0, match.start()) + 1
            bad_lines.append(lineno)
    return bad_lines


def tarjan_sccs(graph: dict[str, set[str]]) -> list[list[str]]:
    index = 0
    stack: list[str] = []
    on_stack: set[str] = set()
    indices: dict[str, int] = {}
    lowlink: dict[str, int] = {}
    sccs: list[list[str]] = []

    def strongconnect(v: str) -> None:
        nonlocal index
        indices[v] = lowlink[v] = index
        index += 1
        stack.append(v)
        on_stack.add(v)
        for w in sorted(graph.get(v, ())):
            if w not in indices:
                strongconnect(w)
                lowlink[v] = min(lowlink[v], lowlink[w])
            elif w in on_stack:
                lowlink[v] = min(lowlink[v], indices[w])
        if lowlink[v] == indices[v]:
            comp: list[str] = []
            while True:
                w = stack.pop()
                on_stack.remove(w)
                comp.append(w)
                if w == v:
                    break
            if len(comp) > 1:
                sccs.append(sorted(comp))

    for node in sorted(graph):
        if node not in indices:
            strongconnect(node)
    return sccs


def takers_of_the_real_pc(root: Path) -> list[str]:
    """ARCH-9: only main() takes the PC it runs on; a test or a tool brings stand-ins."""
    errors: list[str] = []
    for folder in ("src", "tests", "tools"):
        base = root / folder
        if not base.exists():
            continue
        for p in sorted(base.rglob("*")):
            if not p.is_file():
                continue
            rel = str(p.relative_to(root)).replace("\\", "/")
            if p.suffix not in {".h", ".hpp", ".cpp", ".c"} or rel == "src/main.cpp":
                continue
            text = p.read_text("utf-8", errors="replace")
            if REAL_PC not in text:
                continue
            for lineno, code in enumerate(strip_comments_and_strings(text), 1):
                if REAL_PC in code and not REAL_PC_OFFER_RE.search(code):
                    errors.append(f"[ARCH-9] {rel}:{lineno}: {REAL_PC}() is for src/main.cpp alone")
    return errors


def _disallowed_socket_mentions(code: str) -> list[str]:
    """Return every Qt socket/network type on `code` not in a non-constructing allowlisted position."""
    if _SOCKET_INCLUDE_RE.match(code) or _SOCKET_FWD_DECL_RE.match(code):
        return []
    disallowed: list[str] = []
    for match in PROXIED_SOCKET_RE.finditer(code):
        before = code[: match.start()]
        after = code[match.end() :]
        if _SOCKET_PTR_REF_SCOPE_RE.match(after):
            continue
        if _SOCKET_WRAPPER_BEFORE_RE.search(before) and _SOCKET_WRAPPER_AFTER_RE.match(after):
            continue
        disallowed.append(match.group(0))
    return disallowed


def makers_of_proxied_sockets(root: Path) -> list[str]:
    """ARCH-10: a socket to a host in the house comes from lanSocket(), a request to the internet
    from a named gateway, and nobody else says a word about proxies."""
    errors: list[str] = []
    unused = {g for g in INTERNET_GATEWAYS if (root / g).exists()}
    for p in sorted((root / "src").rglob("*")):
        if not p.is_file():
            continue
        rel = str(p.relative_to(root)).replace("\\", "/")
        if p.suffix not in {".h", ".hpp", ".cpp", ".c"} or rel == LAN_SOCKET:
            continue
        for lineno, code in enumerate(
            strip_comments_and_strings(p.read_text("utf-8", errors="replace")), 1
        ):
            disallowed = _disallowed_socket_mentions(code)
            if disallowed:
                if rel in INTERNET_GATEWAYS and all(
                    t == "QNetworkAccessManager" for t in disallowed
                ):
                    unused.discard(rel)
                else:
                    errors.append(
                        f"[ARCH-10] {rel}:{lineno}: a socket Qt would look for a proxy for; "
                        f"make it with lanSocket<...>() ({LAN_SOCKET})"
                    )
            if PROXY_POLICY_RE.search(code):
                errors.append(f"[ARCH-10] {rel}:{lineno}: the proxy policy is {LAN_SOCKET}'s alone")
    for gateway in sorted(unused):
        errors.append(
            f"[RATCHET] Remove gateway that makes no request from INTERNET_GATEWAYS: {gateway}"
        )
    return errors


def check_repo(root: Path = ROOT, ratchet_path: Path | None = None) -> list[str]:
    src = root / "src"
    if ratchet_path is None:
        ratchet_path = root / "scripts" / "architecture-ratchet.json"
    ratchet = json.loads(ratchet_path.read_text("utf-8")) if ratchet_path.exists() else {}

    allow_edges: set[str] = set(ratchet.get("allowed_upward_includes", []))
    allow_core_qt: set[str] = set(ratchet.get("allowed_core_qt_files", []))
    allow_composer: set[str] = set(ratchet.get("allowed_composer_violations", []))
    allow_qml_io: set[str] = set(ratchet.get("allowed_qml_io_files", []))
    allow_non_ui_tr: dict[str, int] = dict(ratchet.get("allowed_non_ui_tr_counts", {}))
    allow_raw_this: set[str] = set(ratchet.get("allowed_async_raw_this_files", []))
    allow_sccs: set[str] = set(ratchet.get("allowed_module_sccs", []))
    loc_caps: dict[str, int] = dict(ratchet.get("file_loc_ratchet", {}))
    facade_caps: dict[str, dict[str, int]] = dict(ratchet.get("facade_surface_ratchet", {}))
    exempt_loc: set[str] = set(
        ratchet.get(
            "exempt_loc_files",
            ["src/UI/DishTokens.h", "src/qml/kit/KitGallery.qml"],
        )
    )

    errors: list[str] = []
    seen_edges: set[str] = set()
    seen_core_qt: set[str] = set()
    seen_composer: set[str] = set()
    seen_qml_io: set[str] = set()
    seen_raw_this: set[str] = set()
    seen_tr_counts: dict[str, int] = {}
    seen_loc_files: dict[str, int] = {}
    seen_facade_counts: dict[str, tuple[int, int]] = {}
    unknown_layers_reported: set[str] = set()
    module_graph: dict[str, set[str]] = defaultdict(set)

    src_index = {
        str(p.relative_to(src)).replace("\\", "/"): p
        for p in src.rglob("*")
        if p.is_file() and p.suffix in {".h", ".hpp", ".cpp", ".c"}
    }

    for p in sorted(src.rglob("*")):
        if not p.is_file() or p.suffix not in {".h", ".hpp", ".cpp", ".c", ".qml"}:
            continue
        rel = str(p.relative_to(root)).replace("\\", "/")
        lay = layer_of(rel)
        if lay not in LAYER_RANK:
            if lay not in unknown_layers_reported:
                unknown_layers_reported.add(lay)
                errors.append(
                    f"[ARCH-4] {rel}: unknown src/ layer directory '{lay}' (add to LAYER_RANK or move file)"
                )
            continue

        raw_text = p.read_text("utf-8", errors="replace")
        raw_lines = raw_text.splitlines()
        code_lines = strip_comments_and_strings(raw_text)
        loc = len(raw_lines)
        seen_loc_files[rel] = loc

        # ARCH-8: File LOC ceilings & shrink-only ratchet
        if rel not in exempt_loc:
            if rel in loc_caps:
                if loc > loc_caps[rel]:
                    errors.append(f"[ARCH-8] {rel} grew to {loc} LOC (ratchet cap {loc_caps[rel]})")
            else:
                cap = default_loc_cap(rel)
                if cap is not None and loc > cap:
                    errors.append(f"[ARCH-8] {rel} is {loc} LOC (max {cap})")

        if p.suffix == ".qml":
            continue

        joined_code = "\n".join(code_lines)

        # ARCH-8b: QML facade Q_PROPERTY / Q_INVOKABLE ceilings
        if is_qml_facade_file(rel) and p.suffix == ".h":
            n_props = len(re.findall(r"\bQ_PROPERTY\s*\(", joined_code))
            n_invs = len(re.findall(r"\bQ_INVOKABLE\b", joined_code))
            seen_facade_counts[rel] = (n_props, n_invs)
            pcap = facade_caps.get(rel, {}).get("props", FACADE_PROP_CAP)
            icap = facade_caps.get(rel, {}).get("invokables", FACADE_INVOKABLE_CAP)
            if n_props > pcap or n_invs > icap:
                errors.append(
                    f"[ARCH-8] {rel}: {n_props} Q_PROPERTY (cap {pcap}), "
                    f"{n_invs} Q_INVOKABLE (cap {icap})"
                )

        # ARCH-7: Non-UI tr() / translate() count ratchet
        is_ui_l10n_edge = (lay == "qml") or rel.startswith("src/UI/DesktopShellCopy.")
        if not is_ui_l10n_edge:
            tr_count = len(TR_RE.findall(joined_code))
            seen_tr_counts[rel] = tr_count
            tr_cap = allow_non_ui_tr.get(rel, 0)
            if tr_count > tr_cap:
                errors.append(
                    f"[ARCH-7] {rel}: {tr_count} tr()/translate() calls outside UI edge (cap {tr_cap})"
                )

        # ARCH-5: Raw [this] / [=] / [&] capture in async calls inside composer/ & qml/
        if lay in ("composer", "qml"):
            for bad_line in find_async_raw_this_lines(code_lines):
                seen_raw_this.add(rel)
                if rel not in allow_raw_this:
                    errors.append(
                        f"[ARCH-5] {rel}:{bad_line}: raw [this]/[=]/[&] capture in async callback "
                        "(use QPointer or receiver-scoped overload)"
                    )

        src_stem = str(p.relative_to(src).with_suffix("")).replace("\\", "/")

        for lineno, (raw, code) in enumerate(zip(raw_lines, code_lines), 1):
            if lay == "composer":
                m = COMPOSER_BAN_RE.search(code)
                if m:
                    seen_composer.add(rel)
                    if rel not in allow_composer:
                        errors.append(
                            f"[ARCH-1] {rel}:{lineno}: forbidden symbol '{m.group(0)}' in composer/"
                        )
            if lay == "qml":
                m = QML_IO_BAN_RE.search(code)
                if m:
                    seen_qml_io.add(rel)
                    if rel not in allow_qml_io:
                        errors.append(
                            f"[ARCH-6] {rel}:{lineno}: forbidden OS/persistence API "
                            f"'{m.group(0)}' in src/qml/"
                        )
            if lay in ("core", "architecture"):
                qm = CORE_QT_TOKEN_RE.search(code)
                if qm:
                    seen_core_qt.add(rel)
                    if rel not in allow_core_qt:
                        errors.append(
                            f"[ARCH-2] {rel}:{lineno}: Qt type token '{qm.group(0)}' "
                            f"forbidden in {lay}/"
                        )

            im = INC_RE.match(raw)
            if not im:
                continue
            delim, tgt = im.group(1), im.group(2)

            if lay in ("core", "architecture") and QT_HDR_RE.match(tgt):
                seen_core_qt.add(rel)
                if rel not in allow_core_qt:
                    errors.append(f"[ARCH-2] {rel}:{lineno}: Qt header <{tgt}> forbidden in {lay}/")

            if lay not in ("qml", "main") and (
                tgt.startswith("qml/") or tgt.startswith(("QtQuick", "QtQml"))
            ):
                errors.append(
                    f"[ARCH-3] {rel}:{lineno}: forbidden QML include '{tgt}' outside src/qml/"
                )

            if delim == '"':
                resolved = tgt if tgt in src_index else None
                if resolved is None:
                    cand = (p.parent / tgt).resolve()
                    try:
                        r = str(cand.relative_to(src.resolve())).replace("\\", "/")
                        if r in src_index:
                            resolved = r
                    except ValueError:
                        pass
                if resolved:
                    tgt_stem = str(Path(resolved).with_suffix("")).replace("\\", "/")
                    if tgt_stem != src_stem:
                        module_graph[src_stem].add(tgt_stem)
                    tlay = layer_of("src/" + resolved)
                    if lay in ("core", "architecture") and tlay not in ("core", "architecture"):
                        edge = f"{rel} -> src/{resolved}"
                        seen_edges.add(edge)
                        if edge not in allow_edges:
                            errors.append(
                                f"[ARCH-2] {rel}:{lineno}: non-core include '{tgt}' "
                                f"forbidden in {lay}/"
                            )
                        continue
                    if tlay not in LAYER_RANK:
                        errors.append(
                            f"[ARCH-4] {rel}:{lineno}: include targets unknown layer '{tlay}'"
                        )
                    elif LAYER_RANK[lay] < LAYER_RANK[tlay]:
                        edge = f"{rel} -> src/{resolved}"
                        seen_edges.add(edge)
                        if edge not in allow_edges:
                            errors.append(
                                f"[ARCH-4] {rel}:{lineno}: upward include [{lay} -> {tlay}] ({edge})"
                            )

    errors.extend(takers_of_the_real_pc(root))
    errors.extend(makers_of_proxied_sockets(root))

    # ARCH-4b: Module-level SCC cycle check
    seen_sccs: set[str] = set()
    for comp in tarjan_sccs(module_graph):
        key = " <-> ".join(comp)
        seen_sccs.add(key)
        if key not in allow_sccs:
            errors.append(f"[ARCH-4] module include cycle detected: {key}")

    # Monotonic stale-ratchet checks across ALL ratchet maps
    for stale in sorted(allow_edges - seen_edges):
        errors.append(f"[RATCHET] Remove resolved upward include from ratchet: {stale}")
    for stale in sorted(allow_core_qt - seen_core_qt):
        errors.append(f"[RATCHET] Remove Qt-free core file from ratchet: {stale}")
    for stale in sorted(allow_composer - seen_composer):
        errors.append(f"[RATCHET] Remove purified composer file from ratchet: {stale}")
    for stale in sorted(allow_qml_io - seen_qml_io):
        errors.append(f"[RATCHET] Remove purified QML IO file from ratchet: {stale}")
    for stale in sorted(allow_raw_this - seen_raw_this):
        errors.append(f"[RATCHET] Remove fixed async callback file from ratchet: {stale}")
    for stale in sorted(allow_sccs - seen_sccs):
        errors.append(f"[RATCHET] Remove broken cycle from ratchet: {stale}")

    for rel, cap in sorted(allow_non_ui_tr.items()):
        actual = seen_tr_counts.get(rel, 0)
        if actual == 0 or actual < cap:
            errors.append(
                f"[RATCHET] Tighten/remove allowed_non_ui_tr_counts for {rel}: "
                f"actual={actual}, cap={cap}"
            )
    for rel, cap in sorted(loc_caps.items()):
        if rel not in seen_loc_files:
            errors.append(f"[RATCHET] Remove deleted file from file_loc_ratchet: {rel}")
        else:
            dcap = default_loc_cap(rel)
            if dcap is not None and seen_loc_files[rel] <= dcap:
                errors.append(
                    f"[RATCHET] Remove {rel} from file_loc_ratchet "
                    f"(LOC {seen_loc_files[rel]} <= default cap {dcap})"
                )
    for rel, limits in sorted(facade_caps.items()):
        if rel not in seen_facade_counts:
            errors.append(f"[RATCHET] Remove deleted/non-facade from facade_surface_ratchet: {rel}")
        else:
            n_props, n_invs = seen_facade_counts[rel]
            if n_props <= FACADE_PROP_CAP and n_invs <= FACADE_INVOKABLE_CAP:
                errors.append(
                    f"[RATCHET] Remove {rel} from facade_surface_ratchet "
                    f"({n_props} props / {n_invs} invokables within default caps)"
                )

    return errors


def main() -> int:
    errors = check_repo(ROOT, RATCHET_PATH)
    if errors:
        for err in errors:
            print(err, file=sys.stderr)
        print(f"\ncheck-architecture: FAILED ({len(errors)} violation(s)).", file=sys.stderr)
        return 1
    print("check-architecture: OK (0 architectural violations).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
