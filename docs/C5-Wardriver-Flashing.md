# C5 Wardriver flashing from Marauder

Open **Device → C5 Wardriver Flash**. Connect the ESP32-C5 board to a Cardputer Zero USB host port or the enabled expansion USB pins. The C5 board must appear as a serial port such as `/dev/ttyUSB0` or `/dev/ttyACM0`. The app bundles esptool 4.11; its Debian package supplies the pyserial and intelhex dependencies.

Press **T** to select **JCMK C5 Wardriver** or **LilyGo T-Dongle C5**. These boards share an ESP32-C5 chip, so Marauder cannot identify which board is attached from the chip alone. The board selection must match the hardware.

Press **C** to check the latest stable release online. Press **D** to download its manifest and all four images for the selected board. Marauder checks each file's length and SHA-256 against the release manifest before making it available for offline use. Saved firmware lives in `~/.local/share/marauder/c5-wardriver/<version>/<target>/`. Once saved, the release and its flash plan can be used without internet access. Press **V** to cycle saved versions, and **S** to choose a USB serial port.
Press **R** to refresh the saved-release and USB-port lists after connecting a board.

Press **M** to choose an install mode:

- **App / keep settings:** for a C5 Wardriver with the matching partition table. Marauder checks the partition table on the connected ESP32-C5 before writing, then writes the application image and OTA selector for `app0`. It does not erase the rest of the flash. If the layout differs, use Full install.
- **Full / erases all:** for a new C5 or an unknown flash layout. Marauder erases the entire C5 flash, then writes the bootloader, partition table, OTA data, and application from the same verified release. Settings and logs on the C5 are lost.

Press **Enter** to review the selected board, version, port, and mode, then **Y** to confirm the flash. Keep the C5 connected until Marauder reports that readback verification passed. Power-cycle the C5 board after flashing. **Esc** cancels the confirmation before any flash write. An in-progress flash is not interruptible from the UI; online checks and downloads also run to completion before the screen accepts keys again.

Marauder accepts only stable releases with the [C5 Wardriver installer manifest](https://github.com/justcallmekoko/ESP32DualBandWardriver/tree/main/installer). Older releases without the manifest cannot be flashed through this feature. The bundled [esptool 4.11.0](https://github.com/espressif/esptool/releases/tag/v4.11.0) is licensed GPL-2.0-or-later; its license is included under `src/platform/vendor/esptool_4_11/LICENSE`.
