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
extern void func_HttpGetString(void);
extern void func_HttpGetBuffer(void);
extern void func_HttpPost(void);
extern void func_HttpErrors(void);
extern void func_HttpCancel(void);
extern void func_HttpClose(void);
extern void func_HttpOpStates(void);
extern void func_HttpWireDefaults(void);
extern void func_HttpProgress(void);
extern void func_HttpHeadersRead(void);
extern void func_UriRelative(void);
extern void func_HttpLimits(void);
extern void func_HttpClientIdentity(void);
extern void func_HttpHostile(void);
extern void func_HttpHostileCaller(void);
extern void func_HttpGzipHostile(void);
extern void func_HttpCharsetHostile(void);
extern void func_HttpProgressHostile(void);
extern void func_HttpHeadersReadHostile(void);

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
    { "HttpGetString", func_HttpGetString },
    { "HttpGetBuffer", func_HttpGetBuffer },
    { "HttpPost", func_HttpPost },
    { "HttpErrors", func_HttpErrors },
    { "HttpCancel", func_HttpCancel },
    { "HttpClose", func_HttpClose },
    { "HttpOpStates", func_HttpOpStates },
    { "HttpWireDefaults", func_HttpWireDefaults },
    { "HttpProgress", func_HttpProgress },
    { "HttpHeadersRead", func_HttpHeadersRead },
    { "UriRelative", func_UriRelative },
    { "HttpLimits", func_HttpLimits },
    { "HttpClientIdentity", func_HttpClientIdentity },
    { "HttpHostile", func_HttpHostile },
    { "HttpHostileCaller", func_HttpHostileCaller },
    { "HttpGzipHostile", func_HttpGzipHostile },
    { "HttpCharsetHostile", func_HttpCharsetHostile },
    { "HttpProgressHostile", func_HttpProgressHostile },
    { "HttpHeadersReadHostile", func_HttpHeadersReadHostile },
    { 0, 0 }
};
