# Bluetooth Attack Port

## Source baseline

The first tranche is ported from ESP32Marauder:

- master: d693a13f6ebb4b1e9b9c1b90303364154fa55885
- develop: 22385e785f9e4d9db08c2b22bcfd5bcfde494062

Those refs share the same source tree for Bluetooth attacks. Active upstream functions are Sour Apple, AppleJuice, Microsoft Swift Pair spam, Samsung advertisement spam, Google Fast Pair spam, Flipper advertisement spam, combined spam, selected AirTag advertisement replay, and selected FindMy Sound. iBeacon is passive-only upstream and is not an attack to port.

## Cardputer Zero capability

The current device exposes two BlueZ controllers. Both report LE advertising support and five advertising instances. The built-in Cypress UART controller supports Bluetooth 5.2; the Realtek USB controller supports Bluetooth 4.2. The app must continue using its saved stable Bluetooth adapter identity and resolve the live hci index immediately before starting a session.

BlueZ `LEAdvertisingManager1` can represent the fields needed by these advertisement families without taking raw ownership of the controller, but it reconstructs the over-the-air advertisement from structured properties. It does not guarantee ESP32Marauder byte ordering, cannot apply the generated per-rotation random address, and reads properties at registration time; rotating payloads would require unregister/register cycles. This is field-level feasibility, not address or exact over-the-air parity. Targeted FindMy Sound is a separate GATT client operation and must not share the advertisement-session lifecycle.

## First tranche

src/platform/ble_attack_payload.* contains deterministic, allocation-bounded advertisement generation for:

- Swift Pair
- Sour Apple
- AppleJuice
- Samsung
- Google Fast Pair
- Flipper

The generator preserves the upstream payload fields and name formats while rejecting malformed advertisement structures. The upstream Flipper sample declares a five-byte manufacturer field but appends nine bytes; the port corrects that AD length so strict parsers can consume it.

The payload foundation itself performs no RF transmission. Its generic rotating-session model is capped independently at 30 seconds and 120 payload rotations, with a minimum 250 ms rotation interval; the separate Swift Pair integration below intentionally uses one stable advertisement until explicit stop.

The first transmitting integration exposes only Swift Pair. It uses an unprivileged BlueZ D-Bus helper with one non-connectable broadcast instance, no MAC rotation, no automatic repeat, no arbitrary payload input, and no controller power changes. Registration is asynchronous so BlueZ can query the exported advertisement without deadlocking. The helper re-derives and verifies the selected stable physical adapter identity immediately before and after registration, rejects active discovery or unavailable advertising capacity, and runs continuously until stdin closure, signal, BlueZ release, or an explicit UI stop before unregistering in cleanup. The UI never auto-starts: Enter arms, a second literal Enter starts, and Enter/Esc/navigation/shutdown stop and clean up. Other payload families remain unavailable until they have equivalent lifecycle evidence.

## Find My Sound

Find My Sound is a separate, targeted BlueZ GATT client operation. It appears under Bluetooth attacks and as **Play sound** in the operations list for records classified as Find My. Opening the operation is review-only; a second Enter confirms the physical sound request. The app freezes one observed address and address type, stops discovery, re-verifies the selected physical adapter identity, and invokes only one allowlisted service/characteristic/command tuple:

- AirTag `7dfc9000…` / `7dfc9001…`: `af`
- FMNA `fd44` / `4f860003…`: `01 00 03`
- DULT `15190001…` / `8e0c0001…`: `00 03`

The helper never pairs, bonds, trusts, or accepts arbitrary UUIDs or command bytes. It connects only to the exact cached BlueZ device object, requires a writable matching characteristic, uses a write-with-response request, disconnects connections it created, and cancels on Esc, navigation, shutdown, stdin closure, adapter identity change, timeout, or helper failure. An AirTag normally closes the BLE connection after accepting `af`; a matching BlueZ `Failed` or `NotConnected` result is reported as submitted-but-unacknowledged only when the write was submitted, the selected adapter identity is unchanged, and the exact device is confirmed disconnected. `NoReply` remains an error because it can indicate a local BlueZ timeout rather than tracker completion. The result screen always starts a fresh scan before another request because Find My addresses can rotate and a tracker may temporarily stop accepting links. A failed target lookup never silently selects another address.

## Required activation gates

Before exposing an attack as available:

1. Literal Enter is the sole start gate from a review screen.
2. Esc, navigation, shutdown, adapter changes, and helper errors must stop and clean up. Bounded rotating sessions must also stop on time or rotation exhaustion; Swift Pair runs until an explicit stop condition.
3. The UI must state that the operation transmits BLE advertisements and is for an authorized isolated test environment.
4. The helper must use the saved physical controller identity, not trust only hciN.
5. Unit and mocked-D-Bus lifecycle tests must pass before any physical test. The installed runtime must provide Python D-Bus and GLib bindings, as already required by the passive Bluetooth session helper.
6. Physical RF validation requires an explicitly authorized isolated test environment and, where feasible, a separate receiver proving start, payload family, configured lifecycle behavior, and cleanup.

## Deferred functions

- Combined spam depends on the six individual advertisement families and should be enabled only after each has independent lifecycle evidence.
- AirTag replay requires captured payload validation, target freezing, address-type preservation, stale-target rejection, and exact stop behavior.
- Further Find My commands must receive their own allowlisted UUID/command validation and must not broaden the Sound helper into an arbitrary GATT writer.
