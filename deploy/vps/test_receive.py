"""Offline SSH receiver tests. Run python -B deploy/vps/test_receive.py."""
import contextlib
import hashlib
import io
import json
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
PREFIXES = ("", "zh/", "fr/", "de/", "zh-hant/")
ROUTES = [language + route for language in PREFIXES for route in ("", "tools/example/")]


def sitemap(routes):
    items = "".join(f"<url><loc>{URL}{path}</loc></url>" for path in routes)
    return f'<urlset xmlns="{NS}">{items}</urlset>'


FILES = {
    **{path + "index.html": f'<link rel="canonical" href="{URL}{path}">' for path in ROUTES},
    "robots.txt": f"User-agent: *\nAllow: /\nSitemap: {URL}sitemap-index.xml\n",
    "sitemap-index.xml": f'<sitemapindex xmlns="{NS}"><sitemap><loc>{URL}sitemap-0.xml</loc></sitemap></sitemapindex>',
    "sitemap-0.xml": sitemap(ROUTES),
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


def command(archive, commit=COMMIT):
    return f"publish {commit} {hashlib.sha256(archive).hexdigest()} {len(archive)}"


class TestReceiver(unittest.TestCase):
    def setUp(self):
        self.site = Path(self.enterContext(tempfile.TemporaryDirectory()))
        (self.site / OLD).mkdir(parents=True)
        self.record = self.site / receive.STATE
        self.record.write_text(json.dumps({"confirmed": [OLD]}), encoding="ascii")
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

    def state(self):
        return json.loads(self.record.read_text(encoding="ascii"))

    def publish(self, archive=None, reply=None, cmd=None, commit=COMMIT, before_ack=None):
        archive = archive if archive is not None else bundle()
        if reply is None:
            reply = f"CONFIRM {commit}\n".encode()
        self.git.return_value.stdout = f"{commit}\trefs/heads/main\n".encode()
        self.output = io.StringIO()

        class Client(io.BytesIO):
            def readline(client, limit):
                self.assertEqual(self.output.getvalue(), f"READY {commit}\n")
                self.assertEqual(os.readlink(self.current), "releases/" + commit)
                self.alarm.assert_called_with(180)
                if before_ack:
                    before_ack()
                if isinstance(reply, Exception):
                    raise reply
                return super().readline(limit)

        source = Client(archive + (reply if isinstance(reply, bytes) else b""))
        with tempfile.TemporaryDirectory(dir=self.site) as work:
            receive.receive(self.site, Path(work), cmd or command(archive, commit), source, self.output)

    def test_success_and_idempotence(self):
        self.publish()
        self.assertEqual(self.output.getvalue(), f"READY {COMMIT}\nOK {COMMIT}\n")
        self.assertEqual(os.readlink(self.current), NEW)
        self.assertTrue((self.site / OLD).is_dir())
        self.assertFalse((self.site / ".pending").exists())
        self.assertIn(receive.REPO, self.git.call_args.args[0])
        self.assertEqual(self.git.call_args.args[0][-1], "refs/heads/main")
        self.publish(bundle(timestamp=777))
        self.assertEqual(self.state()["confirmed"], [OLD, NEW])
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
            self.assertNotIn("pending", self.state())
            self.assertEqual(self.state()["confirmed"], [OLD])
            self.assertFalse((self.site / NEW).exists())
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
        self.assertTrue((self.site / NEW).is_dir())  # legacy journal lacks directory ownership

    def test_keep_three_confirmed_only_in_confirmation_order(self):
        other = self.site / "releases" / ("e" * 40)
        other.mkdir()
        self.publish()
        self.publish(commit="c" * 40)
        oldest = self.site / OLD
        os.utime(oldest, (2_500_000_000, 2_500_000_000))
        before = [OLD, NEW, "releases/" + "c" * 40]

        def check_pending():
            self.assertEqual(self.state()["confirmed"], before)
            self.assertTrue(oldest.is_dir())
            self.assertTrue((self.site / self.state()["pending"]["candidate"]).is_dir())

        with self.assertRaises(receive.Refused):
            self.publish(commit="d" * 40, reply=b"", before_ack=check_pending)
        self.assertFalse((self.site / "releases" / ("d" * 40)).exists())
        self.assertEqual(self.state()["confirmed"], before)
        self.publish(commit="d" * 40, before_ack=check_pending)
        self.assertFalse(oldest.exists())
        self.assertEqual(self.state()["confirmed"], before[1:] + ["releases/" + "d" * 40])
        self.publish(commit="d" * 40)
        self.assertEqual(len(self.state()["confirmed"]), 3)
        self.assertTrue(other.is_dir())
        self.assertTrue((self.site / NEW).is_dir())

    def test_aborted_reuse_does_not_delete_existing_release(self):
        self.publish()
        self.publish(commit="c" * 40)
        before = self.state()["confirmed"]
        with self.assertRaises(receive.Refused):
            self.publish(reply=b"")
        self.assertEqual(self.state()["confirmed"], before)
        self.assertTrue((self.site / NEW).is_dir())
        self.assertEqual(os.readlink(self.current), before[-1])

    def test_recovery_after_hard_stop(self):
        candidate = self.site / NEW
        candidate.mkdir()
        state = receive.load_state(self.site)
        state["pending"] = {"previous": OLD, "candidate": NEW, "created": True,
                            "id": receive.identity(candidate)}
        self.record.write_text(json.dumps(state), encoding="ascii")
        receive.switch(self.site, self.site, NEW)
        with self.assertRaises(receive.Refused):
            self.publish(cmd="invalid")
        self.assertEqual(os.readlink(self.current), OLD)
        self.assertFalse(candidate.exists())
        self.assertNotIn("pending", self.state())
        self.assertEqual(self.state()["confirmed"], [OLD])

    def test_failed_commit_restores_prior_release(self):
        save = receive.save_state

        def fail_confirm(site, temp, state):
            if NEW in state["confirmed"]:
                raise OSError("Simulated state write failure")
            save(site, temp, state)

        with patch.object(receive, "save_state", fail_confirm), self.assertRaises(OSError):
            self.publish()
        self.assertEqual(os.readlink(self.current), OLD)
        self.assertFalse((self.site / NEW).exists())
        self.assertEqual(self.state()["confirmed"], [OLD])

    def test_cleanup_retries_without_rolling_back_confirmed_release(self):
        self.publish()
        self.publish(commit="c" * 40)
        remove = receive.shutil.rmtree

        def deny_old(path, *args, **kwargs):
            if path == self.site / OLD:
                raise PermissionError()
            remove(path, *args, **kwargs)

        with patch.object(receive.shutil, "rmtree", deny_old):
            self.publish(commit="d" * 40)
        self.assertEqual(os.readlink(self.current), "releases/" + "d" * 40)
        self.assertIn(OLD, self.state()["cleanup"])
        self.assertNotIn(OLD, self.state()["confirmed"])
        self.assertIn("cleanup deferred", self.err.getvalue())
        self.assertIn("OK", self.output.getvalue())
        self.publish(commit="d" * 40)
        self.assertFalse((self.site / OLD).exists())
        self.assertFalse(self.state()["cleanup"])

    def test_cleanup_status_write_failure_is_retryable(self):
        self.publish()
        self.publish(commit="c" * 40)
        save = receive.save_state

        def fail_after_delete(site, temp, state):
            if not (site / OLD).exists():
                raise OSError("Simulated deferred status update")
            save(site, temp, state)

        with patch.object(receive, "save_state", fail_after_delete):
            self.publish(commit="d" * 40)
        self.assertIn("OK", self.output.getvalue())
        self.assertIn(OLD, self.state()["cleanup"])
        self.assertNotIn("pending", self.state())
        self.publish(commit="d" * 40)
        self.assertFalse(self.state()["cleanup"])
        self.assertEqual(len(self.state()["confirmed"]), 3)

    def test_cleanup_skips_replaced_directory_and_current_version(self):
        self.publish()
        self.publish(commit="c" * 40)
        path = self.site / OLD
        path.rename(self.site / "moved")
        path.mkdir()
        self.publish(commit="d" * 40)
        self.assertTrue(path.is_dir())
        self.assertIn(OLD, self.state()["cleanup"])
        state = self.state()
        state["cleanup"][OLD] = receive.identity(path)
        receive.switch(self.site, self.site, OLD)
        receive.cleanup(self.site, self.site, state)
        self.assertTrue(path.is_dir())
        self.assertIn(OLD, self.state()["cleanup"])

    def test_cleanup_skips_foreign_files_and_invalid_state_paths(self):
        foreign = self.site / OLD / "notes.txt"
        foreign.write_text("unmanaged")
        self.publish()
        self.publish(commit="c" * 40)
        self.publish(commit="d" * 40)
        self.assertTrue(foreign.is_file())
        self.assertIn(OLD, self.state()["cleanup"])
        record = self.state()
        record["cleanup"]["releases/../untouched"] = [0, 0]
        self.record.write_text(json.dumps(record), encoding="ascii")
        with self.assertRaisesRegex(receive.Refused, "Invalid release history"):
            self.publish()

    @unittest.skipUnless(os.name == "posix", "Linux symlinks")
    def test_cleanup_protects_symlinks_and_nested_links(self):
        self.publish()
        self.publish(commit="c" * 40)
        path = self.site / OLD
        (path / "foreign").symlink_to(self.site / NEW, target_is_directory=True)
        self.publish(commit="d" * 40)
        self.assertTrue((path / "foreign").is_symlink())
        path.rename(self.site / "aside")
        path.symlink_to(self.site / NEW, target_is_directory=True)
        self.publish(commit="d" * 40)
        self.assertTrue(path.is_symlink())
        self.assertTrue((self.site / NEW).is_dir())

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
        for name in [p + "index.html" for p in PREFIXES] + ["robots.txt", "sitemap-index.xml", "sitemap-0.xml"]:
            files = dict(FILES)
            files[name] = files[name].replace(URL, "https://example.invalid/")
            with self.subTest(name=name), self.assertRaises(receive.Refused):
                self.publish(bundle(files))
        self.git.assert_not_called()
        self.assertEqual(os.readlink(self.current), OLD)

    def test_reject_incomplete_languages_even_with_matching_sitemap(self):
        for missing in ("fr/", "de/tools/example/", "zh-hant/tools/example/", "tools/example/"):
            files = dict(FILES)
            del files[missing + "index.html"]
            files["sitemap-0.xml"] = sitemap([path for path in ROUTES if path != missing])
            with self.subTest(path=missing), self.assertRaisesRegex(receive.Refused, "translated routes"):
                self.publish(bundle(files))
        with self.assertRaisesRegex(receive.Refused, "Invalid public file"):
            self.publish(bundle({**FILES, "es/index.html": "unsupported"}))
        self.git.assert_not_called()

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
