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
