# ADR-091 inert Apply command / canonical response composition

Explicit build-wide `UN_ADR091_COMMAND_QUALIFICATION` only. Neither GATT nor
the generic dispatcher invokes this composition. Both production 0x42 guards
stay unchanged. No CMake/Kconfig registration, hardware, radio, real NVS or
real credentials. Use the accepted firmware branch with its new qualification
response ticket and canonical profile/transfer/consumer support.

The explicit fixture entry `wifi_qualification_apply` parses a real V2 frame
through the BLE adapter, captures a fresh exact Local response reservation,
and borrows the existing actual Admin carrier callbacks. The existing handoff
still consumes the canonical exact-ID descriptor and copies the request.
Its guarded publication must match the originally captured Local/secure/
installation binding; the exact reply ticket is copied before READY.

The owner invokes `wifi_qualification_step`, which takes a copied 28-byte
business projection immediately on actual Apply acceptance. It does not emit a
reply on the Gateway owner. Queue admission alone never produces PENDING.
Failure uses canonical Admission or Service result and no business payload.
The caller must consume/discard each output before reusing its storage.

A fixture terminal executor registers the exact BLE callback in the existing
response consumer and calls `wifi_qualification_reply_submit` outside all
owner locks. The callback must call
`ble_connection_context_wifi_response_claim(ticket, origin, target, rid,
terminal, &ref)` for every fragment before delivery; terminal is the final
fragment or unfragmented response, not the Wi-Fi transaction state. The
existing generic capacity callback is still required for Response Transfer.
Never use correlation-only claim, raw-handle lookup alone, or mesh fallback.
A target executor must serialize exact claim and notify with GAP/connection
lifecycle; there is deliberately no actual GATT callback or scheduling task
installed here. This qualification does not establish physical notification
ordering or production dispatch.

The remaining four operations, real dispatcher/ingress activation decision,
owner/terminal scheduling, scan and radio support, full link, resources,
storage protection and hardware remain open. Source tests not run by editor.


## M4W.3B inert Apply and canonical ORE response acceptance — 2026-11-29

**PASS within independent host qualification scope.** Firmware source `ebc406e5cc7b99c3cc2fa9d46d656bd21a73b565`; Gateway source `aa9ac70cb2d535e2eb0f8d34f116e8329ff7fc67`. All 14 changed firmware files and five changed Gateway files reviewed by the independent validator. Build-wide `UN_ADR091_COMMAND_QUALIFICATION` remains explicit; neither production GATT nor the final dispatcher invokes this composition and both 0x42 ingress guards remain unchanged.

Independent initial review: exact response reservation duplicate/correlation checks, fragment claims/terminal retirement, replay, generic claim rejection, identical tuple and raw connection handle reuse, delayed stale cleanup, nonwrapping ticket exhaustion (last ticket remains usable), security loss/reconnect, Local replacement/reinitialization/expiry, P2 contention, Local rotation and identical-ID recommissioning exercised. Real SCRAM/canonical exact-ID Admin consumption, descriptor mismatch/replay/busy, immutable request handoff, rejection of Local replacement between reservation and publication, owner acceptance before success, carrier loss suppression and stale response rejection passed. Success produced canonical terminal-success ORE plus 28-byte PENDING/CONNECTING body; deliverable failures had terminal-failure ORE without business payload. Correlation reversal, command/RID, 128/40-byte capacities, exact ticket per fragment, final retirement and failed-second-fragment cleanup passed. Missing exact adapter and generic/mesh fallback rejected; checked responses contained no synthetic credential bytes. Both new firmware host targets, six requested default-mode firmware regressions and Gateway owner boundary suite passed; independent affinity and command-response fixtures passed normal/ASan (leak detection disabled)/UBSan/Clang 18 TSan. Seven affected firmware sources and Gateway handoff compiled for S3 with and without qualification macro; composition compiled with macro; no full link.

Initial acceptance withheld solely for fixture substitution boundary. Final focused audit reused prior evidence and changed only temporary independent fixtures: AUTH setup directly invokes real auth_command_handle with real BLE carrier callbacks, SCRAM start/proof services and response_profile_submit; __wrap_response_transfer_submit captures already-constructed AUTH_START/AUTH_PROOF responses during setup, without bypassing verification, altering grant publication or changing operation results. Apply submissions are observed then delegated unchanged to __real_response_transfer_submit. Router dispatch, local/mesh routing, coalescing, legacy security, reverse-route and unrelated transport linker stubs fail fast; zero invocations in focused accepted and rejected Apply scenarios. Eight setup captures and two Apply delegations observed. Actual exercised Apply chain: qualification ingress -> exact Local reservation -> canonical Admin owner -> Gateway handoff/transaction owner -> Operation Context -> Response Profile -> Response Transfer -> Control Frame Response -> Response Consumer -> exact terminal BLE affinity claim. Both success and descriptor-mismatch failure claimed and retired their own ticket. Focused normal/ASan/UBSan/TSan passed. No defect established. Evidence supplied by independent validator; temporary artifacts /tmp/m4w3b-response-review and /tmp/m4w3b-apply-closure, not committed test evidence. No tracked production edits by validator.

S3 qualification BLE-context object vs default: text +1163 bytes, BSS +308 bytes; qualification composition object text 849 bytes. Object-level measurements, not complete image or runtime stack budget. Existing owner/initialization/callback/backpressure assumptions remain mandatory. Host terminal adapter establishes exact ticket/fragment behavior only. Target terminal executor must serialize exact claim and actual GATT notify with GAP/lifecycle; physical notify order, actual subscription/MTU behavior, owner scheduling and full link remain unqualified.

**Next: integrate READ_STATUS, SCAN_NETWORKS, READ_TRANSACTION_STATUS and CANCEL_TRANSACTION together wherever dependencies permit, using existing codec, Local authority, exact response reservations, owner serialization and canonical ORE; no duplicate state machine or response protocol.** Asynchronous scan, radio backend, actual BLE command/terminal execution, full image and stack measurements, physical persistence/protected storage, coexistence, Companion and connected hardware qualification remain open. Frozen ADRs unchanged. Production registration OFF; no real credential ingress. Older checkpoint claims of missing Apply composition are historical; M4W.3B overall remains in progress.


## Remaining four operations — unregistered candidate

The historical Apply entry now dispatches all five operations using the exact
existing grammar and reply ticket. Non-Apply Local requests reserve the same
ordinary event slot, even while the transaction is idle; no Admin proof is
consumed. The guarded reservation is their admission ordering point. The sole
owner processes the event before later promotion and returns one copied ORE
reply. Transaction status and cancel match the exact original binding and ID;
wrong/missing transactions share NOT_FOUND. Cancel after promotion uses the
existing irreversible FSM semantics, and terminal status is projected without
a write. Cancel-first remains ordered even if a later loss invalidates delivery.
READ_STATUS uses verified prior config, not candidate credentials, and refuses
unknown storage outcome. The offline projection claims no actual association.

Scan uses an owner-only job token (recovery epoch and saturating scan serial),
10 s timeout, 30 s cache TTL, bounded 8 entries and exact Local binding. The
first request returns PENDING; the owner retrieves a job and dispatches outside
BLE. Worker completion must be returned to the owner only after actual radio
quiescence. Timeout or loss requests abort; dispatched scan exclusion remains
until matching completion, including on close. Undispatched scans can retire
immediately. Failed scan is reported once for the same binding. A different
binding cannot read the old cache. Apply during scan still consumes the valid
Admin grant but owner returns BUSY. No physical radio driver or scheduler is
installed; bounded abort completion remains a connected-runtime requirement.
Maximum reply body is now 296 bytes, encoded by existing codec; exact delivery
and fragment cleanup unchanged. Callers must use the extended owner step for
Local replies. No production guards changed; no source tests run by editor.

Boundary tests: `QUALIFICATION=1 UN_FIRMWARE_ROOT=/path/to/firmware bash test/run_owner_handoff_tests.sh` from this foundation directory. Existing normal mode retained. Tests use stubbed firmware authority, actual Gateway FSM/recovery and canonical result normalization; independent cross-repo validation remains required. Source not compiled by editor.


## M4W.3B consolidated five-operation inert qualification acceptance — 2026-11-29

**PASS within inert independent host qualification scope.** Gateway source `8a9e1d97993f1aa1aaa68d8ce1403bd6571feb0e`; firmware dependency `3baa6bf58fd4720ad52fd2d1b0b99582aaeb5479` (source unchanged from previously accepted Apply/ORE candidate). All seven changed Gateway files independently reviewed. All five operations exercised through actual qualification ingress, Local/Auth, Gateway owner and canonical response implementations; production 0x42 guards unchanged.

READ_STATUS qualified unconfigured, testing, rollback, committed, reconnect, unavailable and unauthorized cases; verified prior generation and SSID retained during candidate testing/rollback, no synthetic candidate credential in checked status/response bodies. SCAN_NETWORKS qualified initial/repeated PENDING, nonempty/EMPTY, failure/invalid entries, eight-entry 296-byte response, 9999/10000 ms timeout, 29999/30000 ms cache expiry, exact Local binding isolation, expiry/rotation/loss, serial exhaustion without wrap, duplicate/wrong epoch/wrong serial completion, dispatched abort exclusion until matching quiescent completion, undispatched close retirement, and Apply exclusion during reservation/running/timeout/abort pending. Valid busy Apply consumed its exact Admin proof without candidate creation; Apply proceeded after definitive scan completion. Physical radio quiescence is not proven by synthetic completions.

READ_TRANSACTION_STATUS qualified CONNECTING, VALIDATING_IP, STABILITY, VALIDATED, COMMITTING, COMMITTED, FAILED, CANCELLED and ROLLING_BACK projections; wrong ID, replacement Local, reconnect, rotation and identical-ID recommissioning did not expose prior progress. CANCEL_TRANSACTION won controlled reservation race before promotion (no staging); after promotion deferred with one verified write; after commit returned committed status without another write. Admitted cancellation preceded later loss; stale reply suppressed. Local status/scan/cancel did not consume active Admin grant. Concurrent Local requests, Local versus radio and Apply reservation contention, ordered loss and close races exercised. Maximum scan fragmented through exact ticket; partial failure retired only that ticket. Canonical success/failure ORE and failure without business body verified in checked cases.

Normal and qualification boundary suites passed; qualification boundary and independent fixtures passed ASan (leak detection disabled), UBSan and Clang 18 TSan. Accepted real-Auth Apply success/failure fixture passed with expanded reply structure; existing Gateway transaction/storage/recovery script passed. Prior setup-response capture and fail-fast unrelated linker stubs reused. Controlled close-at-reservation fixture used temporary instrumented copy; tracked production source unchanged. Evidence supplied by independent validator, artifacts /tmp/m4w3b-five-review in temporary clones, not independently executed by document editor. No new defect established in exercised scope.

S3 owner object text 3082 bytes default / 6410 qualification, command composition 963 text, zero object data/BSS for both objects. Owner instance 768 bytes; reply 324 bytes; scan state 368 bytes including 296-byte cache. Scan state is part of owner, not additional to owner instance. Static individual frames: owner step 512, Local submission 288, scan completion 368, reply submission 480 bytes. No full image link or runtime stack high-water measured.

**Mandatory connected-runtime liveness gate:** independent test admitted 16 consecutive status events, deferring promotion until a reservation gap. This proves ordering of earlier admitted requests, not a fairness bound under continuous producers. Source owner_step drains EVENT_READY before promotion and recovery polling. Review and qualify bounded promotion AND storage-completion/recovery progress under continuous ordinary/Local producers, assuming scheduled owner and completion of existing reservations, available carrier/P2 and backend progress. Use bounded admission/backpressure rather than bypassing previously admitted events; preserve cancellation/loss-first, promotion-first and sticky loss semantics. Establish deterministic worst-case progress in steps and actual runtime scheduling evidence. No fairness implementation or acceptance claimed in this checkpoint. Host qualification accepted with this explicit open gate.

**Next gate: connected-runtime composition**, reuse all five accepted inert operations, existing owner, exact tickets, canonical response pipeline and existing synthetic runtime evidence. First establish scheduling/admission fairness and physical BLE terminal execution serialization with GAP, then owner/radio/scan worker integration and real backend qualification under explicit development-only scope. Full link, image/stack budgets, physical notification ordering, real radio/abort quiescence, protected/physical persistence, coexistence, Companion integration and HIL remain open. Both production guards retained; no real credential ingress, production registration OFF. Frozen ADRs unchanged. M4W.3B inert host command composition accepted; connected runtime not accepted. Older checkpoints superseded only within this scope.


## M4W.3C-1 owner turn candidate (not independently qualified)

The five-operation host acceptance found that a continuous stream of Local
reservations could keep the owner from promotion/recovery. The same atomic
control word now has an owner-only OWNER_TURN bit. On scheduled entry with
ACTIVE VALIDATED, COMMITTING or terminal state, the owner sets the bit before
inspecting event availability. New ordinary and Local reservations see
backpressure; a preexisting EVENT_FILLING/READY reservation can finish and
must be drained. With an already published event and usable outputs/clock,
at most one event step precedes a promotion attempt, recovery poll or terminal
retirement. If no earlier event exists the owner can act on that same step.
An unfinished reservation adds its actual completion wait; this is not a
wall-time guarantee. Existing loss and close remain higher priority.

OWNER_TURN is not authorization or the irreversible gate. The promotion CAS
still runs under the original exact Local/BLE/P2 fence, and only succeeds with
no earlier reservation, loss or close. A failed promotion attempt releases
the turn, including P2 unavailability, so cancellation can subsequently be
admitted. Rollback transitions release the turn for needed radio completion.
A successful promotion or recovery poll releases the turn as well; the next
scheduled step can fence again. Terminal slot retirement clears it. Existing
producer retry and worker progress assumptions remain mandatory. No guarantee
is made that competing radio producers win admission during radio validation;
connected runtime must reliably retain and service those events and timers.

Boundary fixture additions exercise sustained radio/Local attempts, recovery
completion, terminal retirement and P2 failure followed by cancel. Run both
normal and QUALIFICATION=1 modes with the existing script. Independent real
carrier contention, unfinished reservation, close/loss and unknown recovery
validation is required. No hardware/production registration change. Source
not compiled or tested by editor.


## M4W.3C-1 owner progress host acceptance — 2026-11-29

**PASS within independent host qualification scope.** Gateway candidate `c69a226011720df99595ac3b9d328f670408290b`, production source identical to `c23c978ae7afa13f082f1d0be1d4143148863ee5`; firmware dependency `0d7710457e83318268cc90f10509c3f6d0501a91`. Earlier five-operation qualification and carrier/authorization evidence retained. The owner-only OWNER_TURN bit in the existing atomic control word fences later ordinary/Local reservations without bypassing prior reservations or granting irreversible promotion authority. Existing exact carrier guard, loss ordering and single serialized owner remain mandatory.

Independent initial review: all four changed Gateway files reviewed; baseline reproduced starvation with 16 consecutive status events. Promotion proceeded in one owner step with no earlier event, two with one earlier published event; recovery polling and verified completion within two steps with one earlier event and concurrent producers; terminal retirement on second step. Concurrent Local and ordinary producers rejected while turn retained; earlier unfinished legacy cancel could publish or reject cleanly; earlier cancel/link loss won without staging, later carrier loss prevented promotion, rollback completion admitted, close drained reservation, P2 failure released turn and permitted subsequent cancellation. Unknown-outcome recovery progressed under contention with one verified durable outcome. Clock regression released failed promotion turn; owner-clock failure prevented promotion and led to loss handling. Missing Local reply output retained admitted request. Canonical BUSY ORE retired exact ticket and replay claim failed. Independent real-Auth/carrier progress and Apply fixtures passed normal/ASan/UBSan/Clang 18 TSan (corrected independent fixture). S3 owner compiled both modes, native S32C1I without unresolved atomic helper. Object text delta +207 default/+197 qualification, data/BSS unchanged, sampled qualification owner step static frame unchanged 512 bytes.

Initial committed qualification suite failed an obsolete test expectation: after a status event retained OWNER_TURN in VALIDATED, it expected a second Local cancellation to be admitted rather than BUSY. Test-only correction `c69a226011720df99595ac3b9d328f670408290b` changes only test/test_owner_handoff.c, preserving production source identity, wrong-ID rejection when admission is open, correct/wrong-ID BUSY while turn held, valid cancel-before-promotion with rollback/zero writes, and promotion-first verified commit. Independent final report confirms default and qualification scripts passed, plus qualification ASan (leak detection disabled), UBSan and Clang 18 TSan, against exact firmware dependency in isolated clone. Boundary tests use stubbed firmware authority; prior real-carrier evidence reused. No new defect established; no tracked source changes by validator. Evidence supplied by independent validator, not rerun by document editor; initial artifacts /tmp/m4w3c-review.

**Conditional bound:** at most one earlier completed event-processing step precedes a promotion attempt, recovery poll or terminal retirement, assuming scheduled owner, completed existing reservation, usable clock, available output, current carrier/P2 for promotion and backend progress for completion. Loss/close retain priority; failed promotion releases turn. No wall-clock, RTOS latency or radio-producer fairness bound established. Actual worker/owner scheduling and reliable radio/timer admission during CONNECTING/VALIDATING_IP/STABILITY remain mandatory connected-runtime gates. No new task, queue, mutex or FSM introduced by this correction.

**Request-ID concurrency observation (OPEN):** initial independent TSan fixture exposed concurrent calls to control_frame_next_request_id during fixture construction. Rerun prebuilt requests before producer threads; this supports the owner-progress result but does not establish thread safety of the ID generator. Audit actual caller ownership and concurrent reachability during physical BLE/runtime wiring; preserve existing wire semantics and do not claim generator qualification from the rerun. If reachable concurrency is established, correct and independently qualify the existing owner/API rather than create another generator.

**Next M4W.3C-2:** development-only physical BLE ingress and exact notification affinity, with actual GAP/claim/notify serialization, canonical response fragmentation and existing owner composition. Reuse all accepted foundations. Both production 0x42 guards retained until separately authorized development wiring; production registration OFF, no real credential ingress. Actual FreeRTOS scheduling, radio/scan/abort, full firmware link/image/stack, storage protection and physical persistence, coexistence, Companion and connected HIL remain open. Frozen ADRs unchanged. M4W.3C-1 host gate accepted; connected-runtime qualification remains in progress.
