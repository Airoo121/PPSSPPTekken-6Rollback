# T6RollbackPSP iOS Test 1 build kit

This prepares an **unsigned ARM64 iPhone app**, using the existing modified
PPSSPP rollback source. It does not produce or install an IPA on Windows.
The first iOS compilation, signing, device test, and Android cross-play test
are still required. Existing Android/Windows rollback failures remain open.

The app is named **T6RollbackPSP iOS Test 1**, with bundle identifier
`org.ppsspp.ppsspp.rollbacktest` and URL scheme `t6rollbackpsp`. It uses a
separate app container from official PPSSPP. A signing service may need to
adjust the bundle identifier to a unique identifier owned by the signer.

## Prepare the kit on Windows

From this source directory, run with explicit committed source revisions:

```powershell
python ios_build.py export --repo PATH_TO_PPSSPP --revision ROLLBACK_COMMIT --base PUBLIC_UPSTREAM_BASE --out NEW_KIT_FOLDER
```

The exporter reconstructs and checks the exact Git trees in private temporary
indexes. It exports the main source patch and patches to changed submodules,
including the relay client. This avoids relying on unpublished submodule
commits. It does not alter the checkout or the user's staging area. The kit
includes source patches and licenses, not games, savedata, device logs,
settings, credentials, or signing keys. Keep it private until reviewed.

## Compile on a Mac or cloud Mac

Requires Xcode with the iPhoneOS SDK, CMake, Python 3.9+, Git, and network
access to the public upstream repositories. The full submodule checkout
includes prebuilt iOS FFmpeg and MoltenVK libraries.

```bash
python3 ios_build.py prepare --kit "$PWD" --source ../rollback-source
bash build_on_mac.sh ../rollback-source ../build-ios ../ios-output
```

All destination directories must be new. No existing builds are deleted.
The build uses Release optimization, ARM64, the upstream `IOS_APP_STORE=ON`
configuration, and no in-app purchases. This configuration avoids the private
permissions and jailbreak-specific packaging in the upstream `b-ios.sh`.
It is a local test build, not an App Store submission.

Stock iOS cannot use the native JIT backend in this configuration. The IR
interpreter is used instead. Rollback performance and determinism across
this backend and Android's JIT are **unverified**; do not promise 60 FPS.

## Optional GitHub Actions build

After reviewing the source patches, put the **contents of the exported kit**
in a repository you control, including `.github/workflows/ios-rollback.yml`.
Manually run the workflow from Actions, or explicitly add/change a root
`build-request.txt` on `main` to request one build. It uses a hosted macOS runner to
compile an unsigned IPA and retain a build log and debug symbols. Private
repository jobs may consume billed runner time; check your account's limits
before starting. Ordinary source pushes do not request a build. This preparation does
not upload source, create a repository, or start a remote build.

Download `T6RollbackPSP-iOS-Test-1-UNSIGNED` from the successful run.
The `.ipa` **must be signed** using a valid iOS provisioning/signing method
before installation on a stock iPhone. No Apple credentials are needed in
the build kit. Do not put credentials or certificates in this repository.

## First Android/iPhone test

1. Sign and install the separate test app; launch it before adding a game.
2. Use the exact same legally obtained Tekken 6 ISO on both devices. Match
   relay settings and keep rollback opt-in on both. Do not import a savestate.
3. Confirm normal networking with rollback OFF, then try rollback ON.
4. Capture activation, both players moving/attacking, a KO, round two,
   rematch, return to lobby, and an intentional opponent disconnect.
5. Keep both sides' reports and the iOS build symbols if either stops.

Do not treat an activation message alone as a passed rollback test.

References: [PPSSPP iOS support](https://www.ppsspp.org/docs/reference/ios-support/),
[Xcode requirements](https://developer.apple.com/xcode/system-requirements),
[GitHub macOS runners](https://docs.github.com/en/actions/reference/runners/github-hosted-runners).
