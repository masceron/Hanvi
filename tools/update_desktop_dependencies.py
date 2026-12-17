"""Update the release pins for QtKeychain and Monocypher in desktop/CMakeLists.txt."""

import argparse
import difflib
import hashlib
import json
import re
import shutil
import sys
from pathlib import Path
from tempfile import NamedTemporaryFile
from urllib.error import URLError
from urllib.request import Request, urlopen

VERSION = r"[0-9]+\.[0-9]+\.[0-9]+"
QTKEYCHAIN_REPO = "frankosterfeld/qtkeychain"
MONOCYPHER_DOWNLOADS = "https://monocypher.org/download"
QTKEYCHAIN_PIN = re.compile(
    rf"FetchContent_Declare\(QtKeychain[ \t]+#[ \t]+(?P<version>{VERSION})[ \t]*\r?\n"
    rf"[ \t]+URL https://codeload\.github\.com/{QTKEYCHAIN_REPO}/tar\.gz/"
    r"(?P<commit>[0-9a-f]{40})[ \t]*\r?\n"
    r"[ \t]+URL_HASH SHA256=(?P<checksum>[0-9a-f]{64})(?=[ \t]*\r?\n)"
)
MONOCYPHER_PIN = re.compile(
    r"FetchContent_Declare\(HanviMonocypher[ \t]*\r?\n"
    rf"[ \t]+URL https://monocypher\.org/download/monocypher-(?P<version>{VERSION})\.tar\.gz[ \t]*\r?\n"
    r"[ \t]+URL_HASH SHA512=(?P<checksum>[0-9a-f]{128})(?=[ \t]*\r?\n)"
)


def fetch(url):
    request = Request(url, headers={"User-Agent": "Hanvi dependency updater"})
    try:
        with urlopen(request, timeout=30) as response:
            return response.read()
    except URLError as error:
        raise ValueError(f"Could not fetch {url}. {error}") from error


def latest_release(repo, current):
    release = json.loads(fetch(f"https://api.github.com/repos/{repo}/releases/latest"))
    tag = release["tag_name"]
    match = re.fullmatch(rf"v?({VERSION})", tag)
    if not match or release["draft"] or release["prerelease"]:
        raise ValueError(f"Unexpected latest release for {repo}: {tag!r}")
    version = match[1]
    print(f"{repo}: {current} (pinned), {version} (latest stable)")
    if tuple(map(int, version.split("."))) > tuple(map(int, current.split("."))):
        return tag, version
    return None


def find_pin(pattern, text, name):
    pins = list(pattern.finditer(text))
    if len(pins) != 1:
        raise ValueError(f"Expected one {name} pin in desktop/CMakeLists.txt, found {len(pins)}.")
    return pins[0]


def replace_pin(text, pin, **values):
    for field in sorted(values, key=pin.start, reverse=True):
        start, end = pin.span(field)
        text = text[:start] + values[field] + text[end:]
    return text


def update_pins(text):
    monocypher = find_pin(MONOCYPHER_PIN, text, "Monocypher")
    monocypher_release = latest_release("LoupVaillant/Monocypher", monocypher["version"])
    if monocypher_release:
        _, version = monocypher_release
        filename = f"monocypher-{version}.tar.gz"
        archive_url = f"{MONOCYPHER_DOWNLOADS}/{filename}"
        checksum = re.fullmatch(
            rf"([0-9a-fA-F]{{128}})[ \t]+\*?(?:download/)?{re.escape(filename)}\s*",
            fetch(f"{archive_url}.sha512").decode("ascii"),
        )
        if not checksum or hashlib.sha512(fetch(archive_url)).hexdigest() != checksum[1].lower():
            raise ValueError(f"Monocypher {version} archive did not match the published SHA-512.")
        text = replace_pin(text, monocypher, version=version, checksum=checksum[1].lower())

    qtkeychain = find_pin(QTKEYCHAIN_PIN, text, "QtKeychain")
    qtkeychain_release = latest_release(QTKEYCHAIN_REPO, qtkeychain["version"])
    if qtkeychain_release:
        tag, version = qtkeychain_release
        ref_url = f"https://api.github.com/repos/{QTKEYCHAIN_REPO}/commits/refs/tags/{tag}"
        commit = json.loads(fetch(ref_url))["sha"]
        if not re.fullmatch(r"[0-9a-f]{40}", commit):
            raise ValueError(f"QtKeychain {tag} did not resolve to a full commit SHA.")
        archive = fetch(f"https://codeload.github.com/{QTKEYCHAIN_REPO}/tar.gz/{commit}")
        checksum = hashlib.sha256(archive).hexdigest()
        text = replace_pin(text, qtkeychain, version=version, commit=commit, checksum=checksum)

    return text


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dry-run", action="store_true", help="Print the proposed diff without editing the file.")
    args = parser.parse_args()
    path = Path(__file__).resolve().parents[1] / "desktop" / "CMakeLists.txt"
    original = path.read_bytes()
    before = original.decode("utf-8")
    after = update_pins(before)
    if after == before:
        return
    if args.dry_run:
        label = "desktop/CMakeLists.txt"
        diff = difflib.unified_diff(before.splitlines(), after.splitlines(), label, label, lineterm="")
        print("\n".join(diff))
        return

    with NamedTemporaryFile(dir=path.parent, delete=False) as temp:
        replacement = Path(temp.name)
    try:
        replacement.write_bytes(after.encode("utf-8"))
        shutil.copymode(path, replacement)
        if path.read_bytes() != original:
            raise ValueError("desktop/CMakeLists.txt changed while checking releases. Run the updater again.")
        replacement.replace(path)
    finally:
        replacement.unlink(missing_ok=True)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError) as error:
        sys.exit(str(error))
