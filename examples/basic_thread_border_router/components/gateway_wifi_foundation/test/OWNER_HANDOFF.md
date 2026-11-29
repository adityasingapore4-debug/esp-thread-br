# ADR-091 unregistered Gateway owner handoff

Candidate source joins the accepted Universal Node firmware carrier/Admin APIs
at firmware documentation baseline `03b88eb6e50859d606df2367abb31d2f7d98e281`
(source acceptance `63afe647190af99cbd3fbb9b0c2d422ce93a1d6f`) to the existing
Gateway transaction and recovery coordinator. No replacement FSM, storage
coordinator, command registration, radio task or real credential path is added.

One existing serialized Gateway owner drives `wifi_owner_handoff_step`,
obtains immutable active tokens, and schedules the existing copied recovery
jobs away from BLE. A single reserved Apply slot and single ordinary event
slot provide bounded backpressure; the private eight-entry synthetic FIFO is
not a concurrent queue and remains unchanged. A producer returning false has
not admitted an event and must retry or report failure; never silently discard
a necessary radio/rollback event. Owner must be scheduled at a bounded cadence
even with no ordinary events. No product polling interval is selected here.

Apply snapshots and parses exact bytes, calls the canonical Admin owner, and
only its metadata callback reserves the pending slot. Busy consumes the grant
if canonical authorization reached publication. The owner accepts via the
existing recovery/FSM start; a queued Apply is not a successful wire response.
The owner must consume every Apply result. The original BLE ingress provenance,
all five Control Frame operations, canonical response affinity/ORE, scan
ownership, WPA3 support checks, wake/scheduling and radio dispatch remain
connected-runtime work. Both firmware 0x42 guards stay unchanged.

Ordinary radio/rollback events reserve the one event slot before copying their
immutable owner epoch, ticket, ID and prior generation. Cancel instead commits
under the admitted candidate's exact carrier fence; the trusted future BLE
caller supplies its actual live reference and Local handle. The owner observes
exact binding loss independently of the ordinary event slot, latches it in
the ordering word, drains any prior reservation and delivers CARRIER_LOST to
the existing FSM. No later normal event or promotion can overtake latched loss.
The promotion marker CAS under the accepted Local/BLE/P2 fence cannot overtake
any reserved event or close; the same owner immediately calls existing
PROMOTION_ADMIT outside the fence. Later loss/cancel follows the existing
irreversible-operation semantics. The marker is not durability evidence.

Close permanently rejects new reservations, drains existing producers and
events, then requests the existing explicit controlled restart fence. The
owner continues dispatching recovery jobs until verified reboot succeeds or
remains blocked. This is an explicit restart, not cancel/disconnect semantics;
it must not report a transaction result from restart. The runtime must join all
producer/worker calls and quiesce the radio before destroying/reinitializing
objects. Gate initialization and firmware BLE service binding must precede
concurrency; no active rebinding. No source qualification or tests have been
executed by the editor.

Independent review must exercise the real accepted firmware Auth and carrier
implementation with the new Gateway adapter and actual transaction/recovery
foundation using only fixed synthetic payloads and in-memory backend. Check
atomic lock freedom on both targets, reservation/release ordering, stale tokens,
busy consumption, close during producer copy, saturation/loss, both promotion
orders, cancel races, worker restart/unknown disposition, and secret zeroization.
Do not register 0x42 or flash hardware in this gate.

Boundary unit fixture (not independent real-Auth evidence): from the Gateway
example directory, set UN_FIRMWARE_ROOT to the accepted firmware source root
and run `bash components/gateway_wifi_foundation/test/run_owner_handoff_tests.sh`.
SANITIZER=address, undefined or thread selects the corresponding mode. The
fixture uses the actual Gateway FSM/recovery/storage with stubbed firmware
owner APIs; it exercises saturation, loss/cancel ordering, busy consumption
contract, promotion-first loss, stale tokens, uncertainty and close during
Apply publication. It does not replace real cross-repository integration tests.
