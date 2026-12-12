# CardputerZero AppStore submission

This is the maintainer path for the [CardputerZero AppStore](https://github.com/CardputerZero/AppBuilder). It does not publish anything by itself. The current listing metadata, icon, and six 320×170 screenshots are in `app-builder.json` and `screenshot/`.

## Build and check the exact package

1. Merge the intended source and documentation, then build a package from that commit with the `cp0-cross-package` CMake workflow or the `arm64-package` CI job. Keep the `.deb` and its `.sha256` together.
2. Confirm that `app-builder.json` and `CMakeLists.txt` have the same version. Run `cmake -DPACKAGE_FILE=dist/Marauder_<version>_rev1_arm64.deb -P .agents/skills/cardputerzero-package-release/scripts/validate_app_builder.cmake` from the repository root.
3. Check the package with `dpkg-deb -f <package>.deb` and `dpkg-deb -c <package>.deb`. The control fields must name package `marauder`, architecture `arm64`, the owner maintainer, and its runtime dependencies. The file list must include `/usr/bin/marauder_cardputerzero`, the APPLaunch desktop entry and icon, assets, helpers, and notices. The package must not install a root-running systemd service.
4. Install this exact file on a Cardputer Zero. Check APPLaunch startup, radio setup and permissions, Wi-Fi and Bluetooth collection with compatible hardware, GPS status, capture storage, clean exit, and a package update. Capture a short real-device video for the first Store review. Do not expose credentials, coordinates, or device identifiers in the video; enable **Censor display** first.

The repository CI runs the desktop tests, package-content checks, and manifest validator. A passing CI build is not a substitute for the real-device check.

## Submit

The [official AppBuilder guide](https://github.com/CardputerZero/AppBuilder#the-czdev-cli) describes the current `czdev` flow. From the repository root, the package owner signs in with `czdev login`, then runs `czdev publish --deb <path-to-the-checked-deb>`. The [developer portal](https://dev.cardputer.cc/) is another official upload path. The first uploader owns the package name for future updates, so submit `marauder` from the intended owner account. The first submission opens a review PR; the official guide asks for a short video of the app running on the device in that PR. Store acceptance happens only after their review.

The Store package and Marauder's GitHub Release updater are independent. Tagging the same final version as `v<version>` on this repository triggers its release workflow and makes the ARM64 package visible to the in-app updater. Publishing to the Store alone does not create that GitHub release. Use the same reviewed version and source commit for both delivery paths.

The Store listing declares **Network** and **Additional hardware** permissions because the app uses network services and optional USB radios/GPS. The other five permission flags are false; no background service is installed. Review these declarations if shipped behavior changes.
