#!/usr/bin/env python3
import copy
import hashlib
import io
import unittest
from unittest.mock import patch
from pathlib import Path

import sync_public_release_table as sync


def rel(tag, published, names, draft=False):
    return {"tag_name": tag, "published_at": published, "draft": draft, "prerelease": False,
            "assets": [{"name": name, "state": "uploaded", "size": 20,
                        "browser_download_url": sync.REPO + "/releases/download/" + tag + "/" + name}
                       for name in names]}


class ReleaseTable(unittest.TestCase):
    def setUp(self):
        self.rows = [rel("android-v1", "2026-01-01", ["old.apk"]),
                     rel("android-v2", "2026-02-01", ["a.apk", "b.apk", "a.apk.sha256"]),
                     rel("linux-v1", "2026-02-02", ["linux.tar.gz"]),
                     rel("ios-unsigned-latest", "2026-01-03", ["app.ipa"]),
                     rel("android-v3", "2026-03-01", ["draft.apk"], True)]

    def test_select(self):
        selected = sync.select(self.rows)
        self.assertEqual(selected["android"][0]["tag_name"], "android-v2")
        self.assertEqual(len(selected["android"][1]), 2)
        self.assertIn("Unsigned; signing required", sync.render(selected))
        self.assertIn("No recognized public package", sync.render(selected))
        self.assertNotIn("draft.apk", sync.render(selected))

    def test_block_only(self):
        old = "before\n" + sync.START + "\nold\n" + sync.END + "\nafter"
        new = sync.replace_block(old, sync.render(sync.select(self.rows)))
        self.assertTrue(new.startswith("before\n"))
        self.assertTrue(new.endswith("\nafter"))
        self.assertEqual(new, sync.replace_block(new, sync.render(sync.select(self.rows))))
        with self.assertRaises(ValueError):
            sync.replace_block(old + sync.START, "new")
        with self.assertRaises(ValueError):
            sync.replace_block(sync.END + sync.START, "new")

    def test_invalid_url(self):
        rows = copy.deepcopy(self.rows)
        rows[1]["assets"][0]["browser_download_url"] = "https://example.com/a.apk"
        with self.assertRaises(ValueError):
            sync.select(rows)
        with self.assertRaises(ValueError):
            sync.select([])

    def test_cached_audit_and_changed_asset(self):
        payload = b"asset"
        rows = [rel("linux-v1", "2026-02-02", ["linux.tar.gz"])]
        asset = rows[0]["assets"][0]
        asset.update(size=len(payload), id=9, updated_at="2026-02-02",
                     digest="sha256:" + hashlib.sha256(payload).hexdigest(), download_count=7)
        receipts = {}
        selected = sync.select(rows)
        original_key = sync.audit_key(selected)
        with patch.object(sync, "urlopen", return_value=io.BytesIO(payload)) as network:
            report = sync.verify(selected, receipts)
            self.assertEqual(report[0]["status"], "verified")
            self.assertEqual(network.call_count, 1)
        with patch.object(sync, "urlopen", side_effect=AssertionError("cache should avoid downloading")):
            report = sync.verify(selected, receipts)
            self.assertEqual(report[0]["status"], "cached-verified")
            self.assertFalse(report[0]["download_attempted"])
        asset["download_count"] = 8
        self.assertEqual(sync.audit_key(sync.select(rows)), original_key)
        self.assertEqual(sync.download_metrics(rows)["total"], 8)
        asset["updated_at"] = "2026-02-03"
        self.assertNotEqual(sync.audit_key(sync.select(rows)), original_key)
        with patch.object(sync, "urlopen", return_value=io.BytesIO(payload)) as network:
            self.assertEqual(sync.verify(sync.select(rows), receipts)[0]["status"], "verified")
            self.assertEqual(network.call_count, 1)

    def test_readme_markers(self):
        document = (sync.ROOT / "README.md").read_text(encoding="utf-8")
        self.assertEqual(document.count(sync.START), 1)
        self.assertEqual(document.count(sync.END), 1)
        self.assertLess(document.index(sync.START), document.index(sync.END))


if __name__ == "__main__":
    unittest.main()
