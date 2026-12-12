/*
 * PROJECT:     ReactOS Appx deployment service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Publisher of a manifest against the Subject of the signing certificate
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#include <string.h>

#include "publisher.h"

#define MAX_RDNS 64

/* One attribute of a name, as pointers into the DER: the content of the OID and the whole value (tag, length, content) */
struct attr
{
    const BYTE *oid, *value;
    DWORD oid_len, value_len;
};

/* A tag, the length of its header and the length of its content; the length must be definite and in the shortest form. */
static BOOL read_tlv(const BYTE *p, DWORD size, BYTE *tag, DWORD *header, DWORD *length)
{
    DWORD k, i, len;

    if (size < 2 || (p[0] & 0x1f) == 0x1f) return FALSE;
    *tag = p[0];
    if (p[1] < 0x80) { *header = 2; *length = p[1]; }
    else
    {
        k = p[1] & 0x7f;
        if (!k || k > 3 || size < 2 + k) return FALSE;
        for (len = 0, i = 0; i < k; i++) len = (len << 8) | p[2 + i];
        if (len < 0x80 || (k > 1 && !p[2])) return FALSE;
        *header = 2 + k;
        *length = len;
    }
    return *length <= size - *header;
}

/* Name ::= SEQUENCE OF RDN; RDN ::= SET OF SEQUENCE { OID, value }: only names with exactly one attribute in every RDN, at most MAX_RDNS */
static BOOL parse_name(const CERT_NAME_BLOB *name, struct attr *out, DWORD *count)
{
    const BYTE *p = name->pbData, *end;
    DWORD header, length, n = 0, size = name->cbData;
    BYTE tag;

    *count = 0;
    if (!p || !read_tlv(p, size, &tag, &header, &length) || tag != 0x30 || header + length != size) return FALSE;
    p += header;
    end = p + length;
    while (p < end)
    {
        const BYTE *set, *seq;
        DWORD set_len, seq_len;

        if (n == MAX_RDNS) return FALSE;
        if (!read_tlv(p, end - p, &tag, &header, &set_len) || tag != 0x31) return FALSE;
        set = p + header;
        p = set + set_len;
        if (!read_tlv(set, set_len, &tag, &header, &seq_len) || tag != 0x30 || header + seq_len != set_len) return FALSE;     /* one attribute */
        seq = set + header;
        if (!read_tlv(seq, seq_len, &tag, &header, &length) || tag != 0x06 || !length) return FALSE;
        out[n].oid = seq + header;
        out[n].oid_len = length;
        seq += header + length;
        seq_len -= header + length;
        if (!read_tlv(seq, seq_len, &tag, &header, &length) || header + length != seq_len) return FALSE;
        out[n].value = seq;
        out[n].value_len = seq_len;
        n++;
    }
    *count = n;
    return n != 0;
}

/* The value as UTF-16 with an explicit length. Only the string types that a certificate name uses: Numeric, Printable, IA5, Visible and
 * Teletex (7-bit only), UTF8 (strict: no overlong form, no surrogate, nothing above U+10FFFF) and BMP. Anything else fails, so the
 * name then does not match. Free the result with HeapFree. */
static BOOL value_text(const BYTE *value, DWORD value_len, WCHAR **text, DWORD *count)
{
    const BYTE *p;
    DWORD header, length, i, n = 0;
    WCHAR *out;
    BYTE tag;

    *text = NULL;
    *count = 0;
    if (!read_tlv(value, value_len, &tag, &header, &length) || header + length != value_len) return FALSE;
    p = value + header;
    out = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
    if (!out) return FALSE;
    switch (tag)
    {
    case 0x12: case 0x13: case 0x14: case 0x16: case 0x1a:     /* Numeric, Printable, Teletex, IA5, Visible */
        for (i = 0; i < length; i++)
        {
            if (p[i] >= 0x80) goto bad;
            out[n++] = p[i];
        }
        break;
    case 0x1e:                                                  /* BMP */
        if (length & 1) goto bad;
        for (i = 0; i < length; i += 2) out[n++] = (WCHAR)((p[i] << 8) | p[i + 1]);
        break;
    case 0x0c:                                                  /* UTF8 */
        for (i = 0; i < length;)
        {
            DWORD c = p[i], extra, min;

            if (c < 0x80) { out[n++] = (WCHAR)c; i++; continue; }
            if (c >= 0xc2 && c < 0xe0) { extra = 1; c &= 0x1f; min = 0x80; }
            else if (c >= 0xe0 && c < 0xf0) { extra = 2; c &= 0x0f; min = 0x800; }
            else if (c >= 0xf0 && c < 0xf5) { extra = 3; c &= 0x07; min = 0x10000; }
            else goto bad;
            if (extra >= length - i) goto bad;
            while (extra--)
            {
                i++;
                if ((p[i] & 0xc0) != 0x80) goto bad;
                c = (c << 6) | (p[i] & 0x3f);
            }
            i++;
            if (c < min || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) goto bad;
            if (c >= 0x10000)
            {
                c -= 0x10000;
                out[n++] = (WCHAR)(0xd800 | (c >> 10));
                out[n++] = (WCHAR)(0xdc00 | (c & 0x3ff));
            }
            else out[n++] = (WCHAR)c;
        }
        break;
    default:
        goto bad;
    }
    *text = out;
    *count = n;
    return TRUE;
bad:
    HeapFree(GetProcessHeap(), 0, out);
    return FALSE;
}

static BOOL attr_equal(const struct attr *a, const struct attr *b)
{
    WCHAR *ta, *tb;
    DWORD na, nb;
    BOOL equal = FALSE;

    if (a->oid_len != b->oid_len || memcmp(a->oid, b->oid, a->oid_len)) return FALSE;
    if (value_text(a->value, a->value_len, &ta, &na))
    {
        if (value_text(b->value, b->value_len, &tb, &nb))
        {
            equal = na == nb && !memcmp(ta, tb, na * sizeof(WCHAR));
            HeapFree(GetProcessHeap(), 0, tb);
        }
        HeapFree(GetProcessHeap(), 0, ta);
    }
    return equal;
}

/* The direction of the string is fixed in ONE place, APPX_PUBLISHER_STRING_IS_REVERSE in publisher.h (the rows use it too). */

/* P (the string) against S (the subject), P's RDN i with S's RDN i, or with S's RDN count-1-i when REVERSE */
static BOOL names_equal(const struct attr *p, const struct attr *s, DWORD count, BOOL reverse)
{
    DWORD i;

    for (i = 0; i < count; i++)
        if (!attr_equal(&p[i], &s[reverse ? count - 1 - i : i])) return FALSE;
    return TRUE;
}

BOOL appx_publisher_matches(PCWSTR publisher, const CERT_NAME_BLOB *subject)
{
    CERT_NAME_BLOB parsed = { 0 };
    struct attr p[MAX_RDNS], s[MAX_RDNS];
    DWORD np = 0, ns = 0;
    BOOL match = FALSE;

    if (!publisher || !*publisher || !subject || !subject->cbData) return FALSE;
    if (!CertStrToNameW(X509_ASN_ENCODING, publisher, CERT_X500_NAME_STR, NULL, NULL, &parsed.cbData, NULL)) return FALSE;
    parsed.pbData = HeapAlloc(GetProcessHeap(), 0, parsed.cbData);
    if (!parsed.pbData) return FALSE;
    if (CertStrToNameW(X509_ASN_ENCODING, publisher, CERT_X500_NAME_STR, NULL, parsed.pbData, &parsed.cbData, NULL) &&
        parse_name(&parsed, p, &np) && parse_name(subject, s, &ns) && np == ns)
        match = names_equal(p, s, np, APPX_PUBLISHER_STRING_IS_REVERSE);
    HeapFree(GetProcessHeap(), 0, parsed.pbData);
    return match;
}
