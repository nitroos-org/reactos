/*
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Messages Windows refuses to carry from one process to another
 * COPYRIGHT:        See COPYING in the top level directory
 *
 * The tables below were measured, one message number at a time, on Windows 10 22H2 (build 19045) with a
 * black-box probe of our own (wParam 0, lParam 0, sender and receiver in different processes of the same user
 * and desktop; the result was identical for every pair of integrity levels). Each entry is a range of message
 * numbers the sender is refused, with the error SetLastError() shows. Messages not listed are not changed.
 * XE_SILENT entries are messages Windows swallows without any error (the call returns FALSE, or TRUE for a few
 * posts, and the receiver never sees the message) when wParam and lParam are both 0, as measured; with other
 * parameters nothing is changed, because nothing else was measured.
 * Only user-initiated calls (NtUserPostMessage, NtUserPostThreadMessage, NtUserMessageCall) are checked;
 * messages win32k sends on its own never pass through here.
 */

#include <win32k.h>
#include "xprocmsg.h"

typedef struct _XPROC_RANGE
{
    USHORT Lo;
    USHORT Hi;
    USHORT Error;   /* an error code, or XE_SILENT */
    USHORT Ret;     /* XE_SILENT only: the result of the call (0 or 1) */
} XPROC_RANGE;

#define XE_DENIED    ERROR_ACCESS_DENIED
#define XE_PARAM     ERROR_INVALID_PARAMETER
#define XE_ADDRESS   ERROR_INVALID_ADDRESS
#define XE_1002      ERROR_INVALID_MESSAGE
#define XE_SYNCONLY  ERROR_MESSAGE_SYNC_ONLY
#define XE_SILENT    0xFFFF

/* The scans covered 0x0 - 0x43f */
#define XPROC_SCAN_LIMIT 0x440

static const XPROC_RANGE PostTab[] =
{
    { 0x001, 0x001, XE_SYNCONLY, 0 },
    { 0x00c, 0x00e, XE_SYNCONLY, 0 },
    { 0x014, 0x014, XE_SYNCONLY, 0 },
    { 0x01a, 0x01b, XE_SYNCONLY, 0 },
    { 0x024, 0x024, XE_SYNCONLY, 0 },
    { 0x027, 0x027, XE_SYNCONLY, 0 },
    { 0x02b, 0x02d, XE_SYNCONLY, 0 },
    { 0x031, 0x031, XE_SYNCONLY, 0 },
    { 0x038, 0x039, XE_SYNCONLY, 0 },
    { 0x03c, 0x03c, XE_SYNCONLY, 0 },
    { 0x046, 0x047, XE_SYNCONLY, 0 },
    { 0x04e, 0x04e, XE_DENIED, 0 },
    { 0x053, 0x053, XE_SYNCONLY, 0 },
    { 0x059, 0x05a, XE_SYNCONLY, 0 },
    { 0x070, 0x070, XE_SYNCONLY, 0 },
    { 0x07c, 0x07d, XE_SYNCONLY, 0 },
    { 0x081, 0x081, XE_SYNCONLY, 0 },
    { 0x083, 0x083, XE_SYNCONLY, 0 },
    { 0x085, 0x085, XE_SYNCONLY, 0 },
    { 0x087, 0x087, XE_SYNCONLY, 0 },
    { 0x08b, 0x08c, XE_SYNCONLY, 0 },
    { 0x090, 0x095, XE_SYNCONLY, 0 },
    { 0x0b0, 0x0b0, XE_SYNCONLY, 0 },
    { 0x0b2, 0x0b4, XE_SYNCONLY, 0 },
    { 0x0c2, 0x0c2, XE_SYNCONLY, 0 },
    { 0x0c4, 0x0c4, XE_SYNCONLY, 0 },
    { 0x0cb, 0x0cb, XE_SYNCONLY, 0 },
    { 0x0e3, 0x0e3, XE_SYNCONLY, 0 },
    { 0x0e9, 0x0eb, XE_SYNCONLY, 0 },
    { 0x108, 0x108, XE_SYNCONLY, 0 },
    { 0x10a, 0x10a, XE_SYNCONLY, 0 },
    { 0x110, 0x110, XE_SYNCONLY, 0 },
    { 0x119, 0x119, XE_PARAM, 0 },
    { 0x11a, 0x11a, XE_SYNCONLY, 0 },
    { 0x11b, 0x11b, XE_1002, 0 },
    { 0x11c, 0x11c, XE_SYNCONLY, 0 },
    { 0x124, 0x124, XE_SYNCONLY, 0 },
    { 0x132, 0x138, XE_SYNCONLY, 0 },
    { 0x140, 0x140, XE_SYNCONLY, 0 },
    { 0x143, 0x143, XE_SYNCONLY, 0 },
    { 0x148, 0x14a, XE_SYNCONLY, 0 },
    { 0x14c, 0x14d, XE_SYNCONLY, 0 },
    { 0x152, 0x152, XE_SYNCONLY, 0 },
    { 0x158, 0x158, XE_SYNCONLY, 0 },
    { 0x164, 0x164, XE_SYNCONLY, 0 },
    { 0x180, 0x181, XE_SYNCONLY, 0 },
    { 0x189, 0x18a, XE_SYNCONLY, 0 },
    { 0x18c, 0x18c, XE_SYNCONLY, 0 },
    { 0x18f, 0x18f, XE_SYNCONLY, 0 },
    { 0x191, 0x192, XE_SYNCONLY, 0 },
    { 0x196, 0x196, XE_SYNCONLY, 0 },
    { 0x198, 0x198, XE_SYNCONLY, 0 },
    { 0x1a2, 0x1a2, XE_SYNCONLY, 0 },
    { 0x1aa, 0x1ad, XE_SYNCONLY, 0 },
    { 0x1b2, 0x1b2, XE_SYNCONLY, 0 },
    { 0x1eb, 0x1eb, XE_SYNCONLY, 0 },
    { 0x210, 0x210, XE_SYNCONLY, 0 },
    { 0x213, 0x214, XE_SYNCONLY, 0 },
    { 0x216, 0x216, XE_SYNCONLY, 0 },
    { 0x220, 0x220, XE_SYNCONLY, 0 },
    { 0x229, 0x22b, XE_SYNCONLY, 0 },
    { 0x22d, 0x22f, XE_SYNCONLY, 0 },
    { 0x23b, 0x23c, XE_SILENT, 1 },
    { 0x240, 0x240, XE_PARAM, 0 },
    { 0x241, 0x24c, XE_1002, 0 },
    { 0x24d, 0x24d, XE_SYNCONLY, 0 },
    { 0x24e, 0x257, XE_1002, 0 },
    { 0x281, 0x281, XE_SYNCONLY, 0 },
    { 0x283, 0x283, XE_SYNCONLY, 0 },
    { 0x288, 0x288, XE_SYNCONLY, 0 },
    { 0x2cd, 0x2cd, XE_SILENT, 0 },
    { 0x2e0, 0x2e5, XE_SYNCONLY, 0 },
    { 0x2ed, 0x2ee, XE_DENIED, 0 },
    { 0x2fa, 0x2fa, XE_SYNCONLY, 0 },
    { 0x2fb, 0x2fc, XE_DENIED, 0 },
    { 0x309, 0x309, XE_SYNCONLY, 0 },
    { 0x30b, 0x30c, XE_SYNCONLY, 0 },
    { 0x314, 0x314, XE_SYNCONLY, 0 },
    { 0x32c, 0x32c, XE_SYNCONLY, 0 },
    { 0x32d, 0x32f, XE_DENIED, 0 },
    { 0x33f, 0x33f, XE_SYNCONLY, 0 },
    { 0x341, 0x341, XE_SYNCONLY, 0 },
    { 0x342, 0x343, XE_DENIED, 0 },
    { 0x348, 0x349, XE_DENIED, 0 },
};

static const XPROC_RANGE SendTab[] =
{
    { 0x001, 0x001, XE_DENIED, 0 },
    { 0x01b, 0x01b, XE_SILENT, 0 },
    { 0x024, 0x024, XE_SILENT, 0 },
    { 0x02b, 0x02d, XE_SILENT, 0 },
    { 0x038, 0x03a, XE_SILENT, 0 },
    { 0x03c, 0x03c, XE_SILENT, 0 },
    { 0x04e, 0x04e, XE_DENIED, 0 },
    { 0x053, 0x053, XE_SILENT, 0 },
    { 0x05a, 0x05a, XE_SILENT, 0 },
    { 0x070, 0x070, XE_SILENT, 0 },
    { 0x07c, 0x07d, XE_SILENT, 0 },
    { 0x081, 0x081, XE_SILENT, 0 },
    { 0x08b, 0x08c, XE_SILENT, 0 },
    { 0x091, 0x095, XE_SILENT, 0 },
    { 0x0b3, 0x0b4, XE_SILENT, 0 },
    { 0x0c4, 0x0c4, XE_SILENT, 0 },
    { 0x0e9, 0x0eb, XE_SILENT, 0 },
    { 0x110, 0x110, XE_DENIED, 0 },
    { 0x119, 0x119, XE_PARAM, 0 },
    { 0x11a, 0x11a, XE_ADDRESS, 0 },
    { 0x11b, 0x11b, XE_SILENT, 0 },
    { 0x11c, 0x11c, XE_DENIED, 0 },
    { 0x124, 0x124, XE_SILENT, 0 },
    { 0x143, 0x143, XE_SILENT, 0 },
    { 0x145, 0x145, XE_SILENT, 0 },
    { 0x14a, 0x14a, XE_SILENT, 0 },
    { 0x14c, 0x14d, XE_SILENT, 0 },
    { 0x158, 0x158, XE_SILENT, 0 },
    { 0x164, 0x164, XE_SILENT, 0 },
    { 0x180, 0x181, XE_SILENT, 0 },
    { 0x18c, 0x18d, XE_SILENT, 0 },
    { 0x18f, 0x18f, XE_SILENT, 0 },
    { 0x196, 0x196, XE_SILENT, 0 },
    { 0x1a2, 0x1a2, XE_SILENT, 0 },
    { 0x213, 0x214, XE_SILENT, 0 },
    { 0x216, 0x216, XE_SILENT, 0 },
    { 0x220, 0x220, XE_SILENT, 0 },
    { 0x22a, 0x22b, XE_SILENT, 0 },
    { 0x22d, 0x22f, XE_SILENT, 0 },
    { 0x238, 0x23d, XE_SILENT, 0 },
    { 0x240, 0x240, XE_PARAM, 0 },
    { 0x241, 0x24a, XE_SILENT, 0 },
    { 0x24b, 0x24b, XE_PARAM, 0 },
    { 0x24c, 0x24c, XE_SILENT, 0 },
    { 0x24d, 0x24d, XE_ADDRESS, 0 },
    { 0x24e, 0x257, XE_SILENT, 0 },
    { 0x2c8, 0x2c9, XE_SILENT, 0 },
    { 0x2cd, 0x2cd, XE_SILENT, 0 },
    { 0x2e0, 0x2e0, XE_SILENT, 0 },
    { 0x2e4, 0x2e4, XE_SILENT, 0 },
    { 0x2fb, 0x2fc, XE_SILENT, 0 },
    { 0x30c, 0x30c, XE_PARAM, 0 },
    { 0x314, 0x314, XE_SILENT, 0 },
    { 0x324, 0x325, XE_SILENT, 0 },
    { 0x329, 0x329, XE_SILENT, 0 },
    { 0x32c, 0x32c, XE_DENIED, 0 },
    { 0x32d, 0x32f, XE_SILENT, 0 },
    { 0x33f, 0x33f, XE_SILENT, 0 },
    { 0x341, 0x342, XE_DENIED, 0 },
    { 0x343, 0x343, XE_SILENT, 0 },
    { 0x3e1, 0x3e3, XE_SILENT, 0 },
    { 0x3e5, 0x3e8, XE_SILENT, 0 },
};

static const XPROC_RANGE NotifyTab[] =
{
    { 0x001, 0x001, XE_SYNCONLY, 0 },
    { 0x00c, 0x00e, XE_SYNCONLY, 0 },
    { 0x014, 0x014, XE_SYNCONLY, 0 },
    { 0x01a, 0x01b, XE_SYNCONLY, 0 },
    { 0x024, 0x024, XE_SILENT, 0 },
    { 0x027, 0x027, XE_SYNCONLY, 0 },
    { 0x02b, 0x02d, XE_SILENT, 0 },
    { 0x031, 0x031, XE_SYNCONLY, 0 },
    { 0x038, 0x03a, XE_SILENT, 0 },
    { 0x03c, 0x03c, XE_SILENT, 0 },
    { 0x04e, 0x04e, XE_DENIED, 0 },
    { 0x053, 0x053, XE_SILENT, 0 },
    { 0x059, 0x059, XE_SYNCONLY, 0 },
    { 0x05a, 0x05a, XE_SILENT, 0 },
    { 0x070, 0x070, XE_SILENT, 0 },
    { 0x07c, 0x07d, XE_SILENT, 0 },
    { 0x081, 0x081, XE_SILENT, 0 },
    { 0x085, 0x085, XE_SYNCONLY, 0 },
    { 0x087, 0x087, XE_SYNCONLY, 0 },
    { 0x08b, 0x08c, XE_SILENT, 0 },
    { 0x090, 0x090, XE_SYNCONLY, 0 },
    { 0x091, 0x095, XE_SILENT, 0 },
    { 0x0b0, 0x0b0, XE_SYNCONLY, 0 },
    { 0x0b2, 0x0b2, XE_SYNCONLY, 0 },
    { 0x0b3, 0x0b4, XE_SILENT, 0 },
    { 0x0c2, 0x0c2, XE_SYNCONLY, 0 },
    { 0x0c4, 0x0c4, XE_SILENT, 0 },
    { 0x0cb, 0x0cb, XE_SYNCONLY, 0 },
    { 0x0e3, 0x0e3, XE_SYNCONLY, 0 },
    { 0x0e9, 0x0eb, XE_SILENT, 0 },
    { 0x108, 0x108, XE_SYNCONLY, 0 },
    { 0x10a, 0x10a, XE_SYNCONLY, 0 },
    { 0x110, 0x110, XE_SYNCONLY, 0 },
    { 0x119, 0x119, XE_PARAM, 0 },
    { 0x11a, 0x11a, XE_ADDRESS, 0 },
    { 0x11b, 0x11b, XE_SILENT, 0 },
    { 0x11c, 0x11c, XE_DENIED, 0 },
    { 0x124, 0x124, XE_SILENT, 0 },
    { 0x132, 0x138, XE_SYNCONLY, 0 },
    { 0x140, 0x140, XE_SYNCONLY, 0 },
    { 0x143, 0x143, XE_SYNCONLY, 0 },
    { 0x145, 0x145, XE_SILENT, 0 },
    { 0x149, 0x14a, XE_SYNCONLY, 0 },
    { 0x14c, 0x14d, XE_SYNCONLY, 0 },
    { 0x152, 0x152, XE_SYNCONLY, 0 },
    { 0x158, 0x158, XE_SYNCONLY, 0 },
    { 0x164, 0x164, XE_SILENT, 0 },
    { 0x180, 0x181, XE_SYNCONLY, 0 },
    { 0x18a, 0x18a, XE_SYNCONLY, 0 },
    { 0x18c, 0x18c, XE_SYNCONLY, 0 },
    { 0x18d, 0x18d, XE_SILENT, 0 },
    { 0x18f, 0x18f, XE_SYNCONLY, 0 },
    { 0x191, 0x192, XE_SYNCONLY, 0 },
    { 0x196, 0x196, XE_SYNCONLY, 0 },
    { 0x1a2, 0x1a2, XE_SYNCONLY, 0 },
    { 0x1aa, 0x1ad, XE_SYNCONLY, 0 },
    { 0x1b2, 0x1b2, XE_SYNCONLY, 0 },
    { 0x1eb, 0x1eb, XE_SYNCONLY, 0 },
    { 0x210, 0x210, XE_SYNCONLY, 0 },
    { 0x213, 0x214, XE_SILENT, 0 },
    { 0x216, 0x216, XE_SILENT, 0 },
    { 0x220, 0x220, XE_SILENT, 0 },
    { 0x229, 0x229, XE_SYNCONLY, 0 },
    { 0x22a, 0x22b, XE_SILENT, 0 },
    { 0x22d, 0x22f, XE_SILENT, 0 },
    { 0x238, 0x23d, XE_SILENT, 0 },
    { 0x240, 0x240, XE_PARAM, 0 },
    { 0x241, 0x24a, XE_SILENT, 0 },
    { 0x24b, 0x24b, XE_PARAM, 0 },
    { 0x24c, 0x24c, XE_SILENT, 0 },
    { 0x24d, 0x24d, XE_ADDRESS, 0 },
    { 0x24e, 0x257, XE_SILENT, 0 },
    { 0x281, 0x281, XE_SYNCONLY, 0 },
    { 0x283, 0x283, XE_SYNCONLY, 0 },
    { 0x288, 0x288, XE_SYNCONLY, 0 },
    { 0x2c8, 0x2c9, XE_SILENT, 0 },
    { 0x2cd, 0x2cd, XE_SILENT, 0 },
    { 0x2e0, 0x2e0, XE_SILENT, 0 },
    { 0x2e1, 0x2e3, XE_SYNCONLY, 0 },
    { 0x2e4, 0x2e4, XE_SILENT, 0 },
    { 0x2e5, 0x2e5, XE_SYNCONLY, 0 },
    { 0x2fa, 0x2fa, XE_SYNCONLY, 0 },
    { 0x2fb, 0x2fc, XE_SILENT, 0 },
    { 0x30c, 0x30c, XE_PARAM, 0 },
    { 0x314, 0x314, XE_SILENT, 0 },
    { 0x324, 0x325, XE_SILENT, 0 },
    { 0x329, 0x329, XE_SILENT, 0 },
    { 0x32c, 0x32c, XE_DENIED, 0 },
    { 0x32d, 0x32f, XE_SILENT, 0 },
    { 0x33f, 0x33f, XE_SILENT, 0 },
    { 0x341, 0x342, XE_DENIED, 0 },
    { 0x343, 0x343, XE_SILENT, 0 },
    { 0x3e2, 0x3e3, XE_SILENT, 0 },
    { 0x3e5, 0x3e8, XE_SILENT, 0 },
};

static const XPROC_RANGE CallbackTab[] =
{
    { 0x001, 0x001, XE_SYNCONLY, 0 },
    { 0x00c, 0x00e, XE_SYNCONLY, 0 },
    { 0x014, 0x014, XE_SYNCONLY, 0 },
    { 0x01a, 0x01b, XE_SYNCONLY, 0 },
    { 0x024, 0x024, XE_SILENT, 0 },
    { 0x027, 0x027, XE_SYNCONLY, 0 },
    { 0x02b, 0x02d, XE_SILENT, 0 },
    { 0x031, 0x031, XE_SYNCONLY, 0 },
    { 0x038, 0x03a, XE_SILENT, 0 },
    { 0x03c, 0x03c, XE_SILENT, 0 },
    { 0x04e, 0x04e, XE_DENIED, 0 },
    { 0x053, 0x053, XE_SILENT, 0 },
    { 0x059, 0x059, XE_SYNCONLY, 0 },
    { 0x05a, 0x05a, XE_SILENT, 0 },
    { 0x070, 0x070, XE_SILENT, 0 },
    { 0x07c, 0x07d, XE_SILENT, 0 },
    { 0x081, 0x081, XE_SILENT, 0 },
    { 0x085, 0x085, XE_SYNCONLY, 0 },
    { 0x087, 0x087, XE_SYNCONLY, 0 },
    { 0x08b, 0x08c, XE_SILENT, 0 },
    { 0x090, 0x090, XE_SYNCONLY, 0 },
    { 0x091, 0x095, XE_SILENT, 0 },
    { 0x0b0, 0x0b0, XE_SYNCONLY, 0 },
    { 0x0b2, 0x0b2, XE_SYNCONLY, 0 },
    { 0x0b3, 0x0b4, XE_SILENT, 0 },
    { 0x0c2, 0x0c2, XE_SYNCONLY, 0 },
    { 0x0c4, 0x0c4, XE_SILENT, 0 },
    { 0x0cb, 0x0cb, XE_SYNCONLY, 0 },
    { 0x0e3, 0x0e3, XE_SYNCONLY, 0 },
    { 0x0e9, 0x0eb, XE_SILENT, 0 },
    { 0x108, 0x108, XE_SYNCONLY, 0 },
    { 0x10a, 0x10a, XE_SYNCONLY, 0 },
    { 0x110, 0x110, XE_SYNCONLY, 0 },
    { 0x119, 0x119, XE_PARAM, 0 },
    { 0x11a, 0x11a, XE_ADDRESS, 0 },
    { 0x11b, 0x11b, XE_SILENT, 0 },
    { 0x11c, 0x11c, XE_DENIED, 0 },
    { 0x124, 0x124, XE_SILENT, 0 },
    { 0x132, 0x138, XE_SYNCONLY, 0 },
    { 0x140, 0x140, XE_SYNCONLY, 0 },
    { 0x143, 0x143, XE_SYNCONLY, 0 },
    { 0x145, 0x145, XE_SILENT, 0 },
    { 0x149, 0x14a, XE_SYNCONLY, 0 },
    { 0x14c, 0x14d, XE_SYNCONLY, 0 },
    { 0x152, 0x152, XE_SYNCONLY, 0 },
    { 0x158, 0x158, XE_SYNCONLY, 0 },
    { 0x164, 0x164, XE_SILENT, 0 },
    { 0x180, 0x181, XE_SYNCONLY, 0 },
    { 0x18a, 0x18a, XE_SYNCONLY, 0 },
    { 0x18c, 0x18c, XE_SYNCONLY, 0 },
    { 0x18d, 0x18d, XE_SILENT, 0 },
    { 0x18f, 0x18f, XE_SYNCONLY, 0 },
    { 0x191, 0x192, XE_SYNCONLY, 0 },
    { 0x196, 0x196, XE_SYNCONLY, 0 },
    { 0x1a2, 0x1a2, XE_SYNCONLY, 0 },
    { 0x1aa, 0x1ad, XE_SYNCONLY, 0 },
    { 0x1b2, 0x1b2, XE_SYNCONLY, 0 },
    { 0x1eb, 0x1eb, XE_SYNCONLY, 0 },
    { 0x210, 0x210, XE_SYNCONLY, 0 },
    { 0x213, 0x214, XE_SILENT, 0 },
    { 0x216, 0x216, XE_SILENT, 0 },
    { 0x220, 0x220, XE_SILENT, 0 },
    { 0x229, 0x229, XE_SYNCONLY, 0 },
    { 0x22a, 0x22b, XE_SILENT, 0 },
    { 0x22d, 0x22f, XE_SILENT, 0 },
    { 0x238, 0x23d, XE_SILENT, 0 },
    { 0x240, 0x240, XE_PARAM, 0 },
    { 0x241, 0x24a, XE_SILENT, 0 },
    { 0x24b, 0x24b, XE_PARAM, 0 },
    { 0x24c, 0x24c, XE_SILENT, 0 },
    { 0x24d, 0x24d, XE_ADDRESS, 0 },
    { 0x24e, 0x257, XE_SILENT, 0 },
    { 0x281, 0x281, XE_SYNCONLY, 0 },
    { 0x283, 0x283, XE_SYNCONLY, 0 },
    { 0x288, 0x288, XE_SYNCONLY, 0 },
    { 0x2c8, 0x2c9, XE_SILENT, 0 },
    { 0x2cd, 0x2cd, XE_SILENT, 0 },
    { 0x2e0, 0x2e0, XE_SILENT, 0 },
    { 0x2e1, 0x2e3, XE_SYNCONLY, 0 },
    { 0x2e4, 0x2e4, XE_SILENT, 0 },
    { 0x2e5, 0x2e5, XE_SYNCONLY, 0 },
    { 0x2fa, 0x2fa, XE_SYNCONLY, 0 },
    { 0x2fb, 0x2fc, XE_SILENT, 0 },
    { 0x30c, 0x30c, XE_PARAM, 0 },
    { 0x314, 0x314, XE_SILENT, 0 },
    { 0x324, 0x325, XE_SILENT, 0 },
    { 0x329, 0x329, XE_SILENT, 0 },
    { 0x32c, 0x32c, XE_DENIED, 0 },
    { 0x32d, 0x32f, XE_SILENT, 0 },
    { 0x33f, 0x33f, XE_SILENT, 0 },
    { 0x341, 0x342, XE_DENIED, 0 },
    { 0x343, 0x343, XE_SILENT, 0 },
    { 0x3e2, 0x3e3, XE_SILENT, 0 },
    { 0x3e5, 0x3e8, XE_SILENT, 0 },
};

static const XPROC_RANGE ThreadTab[] =
{
    { 0x001, 0x001, XE_SYNCONLY, 0 },
    { 0x00c, 0x00e, XE_SYNCONLY, 0 },
    { 0x014, 0x014, XE_SYNCONLY, 0 },
    { 0x01a, 0x01b, XE_SYNCONLY, 0 },
    { 0x024, 0x024, XE_SYNCONLY, 0 },
    { 0x027, 0x027, XE_SYNCONLY, 0 },
    { 0x02b, 0x02d, XE_SYNCONLY, 0 },
    { 0x031, 0x031, XE_SYNCONLY, 0 },
    { 0x038, 0x039, XE_SYNCONLY, 0 },
    { 0x03c, 0x03c, XE_SYNCONLY, 0 },
    { 0x046, 0x047, XE_SYNCONLY, 0 },
    { 0x04e, 0x04e, XE_DENIED, 0 },
    { 0x053, 0x053, XE_SYNCONLY, 0 },
    { 0x059, 0x05a, XE_SYNCONLY, 0 },
    { 0x070, 0x070, XE_SYNCONLY, 0 },
    { 0x07c, 0x07d, XE_SYNCONLY, 0 },
    { 0x081, 0x081, XE_SYNCONLY, 0 },
    { 0x083, 0x083, XE_SYNCONLY, 0 },
    { 0x085, 0x085, XE_SYNCONLY, 0 },
    { 0x087, 0x087, XE_SYNCONLY, 0 },
    { 0x08b, 0x08c, XE_SYNCONLY, 0 },
    { 0x090, 0x095, XE_SYNCONLY, 0 },
    { 0x0b0, 0x0b0, XE_SYNCONLY, 0 },
    { 0x0b2, 0x0b4, XE_SYNCONLY, 0 },
    { 0x0c2, 0x0c2, XE_SYNCONLY, 0 },
    { 0x0c4, 0x0c4, XE_SYNCONLY, 0 },
    { 0x0cb, 0x0cb, XE_SYNCONLY, 0 },
    { 0x0e3, 0x0e3, XE_SYNCONLY, 0 },
    { 0x0e9, 0x0eb, XE_SYNCONLY, 0 },
    { 0x108, 0x108, XE_SYNCONLY, 0 },
    { 0x10a, 0x10a, XE_SYNCONLY, 0 },
    { 0x110, 0x110, XE_SYNCONLY, 0 },
    { 0x119, 0x119, XE_1002, 0 },
    { 0x11a, 0x11a, XE_SYNCONLY, 0 },
    { 0x11c, 0x11c, XE_SYNCONLY, 0 },
    { 0x124, 0x124, XE_SYNCONLY, 0 },
    { 0x132, 0x138, XE_SYNCONLY, 0 },
    { 0x140, 0x140, XE_SYNCONLY, 0 },
    { 0x143, 0x143, XE_SYNCONLY, 0 },
    { 0x148, 0x14a, XE_SYNCONLY, 0 },
    { 0x14c, 0x14d, XE_SYNCONLY, 0 },
    { 0x152, 0x152, XE_SYNCONLY, 0 },
    { 0x158, 0x158, XE_SYNCONLY, 0 },
    { 0x164, 0x164, XE_SYNCONLY, 0 },
    { 0x180, 0x181, XE_SYNCONLY, 0 },
    { 0x189, 0x18a, XE_SYNCONLY, 0 },
    { 0x18c, 0x18c, XE_SYNCONLY, 0 },
    { 0x18f, 0x18f, XE_SYNCONLY, 0 },
    { 0x191, 0x192, XE_SYNCONLY, 0 },
    { 0x196, 0x196, XE_SYNCONLY, 0 },
    { 0x198, 0x198, XE_SYNCONLY, 0 },
    { 0x1a2, 0x1a2, XE_SYNCONLY, 0 },
    { 0x1aa, 0x1ad, XE_SYNCONLY, 0 },
    { 0x1b2, 0x1b2, XE_SYNCONLY, 0 },
    { 0x1eb, 0x1eb, XE_SYNCONLY, 0 },
    { 0x210, 0x210, XE_SYNCONLY, 0 },
    { 0x213, 0x214, XE_SYNCONLY, 0 },
    { 0x216, 0x216, XE_SYNCONLY, 0 },
    { 0x220, 0x220, XE_SYNCONLY, 0 },
    { 0x229, 0x22b, XE_SYNCONLY, 0 },
    { 0x22d, 0x22f, XE_SYNCONLY, 0 },
    { 0x23b, 0x23c, XE_SILENT, 1 },
    { 0x240, 0x24c, XE_1002, 0 },
    { 0x24d, 0x24d, XE_SYNCONLY, 0 },
    { 0x24e, 0x257, XE_1002, 0 },
    { 0x281, 0x281, XE_SYNCONLY, 0 },
    { 0x283, 0x283, XE_SYNCONLY, 0 },
    { 0x288, 0x288, XE_SYNCONLY, 0 },
    { 0x2cd, 0x2cd, XE_SILENT, 0 },
    { 0x2e0, 0x2e5, XE_SYNCONLY, 0 },
    { 0x2fa, 0x2fa, XE_SYNCONLY, 0 },
    { 0x309, 0x309, XE_SYNCONLY, 0 },
    { 0x30b, 0x30c, XE_SYNCONLY, 0 },
    { 0x314, 0x314, XE_SYNCONLY, 0 },
    { 0x32c, 0x32c, XE_SYNCONLY, 0 },
    { 0x33f, 0x33f, XE_SYNCONLY, 0 },
    { 0x341, 0x341, XE_SYNCONLY, 0 },
};

/* FUNCTIONS *****************************************************************/

/* See xprocmsg.h: EM_SETWORDBREAKPROC, WM_BEGINDRAG and WM_IME_REQUEST with an lParam, to another process */
BOOL FASTCALL
IntXprocAddressRefused(PTHREADINFO ptiTarget, UINT Msg, LPARAM lParam)
{
    PTHREADINFO ptiCur = PsGetCurrentThreadWin32Thread();

    if ((Msg != EM_SETWORDBREAKPROC && Msg != WM_BEGINDRAG && Msg != WM_IME_REQUEST) || !lParam)
        return FALSE;
    return !ptiTarget || !ptiCur || ptiTarget->ppi != ptiCur->ppi;
}

/* Returns the error Windows reports when the calling process sends (or posts) Msg to a thread of another
   process, XPROC_SILENT (with the result of the call in *pRet) for a message Windows swallows, or 0 when the
   message goes through. Kind is one of the XPROC_* values of the caller. */
DWORD FASTCALL
IntXprocMsgRefusal(PTHREADINFO ptiTarget, UINT Msg, WPARAM wParam, LPARAM lParam, UINT Kind, PBOOL pRet)
{
    const XPROC_RANGE *Tab;
    ULONG Count, i;
    PTHREADINFO ptiCur = PsGetCurrentThreadWin32Thread();

    if (Msg >= XPROC_SCAN_LIMIT || !ptiTarget || !ptiCur || ptiTarget->ppi == ptiCur->ppi)
        goto Address;

    switch (Kind)
    {
        case XPROC_POST:     Tab = PostTab;     Count = RTL_NUMBER_OF(PostTab);     break;
        case XPROC_SEND:     Tab = SendTab;     Count = RTL_NUMBER_OF(SendTab);     break;
        case XPROC_NOTIFY:   Tab = NotifyTab;   Count = RTL_NUMBER_OF(NotifyTab);   break;
        case XPROC_CALLBACK: Tab = CallbackTab; Count = RTL_NUMBER_OF(CallbackTab); break;
        case XPROC_THREAD:   Tab = ThreadTab;   Count = RTL_NUMBER_OF(ThreadTab);   break;
        default: goto Address;
    }

    for (i = 0; i < Count && Tab[i].Lo <= Msg; i++)
    {
        if (Msg > Tab[i].Hi)
            continue;
        if (Tab[i].Error != XE_SILENT)
            return Tab[i].Error;
        if (wParam || lParam)
            break;
        if (pRet)
            *pRet = Tab[i].Ret != 0;
        return XPROC_SILENT;
    }

Address:
    /* where Windows refuses the message itself, its error stands (WM_IME_REQUEST posted: ERROR_MESSAGE_SYNC_ONLY);
       where it would hand the address on, ours refuses it */
    if (ptiTarget && IntXprocAddressRefused(ptiTarget, Msg, lParam))
        return ERROR_ACCESS_DENIED;
    return 0;
}
