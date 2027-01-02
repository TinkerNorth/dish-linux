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
# ARCH-11: every persisted QSettings key in src/ must be documented as a backtick-quoted token
# in PRIVACY.md. These two files only read external KDE `kdeglobals` via QSettings::value().
EXTERNAL_SETTINGS_READERS = {
    "src/source/system/DesktopPortalSettings.cpp",
    "src/UI/Theme.cpp",
}
_PRIVACY_CODE_TOKEN_RE = re.compile(r"`([^`\n]+)`")
_STR_CONST_EQ_RE = re.compile(
    r"\b(?:(?:inline\s+|static\s+|constexpr\s+)+(?:const\s+)?"
    r"(?:char\s*\*|char\s+const\s*\*|std::string_view|QStringView|QLatin1StringView|QLatin1String|QString)"
    r"|(?:const\s+char\s*\*|char\s+const\s*\*))\s+([A-Za-z_]\w*)\s*"
    r"(?:=\s*(?:QStringLiteral|QLatin1String(?:View)?|QStringView|std::string_view)?\s*\(?\s*|\{\s*|\(\s*)"
    r'(?:u8|u|U|L)?"([^"\\]*(?:\\.[^"\\]*)*)"'
)
_CHAR_ARR_CONST_RE = re.compile(
    r'\b(?:constexpr|const)\s+(?:const\s+)?char\s+([A-Za-z_]\w*)\s*\[\s*\d*\s*\]\s*=\s*"([^"\\]*(?:\\.[^"\\]*)*)"'
)
_QSETTINGS_VAR_RE = re.compile(
    r"\bQSettings(?:\s+const|\s*[*&])*\s+([A-Za-z_]\w*)"
    r"|\b(?:unique_ptr|shared_ptr)\s*<\s*(?:const\s+)?QSettings\s*>\s+([A-Za-z_]\w*)"
    r"|\b(?:const\s+)?auto(?:\s*[*&])?\s+([A-Za-z_]\w*)\s*=\s*(?:[\w:]*::)?makeSettings\s*\("
)
_QSETTINGS_TEMP_CALL_RE = re.compile(
    r"\bQSettings\s*\([^;{}]*?\)\s*\.\s*(setValue|value|remove|contains|beginGroup)\s*\("
)
_STR_LITERAL_RE = re.compile(r'(?:u8|u|U|L)?"([^"\\]*(?:\\.[^"\\]*)*)"')
_IDENT_RE = re.compile(r"\b(?:[A-Za-z_]\w*::)*([A-Za-z_]\w*)\b")
_PLACEHOLDER_SUFFIX_RE = re.compile(r"%[0-9]+.*$")
_QT_STR_WRAPPERS = frozenset(
    {
        "QString",
        "QStringLiteral",
        "QLatin1String",
        "QLatin1StringView",
        "QStringView",
        "QByteArray",
        "fromLatin1",
        "fromUtf8",
        "fromStdString",
        "arg",
        "toString",
        "c_str",
        "data",
        "size",
        "const",
        "static_cast",
        "true",
        "false",
        "nullptr",
    }
)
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


def strip_comments_only(text: str) -> str:
    """Replace C/C++ comments with spaces while preserving strings and exact line count."""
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
            end_pos = text.find(closing, body_start)
            end_idx = n if end_pos == -1 else end_pos + len(closing)
            out.append(text[i:end_idx])
            i = end_idx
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
                    out.append(text[i : i + 2])
                    i += 2
                else:
                    out.append(text[i])
                    i += 1
            if i < n:
                out.append(quote)
                i += 1
            continue

        out.append(ch)
        i += 1
    return "".join(out)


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


def _normalize_settings_key(raw: str) -> str:
    """Normalize a string literal / constant into a canonical settings key or prefix."""
    cleaned = _PLACEHOLDER_SUFFIX_RE.sub("", raw).strip()
    if not cleaned or cleaned in ("/", ":"):
        return ""
    return cleaned


def _is_documented_settings_key(key: str, doc_tokens: set[str]) -> bool:
    """True iff `key` is documented as a backtick-quoted token in PRIVACY.md."""
    if key in doc_tokens:
        return True
    if key.endswith((":", "/")):
        klen = len(key)
        return any(tok.startswith(key) and len(tok) > klen and tok[klen] == "<" for tok in doc_tokens)
    return False


def _extract_balanced_brace_body(code: str, open_brace_idx: int) -> str | None:
    """Return substring inside {...} starting at open_brace_idx, or None if unbalanced."""
    depth = 0
    for idx in range(open_brace_idx, len(code)):
        ch = code[idx]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return code[open_brace_idx + 1 : idx]
    return None


def _extract_keys_from_expr(
    expr: str,
    local_consts: dict[str, str],
    global_consts: dict[str, str],
    local_helpers: dict[str, str],
    file_code: str,
    depth: int = 0,
) -> set[str]:
    """Extract persisted QSettings keys referenced by a key argument expression."""
    keys: set[str] = set()
    for m in _STR_LITERAL_RE.finditer(expr):
        norm = _normalize_settings_key(m.group(1))
        if norm:
            keys.add(norm)

    for m in _IDENT_RE.finditer(expr):
        ident = m.group(1)
        if ident in _QT_STR_WRAPPERS:
            continue
        if ident in local_consts:
            norm = _normalize_settings_key(local_consts[ident])
            if norm:
                keys.add(norm)
            continue
        if ident in global_consts:
            norm = _normalize_settings_key(global_consts[ident])
            if norm:
                keys.add(norm)
            continue
        if depth >= 2:
            continue
        # Follow local helper function (e.g. `favoritesKeyFor(id)`, `keyFor(id)`).
        if ident in local_helpers:
            keys.update(
                _extract_keys_from_expr(
                    local_helpers[ident], local_consts, global_consts, local_helpers, file_code, depth + 1
                )
            )
            continue
        # Follow local variable initializer (e.g. `const QString key = ...;`).
        var_init_re = re.compile(
            rf"\b(?:const\s+)?(?:QString|QLatin1String(?:View)?|auto)\s+{re.escape(ident)}\s*=\s*([^;]+);"
        )
        for vm in var_init_re.finditer(file_code):
            keys.update(
                _extract_keys_from_expr(
                    vm.group(1), local_consts, global_consts, local_helpers, file_code, depth + 1
                )
            )
    return keys


def _find_local_key_helpers(file_code: str) -> dict[str, str]:
    """Map helper functions returning QString/QLatin1String in `file_code` to their body text."""
    helpers: dict[str, str] = {}
    fn_re = re.compile(
        r"\b(?:QString|QLatin1String(?:View)?)\s+(?:[A-Za-z_]\w*::)*([A-Za-z_]\w*)\s*\([^;{}]*\)\s*(?:const\s*)?\{"
    )
    for m in fn_re.finditer(file_code):
        body = _extract_balanced_brace_body(file_code, m.end() - 1)
        if body is not None:
            helpers[m.group(1)] = body
    return helpers


def _find_enclosing_param_keys(
    file_code: str,
    call_pos: int,
    param_ident: str,
    local_consts: dict[str, str],
    global_consts: dict[str, str],
    local_helpers: dict[str, str],
) -> set[str]:
    """If `param_ident` is a parameter of an enclosing function, resolve arguments passed to it."""
    keys: set[str] = set()
    # Walk backwards to find enclosing function signature containing `param_ident`.
    sig_re = re.compile(r"\b([A-Za-z_]\w*)\s*\(([^()]*)\)\s*(?:const\s*)?\{")
    enclosing_name: str | None = None
    param_idx = -1
    for m in sig_re.finditer(file_code, 0, call_pos):
        body = _extract_balanced_brace_body(file_code, m.end() - 1)
        if body is None:
            continue
        body_end = m.end() + len(body)
        if m.end() - 1 < call_pos <= body_end:
            params = _split_top_level_commas(m.group(2))
            for idx, pdecl in enumerate(params):
                if re.search(rf"\b{re.escape(param_ident)}\b", pdecl):
                    enclosing_name = m.group(1)
                    param_idx = idx
                    break
    if enclosing_name is None or param_idx < 0:
        return keys
    call_re = re.compile(rf"\b{re.escape(enclosing_name)}\s*\(")
    for cm in call_re.finditer(file_code):
        args_text = _extract_balanced_call_args(file_code, cm.end() - 1)
        if args_text is None:
            continue
        # Skip the function definition header itself.
        after = file_code[cm.end() + len(args_text) :].lstrip()
        if after.startswith("{") or after.startswith("const"):
            continue
        args = _split_top_level_commas(args_text)
        if param_idx < len(args):
            keys.update(
                _extract_keys_from_expr(
                    args[param_idx], local_consts, global_consts, local_helpers, file_code, 1
                )
            )
    return keys


def discover_settings_keys(root: Path) -> list[tuple[str, int, str]]:
    """Return every (rel, lineno, key) persisted via QSettings in src/."""
    src = root / "src"
    if not src.exists():
        return []

    # Pass 1: collect comment-stripped text and string constants across src/.
    # Only header-declared constants enter `global_consts` so file-local variables never leak.
    stripped_by_rel: dict[str, str] = {}
    file_consts: dict[str, dict[str, str]] = {}
    global_consts: dict[str, str] = {}
    for p in sorted(src.rglob("*")):
        if not p.is_file() or p.suffix not in {".h", ".hpp", ".cpp", ".c"}:
            continue
        rel = str(p.relative_to(root)).replace("\\", "/")
        stripped = strip_comments_only(p.read_text("utf-8", errors="replace"))
        stripped_by_rel[rel] = stripped
        consts: dict[str, str] = {}
        for m in _STR_CONST_EQ_RE.finditer(stripped):
            consts[m.group(1)] = m.group(2)
        for m in _CHAR_ARR_CONST_RE.finditer(stripped):
            consts[m.group(1)] = m.group(2)
        file_consts[rel] = consts
        if p.suffix in {".h", ".hpp"}:
            for name, val in consts.items():
                global_consts.setdefault(name, val)

    discovered: list[tuple[str, int, str]] = []
    seen: set[tuple[str, int, str]] = set()

    def record(rel: str, lineno: int, key: str) -> None:
        if not key:
            return
        sig = (rel, lineno, key)
        if sig not in seen:
            seen.add(sig)
            discovered.append(sig)

    # Pass 2a: every constant declared in src/repository/SettingsKeys.h is a settings key.
    settings_keys_rel = "src/repository/SettingsKeys.h"
    if settings_keys_rel in stripped_by_rel:
        code = stripped_by_rel[settings_keys_rel]
        for pattern in (_STR_CONST_EQ_RE, _CHAR_ARR_CONST_RE):
            for m in pattern.finditer(code):
                lineno = code.count("\n", 0, m.start()) + 1
                record(settings_keys_rel, lineno, _normalize_settings_key(m.group(2)))

    # Pass 2b: scan every QSettings callsite across ALL of src/.
    for rel, code in sorted(stripped_by_rel.items()):
        if "QSettings" not in code and "makeSettings" not in code:
            continue

        # Merge sibling header constants/helpers/QSettings members if this is a .cpp file.
        local_consts = dict(file_consts.get(rel, {}))
        local_helpers = _find_local_key_helpers(code)
        hdr_code = ""
        if rel.endswith(".cpp"):
            hdr_rel = rel[:-4] + ".h"
            if hdr_rel in file_consts:
                hdr_code = stripped_by_rel[hdr_rel]
                for k, v in file_consts[hdr_rel].items():
                    local_consts.setdefault(k, v)
                for k, v in _find_local_key_helpers(hdr_code).items():
                    local_helpers.setdefault(k, v)

        qsettings_vars: set[str] = set()
        for scan_src in (code, hdr_code):
            if not scan_src:
                continue
            for vm in _QSETTINGS_VAR_RE.finditer(scan_src):
                var = vm.group(1) or vm.group(2) or vm.group(3)
                if var:
                    qsettings_vars.add(var)

        # Track constructor-injected key members (e.g. `AudioPreferenceRepository(QString listKey)`).
        ctor_member_params: dict[str, tuple[str, int]] = {}
        ctor_re = re.compile(
            r"\b([A-Za-z_]\w*)::\1\s*\(([^()]*)\)\s*:\s*([^{]+)\{"
        )
        for cm in ctor_re.finditer(code):
            cls_name, params_str, init_list = cm.group(1), cm.group(2), cm.group(3)
            params = _split_top_level_commas(params_str)
            param_pos: dict[str, int] = {}
            for idx, pdecl in enumerate(params):
                pnames = _IDENT_RE.findall(pdecl.split("=")[0])
                if pnames:
                    param_pos[pnames[-1]] = idx
            for im in re.finditer(r"\b([A-Za-z_]\w*_)\s*\(\s*(?:std::move\s*\(\s*)?([A-Za-z_]\w*)", init_list):
                member_name, arg_name = im.group(1), im.group(2)
                if arg_name in param_pos:
                    ctor_member_params[member_name] = (cls_name, param_pos[arg_name])

        calls: list[tuple[int, str, int]] = []
        if qsettings_vars:
            var_alt = "|".join(re.escape(v) for v in sorted(qsettings_vars))
            var_call_re = re.compile(
                rf"\b(?:{var_alt})\s*(?:\.|->)\s*(setValue|value|remove|contains|beginGroup)\s*\("
            )
            for cm in var_call_re.finditer(code):
                calls.append((cm.start(), cm.group(1), cm.end() - 1))
        for cm in _QSETTINGS_TEMP_CALL_RE.finditer(code):
            calls.append((cm.start(), cm.group(1), cm.end() - 1))

        for pos, method, open_paren in sorted(calls):
            if rel in EXTERNAL_SETTINGS_READERS and method == "value":
                continue
            args_text = _extract_balanced_call_args(code, open_paren)
            if args_text is None:
                continue
            args = _split_top_level_commas(args_text)
            if not args:
                continue
            arg0 = args[0]
            lineno = code.count("\n", 0, pos) + 1
            keys = _extract_keys_from_expr(
                arg0, local_consts, global_consts, local_helpers, code, 0
            )
            # If arg0 references an enclosing helper parameter (e.g. `listKey` or
            # `QLatin1String(key)`), follow callers of that helper in the same file.
            if not keys:
                for im in _IDENT_RE.finditer(arg0):
                    ident = im.group(1)
                    if ident not in _QT_STR_WRAPPERS:
                        keys.update(
                            _find_enclosing_param_keys(
                                code, pos, ident, local_consts, global_consts, local_helpers
                            )
                        )
            # If a resolved caller passed a constructor-injected key member (e.g. `listKey_`),
            # resolve every constructor invocation of that class across src/.
            if not keys and ctor_member_params:
                member_refs = set(_IDENT_RE.findall(arg0))
                # Also check if a helper parameter in `arg0` was passed a member like `listKey_`.
                for im in _IDENT_RE.finditer(arg0):
                    ident = im.group(1)
                    if ident in _QT_STR_WRAPPERS:
                        continue
                    for mname in ctor_member_params:
                        if mname in code and re.search(rf"\b{re.escape(mname)}\b", code):
                            member_refs.add(mname)
                for mname in sorted(member_refs & ctor_member_params.keys()):
                    cls_name, pidx = ctor_member_params[mname]
                    ctor_call_re = re.compile(
                        rf"\b{re.escape(cls_name)}(?:\s*>)?\s*(?:[A-Za-z_]\w*\s*)?([({{])"
                    )
                    for orel, ocode in stripped_by_rel.items():
                        if cls_name not in ocode:
                            continue
                        oconsts = file_consts.get(orel, {})
                        ohelpers = _find_local_key_helpers(ocode)
                        for ocm in ctor_call_re.finditer(ocode):
                            # Skip class/ctor declarations and definitions.
                            before = ocode[max(0, ocm.start() - len(cls_name) - 12) : ocm.start()]
                            if f"{cls_name}::" in before or "explicit" in before or "class " in before:
                                continue
                            delim = ocm.group(1)
                            oargs_text = (
                                _extract_balanced_call_args(ocode, ocm.end() - 1)
                                if delim == "("
                                else _extract_balanced_brace_body(ocode, ocm.end() - 1)
                            )
                            if oargs_text is None:
                                continue
                            oargs = _split_top_level_commas(oargs_text)
                            if pidx < len(oargs):
                                keys.update(
                                    _extract_keys_from_expr(
                                        oargs[pidx], oconsts, global_consts, ohelpers, ocode, 0
                                    )
                                )
            for key in sorted(keys):
                record(rel, lineno, key)

    return discovered


def undocumented_settings_keys(root: Path) -> list[str]:
    """ARCH-11: every QSettings key persisted in src/ must appear backtick-quoted in PRIVACY.md."""
    privacy_path = root / "PRIVACY.md"
    if not privacy_path.is_file():
        return ["[ARCH-11] PRIVACY.md is missing (cannot verify QSettings key documentation)"]
    privacy_text = privacy_path.read_text("utf-8", errors="replace")
    doc_tokens = set(_PRIVACY_CODE_TOKEN_RE.findall(privacy_text))

    errors: list[str] = []
    for rel, lineno, key in discover_settings_keys(root):
        if not _is_documented_settings_key(key, doc_tokens):
            errors.append(
                f"[ARCH-11] {rel}:{lineno}: QSettings key '{key}' is not documented as a "
                "backtick-quoted token in PRIVACY.md"
            )
    return errors


INSTALL_IDENTITY_KEY_OWNERS = frozenset(
    {
        "src/repository/InstallIdentity.h",
        "src/repository/InstallIdentity.cpp",
        "src/repository/SettingsKeys.h",
    }
)
INSTALL_IDENTITY_KEYS = frozenset({"deviceId", "device_id", "install_machine_anchor"})
INSTALL_IDENTITY_EXACT_KEYS = frozenset({"install_machine_anchor", "device_id"})
_INSTALL_IDENTITY_SYMBOL_RE = re.compile(r"\b(kDeviceIdKey|kInstallAnchorKey)\b")
MACHINE_ID_FILE_OWNERS = frozenset(
    {
        "src/source/system/LinuxMachineAnchor.h",
        "src/source/system/LinuxMachineAnchor.cpp",
    }
)
MACHINE_ID_EXACT_PATHS = frozenset({"/etc/machine-id", "/var/lib/dbus/machine-id"})
LINUX_MACHINE_ANCHOR_OWNERS = frozenset(
    {
        "src/source/system/LinuxMachineAnchor.h",
        "src/source/system/LinuxMachineAnchor.cpp",
    }
)
LINUX_MACHINE_ANCHOR_COMPOSITION_ROOT = "src/app/AppModel.cpp"
_LINUX_MACHINE_ANCHOR_RE = re.compile(r"\bLinuxMachineAnchor\b")
_LINUX_MACHINE_ANCHOR_INCLUDE_RE = re.compile(
    r'^\s*#\s*include\s*"source/system/LinuxMachineAnchor\.h"\s*$'
)
_APP_MODEL_OF_THIS_PC_RE = re.compile(r"\bAppModel::Surroundings::ofThisPc\s*\(\s*\)\s*\{")
_QSETTINGS_OR_FACTORY_RE = re.compile(r"\b(?:QSettings|makeSettings)\b")
_QT_STR_WRAPPER_PREFIX = (
    r"(?:(?:QStringLiteral|QLatin1StringView|QLatin1String|"
    r"QString::fromLatin1|QString::fromUtf8|QString::fromStdString|"
    r"QString|QAnyStringView|std::string_view|std::string)\s*\(\s*)?"
)
_DEVICE_ID_QSETTINGS_CALL_PREFIX_RE = re.compile(
    r"(?:\.|->)\s*(?:value|setValue|remove|contains|beginGroup)\s*\(\s*"
    + _QT_STR_WRAPPER_PREFIX
    + r"$",
    re.DOTALL,
)
_DEVICE_ID_CONST_DECL_PREFIX_RE = re.compile(
    r"(?:constexpr|const|static)\b[^;{}]*\b[A-Za-z_]\w*\s*(?:=|\{)\s*"
    + _QT_STR_WRAPPER_PREFIX
    + r"$",
    re.DOTALL,
)
_RAW_DELIM_INVALID = frozenset("()\\ \t\r\n\v\f")


def _match_raw_string_prefix_at(text: str, pos: int) -> tuple[int, str] | None:
    """If `text[pos:]` begins a C++11 raw string literal (`R"d(...)d"`, `LR"..."`, `u8R"..."`,
    etc.), return `(content_start, delimiter)`."""
    n = len(text)
    r_pos = pos
    ch = text[pos]
    if ch == "R":
        if pos > 0 and (text[pos - 1].isalnum() or text[pos - 1] == "_"):
            return None
    elif ch in ("u", "U", "L"):
        if pos > 0 and (text[pos - 1].isalnum() or text[pos - 1] == "_"):
            return None
        if ch == "u" and pos + 2 < n and text[pos + 1] == "8" and text[pos + 2] == "R":
            r_pos = pos + 2
        elif pos + 1 < n and text[pos + 1] == "R":
            r_pos = pos + 1
        else:
            return None
    else:
        return None

    if r_pos + 1 >= n or text[r_pos + 1] != '"':
        return None
    j = r_pos + 2
    delim_chars: list[str] = []
    while j < n and text[j] != "(":
        if text[j] in _RAW_DELIM_INVALID or len(delim_chars) > 16:
            return None
        delim_chars.append(text[j])
        j += 1
    if j >= n or text[j] != "(":
        return None
    return (j + 1, "".join(delim_chars))


def _iter_cpp_string_literals(cleaned: str):
    """Yield `(start, end, raw_token, decoded_value)` for every C++ string literal in
    comment-stripped source text, covering normal (`"..."`, `L"..."`, `u"..."`, `U"..."`,
    `u8"..."`), C++11 raw (`R"d(...)d"`, `LR"..."`, `u8R"..."`), AND adjacent string-literal
    concatenation across whitespace/newlines (translation phase 6)."""
    tokens: list[tuple[int, int, str, str]] = []
    i, n = 0, len(cleaned)
    while i < n:
        ch = cleaned[i]
        # Skip char literals while preserving C++14 digit separators like 15'000.
        if ch == "'":
            if (
                i > 0
                and i + 1 < n
                and cleaned[i - 1] in HEX_DIGIT_CHARS
                and cleaned[i + 1] in HEX_DIGIT_CHARS
            ):
                i += 1
                continue
            i += 1
            while i < n and cleaned[i] != "'":
                if cleaned[i] == "\\" and i + 1 < n:
                    i += 2
                else:
                    i += 1
            if i < n:
                i += 1
            continue

        # C++11 raw string literals first (R, LR, uR, UR, u8R).
        if ch in ("R", "u", "U", "L"):
            raw_match = _match_raw_string_prefix_at(cleaned, i)
            if raw_match is not None:
                content_start, delim = raw_match
                closing = f"){delim}\""
                end_idx = cleaned.find(closing, content_start)
                if end_idx == -1:
                    tokens.append((i, n, cleaned[i:n], cleaned[content_start:n]))
                    break
                stop = end_idx + len(closing)
                tokens.append((i, stop, cleaned[i:stop], cleaned[content_start:end_idx]))
                i = stop
                continue

        # Normal string literals ("...", L"...", u"...", U"...", u8"...").
        start = i
        quote_pos = -1
        if ch == '"':
            quote_pos = i
        elif ch in ("L", "u", "U") and (
            i == 0 or not (cleaned[i - 1].isalnum() or cleaned[i - 1] == "_")
        ):
            if ch == "u" and i + 2 < n and cleaned[i + 1] == "8" and cleaned[i + 2] == '"':
                quote_pos = i + 2
            elif i + 1 < n and cleaned[i + 1] == '"':
                quote_pos = i + 1

        if quote_pos != -1:
            j = quote_pos + 1
            decoded_chars: list[str] = []
            while j < n and cleaned[j] != '"':
                if cleaned[j] == "\\" and j + 1 < n:
                    nxt = cleaned[j + 1]
                    if nxt in ("\\", '"', "'"):
                        decoded_chars.append(nxt)
                    else:
                        decoded_chars.append("\\")
                        decoded_chars.append(nxt)
                    j += 2
                else:
                    decoded_chars.append(cleaned[j])
                    j += 1
            stop = j + 1 if j < n else n
            tokens.append((start, stop, cleaned[start:stop], "".join(decoded_chars)))
            i = stop
            continue

        i += 1

    # Merge adjacent string literals separated only by whitespace/newlines.
    idx = 0
    while idx < len(tokens):
        first_start, last_end, _raw, first_dec = tokens[idx]
        parts = [first_dec]
        j = idx + 1
        while j < len(tokens) and cleaned[last_end : tokens[j][0]].strip() == "":
            last_end = tokens[j][1]
            parts.append(tokens[j][3])
            j += 1
        yield (first_start, last_end, cleaned[first_start:last_end], "".join(parts))
        idx = j


def _companion_uses_qsettings(p: Path) -> bool:
    """Check sibling header/source files for QSettings / makeSettings references."""
    if p.suffix == ".cpp":
        candidates = (p.with_suffix(".h"), p.with_suffix(".hpp"))
    elif p.suffix in {".h", ".hpp"}:
        candidates = (p.with_suffix(".cpp"),)
    else:
        return False
    for sib in candidates:
        if sib.is_file():
            sib_code = "\n".join(strip_comments_and_strings(sib.read_text("utf-8", errors="replace")))
            if _QSETTINGS_OR_FACTORY_RE.search(sib_code):
                return True
    return False


def _app_model_of_this_pc_line_range(code_only: str) -> tuple[int, int] | None:
    """Return inclusive 1-based (start_line, end_line) for AppModel::Surroundings::ofThisPc()."""
    m = _APP_MODEL_OF_THIS_PC_RE.search(code_only)
    if m is None:
        return None
    open_brace = m.end() - 1
    body = _extract_balanced_brace_body(code_only, open_brace)
    if body is None:
        return None
    start_line = code_only.count("\n", 0, m.start()) + 1
    end_line = code_only.count("\n", 0, open_brace + 1 + len(body)) + 1
    return (start_line, end_line)


def install_identity_single_owner(root: Path) -> list[str]:
    """ARCH-12: deviceId and install_machine_anchor keys have one owner (InstallIdentity),
    and /etc/machine-id + LinuxMachineAnchor stay isolated to the composition root."""
    src = root / "src"
    if not src.exists():
        return []

    errors: list[str] = []
    reported: set[tuple[str, int, str]] = set()

    def report(rel: str, lineno: int, tag: str, msg: str) -> None:
        sig = (rel, lineno, tag)
        if sig not in reported:
            reported.add(sig)
            errors.append(msg)

    for rel, lineno, key in discover_settings_keys(root):
        if key in INSTALL_IDENTITY_KEYS and rel not in INSTALL_IDENTITY_KEY_OWNERS:
            report(
                rel,
                lineno,
                f"key:{key}",
                f"[ARCH-12] {rel}:{lineno}: install-identity key '{key}' may only be accessed "
                "in src/repository/InstallIdentity.{h,cpp}",
            )

    for p in sorted(src.rglob("*")):
        if not p.is_file() or p.suffix not in {".h", ".hpp", ".cpp", ".c"}:
            continue
        rel = str(p.relative_to(root)).replace("\\", "/")
        raw = p.read_text("utf-8", errors="replace")
        cleaned = strip_comments_only(raw)
        code_only = "\n".join(strip_comments_and_strings(raw))
        uses_qsettings = bool(_QSETTINGS_OR_FACTORY_RE.search(code_only)) or _companion_uses_qsettings(
            p
        )

        if rel not in INSTALL_IDENTITY_KEY_OWNERS:
            for m in _INSTALL_IDENTITY_SYMBOL_RE.finditer(code_only):
                sym = m.group(1)
                lineno = code_only.count("\n", 0, m.start()) + 1
                key_name = "deviceId" if sym == "kDeviceIdKey" else "install_machine_anchor"
                report(
                    rel,
                    lineno,
                    f"key:{key_name}",
                    f"[ARCH-12] {rel}:{lineno}: install-identity key constant '{sym}' may "
                    "only be referenced in src/repository/InstallIdentity.{h,cpp}",
                )

        for start, _end, raw_tok, decoded in _iter_cpp_string_literals(cleaned):
            lineno = cleaned.count("\n", 0, start) + 1
            if rel not in INSTALL_IDENTITY_KEY_OWNERS:
                if decoded in INSTALL_IDENTITY_EXACT_KEYS:
                    report(
                        rel,
                        lineno,
                        f"key:{decoded}",
                        f"[ARCH-12] {rel}:{lineno}: install-identity key literal {raw_tok} may "
                        "only be referenced in src/repository/InstallIdentity.{h,cpp}",
                    )
                elif decoded == "deviceId":
                    prefix = cleaned[max(0, start - 256) : start]
                    if (
                        uses_qsettings
                        or _DEVICE_ID_QSETTINGS_CALL_PREFIX_RE.search(prefix)
                        or _DEVICE_ID_CONST_DECL_PREFIX_RE.search(prefix)
                    ):
                        report(
                            rel,
                            lineno,
                            "key:deviceId",
                            f"[ARCH-12] {rel}:{lineno}: persisted 'deviceId' key literal "
                            f"{raw_tok} may only live in src/repository/InstallIdentity.{{h,cpp}}",
                        )
            if rel not in MACHINE_ID_FILE_OWNERS and decoded in MACHINE_ID_EXACT_PATHS:
                report(
                    rel,
                    lineno,
                    f"machine_id:{decoded}",
                    f"[ARCH-12] {rel}:{lineno}: machine-id path {raw_tok} may only "
                    "be read in src/source/system/LinuxMachineAnchor.{h,cpp}",
                )

        if rel not in LINUX_MACHINE_ANCHOR_OWNERS:
            allowed_range = (
                _app_model_of_this_pc_line_range(code_only)
                if rel == LINUX_MACHINE_ANCHOR_COMPOSITION_ROOT
                else None
            )
            cleaned_lines = cleaned.splitlines()
            for m in _LINUX_MACHINE_ANCHOR_RE.finditer(code_only):
                lineno = code_only.count("\n", 0, m.start()) + 1
                if rel == LINUX_MACHINE_ANCHOR_COMPOSITION_ROOT:
                    raw_line = cleaned_lines[lineno - 1] if lineno - 1 < len(cleaned_lines) else ""
                    if _LINUX_MACHINE_ANCHOR_INCLUDE_RE.match(raw_line):
                        continue
                    if allowed_range is not None and allowed_range[0] <= lineno <= allowed_range[1]:
                        continue
                report(
                    rel,
                    lineno,
                    "anchor_user",
                    f"[ARCH-12] {rel}:{lineno}: LinuxMachineAnchor may only be wired in "
                    "AppModel::Surroundings::ofThisPc()",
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
    errors.extend(undocumented_settings_keys(root))
    errors.extend(install_identity_single_owner(root))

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
