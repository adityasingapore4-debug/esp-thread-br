# ESP-IDF 5.5.4 live observation notes

`esp_netif_tcpip_exec` dispatches its callback through ESP-NETIF's lwIP IPC;
`esp_netif_get_netif_impl` provides the corresponding live lwIP netif. Within
that context, `netif_is_up`, `netif_is_link_up`, `netif_ip4_addr` and
`dhcp_supplied_address` can sample current status, link, IPv4 and DHCP binding.
The fixture uses a fresh no-IP disconnected baseline and checks a current AP
matching the requested SSID/security before reporting a sampled observation.
These snapshots and high-level events are not evidence of uninterrupted link
or IP stability, nor are they transaction attribution.

IDF's `lwipopts.h` sets `LWIP_NETIF_EXT_STATUS_CALLBACK` to 1. lwIP provides
`netif_add_ext_callback` and `LWIP_NSC_LINK_CHANGED`, `LWIP_NSC_STATUS_CHANGED`,
and `LWIP_NSC_IPV4_ADDRESS_CHANGED`; calls occur from netif transition/address
code. `netif_set_status_callback` is separately conditional on
`CONFIG_LWIP_NETIF_STATUS_CALLBACK`, while `netif_set_link_callback` is conditional on `LWIP_NETIF_LINK_CALLBACK`;
these single status/link callback setters must not displace the existing ESP-NETIF owner. The multi-subscriber extended
callback could support a future TCP/IP-context sticky invalidation counter,
with registration, lifetime and ownership reviewed. It does not by itself prove
all Wi-Fi driver events have drained or provide an owner transaction identity.
High-level `IP_EVENT_STA_LOST_IP` can be delayed or omitted on quick recovery.
No production validation or promotion is inferred from this fixture.

For disposable lab use only: with a debugger, write `g_station_lab_mailbox`
fields while `ready` is zero and write `0x534c4142` to `ready` last. The worker
wipes the mailbox after copying. Do not put secrets in firmware, build flags,
logs, shell history or debugger transcripts. One consumed mailbox per boot;
subsequent mailboxes are wiped and cannot start another attempt. The worker
owns both scan and station calls. Existing BLE Apply remains rejected.

The worker's monotonic loop limits observation to 45 seconds and its disconnect
poll to five seconds when SDK calls return. ESP-NETIF's synchronous lwIP IPC
uses `tcpip_api_call`, which waits without an exposed timeout. Thus an SDK or
TCP/IP task stall is not proven to satisfy a hard end-to-end cleanup bound;
this fixture is development-only and that limitation remains open.
