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

Issue #40 adds the raw-HCI foundation and guarded UI integration for faithful Apple Juice tests. The
native parent accepts only the typed Apple Juice profile, stable physical adapter
identity, deterministic seed, 1–60 second safety duration, 1–120 rotations, and a
250–30000 ms interval. Its privileged helper independently validates those
bounds and the live identity, takes a nonblocking per-controller process lease,
requires the dedicated controller to already be powered off, then binds
HCI_CHANNEL_USER before dropping to uid/gid 65534. Every rotation is ordered as
advertising disable, random address, non-connectable parameters, allowlisted
payload, and advertising enable, followed by the configured dwell—including the
final rotation. The UI's fixed contract is 30 rotations with a full 1000 ms dwell
and a conservative 60-second rotation safety cap; the helper reserves the bounded
HCI-command budget before starting another rotation, and parent cleanup time is
additional and shown as such. The helper retains the pre-session MGMT settings, closes the user
channel after advertising-disable/reset, re-resolves the same stable physical identity and
current MGMT index through BlueZ/kernel reattach settlement, and uses only MGMT Set Powered
when the initial powered state must be restored. It then requires the complete initial settings
to remain unchanged through a bounded stability window before it reports restored. A query,
identity, close, HCI
cleanup, or comparison failure reports restoration failed instead; failures before
the user channel is acquired report restored because no controller mutation was
attempted. Stdin EOF, SIGHUP, SIGINT, SIGQUIT, SIGTERM, identity change, bounds, or
helper errors converge on that cleanup path. SIGKILL, process crashes, kernel loss,
and power loss are uncatchable, so the parent reports restoration not verified
rather than claiming cleanup. The parent separately enforces a Ready deadline,
an absolute duration-plus-cleanup deadline, and EOF → TERM → KILL → reap shutdown.
No payload bytes, HCI opcode, or generic profile are accepted from the caller.
The Apple Juice menu entry opens an inert review page for the exact saved adapter;
it never discovers, selects, powers, or substitutes a controller. The selected
dedicated controller must already be off. One literal Enter arms the workflow and
a second starts a fixed 30-second, 30-rotation session with a one-second dwell.
Enter or Esc requests cleanup. Progress, helper failures, controller restoration,
and unverified-restoration failures remain visible in the UI. Navigation, shutdown,
selected identity change, and parent destruction also request bounded cleanup. A
process-wide parent lease keyed by the stable adapter identity is shared by raw HCI,
BlueZ advertising, and targeted GATT sessions, preventing those backends from
starting concurrently on one controller.

The BlueZ transmitting integration exposes Swift Pair independently of raw HCI. It uses an unprivileged BlueZ D-Bus helper with one non-connectable broadcast instance, no MAC rotation, no automatic repeat, no arbitrary payload input, and no controller power changes. Registration is asynchronous so BlueZ can query the exported advertisement without deadlocking. The helper re-derives and verifies the selected stable physical adapter identity immediately before and after registration, rejects active discovery or unavailable advertising capacity, and runs continuously until stdin closure, signal, BlueZ release, or an explicit UI stop before unregistering in cleanup. The UI never auto-starts: Enter arms, a second literal Enter starts, and Enter/Esc/navigation/shutdown stop and clean up. Other payload families remain unavailable until they have equivalent lifecycle evidence.

## Find My Sound

Find My Sound is a separate, targeted GATT client operation. It appears under Bluetooth attacks and as **Play sound** in the operations list for records classified as Find My. Opening the operation is review-only; a second Enter confirms the physical sound request. The app freezes one observed address and address type, stops discovery, re-verifies the selected physical adapter identity, and invokes only one allowlisted service/characteristic/command tuple:

- AirTag `7dfc9000…` / `7dfc9001…`: `af`
- FMNA `fd44` / `4f860003…`: `01 00 03`
- DULT `15190001…` / `8e0c0001…`: `00 03`

The helper never pairs, bonds, trusts, or accepts arbitrary UUIDs or command bytes. A record is routed to the direct AirTag transport only when its selected advertisement has Apple manufacturer ID `004C` and a payload beginning with `12`. That transport reads `org.bluez.Adapter1` for the exact selected adapter and rejects an unpowered or still-discovering controller before it spawns `/usr/bin/gatttool` directly (without a shell) with the exact adapter, address, and address type; connects once; dynamically discovers one exact `7dfc9001…` characteristic with the write-with-response property; and submits exactly one fixed `AF` request. It never retries after submission, and EOF, cancellation, or timeout after submission is reported as uncertain rather than successful. The terminal process is bounded, terminated, and reaped on every outcome. FMNA and DULT remain on the BlueZ D-Bus path, which connects only to the exact cached device object, requires a writable matching characteristic, uses write-with-response, preserves notification cleanup, and disconnects connections it created. Both routes cancel on Esc, navigation, shutdown, stdin closure, adapter identity change, timeout, or helper failure. Every attempted target is invalidated after completion, cancellation, or navigation; the result/cancellation flow always starts a fresh scan before another request because Find My addresses can rotate and a tracker may temporarily stop accepting links. A failed target lookup never silently selects another address.

The direct parser is pinned to the BlueZ 5.82 `attrib/interactive.c` output contract ([upstream source](https://github.com/bluez/bluez/blob/5.82/attrib/interactive.c)): primary rows are `attr handle: 0x…, end grp handle: 0x… uuid: …`; characteristic rows are `handle: 0x…, char properties: 0x…, char value handle: 0x…, uuid: …`; a no-argument `sec-level` command synchronously prints `sec-level: low|medium|high`; and a successful request prints `Characteristic value was written successfully`. BlueZ 5.82 renders the connected readline prompt with ANSI color escapes, and it can redraw that prompt before an asynchronous discovery callback runs. Connection success therefore gates directly on `Connection successful`; neither connection nor discovery waits for or parses a prompt. Buffered ANSI prompts are skipped while matching result rows. After the first discovery row, the helper queues `sec-level`; BlueZ prints all rows in one callback, so the later `sec-level:` response is the deterministic event-loop completion barrier. The helper then requires exactly one `7dfc9000…` service range, limits characteristic discovery to that range, and requires exactly one in-range `7dfc9001…` value handle with property bit `0x08`. Missing rows, duplicate matches, out-of-range handles, parser errors, EOF, and timeout all fail closed before submission. Direct-terminal cleanup verifies termination and reaping; cleanup failures are errors and cannot become `Accepted`. The native session drains the helper's final status while cancelling. If cancellation, Back/Esc, navigation, or the UI timeout occurs after the write was submitted, the `submission uncertain` status is preserved instead of being replaced with a retry-encouraging cancelled/timeout message. AirTag manufacturer evidence is also sticky within each coalesced address record, so a later partial scan-response packet cannot downgrade the selected route; rescan or record replacement resets it.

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
