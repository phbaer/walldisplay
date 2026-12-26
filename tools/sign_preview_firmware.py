#!/usr/bin/env python3
"""Sign a reviewed preview image and publish it as a Forgejo prerelease."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from urllib.request import Request, urlopen

from firmware_release import package, validate_tag
from ota_signing import check_input, sign_build, take_signing_key


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, required=True)
    parser.add_argument("--source-sha", required=True)
    parser.add_argument("--pr-number", required=True, type=int)
    parser.add_argument("--server", required=True)
    parser.add_argument("--repo", required=True)
    args = parser.parse_args()
    # The publisher started below reads it from the environment too.
    token = os.environ.get("RELEASE_TOKEN")
    if not token:
        raise SystemExit("RELEASE_TOKEN must be set")

    if not re.fullmatch(r"[0-9a-f]{40}", args.source_sha):
        raise SystemExit("Source SHA must be a full lowercase commit hash")
    if args.pr_number <= 0:
        raise SystemExit("PR number must be positive")

    key_bytes = take_signing_key()
    input_dir = args.input_dir.resolve(strict=True)
    check_input(input_dir, args.source_sha, frozenset({"preview.json"}))
    try:
        metadata = json.loads((input_dir / "preview.json").read_text())
        tag = metadata["tag"]
        version = metadata["version"]
        run_id = metadata["run_id"]
        run_attempt = metadata["run_attempt"]
        metadata_pr = metadata["pr_number"]
        metadata_sha = metadata["source_sha"]
    except (KeyError, TypeError, ValueError) as error:
        raise SystemExit("Preview metadata is invalid") from error
    if not isinstance(tag, str) or not isinstance(version, str):
        raise SystemExit("Preview metadata version fields are invalid")
    validate_tag(tag)
    if (tag.removeprefix("v") != version
            or metadata_sha != args.source_sha or metadata_pr != args.pr_number
            or not isinstance(run_id, int) or run_id <= 0
            or not isinstance(run_attempt, int) or run_attempt <= 0):
        raise SystemExit("Preview metadata does not match the selected PR commit")
    base, separator, suffix = version.partition("-pr.")
    if (not separator or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", suffix)
            or suffix.split(".", 1)[0] != str(args.pr_number)
            or tag != f"v{base}-pr.{args.pr_number}.{run_id}.{run_attempt}"):
        raise SystemExit("Preview tag does not match the PR and build run")

    build = Path("build-preview-input")
    sign_build(input_dir, key_bytes, build)
    # The signer checks out the PR's base commit; package the reviewed table.
    shutil.copyfile(input_dir / "partitions.csv", Path("partitions.csv"))
    package(tag, args.server, args.repo, build=build, source_sha=args.source_sha)

    request = Request(
        f"{args.server.rstrip('/')}/api/v1/repos/{args.repo}/pulls/{args.pr_number}",
        headers={"Authorization": f"Bearer {token}"},
    )
    with urlopen(request, timeout=30) as response:
        pr = json.load(response)
    if (pr["state"] != "open" or pr["head"]["sha"] != args.source_sha
            or not any(label["name"] == "firmware-preview" for label in pr["labels"])):
        print("Skipping publication because the PR is closed, its head changed, or preview approval was withdrawn")
        return

    notes = Path("preview-release-notes.md")
    notes.write_text(
        f"Signed Home Assistant OTA preview for PR #{args.pr_number}.\n\n"
        f"Built from commit `{args.source_sha}`. This prerelease is intended for testing and "
        "uses the project's trusted OTA signing key. A later preview or stable release may supersede it.\n"
    )
    publisher = [
        sys.executable, "tools/publish_forgejo_release.py",
        "--server", args.server, "--repo", args.repo,
        "--tag", tag, "--title", f"Wall Display PR #{args.pr_number} preview {tag}",
        "--notes-file", str(notes), "--release-dir", "dist",
        "--target-commitish", args.source_sha, "--prerelease",
    ]
    subprocess.run(publisher, check=True)


if __name__ == "__main__":
    main()
