/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test list for windowsweb_apitest
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_Activation(void);
extern void func_RoundTrip(void);
extern void func_Numbers(void);
extern void func_Malformed(void);
extern void func_Values(void);
extern void func_Object(void);
extern void func_Array(void);
extern void func_NewInterfaces(void);
extern void func_HttpClient(void);
extern void func_Mutation(void);

const struct test winetest_testlist[] =
{
    { "Activation", func_Activation },
    { "RoundTrip", func_RoundTrip },
    { "Numbers", func_Numbers },
    { "Malformed", func_Malformed },
    { "Values", func_Values },
    { "Object", func_Object },
    { "Array", func_Array },
    { "NewInterfaces", func_NewInterfaces },
    { "HttpClient", func_HttpClient },
    { "Mutation", func_Mutation },
    { 0, 0 }
};
