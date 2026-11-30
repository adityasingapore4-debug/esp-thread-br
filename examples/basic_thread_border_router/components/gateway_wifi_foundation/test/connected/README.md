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


## FC61 PSRAM atomic compatibility correction candidate

The hardware-specific configuration recovered from the previous successful
FC61 run enables PSRAM and CONFIG_OPENTHREAD_PLATFORM_MSGPOOL_MANAGEMENT,
with 65 buffers and SDK Wi-Fi NVS disabled. The installed IDF v5.5.4 revision
735507283d5b2f9fb363a1901172dbd9e847945d already contains that platform
message pool implementation; historical separate patch provenance was not
established. The earlier accepted non-PSRAM build does not qualify deployment.
PSRAM selects CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND, causing GCC to report
ATOMIC_INT_LOCK_FREE=1. The SDK helpers dispatch internal addresses to native
S32C1I and external addresses to a shared critical-section fallback. The latter
is incompatible with lock-free guarded owner publication. The independent
disposable feasibility build linked with a per-source override and placement
check, but was not a deployment candidate.

Retain the existing C11 atomic operations and static lock-free assertion.
For S3, when the SDK workaround is enabled, only wifi_owner_handoff.c uses
-mno-disable-hardware-atomics. The init gate checks natural owner alignment and
the complete four-byte control word range via esp_ptr_in_dram before object
writes. All production accesses to control remain in this TU; callers must
honor init failure and preserve stable object lifetime. Use internal DRAM
static objects or explicitly internal-capability allocations. Recovery mailbox,
request-ID allocator, BLE host identity and all other TUs retain the SDK
workaround. No changed state bits, memory orders, locks, wire or authority.
Future IDF integration of this owner must preserve the per-source rule and
placement contract; the static assertion remains a fail-closed compile gate.

Cadence Xtensa ISA Summary, Conditional Store Option and S32C1I instruction
reference, specifies that the atomic pair orders preceding and following
memory accesses with acquire/release characteristics; adjacent MEMW is not
in itself a necessary condition for the CAS instruction. This is ISA evidence,
not proof of exact final compiler scheduling or S3 silicon configuration.
Reference: https://www.cadence.com/content/dam/cadence-www/global/en_US/documents/tools/silicon-solutions/compute-ip/isa-summary.pdf
Independently inspect the exact generated acquire/release load/store/CAS/RMW
sequences, compiler ordering of non-atomic payload copies and S3 internal
RAM/ATOMCTL assumptions, final placement, effective option order and absence
of helper/fallback calls in the owner. Validate placement rejection and actual
cross-core publication/retirement/cancel/loss/promotion/recovery under the
PSRAM profile. Host tests and sanitizers alone do not qualify physical ordering.
No hardware access, flash or new build/test evidence from the source editor.


## M4W.3C-2 FC61 PSRAM atomic correction and candidate acceptance — 2026-11-30

**PASS for focused independent software qualification and candidate preparation; hardware preflight ready, physical qualification OPEN.** Gateway source `f40232b95b43c13f034ee81519dde1709bf51b03`; firmware source `371c9f2fb3808e680ae4f81b0020ce9b1941ce54`; ESP-IDF v5.5.4 revision 735507283d5b2f9fb363a1901172dbd9e847945d. Earlier non-PSRAM qualification binary unsuitable for deployment. PSRAM selects SDK S32C1I workaround and previously failed owner's lock-free assertion. New per-source native-atomics override preserves SDK workaround globally (IDF's own helper also uses a native override), retains C11 memory orders/lock-free assertion, guards alignment/complete four-byte DRAM range/overflow before object modification. Owner control accesses confined to owner TU; runtime honors init failure. No transaction or authority change. Independent review and generated instruction/ISA evidence passed; owner CAS/RMW native S32C1I, no atomic helper references, payload copies precede publication. Simulated placement fixture passed aligned/misaligned/outside/range-crossing/overflow rejection; physical allocation tests, actual dual-core execution and live ATOMCTL not measured. Recovery mailbox, request-ID allocator and BLE host identity retain SDK workaround. Final ELF internal DRAM: runtime 0x3fca2be0, control 0x3fca2ff8, recovery mailbox 0x3fca2db4, request ID 0x3fc9af60, host identity 0x3fca32fc. Default/qualification owner suites, simulated placement and independent completion-credit fixture passed normal/ASan (leak off)/UBSan/Clang18 TSan. C6 owner source compiled on IDF 5.5.2, not full C6 build. Default, PSRAM-disabled qualification and PSRAM-enabled qualification full S3 builds/links passed. Four local Gateway dependency components at candidate revision clean at inspection, nine copied managed components matched recorded file checksums. Dependency lock and paths retained. No defect established in focused independent validation; editor did not rerun tests.

FC61 effective configuration: PSRAM Quad/auto/40 MHz, boot and malloc integration, external NimBLE allocation and external BSS, CONFIG_OPENTHREAD_PLATFORM_MSGPOOL_MANAGEMENT enabled with 65 buffers, threshold 1024/reserve 32768, SDK Wi-Fi NVS and external task stacks disabled. Both development BLE qualification opt-ins enabled; TLS smoke, product traffic and standalone self-test disabled. The installed IDF already contains the message-pool implementation; historical separate patch provenance was not established. DIRAM 243747 bytes (148744 BSS, 18308 data, 76695 text); external BSS 3028 bytes, not runtime heap availability.

Local candidate artifacts: ~/esp/builds/fc61-m4w3c2-psram/validated-f40232/{esp_ot_br.bin,sdkconfig.resolved,manifest.json,FC61_MANUAL.md}, plus ELF/map. Application 1384880 bytes; SHA-256 11f9e8c2e0150ab9e9175b4720147a292b5722cf93eb159611e8946f5f340674; 712272 bytes free in compiled 2097152-byte slot, live layout unverified. Retained snapshot not a relocatable build tree. Candidate manifest/manual guide are user-local, reported by independent validator, not inspected by document editor. Follow guide's separate read-only preflight: confirm FC61 identity/security, actual booted slot (not OTA selection alone), live partition layout, verified complete application/metadata backups and candidate digest/size before conditional app-only write. Do not assume prior ota_1 offset. Manual write and restoration by user only; no bootloader/table/OTA/NVS writes authorized by this record. Existing state-dependent startup persistence remains distinct from direct app flash writes.

Physical gates remain OPEN: PSRAM startup, owner startup, actual BLE authenticated synthetic operations, cancellation/loss/promotion/reconnect, peer receipt, actual cross-core ordering, saturation and heap/stack measurement. Current runtime cannot deterministically control races/queue stalls and disables the previous heap diagnostic marker; suitable instrumentation or measurement mechanism may be required, not silently waived. HIL has no Bluetooth access; manual phone tests and existing serial observation. No actual radio/scan/NVS backend qualification, no hardware access/flash, no production registration or frozen ADR change. Next: manual read-only deployment preflight; physical runtime acceptance remains separate.
