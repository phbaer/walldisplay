#!/usr/bin/env python3
"""Hand an unsigned release build to the signing job, then sign and package it there."""
import argparse
from pathlib import Path

from firmware_release import git, package, validate_tag
from ota_signing import check_input, collect, sign_build, take_signing_key


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    collecting = commands.add_parser("collect", help="Gather the unsigned build (build job, no key)")
    collecting.add_argument("--build-dir", type=Path, default=Path("build"))
    collecting.add_argument("--output-dir", type=Path, required=True)
    signing = commands.add_parser("sign", help="Sign and package it (signing job)")
    signing.add_argument("--input-dir", type=Path, required=True)
    signing.add_argument("--build-dir", type=Path, default=Path("build-signed-release"))
    signing.add_argument("--version", required=True)
    signing.add_argument("--server", required=True)
    signing.add_argument("--repo", required=True)
    args = parser.parse_args()

    source_sha = git("rev-parse", "HEAD")
    if args.action == "collect":
        collect(args.build_dir, args.output_dir, source_sha)
        return
    # Take the key first: no process started below may inherit it.
    key_bytes = take_signing_key()
    validate_tag(args.version)
    check_input(args.input_dir, source_sha)
    if (args.input_dir / "partitions.csv").read_bytes() != Path("partitions.csv").read_bytes():
        raise SystemExit("The build used a different partition table than the tagged commit")
    sign_build(args.input_dir, key_bytes, args.build_dir)
    package(args.version, args.server, args.repo, build=args.build_dir, source_sha=source_sha)


if __name__ == "__main__":
    main()
