# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Launcher update selection, integrity and failure checks."""

import hashlib
import io
import tempfile
import unittest
from unittest.mock import patch

import updates


class UpdateTests(unittest.TestCase):
    def setUp(self):
        self.data = b"test installer"
        self.asset = {
            "name": updates.ASSET,
            "size": len(self.data),
            "digest": "sha256:" + hashlib.sha256(self.data).hexdigest(),
            "browser_download_url": f"https://github.com/{updates.REPO}/releases/download/v1.10.0/{updates.ASSET}",
        }
        self.release = {"tag_name": "v1.10.0", "assets": [self.asset]}

    def test_numeric_stable_versions(self):
        self.assertTrue(updates.available(self.release, "v1.9.9"))
        for current in ("1.10.0", "v2.1.0"):
            self.assertIsNone(updates.available(self.release, current))
        for key in ("prerelease", "draft"):
            self.assertIsNone(
                updates.available(dict(self.release, **{key: True}), "v0.0.0")
            )

    def test_invalid_metadata(self):
        for key, value in (
            ("digest", None),
            ("size", -1),
            ("browser_download_url", "https://example.org"),
        ):
            with self.subTest(key=key), patch.dict(
                self.asset, {key: value}
            ), self.assertRaises(ValueError):
                updates.available(self.release, "v0.0.0")

    def test_download(self):
        update = updates.available(self.release, "v0.0.0")
        with tempfile.TemporaryDirectory() as folder, patch.object(
            updates, "urlopen", return_value=io.BytesIO(self.data)
        ):
            path = updates.download(update, folder, lambda n: None)
            self.assertEqual(path.read_bytes(), self.data)
        for bad in (self.data[:-1], self.data + b"x", b"x" * len(self.data)):
            with tempfile.TemporaryDirectory() as folder, patch.object(
                updates, "urlopen", return_value=io.BytesIO(bad)
            ), self.assertRaises(ValueError):
                updates.download(update, folder, lambda n: None)
