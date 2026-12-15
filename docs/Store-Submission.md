# CardputerZero AppStore submission

This is the maintainer path for the [CardputerZero AppStore](https://github.com/CardputerZero/AppBuilder). It does not publish anything by itself. The current listing metadata, icon, and six 320×170 screenshots are in `app-builder.json` and `screenshot/`.

## Build and check the exact package

1. Merge the intended source and documentation, then build a package from that commit with the `cp0-cross-package` CMake workflow or the `arm64-package` CI job. Keep the `.deb` and its `.sha256` together.
2. Confirm that `app-builder.json` and `CMakeLists.txt` have the same version. Run `cmake -DPACKAGE_FILE=dist/Marauder_<version>_rev1_arm64.deb -P .agents/skills/cardputerzero-package-release/scripts/validate_app_builder.cmake` from the repository root.
3. Check the package with `dpkg-deb -f <package>.deb` and `dpkg-deb -c <package>.deb`. The control fields must name package `marauder`, architecture `arm64`, the owner maintainer, and its runtime dependencies. The file list must include `/usr/bin/marauder_cardputerzero`, the APPLaunch desktop entry and icon, assets, helpers, the socket-activated radio service, and notices. Confirm the radio service starts only on a local app request and stops when idle.
4. Install this exact file on a Cardputer Zero. Check APPLaunch startup, radio setup and permissions, Wi-Fi and Bluetooth collection with compatible hardware, GPS status, capture storage, clean exit, and a package update. Capture a short real-device video for the first Store review. Do not expose credentials, coordinates, or device identifiers in the video; enable **Censor display** first.

Manual installs of 0.6.116 or earlier must be removed before installing the Store package. Their own removal script clears the old radio permission rule, while a direct upgrade would leave it behind. The new package blocks that direct upgrade with an explanation. Home-directory settings and captures are retained. Test the Store package as a fresh install and as an upgrade from 0.6.117 or later.

The repository CI runs the desktop tests, package-content checks, and manifest validator. A passing CI build is not a substitute for the real-device check.

## Submit

The [official AppBuilder guide](https://github.com/CardputerZero/AppBuilder#the-czdev-cli) describes the current `czdev` flow. From the repository root, the package owner signs in with `czdev login`, then runs `czdev publish --deb <path-to-the-checked-deb>`. The [developer portal](https://dev.cardputer.cc/) is another official upload path. The first uploader owns the package name for future updates, so submit `marauder` from the intended owner account. The first submission opens a review PR; the official guide asks for a short video of the app running on the device in that PR. Store acceptance happens only after their review.

Marauder's **Device → App Updates** screen checks the approved AppStore catalog. It can also show release notes from a matching GitHub release, or say that a newer GitHub release is awaiting AppStore approval. The screen does not download or install packages. Publish the reviewed version to the Store before telling users it is ready to update there.

The Store listing declares **Network**, **Additional hardware**, and **Background service** permissions because the app uses network services, optional USB radios/GPS, and an on-demand local radio service. The other four permission flags are false. Review these declarations if shipped behavior changes.
