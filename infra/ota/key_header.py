#!/usr/bin/env python3
"""key_header.py PUBLIC_KEY.pem OUT.h: the key that firmware updates must be signed with, for ota_update.c.
SPDX-License-Identifier: MIT"""
import base64
import re
import sys

ED25519 = bytes.fromhex("302a300506032b6570032100")     # what comes before an Ed25519 key

pem = re.fullmatch(r"\s*-----BEGIN PUBLIC KEY-----([A-Za-z0-9+/=\s]+)-----END PUBLIC KEY-----\s*", open(sys.argv[1]).read())
der = base64.b64decode(pem.group(1)) if pem else b""
if len(der) != len(ED25519) + 32 or not der.startswith(ED25519):
    sys.exit("%s is not an Ed25519 public key (openssl pkey -in PRIVATE.pem -pubout makes one)" % sys.argv[1])
with open(sys.argv[2], "w") as f:
    f.write("#define OTA_KEY { %s }\n" % ", ".join("0x%02x" % b for b in der[len(ED25519):]))
