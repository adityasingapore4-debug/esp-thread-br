# Real station attribution gate

The real-scan profile continues to reject Apply before authorization, storage,
credential handling, or radio association. No station backend or promotion is
enabled by this change.

The ESP-IDF 5.5.4 SDK exposes connected/disconnected events without the Wi-Fi
owner's epoch, ticket, or transaction ID. The pinned SDK's Wi-Fi guide says
IP_EVENT_STA_LOST_IP uses a delayed loss timer and may not fire if an address is
regained before the timer expires. The retained `radio-task-b/sdk-fence-evidence.txt`
records that neither stop/disconnect documentation nor event-handler cleanup
establishes that all earlier driver events have ceased being posted. The target
Wi-Fi libraries include precompiled portions whose event-production lifetime
was not established by that investigation.

Therefore assigning the current token to an SDK event, even combined with a
poll of current AP and IPv4 state, does not establish that an old event cannot
be interpreted as a newer candidate's result or that loss and recovery did not
occur between polls. A safe implementation needs an independently evidenced
operation boundary and an uninterrupted link/IP-loss observation mechanism;
no such boundary is asserted here. Until established, do not start candidate
association or signal validation, and do not unblock persistent promotion.
This is an unresolved implementation-evidence boundary, not a claim that the
SDK cannot support a safe design.

The active scan uses the SDK's WIFI_ACTIVE_SCAN_MIN_DEFAULT_TIME and
WIFI_ACTIVE_SCAN_MAX_DEFAULT_TIME constants rather than the prior 30/80 ms
configuration. Whether this removes the observed Wi-Fi/Bluetooth warning needs
later hardware qualification.
