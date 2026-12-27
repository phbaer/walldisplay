"""The signing job accepts only the expected files of the expected commit."""
import os
from pathlib import Path
import sys
from unittest.mock import patch

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec, rsa
import pytest
import yaml

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import ota_signing  # noqa: E402

SHA = "a" * 40


def _pem(key) -> str:
    return key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                             serialization.NoEncryption()).decode()


def _collected(tmp_path: Path) -> Path:
    build = tmp_path / "build"
    for path in ota_signing.BUILD_FILES.values():
        (build / path).parent.mkdir(parents=True, exist_ok=True)
        (build / path).write_bytes(path.encode())
    output = tmp_path / "input"
    ota_signing.collect(build, output, SHA, partitions=build / "partitions.csv")
    return output


def test_accepts_what_the_build_job_collected(tmp_path):
    ota_signing.check_input(_collected(tmp_path), SHA)


def test_refuses_another_commit_and_unexpected_files(tmp_path):
    folder = _collected(tmp_path)
    with pytest.raises(SystemExit, match="selected commit"):
        ota_signing.check_input(folder, "b" * 40)
    (folder / "preview.json").write_text("{}")
    with pytest.raises(SystemExit, match="file set"):
        ota_signing.check_input(folder, SHA)
    ota_signing.check_input(folder, SHA, frozenset({"preview.json"}))
    (folder / "bootloader.bin").unlink()
    with pytest.raises(SystemExit, match="file set"):
        ota_signing.check_input(folder, SHA, frozenset({"preview.json"}))


def test_takes_only_an_rsa_3072_key_and_clears_the_environment():
    good = _pem(rsa.generate_private_key(public_exponent=65537, key_size=3072))
    with patch.dict(os.environ, {"OTA_SIGNING_KEY_PEM": good}):
        assert ota_signing.take_signing_key() == good.encode()
        assert "OTA_SIGNING_KEY_PEM" not in os.environ
    for bad in ("", "not a key", _pem(ec.generate_private_key(ec.SECP256R1())),
                _pem(rsa.generate_private_key(public_exponent=65537, key_size=2048))):
        with patch.dict(os.environ, {"OTA_SIGNING_KEY_PEM": bad}), pytest.raises(SystemExit):
            ota_signing.take_signing_key()


def test_no_job_that_builds_firmware_receives_the_signing_key():
    jobs = yaml.safe_load((ROOT / ".forgejo/workflows/release-firmware.yaml").read_text())["jobs"]
    holders = [name for name, job in jobs.items() if "OTA_SIGNING_KEY_PEM" in str(job)]
    assert holders == ["release"]
    commands = "\n".join(step.get("run", "") for step in jobs["release"]["steps"])
    for builder in ("ci_firmware.sh", "idf.py", "build_preview_firmware.py", "pip install"):
        assert builder not in commands
    assert jobs["release"]["needs"] == "release-build"
