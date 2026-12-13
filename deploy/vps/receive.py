"""Forced SSH command for the unprivileged Reedbench publisher (Linux)."""
import hashlib
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tarfile
import tempfile
from html.parser import HTMLParser
from pathlib import Path
from xml.etree import ElementTree

SITE = Path("/home/Reedbench/site")
ORIGIN = "https://reedbench.20264096.xyz/"
REPO = "https://github.com/wankun10086/ai-tools-global.git"
MAX_BYTES = 128 * 1024 * 1024
COMMAND = re.compile(r"publish ([0-9a-f]{40}) ([0-9a-f]{64}) ([1-9][0-9]{0,8})")
PREFIXES = ("", "zh/", "fr/", "de/", "zh-hant/")
ROUTE = rf"(?:{'|'.join(PREFIXES)})(?:(?:about|privacy|terms|updates|(?:guides|tools)/[a-z0-9-]+)/)?"
STATE = ".deploy-state.json"
RELEASE = re.compile(r"releases/[0-9a-f]{7,40}")
KEEP = 3
ASSET = r"[A-Za-z0-9_][A-Za-z0-9_.-]*"
PUBLIC = re.compile(
    rf"{ROUTE}index\.html|robots\.txt|licenses\.txt|favicon\.png|sitemap-(?:index|[0-9]+)\.xml"
    rf"|_astro/{ASSET}\.(?:css|js|woff2?|webp|svg|png|jpe?g|avif)"
    rf"|media/{ASSET}\.(?:webp|svg|png|jpe?g|avif|gif|mp4|webm|vtt)|samples/{ASSET}\.srt"
)


class Refused(Exception):
    """Only fixed, non-sensitive error messages may be returned to the client."""


def require(condition, message):
    if not condition:
        raise Refused(message)


def check_head(commit):
    result = subprocess.run(
        ["/usr/bin/git", "-c", "http.followRedirects=false", "ls-remote",
         "--exit-code", "--refs", REPO, "refs/heads/main"],
        cwd="/", stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
        timeout=30, env={"PATH": "/usr/bin:/bin", "GIT_TERMINAL_PROMPT": "0",
                         "GIT_CONFIG_NOSYSTEM": "1", "GIT_CONFIG_GLOBAL": "/dev/null"},
    )
    require(result.returncode == 0, "GitHub main lookup failed")
    require(result.stdout == f"{commit}\trefs/heads/main\n".encode(), "GitHub main changed")


def unpack(stream, root):
    # Copy bytes to allowed paths only. Ignore all archived ownership and permissions.
    seen = set()
    with tarfile.open(fileobj=stream, mode="r:") as archive:
        for entry in archive:
            name = entry.name.removeprefix("./")
            require(len(seen) < 4096 and len(name) <= 240 and name not in seen,
                    "Duplicate or excessive archive entries")
            seen.add(name)
            if entry.isdir():
                require(entry.size == 0 and (name == "." or
                        re.fullmatch(r"[A-Za-z0-9_-]+(?:/[A-Za-z0-9_-]+)*", name)),
                        "Invalid directory")
                continue
            require(entry.type in (tarfile.REGTYPE, tarfile.AREGTYPE) and entry.sparse is None
                    and not entry.linkname and 0 < entry.size <= MAX_BYTES and PUBLIC.fullmatch(name),
                    "Invalid public file")
            if name.endswith((".xml", ".html")) or name == "robots.txt":
                require(entry.size <= 4 * 1024 * 1024, "Excessive document size")
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            with archive.extractfile(entry) as src, path.open("xb") as dst:
                shutil.copyfileobj(src, dst)
            require(path.stat().st_size == entry.size, "Incomplete public file")
        # Reject concatenated archives or non-zero trailing data.
        stream.seek(archive.offset)
        require(stream.read(1024) == bytes(1024), "Missing tar terminator")
        while block := stream.read(65536):
            require(not block.strip(b"\0"), "Unexpected trailing data")


class Page(HTMLParser):
    def __init__(self):
        super().__init__()
        self.canonicals = []

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag == "link" and attrs.get("rel") == "canonical":
            self.canonicals.append(attrs.get("href"))
        if tag == "meta" and attrs.get("name") == "robots":
            require("noindex" not in attrs.get("content", "").lower(), "Preview pages forbidden")


def validate(root):
    robots = (root / "robots.txt").read_text(encoding="utf8").splitlines()
    require(robots == ["User-agent: *", "Allow: /", "Sitemap: " + ORIGIN + "sitemap-index.xml"],
            "Incorrect production robots.txt")
    paths = {path.relative_to(root).as_posix().removesuffix("index.html")
             for path in root.rglob("index.html")}
    english = {path for path in paths if not path.startswith(PREFIXES[1:])}
    require("" in english and paths == {prefix + path for prefix in PREFIXES for path in english},
            "Missing or mismatched translated routes")
    for prefix in PREFIXES:
        page = Page()
        page.feed((root / prefix / "index.html").read_text(encoding="utf8"))
        page.close()
        require(page.canonicals == [ORIGIN + prefix], "Incorrect homepage canonical")
    namespace = "{http://www.sitemaps.org/schemas/sitemap/0.9}"

    def locations(name, kind, item):
        xml = ElementTree.parse(root / name).getroot()
        require(xml.tag == namespace + kind, "Invalid sitemap")
        return [el.text for el in xml.findall(f"{namespace}{item}/{namespace}loc")]

    pages = []
    maps = locations("sitemap-index.xml", "sitemapindex", "sitemap")
    require(len(set(maps)) == len(maps) <= 4096, "Invalid sitemap index")
    for url in maps:
        require(url and re.fullmatch(re.escape(ORIGIN) + r"sitemap-[0-9]+\.xml", url),
                "Invalid sitemap URL")
        pages.extend(locations(url[len(ORIGIN):], "urlset", "url"))
    expected = {ORIGIN + path for path in paths}
    require(len(pages) == len(expected) and set(pages) == expected, "Sitemap does not match release")


def contents(root):
    hashes = {}
    for path in root.rglob("*"):
        require(not path.is_symlink(), "Unexpected link in release")
        if not path.is_dir():
            require(path.is_file(), "Unexpected file type in release")
            with path.open("rb") as data:
                hashes[path.relative_to(root)] = hashlib.file_digest(data, "sha256").digest()
    return hashes


def check_target(site, target):
    require(RELEASE.fullmatch(target)
            and not (site / target).is_symlink() and (site / target).is_dir(),
            "Invalid release target")


def switch(site, temp, target):
    link = temp / "next"
    link.symlink_to(target, target_is_directory=True)
    link.replace(site / "current")


def identity(path):
    info = path.lstat()
    return [info.st_dev, info.st_ino]


def sync_directory(path):
    if os.name == "posix":
        fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)


def load_state(site):
    # Only explicitly imported or confirmed releases are managed. Never infer age from mtime.
    path = site / STATE
    require(not path.is_symlink(), "Invalid deployment state")
    state = json.loads(path.read_text(encoding="utf8")) if path.exists() else {"confirmed": []}
    history = state["confirmed"]
    queue = state.setdefault("cleanup", {})
    require(isinstance(history, list) and isinstance(queue, dict)
            and len(set(history)) == len(history) <= KEEP
            and all(RELEASE.fullmatch(name) for name in [*history, *queue])
            and not set(history).intersection(queue), "Invalid release history")
    if "ids" not in state:
        # Initial migration lists the admin-verified releases, oldest first.
        state["ids"] = {}
        for name in history:
            check_target(site, name)
            state["ids"][name] = identity(site / name)
    require(set(state["ids"]) == set(history), "Missing release identity")
    return state


def save_state(site, temp, state):
    # History and confirmation share one commit point, including after a hard stop.
    staged = temp / "state"
    with staged.open("w", encoding="ascii") as out:
        staged.chmod(0o600)
        json.dump(state, out)
        out.flush()
        os.fsync(out.fileno())
    staged.replace(site / STATE)
    sync_directory(site)


def cleanup(site, temp, state):
    """Best effort after a durable decision. A failed deletion stays queued for retry."""
    if "pending" in state or not state["cleanup"]:
        return
    for name, expected in list(state["cleanup"].items()):
        try:
            active = os.readlink(site / "current")
            check_target(site, active)
            require(not (site / "releases").is_symlink() and RELEASE.fullmatch(name)
                    and name != active and name not in state["confirmed"],
                    "Protected release")
            path = site / name
            if path.is_symlink() or path.exists():
                check_target(site, name)
                require(identity(path) == expected and not path.is_mount(), "Replaced release")
                for item in path.rglob("*"):
                    require(not item.is_symlink() and not item.is_mount()
                            and (item.is_dir() or (item.is_file() and
                                 PUBLIC.fullmatch(item.relative_to(path).as_posix()))),
                            "Unexpected release contents")
                shutil.rmtree(path)
            del state["cleanup"][name]
        except (OSError, Refused):
            print("Release cleanup deferred", file=sys.stderr, flush=True)
    try:
        save_state(site, temp, state)
    except OSError:
        print("Cleanup status update deferred", file=sys.stderr, flush=True)


def recover(site, temp):
    # The previous receiver had no ownership record for an unconfirmed directory.
    journal = site / ".pending"
    state = load_state(site)
    require(not journal.is_symlink(), "Invalid legacy journal")
    if journal.exists():
        require("pending" not in state, "Conflicting transaction records")
        previous, candidate = journal.read_text(encoding="ascii").splitlines()
        pending = {"previous": previous, "candidate": candidate}
    else:
        pending = state.get("pending")
    if pending:
        previous, candidate = pending["previous"], pending["candidate"]
        check_target(site, previous)
        active = os.readlink(site / "current")
        require(RELEASE.fullmatch(candidate) and active in (candidate, previous),
                "Unexpected active release")
        if active != previous:
            switch(site, temp, previous)
        if journal.exists():
            journal.unlink()
        else:
            if pending["created"] and candidate != previous and candidate not in state["confirmed"]:
                state["cleanup"][candidate] = pending["id"]
            del state["pending"]
            save_state(site, temp, state)
        print("Rolled back unconfirmed release", file=sys.stderr, flush=True)
    cleanup(site, temp, state)
    return state


def confirm(site, temp, state):
    pending = state.pop("pending")
    name = pending["candidate"]
    require(os.readlink(site / "current") == name, "Unexpected active release")
    check_target(site, name)
    require(pending["id"] == identity(site / name), "Replaced release")
    history = state["confirmed"]
    if name in history:
        history.remove(name)
    history.append(name)
    state["ids"][name] = pending["id"]
    state["cleanup"].pop(name, None)
    if len(history) > KEEP:
        expired = history.pop(0)
        state["cleanup"][expired] = state["ids"].pop(expired)
    save_state(site, temp, state)


def receive(site, temp, command, source, output):
    """Caller owns the exclusive lock. The transaction ends only after CONFIRM."""
    require(not (site / "releases").is_symlink(), "Invalid releases directory")
    state = recover(site, temp)
    match = COMMAND.fullmatch(command)
    require(match, "Expected publish command")
    commit, digest, length = match.groups()
    remaining = int(length)
    require(remaining <= MAX_BYTES and not remaining % 512, "Invalid tar size")
    root = temp / "files"
    root.mkdir()
    with tempfile.TemporaryFile(dir=temp) as archive:
        checksum = hashlib.sha256()
        signal.alarm(300)
        while remaining:
            block = source.read(min(remaining, 65536))
            require(block, "Truncated upload")
            checksum.update(block)
            archive.write(block)
            remaining -= len(block)
        signal.alarm(0)
        require(checksum.hexdigest() == digest, "Upload checksum mismatch")
        archive.seek(0)
        unpack(archive, root)
    validate(root)
    previous = os.readlink(site / "current")
    check_target(site, previous)
    candidate = "releases/" + commit
    release = site / candidate
    require(not release.is_symlink(), "Unexpected release link")
    exists = release.exists()
    if exists:
        require(release.is_dir() and contents(root) == contents(release),
                "Release already exists with different content")
    check_head(commit)
    state["pending"] = {"previous": previous, "candidate": candidate, "created": not exists,
                        "id": identity(release if exists else root)}
    try:
        save_state(site, temp, state)
        if not exists:
            root.rename(release)
            sync_directory(release.parent)
        switch(site, temp, candidate)
        signal.alarm(180)
        print("READY", commit, file=output, flush=True)
        require(source.readline(64) == f"CONFIRM {commit}\n".encode(), "Missing confirmation")
        signal.alarm(0)
        confirm(site, temp, state)
    finally:
        signal.alarm(0)
        recover(site, temp)
    print("OK", commit, file=output, flush=True)


def interrupt(number, frame):
    raise Refused("Input timed out" if number == signal.SIGALRM else "SSH interrupted")


def main():
    import fcntl
    os.umask(0o022)
    for sig in (signal.SIGHUP, signal.SIGINT, signal.SIGTERM, signal.SIGALRM):
        signal.signal(sig, interrupt)
    with (SITE / ".publish.lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise Refused("Deployment in progress") from None
        with tempfile.TemporaryDirectory(dir=SITE) as tmp:
            receive(SITE, Path(tmp), os.environ.get("SSH_ORIGINAL_COMMAND", ""),
                    sys.stdin.buffer, sys.stdout)


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        print(str(error) if isinstance(error, Refused) else "Deployment failed: " + type(error).__name__,
              file=sys.stderr)
        sys.exit(1)
