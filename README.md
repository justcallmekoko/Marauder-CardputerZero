# Marauder for Cardputer Zero

Marauder is a keyboard-driven Wi-Fi, Bluetooth, LAN, GPS, and wardriving app for the ARM64 Linux-based Cardputer Zero. It is developed by JustCallMeKoko LLC with a C++17/LVGL interface for the 320×170 display.

The [wiki](https://github.com/justcallmekoko/Marauder-CardputerZero/wiki) provides screen-by-screen instructions, screenshots, hardware notes, and troubleshooting.

## Features

### Wi-Fi

- Select an internal or USB adapter and inspect its driver, connection state, supported channels, and monitor-mode capability. Raw 802.11 collection requires monitor mode; the app warns before using an adapter with a live connection or hotspot.
- Discover access points, stations, probe requests, and Wi-Fi Pineapple candidates from raw frames parsed in C++. AP and station details include signal, frame counts, vendor when known, and observed relationship evidence. AP details also interpret advertised security and EAPOL/PMKID sightings. These observations do not prove identity, association, or a usable handshake.
- **Monitor → Raw Frames** shows a live frame feed with channel tuning or optional hopping, frame-type display filters, and an AP/station/probe list builder. **Traffic Graph** shows packet rate and available busy-airtime data for the selected channel; its Adapter source uses interface counters without monitor mode.
- **Monitor → Channel Analyzer** sweeps the selected adapter's supported channels and shows the most recent per-channel packet rate. **Channel Summary** shows cumulative frame, beacon, probe, and data counts. Press `M` to switch views, `Enter` to pause or resume, and `D` to start a fresh sweep. Rates are from time spent tuned to each channel, not simultaneous all-channel reception.
- **Discover → Pwnagotchi** lists matching beacons and their advertised name, version, pwnd count, uptime, and deauth policy. Device actions include an information panel and a name-matched signal view. The beacon MAC is shared, and advertised names and status fields are claims, not proof of device identity. Press `D` to rescan and Space to pause or resume.
- AP and station actions include information, observed clients where available, a channel-pinned traffic filter, passive Fox hunt, and target PCAP recording. On supported screens, `P` starts or stops all-frame Wi-Fi PCAP recording. The status bar distinguishes all-frame, AP, and station recording. Display filters do not change an all-frame PCAP.
- **Deauth** and **Channel Switch** require target selection and confirmation, then use bounded transmission. A successful local send does not establish over-air delivery or client behavior. Features marked **Soon** are unavailable.

### LAN Toolkit

- **Host Discovery** opens the collected host list immediately when Service Search or an earlier discovery sweep has found hosts on the selected interface. Press `D` to configure a new sweep. From scan setup, use `F`/`X` to move, `Enter` to check any combination of ARP neighbor, ICMP echo, and TCP service probes, then select **Start discovery**. `C` chooses a connected interface. Results appear live. The probes use the selected interface's local link, even when another connected interface has a preferred route to the same subnet. ICMP is marked unavailable if the system does not permit ping sockets. Select a host, then **Probe ports** to check 23 important TCP services, ports 1–1024, all ports 1–65535, or comma-separated ports typed on the keyboard. The open-port list and progress bar update while probing. Each host also shows the discovery methods that produced evidence, MAC/vendor when resolved, and an OS fingerprint evidence view. That view combines distinctive open ports, SSH/HTTP service banners, and ICMP reply TTL into a ranked guess with a color-coded confidence score; a single distinctive port can produce a low-confidence guess. The score is a rule-based evidence indicator, not a measured probability or a full TCP/IP stack fingerprint. ARP neighbor entries can be cached and are weaker evidence of current presence than an ICMP or TCP response. A missing host or port does not prove it is offline or closed. The discovery sweep is capped at 254 local addresses and does not scan remote networks.
- **Service Search** is the second LAN Toolkit entry. Choose **Important services** or type comma-separated TCP ports with the keyboard (`Sym`+`V` enters a comma on the Cardputer). The app probes each address in the selected interface's local IPv4 block, and hosts appear in the results list as soon as a chosen port answers. Each result shows its responding port numbers and opens the usual host actions. The display shows completed IPs, TCP probes, and a progress bar. `D` returns to setup; `Esc` stops an active search. This search does not require a separate host discovery sweep. It is limited to the local block (at most 254 addresses); missing responses do not prove that a host or port is closed.
- **Live LAN** listens on the selected connected interface for ARP, DHCP, mDNS, SSDP, LLDP, and IPv6 Neighbor Discovery announcements. Events appear as a scrolling, selectable feed with protocol, source address, and a short summary. IPv4 source addresses seen here also populate the existing Host Discovery list without starting an active sweep; announcements without a usable IPv4 address remain in the live feed. `Enter` opens an event detail, `D` pauses or starts a new session, and `C` changes the interface while stopped. The device count is based on observed source MAC addresses. The listener uses the packaged radio service's narrow `CAP_NET_RAW` access; it does not change interface mode. A normal switched LAN delivers broadcasts, multicast, and traffic addressed to this interface, so this is not a view of every unicast exchange between other devices.
- **UDP Services** checks the selected local IPv4 block for DNS (53), NTP (123), and CoAP (5683). Select any combination with the on-screen checkboxes, then choose **Start UDP Search**. A scrolling result list shows validated protocol replies as they arrive; the summary and progress bar distinguish confirmed replies (R), no replies (N), closed ports (C), unexpected replies (U), local errors (E), and completed probes. `C` changes the interface in setup, `Enter` opens a response detail, and `D` returns to setup. A no-reply result is inconclusive, not proof of an open or closed service. The sweep is limited to at most 254 local addresses.
- From either collected host list, press `S` to filter by the observed OS guess, inferred device type, or detected open TCP port. Each filter option shows its matching host count before you select it. **All hosts** clears the filter. Device types are inferred from exposed services (for example, a print service or RTSP); they do not prove the physical device category. Probe ports or run Service Search first to populate these filters.
- Host information and the open-port screen separate connected, refused, no-reply, and local-error outcomes; they also show the selected interface and the time of the port observation. A refusal is a TCP response, while no reply does not establish whether a port is filtered or the device is unavailable.
- Select an open port and press `Enter` for a bounded **Service Inspector** check. SSH shows its greeting and host-key fingerprint when available; HTTP shows the response, server header, content type, and page title; HTTPS also shows the presented TLS version, cipher, certificate subject, issuer, and expiry. SMB checks its negotiated dialect. Other ports show a safe greeting when one is sent. Printer data ports 9100–9107 are connect-only: the inspector sends no payload to them. Service and certificate fields are claims from the peer, not a security or trust verdict.
- **Names & services** in a host's actions checks reverse DNS PTR, mDNS PTR, and DNS-SD advertisements on the selected local link. The source is shown beside each name. Missing or conflicting names remain visible as such; names and advertised services are unverified device claims.
- Press `V` from a live host list to save the current results, even if the sweep is still running. **LAN Toolkit → Saved sessions** (also under **Device → Files & Storage**) reopens the hosts and their recorded evidence offline without sending new probes. Sessions retain the interface, selected discovery methods, selected port scope, timing, port results, and a **PARTIAL** marker when collection was incomplete. Press `E` on a saved file to export it to USB under `Marauder/lan`.

### Bluetooth

- Select an internal or USB controller. **Discover** includes Nearby Devices and filtered Find My, iBeacon, Flipper, Flock, Meta, and serial-module views.
- **Monitor → Raw Advertisements** shows received LE advertising reports, available field bytes, RSSI, display filters, and an optional device-list builder. Device actions include information and passive Fox hunt.
- Press `R` in Raw Advertisements to start or stop an evidence recording. The red **REC** counter shows reports written. Each `.ble.jsonl` file records timestamps, selected adapter, address/type, RSSI, and the received advertisement data bytes. **Device → Files & Storage → Bluetooth evidence** lists these files and exports them to USB under `Marauder/bluetooth`. Recording receives controller reports, not full over-air Bluetooth packets; the display filter does not limit what is saved.
- **Monitor → Activity Analyzer** graphs the selected controller's received advertisement reports per second, with a live rate, peak, and most recent device. Press `Enter` to pause or resume and `D` to restart.
- **Attacks → Advertisement tools** includes reviewed, bounded Swift Pair and Apple Juice sessions. Find My Sound is available for a freshly observed compatible device. A local send or accepted request does not guarantee that another device displayed a prompt or played sound.
- Device-type labels are candidate classifications based on received evidence. Bluetooth PCAP recording and arbitrary Bluetooth packet transmission are not available.

### Location, recordings, and files

- **Location** provides GPS status and track recording, Wi-Fi and Bluetooth Remote ID detection, and an aircraft map. Optional offline map packs can also be used in the wardrive map.
- Wi-Fi Remote ID listens on channel 6 and, when supported by the selected adapter, channel 149. Beacon transmitters on other channels are outside this focused scan; Bluetooth detection runs separately.
- Collection checks for a selected, available radio before starting. Wi-Fi capture requires monitor mode; Bluetooth collection requires a selected, enabled controller. Remote ID and wardriving can continue with one transport after an on-screen warning when the other is unavailable.
- **Wardrive** logs Wi-Fi AP and Bluetooth observations only when a valid GPS fix is held. It offers feed, map, channel-distribution, and radio-block views. Settings control channel dwell, priority channels, whether one or all idle Wi-Fi adapters participate, smart weighting of busier channels during local collection, and up to ten named circular geofences. Open **Device → Wardrive Settings → Geofences** to enter a center and radius or mark the current GPS location. Press **S** while editing latitude or longitude to change its sign. Inside an enabled fence, wardrive logging and unique counts pause; the wardrive header shows the nearest fence and distance to its center in feet or miles. A device seen without a fix or inside a fence can be recorded if it is observed again after collection resumes.
- **Cluster wardrive** can use the Cardputer as a C5 Wardriver Core. Choose **Auto + local**, **Local only**, or **Nodes only** in **Device → Wardrive Settings → Cluster mode**. Select an idle Core link radio there, or leave selection on Auto. The Core radio stays on channel 6 for node contact; other idle radios can collect in their own channel blocks. A radio already connected to a Wi-Fi network is excluded. The wardrive radio view shows the Core link, local adapters, C5 node assignments and BLE role, and external 6 GHz Pager nodes. A Core link requires a monitor adapter that can transmit full-length ESP-NOW vendor action frames on channel 6; probe-only injection support does not establish compatibility. Plaintext mode supports C5 nodes and the Pager payload. For encrypted C5 clusters, enter the shared key and enable **C5 encryption** in Wardrive Settings. That mode requires encrypted node traffic after the initial Core reply and cannot pair with the plaintext Pager payload. Encrypted C5 interoperability still needs a physical C5 node test.

  On the tested Pineapple Pager, its MT7921u USB monitor interface initially reported channel 6 but did not reliably transmit node frames there. Stopping the node, reloading `mt7921u`, and running `wifi up radio1` let OpenWrt recreate `wlan1mon`; the Pager then paired with the Cardputer Core. The Pager's onboard Nighthawk connection stayed up. Check the radio name on your Pager before applying this device-specific recovery.
- Save observed inventories as recon sessions. **Device → Files & Storage** can reopen them, import classic Wi-Fi `.pcap` files from USB into read-only AP/station/probe lists, browse and export saved captures, and browse wardrive CSV logs. The importer does not accept PCAPng or Bluetooth captures.
- **Device → Accounts & Uploads** stores WiGLE and WDGWars credentials, checks them, and controls manual wardrive-log uploads. File and batch progress, plus separate service results, appear on screen. **Device → Activity** shows background upload, export, and map-download progress.

**Device → Radio Setup** lists detected Wi-Fi, Bluetooth, and GPS hardware and controls enabled state. The list refreshes every four seconds while the page is open, and `D` refreshes it immediately. Wi-Fi and Bluetooth collection-adapter choices are saved. A remembered monitor-mode preference is reapplied to an idle adapter at launch; the app restores the adapter's original mode on exit. Display settings include brightness, battery icon/percentage choice, idle dimming, and **Censor display**. Censoring masks identifiers and coordinates on screen only: PCAPs and wardrive logs retain their original data.

**Device → Expansion USB** switches the top expansion connector's HAT_P0/P1 pins between GPIO26/GPIO23 and the USB hub. USB mode also enables the expansion 5 V output so an attached USB peripheral can be powered. The choice is saved and applied when Marauder starts; on normal exit, Marauder restores the pin routing and expansion power states it found before launch. Expansion 5 V may remain on while the app is open if GPS or another function also uses it. The on-screen value shows the live routing. Other Cardputer USB ports are unaffected.

**Device → GNSS Backup** is an optional, initially off setting for the ZeroHub's Quectel LC29H-AA on the external UART. When enabled, normal app exit verifies the module and sends its acknowledged backup command. **Location → GPS Status** also offers `B` to prepare backup and `W` to pulse ZeroHub's G22 wake line. Marauder wakes a receiver it prepared for backup when it next opens that selected GPS. Battery-only backup requires GNSS main power to be removed after the command: turn off the Cardputer expansion supply and disconnect external power at J6. Leaving either source connected does not put the receiver on backup-cell power. A sleeping receiver will not provide GPS to other apps until it is woken. USB receivers and GPSD-owned UARTs are never sent the backup command.

**Device → C5 Wardriver Flash** checks the latest stable [C5 Wardriver release](https://github.com/justcallmekoko/ESP32DualBandWardriver/releases), downloads its authoritative manifest and complete image set for the chosen board, and keeps verified releases for offline use. Choose the exact JCMK C5 Wardriver or LilyGo T-Dongle C5 hardware, a connected USB serial port, a saved version, and either an app update or full install. App update first checks the connected C5's partition table, writes the application and app0 selector, and keeps other flash contents. Full install erases the entire C5 flash, including settings and logs, then writes and verifies the release's bootloader, partition table, OTA data, and application. The screen asks for confirmation before either flash. [Flashing guide](docs/C5-Wardriver-Flashing.md).

## Keyboard basics

Use `F`/`X` for up/down and `Z`/`C` for left/right. `Enter` selects and `Esc` goes back; at the launcher, `Esc` asks for confirmation before exit. Menus wrap at their edges. The bottom strip shows screen-specific shortcuts; `I` or the printed **HELP** key opens a scrolling guide on collection screens.

A populated AP, station, probe-request, Pineapple, Bluetooth-device, or Remote ID list opens without starting a new scan. Press `D` there to clear it and start fresh collection. On supported live lists, `S` searches, `O` changes sort order, and `V` saves a recon session. `P` controls Wi-Fi PCAP recording on supported screens. See the [keyboard reference](https://github.com/justcallmekoko/Marauder-CardputerZero/wiki/Keyboard-Reference) for each screen's controls.

## Install and update

On the Cardputer Zero, run this one line to download the latest ARM64 package, verify its checksum, and install it with its dependencies:

```sh
curl -fL -o Marauder_arm64.deb https://github.com/justcallmekoko/Marauder-CardputerZero/releases/latest/download/Marauder_arm64.deb && curl -fL -o Marauder_arm64.deb.sha256 https://github.com/justcallmekoko/Marauder-CardputerZero/releases/latest/download/Marauder_arm64.deb.sha256 && sha256sum -c Marauder_arm64.deb.sha256 && sudo apt install -y ./Marauder_arm64.deb
```

Open **APPLaunch → Marauder**. The files download to the current directory and can be removed after installation. The versioned `.deb` and checksum remain available on the [release page](https://github.com/justcallmekoko/Marauder-CardputerZero/releases/latest) for manual transfers. Development builds remain available as short-lived **arm64-package** artifacts from [GitHub Actions](https://github.com/justcallmekoko/Marauder-CardputerZero/actions/workflows/ci.yml). Once Marauder is listed in the CardputerZero AppStore, that Store is another install and update option.

If you manually installed Marauder version 0.6.116 or older, run `sudo apt remove marauder` before using the one-liner or installing from the AppStore. The older package removes its own legacy radio permission rule when removed. Captures and settings in your home directory remain available. Versions 0.6.117 and newer can upgrade directly.

Open **Device → App Updates** to compare the installed version with the approved AppStore listing. When an update is available, exit Marauder, open AppStore, refresh its catalog, and update Marauder there. The screen can show release notes when they are available, or indicate that a GitHub release is still awaiting AppStore approval. Press `D` to check again. Marauder does not install packages itself. User settings, captures, GPS logs, and maps in the home directory are outside the application package. See the [installation guide](https://github.com/justcallmekoko/Marauder-CardputerZero/wiki/Install-and-Update) for details.

## Build from source

The CMake presets require **CMake 3.31 or newer** and Ninja. For the Linux desktop simulator, install a C++ compiler and the SDL2, PNG, JPEG, FreeType, fmt, and zlib development libraries, then run:

```sh
cmake --preset linux-x86-64
cmake --build --preset linux-x86-64-dbg
ctest --test-dir build/linux-x86-64 -C Debug --output-on-failure
./build/linux-x86-64/Debug/marauder_cardputerzero
```

For an ARM64 Cardputer package, install the `aarch64-linux-gnu` GCC/G++ cross-compilers and run:

```sh
cmake --workflow --preset cp0-cross-package
```

The cross preset downloads and verifies the pinned Cardputer Zero BSP sysroot when absent. The Debian package is written to `dist/`. The [CI workflow](https://github.com/justcallmekoko/Marauder-CardputerZero/blob/main/.github/workflows/ci.yml) shows a working Ubuntu dependency setup.

Maintainers preparing a Store submission can follow the [release and submission guide](docs/Store-Submission.md).

## Use and license

Use radio tools only on systems and networks you are authorized to test. The source is licensed under [AGPL-3.0](LICENSE); retained template code, the Remote ID adaptation, fonts, icons, and bundled Espressif esptool carry their own notices in the repository.
