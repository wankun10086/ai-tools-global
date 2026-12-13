"""Forced SSH command for the unprivileged Reedbench publisher (Linux)."""
import hashlib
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
ROUTE = r"(?:zh/)?(?:(?:about|privacy|terms|updates|(?:guides|tools)/[a-z0-9-]+)/)?"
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
    for prefix in ("", "zh/"):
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
    expected = {ORIGIN + p.relative_to(root).as_posix().removesuffix("index.html")
                for p in root.rglob("index.html")}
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
    require(re.fullmatch(r"releases/[0-9a-f]{7,40}", target)
            and not (site / target).is_symlink() and (site / target).is_dir(),
            "Invalid release target")


def switch(site, temp, target):
    link = temp / "next"
    link.symlink_to(target, target_is_directory=True)
    link.replace(site / "current")


def recover(site, temp):
    journal = site / ".pending"
    if journal.exists():
        previous, candidate = journal.read_text(encoding="ascii").splitlines()
        check_target(site, previous)
        active = os.readlink(site / "current")
        require(active in (candidate, previous), "Unexpected active release")
        if active != previous:
            switch(site, temp, previous)
        journal.unlink()
        print("Rolled back unconfirmed release", file=sys.stderr, flush=True)


def receive(site, temp, command, source, output):
    """Caller owns the exclusive lock. The transaction ends only after CONFIRM."""
    require(not (site / "releases").is_symlink(), "Invalid releases directory")
    recover(site, temp)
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
    if release.exists():
        require(release.is_dir() and contents(root) == contents(release),
                "Release already exists with different content")
    check_head(commit)
    if not release.exists():
        root.rename(release)

    journal = temp / "pending"
    journal.write_text(previous + "\n" + candidate + "\n", encoding="ascii")
    try:
        journal.replace(site / ".pending")
        switch(site, temp, candidate)
        signal.alarm(180)
        print("READY", commit, file=output, flush=True)
        require(source.readline(64) == f"CONFIRM {commit}\n".encode(), "Missing confirmation")
        signal.alarm(0)
        (site / ".pending").unlink()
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
