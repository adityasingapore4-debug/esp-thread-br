# ADR-091 Addendum 02 — observed stability development integration

Candidate samples run on the existing radio worker, with nominal 250 ms cadence and a conservative 750 ms maximum sample interval/duration. Owner validation also requires its full five-second interval and strict <45 s deadline. Exact-token stability publication and observed invalidation share the station gate. A fresh live sample begun after the owner considers promotion is required, then the radio gate wraps only the original native owner CAS under the existing carrier guard. Lock order is carrier/P2 -> station gate -> owner CAS; the station gate contains only the documented lock-free monotonic timer read and owner atomics, no radio/TCPIP/storage calls. Reading the timer inside the gate avoids using preemption-stale timestamps. See ESP-IDF 5.5 ESP Timer documentation (Obtaining Current Time). A 2 s bounded evidence/admission wait and owner-only failure reservation prevent invalid evidence from hanging VALIDATED behind OWNER_TURN. Earlier reservations/loss/close retain priority; post-gate radio loss cannot revoke durable storage.

The existing default-off CONFIG_UN_GATEWAY_DEV_WIFI_PERSISTENCE enables this path and the real NVS adapter. SDK Wi-Fi NVS remains disabled. No production activation, parallel writer, or wire changes.

Persistent builds conservatively require a single-mode WPA2 Personal or WPA3 SAE AP with matching configured threshold; WPA3 also requires mandatory PMF, SAE enabled and both PWE methods. Mixed-mode AP evidence is rejected rather than used as negotiated-security proof. Use a disposable single-mode AP for initial development. This is an implementation limitation, not a change to the frozen contract. An unsupported/mismatched AP discovered after Apply admission uses the existing asynchronous failure path; canonical UNSUPPORTED admission for all unsupported combinations remains open.

Local checks to execute from gateway_wifi_foundation:
- python3 test/connected/host/run_radio_evidence_tests.py
- python3 test/connected/host/run_radio_owner_tests.py
- bash test/run_owner_handoff_tests.sh
- bash test/run_storage_tests.sh

The deterministic host harness exercises extracted evidence functions, not the actual SDK callback scheduling or two-core hardware. The source author has not run local tests or the ESP-IDF build. Review and compile before any flash. Real persistence and power-cut behavior require separate physical evidence.
