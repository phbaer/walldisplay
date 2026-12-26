"""Sign unsigned OTA build artifacts in a job that never compiles code.

Shared by the preview and release signers. The build job hands over exactly the
files in BUILD_FILES plus source-sha.txt; the key exists only in the signer.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import rsa

# Name in the handed-over artifact -> path in the build directory that
# firmware_release.package() reads.
BUILD_FILES = {
    "walldisplay-unsigned.bin": "walldisplay.bin",
    "bootloader.bin": "bootloader/bootloader.bin",
    "partition-table.bin": "partition_table/partition-table.bin",
    "ota_data_initial.bin": "ota_data_initial.bin",
    "partitions.csv": "partitions.csv",
}


def collect(build: Path, output: Path, source_sha: str, partitions: Path = Path("partitions.csv")) -> None:
    """Gather an unsigned build for the signer."""
    output.mkdir(parents=True, exist_ok=False)
    for name, path in BUILD_FILES.items():
        shutil.copyfile(partitions if name == "partitions.csv" else build / path, output / name)
    (output / "source-sha.txt").write_text(f"{source_sha}\n", encoding="ascii")


def check_input(input_dir: Path, source_sha: str, extra: frozenset[str] = frozenset()) -> None:
    """Refuse anything but the expected files built from the expected commit."""
    if {path.name for path in input_dir.iterdir()} != {*BUILD_FILES, "source-sha.txt", *extra}:
        raise SystemExit("The unsigned build artifact has an unexpected file set")
    if (input_dir / "source-sha.txt").read_text().strip() != source_sha:
        raise SystemExit("The unsigned build artifact does not match the selected commit")


def take_signing_key() -> bytes:
    """Remove the key from the environment, so that no child process inherits it."""
    key_value = os.environ.pop("OTA_SIGNING_KEY_PEM", "")
    if not key_value:
        raise SystemExit("OTA_SIGNING_KEY_PEM is required to sign the firmware")
    key_bytes = key_value.encode()
    try:
        key = serialization.load_pem_private_key(key_bytes, password=None)
    except (ValueError, TypeError) as error:
        raise SystemExit("OTA_SIGNING_KEY_PEM is not a valid unencrypted private PEM") from error
    if not isinstance(key, rsa.RSAPrivateKey) or key.key_size != 3072:
        raise SystemExit("OTA_SIGNING_KEY_PEM must be an RSA-3072 private key")
    return key_bytes


def sign_build(input_dir: Path, key_bytes: bytes, build: Path) -> None:
    """Sign the image, verify the signature, and lay the files out as a build directory."""
    with tempfile.TemporaryDirectory(prefix="walldisplay-sign-") as temporary:
        key_file = Path(temporary) / "ota-signing-key.pem"
        key_file.touch(mode=0o600)
        key_file.write_bytes(key_bytes)
        signed = Path(temporary) / "walldisplay-signed.bin"
        subprocess.run([
            sys.executable, "-m", "espsecure", "sign-data", "--version", "2",
            "--keyfile", str(key_file), "--output", str(signed),
            str(input_dir / "walldisplay-unsigned.bin"),
        ], check=True)
        subprocess.run([
            sys.executable, str(Path(__file__).with_name("check_signed_firmware.py")),
            "--image", str(signed), "--key", str(key_file),
        ], check=True)
        build.mkdir(exist_ok=False)
        for name, path in BUILD_FILES.items():
            (build / path).parent.mkdir(exist_ok=True)
            shutil.copyfile(signed if path == "walldisplay.bin" else input_dir / name, build / path)
