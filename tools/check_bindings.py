#!/usr/bin/env python3
"""Static cross-check of the Geode glue against the Geometry Dash bindings (.bro files).

The glue cannot be compiled without Windows/Android toolchains, so this script catches the most
common blind-coding mistakes instead:

  * a hook (`$modify(Name, Base)` + member function) whose function does not exist in `Base`
    (or its parents), has a different parameter list, or has no Windows address;
  * a `->m_field` / `.m_field` access that exists in no bound class at all (typos), and the
    fields in MANIFEST_FIELDS that must exist in one specific class (with inheritance);
  * functions in MANIFEST_CALLS that the glue calls on game classes.

Usage:
    check_bindings.py check <bindings-dir> <source-dir> [--platform win|mac|ios|android]
    check_bindings.py show  <bindings-dir> <Class> [substring]

<bindings-dir> is the folder that holds GeometryDash.bro and Cocos2d.bro, e.g.
`geode-sdk/bindings/bindings/2.2091`.
"""
from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

# --------------------------------------------------------------------------------------------
# what the glue relies on (kept next to the checker so a failed check says exactly what broke)
# --------------------------------------------------------------------------------------------

MANIFEST_FIELDS = {
    "GJBaseGameLayer": [
        "m_player1", "m_player2", "m_gameState", "m_levelSettings", "m_extraDelta", "m_started",
        "m_levelEndAnimationStarted", "m_queuedButtons", "m_randomSeed", "m_isPlatformer", "m_level",
        "m_levelLength", "m_anticheatSpike", "m_isPracticeMode", "m_attempts", "m_objects",
    ],
    "EnhancedGameObject": ["m_activated", "m_activatedByPlayer1", "m_activatedByPlayer2", "m_isMultiActivate"],
    "PlayLayer": ["m_level", "m_levelLength", "m_checkpointArray"],
    "GameObject": ["m_objectID", "m_objectType", "m_lastPosition"],
    "CheckpointObject": ["m_player1Checkpoint", "m_player2Checkpoint"],
    "GJGameState": ["m_currentProgress", "m_timeWarp", "m_isDualMode"],
    "LevelSettingsObject": ["m_platformerMode", "m_twoPlayerMode"],
    "PlayerObject": [
        "m_isShip", "m_isBird", "m_isBall", "m_isDart", "m_isRobot", "m_isSpider", "m_isSwing",
        "m_isDead", "m_isUpsideDown", "m_isOnGround", "m_yVelocity", "m_holdingButtons",
        "m_playerSpeed", "m_vehicleSize", "m_position",
        "m_isDashing", "m_dashX", "m_dashY", "m_dashAngle", "m_dashStartTime", "m_dashRing", "m_jumpBuffered",
        "m_stateRingJump", "m_wasJumpBuffered", "m_wasRobotJump", "m_stateJumpBuffered", "m_statePreJump",
        "m_touchedRing", "m_touchedCustomRing", "m_touchedGravityPortal", "m_touchedPad",
        "m_ringJumpedSincePress", "m_usedRingThisStep", "m_usedRings", "m_touchedRings",
    ],
    "GJGameLevel": ["m_levelID", "m_levelName"],
    "FMODAudioEngine": ["m_musicVolume", "m_sfxVolume"],
    "CCMenuItemSpriteExtra": ["m_animationEnabled"],
}

# (class, function name, parameter count) - every game function the glue calls or hooks
MANIFEST_CALLS = [
    ("GameObject", "getObjectRect", 0),
    ("GJBaseGameLayer", "handleButton", 3),
    ("GJBaseGameLayer", "processCommands", 3),
    ("GJBaseGameLayer", "update", 1),
    ("PlayLayer", "resetLevel", 0),
    ("PlayLayer", "resetLevelFromStart", 0),
    ("PlayLayer", "createCheckpoint", 0),
    ("PlayLayer", "loadFromCheckpoint", 1),
    ("PlayLayer", "destroyPlayer", 2),
    ("PlayerObject", "loadFromCheckpoint", 1),
    ("PlayLayer", "levelComplete", 0),
    ("PlayLayer", "playEndAnimationToPos", 1),
    ("PlayLayer", "playPlatformerEndAnimationToPos", 2),
    ("PlayLayer", "pauseGame", 1),
    ("PlayLayer", "onQuit", 0),
    ("PlayLayer", "setupHasCompleted", 0),
    ("PauseLayer", "customSetup", 0),
    ("PauseLayer", "onResume", 1),
    ("ButtonSprite", "create", 8),
    ("ButtonSprite", "updateBGImage", 1),
    ("ButtonSprite", "setString", 1),
]

# Function names the glue is allowed to define inside a $modify class without them being hooks.
NOT_HOOKS = {"onModify", "init", "create", "getInstance", "get", "fields", "Fields"}

# --------------------------------------------------------------------------------------------
# .bro parsing
# --------------------------------------------------------------------------------------------


@dataclass
class Func:
    name: str
    ret: str
    params: list[str]
    addr: str  # raw text after '=' or ''
    static: bool = False
    virtual: bool = False

    def has(self, platform: str) -> bool:
        a = self.addr
        if platform == "win":
            return bool(re.search(r"\bwin\s+(0x[0-9a-fA-F]+|inline)", a))
        if platform == "mac":
            return bool(re.search(r"\b(imac|m1)\s+(0x[0-9a-fA-F]+|inline)", a))
        if platform == "ios":
            return bool(re.search(r"\bios\s+(0x[0-9a-fA-F]+|inline)", a))
        return False


@dataclass
class Cls:
    name: str
    parents: list[str]
    fields: dict[str, str] = field(default_factory=dict)
    funcs: dict[str, list[Func]] = field(default_factory=dict)
    link_android: bool = False


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def split_params(s: str) -> list[str]:
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch in "<([":
            depth += 1
        elif ch in ">)]":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def param_type(p: str) -> str:
    """'cocos2d::CCObject* sender' -> 'cocos2d::CCObject*' (best effort, ignores default values)."""
    p = p.split("=")[0].strip()
    m = re.match(r"(.*?)(\s+|(?<=[*&]))([A-Za-z_]\w*)$", p)
    if m and not re.fullmatch(r"(const|unsigned|int|long|short|char|bool|float|double|signed)", p.strip()):
        head = m.group(1).strip()
        if head and not head.endswith(("::", "<", ",")):
            return norm_type(head)
    return norm_type(p)


def norm_type(t: str) -> str:
    t = re.sub(r"\bconst\b", "", t)
    t = re.sub(r"\s+", "", t)
    t = t.replace("cocos2d::", "").replace("geode::", "").replace("std::", "")
    return t


def parse_bro(path: Path, classes: dict[str, Cls]) -> None:
    text = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
    pos = 0
    header = re.compile(r"((?:\[\[[^\]]*\]\]\s*)*)\bclass\s+([A-Za-z_][\w:]*)\s*(?::\s*([^{;]+?))?\s*\{")
    while True:
        m = header.search(text, pos)
        if not m:
            break
        attrs, name, parents = m.group(1) or "", m.group(2), m.group(3)
        depth, i = 1, m.end()
        while i < len(text) and depth:
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
            i += 1
        body = text[m.end() : i - 1]
        pos = i
        plist = []
        if parents:
            for p in split_params(parents):
                p = re.sub(r"\b(public|private|protected)\b", "", p).strip()
                if p:
                    plist.append(p)
        c = classes.setdefault(name.split("::")[-1], Cls(name, plist))
        c.parents = plist or c.parents
        c.link_android = c.link_android or "link(android" in attrs.replace(" ", "")
        parse_body(body, c)


def parse_body(body: str, c: Cls) -> None:
    body = re.sub(r"\[\[[^\]]*\]\]", "", body)
    for stmt in body.split(";"):
        s = " ".join(stmt.split())
        if not s:
            continue
        if "(" in s and not s.startswith(("std::function", "using")):
            m = re.match(r"(?P<pre>.*?)(?P<name>~?[A-Za-z_]\w*|operator\S+)\s*\((?P<params>.*)\)\s*(?:const\s*)?(?:=\s*(?P<addr>.*))?$", s)
            if not m:
                continue
            pre = m.group("pre")
            static = bool(re.search(r"\bstatic\b", pre))
            virtual = bool(re.search(r"\bvirtual\b", pre))
            ret = re.sub(r"\b(static|virtual|inline)\b", "", pre).strip()
            params = split_params(m.group("params"))
            f = Func(m.group("name"), ret, [param_type(p) for p in params], (m.group("addr") or "").strip(), static, virtual)
            c.funcs.setdefault(f.name, []).append(f)
        else:
            m = re.match(r"(?P<type>.+?)\s+\*?&?\s*(?P<name>[A-Za-z_]\w*)(\[[^\]]*\])?(\s*=.*)?$", s)
            if m:
                c.fields[m.group("name")] = m.group("type").strip()


def load(bindings: Path) -> dict[str, Cls]:
    classes: dict[str, Cls] = {}
    for fn in ("GeometryDash.bro", "Cocos2d.bro"):
        p = bindings / fn
        if p.exists():
            parse_bro(p, classes)
        else:
            print(f"warning: {p} not found", file=sys.stderr)
    return classes


def lineage(classes: dict[str, Cls], name: str) -> list[Cls]:
    out, seen, stack = [], set(), [name.split("::")[-1]]
    while stack:
        n = stack.pop(0)
        if n in seen or n not in classes:
            continue
        seen.add(n)
        out.append(classes[n])
        stack.extend(p.split("::")[-1] for p in classes[n].parents)
    return out


def find_funcs(classes, cls: str, fname: str) -> list[tuple[Cls, Func]]:
    res = []
    for c in lineage(classes, cls):
        for f in c.funcs.get(fname, []):
            res.append((c, f))
    return res


def find_field(classes, cls: str, fname: str):
    for c in lineage(classes, cls):
        if fname in c.fields:
            return c, c.fields[fname]
    return None


# --------------------------------------------------------------------------------------------
# glue scanning
# --------------------------------------------------------------------------------------------

MODIFY = re.compile(r"\$modify\s*\(\s*(?:(\w+)\s*,\s*)?(\w+)\s*\)")


def strip_cpp_noise(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    text = re.sub(r'"(\\.|[^"\\])*"', '""', text)
    return text


def match_brace(text: str, open_idx: int) -> int:
    depth = 0
    for i in range(open_idx, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return i
    return len(text) - 1


def hooks_in(text: str):
    """Yield (modify_name, base, func_name, [param types], line) for each function defined at the
    top level of a $modify class body."""
    for m in MODIFY.finditer(text):
        base = m.group(2)
        brace = text.find("{", m.end())
        if brace < 0:
            continue
        end = match_brace(text, brace)
        body = text[brace + 1 : end]
        # walk the body at depth 0 and pick "<type> name(params) [const] {" definitions
        depth, i, start = 0, 0, 0
        stmts = []
        while i < len(body):
            ch = body[i]
            if ch == "{":
                if depth == 0:
                    stmts.append(body[start:i])
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    start = i + 1
            elif ch == ";" and depth == 0:
                start = i + 1
            i += 1
        for s in stmts:
            s = " ".join(s.split())
            fm = re.search(r"(?:^|\s|[*&])(~?[A-Za-z_]\w*)\s*\((.*)\)\s*(?:const)?\s*(?:override)?\s*$", s)
            if not fm or s.startswith(("struct ", "class ", "if ", "for ", "while ", "switch ")):
                continue
            fname = fm.group(1)
            if fname in NOT_HOOKS or fname == "Fields":
                continue
            params = [param_type(p) for p in split_params(fm.group(2)) if p.strip() != "void"]
            line = text.count("\n", 0, m.start()) + 1
            yield (m.group(1) or "?", base, fname, params, line)


def line_of(text: str, idx: int) -> int:
    return text.count("\n", 0, idx) + 1


def main_check(args) -> int:
    classes = load(Path(args.bindings))
    if "PlayLayer" not in classes or "GJBaseGameLayer" not in classes:
        print("error: could not parse the bindings (no PlayLayer/GJBaseGameLayer)")
        return 2
    plat = args.platform
    problems, notes = [], []

    # 1. manifest: fields
    for cls, names in MANIFEST_FIELDS.items():
        for n in names:
            if not find_field(classes, cls, n):
                problems.append(f"manifest field {cls}::{n} does not exist in the bindings")

    # 2. manifest: calls
    for cls, fname, argc in MANIFEST_CALLS:
        cands = find_funcs(classes, cls, fname)
        if not cands:
            problems.append(f"manifest function {cls}::{fname} does not exist")
            continue
        if not any(len(f.params) == argc for _, f in cands):
            got = sorted({len(f.params) for _, f in cands})
            problems.append(f"manifest function {cls}::{fname}: glue assumes {argc} parameter(s), bindings have {got}")

    # 3. hooks + member accesses in the glue
    src = Path(args.source)
    files = sorted(p for p in src.rglob("*") if p.suffix in (".cpp", ".hpp", ".h"))
    own_members: set[str] = set()
    texts = {}
    for p in files:
        t = strip_cpp_noise(p.read_text(encoding="utf-8", errors="replace"))
        texts[p] = t
    # members declared by our own classes/structs (so `engine.m_foo` is not flagged as a typo)
    for p, t in texts.items():
        for m in re.finditer(r"\b(m_\w+)\s*(?:=[^;]*|\{[^;]*\}|\[[^\]]*\])?\s*;", t):
            own_members.add(m.group(1))
    all_game_fields = set()
    for c in classes.values():
        all_game_fields.update(c.fields)

    hook_count = 0
    for p, t in texts.items():
        rel = p.relative_to(src) if p.is_relative_to(src) else p
        for mname, base, fname, params, line in hooks_in(t):
            if base not in classes:
                problems.append(f"{rel}:{line}: $modify base class {base} is not in the bindings")
                continue
            cands = find_funcs(classes, base, fname)
            if not cands:
                # not every function in a modify class is a hook (helpers are fine) but a
                # *near miss* of a bound name is almost certainly a typo
                near = [n for c in lineage(classes, base) for n in c.funcs if n.lower() == fname.lower() and n != fname]
                if near:
                    problems.append(f"{rel}:{line}: {base}::{fname} looks like a typo of {near[0]}")
                else:
                    notes.append(f"{rel}:{line}: {mname}::{fname} is not a binding of {base} (treated as a helper)")
                continue
            hook_count += 1
            ok = [(c, f) for c, f in cands if [norm_type(x) for x in f.params] == params]
            if not ok:
                sigs = "; ".join(f"({', '.join(f.params)})" for _, f in cands)
                problems.append(f"{rel}:{line}: {base}::{fname}({', '.join(params)}) does not match bindings {sigs}")
                continue
            c, f = ok[0]
            if plat != "android" and not f.has(plat):
                problems.append(f"{rel}:{line}: {c.name}::{fname} has no '{plat}' address in the bindings ({f.addr or 'no address'})")
            elif plat == "android" and not (c.link_android or "android" in f.addr):
                notes.append(f"{rel}:{line}: {c.name}::{fname}: android binding unclear (class has no link(android))")

        for m in re.finditer(r"(?:->|\.)\s*(m_\w+)", t):
            name = m.group(1)
            if name in own_members:
                continue
            if name not in all_game_fields:
                problems.append(f"{rel}:{line_of(t, m.start())}: member access '{name}' exists in no bound class")

    for n in notes:
        print("note:", n)
    for pr in problems:
        print("PROBLEM:", pr)
    print(f"checked {len(files)} source file(s), {hook_count} hook(s), "
          f"{sum(len(v) for v in MANIFEST_FIELDS.values())} manifest field(s), {len(MANIFEST_CALLS)} manifest call(s) "
          f"for platform '{plat}': {len(problems)} problem(s)")
    return 1 if problems else 0


def main_show(args) -> int:
    classes = load(Path(args.bindings))
    if args.cls not in classes:
        print(f"{args.cls}: not found")
        return 1
    flt = (args.filter or "").lower()
    for c in lineage(classes, args.cls):
        print(f"== {c.name} : {', '.join(c.parents)}{'  [link(android)]' if c.link_android else ''}")
        for n, t in c.fields.items():
            if flt in n.lower() or flt in t.lower():
                print(f"   field {t} {n}")
        for n, fs in c.funcs.items():
            for f in fs:
                if flt in n.lower():
                    print(f"   func  {f.ret} {n}({', '.join(f.params)})  = {f.addr or '-'}")
        if not args.parents:
            break
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("check")
    c.add_argument("bindings")
    c.add_argument("source")
    c.add_argument("--platform", default="win", choices=["win", "mac", "ios", "android"])
    s = sub.add_parser("show")
    s.add_argument("bindings")
    s.add_argument("cls")
    s.add_argument("filter", nargs="?")
    s.add_argument("--parents", action="store_true", help="also list inherited members")
    args = ap.parse_args()
    return main_check(args) if args.cmd == "check" else main_show(args)


if __name__ == "__main__":
    sys.exit(main())
