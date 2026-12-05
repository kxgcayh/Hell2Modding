"""Edit only Hades II's Steam LaunchOptions value. Use from install/uninstall."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile


APP_PATH = (b"UserLocalConfigStore", b"Software", b"Valve", b"Steam", b"apps", b"1145350")
OPTION_PATH = (*APP_PATH, b"LaunchOptions")
TOKEN = re.compile(rb'\s+|//[^\r\n]*|"(?:[^"\\]|\\[\s\S])*"|[{}]|[^\s"{}]+')
LAUNCH_ESCAPE = re.compile(rb'(["\\$`])')


@dataclass
class Entry:
    name: bytes
    start: int
    value_start: int
    end: int
    children: tuple | None

    def value(self, data):
        if self.children is not None:
            raise ValueError("LaunchOptions is an object")
        return unquote(data[self.value_start:self.end])


def unquote(token):
    if token.startswith(b'"'):
        return re.sub(rb'\\(["\\])', rb'\1', token[1:-1])
    return token


def quote(value):
    return b'"' + value.replace(b"\\", b"\\\\").replace(b'"', b'\\"') + b'"'


def parse(data):
    def tokens():
        cursor = 3 if data.startswith(b"\xef\xbb\xbf") else 0
        while cursor < len(data):
            match = TOKEN.match(data, cursor)
            if not match:
                raise ValueError(f"invalid VDF at byte {cursor}")
            token = match[0]
            cursor = match.end()
            if not token.isspace() and not token.startswith(b"//"):
                yield token, match.start(), cursor

    def object_entries(nested=False):
        entries = []
        for key, start, end in stream:
            if key == b"}" and nested:
                return tuple(entries), end
            if key in (b"{", b"}"):
                raise ValueError("unexpected VDF brace")
            value, value_start, end = next(stream, (None, None, None))
            if value is None or value == b"}":
                raise ValueError("missing VDF value")
            children = None
            if value == b"{":
                children, end = object_entries(True)
            entries.append(Entry(unquote(key), start, value_start, end, children))
        if nested:
            raise ValueError("missing VDF closing brace")
        return tuple(entries), len(data)

    stream = iter(tokens())
    return object_entries()[0]


def find_path(data, path):
    """Return the entries present along this path, stopping at the first missing key."""
    children = parse(data)
    found = []
    for key in path:
        matches = [entry for entry in children if entry.name.lower() == key.lower()]
        if not matches:
            break
        if len(matches) > 1:
            raise ValueError(f"duplicate VDF key {os.fsdecode(key)}")
        found.append(matches[0])
        children = matches[0].children
        if children is None and len(found) < len(path):
            raise ValueError(f"expected VDF object at {os.fsdecode(key)}")
    return found


def launch_option(install_dir):
    wrapper = os.fsencode(install_dir / "hell2modding-launch.sh")
    return b'"' + LAUNCH_ESCAPE.sub(lambda m: b"\\" + m[0], wrapper) + b'" %command%'


def with_option(data, option):
    found = find_path(data, OPTION_PATH)
    if len(found) == len(OPTION_PATH):
        entry = found[-1]
        if entry.value(data) == option:
            return data
        return data[:entry.value_start] + quote(option) + data[entry.end:]

    # A profile may have no app entry yet. Insert only the missing keys.
    if not found:
        raise ValueError("missing UserLocalConfigStore")
    parent = found[-1]
    newline = b"\r\n" if b"\r\n" in data else b"\n"
    close = parent.end - 1
    line_start = data.rfind(b"\n", parent.value_start, close) + 1
    indent = data[line_start:close]
    if line_start > parent.value_start and not indent.strip():
        position, prefix, suffix = line_start, b"", b""
    else:
        indent = b"\t" * (len(found) - 1)
        position, prefix, suffix = close, newline, indent
    levels = OPTION_PATH[len(found):-1]
    child_indent = indent + b"\t"
    lines = []
    for key in levels:
        lines.extend((child_indent + quote(key), child_indent + b"{"))
        child_indent += b"\t"
    lines.append(child_indent + b'"LaunchOptions"\t\t' + quote(option))
    for _ in levels:
        child_indent = child_indent[:-1]
        lines.append(child_indent + b"}")
    return data[:position] + prefix + newline.join(lines) + newline + suffix + data[position:]


def require_steam_closed():
    result = subprocess.run(["pgrep", "-ix", "steam|steam_osx"], stdout=subprocess.DEVNULL)
    if result.returncode == 0:
        raise RuntimeError("Quit Steam before changing Launch Options.")
    if result.returncode != 1:
        raise RuntimeError("Could not check whether Steam is running. No VDF write attempted.")


def atomic_replace(path, data, expected):
    mode = stat.S_IMODE(path.stat().st_mode)
    fd, name = tempfile.mkstemp(prefix=".h2m-", dir=path.parent)
    temporary = Path(name)
    try:
        with os.fdopen(fd, "wb") as output:
            os.fchmod(output.fileno(), mode)
            output.write(data)
        if path.is_symlink() or path.read_bytes() != expected:
            raise RuntimeError(f"{path} changed during the edit. No replacement made.")
        require_steam_closed()
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def set_option(config, backup, option):
    original = config.read_bytes()
    updated = with_option(original, option)
    if updated == original:
        print(f"Launch option already set in {config}")
        return
    if backup.exists():
        # A repeated install must not replace the user's recorded old value.
        raise RuntimeError(f"Unresolved launch option backup at {backup}")
    backup.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    fd = os.open(backup, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "wb") as output:
        output.write(original)
    try:
        atomic_replace(config, updated, original)
    except (OSError, RuntimeError):
        backup.unlink()
        raise
    print(f"Set Hades II Launch Options in {config} (backup: {backup})")


def restore_option(config, backup, option):
    original = backup.read_bytes()
    current = config.read_bytes()
    found = find_path(current, OPTION_PATH)
    if len(found) != len(OPTION_PATH) or found[-1].value(current) != option:
        print(f"Launch option changed in {config}. Kept the current value and backup at {backup}.")
        return
    if current == with_option(original, option):
        restored = original
    else:
        old = find_path(original, OPTION_PATH)
        entry = found[-1]
        if len(old) == len(OPTION_PATH):
            restored = current[:entry.value_start] + original[old[-1].value_start:old[-1].end] + current[entry.end:]
        else:
            restored = current[:entry.start] + current[entry.end:]
    atomic_replace(config, restored, current)
    backup.unlink()
    print(f"Restored Hades II Launch Options in {config}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("set", "restore"))
    parser.add_argument("install_dir", type=Path)
    args = parser.parse_args()
    require_steam_closed()
    userdata = Path.home() / "Library/Application Support/Steam/userdata"
    backups = args.install_dir / "steam-launch-backups"
    option = launch_option(args.install_dir)
    if args.action == "set":
        configs = sorted(userdata.glob("*/config/localconfig.vdf"))
        work = [(config, backups / config.parents[1].name) for config in configs
                if config.parents[1].name.isdecimal()]
    else:
        work = [(userdata / backup.name / "config/localconfig.vdf", backup)
                for backup in sorted(backups.iterdir()) if backup.name.isdecimal()]
    if not work:
        print("No matching Steam user configuration found.")
    failed = False
    for config, backup in work:
        try:
            if config.is_symlink() or not config.is_file():
                raise ValueError(f"not a regular configuration file: {config}")
            if args.action == "set":
                set_option(config, backup, option)
            else:
                restore_option(config, backup, option)
        except (OSError, ValueError, RuntimeError, RecursionError) as error:
            print(f"{config}: {error}", file=sys.stderr)
            failed = True
    if args.action == "restore" and not any(backups.iterdir()):
        backups.rmdir()
    return int(failed)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
