"""Offline SSH receiver tests. Run python -B deploy/vps/test_receive.py."""
import contextlib
import hashlib
import io
import os
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import receive

COMMIT = "b" * 40
OLD = "releases/a0d64fe"
NEW = "releases/" + COMMIT
CONFIRM = f"CONFIRM {COMMIT}\n".encode()
URL = receive.ORIGIN
NS = "http://www.sitemaps.org/schemas/sitemap/0.9"
FILES = {
    "index.html": f'<link rel="canonical" href="{URL}">',
    "zh/index.html": f'<link rel="canonical" href="{URL}zh/">',
    "robots.txt": f"User-agent: *\nAllow: /\nSitemap: {URL}sitemap-index.xml\n",
    "sitemap-index.xml": f'<sitemapindex xmlns="{NS}"><sitemap><loc>{URL}sitemap-0.xml</loc></sitemap></sitemapindex>',
    "sitemap-0.xml": f'<urlset xmlns="{NS}"><url><loc>{URL}</loc></url><url><loc>{URL}zh/</loc></url></urlset>',
    "_astro/_..abc-123.css": "body{}",
}


def bundle(files=FILES, extra=None, timestamp=1):
    data = io.BytesIO()
    with tarfile.open(fileobj=data, mode="w") as tar:
        for name in ("./", "./zh/", "./_astro/"):
            entry = tarfile.TarInfo(name)
            entry.type = tarfile.DIRTYPE
            tar.addfile(entry)
        for name, text in files.items():
            entry = tarfile.TarInfo("./" + name)
            content = text.encode()
            entry.size = len(content)
            entry.mtime = timestamp
            tar.addfile(entry, io.BytesIO(content))
        if extra:
            tar.addfile(extra)
    return data.getvalue()


def command(archive):
    return f"publish {COMMIT} {hashlib.sha256(archive).hexdigest()} {len(archive)}"


class TestReceiver(unittest.TestCase):
    def setUp(self):
        self.site = Path(self.enterContext(tempfile.TemporaryDirectory()))
        (self.site / OLD).mkdir(parents=True)
        self.current = self.site / "current"
        if os.name == "nt":
            # Windows developer mode is optional. Simulate only the current symlink.
            readlink = os.readlink
            self.enterContext(patch.object(os, "readlink", lambda path, *a, **kw:
                self.current.read_text() if path == self.current else readlink(path, *a, **kw)))
            self.enterContext(patch.object(receive, "switch", lambda site, temp, target:
                self.current.write_text(target)))
        receive.switch(self.site, self.site, OLD)
        self.alarm = self.enterContext(patch.object(receive.signal, "alarm", create=True))
        self.git = self.enterContext(patch.object(subprocess, "run", return_value=
            subprocess.CompletedProcess([], 0, f"{COMMIT}\trefs/heads/main\n".encode())))
        self.err = self.enterContext(contextlib.redirect_stderr(io.StringIO()))

    def publish(self, archive=None, reply=CONFIRM, cmd=None):
        archive = archive if archive is not None else bundle()
        self.output = io.StringIO()

        class Client(io.BytesIO):
            def readline(client, limit):
                self.assertEqual(self.output.getvalue(), f"READY {COMMIT}\n")
                self.assertEqual(os.readlink(self.current), NEW)
                self.alarm.assert_called_with(180)
                if isinstance(reply, Exception):
                    raise reply
                return super().readline(limit)

        source = Client(archive + (reply if isinstance(reply, bytes) else b""))
        with tempfile.TemporaryDirectory(dir=self.site) as work:
            receive.receive(self.site, Path(work), cmd or command(archive), source, self.output)

    def test_success_and_idempotence(self):
        self.publish()
        self.assertEqual(self.output.getvalue(), f"READY {COMMIT}\nOK {COMMIT}\n")
        self.assertEqual(os.readlink(self.current), NEW)
        self.assertTrue((self.site / OLD).is_dir())
        self.assertFalse((self.site / ".pending").exists())
        self.assertIn(receive.REPO, self.git.call_args.args[0])
        self.assertEqual(self.git.call_args.args[0][-1], "refs/heads/main")
        self.publish(bundle(timestamp=777))
        with self.assertRaisesRegex(receive.Refused, "different content"):
            self.publish(bundle({**FILES, "media/other.png": "different"}))
        self.assertFalse((self.site / NEW / "media").exists())

    def test_wrong_or_unreachable_remote(self):
        for result in [subprocess.CompletedProcess([], 1, b""),
                       subprocess.CompletedProcess([], 0, b"other\trefs/heads/main\n"),
                       subprocess.TimeoutExpired("git", 30)]:
            self.git.side_effect = [result]
            with self.assertRaises((receive.Refused, subprocess.TimeoutExpired)):
                self.publish()
            self.assertEqual(self.output.getvalue(), "")
            self.assertEqual(os.readlink(self.current), OLD)
            self.assertFalse((self.site / NEW).exists())

    def test_missing_or_bad_confirmation_rolls_back(self):
        for reply in (b"", b"CONFIRM other\n", CONFIRM[:-1], CONFIRM.replace(b"\n", b"\r\n"),
                      receive.Refused("Input timed out"), InterruptedError()):
            with self.assertRaises((receive.Refused, InterruptedError)):
                self.publish(reply=reply)
            self.assertEqual(os.readlink(self.current), OLD)
            self.assertFalse((self.site / ".pending").exists())
            self.assertIn("Rolled back", self.err.getvalue())
            self.assertNotIn("OK", self.output.getvalue())
        self.publish()

    def test_recover_abandoned_transaction_before_next_attempt(self):
        self.publish()
        (self.site / ".pending").write_text(f"{OLD}\n{NEW}\n")
        with self.assertRaises(receive.Refused):
            self.publish(cmd="invalid")
        self.assertEqual(os.readlink(self.current), OLD)
        self.assertFalse((self.site / ".pending").exists())

    def test_invalid_protocol_and_incomplete_stream(self):
        archive = bundle()
        valid = command(archive)
        for cmd in ("status", valid + "; id", valid + "\n", valid.replace(COMMIT, COMMIT.upper()),
                    valid.rsplit(" ", 1)[0] + " 134218240", valid.rsplit(" ", 1)[0] + " 42"):
            with self.assertRaises(receive.Refused):
                self.publish(cmd=cmd)
        for data in (archive[:-512], b"x" + archive[1:]):
            with self.assertRaises(receive.Refused):
                self.publish(data, reply=b"", cmd=valid)
        self.git.assert_not_called()

    def test_reject_paths_links_and_extra_data(self):
        for name in ("../robots.txt", "/etc/passwd", "media/../evil.png", "media/..\\evil.png",
                     ".env", "_headers", "conf/Caddyfile", "media/secret.key"):
            with self.subTest(name=name), self.assertRaises(receive.Refused):
                self.publish(bundle({**FILES, name: "x"}))
        with self.assertRaisesRegex(receive.Refused, "Duplicate"):
            self.publish(bundle(extra=tarfile.TarInfo("index.html")))
        for kind in (tarfile.SYMTYPE, tarfile.LNKTYPE, tarfile.FIFOTYPE):
            link = tarfile.TarInfo("media/logo.png")
            link.type = kind
            link.linkname = "../robots.txt"
            with self.assertRaises(receive.Refused):
                self.publish(bundle(extra=link))
        with self.assertRaises(receive.Refused):
            self.publish(bundle() + bundle())
        self.git.assert_not_called()

    def test_reject_nonproduction_site(self):
        for name in ("index.html", "zh/index.html", "robots.txt", "sitemap-index.xml", "sitemap-0.xml"):
            files = dict(FILES)
            files[name] = files[name].replace(URL, "https://example.invalid/")
            with self.subTest(name=name), self.assertRaises(receive.Refused):
                self.publish(bundle(files))
        self.git.assert_not_called()
        self.assertEqual(os.readlink(self.current), OLD)

    @unittest.skipUnless(os.name == "posix", "Linux flock")
    def test_lock_excludes_parallel_deployments(self):
        import fcntl
        with patch.object(receive, "SITE", self.site), patch.object(receive.signal, "signal"):
            with (self.site / ".publish.lock").open("a") as lock:
                fcntl.flock(lock, fcntl.LOCK_EX)
                with self.assertRaisesRegex(receive.Refused, "in progress"):
                    receive.main()


if __name__ == "__main__":
    unittest.main()
