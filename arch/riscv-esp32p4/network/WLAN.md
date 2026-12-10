# WLAN on the Guition JC1060P470C (V2)

The board's ESP32-C6 runs the WLAN station; AROS reaches it over SDIO with
ESP-Hosted. `esphosted.device` is the SANA-II device for it and is part of
the kernel package. WirelessManager selects the network, and the C6 runs the
WPA2 4-way handshake: the device says so with `S2_GETWIRELESSCAPS`
(`S2WCAPF_4WAY_HANDSHAKE_STA_PSK`, after nl80211's
`NL80211_EXT_FEATURE_4WAY_HANDSHAKE_STA_PSK`), so WirelessManager hands it
the 32-byte PMK as `S2INFO_PMK` with `S2_SETOPTIONS` and treats the link as
up when the device reports `S2EVENT_CONNECT`. The device gives the C6 the
PMK as 64 hex digits, so the C6 does not derive it again. The C6 reports
the station connected only after the handshake.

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

Give the passphrase in quotes, as above. Several blocks are allowed; a
block with a higher `priority=` value is preferred. Write the file to
`ENVARC:Sys/Wireless.prefs` and reboot, or copy it to `ENV:Sys/` and run
`Run >NIL: C:WirelessManager DEVS:Networks/esphosted.device NOGUI`.
Without the file WirelessManager reports that it cannot read its
configuration and ends, so a board without a network starts as before.

The file holds the passphrase in plain text, as on any AROS system. The
device does not log it.

## Limits

- WirelessManager hands the device the PMK for a passphrase (8 to 63
  printable characters) and for a 64-digit hexadecimal `psk` alike.
  Without one the device refuses the association, and the serial console
  shows `A WPA network needs its PMK`.
- On a WPA2/WPA3 transition access point the C6 picks SAE itself and uses
  the configured password as the SAE password (ESP-IDF's
  `wifi-security.rst` and `esp_wpa3.c`). A PMK is no SAE password, so the
  device cannot join such an access point with the PMK.
- WPA2-Personal with CCMP for both the pairwise and the group cipher, and
  open networks. WPA, TKIP and WPA-Enterprise networks are refused.
- WirelessManager (wpa_supplicant 0.6) has no SAE, so it does not select a
  WPA3-only network. A WPA2/WPA3 transition network works: WirelessManager
  selects it as WPA2, and the C6 may still negotiate SAE with it.
