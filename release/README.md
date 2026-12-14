# Firmware Release Signing Keys

Release manifests (`manifest.json`) built from annotated `vX.Y.Z` tags are signed by [the release workflow](../.github/workflows/release.yml) using `minisign`.

> **Placeholder notice:** [`release/minisign.pub`](minisign.pub) is currently a **placeholder** and NOT a valid signing key. The repository owner must replace it with a real public key before tagging a release or deploying the Pi OTA verifier.

## 1. Generate the Signing Keypair (Owner Only)

Run `minisign` on a trusted workstation:

```sh
minisign -G -p release/minisign.pub -s ~/.minisign/aa-release.key
```

- When prompted, set a strong password (recommended), or pass `-W` if you want an unencrypted key.
- Keep `~/.minisign/aa-release.key` private; **never** commit the secret key file to git.
- Commit the generated `release/minisign.pub` to this repository (replacing the placeholder).

## 2. Configure GitHub Actions Secrets

In the GitHub repository settings, go to **Settings -> Secrets and variables -> Actions -> New repository secret** and add:

1. `MINISIGN_SECRET_KEY` (required): paste the full contents of `~/.minisign/aa-release.key` (typically two lines: the `untrusted comment:` header line and the base64 key line).
2. `MINISIGN_PASSWORD` (optional): set this to the password used when running `minisign -G`. Leave unset/empty only if you generated the key with `-W` or an empty password.

Tag-triggered release builds fail immediately if `MINISIGN_SECRET_KEY` is missing or empty.

## 3. Verifying Release Assets on the Raspberry Pi

Before flashing `firmware.bin`, verify both the manifest signature and the binary hash:

```sh
minisign -Vm manifest.json -p release/minisign.pub -x manifest.json.minisig
sha256sum firmware.bin   # compare against "sha256" and "size_bytes" in manifest.json
```

## 4. Dry-Run Workflow Verification

To test the release pipeline on a branch without creating a tag, publishing a GitHub Release, or configuring signing keys, trigger [the release workflow](../.github/workflows/release.yml) manually in GitHub Actions (**Actions -> Release -> Run workflow**):

- Keep **`dry_run`** checked (`true`, the default).
- Set **`tag`** to any lightweight label (defaults to `dry-run`; used only as the `"tag"` metadata field in `manifest.json`).

In dry-run mode the workflow:

1. Runs `./host_tests/run.sh` and builds the `Release` preset (`AA_STM.elf` / `AA_STM.bin`).
2. Verifies the ELF embeds `AA_BUILD` and the current `git describe --always --dirty --abbrev=8` output (and sets `expected_banner` in `manifest.json` to `AA_BUILD: <describe>`).
3. Stages `firmware.bin`, `manifest.json`, and `AA_STM.elf` and uploads them as a regular workflow artifact (`release-dry-run-<run_number>`).
4. **Skips** `minisign` signing and GitHub Release creation. (Triggering `workflow_dispatch` with `dry_run=false` is rejected; official signed releases require pushing an annotated `vX.Y.Z` tag.)

