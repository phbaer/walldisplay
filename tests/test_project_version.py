"""Project-version synchronization checks."""
from pathlib import Path
import tempfile
import unittest

from tools.sync_project_version import contract_version, project_version, synchronize

ROOT = Path(__file__).resolve().parents[1]


class ProjectVersionTests(unittest.TestCase):
    def test_checked_in_references_match_canonical_version(self):
        self.assertRegex(project_version(), r"^[0-9]+\.[0-9]+\.[0-9]+$")
        self.assertRegex(contract_version(), r"^[0-9]+$")
        self.assertEqual(synchronize(check=True), [])

    def test_every_copy_is_rewritten(self):
        """A changed canonical value must reach each file that repeats it."""
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("pyproject.toml", "uv.lock", "include/walldisplay/app_config.h",
                         "config/blueprints/automation/walldisplay/mqtt_sync.yaml",
                         *(f"{base}custom_components/walldisplay_sync/{file}" for base in ("", "config/")
                           for file in ("manifest.json", "__init__.py"))):
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_text((ROOT / name).read_text())
            header = root / "include/walldisplay/app_config.h"
            header.write_text(header.read_text().replace(f'APP_CONTRACT_VERSION "{contract_version()}"', 'APP_CONTRACT_VERSION "99"'))
            project = root / "pyproject.toml"
            project.write_text(project.read_text().replace(f'version = "{project_version()}"', 'version = "9.8.7"', 1))
            self.assertEqual(len(synchronize(root, check=True)), 7)
            synchronize(root)
            self.assertEqual(synchronize(root, check=True), [])
            for name in ("custom_components/walldisplay_sync/__init__.py",
                         "config/blueprints/automation/walldisplay/mqtt_sync.yaml"):
                self.assertIn('"99"', (root / name).read_text())


if __name__ == "__main__":
    unittest.main()
