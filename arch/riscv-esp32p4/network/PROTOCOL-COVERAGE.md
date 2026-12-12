# Hosted C6 station protocol coverage

Source audit, 2026-10-11; not an installed-peer or hardware qualification.
AROS baseline: `6024ecd214269ed43e820964c441a44f80c0d6a5`.
Reference Hosted revision: `d5184217f710d54c01f932e75b4c55e3f4933fc9`,
`common/proto/esp_hosted_rpc.proto` SHA256
`bbdbc9bb69c2b1793de6441ea55051c3ceb3f7b30994227b8ff1e995b0137dec`.
Generic WiFi IDs below are pinned to IDF5.4.3, not inferred from the installed
`54aafd0-dirty` C6 firmware. Its exact lineage remains unqualified.

## Meaning of coverage

Envelope acceptance is not payload validation or state-machine support.
`hosted_rpc.c` accepts numeric request/response/event ranges, including schema
holes. `runtime_probe.c:wifi_owner_request` admits only explicit station
encoders; `hosted_wifi.c` refuses other simple requests. Pending responses
require the selected UID/response pair. Never advertise an API merely because
the generic envelope can carry it.

The reference has 82 active request IDs, their 82 paired response IDs and eight
RPC events. Each response ID is request ID +256. Commented-out261–269 and
295–296 are holes;256/350,512/606 and768/777 are sentinels. The separately gated
board-discovery extension reuses350/606 and must not be assumed from this schema.

## Requests and paired responses

Every active reference ID is assigned below. A group range includes every ID
in that range. “Not station API” means no runtime station request admission;
it does not imply that a received event may safely be ignored.

| Request ID | Reference operation(s) | AROS station coverage / policy |
| --- | --- | --- |
|257|GetMACAddress|Typed request/reply and MAC validation|
|258–259|SetMacAddress, GetWifiMode|Not station API|
|260|SetWifiMode|STA-only encoder and status reply|
|270|WifiSetPs|Sent once before each association with WIFI_PS_NONE; a decoded refusal is logged once and association continues. Qualified on Guition V2 (2026-12-08): ping latency 5–15 ms instead of 80–280 ms with the C6 default MIN_MODEM|
|271|WifiGetPs|Not station API|
|272–274|OTABegin, OTAWrite, OTAEnd|Separate gated update path, not WLAN admission; C6 update postponed|
|275–276|WifiSetMaxTxPower, WifiGetMaxTxPower|Not station API|
|277|ConfigHeartbeat|Not station API; optional watchdog protocol not configured|
|278|WifiInit|Explicit config encoder and status reply|
|279–281|WifiDeinit, WifiStart, WifiStop|Explicit simple whitelist and status reply|
|282–284|WifiConnect, WifiDisconnect, WifiSetConfig|Typed requests/status replies; ACK is not authenticated link completion|
|285|WifiGetConfig|Not station API; do not query credentials for diagnostics|
|286–289|WifiScanStart, WifiScanStop, WifiScanGetApNum, WifiScanGetApRecords|Bounded typed request/reply; blocking scan currently used|
|290–293|WifiClearApList, WifiRestore, WifiClearFastConnect, WifiDeauthSta|Not station API; review scan memory/cleanup and reconnect needs explicitly|
|294|WifiStaGetApInfo|Typed current AP query; not a negotiated-security or attempt barrier by itself|
|297–298|WifiSetProtocol, WifiGetProtocol|Guition V2 station startup selects 802.11b/g/n and verifies the returned bitmap before association|
|299–304|Set/GetBandwidth, Set/GetChannel, Set/GetCountry|Outside the station API|
|305–310|Set/GetPromiscuous, Set/GetPromiscuousFilter, Set/GetPromiscuousCtrlFilter|Out of station scope|
|311–312|WifiApGetStaList, WifiApGetStaAid|SoftAP, out of scope|
|313|SetStorage|Sent once before each association with WIFI_STORAGE_RAM so the C6 keeps the station configuration out of its flash. Accepted by the installed Guition V2 C6; a decoded refusal is logged once and association continues|
|314–317|SetVendorIe, Set/GetEventMask, Wifi80211Tx|Not station API; do not mask required station events|
|318–323|SetCsiConfig, SetCsi, Set/GetAntGpio, Set/GetAnt|CSI/antenna control, out of present scope|
|324–328|GetTsfTime, Set/GetInactiveTime, StatisDump, SetRssiThreshold|Not station API; RSSI event remains classified below|
|329–331|FtmInitiateSession, FtmEndSession, FtmRespSetOffset|FTM, out of scope|
|332–337|Config11bRate, ConnectionlessModuleSetWakeInterval, Set/GetCountryCode, Config80211TxRate, DisablePmfConfig|Not station API; never disable required PMF for SAE|
|338–341|StaGetAid, StaGetNegotiatedPhymode, SetDynamicCs, StaGetRssi|Not station API; optional telemetry|
|342–349|Set/GetProtocols, Set/GetBandwidths, Set/GetBand, Set/GetBandMode|Not station API; reference/version-dependent extensions|

## RPC events: current behavior and required disposition

All eight events now have bounded payload decoders and an explicit owner policy.
This is host/native-build coverage, not installed-peer qualification.

| ID | Event / reference payload | Current owner | Required station disposition |
| --- | --- | --- | --- |
|769|ESPInit / init_data bytes|Typed; one pre-ready marker allowed; duplicate or post-ready marker retires owner|Distinct from transport INIT TLVs; installed ordering still requires qualification.|
|770|Heartbeat / hb_num|Typed validated diagnostic|No liveness claim while ConfigHeartbeat is not enabled.|
|771|AP_StaConnected / status, MAC, AID, mesh flag|Typed then refused in STA-only owner|Unsupported mode retires session; no station association authority.|
|772|AP_StaDisconnected / same plus reason|Typed then refused in STA-only owner|Unsupported mode retires session; no station disconnect authority.|
|773|WifiEventNoArgs / status, event_id|Typed scalar; START/STOP invalidate ledger|Classify every generic ID below; critical security/loss events must not remain metadata.|
|774|StaScanDone / status, nested scan status/count/id|Typed validated diagnostic|No uncorrelated event completes another scan. Blocking RPC remains completion authority until async contract exists.|
|775|StaConnected / status, nested SSID/BSSID/channel/auth|Typed owned UP hint|Fresh event + current identity/security gate; no ACK/AP-only completion. UID0 still lacks attempt identity.|
|776|StaDisconnected / status, nested identity/reason/RSSI|Typed owned DOWN hint|Invalidate acceptance; native confirmed-link loss preserves exact opener/cookie publication in service models. Typed admission and real reconnect qualification remain open.|

## Generic WiFi event IDs (EVENT773)

Pinned IDF declares IDs0–45;46 is invalid sentinel. Hosted forwards all WiFi
events other than scan, station connect/disconnect and AP station connect/
disconnect through773. Generic serialization preserves only event_id, not
the original event data. Do not invent old/new auth, RSSI, channel or other
lost values from receipt of773.

Producer audit: `slave/main/slave_control.c:649–697` selects dedicated versus
generic events; converters are at2373–2581. ESPInit is sent by
`slave/main/app_main.c:921–925`; its converter currently leaves init_data
empty. Heartbeat conversion reads a global counter after asynchronous enqueue,
so its number is not a precise timestamp/sequence fence. Generic conversion
reads only the first byte of the int32 event ID; current0–45 values fit, but
future IDs beyond255 would not. A declared authmode-change message elsewhere
in the schema does not restore the old/new values discarded by this producer.

| ID(s) | IDF event(s) | Required station policy / present gap |
| --- | --- | --- |
|0|WIFI_READY|Validated informational event, not authenticated link|
|1|SCAN_DONE|Normally dedicated774; generic occurrence refused|
|2–3|STA_START, STA_STOP|Already invalidate observation/confirmation; not a complete producer barrier|
|4–5|STA_CONNECTED, STA_DISCONNECTED|Normally dedicated775/776; generic occurrence refused|
|6|STA_AUTHMODE_CHANGE|Valid successful773 now refuses dispatch and retires owner; no old negotiated security survives retirement. Fresh operation required; native reconnect/cookie lifecycle remains open.|
|7–11|STA_WPS_ER_SUCCESS/FAILED/TIMEOUT/PIN/PBC_OVERLAP|WPS not enabled; refused|
|12–13|AP_START, AP_STOP|Refused in STA-only session|
|14–15|AP_STACONNECTED, AP_STADISCONNECTED|Normally771/772; refused|
|16–17|AP_PROBEREQRECVED, FTM_REPORT|Out of scope; refused|
|18|STA_BSS_RSSI_LOW|Optional telemetry; threshold/data lost; do not infer disconnect|
|19–20|ACTION_TX_STATUS, ROC_DONE|No corresponding operation enabled|
|21|STA_BEACON_TIMEOUT|Suspend link publication; force fresh current AP query; refuse during pending association. No fabricated disconnect/security change.|
|22|CONNECTIONLESS_MODULE_WAKE_INTERVAL_START|No corresponding operation enabled|
|23–27|AP_WPS_RG_SUCCESS/FAILED/TIMEOUT/PIN/PBC_OVERLAP|SoftAP WPS, refused|
|28–34|ITWT_SETUP/TEARDOWN/PROBE/SUSPEND, TWT_WAKEUP, BTWT_SETUP/TEARDOWN|Power-management notifications; no liveness/security authority|
|35–42|NAN_STARTED/STOPPED/SVC_MATCH/REPLIED/RECEIVE, NDP_INDICATION/CONFIRM/TERMINATED|NAN/NDP refused|
|43|HOME_CHANNEL_CHANGE|Suspend link publication and force a fresh query. During association, discard an in-flight AP query and retry within the original deadline. The hint supplies no connected event or security evidence.|
|44|STA_NEIGHBOR_REP|Roaming telemetry unsupported; cannot authorize implicit reconnect|
|45|AP_WRONG_PASSWORD|SoftAP notification; refused, not a STA password failure|
|46, negative, future IDs|Invalid/unknown|Refused; no silent forward-compatible security authority|

## Association release (2026-12-08, updated 2026-12-12)

Association (open, WPA2-PSK, WPA3-SAE and WPA2/WPA3 transition networks)
is released by default on Guition V2 (`jc1060p470c-v2`). WirelessManager
selects the network and hands the device the PMK (S2INFO_PMK) for WPA2, or
the SAE password (S2INFO_Passphrase) for SAE, with S2_SETOPTIONS, because
the device reports S2WCAPF_4WAY_HANDSHAKE_STA_PSK and
S2WCAPF_SAE_OFFLOAD_STA (S2_GETWIRELESSCAPS); the C6 runs SAE and the 4-way handshake. When the RSN
IE in S2INFO_WPAInfo names SAE, the device uses its SAE profile (authmode
threshold 6, PMF required, SAE PWE both); WirelessManager prefers SAE where
the network offers it. The gate in
`fullmac_policy.h` needs the C6 side and the host side:

- C6 side: `P4_WIFI_C6_FIRMWARE_TRUST_BOUNDARY`. The C6 firmware ships with
  the board and is not provisioned by AROS, so its credential storage and
  logging cannot be verified for every installed peer. AROS treats it as a
  trust boundary and still asks it to keep the configuration in RAM (313).
  This never enables C6 updates.
- Host side: `P4_WIFI_HOST_PRIVACY_RECOVERY_VERIFIED`, qualified on the
  installed board. Across repeated joins the passphrase appeared in neither
  the serial console nor any SSH output. The device wipes its copy of the
  passphrase after each attempt. Measured 2026-12-08 with a boot-time
  joiner that has since been replaced by WirelessManager: three forced
  deauthentications on a standalone AP each recovered association, lease
  and ping within 14 s. DHCP leases were obtained on both a CAPsMAN AP and a
  standalone AP.

A transition BSS reports authmode 7 in AP info, while STA_CONNECTED reports
the negotiated mode (3 or 6). `auth_policy.h` accepts exactly these pairs for
a WPA2 request and refuses a pure WPA3 BSS. A SAE request accepts a BSS of
authmode 6 or 7 and only a connection of authmode 6.

The C6 reports scan results as wifi_ap_record_t fields, not IEs. The device
builds the SSID IE and a WPA or RSN IE from authmode and the two ciphers
(`scan_projection.h`), because WirelessManager matches a network by these
IEs in S2INFO_InfoElements. Only exact single-cipher tuples get an IE.

A network configured with a raw 64-digit PSK instead of a passphrase has
no SAE password, so WirelessManager offers PSK and hands the device the
PMK. That works only on a WPA2-only access point: on a WPA2/WPA3 transition
access point the C6 picks SAE itself and uses the configured password as
the SAE password (ESP-IDF wifi-security.rst, esp_wpa3.c), which a PMK is
not.

Measured on the same board (2026-12-08, single TCP stream, 30 s per trial):
about 5.7 Mbit/s into the board at -22 dBm. At -89 dBm the AP fell back to
1 Mbit/s and throughput collapsed below 1 Mbit/s; that is a radio limit, not
a driver fault.

## Association attempts (2026-12-09)

These results were measured with a typed SAE association path and a
boot-time joiner that were both removed on 2026-12-12. The SAE profile they
used is the one WirelessManager's SAE selection now reaches; the attempt
attribution and the peer behavior below apply to every attempt.

Attempt attribution (`attempt_policy.h`, model check
`tests/attempt_policy_test.c`). C6 station events carry UID 0. The peer
forwards them in order on one queue and connects only on the host's CONNECT.
Every attempt sends Disconnect before CONFIG. The owner
keeps one flag: set before each CONNECT is sent, cleared when a DOWN is
observed, set after a host session started without a fresh C6 reset. While it
is set, the attempt waits for the DOWN of its own leave before CONFIG; every
event of an earlier attempt precedes it. While it is clear, no CONNECT of ours
is active and the peer is idle. Only an UP after this attempt's CONNECT, with
a matching AP query, completes the attempt; a DOWN after it ends the attempt.
The model explores all delivery schedules with old and new attempts sharing
SSID, BSSID and authmode: no false success, every prior state can complete.
Its counter-probes fail as intended: requiring the DOWN on every 0 ACK never
completes from an idle peer, no fence and a self-reconnecting peer each yield
false successes.

Installed peer behavior measured on this board:

- Disconnect on an idle C6 is acknowledged with status 0 and posts no event,
  not NOT_CONNECT. The earlier rule (DOWN required whenever the ACK is 0)
  therefore waited into the deadline on an idle peer.
- The first CONNECT after a C6 reset is often dropped, for WPA2 and SAE alike:
  the AP logs the station as connected after the handshake, then the C6
  leaves without STA_CONNECTED (reasons 8, 2 and 203 seen). The next CONNECT
  succeeds. The attempt reconnects once with the retained C6 configuration
  (the host key is already wiped), after a 500 ms pause, and only with at
  least 4 s budget left; an immediate retry failed with ASSOC_FAIL.
- AP info can lack the SSID before the handshake completes; an attempt
  waits for its STA_CONNECTED before validating it.
- The C6 treats the authmode threshold as a minimum: a legacy WPA2 request
  on a WPA3-only BSS connects via SAE. The host refuses it (BSS 6 is not a
  legacy pair) and disconnects the C6.

The association budget is 12 s (one exchange is still capped at 10 s);
polling stops 500 ms before it ends so the closing Disconnect is never cut
off. Before this, a deadline hit inside a query poisoned the owner and left
the C6 connected.

Results with the release image (WPA3-only test AP with PMF required, and a
WPA2/WPA3 transition AP; same L009, 2.4 GHz):

| Case | Result |
|---|---|
| SAE join after C6 reset | AP `auth-type=wpa3-psk`, DHCP lease, ping |
| 3 AP deauths, SAE | each recovered within 5 s |
| Legacy WPA2 profile after reset (transition AP) | joined (negotiated SAE), lease, ping |
| 3 AP deauths, legacy | each recovered within 14 s (DHCP dominates) |
| Legacy profile on the WPA3-only AP | refused three times, C6 disconnected, no AP registration |
| Six SAE joins in a row (diagnostic image) | 6/6, only the first needed the reconnect |
| Passphrase in 11,082 console lines of the session | 0 |

## Implementation gate (history)

### INIT feature and repeated lifecycle audit (2026-10-11)

The actual `runtime_probe.c:wifi_reference_profile` requests feature_caps129
(0x81), including the pinned IDF5.4.3 SAE bit0; NVS remains disabled. Hosted
copies this field over its default config. A missing host SAE feature bit is
therefore excluded for this source profile, not for an unidentified installed
binary. The pinned protobuf oracle now extracts the runtime initializer and
validates its serialized fields rather than relying on a copied test fixture.
Host feature requests cannot prove that the C6 binary compiled SAE support.

STOP281/DEINIT279 followed by INIT278/MODE260/START280 and observed STA_START
is a candidate existing-protocol lifecycle fence. IDF's public DEINIT contract
stops the WiFi task; the separate default event loop persists. START marks
earlier events already queued on that loop and forwarded through the Hosted
FIFO. This is stronger than Disconnect/NOT_CONNECT, but requires qualification
of producer termination and the installed peer; it is not an unconditional
flush guarantee derived from an API ACK.

The pinned Hosted implementation also registers a new any-ID handler on each
INIT and never unregisters it in DEINIT. IDF permits distinct registrations
of the same callback. Repeated cycles therefore leave duplicate handlers and
overwrite the sole saved instance handle. Do not introduce automatic repeated
INIT cycles as an assumed exactly-once recovery path. This reference defect
does not prove that the unidentified installed C6 has the same implementation.
Keep C6 deployment postponed; first choose/qualify a compatible lifecycle
contract, with recovery-backed firmware work only if necessary.
For a credential-free compatibility observation, prefer one INIT and repeated
STOP/START: those two handlers do not register another callback. Waiting for
each STA_STOP/STA_START is necessary because the synchronous RPC reply may
overtake callback notifications queued in the slave pserial FIFO. A marker
orders events already posted before it, not arbitrary later posts by the
proprietary WiFi producer. The public STOP contract frees the station control
block but does not document producer/event-loop quiescence. Even a clean
finite lifecycle trace is therefore not a repeated-association attempt fence
or a qualified peer attempt contract. A fresh pinned process
has no earlier STA lifecycle before its first host INIT/START, but unknown
installed firmware and subsequent association attempts remain separate gates.
The separate `tools/hosted-reference/slave-lifecycle.patch` fixes repeated
registration for the pinned source: one handler is registered before INIT and
retained across DEINIT. Registration errors propagate before driver init. This
candidate assumes serialized requests and a persistent loop; it is not applied
to the installed peer and does not resolve UID0 attempt provenance by itself.

1. Source/build verified: typed bounded validation for every accepted RPC event; explicit dispatch
   classification, including unsupported modes and unknown future IDs.
2. Source/build verified: invalidation on unexpected peer reinit/security change; beacon/channel events
   reconcile conservatively without fabricating their missing payloads.
3. Source/build verified: scan completion and optional heartbeat semantics separated from link state.
4. Owner retirement and native opener service publication are host/build
   verified. End-to-end duplicate, malformed, delayed, reordered and
   unsolicited peer qualification remain open.
5. Resolve/qualify installed peer version and attempt-ordering assumptions;
   runtime receipt revisions are not C6-generated attempt IDs.
6. The typed (FullMAC) association contract, its per-attempt cookies and
   CONNECT_FAILED were removed on 2026-12-12 in favour of WirelessManager's
   passphrase handover. Leaving is interface-wide again.

This inventory deliberately precedes additional interactive association tests.
The initial inventory involved no executable change. Subsequent security-change
retirement and auxiliary event integration implement the policies above; their
test/build identities and limitations are recorded in ROADMAP.md. No serial
opening, flash, SD write or credential transmission was performed.
