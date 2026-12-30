#!/usr/bin/env python3
"""Validate and apply deterministic System Informer translations."""

from __future__ import annotations

import argparse
import codecs
import json
import re
import subprocess
import sys
from collections import Counter
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable


TEXT_MARKER = "{text}"
PRINTF_PATTERN = re.compile(
    r"(?<![0-9%])%(?:%|(?:\d+\$)?[-+ #0']*(?:\*|\d+)?(?:\.(?:\*|\d+))?"
    r"(?:hh|h|ll|l|j|z|t|L|I32|I64|w)?[diuoxXfFeEgGaAcCsSpnZ])"
)
BRACE_PATTERN = re.compile(
    r"\{(?:\d+|[A-Za-z_]\w*)(?:![^{}]+)?(?::[^{}]+)?\}"
)
ESCAPE_PATTERN = re.compile(
    r"\\(?:[abfnrtv\\'\"?]|x[0-9A-Fa-f]+|u[0-9A-Fa-f]{4}|"
    r"U[0-9A-Fa-f]{8}|[0-7]{1,3})"
)

# Calls whose string arguments take part in program logic and must never be translated blindly.
LOGIC_CALL_PATTERN = re.compile(
    r"equal|compare|cmp|find|search|match|startswith|endswith|prefix|suffix|setting|"
    r"getproc|procedure|module|library|openkey|query|hash|parse|lookup|registry|"
    r"createfile|createkey|filename|directory|environment|atom|class",
    re.IGNORECASE,
)
DISPLAY_CALL_PATTERN = re.compile(r"\b(?:PhSetListViewSubItem|PhSetStatusText|TreeNew_SetEmptyText)\s*\(")
# Losing more rules than this at once means upstream moved files, not that it edited some text.
MAX_DROPPED_RULES = 50

SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hpp", ".rc"}
DEFAULT_AUDIT_PATHS = ("SystemInformer", "plugins", "phlib", "tools/CustomSetupTool")
INTENTIONALLY_UNTRANSLATED_UI_TEXT = {
    "<section placeholder>",
    "ACPI",
    "ANSI",
    "ASLR",
    "Alt",
    "CET",
    "CPU",
    "Ctrl",
    "DEP",
    "DPI",
    "DRAM",
    "FPS",
    "GPU",
    "I/O",
    "MVID",
    "NTVDM",
    "NPU",
    "PID",
    "PID (LXSS)",
    "Ping",
    "PingGraphLayout",
    "RAPL",
    "Shift",
    "SID",
    "SDDL",
    "SMBIOS",
    "SMART",
    "Static",
    "System Informer",
    "TID",
    "TID (LXSS)",
    "TTL",
    "UIAccess",
    "Unicode",
    "VirusTotal",
    "Hybrid-Analysis",
    "WMI",
    "WOW64",
    "&filescan.io",
    "&hybrid-analysis.com",
    "&virustotal.com",
    "virusscan.&jotti.org",
    "AppId",
    "GPU:",
    "GUID",
    "LPAC",
    "LUID:",
    "NPU:",
    "UIAccess:",
    "URL:",
    # Off-screen menu that phlib/controls/emenudx.cpp draws once to warm up its text cache.
    r"ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz\bEnter",
    r"ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz\bCtrl+Shift+C",
    r"&Disabled...\bDel",
}
FORMAT_ONLY_UNITS = {"B", "KB", "MB", "GB", "TB", "ms", "s"}
C_STRING_PATTERN = re.compile(r'(?<![A-Za-z0-9_])(?:u8|u|U|L)?"((?:\\.|[^"\\])*)"')
RC_TEXT_PATTERN = re.compile(
    r'^\s*(?P<kind>CAPTION|LTEXT|CTEXT|RTEXT|PUSHBUTTON|DEFPUSHBUTTON|'
    r'GROUPBOX|CONTROL|MENUITEM)\s+"(?P<text>(?:""|[^"])*)"',
    re.IGNORECASE,
)
RC_STRINGTABLE_PATTERN = re.compile(
    r'^\s*(?P<identifier>IDS?_[A-Za-z0-9_]+)\s+"(?P<text>(?:""|[^"])*)"'
)
UI_CALL_PATTERNS = (
    (
        "list-group",
        re.compile(
            r"\b(?:PhAddListViewGroup(?:Item)?|PhListView_AddGroup(?:Item)?)\s*\("
        ),
    ),
    (
        "window-create",
        re.compile(r"\bPhCreateWindow(?:Ex)?\s*\("),
    ),
    (
        "input-dialog",
        re.compile(r"\bPha?ChoiceDialog\s*\("),
    ),
    (
        "column",
        re.compile(r"\b(?:PhAddTreeNewColumn[A-Za-z0-9_]*|PhAddListViewColumn)\s*\("),
    ),
    (
        "menu",
        re.compile(
            r"\b(?:Ph(?:Plugin)?CreateEMenuItem|PhSetEMenuItemText)\s*\("
        ),
    ),
    (
        "message",
        re.compile(
            r"\bPhShow(?:Status|Error[A-Za-z0-9_]*|Information[A-Za-z0-9_]*|"
            r"Warning[A-Za-z0-9_]*|Message[A-Za-z0-9_]*|TaskDialog|"
            r"KsiMessage[A-Za-z0-9_]*|ContinueStatus|ConfirmMessage)\s*\("
            r"|\bPhpShowContinueMessage[A-Za-z0-9_]*\s*\("
        ),
    ),
    (
        "window-text",
        re.compile(
            r"\b(?:PhSetWindowText|SetWindowTextW?|PhSetDialogItemText|"
            r"SetDlgItemTextW?|SetupSetProgressText|SetupSetWizardButtonText|"
            r"UpdateSetDialogStatusText|UpdateSetDialogInitialProgressText|"
            r"UpdaterUpdateProgressToast|UpdateSetProgressFinalizingState)\s*\("
        ),
    ),
    (
        "task-dialog-message",
        re.compile(
            r"\bSendMessageW?\s*\([^;]*?\bTDM_UPDATE_ELEMENT_TEXT\b",
            re.DOTALL,
        ),
    ),
    (
        "empty-list-markup",
        re.compile(
            r"\bwcsncpy_s\s*\([^;]*?\bszMarkup\b",
            re.DOTALL,
        ),
    ),
    (
        "task-dialog-text",
        re.compile(
            r"\bpsz(?:WindowTitle|MainInstruction|Content|ButtonText|"
            r"VerificationText|ExpandedInformation|ExpandedControlText|"
            r"CollapsedControlText|Footer)\s*="
        ),
    ),
    (
        "task-dialog-button",
        re.compile(
            r"(?:\bTASKDIALOG_BUTTON\s+[A-Za-z_]\w*\s*\[[^\]]*\]\s*="
            r"|\(TASKDIALOG_BUTTON\)\s*\{)"
        ),
    ),
    (
        "page",
        re.compile(
            r"\b(?:PhMwpCreateInternalPage|optionsEntry->CreateSection)\s*\("
        ),
    ),
    (
        "plugin-information",
        re.compile(r"\binfo->(?:DisplayName|Description)\s*="),
    ),
)


class LocalizationError(Exception):
    """Raised when the catalog or source tree is unsafe to translate."""


@dataclass(frozen=True)
class Translation:
    identifier: str
    path: str
    context: str
    source: str
    translation: str
    expected: int
    # Usage keys (see usage_key) of occurrences that must stay in English.
    keep: tuple[str, ...] = ()

    @property
    def source_snippet(self) -> str:
        return self.context.replace(TEXT_MARKER, self.source)

    @property
    def translated_snippet(self) -> str:
        return self.context.replace(TEXT_MARKER, self.translation)


@dataclass(frozen=True)
class AuditCandidate:
    path: str
    line: int
    kind: str
    text: str
    start: int
    end: int


@dataclass
class TextFile:
    path: Path
    text: str
    has_utf8_bom: bool

    @classmethod
    def read(cls, path: Path) -> "TextFile":
        raw = path.read_bytes()
        has_utf8_bom = raw.startswith(codecs.BOM_UTF8)
        payload = raw[len(codecs.BOM_UTF8) :] if has_utf8_bom else raw

        try:
            text = payload.decode("utf-8")
        except UnicodeDecodeError as exc:
            raise LocalizationError(f"{path}: file is not valid UTF-8: {exc}") from exc

        if "\x00" in text:
            raise LocalizationError(f"{path}: refusing to process a binary file")

        return cls(path=path, text=text, has_utf8_bom=has_utf8_bom)

    def write(self) -> None:
        payload = self.text.encode("utf-8")
        if self.has_utf8_bom:
            payload = codecs.BOM_UTF8 + payload
        self.path.write_bytes(payload)


def count_accelerators(value: str) -> int:
    """Count Win32 accelerator markers while treating && as a literal ampersand."""
    count = 0
    index = 0
    while index < len(value):
        if value[index] != "&":
            index += 1
            continue
        if index + 1 < len(value) and value[index + 1] == "&":
            index += 2
            continue
        count += 1
        index += 1
    return count


def token_counter(pattern: re.Pattern[str], value: str) -> Counter[str]:
    return Counter(pattern.findall(value))


def contains_unescaped_quote(value: str) -> bool:
    """Return whether a C string payload contains an unescaped double quote."""
    for index, character in enumerate(value):
        if character != '"':
            continue

        backslashes = 0
        cursor = index - 1
        while cursor >= 0 and value[cursor] == "\\":
            backslashes += 1
            cursor -= 1

        if backslashes % 2 == 0:
            return True

    return False


def contains_unescaped_rc_quote(value: str) -> bool:
    """Return whether an RC string payload contains a quote not doubled as ""."""
    index = 0
    while index < len(value):
        if value[index] != '"':
            index += 1
            continue
        if index + 1 >= len(value) or value[index + 1] != '"':
            return True
        index += 2
    return False


def validate_tokens(entry: Translation) -> None:
    checks = (
        ("printf placeholders", token_counter(PRINTF_PATTERN, entry.source), token_counter(PRINTF_PATTERN, entry.translation)),
        ("brace placeholders", token_counter(BRACE_PATTERN, entry.source), token_counter(BRACE_PATTERN, entry.translation)),
        ("escape sequences", token_counter(ESCAPE_PATTERN, entry.source), token_counter(ESCAPE_PATTERN, entry.translation)),
    )

    for label, source_tokens, translated_tokens in checks:
        if source_tokens != translated_tokens:
            raise LocalizationError(
                f"{entry.identifier}: {label} changed: "
                f"{dict(source_tokens)} != {dict(translated_tokens)}"
            )

    if count_accelerators(entry.source) != count_accelerators(entry.translation):
        raise LocalizationError(
            f"{entry.identifier}: Win32 accelerator marker count changed"
        )

    if (
        Path(entry.path).suffix.lower() in {".c", ".cc", ".cpp", ".cxx", ".h", ".hpp"}
        and contains_unescaped_quote(entry.translation)
    ):
        raise LocalizationError(
            f"{entry.identifier}: translation contains an unescaped C string quote"
        )

    if (
        Path(entry.path).suffix.lower() == ".rc"
        and contains_unescaped_rc_quote(entry.translation)
    ):
        raise LocalizationError(
            f"{entry.identifier}: translation contains an unescaped RC string quote"
        )


def parse_translation(raw: object, index: int) -> Translation:
    if not isinstance(raw, dict):
        raise LocalizationError(f"translations[{index}] must be an object")

    required = ("id", "path", "context", "source", "translation")
    missing = [key for key in required if key not in raw]
    if missing:
        raise LocalizationError(
            f"translations[{index}] is missing: {', '.join(missing)}"
        )

    for key in required:
        if not isinstance(raw[key], str) or not raw[key]:
            raise LocalizationError(f"translations[{index}].{key} must be a non-empty string")

    expected = raw.get("expected", 1)
    if not isinstance(expected, int) or isinstance(expected, bool) or expected < 1:
        raise LocalizationError(f"translations[{index}].expected must be a positive integer")

    keep = raw.get("keep", [])
    if (
        not isinstance(keep, list)
        or not all(isinstance(key, str) and key for key in keep)
        or len(set(keep)) != len(keep)
    ):
        raise LocalizationError(f"translations[{index}].keep must be an array of unique usage keys")

    entry = Translation(
        identifier=raw["id"],
        path=raw["path"],
        context=raw["context"],
        source=raw["source"],
        translation=raw["translation"],
        expected=expected,
        keep=tuple(keep),
    )

    if entry.context.count(TEXT_MARKER) != 1:
        raise LocalizationError(
            f"{entry.identifier}: context must contain {TEXT_MARKER!r} exactly once"
        )
    if entry.source == entry.translation:
        raise LocalizationError(f"{entry.identifier}: source and translation are identical")
    if Path(entry.path).is_absolute() or ".." in Path(entry.path).parts:
        raise LocalizationError(f"{entry.identifier}: path must stay inside the repository")

    validate_tokens(entry)
    return entry


def parse_group(raw: object, index: int) -> list[Translation]:
    if not isinstance(raw, dict):
        raise LocalizationError(f"groups[{index}] must be an object")

    required = ("id", "path", "context", "items")
    missing = [key for key in required if key not in raw]
    if missing:
        raise LocalizationError(f"groups[{index}] is missing: {', '.join(missing)}")

    for key in ("id", "path", "context"):
        if not isinstance(raw[key], str) or not raw[key]:
            raise LocalizationError(f"groups[{index}].{key} must be a non-empty string")

    if not isinstance(raw["items"], list) or not raw["items"]:
        raise LocalizationError(f"groups[{index}].items must be a non-empty array")

    entries = []
    for item_index, item in enumerate(raw["items"]):
        if not isinstance(item, dict):
            raise LocalizationError(f"groups[{index}].items[{item_index}] must be an object")

        entry_raw = dict(item)
        item_id = entry_raw.get("id")
        if not isinstance(item_id, str) or not item_id:
            raise LocalizationError(
                f"groups[{index}].items[{item_index}].id must be a non-empty string"
            )

        entry_raw["id"] = f"{raw['id']}.{item_id}"
        entry_raw["path"] = raw["path"]
        entry_raw["context"] = raw["context"]
        entries.append(parse_translation(entry_raw, item_index))

    return entries


def load_catalog(path: Path) -> list[Translation]:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise LocalizationError(f"Unable to read catalog {path}: {exc}") from exc

    if not isinstance(data, dict):
        raise LocalizationError("Catalog root must be an object")
    if data.get("schema") != 1:
        raise LocalizationError("Catalog schema must be 1")
    if data.get("locale") != "zh-CN":
        raise LocalizationError("Catalog locale must be zh-CN")

    raw_translations = data.get("translations")
    if not isinstance(raw_translations, list):
        raise LocalizationError("Catalog translations must be an array")

    raw_groups = data.get("groups", [])
    if not isinstance(raw_groups, list):
        raise LocalizationError("Catalog groups must be an array")
    if not raw_translations and not raw_groups:
        raise LocalizationError("Catalog must contain translations or groups")

    translations = [
        parse_translation(raw, index) for index, raw in enumerate(raw_translations)
    ]

    for index, raw_group in enumerate(raw_groups):
        translations.extend(parse_group(raw_group, index))

    identifiers = [entry.identifier for entry in translations]
    duplicate_ids = sorted(
        identifier for identifier, count in Counter(identifiers).items() if count > 1
    )
    if duplicate_ids:
        raise LocalizationError(f"Duplicate translation ids: {', '.join(duplicate_ids)}")

    for label, snippet_getter in (
        ("source", lambda entry: entry.source_snippet),
        ("translated", lambda entry: entry.translated_snippet),
    ):
        entries_by_snippet: dict[tuple[str, str], list[str]] = {}
        for entry in translations:
            key = (entry.path, snippet_getter(entry))
            entries_by_snippet.setdefault(key, []).append(entry.identifier)

        duplicate_entries = [
            identifiers for identifiers in entries_by_snippet.values()
            if len(identifiers) > 1
        ]
        if duplicate_entries:
            details = "; ".join(", ".join(identifiers) for identifiers in duplicate_entries)
            raise LocalizationError(
                f"Duplicate {label} snippets found in the catalog: {details}"
            )

    return translations


def resolve_source_path(root: Path, entry: Translation) -> Path:
    root = root.resolve()
    source_path = (root / Path(entry.path)).resolve()
    if not source_path.is_relative_to(root):
        raise LocalizationError(f"{entry.identifier}: resolved path escapes repository")
    if not source_path.is_file():
        raise LocalizationError(f"{entry.identifier}: source file does not exist: {entry.path}")
    return source_path


def snippet_offsets(text: str, snippet: str) -> list[int]:
    offsets = []
    offset = text.find(snippet)
    while offset >= 0:
        offsets.append(offset)
        offset = text.find(snippet, offset + len(snippet))
    return offsets


def mask_code(text: str) -> str:
    """Blank comments and string contents without changing any offset."""
    return C_STRING_PATTERN.sub(
        lambda match: match.group(0)[: match.start(1) - match.start()]
        + " " * len(match.group(1))
        + '"',
        mask_c_comments(text),
    )


def usage_key(code: str, offset: int) -> str:
    """Describe how the string at offset is used: "outer call#argument > inner call#argument".

    code is the output of mask_code, so the key does not depend on any string contents and is
    the same before and after translation. Assignments, returns and tables end the chain with
    "=name", "return" and "name[]".
    """
    chain: list[str] = []
    depth = 0
    argument = 0
    index = offset - 1
    head_end = offset

    if code[offset : offset + 1].isspace():
        return "comment"

    while index >= 0:
        character = code[index]
        if character in ")]":
            depth += 1
        elif character == "}":
            if depth == 0 and not re.match(r"\s*,", code[index + 1 : index + 200]):
                break
            depth += 1
        elif character in "([{" and depth > 0:
            depth -= 1
        elif character == "(":
            callee = re.search(r"([A-Za-z_][\w>.-]*)\s*$", code[max(0, index - 200) : index])
            if callee:
                name = re.split(r"->|\.", callee.group(1))[-1]
                if name not in {"if", "while", "for", "switch"}:
                    chain.append(f"{name}#{argument}")
            argument = 0
            head_end = index
        elif character == "{":
            table = re.search(
                r"(\w+)\s*(?:\[[^\]]*\]\s*)*=\s*$", code[max(0, index - 200) : index]
            )
            if table:
                chain.append(f"{table.group(1)}[]")
                return " > ".join(reversed(chain))
            if not re.search(r"[{,]\s*$", code[max(0, index - 200) : index]):
                break
            argument = 0
        elif depth == 0:
            if character == ";":
                break
            if character == ",":
                argument += 1
        index -= 1

    head = code[index + 1 : head_end]
    assignment = re.search(r"(\w+)\s*(?:\[[^\]]*\]\s*)?(?<![=!<>])=(?!=)", head)
    if assignment:
        chain.append(f"={assignment.group(1)}")
    elif re.match(r"\s*(?:(?:else|default\s*:|case\b[^:]*:)\s*)*return\b", head):
        chain.append("return")
    return " > ".join(reversed(chain)) or "unknown"


def is_logic_usage(key: str) -> bool:
    return any(LOGIC_CALL_PATTERN.search(part) for part in key.split(" > ") if "#" in part)


def is_display_usage(key: str) -> bool:
    if key in {"rc", "comment"}:
        return True
    if is_logic_usage(key):
        return False
    for part in key.split(" > "):
        if part.startswith("="):
            probe = f"{part[1:]} ="
        elif "#" in part:
            probe = f"{part.split('#')[0]}("
        else:
            continue
        if DISPLAY_CALL_PATTERN.search(probe) or any(
            pattern.search(probe) for _kind, pattern in UI_CALL_PATTERNS
        ):
            return True
    return False


def usage_keys(entry: Translation, text: str, code: str | None = None) -> list[tuple[int, str]]:
    """Return (snippet offset, usage key) for every occurrence of the source text."""
    offsets = snippet_offsets(text, entry.source_snippet)
    if Path(entry.path).suffix.lower() == ".rc":
        return [(offset, "rc") for offset in offsets]
    if not offsets:
        return []
    code = mask_code(text) if code is None else code
    # Point at the opening quote of the literal that contains the translated text.
    prefix = entry.context[: entry.context.index(TEXT_MARKER)]
    literal = max(prefix.rfind('"'), 0)
    return [(offset, usage_key(code, offset + literal)) for offset in offsets]


def source_offsets(entry: Translation, text: str) -> list[int]:
    if not entry.keep:
        return snippet_offsets(text, entry.source_snippet)
    return [offset for offset, key in usage_keys(entry, text) if key not in entry.keep]


def classify(entry: Translation, text: str) -> str:
    source_count = len(source_offsets(entry, text))
    translated_count = text.count(entry.translated_snippet)

    if source_count == entry.expected and translated_count == 0:
        return "source"
    if source_count == 0 and translated_count == entry.expected:
        return "translated"

    raise LocalizationError(
        f"{entry.identifier}: source drift detected in {entry.path}; "
        f"expected source={entry.expected}, translated=0 (or the reverse), "
        f"found source={source_count}, translated={translated_count}"
    )


def load_files(root: Path, entries: Iterable[Translation]) -> dict[Path, TextFile]:
    files: dict[Path, TextFile] = {}
    for entry in entries:
        source_path = resolve_source_path(root, entry)
        if source_path not in files:
            files[source_path] = TextFile.read(source_path)
    return files


def line_number(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def is_probably_user_text(value: str) -> bool:
    if len(value.strip()) < 2 or not re.search(r"[A-Za-z]", value):
        return False

    stripped = value.strip()
    if stripped in INTENTIONALLY_UNTRANSLATED_UI_TEXT:
        return False
    if re.fullmatch(r"CPU \d+", stripped):
        return False
    if re.fullmatch(r"0x[0-9A-Fa-f]+\s+-\s+[A-Z][A-Z0-9_]+(?:\\r\\n)?", stripped):
        return False
    if not ESCAPE_PATTERN.sub("", stripped):
        return False
    if stripped in {"%s", "%ls", "%u", "%lu", "%d", "%I64u", "%I64x"}:
        return False
    without_placeholders = PRINTF_PATTERN.sub("", stripped)
    if without_placeholders != stripped:
        without_placeholders = ESCAPE_PATTERN.sub("", without_placeholders)
        remaining_words = re.findall(r"[A-Za-z]+", without_placeholders)
        if not remaining_words or all(word in FORMAT_ONLY_UNITS for word in remaining_words):
            return False
    if stripped.startswith(("http://", "https://")):
        return False
    if stripped.startswith('<a href=\\"http'):
        if (
            re.search(r"</a>\s+-\s+.+(?:\\n)?$", stripped)
            or re.search(r">[^<]*\.[^<]*</a>(?:\\n)?$", stripped)
        ):
            return False
    if re.match(r"^-[A-Za-z][A-Za-z0-9_-]*(?:\s|\\n|$)", stripped):
        return False

    return True


def mask_c_comments(text: str) -> str:
    """Mask C/C++ comments while preserving string contents and offsets."""
    characters = list(text)
    index = 0
    state = "code"
    quote = ""

    while index < len(characters):
        character = characters[index]
        following = characters[index + 1] if index + 1 < len(characters) else ""

        if state == "code":
            if character == "/" and following == "/":
                characters[index] = characters[index + 1] = " "
                index += 2
                state = "line-comment"
                continue
            if character == "/" and following == "*":
                characters[index] = characters[index + 1] = " "
                index += 2
                state = "block-comment"
                continue
            if character in {'"', "'"}:
                quote = character
                state = "string"
        elif state == "string":
            # A double quote inside a character literal (L'"') must not open a string.
            if quote == "'":
                if character == '"':
                    characters[index] = " "
                elif character == "\\" and following == '"':
                    characters[index + 1] = " "
            if character == "\\":
                index += 2
                continue
            if character == quote:
                state = "code"
        elif state == "line-comment":
            if character == "\n":
                state = "code"
            else:
                characters[index] = " "
        else:
            if character == "*" and following == "/":
                characters[index] = characters[index + 1] = " "
                index += 2
                state = "code"
                continue
            if character not in {"\r", "\n"}:
                characters[index] = " "

        index += 1

    return "".join(characters)


def find_ui_call_kind(text: str, literal_start: int) -> str | None:
    prefix_start = max(0, literal_start - 1200)
    prefix = text[prefix_start:literal_start]
    latest: tuple[int, int, str] | None = None

    for kind, pattern in UI_CALL_PATTERNS:
        matches = list(pattern.finditer(prefix))
        if not matches:
            continue
        match = matches[-1]
        if latest is None or match.start() > latest[0]:
            latest = (match.start(), match.end(), kind)

    if latest is None:
        return None

    _start, end, kind = latest
    if ";" in prefix[end:]:
        return None

    return kind


def extract_c_candidates(path: str, text: str) -> list[AuditCandidate]:
    candidates = []
    searchable_text = mask_c_comments(text)

    for match in C_STRING_PATTERN.finditer(searchable_text):
        value = match.group(1)
        if not is_probably_user_text(value):
            continue

        kind = find_ui_call_kind(searchable_text, match.start())
        if kind is None:
            continue

        candidates.append(
            AuditCandidate(
                path=path,
                line=line_number(text, match.start()),
                kind=kind,
                text=value,
                start=match.start(),
                end=match.end(),
            )
        )

    return candidates


def extract_rc_candidates(path: str, text: str) -> list[AuditCandidate]:
    candidates = []
    offset = 0

    for line_index, line in enumerate(text.splitlines(keepends=True), start=1):
        stripped = line.lstrip()
        if stripped.startswith("//"):
            offset += len(line)
            continue

        match = RC_TEXT_PATTERN.match(line) or RC_STRINGTABLE_PATTERN.match(line)
        if match and is_probably_user_text(match.group("text")):
            candidates.append(
                AuditCandidate(
                    path=path,
                    line=line_index,
                    kind=match.groupdict().get("kind") or "stringtable",
                    text=match.group("text"),
                    start=offset + match.start("text") - 1,
                    end=offset + match.end("text") + 1,
                )
            )

        offset += len(line)

    return candidates


def find_covered_spans(text: str, entries: Iterable[Translation]) -> list[tuple[int, int]]:
    spans = []

    for entry in entries:
        for snippet in (entry.source_snippet, entry.translated_snippet):
            offset = 0
            while True:
                index = text.find(snippet, offset)
                if index < 0:
                    break
                spans.append((index, index + len(snippet)))
                offset = index + len(snippet)

    return spans


def is_covered(candidate: AuditCandidate, spans: Iterable[tuple[int, int]]) -> bool:
    return any(
        start <= candidate.start and candidate.end <= end
        for start, end in spans
    )


def resolve_audit_paths(root: Path, requested_paths: list[Path] | None) -> list[Path]:
    resolved = []

    for requested_path in requested_paths or [Path(path) for path in DEFAULT_AUDIT_PATHS]:
        path = (root / requested_path).resolve() if not requested_path.is_absolute() else requested_path.resolve()
        if not path.is_relative_to(root):
            raise LocalizationError(f"audit path escapes repository: {requested_path}")
        if not path.exists():
            raise LocalizationError(f"audit path does not exist: {requested_path}")
        resolved.append(path)

    return resolved


def audit(
    root: Path,
    entries: list[Translation],
    requested_paths: list[Path] | None,
) -> None:
    entries_by_path: dict[str, list[Translation]] = {}
    for entry in entries:
        entries_by_path.setdefault(Path(entry.path).as_posix(), []).append(entry)

    source_files: set[Path] = set()
    for audit_path in resolve_audit_paths(root, requested_paths):
        if audit_path.is_file():
            if audit_path.suffix.lower() in SOURCE_SUFFIXES:
                source_files.add(audit_path)
            continue
        source_files.update(
            path for path in audit_path.rglob("*")
            if path.is_file() and path.suffix.lower() in SOURCE_SUFFIXES
        )

    uncovered = []
    candidate_count = 0

    for source_path in sorted(source_files):
        relative_path = source_path.relative_to(root).as_posix()
        text = TextFile.read(source_path).text
        if source_path.suffix.lower() == ".rc":
            candidates = extract_rc_candidates(relative_path, text)
        else:
            candidates = extract_c_candidates(relative_path, text)

        candidate_count += len(candidates)
        covered_spans = find_covered_spans(
            text,
            entries_by_path.get(relative_path, ()),
        )
        uncovered.extend(
            candidate for candidate in candidates
            if not is_covered(candidate, covered_spans)
        )

    for candidate in uncovered:
        print(f"{candidate.path}:{candidate.line}: [{candidate.kind}] {candidate.text}")

    print(
        f"Audited {len(source_files)} files and {candidate_count} high-confidence UI strings: "
        f"covered={candidate_count - len(uncovered)}, uncovered={len(uncovered)}"
    )


def check(root: Path, entries: list[Translation], required_state: str) -> None:
    files = load_files(root, entries)
    counts: Counter[str] = Counter()

    for entry in entries:
        source_path = resolve_source_path(root, entry)
        state = classify(entry, files[source_path].text)
        counts[state] += 1
        if required_state != "either" and state != required_state:
            raise LocalizationError(
                f"{entry.identifier}: expected state {required_state}, found {state}"
            )

    print(
        f"Checked {len(entries)} translations: "
        f"source={counts['source']}, translated={counts['translated']}"
    )


def transform(root: Path, entries: list[Translation], direction: str) -> None:
    files = load_files(root, entries)
    changed_files: set[Path] = set()
    changed_entries = 0

    for entry in entries:
        source_path = resolve_source_path(root, entry)
        text_file = files[source_path]
        state = classify(entry, text_file.text)

        if direction == "apply":
            if state == "translated":
                continue
            old, new = entry.source_snippet, entry.translated_snippet
        else:
            if state == "source":
                continue
            old, new = entry.translated_snippet, entry.source_snippet

        if direction == "apply" and entry.keep:
            for offset in reversed(source_offsets(entry, text_file.text)):
                text_file.text = (
                    text_file.text[:offset] + new + text_file.text[offset + len(old) :]
                )
        else:
            text_file.text = text_file.text.replace(old, new, entry.expected)
        changed_files.add(source_path)
        changed_entries += 1

    for path in sorted(changed_files):
        files[path].write()

    action = "Applied" if direction == "apply" else "Reverted"
    print(f"{action} {changed_entries} translations in {len(changed_files)} files")


def dump_catalog(data: dict) -> str:
    """Serialize the catalog with one item per line so merges and reviews stay readable."""

    def line(value: object) -> str:
        return json.dumps(value, ensure_ascii=False)

    def item(value: dict) -> str:
        return "{ " + ", ".join(f"{line(key)}: {line(value[key])}" for key in value) + " }"

    groups = []
    for group in data.get("groups", []):
        header = "".join(
            f"      {line(key)}: {line(group[key])},\n" for key in group if key != "items"
        )
        items = ",\n".join(f"        {item(value)}" for value in group["items"])
        groups.append(f'    {{\n{header}      "items": [\n{items}\n      ]\n    }}')

    head = "".join(
        f"  {line(key)}: {line(data[key])},\n"
        for key in data
        if key not in {"translations", "groups"}
    )
    translations = ",\n".join(f"    {item(value)}" for value in data["translations"])
    return (
        f'{{\n{head}  "translations": [\n{translations}\n  ],\n'
        f'  "groups": [\n' + ",\n".join(groups) + "\n  ]\n}\n"
    )


def read_base_file(root: Path, base: str, path: str) -> str | None:
    result = subprocess.run(
        ["git", "-C", str(root), "show", f"{base}:{Path(path).as_posix()}"],
        capture_output=True,
        check=False,
    )
    if result.returncode != 0:
        return None
    return result.stdout.decode("utf-8-sig").replace("\r\n", "\n")


def reconcile(
    root: Path,
    catalog_path: Path,
    entries: list[Translation],
    base: str,
    report_path: Path | None,
) -> None:
    """Adapt the catalog to a source tree that changed since base, where it matched exactly.

    - More occurrences than before: those used like an already translated one, or passed to a
      known UI call, are translated too. Everything else stays in English through "keep".
    - Fewer occurrences: the expected count is lowered.
    - No occurrence left: the rule is removed; the new upstream text shows up in the audit.
    """
    result = subprocess.run(
        ["git", "-C", str(root), "rev-parse", "--verify", f"{base}^{{commit}}"],
        capture_output=True,
        check=False,
    )
    if result.returncode != 0:
        raise LocalizationError(f"unknown base commit: {base}")

    texts: dict[str, tuple[str, str, str] | None] = {}
    changes: dict[str, dict | None] = {}
    more, fewer, kept, dropped = [], [], [], []

    for entry in entries:
        if entry.path not in texts:
            path = root / entry.path
            text = TextFile.read(path).text if path.is_file() else ""
            old = read_base_file(root, base, entry.path) or ""
            changed = text.replace("\r\n", "\n") != old
            is_rc = path.suffix.lower() == ".rc"
            texts[entry.path] = (
                (text, "" if is_rc else mask_code(text), old) if changed else None
            )
        loaded = texts[entry.path]
        if loaded is None:
            continue

        text, code, old = loaded
        uses = [use for use in usage_keys(entry, text, code) if use[1] not in entry.keep]
        if not uses:
            changes[entry.identifier] = None
            dropped.append(f"`{entry.path}` {entry.source!r} → {entry.translation!r}")
            continue

        grown = len(uses) > entry.expected
        if not grown and not any(is_logic_usage(key) for _offset, key in uses):
            if len(uses) < entry.expected:
                changes[entry.identifier] = {"expected": len(uses), "keep": entry.keep}
                fewer.append(f"`{entry.path}` {entry.source!r}: {entry.expected} → {len(uses)}")
            continue

        normalized = Translation(
            entry.identifier, entry.path, entry.context.replace("\r\n", "\n"),
            entry.source, entry.translation, entry.expected, entry.keep,
        )
        known = {key for _offset, key in usage_keys(normalized, old)} - set(entry.keep)
        english = [
            (offset, key)
            for offset, key in uses
            if key not in known
            and (is_logic_usage(key) or (grown and not is_display_usage(key)))
        ]
        expected = len(uses) - len(english)
        for offset, key in english:
            kept.append(
                f"`{entry.path}:{line_number(text, offset)}` {entry.source!r} ({key})"
            )
        if expected == 0:
            changes[entry.identifier] = None
            dropped.append(f"`{entry.path}` {entry.source!r} → {entry.translation!r}")
            continue
        if expected != entry.expected or english:
            keep = tuple(dict.fromkeys([*entry.keep, *(key for _offset, key in english)]))
            changes[entry.identifier] = {"expected": expected, "keep": keep}
        if expected > entry.expected:
            more.append(f"`{entry.path}` {entry.source!r}: {entry.expected} → {expected}")
        elif expected < entry.expected:
            fewer.append(f"`{entry.path}` {entry.source!r}: {entry.expected} → {expected}")

    if len(dropped) > MAX_DROPPED_RULES:
        raise LocalizationError(
            f"{len(dropped)} rules no longer match anything (limit {MAX_DROPPED_RULES}); "
            "upstream probably moved or renamed files, update the catalog by hand. First: "
            + "; ".join(dropped[:5])
        )

    if changes:
        data = json.loads(catalog_path.read_text(encoding="utf-8"))

        def updated(items: list[dict], prefix: str) -> list[dict]:
            output = []
            for value in items:
                change = changes.get(prefix + value["id"], value)
                if change is None:
                    continue
                if change is not value:
                    value = {k: v for k, v in value.items() if k not in {"expected", "keep"}}
                    if change["expected"] > 1:
                        value["expected"] = change["expected"]
                    if change["keep"]:
                        value["keep"] = list(change["keep"])
                output.append(value)
            return output

        data["translations"] = updated(data["translations"], "")
        groups = []
        for group in data.get("groups", []):
            items = updated(group["items"], f"{group['id']}.")
            if items:
                groups.append({**group, "items": items})
        data["groups"] = groups
        catalog_path.write_bytes(dump_catalog(data).encode("utf-8"))

    report = []
    for title, lines in (
        ("同一句英文多用了几处，已照常替换为中文", more),
        ("出现次数减少，已更新计数", fewer),
        ("用途是程序判断或无法确定，保持英文，请人工确认", kept),
        ("原文已被上游改掉，旧译文已移除，新文本暂为英文", dropped),
    ):
        if lines:
            report += [f"#### {title}（{len(lines)}）", "", *(f"- {line}" for line in lines), ""]
    text_report = "\n".join(report)
    if report_path is not None:
        report_path.write_text(text_report, encoding="utf-8")
    elif text_report:
        print(text_report)
    print(
        f"Reconciled {len(entries)} translations: more={len(more)}, fewer={len(fewer)}, "
        f"kept={len(kept)}, dropped={len(dropped)}"
    )


def default_root() -> Path:
    return Path(__file__).resolve().parents[2]


def parse_arguments(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("check", "apply", "revert", "audit", "reconcile"))
    parser.add_argument(
        "--root",
        type=Path,
        default=default_root(),
        help="repository root (default: inferred from this script)",
    )
    parser.add_argument(
        "--catalog",
        type=Path,
        default=None,
        help="catalog path (default: tools/localization/zh-CN.json)",
    )
    parser.add_argument(
        "--state",
        choices=("source", "translated", "either"),
        default="either",
        help="required state for the check command",
    )
    parser.add_argument(
        "--path",
        action="append",
        type=Path,
        dest="audit_paths",
        help=(
            "file or directory to scan with the audit command; may be repeated "
            "(default: SystemInformer, plugins, and phlib)"
        ),
    )
    parser.add_argument(
        "--base",
        default="HEAD",
        help="commit the catalog matched, for the reconcile command (default: HEAD)",
    )
    parser.add_argument(
        "--report",
        type=Path,
        default=None,
        help="write the reconcile details to this Markdown file instead of the console",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_arguments(argv)
    root = args.root.resolve()
    catalog_path = (
        args.catalog.resolve()
        if args.catalog is not None
        else root / "tools" / "localization" / "zh-CN.json"
    )

    try:
        entries = load_catalog(catalog_path)
        if args.command == "check":
            check(root, entries, args.state)
        elif args.command == "audit":
            audit(root, entries, args.audit_paths)
        elif args.command == "reconcile":
            reconcile(root, catalog_path, entries, args.base, args.report)
        else:
            transform(root, entries, args.command)
    except LocalizationError as exc:
        print(f"localization error: {exc}", file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
