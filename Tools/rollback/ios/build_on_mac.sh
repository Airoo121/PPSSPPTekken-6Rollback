#!/bin/bash
set -euo pipefail

if [[ "$(uname -s)" != Darwin ]]; then
  echo "An Apple macOS host with Xcode and an iPhoneOS SDK is required." >&2
  exit 2
fi
if [[ $# -ne 3 ]]; then
  echo "Usage: bash build_on_mac.sh SOURCE NEW_BUILD_DIR NEW_OUTPUT_DIR" >&2
  exit 2
fi
kit="$(cd "$(dirname "$0")" && pwd)"
source_dir="$(cd "$1" && pwd)"
build_dir="$2"
output_dir="$3"
[[ ! -e "$build_dir" && ! -e "$output_dir" ]] || {
  echo "Build/output paths must be new; existing files will not be removed." >&2
  exit 2
}
python3 "$kit/ios_build.py" verify-source --kit "$kit" --source "$source_dir"
xcodebuild -version
xcrun --sdk iphoneos --show-sdk-version
[[ -f "$source_dir/rollback-ios-source.json" ]]
[[ -f "$source_dir/ios/MoltenVK/MoltenVK.xcframework/ios-arm64/libMoltenVK.a" ]]
cmake -S "$source_dir" -B "$build_dir" -G Xcode \
  -DCMAKE_TOOLCHAIN_FILE="$source_dir/cmake/Toolchains/ios.cmake" \
  -DIOS_PLATFORM=OS -DIOS_APP_STORE=ON -DUSE_IAP=OFF -DGOLD=OFF \
  -DDEVELOPMENT_TEAM_ID=UNSIGNED \
  -DUNITTEST=OFF -DHEADLESS=OFF -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED=NO
cp "$source_dir/git-version.cpp" "$build_dir/git-version.cpp"
xcodebuild -project "$build_dir/PPSSPP.xcodeproj" -scheme PPSSPP \
  -configuration Release -sdk iphoneos -destination 'generic/platform=iOS' \
  -jobs 3 ARCHS=arm64 ONLY_ACTIVE_ARCH=NO \
  CODE_SIGNING_REQUIRED=NO CODE_SIGNING_ALLOWED=NO CODE_SIGN_IDENTITY='' build
app="$build_dir/Release-iphoneos/PPSSPP.app"
xcrun lipo -verify_arch arm64 "$app/PPSSPP"
python3 "$kit/ios_build.py" package --kit "$kit" --app "$app" --out "$output_dir"
if [[ -d "$build_dir/Release-iphoneos/PPSSPP.app.dSYM" ]]; then
  ditto -c -k --keepParent "$build_dir/Release-iphoneos/PPSSPP.app.dSYM" \
    "$output_dir/T6RollbackPSP-iOS-Test-1-symbols.zip"
fi
echo "Build complete. IPA is unsigned; installation and Android cross-play are unverified."
