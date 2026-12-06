#!/usr/bin/env python3
"""Print a wpa_supplicant seed (country and one network) for the softphone image.

The password is turned into the derived 256-bit key, so the seed does not hold
the password itself. Reads WIFI_SSID, WIFI_PSK and WIFI_COUNTRY from the
environment (not from the command line, where others could see them).
Used by flash-sd.sh and provision-wifi.sh.
"""
import hashlib
import os
import sys

ssid = os.environ["WIFI_SSID"].encode()
psk = os.environ["WIFI_PSK"]
country = os.environ.get("WIFI_COUNTRY", "IN")

if not 1 <= len(ssid) <= 32:
    sys.exit("the network name must be 1 to 32 bytes")
if not 8 <= len(psk) <= 63 or any(ord(c) < 32 or ord(c) > 126 for c in psk):
    sys.exit("the password must be 8 to 63 printable ASCII characters")
if len(country) != 2 or not country.isupper() or not country.isalpha():
    sys.exit("the country must be two capital letters, e.g. IN")

key = hashlib.pbkdf2_hmac("sha1", psk.encode(), ssid, 4096, 32).hex()
print("country=" + country)
print("network={")
print("    ssid=" + ssid.hex())
print("    psk=" + key)
print("    key_mgmt=WPA-PSK")
print("}")
