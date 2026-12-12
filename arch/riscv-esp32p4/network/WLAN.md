# WLAN on the Guition JC1060P470C (V2)

The board's ESP32-C6 runs the WLAN station; AROS reaches it over SDIO with
ESP-Hosted. `esphosted.device` is the SANA-II device for it and is part of
the kernel package. WirelessManager selects the network, and the C6 runs the
WPA2 4-way handshake and SAE (WPA3-Personal): the device says so with
`S2_GETWIRELESSCAPS` (`S2WCAPF_4WAY_HANDSHAKE_STA_PSK`,
`S2WCAPF_SAE_OFFLOAD_STA`, after nl80211's
`NL80211_EXT_FEATURE_4WAY_HANDSHAKE_STA_PSK` and
`NL80211_EXT_FEATURE_SAE_OFFLOAD`). With `S2_SETOPTIONS` WirelessManager
hands it the 32-byte PMK as `S2INFO_PMK` for WPA2, and the SAE password as
`S2INFO_Passphrase` for SAE, and treats the link as up when the device
reports `S2EVENT_CONNECT`. The device gives the C6 the PMK as 64 hex
digits, so the C6 does not derive it again. The C6 reports the station
connected only after the handshakes. For SAE the device requires
PMF and accepts both SAE password derivations (hash-to-element and
hunting-and-pecking).

## How it starts

The SD desktop image sets the two variables the network preferences write:

- `ENVARC:AROSTCP/WirelessDevice` = `DEVS:Networks/esphosted.device`
- `ENVARC:AROSTCP/WirelessAutoRun` = `True`

`S:Startup-Sequence` starts AROSTCP and then, as AROSTCP's Package-Startup
does, `C:WirelessManager ${AROSTCP/WirelessDevice} NOGUI`. AROSTCP brings up
`wlan0` (in `SYS:System/Network/AROSTCP/db/interfaces`) with DHCP; the lease
follows once WirelessManager has joined a network.

## Adding a network

WirelessManager reads `ENV:Sys/Wireless.prefs`, which the Startup-Sequence
copies from `ENVARC:Sys/Wireless.prefs` at boot. On the SD desktop
`ENVARC:` is `SYS:Prefs/Env-Archive` on the card. The file has the
wpa_supplicant format, one block per network:

```
network={
    ssid="My network"
    psk="my passphrase"
}
```

Give the passphrase in quotes, as above. The same block works for WPA2,
WPA3 and mixed WPA2/WPA3 networks: WirelessManager uses SAE where the
network offers it and PSK otherwise. Several blocks are allowed; a
block with a higher `priority=` value is preferred. Write the file to
`ENVARC:Sys/Wireless.prefs` and reboot, or copy it to `ENV:Sys/` and run
`Run >NIL: C:WirelessManager DEVS:Networks/esphosted.device NOGUI`.
Without the file WirelessManager reports that it cannot read its
configuration and ends, so a board without a network starts as before.

The file holds the passphrase in plain text, as on any AROS system. The
device does not log it.

## Limits

- For WPA2 WirelessManager hands the device the PMK, for a passphrase (8
  to 63 printable characters) and for a 64-digit hexadecimal `psk` alike.
  SAE needs the passphrase. Without the key material the device refuses
  the association, and the serial console shows `A WPA network needs its
  PMK` or `An SAE network needs its password`.
- On a WPA2/WPA3 transition access point the C6 picks SAE itself and uses
  the configured password as the SAE password (ESP-IDF's
  `wifi-security.rst` and `esp_wpa3.c`). A network configured with only a
  hexadecimal `psk` has no SAE password, so WirelessManager offers PSK, and
  the device cannot join such an access point. With a passphrase
  WirelessManager uses SAE there.
- WPA2-Personal and WPA3-Personal with CCMP for both the pairwise and the
  group cipher, and open networks. WPA, TKIP, WPA3-Enterprise and
  WPA-Enterprise networks are refused.
