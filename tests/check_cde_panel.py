#!/usr/bin/env python3
"""Validate Layer 2 CDE Front Panel overlay (ck-core-apps.fp and ck-core-apps.dt)."""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

REQUIRED_ACTIONS = {
    "CkBrowser",
    "CkTodoGui",
    "CkAudio",
    "CkVideo",
    "CkMidi",
    "CkMixer",
    "CkSound",
    "CkPdf",
    "CkView",
    "CkGrab",
    "CkCalc",
    "CkCharMap",
    "CkSeaBattle",
    "CkAdmin",
    "CkTasks",
    "CkStatus",
    "CkPower",
    "CkNetwork",
    "CkBluetooth",
    "CkNotify",
    "CkMagnifier",
    "CkLaunch",
    "CkSoftwareCenter",
    "CkMines",
    "CkNibbles",
    "CkAbout",
    "CkClock",
    "CkLoad",
    "CkCoins",
    "CkEyes",
}

STANDARD_CDE_ACTIONS = {
    "DtPrintManager",
    "DtPrint",
    "Dthelpview",
    "DtLoadInfoLib",
    "FPOnItemHelp",
    "Dtcm",
    "DtcmInsert",
    "DtfileHome",
    "Dtfile",
    "TextEditor",
    "ComposeOrOpen",
    "Dtmail",
    "Dtstyle",
    "DtstyleDisplay",
    "Dtappmgr",
    "Trash",
    "LockDisplay",
    "ExitSession",
    "Terminal",
    "Dtcalc",
    "Dticon",
    "CkReloadXdgApps",
    "OpenDtIntro",
    "FPHelp",
}

APP_PANEL_ICONS = {
    "ck-audio",
    "ck-video",
    "ck-midi",
    "ck-sound",
    "ck-core",
    "ck-nibbles",
    "ck-mines",
    "ck-seabattle",
}


@dataclass
class Block:
    kind: str
    name: str
    fields: dict[str, str] = field(default_factory=dict)
    line: int = 0


def parse_dt_blocks(text: str) -> list[Block]:
    blocks: list[Block] = []
    lines = text.splitlines()
    i = 0
    while i < len(lines):
        raw = lines[i].strip()
        i += 1
        if not raw or raw.startswith("#") or raw.startswith("XCOMM") or raw.startswith("set "):
            continue
        m = re.match(r"^(ACTION|PANEL|BOX|SWITCH|SUBPANEL|CONTROL|ANIMATION)\s+(\S+)\s*$", raw)
        if not m:
            raise ValueError(f"Line {i}: unexpected directive outside block: {raw!r}")
        kind, name = m.group(1), m.group(2)
        while i < len(lines) and (not lines[i].strip() or lines[i].strip().startswith("#")):
            i += 1
        if i >= len(lines) or lines[i].strip() != "{":
            raise ValueError(f"Line {i + 1}: expected '{{' after {kind} {name}")
        i += 1
        blk = Block(kind=kind, name=name, line=i)
        while i < len(lines):
            ln = lines[i].strip()
            i += 1
            if not ln or ln.startswith("#") or ln.startswith("XCOMM"):
                continue
            if ln == "}":
                break
            parts = ln.split(None, 1)
            if len(parts) < 2:
                raise ValueError(f"Line {i}: malformed field in {kind} {name}: {ln!r}")
            blk.fields[parts[0]] = parts[1].strip()
        else:
            raise ValueError(f"Unterminated block {kind} {name}")
        blocks.append(blk)
    return blocks


def preprocess_fp_src(text: str, no_dtinfo: bool) -> str:
    out: list[str] = []
    keep_stack: list[bool] = []
    for raw in text.splitlines():
        s = raw.strip()
        if s.startswith("XCOMM"):
            continue
        if s.startswith("#ifdef NO_DTINFO"):
            keep_stack.append(no_dtinfo)
            continue
        if s.startswith("#ifndef NO_DTINFO"):
            keep_stack.append(not no_dtinfo)
            continue
        if s.startswith("#else"):
            if keep_stack:
                keep_stack[-1] = not keep_stack[-1]
            continue
        if s.startswith("#endif"):
            if keep_stack:
                keep_stack.pop()
            continue
        if keep_stack and not all(keep_stack):
            continue
        out.append(re.sub(r"%\|nls-\d+-#([^#]*)#\|", r"\1", raw))
    return "\n".join(out) + "\n"


def is_deleted(blk: Block) -> bool:
    return blk.fields.get("DELETE", "").lower() == "true"


def validate_overlay(
    dt_path: Path,
    fp_path: Path,
    base_fp_src: Path | None,
    cde_icons_dir: Path | None,
) -> None:
    dt_text = dt_path.read_text(encoding="utf-8")
    fp_text = fp_path.read_text(encoding="utf-8")

    if "set DtDbVersion=1.0" not in dt_text:
        raise AssertionError(f"{dt_path} missing 'set DtDbVersion=1.0'")
    if "set DtDbVersion=1.0" not in fp_text:
        raise AssertionError(f"{fp_path} missing 'set DtDbVersion=1.0'")

    dt_blocks = parse_dt_blocks(dt_text)
    fp_blocks = parse_dt_blocks(fp_text)

    actions: dict[str, list[Block]] = {}
    for blk in dt_blocks:
        if blk.kind != "ACTION":
            raise AssertionError(f"Unexpected block kind {blk.kind} in {dt_path}")
        for req in ("LABEL", "ICON", "TYPE", "EXEC_STRING"):
            if not blk.fields.get(req):
                raise AssertionError(f"ACTION {blk.name} missing required field {req}")
        actions.setdefault(blk.name, []).append(blk)

    missing_actions = REQUIRED_ACTIONS - set(actions.keys())
    if missing_actions:
        raise AssertionError(f"Missing required ACTION definitions: {sorted(missing_actions)}")

    known_actions = set(actions.keys()) | STANDARD_CDE_ACTIONS

    # Check every PUSH_ACTION / DROP_ACTION in ck-core-apps.fp
    for blk in fp_blocks:
        if blk.kind == "CONTROL" and not is_deleted(blk):
            for key in ("PUSH_ACTION", "DROP_ACTION"):
                act = blk.fields.get(key)
                if act and act not in known_actions:
                    raise AssertionError(
                        f"CONTROL {blk.name} references unknown {key}={act!r}"
                    )

    # Check icons if CDE icons directory is available
    if cde_icons_dir and cde_icons_dir.is_dir():
        cde_icon_stems = {p.name.split(".")[0] for p in cde_icons_dir.iterdir() if p.is_file()}
        valid_icons = cde_icon_stems | APP_PANEL_ICONS
        for blk in dt_blocks + fp_blocks:
            for key in ("ICON", "ALTERNATE_ICON"):
                icon = blk.fields.get(key)
                if icon and icon not in valid_icons:
                    raise AssertionError(
                        f"{blk.kind} {blk.name} references missing {key}={icon!r}"
                    )

    # Validate against base dtwm.fp.src (both default and NO_DTINFO variants)
    if base_fp_src and base_fp_src.is_file():
        base_raw = base_fp_src.read_text(encoding="utf-8")
        union_controls: set[tuple[str, str, str, str]] = set()
        union_subpanels: set[tuple[str, str]] = set()

        for no_dtinfo in (False, True):
            base_blocks = parse_dt_blocks(preprocess_fp_src(base_raw, no_dtinfo=no_dtinfo))
            for blk in base_blocks:
                if blk.kind == "CONTROL":
                    union_controls.add(
                        (
                            blk.name,
                            blk.fields.get("CONTAINER_NAME", ""),
                            blk.fields.get("CONTAINER_TYPE", ""),
                            blk.fields.get("TYPE", "icon"),
                        )
                    )
                elif blk.kind == "SUBPANEL":
                    union_subpanels.add((blk.name, blk.fields.get("CONTAINER_NAME", "")))

            # Verify standalone base has no ck-* app actions (CkReloadXdgApps uses dtappintegrate)
            for blk in base_blocks:
                if blk.kind == "CONTROL":
                    pa = blk.fields.get("PUSH_ACTION", "")
                    if pa.startswith("Ck") and pa != "CkReloadXdgApps":
                        raise AssertionError(
                            f"Standalone base dtwm.fp.src still references app action {pa!r} in {blk.name}"
                        )

            # Simulate dtwm DataBaseLoad EliminateDeleted merge
            merged = list(base_blocks) + list(fp_blocks)
            deleted_controls = {
                (
                    b.name,
                    b.fields.get("CONTAINER_NAME", ""),
                    b.fields.get("CONTAINER_TYPE", ""),
                    b.fields.get("TYPE", "icon"),
                )
                for b in fp_blocks
                if b.kind == "CONTROL" and is_deleted(b)
            }
            deleted_subpanels = {
                (b.name, b.fields.get("CONTAINER_NAME", ""))
                for b in fp_blocks
                if b.kind == "SUBPANEL" and is_deleted(b)
            }

            live_controls: list[Block] = []
            live_subpanels: list[Block] = []
            for b in merged:
                if is_deleted(b):
                    continue
                if b.kind == "CONTROL":
                    sig = (
                        b.name,
                        b.fields.get("CONTAINER_NAME", ""),
                        b.fields.get("CONTAINER_TYPE", ""),
                        b.fields.get("TYPE", "icon"),
                    )
                    if sig in deleted_controls:
                        continue
                    live_controls.append(b)
                elif b.kind == "SUBPANEL":
                    sig = (b.name, b.fields.get("CONTAINER_NAME", ""))
                    if sig in deleted_subpanels:
                        continue
                    live_subpanels.append(b)

            # Check BOX Top slots & no duplicate POSITION_HINTS
            top_by_pos: dict[str, str] = {}
            top_names: set[str] = set()
            for b in live_controls:
                if b.fields.get("CONTAINER_TYPE") == "BOX" and b.fields.get("CONTAINER_NAME") == "Top":
                    pos = b.fields.get("POSITION_HINTS", "")
                    if pos in top_by_pos:
                        raise AssertionError(
                            f"BOX Top POSITION_HINTS collision at {pos}: {top_by_pos[pos]} vs {b.name}"
                        )
                    top_by_pos[pos] = b.name
                    top_names.add(b.name)

            if top_by_pos.get("9") != "WebBrowser":
                raise AssertionError(f"Expected WebBrowser at slot 9, got {top_by_pos.get('9')!r}")
            if top_by_pos.get("12") != "AudioPlayer":
                raise AssertionError(f"Expected AudioPlayer at slot 12, got {top_by_pos.get('12')!r}")
            for gone in ("Printer", "InfoManager", "Help"):
                if gone in top_names:
                    raise AssertionError(f"Deleted control {gone} still present in BOX Top")

            # Check Switch slots
            sw_by_pos: dict[str, str] = {}
            for b in live_controls:
                if b.fields.get("CONTAINER_TYPE") == "SWITCH" and b.fields.get("CONTAINER_NAME") == "Switch":
                    pos = b.fields.get("POSITION_HINTS", "")
                    if pos in sw_by_pos:
                        raise AssertionError(
                            f"Switch POSITION_HINTS collision at {pos}: {sw_by_pos[pos]} vs {b.name}"
                        )
                    sw_by_pos[pos] = b.name
            if sw_by_pos.get("3") != "Notifications":
                raise AssertionError(f"Expected Notifications at Switch slot 3, got {sw_by_pos.get('3')!r}")

            # Check SUBPANELs attach to live Top controls, and no POSITION_HINTS collisions inside each subpanel
            live_subpanel_names = {s.name for s in live_subpanels}
            for s in live_subpanels:
                parent = s.fields.get("CONTAINER_NAME", "")
                if parent not in top_names:
                    raise AssertionError(
                        f"SUBPANEL {s.name} attaches to missing Top control {parent!r}"
                    )

            sub_pos: dict[tuple[str, str], str] = {}
            for b in live_controls:
                if b.fields.get("CONTAINER_TYPE") == "SUBPANEL":
                    cname = b.fields.get("CONTAINER_NAME", "")
                    if cname not in live_subpanel_names:
                        # Controls belonging to deleted subpanels (like InfoManagerSubpanel) are dropped by dtwm
                        if any(cname == ds[0] for ds in deleted_subpanels):
                            continue
                        raise AssertionError(
                            f"CONTROL {b.name} references non-existent SUBPANEL {cname!r}"
                        )
                    pos = b.fields.get("POSITION_HINTS", "")
                    if (cname, pos) in sub_pos:
                        raise AssertionError(
                            f"SUBPANEL {cname} POSITION_HINTS collision at {pos}: {sub_pos[(cname, pos)]} vs {b.name}"
                        )
                    sub_pos[(cname, pos)] = b.name

        # Verify every DELETE True in ck-core-apps.fp matches an actual dtwm.fp.src entry
        for b in fp_blocks:
            if not is_deleted(b):
                continue
            if b.kind == "CONTROL":
                sig = (
                    b.name,
                    b.fields.get("CONTAINER_NAME", ""),
                    b.fields.get("CONTAINER_TYPE", ""),
                    b.fields.get("TYPE", "icon"),
                )
                if sig not in union_controls:
                    raise AssertionError(
                        f"DELETE True CONTROL {sig} does not match any CONTROL in {base_fp_src}"
                    )
            elif b.kind == "SUBPANEL":
                sig = (b.name, b.fields.get("CONTAINER_NAME", ""))
                if sig not in union_subpanels:
                    raise AssertionError(
                        f"DELETE True SUBPANEL {sig} does not match any SUBPANEL in {base_fp_src}"
                    )


def main() -> int:
    repo_root = Path(__file__).resolve().parents[1]
    default_cde = repo_root.parent / "ck-core-cde"
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dt", type=Path, default=repo_root / "data" / "cde" / "ck-core-apps.dt")
    ap.add_argument("--fp", type=Path, default=repo_root / "data" / "cde" / "ck-core-apps.fp")
    ap.add_argument(
        "--base-fp",
        type=Path,
        default=default_cde / "cde" / "programs" / "types" / "dtwm.fp.src",
    )
    ap.add_argument(
        "--cde-icons",
        type=Path,
        default=default_cde / "cde" / "programs" / "icons",
    )
    args = ap.parse_args()

    base_fp = args.base_fp if args.base_fp.is_file() else None
    cde_icons = args.cde_icons if args.cde_icons.is_dir() else None
    validate_overlay(args.dt, args.fp, base_fp, cde_icons)
    print(
        f"PASS: ck-core-apps CDE panel overlay validated "
        f"(base_fp={'checked' if base_fp else 'skipped'}, cde_icons={'checked' if cde_icons else 'skipped'})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
