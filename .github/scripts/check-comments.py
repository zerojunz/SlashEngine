#!/usr/bin/env python3
"""https://github.com/zerojunz/SlashEngine"""
import argparse
import os
import re
import subprocess
import sys

URL_RE = re.compile(r"https?://[^\s\"'<>)\]]+", re.IGNORECASE)

PARAM_COMMENT_RE = re.compile(r"^/\*\s*[A-Za-z_][A-Za-z0-9_]*\s*\*/$")

LICENSE_RE = re.compile(
    r"(?:"
    r"\bcopyright\b"
    r"|\(c\)\s*\d{4}"
    r"|\bSPDX-License-Identifier\b"
    r"|\blicensed under\b"
    r"|\bpermission notice\b"
    r"|\ball rights reserved\b"
    r"|\bredistribution and use\b"
    r"|\bTHE SOFTWARE IS PROVIDED\b"
    r"|\bWARRANTIES OF MERCHANTABILITY\b"
    r"|\bApache License\b"
    r"|\bMIT License\b"
    r"|\bBSD[- ]?[23][- ]Clause\b"
    r"|\bWide Open License\b"
    r"|\bPublic Domain\b"
    r"|\bUnlicense\b"
    r"|\bGNU (?:Affero |Lesser |Library )?General Public License\b"
    r"|\bPermission is hereby granted\b"
    r"|\bPermission to use, copy, modify\b"
    r"|\buse, copy and change\b"
    r"|\bOriginal code by\b"
    r"|\blicense:\s*(?:MIT|Apache|BSD|ISC|zlib|Zlib)\b"
    r"|\bin the public domain\b"
    r"|\babove copyright\b"
    r"|\bnotice (?:stays|shall be included|appear in all)\b"
    r"|\bported from\b"
    r"|\bTHIRD_PARTY\.md\b"
    r")",
    re.IGNORECASE,
)

DIRECTIVE_RE = re.compile(
    r"(?:"
    r"\bNOLINT(?:NEXTLINE|BEGIN|END)?\b"
    r"|\bclang-format\s+(?:off|on)\b"
    r"|\bnoqa\b"
    r"|\btype:\s*ignore\b"
    r"|\bpylint:\s*\w"
    r"|\beslint-(?:disable|enable)(?:-next-line|-line)?\b"
    r"|\bprettier-ignore\b"
    r"|^\s*#\s*shellcheck\s+(?:disable|enable|source|shell)="
    r"|\bpragma:\s*no\s+cover\b"
    r"|\bfmt:\s*(?:off|on|skip)\b"
    r"|\bisort:\s*\w"
    r"|\bmypy:\s*\w"
    r"|\bruff:\s*\w"
    r"|\bLCOV_EXCL_(?:START|STOP|LINE|BR_START|BR_STOP|BR_LINE)\b"
    r"|\bcppcheck-suppress\b"
    r"|\bcoverity\[\w"
    r"|\bnoinspection\b"
    r"|\bSuppressWarnings\b"
    r"|^\s*#\s*-\*-\s*coding[:=]\s*[-\w.]+\s*-\*-"
    r"|@ts-(?:ignore|expect-error|nocheck)\b"
    r"|^\s*(?://|#)\s*(?:profile|passes):\s*\S+"
    r"|^\s*#(?:Requires|region|endregion)\b"
    r")",
    re.IGNORECASE,
)

PO_DIRECTIVE_RE = re.compile(r"^\s*#(?:,|:\s)")

C_FAMILY_EXTS = {
    ".cpp", ".hpp", ".h", ".c", ".cc", ".cxx", ".m", ".mm",
    ".java", ".cs", ".js", ".mjs", ".ts", ".hlsl", ".hlsli",
    ".glsl", ".comp", ".vert", ".frag", ".metal", ".wgsl",
    ".rs", ".gdshader", ".gdshaderinc",
}
HASH_PY_EXTS = {".py"}
HASH_SH_EXTS = {".sh"}
PS1_EXTS = {".ps1"}
HASH_CMAKE_EXTS = {".cmake"}
HASH_YAML_EXTS = {".yml", ".yaml", ".toml"}
HASH_SIMPLE_EXTS = {".gitignore", ".gitattributes", ".po"}
XML_EXTS = {".xml", ".svg", ".html"}
INI_EXTS = {".ini"}

SKIP_PREFIXES = (
    ".git/",
    ".worktrees/",
    "build/",
    ".slash/",
    "tests/data/",
    "examples/import-",
    "examples/procedural-imports/godot/",
    "examples/unpack-",
    "examples/blender-scripts/game/tools/",
    "examples/imported-assets/game/props/",
    "examples/layer-stacks/props/",
    "examples/mesh-lods/models/",
    "examples/mesh-maps/props/",
    "examples/model-cleanup/source/",
    "examples/model-collision/source/",
    "examples/obj-models/models/",
    "examples/spline-mesh/models/",
    "examples/weathering/props/",
)
SKIP_EXACT = {
    "engine/render/shaders/fsr_easu.hlsl",
    "engine/render/shaders/fsr_rcas.hlsl",
    "examples/gameplay-code/src/game.cpp",
}
SKIP_FILES = {
    "AGENTS.md",
    "CLAUDE.md",
    "LICENSE",
    "THIRD_PARTY.md",
    "process_test.log",
}
SKIP_EXTS = {
    ".md", ".json", ".jsonl", ".txt", ".csv", ".expected",
    ".png", ".jpg", ".jpeg", ".bmp", ".ico", ".icns", ".webp", ".exr", ".ktx2",
    ".wav", ".ogg", ".mp3", ".ttf", ".otf", ".fbx", ".gltf", ".glb", ".blend",
    ".ies", ".uid", ".hterrain", ".inputactions", ".mixer", ".physicsMaterial2D",
    ".uproject", ".anim", ".asset", ".controller", ".mat", ".meta", ".prefab",
    ".terrainlayer", ".unity", ".clang-format", ".clang-tidy",
    ".obj", ".mtl", ".gd", ".godot", ".import", ".tscn", ".tres",
}


def file_kind(path: str):
    norm = path.replace("\\", "/")
    if norm in SKIP_EXACT:
        return None
    for p in SKIP_PREFIXES:
        if norm.startswith(p):
            return None
    base = os.path.basename(norm)
    if base in SKIP_FILES:
        return None
    if base == "CMakeLists.txt":
        return "cmake"
    if base == ".gitignore" or base == ".gitattributes":
        return "hash_line"
    if norm.endswith(".xml.in") or norm.endswith(".plist.in") or norm.endswith(".html.in"):
        return "xml"
    _, ext = os.path.splitext(base)
    ext = ext.lower()
    if ext in SKIP_EXTS:
        return None
    if ext in C_FAMILY_EXTS:
        return "c"
    if ext in HASH_PY_EXTS:
        return "py"
    if ext in HASH_SH_EXTS:
        return "sh"
    if ext in PS1_EXTS:
        return "ps1"
    if ext in HASH_CMAKE_EXTS:
        return "cmake"
    if ext in HASH_YAML_EXTS:
        return "yaml"
    if ext == ".po":
        return "po"
    if ext in HASH_SIMPLE_EXTS:
        return "hash_line"
    if ext in XML_EXTS:
        return "xml"
    if ext in INI_EXTS:
        return "ini"
    return None


def is_kept_single(text: str) -> bool:
    if URL_RE.search(text):
        return True
    if LICENSE_RE.search(text):
        return True
    if DIRECTIVE_RE.search(text):
        return True
    return False


def is_license_block(text: str) -> bool:
    return bool(LICENSE_RE.search(text))


def is_ident_char(ch: str) -> bool:
    return ch.isalnum() or ch in "_$"


def process_c_family(content: str, path: str):
    ext = os.path.splitext(path)[1].lower()
    is_cpp = ext in {".cpp", ".hpp", ".h", ".c", ".cc", ".cxx", ".m", ".mm", ".metal"}
    is_cs = ext == ".cs"
    is_js = ext in {".js", ".mjs", ".ts"}

    n = len(content)
    i = 0
    tokens = []

    while i < n:
        ch = content[i]

        if is_cpp and ch == "R" and i + 1 < n and content[i + 1] == '"':
            p_prev = content[i - 1] if i > 0 else " "
            if not is_ident_char(p_prev) or p_prev in {"u", "U", "L"}:
                start = i
                j = i + 2
                delim_end = content.find("(", j)
                if delim_end != -1 and delim_end - j <= 16:
                    delim = content[j:delim_end]
                    if all(c not in " \t\r\n)\\" for c in delim):
                        close_seq = ")" + delim + '"'
                        end_idx = content.find(close_seq, delim_end + 1)
                        if end_idx != -1:
                            end = end_idx + len(close_seq)
                            tokens.append(("code", content[start:end], start))
                            i = end
                            continue

        if is_cs and ch == "@" and i + 1 < n and content[i + 1] == '"':
            start = i
            i += 2
            while i < n:
                if content[i] == '"':
                    if i + 1 < n and content[i + 1] == '"':
                        i += 2
                        continue
                    i += 1
                    break
                i += 1
            tokens.append(("code", content[start:i], start))
            continue

        if is_cs and content[i:i + 3] == '"""':
            start = i
            j = i
            while j < n and content[j] == '"':
                j += 1
            qcount = j - start
            end_seq = '"' * qcount
            end_idx = content.find(end_seq, j)
            end = n if end_idx == -1 else end_idx + qcount
            tokens.append(("code", content[start:end], start))
            i = end
            continue

        if is_cs and ch == "$" and i + 1 < n and content[i + 1] == "@" and i + 2 < n and content[i + 2] == '"':
            start = i
            i += 3
            while i < n:
                if content[i] == '"':
                    if i + 1 < n and content[i + 1] == '"':
                        i += 2
                        continue
                    i += 1
                    break
                i += 1
            tokens.append(("code", content[start:i], start))
            continue

        if ch == '"':
            start = i
            i += 1
            while i < n:
                if content[i] == "\\":
                    i += 2
                    continue
                if content[i] == '"':
                    i += 1
                    break
                if content[i] == "\n" and not is_js:
                    break
                i += 1
            tokens.append(("code", content[start:i], start))
            continue

        if ch == "'":
            if is_cpp and i > 0 and content[i - 1].isalnum():
                if i + 1 < n and content[i + 1].isalnum():
                    tokens.append(("code", ch, i))
                    i += 1
                    continue
            start = i
            i += 1
            while i < n:
                if content[i] == "\\":
                    i += 2
                    continue
                if content[i] == "'":
                    i += 1
                    break
                if content[i] == "\n":
                    break
                i += 1
            tokens.append(("code", content[start:i], start))
            continue

        if is_js and ch == "`":
            start = i
            i += 1
            while i < n:
                if content[i] == "\\":
                    i += 2
                    continue
                if content[i] == "`":
                    i += 1
                    break
                i += 1
            tokens.append(("code", content[start:i], start))
            continue

        if ch == "/" and i + 1 < n and content[i + 1] == "/":
            start = i
            i += 2
            while i < n:
                nl = content.find("\n", i)
                if nl == -1:
                    i = n
                    break
                if nl > i and content[nl - 1] == "\\":
                    i = nl + 1
                    continue
                i = nl
                break
            tokens.append(("line_comment", content[start:i], start))
            continue

        if ch == "/" and i + 1 < n and content[i + 1] == "*":
            start = i
            end_idx = content.find("*/", i + 2)
            end = n if end_idx == -1 else end_idx + 2
            tokens.append(("block_comment", content[start:end], start))
            i = end
            continue

        code_start = i
        i += 1
        while i < n:
            c = content[i]
            if c in {'"', "'", "/"}:
                break
            if is_cpp and c == "R" and i + 1 < n and content[i + 1] == '"':
                break
            if is_cs and c in {"@", "$"}:
                break
            if is_js and c == "`":
                break
            i += 1
        tokens.append(("code", content[code_start:i], code_start))

    out_parts = []
    removed = []

    line_starts = [0]
    for idx, ch in enumerate(content):
        if ch == "\n":
            line_starts.append(idx + 1)

    def offset_to_line(off: int) -> int:
        lo, hi = 0, len(line_starts) - 1
        while lo <= hi:
            mid = (lo + hi) // 2
            if line_starts[mid] <= off:
                lo = mid + 1
            else:
                hi = mid - 1
        return hi + 1

    def is_line_only_start(tok_idx: int) -> bool:
        off = tokens[tok_idx][2]
        line_begin = content.rfind("\n", 0, off) + 1
        return content[line_begin:off].strip(" \t\r") == ""

    def is_line_only_end(tok_idx: int) -> bool:
        end_off = tokens[tok_idx][2] + len(tokens[tok_idx][1])
        line_end = content.find("\n", end_off)
        if line_end == -1:
            line_end = n
        return content[end_off:line_end].strip(" \t\r") == ""

    keep_indices = set()
    idx = 0
    while idx < len(tokens):
        t_kind, t_text, _ = tokens[idx]
        if t_kind == "line_comment" and is_line_only_start(idx):
            run = [idx]
            j = idx + 1
            while j < len(tokens):
                if tokens[j][0] == "code" and tokens[j][1].strip(" \t\r\n") == "" and tokens[j][1].count("\n") <= 1:
                    if j + 1 < len(tokens) and tokens[j + 1][0] == "line_comment" and is_line_only_start(j + 1):
                        run.append(j + 1)
                        j += 2
                        continue
                break
            combined = "\n".join(tokens[k][1] for k in run)
            if is_license_block(combined):
                keep_indices.update(run)
            idx = j
            continue
        idx += 1

    for idx, (t_kind, t_text, t_off) in enumerate(tokens):
        if t_kind == "code":
            out_parts.append(t_text)
            continue

        is_param = (
            t_kind == "block_comment"
            and not is_line_only_start(idx)
            and bool(PARAM_COMMENT_RE.match(t_text))
        )
        kept = idx in keep_indices or is_kept_single(t_text) or is_param
        if kept:
            out_parts.append(t_text)
            continue

        removed.append((offset_to_line(t_off), t_text))

        if t_kind == "line_comment":
            if is_line_only_start(idx):
                out_parts.append("\x00DROP_LINE\x00")
            else:
                if out_parts:
                    out_parts[-1] = out_parts[-1].rstrip(" \t")
        else:
            if is_line_only_start(idx) and is_line_only_end(idx):
                out_parts.append("\x00DROP_LINE\x00")
            else:
                prev_c = out_parts[-1][-1] if out_parts and out_parts[-1] else ""
                next_c = tokens[idx + 1][1][0] if idx + 1 < len(tokens) and tokens[idx + 1][1] else ""
                if is_ident_char(prev_c) and is_ident_char(next_c):
                    out_parts.append(" ")
                elif prev_c == "/" and next_c in {"*", "/"}:
                    out_parts.append(" ")
                elif not is_line_only_start(idx) and is_line_only_end(idx):
                    if out_parts:
                        out_parts[-1] = out_parts[-1].rstrip(" \t")

    rebuilt = "".join(out_parts)
    if "\x00DROP_LINE\x00" in rebuilt:
        lines = rebuilt.splitlines(keepends=True)
        cleaned = []
        for line in lines:
            if "\x00DROP_LINE\x00" in line:
                stripped = line.replace("\x00DROP_LINE\x00", "")
                if stripped.strip(" \t\r\n") == "":
                    continue
                cleaned.append(stripped)
            else:
                cleaned.append(line)
        rebuilt = "".join(cleaned)
    return rebuilt, removed


def split_python_tokens(content: str):
    n = len(content)
    i = 0
    out = []
    while i < n:
        ch = content[i]
        if ch in "rRbBuUfF" and i + 1 < n and content[i + 1] in {'"', "'"}:
            start = i
            i += 1
            ch = content[i]
        elif ch in "rRbBuUfF" and i + 2 < n and content[i + 1] in "rRbBuUfF" and content[i + 2] in {'"', "'"}:
            start = i
            i += 2
            ch = content[i]
        else:
            start = i

        if ch in {'"', "'"}:
            if content[i:i + 3] == ch * 3:
                q = ch * 3
                i += 3
                while i < n:
                    if content[i] == "\\":
                        i += 2
                        continue
                    if content[i:i + 3] == q:
                        i += 3
                        break
                    i += 1
                out.append(("code", content[start:i], start))
                continue
            q = ch
            i += 1
            while i < n:
                if content[i] == "\\":
                    i += 2
                    continue
                if content[i] == q:
                    i += 1
                    break
                if content[i] == "\n":
                    break
                i += 1
            out.append(("code", content[start:i], start))
            continue

        if ch == "#":
            start = i
            nl = content.find("\n", i)
            i = n if nl == -1 else nl
            out.append(("comment", content[start:i], start))
            continue

        code_start = i
        i += 1
        while i < n:
            if content[i] in {'#', '"', "'", 'r', 'R', 'b', 'B', 'u', 'U', 'f', 'F'}:
                break
            i += 1
        out.append(("code", content[code_start:i], code_start))
    return out


def process_python(content: str):
    tokens = split_python_tokens(content)
    line_starts = [0]
    for idx, ch in enumerate(content):
        if ch == "\n":
            line_starts.append(idx + 1)

    def off_line(off):
        lo, hi = 0, len(line_starts) - 1
        while lo <= hi:
            m = (lo + hi) // 2
            if line_starts[m] <= off:
                lo = m + 1
            else:
                hi = m - 1
        return hi + 1

    def is_line_only(tok_idx):
        off = tokens[tok_idx][2]
        lb = content.rfind("\n", 0, off) + 1
        return content[lb:off].strip(" \t\r") == ""

    keep_idx = set()
    idx = 0
    while idx < len(tokens):
        if tokens[idx][0] == "comment" and is_line_only(idx):
            run = [idx]
            j = idx + 1
            while j < len(tokens):
                if tokens[j][0] == "code" and tokens[j][1].strip(" \t\r\n") == "" and tokens[j][1].count("\n") <= 1:
                    if j + 1 < len(tokens) and tokens[j + 1][0] == "comment" and is_line_only(j + 1):
                        run.append(j + 1)
                        j += 2
                        continue
                break
            if is_license_block("\n".join(tokens[k][1] for k in run)):
                keep_idx.update(run)
            idx = j
            continue
        idx += 1

    out_parts = []
    removed = []
    for idx, (tk, tt, to) in enumerate(tokens):
        if tk == "code":
            out_parts.append(tt)
            continue
        if (to == 0 and tt.startswith("#!")) or idx in keep_idx or is_kept_single(tt):
            out_parts.append(tt)
            continue
        removed.append((off_line(to), tt))
        if is_line_only(idx):
            out_parts.append("\x00DROP_LINE\x00")
        else:
            if out_parts:
                out_parts[-1] = out_parts[-1].rstrip(" \t")
    rebuilt = "".join(out_parts)
    if "\x00DROP_LINE\x00" in rebuilt:
        rebuilt = "".join(
            l for l in rebuilt.splitlines(keepends=True) if "\x00DROP_LINE\x00" not in l
        )
    return rebuilt, removed


def process_cmake(content: str):
    n = len(content)
    i = 0
    tokens = []
    while i < n:
        ch = content[i]
        if ch == '"':
            start = i
            i += 1
            while i < n:
                if content[i] == "\\":
                    i += 2
                    continue
                if content[i] == '"':
                    i += 1
                    break
                i += 1
            tokens.append(("code", content[start:i], start))
            continue
        if ch == "[":
            eq_end = i + 1
            while eq_end < n and content[eq_end] == "=":
                eq_end += 1
            if eq_end < n and content[eq_end] == "[":
                close_seq = "]" + ("=" * (eq_end - i - 1)) + "]"
                end_idx = content.find(close_seq, eq_end + 1)
                end = n if end_idx == -1 else end_idx + len(close_seq)
                tokens.append(("code", content[i:end], i))
                i = end
                continue
        if ch == "#":
            if i + 1 < n and content[i + 1] == "[":
                eq_end = i + 2
                while eq_end < n and content[eq_end] == "=":
                    eq_end += 1
                if eq_end < n and content[eq_end] == "[":
                    close_seq = "]" + ("=" * (eq_end - i - 2)) + "]"
                    end_idx = content.find(close_seq, eq_end + 1)
                    end = n if end_idx == -1 else end_idx + len(close_seq)
                    tokens.append(("block_comment", content[i:end], i))
                    i = end
                    continue
            start = i
            nl = content.find("\n", i)
            i = n if nl == -1 else nl
            tokens.append(("comment", content[start:i], start))
            continue
        start = i
        i += 1
        while i < n and content[i] not in {'"', '[', '#'}:
            i += 1
        tokens.append(("code", content[start:i], start))

    line_starts = [0]
    for idx, ch in enumerate(content):
        if ch == "\n":
            line_starts.append(idx + 1)

    def off_line(off):
        lo, hi = 0, len(line_starts) - 1
        while lo <= hi:
            m = (lo + hi) // 2
            if line_starts[m] <= off:
                lo = m + 1
            else:
                hi = m - 1
        return hi + 1

    def is_line_only(tok_idx):
        off = tokens[tok_idx][2]
        lb = content.rfind("\n", 0, off) + 1
        return content[lb:off].strip(" \t\r") == ""

    def is_line_only_end(tok_idx):
        end_off = tokens[tok_idx][2] + len(tokens[tok_idx][1])
        le = content.find("\n", end_off)
        if le == -1:
            le = n
        return content[end_off:le].strip(" \t\r") == ""

    keep_idx = set()
    idx = 0
    while idx < len(tokens):
        if tokens[idx][0] == "comment" and is_line_only(idx):
            run = [idx]
            j = idx + 1
            while j < len(tokens):
                if tokens[j][0] == "code" and tokens[j][1].strip(" \t\r\n") == "" and tokens[j][1].count("\n") <= 1:
                    if j + 1 < len(tokens) and tokens[j + 1][0] == "comment" and is_line_only(j + 1):
                        run.append(j + 1)
                        j += 2
                        continue
                break
            if is_license_block("\n".join(tokens[k][1] for k in run)):
                keep_idx.update(run)
            idx = j
            continue
        idx += 1

    out_parts = []
    removed = []
    for idx, (tk, tt, to) in enumerate(tokens):
        if tk == "code":
            out_parts.append(tt)
            continue
        if idx in keep_idx or is_kept_single(tt):
            out_parts.append(tt)
            continue
        removed.append((off_line(to), tt))
        if tk == "comment":
            if is_line_only(idx):
                out_parts.append("\x00DROP_LINE\x00")
            else:
                if out_parts:
                    out_parts[-1] = out_parts[-1].rstrip(" \t")
        else:
            if is_line_only(idx) and is_line_only_end(idx):
                out_parts.append("\x00DROP_LINE\x00")
            else:
                out_parts.append("")
    rebuilt = "".join(out_parts)
    if "\x00DROP_LINE\x00" in rebuilt:
        rebuilt = "".join(
            l for l in rebuilt.splitlines(keepends=True) if "\x00DROP_LINE\x00" not in l
        )
    return rebuilt, removed


def process_ps1(content: str):
    n = len(content)
    i = 0
    tokens = []
    while i < n:
        ch = content[i]
        if content[i:i + 2] == "<#":
            end_idx = content.find("#>", i + 2)
            end = n if end_idx == -1 else end_idx + 2
            tokens.append(("block_comment", content[i:end], i))
            i = end
            continue
        if content[i:i + 3] in {"@'\n", '@"\n'} or content[i:i + 4] in {"@'\r\n", '@"\r\n'}:
            close_ch = content[i + 1]
            nl = content.find("\n", i)
            end_marker = "\n" + close_ch + "@"
            end_idx = content.find(end_marker, nl)
            end = n if end_idx == -1 else end_idx + len(end_marker)
            tokens.append(("code", content[i:end], i))
            i = end
            continue
        if ch == "'":
            start = i
            i += 1
            while i < n:
                if content[i] == "'":
                    if i + 1 < n and content[i + 1] == "'":
                        i += 2
                        continue
                    i += 1
                    break
                i += 1
            tokens.append(("code", content[start:i], start))
            continue
        if ch == '"':
            start = i
            i += 1
            while i < n:
                if content[i] == "`":
                    i += 2
                    continue
                if content[i] == '"':
                    if i + 1 < n and content[i + 1] == '"':
                        i += 2
                        continue
                    i += 1
                    break
                i += 1
            tokens.append(("code", content[start:i], start))
            continue
        if ch == "#":
            if i == 0 or content[i - 1] in " \t\r\n;(){}|&":
                start = i
                nl = content.find("\n", i)
                i = n if nl == -1 else nl
                tokens.append(("comment", content[start:i], start))
                continue
            tokens.append(("code", ch, i))
            i += 1
            continue
        start = i
        i += 1
        while i < n and content[i] not in {'<', '@', "'", '"', '#'}:
            i += 1
        tokens.append(("code", content[start:i], start))

    line_starts = [0]
    for idx, ch in enumerate(content):
        if ch == "\n":
            line_starts.append(idx + 1)

    def off_line(off):
        lo, hi = 0, len(line_starts) - 1
        while lo <= hi:
            m = (lo + hi) // 2
            if line_starts[m] <= off:
                lo = m + 1
            else:
                hi = m - 1
        return hi + 1

    def is_line_only(tok_idx):
        off = tokens[tok_idx][2]
        lb = content.rfind("\n", 0, off) + 1
        return content[lb:off].strip(" \t\r") == ""

    def is_line_only_end(tok_idx):
        end_off = tokens[tok_idx][2] + len(tokens[tok_idx][1])
        le = content.find("\n", end_off)
        if le == -1:
            le = n
        return content[end_off:le].strip(" \t\r") == ""

    out_parts = []
    removed = []
    for idx, (tk, tt, to) in enumerate(tokens):
        if tk == "code":
            out_parts.append(tt)
            continue
        if is_kept_single(tt):
            out_parts.append(tt)
            continue
        removed.append((off_line(to), tt))
        if tk == "comment":
            if is_line_only(idx):
                out_parts.append("\x00DROP_LINE\x00")
            elif out_parts:
                out_parts[-1] = out_parts[-1].rstrip(" \t")
        else:
            if is_line_only(idx) and is_line_only_end(idx):
                out_parts.append("\x00DROP_LINE\x00")
    rebuilt = "".join(out_parts)
    if "\x00DROP_LINE\x00" in rebuilt:
        rebuilt = "".join(
            l for l in rebuilt.splitlines(keepends=True) if "\x00DROP_LINE\x00" not in l
        )
    return rebuilt, removed


def find_sh_comment_positions(lines):
    c_positions = []
    quote_stack = []
    heredoc_delim = None
    heredoc_strip_tabs = False
    arith_depth = 0

    for line in lines:
        if heredoc_delim is not None:
            check = line.lstrip("\t") if heredoc_strip_tabs else line
            if check.rstrip("\r\n") == heredoc_delim:
                heredoc_delim = None
            c_positions.append(-1)
            continue

        pos = -1
        i = 0
        ln = len(line)
        while i < ln:
            c = line[i]
            mode = quote_stack[-1] if quote_stack else None

            if mode == "sq":
                if c == "'":
                    quote_stack.pop()
                i += 1
                continue

            if mode == "dq":
                if c == "\\":
                    i += 2
                    continue
                if c == '"':
                    quote_stack.pop()
                    i += 1
                    continue
                if line[i:i + 3] == "$((":
                    quote_stack.append("arith")
                    arith_depth += 1
                    i += 3
                    continue
                if line[i:i + 2] == "$(":
                    quote_stack.append("cmd")
                    i += 2
                    continue
                i += 1
                continue

            if mode == "arith":
                if line[i:i + 2] == "))":
                    quote_stack.pop()
                    arith_depth = max(0, arith_depth - 1)
                    i += 2
                    continue
                if line[i:i + 2] == "((":
                    quote_stack.append("arith")
                    arith_depth += 1
                    i += 2
                    continue
                i += 1
                continue

            if c == "\\":
                i += 2
                continue
            if c == "'":
                quote_stack.append("sq")
                i += 1
                continue
            if c == '"':
                quote_stack.append("dq")
                i += 1
                continue
            if line[i:i + 3] == "$((":
                quote_stack.append("arith")
                arith_depth += 1
                i += 3
                continue
            if line[i:i + 2] == "$(":
                quote_stack.append("cmd")
                i += 2
                continue
            if mode == "cmd" and c == ")":
                quote_stack.pop()
                i += 1
                continue
            if mode in (None, "cmd") and arith_depth == 0 and line[i:i + 2] == "<<":
                j = i + 2
                strip_t = False
                if j < ln and line[j] == "-":
                    strip_t = True
                    j += 1
                while j < ln and line[j] in " \t":
                    j += 1
                if j < ln and line[j] != "<":
                    m = re.match(r"""(?:'([^']+)'|"([^"]+)"|\\?([A-Za-z_][A-Za-z0-9_]*))""", line[j:])
                    if m:
                        heredoc_delim = m.group(1) or m.group(2) or m.group(3)
                        heredoc_strip_tabs = strip_t
                        i = j + m.end()
                        continue
            if c == "#":
                if i == 0 or line[i - 1] in " \t;&|()":
                    pos = i
                    break
            i += 1
        c_positions.append(pos)
    return c_positions


def process_sh(content: str):
    lines = content.splitlines(keepends=True)
    c_positions = find_sh_comment_positions(lines)

    keep_lines = set()
    idx = 0
    while idx < len(lines):
        pos = c_positions[idx]
        if pos != -1 and lines[idx][:pos].strip(" \t") == "":
            run = [idx]
            j = idx + 1
            while j < len(lines) and c_positions[j] != -1 and lines[j][:c_positions[j]].strip(" \t") == "":
                run.append(j)
                j += 1
            if is_license_block("".join(lines[k][c_positions[k]:] for k in run)):
                keep_lines.update(run)
            idx = j
            continue
        idx += 1

    out_lines = []
    removed = []
    for idx, line in enumerate(lines):
        pos = c_positions[idx]
        if pos == -1:
            out_lines.append(line)
            continue
        comment_text = line[pos:].rstrip("\r\n")
        eol = line[len(line.rstrip("\r\n")):]
        is_shebang = idx == 0 and pos == 0 and comment_text.startswith("#!")
        if is_shebang or idx in keep_lines or is_kept_single(comment_text):
            out_lines.append(line)
            continue
        removed.append((idx + 1, comment_text))
        prefix = line[:pos]
        if prefix.strip(" \t") == "":
            continue
        out_lines.append(prefix.rstrip(" \t") + eol)
    return "".join(out_lines), removed


def process_yaml(content: str):
    lines = content.splitlines(keepends=True)
    c_positions = [-1] * len(lines)
    block_indent = None
    block_is_shell = False
    block_indices = []
    block_inner_lines = []

    def flush_block():
        nonlocal block_indent, block_is_shell, block_indices, block_inner_lines
        if block_is_shell and block_indices:
            sh_positions = find_sh_comment_positions(block_inner_lines)
            for (line_i, indent), sp in zip(block_indices, sh_positions):
                if sp != -1:
                    c_positions[line_i] = indent + sp
        block_indent = None
        block_is_shell = False
        block_indices = []
        block_inner_lines = []

    for idx, line in enumerate(lines):
        stripped_eol = line.rstrip("\r\n")
        if block_indent is not None:
            if stripped_eol.strip(" \t") == "":
                block_indices.append((idx, 0))
                block_inner_lines.append("\n")
                continue
            cur_indent = len(stripped_eol) - len(stripped_eol.lstrip(" "))
            if cur_indent <= block_indent:
                flush_block()
            else:
                block_indices.append((idx, cur_indent))
                block_inner_lines.append(stripped_eol[cur_indent:] + "\n")
                continue

        in_sq = False
        in_dq = False
        pos = -1
        i = 0
        while i < len(line):
            c = line[i]
            if in_dq:
                if c == "\\":
                    i += 2
                    continue
                if c == '"':
                    in_dq = False
            elif in_sq:
                if c == "'":
                    if i + 1 < len(line) and line[i + 1] == "'":
                        i += 2
                        continue
                    in_sq = False
            else:
                if c == '"':
                    in_dq = True
                elif c == "'":
                    in_sq = True
                elif c == "#" and (i == 0 or line[i - 1] in " \t"):
                    if i + 1 < len(line) and line[i + 1] == "!" and line[:i].strip() == "":
                        break
                    pos = i
                    break
            i += 1
        c_positions[idx] = pos
        code_part = stripped_eol if pos == -1 else stripped_eol[:pos].rstrip(" \t")
        m_blk = re.search(r"([A-Za-z0-9_-]+):\s*[|>][+-]?\d*$", code_part)
        if m_blk:
            block_indent = len(code_part) - len(code_part.lstrip(" "))
            block_is_shell = m_blk.group(1) == "run"
            block_indices = []
            block_inner_lines = []
    if block_indent is not None:
        flush_block()

    keep_lines = set()
    idx = 0
    while idx < len(lines):
        pos = c_positions[idx]
        if pos != -1 and lines[idx][:pos].strip(" \t") == "":
            run = [idx]
            j = idx + 1
            while j < len(lines) and c_positions[j] != -1 and lines[j][:c_positions[j]].strip(" \t") == "":
                run.append(j)
                j += 1
            if is_license_block("".join(lines[k][c_positions[k]:] for k in run)):
                keep_lines.update(run)
            idx = j
            continue
        idx += 1

    out_lines = []
    removed = []
    for idx, line in enumerate(lines):
        pos = c_positions[idx]
        if pos == -1:
            out_lines.append(line)
            continue
        comment_text = line[pos:].rstrip("\r\n")
        eol = line[len(line.rstrip("\r\n")):]
        is_shebang = idx == 0 and pos == 0 and comment_text.startswith("#!")
        if is_shebang or idx in keep_lines or is_kept_single(comment_text):
            out_lines.append(line)
            continue
        removed.append((idx + 1, comment_text))
        prefix = line[:pos]
        if prefix.strip(" \t") == "":
            continue
        out_lines.append(prefix.rstrip(" \t") + eol)
    return "".join(out_lines), removed


def process_simple_lines(content: str, kind: str):
    lines = content.splitlines(keepends=True)
    comment_char = ";" if kind == "ini" else "#"
    c_positions = []
    for line in lines:
        stripped = line.lstrip(" \t")
        if stripped.startswith(comment_char) and not (kind == "hash_line" and stripped.startswith("\\#")):
            c_positions.append(len(line) - len(stripped))
        else:
            c_positions.append(-1)

    keep_lines = set()
    idx = 0
    while idx < len(lines):
        pos = c_positions[idx]
        if pos != -1 and lines[idx][:pos].strip(" \t") == "":
            run = [idx]
            j = idx + 1
            while j < len(lines) and c_positions[j] != -1 and lines[j][:c_positions[j]].strip(" \t") == "":
                run.append(j)
                j += 1
            if is_license_block("".join(lines[k][c_positions[k]:] for k in run)):
                keep_lines.update(run)
            idx = j
            continue
        idx += 1

    out_lines = []
    removed = []
    for idx, line in enumerate(lines):
        pos = c_positions[idx]
        if pos == -1:
            out_lines.append(line)
            continue
        comment_text = line[pos:].rstrip("\r\n")
        is_shebang = idx == 0 and pos == 0 and comment_text.startswith("#!")
        is_po_dir = kind == "po" and bool(PO_DIRECTIVE_RE.match(comment_text))
        if is_shebang or is_po_dir or idx in keep_lines or is_kept_single(comment_text):
            out_lines.append(line)
            continue
        removed.append((idx + 1, comment_text))
    return "".join(out_lines), removed


def process_xml(content: str):
    removed = []
    pat = re.compile(r"<!--(.*?)-->", re.DOTALL)

    def repl(m):
        full = m.group(0)
        if is_kept_single(full):
            return full
        lineno = content[:m.start()].count("\n") + 1
        removed.append((lineno, full))
        line_begin = content.rfind("\n", 0, m.start()) + 1
        line_end = content.find("\n", m.end())
        if line_end == -1:
            line_end = len(content)
        if content[line_begin:m.start()].strip(" \t\r") == "" and content[m.end():line_end].strip(" \t\r") == "":
            return "\x00DROP_LINE\x00"
        return ""

    rebuilt = pat.sub(repl, content)
    if "\x00DROP_LINE\x00" in rebuilt:
        rebuilt = "".join(
            l for l in rebuilt.splitlines(keepends=True) if "\x00DROP_LINE\x00" not in l
        )
    return rebuilt, removed


def process_file(path: str):
    kind = file_kind(path)
    if kind is None:
        return None, []
    try:
        with open(path, "rb") as f:
            raw = f.read()
        content = raw.decode("utf-8")
    except (OSError, UnicodeDecodeError):
        return None, []
    if kind == "c":
        return process_c_family(content, path)
    if kind == "xml":
        return process_xml(content)
    if kind == "py":
        return process_python(content)
    if kind == "cmake":
        return process_cmake(content)
    if kind == "sh":
        return process_sh(content)
    if kind == "ps1":
        return process_ps1(content)
    if kind == "yaml":
        return process_yaml(content)
    return process_simple_lines(content, kind)


def tracked_files():
    out = subprocess.check_output(["git", "ls-files"], text=True)
    return [line for line in out.splitlines() if line]


def main() -> int:
    parser = argparse.ArgumentParser()
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true")
    mode.add_argument("--strip", action="store_true")
    mode.add_argument("--dry-run", action="store_true")
    parser.add_argument("files", nargs="*")
    args = parser.parse_args()

    files = args.files if args.files else tracked_files()
    total_files_hit = 0
    total_comments = 0
    for path in files:
        if not os.path.isfile(path):
            continue
        rebuilt, removed = process_file(path)
        if not removed:
            continue
        total_files_hit += 1
        total_comments += len(removed)
        if args.strip:
            with open(path, "wb") as f:
                f.write(rebuilt.encode("utf-8"))
        elif args.dry_run:
            pass
        else:
            for lineno, text in removed[:20]:
                snippet = text.splitlines()[0][:100]
                print(f"{path}:{lineno}: non-URL comment: {snippet}")
            if len(removed) > 20:
                print(f"{path}: ... and {len(removed) - 20} more")

    if args.strip:
        print(f"Stripped {total_comments} comments across {total_files_hit} files.")
        return 0
    if args.dry_run:
        print(f"Would strip {total_comments} comments across {total_files_hit} files.")
        return 0
    if total_comments > 0:
        print(f"\nFound {total_comments} disallowed non-URL comments across {total_files_hit} files.", file=sys.stderr)
        return 1
    print("OK: all comments contain URLs (or are kept license/shebang/tool directives).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
