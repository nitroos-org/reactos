/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Identifiers and the persisted-state format of the MMC test snap-in
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Shared by the test snap-in (mmctestsnap.dll) and by the programs that drive it. The GUIDs belong to
 * the test snap-in only.
 */

#pragma once

#include <windows.h>

/* the snap-in, its ISnapinAbout class, its result-view control and its node types */
static const GUID CLSID_MmcTestSnap =
    { 0x56fe7463, 0x84f1, 0x46c7, { 0x9e, 0x12, 0x46, 0xd8, 0x2b, 0x07, 0x5c, 0xc4 } };
static const GUID CLSID_MmcTestSnapAbout =
    { 0xe4d6b3d1, 0xd097, 0x4027, { 0x9b, 0xfc, 0x1a, 0x6d, 0x22, 0x1d, 0x5f, 0xbc } };
static const GUID CLSID_MmcTestControl =
    { 0x7eff7bb7, 0xaf40, 0x4a4c, { 0x8e, 0xa4, 0xe5, 0x44, 0x11, 0x1f, 0xde, 0xdb } };
static const GUID NODETYPE_MmcTestRoot =
    { 0x168b062d, 0xc309, 0x4ee4, { 0x98, 0x52, 0x43, 0x7b, 0x8c, 0xaa, 0x36, 0x82 } };
static const GUID NODETYPE_MmcTestFolder =
    { 0x6d00bba9, 0x66be, 0x453f, { 0x89, 0xf3, 0x97, 0x2c, 0x6a, 0x15, 0x7f, 0x3c } };
static const GUID NODETYPE_MmcTestItem =
    { 0x942991a1, 0x31e7, 0x4928, { 0x8f, 0x33, 0x82, 0x89, 0xb7, 0x4e, 0x9f, 0x9e } };

#define MMCTESTSNAP_DLL         L"mmctestsnap.dll"
#define MMCTESTSNAP_NAME        L"NitroOS MMC test snap-in"

/*
 * The snap-in's own persisted bytes (what the host stores for IComponentData in the console file):
 * text lines "key=value" separated by LF, ANSI/UTF-8, no terminator needed.
 *
 *   script=<path of the script file>      read when the snap-in is loaded
 *   log=<path of the log file>            appended to; each run starts the file new
 *   state=<text>                          free text that the script can set; written back on Save
 *
 * When a snap-in is initialized without persisted bytes (InitNew) the environment variables
 * MMCTESTSNAP_SCRIPT and MMCTESTSNAP_LOG name the script and the log instead.
 */

/* Builds the persisted bytes; returns the length (not counting a terminator), 0 if it does not fit. */
static inline UINT MmcTestSnapMakeState(char *pBuffer, UINT cbBuffer, const char *pszScript, const char *pszLog,
                                        const char *pszState)
{
    UINT n = 0;
    const char *keys[3] = { "script=", "log=", "state=" };
    const char *vals[3] = { pszScript, pszLog, pszState };
    for (int i = 0; i < 3; i++)
    {
        if (!vals[i])
            continue;
        UINT lk = (UINT)lstrlenA(keys[i]), lv = (UINT)lstrlenA(vals[i]);
        if (n + lk + lv + 1 > cbBuffer)
            return 0;
        memcpy(pBuffer + n, keys[i], lk);
        memcpy(pBuffer + n + lk, vals[i], lv);
        n += lk + lv;
        pBuffer[n++] = '\n';
    }
    return n;
}

#ifdef __cplusplus
/* Private interface of the test control: lets a test check that it holds the right object and that its
 * window is alive. GetState sends the control's window a ping and counts the answers. */
static const GUID IID_IMmcTestControl =
    { 0x2f0c7a64, 0x0b0e, 0x4c1b, { 0xa3, 0x5d, 0x6e, 0x41, 0x90, 0x7d, 0x28, 0x11 } };

struct IMmcTestControl : public IUnknown
{
    STDMETHOD(GetState)(UINT *pcPings, HWND *phwnd) = 0;
};
#endif
