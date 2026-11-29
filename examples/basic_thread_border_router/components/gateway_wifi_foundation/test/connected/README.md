# M4W.3C-2 physical BLE qualification candidate

DEV ONLY, not release or production 0x42 registration. Explicit CMake option
`-DUN_GATEWAY_WIFI_BLE_QUALIFY=ON` AND sdkconfig
`CONFIG_UN_GATEWAY_DEV_WIFI_BLE_QUALIFICATION=y`. Fresh isolated build directory
and sdkconfig; no product traffic, TLS smoke, standalone synthetic selftest,
Secure Boot or flash encryption. Both qualification macros must be identical
across all translation units. Requires pre-existing NORMAL P2 installation.
No real credential ingress; send only the exact TEST / syntheti fixture
(4-byte SSID, 8-byte passphrase, WPA2, arbitrary nonzero transaction ID).
Other Apply payloads are rejected before canonical Apply admission.
Use actual existing Local/Admin SCRAM, never a bypass or artificial grant.

The actual GATT write callback branches to a registered DEV-only callback for
0x42. The generic BLE adapter and final dispatcher deny guards stay unchanged.
Ingress checks real host task, encryption/bond, subscription and MTU. The
existing explicit qualification entry still verifies exact target, grammar,
Local binding and canonical Admin grant. Gateway owner task runs the actual
accepted handoff and five-operation composition at a nominal 10 ms cadence.
Fixed synthetic association/IP/stability/rollback and eight-entry scan events
use the accepted token/owner APIs; RAM-only storage uses the accepted
coordinator. No new business authority or FSM. The old private selftest does
not run in this profile. Actual radio/scan abort and radio-event scheduling
under sustained ingress remain open. RAM worker runs synchronously only here.

One two-entry copied reply queue from owner to host. The host reserves one
completion credit before invoking qualification ingress; saturation rejects
the GATT write at the transport boundary before ticket capture or Admin
consumption (not a canonical business BUSY). Admitted owner BUSY still
consumes a valid exact Admin proof as before. Immediate replies and ingress
rejections return credit on the host. Each queued request produces exactly
one APPLY/LOCAL owner completion (even if the reply ticket is zero), which
transfers by value to the queue and returns credit only after host disposition.
Because queued, in-flight and host-disposing requests share the same two
credits, the owner cannot encounter a full queue when publishing a credited
completion. The owner publication path does not clear tickets or wait on
the BLE mutex. An impossible send failure/credit underflow fails stop in
this DEV image rather than losing or overwriting an admitted reply.
Credits are host-only, and neither credits nor queue are reset across GAP
disconnect, host reset or reconnect. A stalled host can exhaust credits but
cannot prevent owner stepping due to completion queue capacity. After host
sync, old completions drain normally; stale exact ticket delivery is rejected
by the existing fence without affecting newer tickets. Immediate replies and
deferred replies execute the canonical response pipeline on the NimBLE host
task. A 20 ms host callout drains at most one deferred completion.
Physical exact notify claims each fragment's ticket and validates the actual
connection, subscription and MTU on that host. No raw handle-only lookup and
no locks across notify. GAP and host reset hooks revoke exact binding; delayed
reply cannot inherit reconnect. Notify success means accepted by NimBLE,
not peer receipt. Boot-lifetime DEV profile only, not a dynamic start/stop API.
Host reset/exit suppresses delivery and revokes a live binding; queue remains
bounded until sync or reboot. No destruction/reinit while task is live.

Build and physical scheduling, actual host/GAP callback ordering, mbuf
ownership against the pinned IDF NimBLE version, queue backpressure, complete
image and runtime stack/heap measurements require independent qualification.
No flash, actual radio association, NVS backend or production registration
authorized by this candidate. No tests run by editor.

## Independent build/progress correction candidate

The first full qualification build exposed a missing auth_command_handler.h
include: IDF early graph expansion did not see sdkconfig-dependent REQUIRES.
Declare the same complete component dependencies in every source-selection
branch and the main-to-fixture dependency unconditionally; source selection,
startup, build-wide opt-ins and both production guards remain unchanged.
Verify the generated graph and compile commands in a fresh default and
qualification configuration; do not add diagnostic include paths.

The initial queue-full cleanup was a blocking BLE-mutex path from the owner.
The host completion-credit protocol above replaces that path. Independently
exercise actual runtime ingress/publish/poll functions with a real two-slot
queue (or faithful bounded queue fixture), both Local and Apply results,
full/empty, immediate/rejected/deferred/zero-ticket results, owner publication
before ingress returns, stalled host, old completion after reconnect/reset,
notification failure, concurrent host drain and owner publication, and
continued owner progress with no new requests. Check each credit returns
exactly once; no owner call to reply discard or ticket-clear on saturation.
Existing carrier observation/authorization locks elsewhere are unchanged;
this is not a general wait-free owner claim. No new physical hardware evidence.


## M4W.3C-2 physical BLE build and correction acceptance — 2026-11-29

**PASS for opt-in ESP32-S3 full build/link and focused independent host scope; physical runtime acceptance OPEN.** Firmware source `371c9f2fb3808e680ae4f81b0020ce9b1941ce54`; Gateway source `48cf657c20d3ef2066e0ee10d3a2c61e6b4d4ff0`. Initial candidate Gateway 9a4fb1dc52125b1ef748aad5f2d8ceea80280413 failed qualification dependency expansion and had blocking BLE mutex cleanup on queue-full publication. Four-file correction declares the early dependency graph and uses two host-owned completion credits reserved before canonical ingress. Independent validator confirms graph/header resolution without diagnostic include paths, consistent build-wide ABI, fresh default and qualification full links, original standalone self-test build/link, absence of development runtime/ingress symbols in default ELF. Four IDF forced-link anchor names remain in nm -u; not an empty undefined-symbol table. Both opt-ins required, existing generic 0x42 guards unchanged, synthetic credentials only, production registration OFF.

Completion credit invariant passed tested schedules and reviewed single-host/one-owner contract, not exhaustive proof. Two retained credits reject third ingress before exact ticket capture/Admin consumption. Actual APPLY/LOCAL deferred, immediate failure and outright rejection returned credits; immediate success and zero-ticket bookkeeping used explicit injection. Publication before ingress returns and concurrent drain/publication passed. Reset body exercised after disconnect on no-live-connection branch; outstanding credit retained, not physical NimBLE reset proof. Old completion after reconnect did not clear newer ticket. Zero-wait owner publication succeeded while fixture held BLE mutex without calling ticket clear/discard; stalled host/two completions did not prevent tested carrier-loss rollback/storage recovery. Other carrier observation locks unchanged. Owner BUSY and scan exclusion consume valid Admin proof; transport-credit rejection precedes authorization. Actual runtime functions and accepted real-Auth fixture passed normal/ASan (leak disabled)/UBSan/Clang18 TSan. Initial request-ID four-thread full-cycle/nonzero wrap, C6 LR/SC and S3 native compilation, focused Control Frame/mesh/BLE regressions accepted; allocator source unchanged by correction. Prior NimBLE source review established mbuf ownership and host event scheduling, not physical callback ordering. Initial artifacts /tmp/m4w3c2-review; correction /tmp/m4w3c2-correction-review. User-supplied independent report, no tests rerun by document editor. No defect established in focused correction scope.

Build measurements: default 1357136 bytes, qualification 1376688, standalone 1366688; free in 2097152-byte app slot 740016/720464/730464 respectively. Qualification delta +19552 bytes image, DIRAM BSS 150768 -> 152936, DATA 17408 unchanged. Runtime object reported 1816 bytes; queue payloads 2 x 324 = 648 excluding metadata. Owner and NimBLE stack allocations 6144 bytes each from prior report. No actual runtime high-water or heap measurements, build profile equivalence to FC61 known-good configuration or hardware deployment established.

**Next: manual physical BLE qualification with existing HIL serial observation.** User explicitly wants manual checkout/backup/flashing/BLE operations to save Codex quota; HIL has no Bluetooth access. No HIL Bluetooth extension required. Codex stops at independent review/build artifacts. Before deployment verify exact candidate artifact provenance and resolved SDK configuration against FC61 known-good PSRAM profile, live partition layout/active OTA metadata and verified restorable backups. Previous FC61 hardware reference used PSRAM, external NimBLE allocation, external BSS/message pool and SDK Wi-Fi NVS disabled; the new profile excludes TLS smoke, and the previous DEV_PSRAM marker depends on TLS smoke, so do not blindly reuse that flag or equate a fresh default build with a hardware-ready memory profile. Verify actual effective settings. No bootloader, partition table, OTA metadata or NVS write authorized by this record. Manual phone client must use actual existing Local/Admin SCRAM, fixed synthetic TEST/syntheti Apply only; inspect actual Companion capabilities before choosing manual test interface. Physical notification/GAP/reset order, peer receipt, all five physical commands, actual scheduling/stack/heap, radio/timer retention during validation, real scan/radio/backend abort, production storage, coexistence and Companion integration remain open. No hardware flashed, no frozen ADR modification or production registration. M4W.3C-2 BUILD gate accepted; physical/runtime gate remains OPEN.
