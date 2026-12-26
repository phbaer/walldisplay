# Test builds and releases

How firmware and integration builds, tags, and releases work on Forgejo and GitHub. Moved unchanged from the README section "Test builds and releases"; the [README](../../README.md) remains the overview.

The GitHub HACS workflow runs the HACS validator from a container image pinned by digest. Every version of the `hacs/action` action starts that image's moving `main` tag, so pinning the action's commit would not pin the code. The validation job may only read the repository; only the release job may write. To update the validator, replace the digest after checking the new image. This repository is mirrored from Forgejo to GitHub. For each `v*` tag received by GitHub, the workflow publishes the Home Assistant integration ZIP except for Forgejo firmware preview tags containing `-pr.`. An exact `vMAJOR.MINOR.PATCH` tag creates a normal latest release, while a tag with another prerelease suffix such as `-beta.1` or `-rc.1` creates a prerelease. Non-default branch pushes create no release; they upload the ZIP as a workflow artifact. These GitHub releases contain the integration only; Forgejo remains the source for signed firmware releases. The workflows use the GitHub CLI to create a release only when it is missing and upload the integration ZIP separately, so rerunning a tag never tries to rewrite an existing release's target commit. No release branches are required.

Before the Python tests, the firmware build job runs `ruff check` and `mypy` with the settings in [pyproject.toml](../../pyproject.toml): Ruff reports only defects (undefined or unused names and likely bugs), and mypy checks the integration.

When repairing an existing tag, run the HACS workflow manually from a branch containing the current workflow, with the tagged commit as `ref` and the existing release tag as `tag`; the workflow refuses a `ref` that is not the tag's commit. A tag-triggered run uses the workflow file stored at that tag, so an older tag cannot automatically pick up later workflow fixes. The workflow's release job needs `contents: write`; if the repository or organization defaults to read-only tokens, enable read/write workflow permissions in GitHub Actions settings.

Before running a Forgejo firmware release, create a repository **Actions variable** named `PUBLIC_URL` containing `https://git.baer.one` (without a trailing `/`). Forgejo reserves names beginning with `FORGEJO_`, so use `PUBLIC_URL` exactly. The workflow uses this value because `forgejo.server_url` can resolve to an internal Docker hostname; it is used for release API access and embedded in OTA manifest download links.

Forgejo is the primary source for firmware builds, signed releases, and OTA assets. The [Forgejo firmware workflow](../../.forgejo/workflows/release-firmware.yaml) uses the shared build, validation, and packaging scripts. GitHub firmware building and publishing are disabled; do not configure `OTA_SIGNING_KEY_PEM` on GitHub. GitHub publishes HACS integration releases for existing release tags and packages branch previews as workflow artifacts. After checkout, each job adds its exact workspace path to Git’s `safe.directory` configuration inside the build container, allowing Git commands against the runner-owned checkout without trusting arbitrary directories.

Build behavior:

| Trigger | Result | Signing |
| --- | --- | --- |
| Branch push, PR, or manual run with empty `release_tag` | `dev-<checked-out SHA>` workflow artifacts, retained for 14 days | Unsigned; remote OTA disabled |
| Tag such as `v1.0.0-beta.1` or `v1.0.0-rc.1` | Prerelease with update image, merged factory image, partition archive, changelog, and OTA manifest | Required |
| Tag such as `v1.0.0` | Stable release with the same assets | Required |

To make a PR build available to Home Assistant OTA, first create a repository label named `firmware-preview` in Forgejo if it is not present. A maintainer reviews the PR head and adds that label. The workflows accept Forgejo’s label update event only when it identifies this label and the label is present on the PR. The signer checks that approval still exists before publishing. This triggers a separate build for open PRs from branches in this repository. The build job verifies that OTA signature checking is enabled and build-time signing is disabled. It has no signing secret; a separate trusted workflow, running from the PR's base commit, downloads only the bounded build artifact, signs it with the Forgejo `OTA_SIGNING_KEY_PEM` secret, and publishes a Forgejo prerelease named `v<project-version>-pr.<PR>.<run-id>.<attempt>`. Fork PRs and ordinary branch pushes cannot use this path. To preview a later PR commit, remove and reapply the label after reviewing that commit. The integration offers it only for panels where **Configure → Firmware updates → Offer pull request previews** (`update_previews`) is on; **Install Firmware Update** or the Repairs flow can then install it when its SemVer is newer than the panel's current version. A preview sorts before the release candidates of the same version (`1.4.0-pr.41.…` is older than `1.4.0-rc.1`), so a panel that runs a candidate needs a [downgrade request](#install-older-firmware). The device must already trust the matching project key. Pushing a preview tag does not start the firmware release workflow, which ignores tags containing `-pr.`. Closing or merging the PR removes its signed preview releases and tags. If the firmware tag is mirrored to GitHub, the GitHub workflow validates it but skips a duplicate HACS release; the branch workflow provides the integration ZIP as an artifact.

The preview signature is made with the project's private RSA-3072 OTA key, stored as the Forgejo repository secret `OTA_SIGNING_KEY_PEM`. The matching verification key is trusted by the firmware. No job that compiles firmware receives the private key; only the separate signer jobs do. The label protects against mistakes, not against people with write access: anyone who can push a branch can also push a workflow that reads repository secrets. Treat adding `firmware-preview` as approval to publish and sign that exact reviewed commit for OTA testing. Restrict who can apply the label and who can edit release workflow files.

Releases are split the same way. The `release-build` job compiles the unsigned image, runs the checks, and generates the changelog without the signing key. The `release` job compiles nothing: it selects the tag and commit itself, refuses files built from another commit or with another partition table, signs the image, verifies the signature, and publishes. Compiled third-party components and the packages installed for the changelog therefore never run next to the key. A missing or malformed key fails the `release` job after the build. Both signers share [ota_signing.py](../../tools/ota_signing.py).

To publish a release candidate, tag the merged commit on the default branch:

```sh
git tag -a v1.0.0-rc.1 -m "First release candidate"
git push origin v1.0.0-rc.1
```

Push the tag to your Forgejo remote to publish firmware (`origin` in the example above). The Forgejo mirror must mirror `refs/tags/v*`; once GitHub receives a new tag, its integration workflow publishes the matching GitHub release automatically. Do not create or retain release branches. Non-default GitHub branches publish the HACS ZIP as a workflow artifact with 14-day retention. The legacy cleanup workflow removes releases and tags created by the old branch preview workflow.

If a tag was already mirrored before the workflow commit, no new GitHub push event occurs. A maintainer can manually run the HACS workflow with `ref` set to the tagged commit and `tag` set to the existing release tag on the default branch; this is also the recovery path for an existing release. The firmware workflow verifies that its checked-out commit matches an exact tag. Tags use `vMAJOR.MINOR.PATCH` with an optional SemVer prerelease suffix and must fit the firmware's 32-character manifest version limit. The checked-in project and blueprint version stays without a suffix (for example `1.4.0`), while each tagged firmware build embeds its exact tag (for example `v1.0.0-rc.8`) in `APP_FW_VERSION`. Home Assistant can therefore order successive release candidates correctly; the stable `v1.0.0` image reports the stable version and is not offered an older RC.

Download ordinary test packages from the workflow run's artifacts. They contain the update image, merged factory image, partition archive, and build metadata; they deliberately have no OTA manifest pointing at a nonexistent release. Published manifests contain the source commit SHA and the hash and size of the final signed binary. To test OTA, use a signed PR preview or a tagged prerelease manifest and the key already trusted by the panel. A prerelease label does not restrict firmware installation.

Publish a new `rc.2`, `rc.3`, etc. for each revision. Firmware publishing refuses existing firmware assets and never overwrites them; protect `v*` tags against unauthorized creation, movement, and deletion in repository settings. Restrict manual release runs and changes to release workflows to trusted maintainers. Use isolated runners for untrusted PR builds, especially on self-hosted Forgejo. Job conditions separate routine builds from signing but do not replace host-level access controls. Keep the firmware signing secret on Forgejo only.

Forgejo updates the wiki changelog only for stable firmware releases; each prerelease still includes its own changelog. The changelog lists commit titles, grouped by their Conventional Commits type; a stable release lists everything since the previous stable one, without separate sections for its candidates. The publisher reuses an existing empty draft release, which recovers a failure before the first asset upload. Tagged releases and their firmware assets are preserved. Closed PR previews are cleaned up separately. No automatic promotion or rolling test OTA channel is configured.

Forgejo uses its supported `upload-artifact@v3` action; see [Forgejo artifact compatibility](https://forgejo.org/docs/v15.0/user/actions/advanced-features/). Run `python -m unittest discover -s tests -p 'test_firmware_release.py'` to check tag validation, source identity, packaging, and overwrite protection locally.

## Install older firmware

A panel refuses firmware older than the version it runs and reports `Firmware is older than the installed version; set allow_downgrade to install it` in `state/update`. The same version can always be installed again. To go back on purpose, publish a non-retained JSON request instead of the plain manifest URL, or enter it in the panel's **Panel Update Manifest URL** text entity (up to 255 characters):

```sh
mosquitto_pub -t panel/living-room/cmd/update -q 1 \
  -m '{"url":"https://git.example.org/owner/repo/releases/download/v1.3.0/walldisplay-v1.3.0.json","allow_downgrade":true}'
```

The override applies to that one request; signature, hash and size are still checked. Releases up to `v1.4.0-rc.4` predate this request format and accept only a plain URL, including for older firmware. The integration never sends the override: its button and Repairs flow only install newer versions.

The build writes the version into the signed image (`PROJECT_VER`), and the packaging step fails when it differs from the release tag. The panel checks the manifest's version before the download and the image's own version before switching to it. Images from before this change report the version `1` and count as older.
