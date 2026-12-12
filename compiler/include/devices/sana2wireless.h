#ifndef DEVICES_SANA2WIRELESS_H
#define DEVICES_SANA2WIRELESS_H

/*
    Copyright (C) 2011-2013 Neil Cafferkey
    $Id$

    Desc: Definitions for SANA-II wireless devices
    Lang: english
*/

#include <exec/types.h>
#include <utility/tagitem.h>


/* Constants */
/* ========= */

/* Tags to get and set information */

#define S2INFO_SSID           (TAG_USER + 0)
#define S2INFO_BSSID          (TAG_USER + 1)
#define S2INFO_AuthTypes      (TAG_USER + 2)
#define S2INFO_AssocID        (TAG_USER + 3)
#define S2INFO_Encryption     (TAG_USER + 4)
#define S2INFO_PortType       (TAG_USER + 5)
#define S2INFO_BeaconInterval (TAG_USER + 6)
#define S2INFO_Channel        (TAG_USER + 7)
#define S2INFO_Signal         (TAG_USER + 8)
#define S2INFO_Noise          (TAG_USER + 9)
#define S2INFO_Capabilities   (TAG_USER + 10)
#define S2INFO_InfoElements   (TAG_USER + 11)
#define S2INFO_WPAInfo        (TAG_USER + 12)
#define S2INFO_Band           (TAG_USER + 13)
#define S2INFO_DefaultKeyNo   (TAG_USER + 14)
#define S2INFO_Passphrase     (TAG_USER + 15)  /* passphrase (driver-side 4-way), SAE password */
#define S2INFO_Disassociate   (TAG_USER + 16)  /* S2_SETOPTIONS: leave the network */
#define S2INFO_PMK            (TAG_USER + 17)  /* 32-byte PMK (S2WCAPF_4WAY_HANDSHAKE_STA_PSK) */

/* Wireless Commands */

#define S2_GETSIGNALQUALITY 0xc010
#define S2_GETNETWORKS      0xc011
#define S2_SETOPTIONS       0xc012
/* S2_SETKEY: ios2_WireError = key index, ios2_PacketType = S2ENC_*,
 * ios2_Data/ios2_DataLength = the key, ios2_StatData = RX sequence counter,
 * ios2_DstAddr = the peer this key is for (all-zero or multicast = group key) */
#define S2_SETKEY           0xc013
#define S2_GETNETWORKINFO   0xc014
#define S2_READMGMT         0xc015
#define S2_WRITEMGMT        0xc016
#define S2_GETRADIOBANDS    0xc017
#define S2_GETCRYPTTYPES    0xc018
/* S2_GETWIRELESSCAPS: ios2_StatData points to a ULONG that the device sets
 * to its S2WCAPF_* flags. A device that does not know the command has none
 * of them. */
#define S2_GETWIRELESSCAPS  0xc019

/* Encryption types */

#define S2ENC_NONE 0
#define S2ENC_WEP  1
#define S2ENC_TKIP 2
#define S2ENC_CCMP 3

/* Radio modes */

#define S2BAND_A 0
#define S2BAND_B 1
#define S2BAND_G 2
#define S2BAND_N 3

/* Wireless capability flags (S2_GETWIRELESSCAPS)
 *
 * The flags follow the extended features of Linux nl80211; further ones
 * may follow the same way, for example for the 802.1X handshake, for AP
 * mode or for SAE that the host runs through the device. For a device
 * that has one of them, S2EVENT_CONNECT means that the port is authorized
 * and open for data, as NL80211_CMD_PORT_AUTHORIZED does, and the device
 * may refuse S2_SETOPTIONS when the key material it needs is missing. */

/* The device runs the WPA/WPA2-PSK 4-way handshake in station mode
 * (NL80211_EXT_FEATURE_4WAY_HANDSHAKE_STA_PSK). It takes the PMK as
 * S2INFO_PMK with S2_SETOPTIONS, as nl80211 passes NL80211_ATTR_PMK. */
#define S2WCAPF_4WAY_HANDSHAKE_STA_PSK (1 << 0)
/* The device runs SAE (WPA3-Personal) authentication in station mode,
 * and the 4-way handshake after it with management frame protection
 * (NL80211_EXT_FEATURE_SAE_OFFLOAD). When S2INFO_WPAInfo names the SAE
 * key management suite, it takes the SAE password as S2INFO_Passphrase
 * with S2_SETOPTIONS, as nl80211 passes NL80211_ATTR_SAE_PASSWORD. */
#define S2WCAPF_SAE_OFFLOAD_STA (1 << 1)

/* Network topologies */

#define S2PORT_MANAGED 7
#define S2PORT_ADHOC   8


/* Structures */
/* ========== */

/* Structure for returning signal quality */

struct Sana2SignalQuality
{
   LONG SignalLevel;   /* signal level in dBm */
   LONG NoiseLevel;   /* noise level in dBm */
};

#endif
