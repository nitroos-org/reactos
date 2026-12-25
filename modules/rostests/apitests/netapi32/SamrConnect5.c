/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The client's revision information of SamrConnect5 is described by the InVersion argument
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The call has two unions with a discriminant of their own: InVersion, and *OutVersion for the answer. It opens the
 * account database for reading and closes it again. Not measured on Windows.
 */

#include <apitest.h>

#include <rpc.h>
#include <sam_c.h>

START_TEST(SamrConnect5)
{
    SAMPR_REVISION_INFO In, Out;
    SAMPR_HANDLE Server = NULL;
    unsigned long OutVersion;
    DWORD Exception = 0;
    NTSTATUS Status = 0;
    int i;

    for (i = 0; i < 2; i++)
    {
        /* what stands in *OutVersion before the call does not matter */
        OutVersion = i ? 1 : 4711;
        In.V1.Revision = 3;
        In.V1.SupportedFeatures = 0;
        memset(&Out, 0, sizeof(Out));
        RpcTryExcept
        {
            Status = SamrConnect5(NULL, 0x0001 /* SAM_SERVER_CONNECT */, 1, &In, &OutVersion, &Out, &Server);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            Exception = RpcExceptionCode();
        }
        RpcEndExcept;
        ok(Exception == 0, "%d: exception %lu\n", i, Exception);
        ok(Exception != 0 || (Status == 0 && Server != NULL), "%d: status %08lx, handle %p\n", i, Status, Server);
        ok(Exception != 0 || Status != 0 || OutVersion == 1, "%d: version %lu\n", i, OutVersion);
        if (Server == NULL)
            continue;
        RpcTryExcept
        {
            Status = SamrCloseHandle(&Server);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = RpcExceptionCode();
        }
        RpcEndExcept;
        ok(Status == 0, "%d: SamrCloseHandle: %08lx\n", i, Status);
        Server = NULL;
        Exception = 0;
    }
}
