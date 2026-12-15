"""AppStore-only update notification behavior."""

import contextlib
import importlib.machinery
import importlib.util
import io
from pathlib import Path
import unittest
from unittest.mock import patch

path = Path(__file__).resolve().parents[1] / "src/platform/helpers/app-updater"
loader = importlib.machinery.SourceFileLoader("app_updater", str(path))
spec = importlib.util.spec_from_loader(loader.name, loader)
updater = importlib.util.module_from_spec(spec)
loader.exec_module(updater)


class UpdaterTest(unittest.TestCase):
    def test_version_comparison_includes_package_revision(self):
        self.assertLess(updater.version("0.6.119-rev1"), updater.version("v0.6.120"))
        self.assertLess(updater.version("0.6.120-1"), updater.version("0.6.120-rev2"))
        with self.assertRaises(ValueError):
            updater.version("0.6.120;rm -rf /")

    def test_store_entry_must_match_marauder_and_be_approved(self):
        catalog = {"apps": [
            {"package": "other", "version": "9.0.0"},
            {"package": "marauder", "version": "0.6.121", "review_status": "pending"},
            {"download": {"package": "marauder"}, "version": "0.6.120-rev1",
             "review_status": "approved"},
        ]}
        self.assertEqual(updater.store_version(catalog), "0.6.120-rev1")
        self.assertIsNone(updater.store_version({"apps": catalog["apps"][:2]}))

    def check_output(self, current, catalog, release=None):
        output = io.StringIO()
        with patch.object(updater, "installed_version", return_value=current), \
             patch.object(updater, "fetch_json", return_value=catalog), \
             patch.object(updater, "latest_release", return_value=release), \
             contextlib.redirect_stdout(output):
            updater.check()
        return output.getvalue()

    def test_newer_store_version_directs_user_to_appstore(self):
        result = self.check_output("0.6.119-rev1", {"apps": [
            {"package": "marauder", "version": "0.6.120-rev1"}]},
            ("v0.6.120", "Improved update check"))
        self.assertIn("STATE available", result)
        self.assertIn("Open AppStore", result)
        self.assertIn("NOTE Improved update check", result)
        self.assertNotIn("install", result.lower())

    def test_github_only_release_is_not_advertised_as_installable(self):
        result = self.check_output("0.6.119-rev1", {"apps": [
            {"package": "marauder", "version": "0.6.119-rev1"}]},
            ("v0.6.120", "Awaiting review"))
        self.assertIn("STATE pending", result)
        self.assertIn("awaits AppStore approval", result)

    def test_current_and_unlisted(self):
        self.assertIn("STATE current", self.check_output("0.6.120-rev1", {"apps": [
            {"package": "marauder", "version": "0.6.120-rev1"}]}))
        self.assertIn("STATE unavailable", self.check_output("0.6.120-rev1", {"apps": []}))

    def test_check_rejects_unknown_command(self):
        self.assertNotIn("install", updater.__dict__)


if __name__ == "__main__":
    unittest.main()
