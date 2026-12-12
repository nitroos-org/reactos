/*
 * PROJECT:     ReactOS Appx deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Publisher of a manifest against the Subject of the signing certificate
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _APPXSVC_PUBLISHER_H
#define _APPXSVC_PUBLISHER_H

#include <windef.h>
#include <wincrypt.h>

/* The manifest's Publisher is an X.500 string; the signer's Subject is a DER name. They name the same publisher when, attribute by
 * attribute, the OIDs are equal and the decoded values are equal code unit for code unit (case sensitive, with explicit lengths,
 * so an embedded NUL or a longer value never matches a shorter one), and the attributes are the same ones in the same order. The
 * string lists the attributes in the REVERSE of the encoded order of the DER name, the way CertNameToStr writes a name with
 * CERT_NAME_STR_REVERSE_FLAG and the certificate tools show it (CN first); the encoded order itself and any other permutation do
 * not match, so two different subjects never compare equal. Measured on Windows (AddPackage with an own certificate encoded C, O,
 * CN): "CN=..., O=..., C=..." installs and the other direction is refused. A certificate encoded CN first is being measured; if it
 * flips the direction, this is the one line to change (the rows follow it).
 * What is NOT compared: the ASN.1 string type of a value (UTF8String, PrintableString, BMPString ... carry the same text) and the
 * case of the key names in the string. A value that is not a character string (octet string, encoded blob), a name with a
 * multi-valued RDN, or no attribute at all never matches. The string is parsed by CertStrToNameW. */
/* 1: the string is the reverse of the encoded order; 0: it is the encoded order. The one place that fixes the direction. */
#define APPX_PUBLISHER_STRING_IS_REVERSE 1

BOOL appx_publisher_matches(PCWSTR publisher, const CERT_NAME_BLOB *subject);

#endif
