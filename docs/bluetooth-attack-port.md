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

No RF transmission is enabled by this tranche. The session contract is capped independently at 30 seconds and 120 payload rotations, with a minimum 250 ms rotation interval. A later helper must stop at the first exhausted limit, stop on stdin closure or parent death, unregister the advertisement on every exit, and reject stale or changed adapter identity. The initial UI/backend integration will expose only a single bounded Swift Pair advertisement for 10 seconds, without MAC rotation or automatic repeat; the other payload families remain unavailable until lifecycle evidence exists.

## Required activation gates

Before exposing an attack as available:

1. Literal Enter is the sole start gate from a review screen.
2. Esc, navigation, shutdown, adapter changes, helper errors, time exhaustion, and rotation exhaustion must stop and clean up.
3. The UI must state that the operation transmits BLE advertisements and is for an authorized isolated test environment.
4. The helper must use the saved physical controller identity, not trust only hciN.
5. Unit and mocked-D-Bus lifecycle tests must pass before any physical test.
6. Physical RF validation requires an explicitly authorized isolated test environment and a separate receiver proving start, payload family, hard limits, and cleanup.

## Deferred functions

- Combined spam depends on the six individual advertisement families and should be enabled only after each has independent lifecycle evidence.
- AirTag replay requires captured payload validation, target freezing, address-type preservation, stale-target rejection, and exact stop behavior.
- FindMy Sound performs targeted GATT writes and needs a separate confirmation flow, target snapshot, command-specific compatibility checks, and strict one-target limits.
