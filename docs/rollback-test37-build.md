# Tekken 6 rollback Test 37: Android and Windows

This is an experimental PPSSPP fork. The verified game profile is Tekken 6
(USA, ULUS10466). Support for every fighting game is not implemented.
Use matching test builds and the exact same ISO on both peers.

## Included behavior

- Opt-in experimental relay rollback using input prediction, machine snapshots,
  correction replay, and independent literal-input replay verification.
- One frame of local input delay. Existing history/prediction bounds and full
  state verification remain enabled.
- A network setting enables rollback; supported, consenting peers negotiate
  activation. Merely enabling the setting does not prove activation.
- Android test package `org.ppsspp.ppsspp.rollbacktest`, separate from official
  PPSSPP. The Java/JNI namespace remains unchanged.
- Test 37 adds bounded compiler-prefix/rounding-policy diagnostics at existing
  correction and reference endpoints, with no per-frame RAM sampler.

Test 37 is a diagnostic update, not a confirmed FPS or crash fix. Android to
Android still has severe intermittent stutters. Earlier freezes and guarded
session exits remain under investigation. Do not disable validation or relax
floating-point comparisons to disguise disagreements.

## Recorded test on 2 November 2026

The Vivo/Samsung pair returned to Room 20. The recorded Vivo reports cover
three rounds and ten successful correction/reference checks without a mismatch.
The user still observed approximately 1 FPS, recovering through 37/57 FPS while
both players moved and attacked, and approximately 58–60 FPS idle.
The longest retained correction/reference pair cost approximately 2.54 seconds
combined. This is not a sustained-60-FPS validation. The Samsung side was
user-observed; its device report was not collected in this run.

Automated checks for the native Test 37 engine: 95 Release unit tests,
95 Debug unit tests, and 446 PSP tests passed. A new Windows live test was not
performed for this release. Engine revision:
`9c49ffad3d9a5cff6e93e0e1f311c42cab813e65`.

## Obtain and build the source

```sh
git clone --recursive https://github.com/Airoo121/PPSSPP-Tekken-6-Rollback.git
cd PPSSPP-Tekken-6-Rollback
```

The release source snapshot includes the modified relay client directly under
`ext/aemu_postoffice`. Its contents match upstream dependency commit
`59683c0d90b17c1bf2fba0d7bc46842020cdf696` from the local research checkout.
Other dependencies retain their pinned public submodules.

For Windows, use Visual Studio with the C++ desktop workload and a Windows SDK.
Build `Windows/PPSSPP.sln`, `Release`, matching the host architecture. See
[the build guide](building.md). Keep the runtime `assets` directory beside the
executable when distributing or running it.

For Android, install Java 21, Android SDK platform 37, and NDK
`29.0.14206865`, then use the checked-in Gradle wrapper:

```sh
./gradlew --init-script android/rollback-test37.init.gradle assembleNormalOptimized
```

On Windows, use `gradlew.bat` for the same command. The distribution overlay
sets the separate package, Test 37 name, and version. Signing uses the project's
test signing configuration, not an App Store or production release identity.
Keep signing keys used for updates private. An independently signed APK may
not update an already installed copy signed with a different key.

The downloadable Android APK supports ARM64, ARMv7 and x86-64. The Windows
download is an x64 ZIP containing the executable and required assets. Neither
download includes games, savedata, user settings, or diagnostic logs.

Custom iOS work is paused in the separate
[iOS repository](https://github.com/Airoo121/PPSSPP-Tekken-6-Rollback-IOS).
The original upstream PPSSPP platform sources remain in this cross-platform tree.
