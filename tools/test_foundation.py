"""Deterministic, device-free regression tests for the foundation contracts."""
import hashlib
import json
import pathlib
import subprocess
import tempfile
import unittest

from import_closed_evidence import prepare, publish
from verify_record import ORIGIN, verify


class Foundation(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = pathlib.Path(self.temp.name) / "widac"
        self.origin = pathlib.Path(self.temp.name) / "origin"
        for root in (self.root, self.origin):
            root.mkdir()
            self.git(root, "init", "-q")
            self.git(root, "config", "user.name", "Fixture")
            self.git(root, "config", "user.email", "fixture@example.invalid")
        self.write(self.root, ".gitignore", ".widac-import.lock/\n")
        self.write(self.root, "README.md", "[docs](docs/intro.md)\n")
        self.write(self.root, "COPYING.md", "fixture")
        self.write(self.root, "docs/intro.md", "fixture")
        self.write(self.root, "evidence/README.md", "fixture")
        self.write(self.root, "src/probe.c", "old")
        self.write(self.root, "evidence/old.csv", "old evidence")
        pin = "1" * 40
        data = b"old"
        source = {"schema": "widac-source-snapshot/1", "origin_repository": ORIGIN,
                  "origin_commit": pin, "files": {"src/probe.c": {
                      "origin_path": "src/probe.c", "bytes": len(data),
                      "sha256": hashlib.sha256(data).hexdigest(),
                      "git_blob": hashlib.sha1(b"blob 3\0old").hexdigest(),
                      "url": f"{ORIGIN}/blob/{pin}/src/probe.c"}}}
        old = b"old evidence"
        evidence = {"schema": "widac-evidence-snapshot/1", "origin_repository": ORIGIN,
                    "publication_commit": pin, "publication_state": "PINNED_COMMIT",
                    "files": {"evidence/old.csv": {"origin_path": "evidence/old.csv",
                         "bytes": len(old), "sha256": hashlib.sha256(old).hexdigest(),
                         "url": f"{ORIGIN}/blob/{pin}/evidence/old.csv"}}}
        self.write(self.root, "provenance/source-snapshot.json", json.dumps(source))
        self.write(self.root, "provenance/evidence-snapshot.json", json.dumps(evidence))
        self.baseline = self.commit(self.root)
        self.write(self.origin, "evidence/new.csv", "one,two\n")
        self.write(self.origin, "evidence/new.json", '{"ok":true}')
        self.write(self.origin, "evidence/report.md", "[table](new.csv)")
        self.write(self.origin, "evidence/old.csv", "collision")
        self.source = self.commit(self.origin)

    @staticmethod
    def git(root, *args):
        return subprocess.check_output(["git", "-C", str(root), *args]).decode().strip()

    @staticmethod
    def write(root, path, text):
        target = root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(text.encode())

    def commit(self, root):
        self.git(root, "add", "-A")
        self.git(root, "commit", "-qm", "fixture")
        return self.git(root, "rev-parse", "HEAD")

    def verify(self, mode="worktree", ref=None, protect_refs=()):
        return verify(self.root, mode, ref, self.baseline, protect_refs)

    def append(self, names, cohort="second-evidence-snapshot.json", **kwargs):
        manifest, payloads = prepare(self.origin, self.source, names)
        return publish(self.root, cohort, manifest, payloads, self.baseline, **kwargs)

    def test_active_source_can_evolve(self):
        self.write(self.root, "src/probe.c", "new source")
        self.assertEqual(self.verify()["frozen_source_files_checked"], 1)

    def test_frozen_evidence_cannot_change(self):
        self.write(self.root, "evidence/old.csv", "mutated")
        with self.assertRaisesRegex(ValueError, "Previously recorded evidence changed"):
            self.verify()

    def test_frozen_source_manifest_cannot_change(self):
        self.write(self.root, "provenance/source-snapshot.json", "{}")
        with self.assertRaisesRegex(ValueError, "Historical source manifest changed"):
            self.verify()

    def test_ref_and_index_independent_of_worktree(self):
        (self.root / "docs/intro.md").unlink()
        (self.root / "provenance/evidence-snapshot.json").unlink()
        self.write(self.root, "docs/untracked.md", "[broken](missing)")
        self.assertEqual(self.verify("ref", self.baseline)["files_checked"], 2)
        self.assertEqual(self.verify("index")["files_checked"], 2)
        with self.assertRaises(ValueError):
            self.verify()
        self.git(self.root, "add", "-A")
        with self.assertRaises(ValueError):
            self.verify("index")
        self.assertEqual(self.verify("ref", self.baseline)["files_checked"], 2)

    def test_worktree_normalizes_platform_line_endings_through_git(self):
        self.git(self.root, "config", "core.autocrlf", "true")
        self.write(self.root, ".gitattributes", "provenance/*.json text eol=lf\n")
        self.git(self.root, "add", ".gitattributes")
        self.git(self.root, "commit", "-qm", "configure manifest line endings")
        manifest = self.root / "provenance/evidence-snapshot.json"
        manifest.write_bytes(manifest.read_bytes().replace(b"\n", b"\r\n"))
        self.assertEqual(self.verify()["status"], "PASS")

    def test_append_and_idempotence(self):
        names = ["new.csv", "new.json", "report.md"]
        self.assertEqual(self.append(names)["status"], "APPENDED")
        self.assertEqual(self.verify()["evidence_files_checked"], 4)
        self.assertEqual(self.verify()["origin_report_links_checked"], 1)
        self.assertEqual(self.append(names)["status"], "UNCHANGED")
        with self.assertRaisesRegex(ValueError, "Manifest already exists"):
            self.append(["new.csv"])
        with self.assertRaisesRegex(ValueError, "another cohort"):
            self.append(["new.csv"], "third-evidence-snapshot.json")

    def test_collision_preflight_no_partial_writes(self):
        with self.assertRaisesRegex(ValueError, "another cohort"):
            self.append(["new.csv", "old.csv"])
        self.assertFalse((self.root / "evidence/new.csv").exists())
        self.assertEqual((self.root / "evidence/old.csv").read_bytes(), b"old evidence")

    def test_untracked_collision(self):
        self.write(self.root, "evidence/new.json", "not part of a cohort")
        with self.assertRaisesRegex(ValueError, "Destination already exists"):
            self.append(["new.csv", "new.json"])
        self.assertFalse((self.root / "evidence/new.csv").exists())
        self.assertEqual((self.root / "evidence/new.json").read_text(), "not part of a cohort")

    def test_failure_rolls_back(self):
        import os
        calls = 0
        def fail_second(src, dst):
            nonlocal calls
            calls += 1
            if calls == 2:
                raise OSError("injected failure")
            os.link(src, dst)
        with self.assertRaisesRegex(OSError, "injected failure"):
            self.append(["new.csv", "new.json"], link=fail_second)
        self.assertFalse((self.root / "evidence/new.csv").exists())
        self.assertFalse((self.root / "evidence/new.json").exists())
        self.assertFalse((self.root / "provenance/second-evidence-snapshot.json").exists())
        self.assertFalse((self.root / ".widac-import.lock").exists())
        self.assertEqual(self.verify()["evidence_files_checked"], 1)

    def test_protect_prior_cohort_even_if_manifest_rehashed(self):
        self.append(["new.csv"])
        previous = self.commit(self.root)
        self.write(self.root, "evidence/new.csv", "edited")
        p = self.root / "provenance/second-evidence-snapshot.json"
        manifest = json.loads(p.read_bytes())
        manifest["files"]["evidence/new.csv"]["bytes"] = 6
        manifest["files"]["evidence/new.csv"]["sha256"] = hashlib.sha256(b"edited").hexdigest()
        p.write_text(json.dumps(manifest), encoding="utf-8")
        self.verify()
        with self.assertRaisesRegex(ValueError, "Previously recorded manifest changed"):
            self.verify(protect_refs=(previous,))

    def test_missing_origin_file_no_publication(self):
        with self.assertRaisesRegex(ValueError, "Missing regular file"):
            self.append(["new.csv", "missing.csv"])
        self.assertFalse((self.root / "evidence/new.csv").exists())


if __name__ == "__main__":
    unittest.main()
