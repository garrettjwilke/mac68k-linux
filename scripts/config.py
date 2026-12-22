#!/usr/bin/env python3
"""Strict validator and query helper for mac68k-linux build.config.json.

Usage:
  scripts/config.py validate
  scripts/config.py list <apps|tools> [--enabled|--disabled|--all]
  scripts/config.py is-enabled <apps|tools> <name>
  scripts/config.py enabled-app-outputs
"""
import difflib
import json
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_DIR = os.path.abspath(os.path.join(SCRIPT_DIR, ".."))
CONFIG_PATH = os.environ.get("BUILD_CONFIG") or os.path.join(REPO_DIR, "build.config.json")

REQUIRED_SECTIONS = ("apps", "tools")
EXCLUDED_APP_DIRS = {"nugdesk"}  # Core desktop shell built into ROMfs, not HD20_apps


def _no_duplicate_keys_hook(pairs):
    obj = {}
    for k, v in pairs:
        if k in obj:
            raise ValueError(f'duplicate JSON key "{k}"')
        obj[k] = v
    return obj


def _discover_dirs(rel_dir, exclude=()):
    base = os.path.join(REPO_DIR, rel_dir)
    if not os.path.isdir(base):
        return []
    excluded = set(exclude)
    found = []
    for entry in sorted(os.listdir(base)):
        if entry.startswith(".") or entry in excluded:
            continue
        if os.path.isdir(os.path.join(base, entry)):
            found.append(entry)
    return found


def load_and_validate():
    errors = []

    if not os.path.isfile(CONFIG_PATH):
        _fail([
            f"Config file not found: {CONFIG_PATH}",
            "Create build.config.json with \"apps\" and \"tools\" sections.",
        ])

    try:
        with open(CONFIG_PATH, "r", encoding="utf-8") as f:
            raw = f.read()
        data = json.loads(raw, object_pairs_hook=_no_duplicate_keys_hook)
    except json.JSONDecodeError as e:
        msg = f"Invalid JSON in {os.path.basename(CONFIG_PATH)} (line {e.lineno}, col {e.colno}): {e.msg}"
        if "Expecting property name" in e.msg:
            msg += "\n  Hint: check for a trailing comma after the last entry."
        _fail([msg])
    except ValueError as e:
        _fail([f"Invalid JSON in {os.path.basename(CONFIG_PATH)}: {e}"])

    if not isinstance(data, dict):
        _fail([f"{os.path.basename(CONFIG_PATH)} must be a JSON object at top level."])

    # Check top-level keys
    top_keys = set(data.keys())
    expected_top = set(REQUIRED_SECTIONS)
    for missing in sorted(expected_top - top_keys):
        errors.append(f'Missing required top-level section "{missing}".')
    for extra in sorted(top_keys - expected_top):
        errors.append(f'Unknown top-level key "{extra}" (allowed: {", ".join(REQUIRED_SECTIONS)}).')

    if errors:
        _fail(errors)

    discovered = {
        "apps": _discover_dirs("src/apps", exclude=EXCLUDED_APP_DIRS),
        "tools": _discover_dirs("src/tools"),
    }

    for section in REQUIRED_SECTIONS:
        sec_val = data[section]
        src_rel = f"src/{section}"
        if not isinstance(sec_val, dict):
            errors.append(f'Section "{section}" must be a JSON object mapping names to booleans.')
            continue

        # Type-check every entry: must be a strict JSON boolean (true/false)
        for name, val in sec_val.items():
            if type(val) is not bool:
                got = json.dumps(val)
                errors.append(
                    f'"{section}.{name}" must be a JSON boolean (true or false), got {got} ({type(val).__name__}).'
                )

        on_disk = set(discovered[section])
        in_cfg = set(sec_val.keys())

        # Unknown entries in config
        unknown = sorted(in_cfg - on_disk)
        for u in unknown:
            hint = ""
            close = difflib.get_close_matches(u, discovered[section], n=1, cutoff=0.6)
            if close:
                hint = f' (did you mean "{close[0]}"?)'
            errors.append(f'Unknown entry "{u}" in "{section}" (no directory {src_rel}/{u}){hint}.')

        # Missing entries on disk -> show exact lines to copy/paste
        missing = sorted(on_disk - in_cfg)
        if missing:
            lines = [f'Missing {section} in {os.path.basename(CONFIG_PATH)} (found in {src_rel}/):']
            lines.append(f'  Add the following line(s) inside "{section}" in {os.path.basename(CONFIG_PATH)}:')
            lines.append("")
            for m in missing:
                lines.append(f'    "{m}": true,')
            errors.append("\n".join(lines))

    if errors:
        _fail(errors)

    return data


def _fail(messages):
    sys.stderr.write("ERROR: build.config.json validation failed:\n\n")
    for m in messages:
        for line in m.splitlines():
            sys.stderr.write(f"  {line}\n")
        sys.stderr.write("\n")
    sys.exit(1)


def _parse_app_output(app_dir):
    """Return 'Category/AppName' for an app directory by reading app.mk or Makefile."""
    for fname in ("app.mk", "Makefile"):
        fpath = os.path.join(REPO_DIR, "src", "apps", app_dir, fname)
        if not os.path.isfile(fpath):
            continue
        name = None
        cat = "Applications"
        with open(fpath, "r", encoding="utf-8") as f:
            for line in f:
                line = line.split("#", 1)[0]
                m = re.match(r"^\s*(APP_NAME|APP_CATEGORY|APP_CAT)\s*:?=\s*(.+?)\s*$", line)
                if not m:
                    continue
                key, val = m.group(1), m.group(2)
                if key == "APP_NAME":
                    name = val
                elif key in ("APP_CATEGORY", "APP_CAT"):
                    cat = val
        if name:
            return f"{cat}/{name}"
    return None


def main():
    if len(sys.argv) < 2:
        sys.stderr.write(__doc__)
        sys.exit(2)

    cmd = sys.argv[1]
    data = load_and_validate()

    if cmd == "validate":
        return

    if cmd == "list":
        if len(sys.argv) < 3 or sys.argv[2] not in REQUIRED_SECTIONS:
            sys.stderr.write("Usage: config.py list <apps|tools> [--enabled|--disabled|--all]\n")
            sys.exit(2)
        section = sys.argv[2]
        mode = sys.argv[3] if len(sys.argv) >= 4 else "--enabled"
        if mode not in ("--enabled", "--disabled", "--all"):
            sys.stderr.write(f"Unknown flag: {mode}\n")
            sys.exit(2)
        for name in sorted(data[section].keys()):
            val = data[section][name]
            if mode == "--all" or (mode == "--enabled" and val) or (mode == "--disabled" and not val):
                print(name)
        return

    if cmd == "is-enabled":
        if len(sys.argv) != 4 or sys.argv[2] not in REQUIRED_SECTIONS:
            sys.stderr.write("Usage: config.py is-enabled <apps|tools> <name>\n")
            sys.exit(2)
        section, name = sys.argv[2], sys.argv[3]
        if name not in data[section]:
            sys.stderr.write(f'ERROR: "{name}" is not in "{section}" in build.config.json\n')
            sys.exit(2)
        sys.exit(0 if data[section][name] else 1)

    if cmd == "enabled-app-outputs":
        for app_dir in sorted(data["apps"].keys()):
            if not data["apps"][app_dir]:
                continue
            out = _parse_app_output(app_dir)
            if out:
                print(out)
        return

    sys.stderr.write(f"Unknown command: {cmd}\n")
    sys.exit(2)


if __name__ == "__main__":
    main()
