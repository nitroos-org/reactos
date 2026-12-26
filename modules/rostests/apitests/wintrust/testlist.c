/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */


#define STANDALONE
#include <apitest.h>

extern void func_AppxSip(void);
extern void func_CabMsiDigest(void);
extern void func_InnerContentType(void);
extern void func_SignatureTimeStamp(void);
extern void func_SignerSign(void);
extern void func_SpcIndirectData(void);
extern void func_WTHelperGetFileHash(void);

const struct test winetest_testlist[] =
{
    { "AppxSip", func_AppxSip },
    { "CabMsiDigest", func_CabMsiDigest },
    { "InnerContentType", func_InnerContentType },
    { "SignatureTimeStamp", func_SignatureTimeStamp },
    { "SignerSign", func_SignerSign },
    { "SpcIndirectData", func_SpcIndirectData },
    { "WTHelperGetFileHash", func_WTHelperGetFileHash },

    { 0, 0 }
};
