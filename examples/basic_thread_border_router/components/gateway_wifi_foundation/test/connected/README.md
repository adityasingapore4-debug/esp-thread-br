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

One two-entry copied reply queue from owner to host; full queue means failed
delivery with exact ticket retirement, never blocked owner progress. Immediate
replies and deferred replies execute the canonical response pipeline on the
NimBLE host task. A 20 ms host callout drains at most one deferred reply.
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
