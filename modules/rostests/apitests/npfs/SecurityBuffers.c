/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Named Pipe File System (NPFS): the security descriptor of a pipe is read with a buffer that is large
 *              enough, with the exact length and with buffers that are too short (the call fails and names the
 *              length), and a changed DACL reads back
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>

#define PIPE_NAME L"\\\\.\\pipe\\NpfsSecurityBuffersTest"

static void
TestSecurity(HANDLE Object, const char *What)
{
    BYTE Buffer[4096];
    PSECURITY_DESCRIPTOR Sd = (PSECURITY_DESCRIPTOR)Buffer;
    SECURITY_INFORMATION Info = OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    DWORD Needed, Exact, Length, Status, Revision;
    SECURITY_DESCRIPTOR_CONTROL Control;
    BOOL Ok;

    /* No room at all: the call fails and says the length it needs */
    Needed = 0;
    Ok = GetKernelObjectSecurity(Object, Info, Sd, 0, &Needed);
    ok(!Ok, "%s: length 0 succeeded\n", What);
    Exact = Needed;
    ok(Exact != 0 && Exact <= sizeof(Buffer), "%s: length %lu\n", What, Exact);
    if (Exact == 0 || Exact > sizeof(Buffer))
        return;

    /* A buffer that is large enough */
    ZeroMemory(Buffer, sizeof(Buffer));
    Ok = GetKernelObjectSecurity(Object, Info, Sd, sizeof(Buffer), &Needed);
    ok(Ok, "%s: GetKernelObjectSecurity failed: %lu\n", What, GetLastError());
    if (!Ok)
        return;
    ok(IsValidSecurityDescriptor(Sd), "%s: not a valid descriptor\n", What);
    ok(GetSecurityDescriptorControl(Sd, &Control, &Revision) && (Control & SE_SELF_RELATIVE),
       "%s: not self-relative\n", What);

    /* The exact length */
    ZeroMemory(Buffer, sizeof(Buffer));
    Ok = GetKernelObjectSecurity(Object, Info, Sd, Exact, &Needed);
    ok(Ok, "%s: the exact length %lu was refused: %lu\n", What, Exact, GetLastError());
    ok(IsValidSecurityDescriptor(Sd), "%s: not a valid descriptor at the exact length\n", What);

    /* Buffers that are too short: the call fails and says the length it needs */
    for (Length = 0; Length < Exact; Length += (Exact / 3) + 1)
    {
        Needed = 0;
        Ok = GetKernelObjectSecurity(Object, Info, Sd, Length, &Needed);
        ok(!Ok, "%s: length %lu succeeded\n", What, Length);
        ok(Needed == Exact, "%s: length %lu: needed %lu, expected %lu\n", What, Length, Needed, Exact);
    }

    /* A changed DACL reads back */
    {
        PSECURITY_DESCRIPTOR NewSd = NULL, Read = (PSECURITY_DESCRIPTOR)Buffer;
        PACL NewDacl = NULL, Dacl = NULL;
        BOOL Present, Defaulted;

        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;FRFW;;;WD)", SDDL_REVISION_1, &NewSd, NULL) ||
            !GetSecurityDescriptorDacl(NewSd, &Present, &NewDacl, &Defaulted))
        {
            skip("%s: cannot build the descriptor\n", What);
        }
        else
        {
            Status = SetSecurityInfo(Object, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NewDacl, NULL);
            if (Status == ERROR_ACCESS_DENIED)
            {
                skip("%s: the handle has no WRITE_DAC\n", What);
            }
            else
            {
                ok(Status == ERROR_SUCCESS, "%s: SetSecurityInfo failed: %lu\n", What, Status);
                Needed = 0;
                Ok = GetKernelObjectSecurity(Object, DACL_SECURITY_INFORMATION, Read, sizeof(Buffer), &Needed);
                ok(Ok, "%s: GetKernelObjectSecurity after the change failed: %lu\n", What, GetLastError());
                if (Ok)
                {
                    ok(GetSecurityDescriptorDacl(Read, &Present, &Dacl, &Defaulted) && Present && Dacl != NULL &&
                       Dacl->AceCount == 1, "%s: the DACL is not the one that was set\n", What);
                }
            }
        }
        if (NewSd)
            LocalFree(NewSd);
    }
}

START_TEST(NpfsSecurityBuffers)
{
    HANDLE Server, Client;

    Server = CreateNamedPipeW(PIPE_NAME, PIPE_ACCESS_DUPLEX | WRITE_DAC, PIPE_TYPE_BYTE | PIPE_WAIT, 2, 4096, 4096, 0, NULL);
    ok(Server != INVALID_HANDLE_VALUE, "CreateNamedPipe failed: %lu\n", GetLastError());
    if (Server == INVALID_HANDLE_VALUE)
        return;

    /* The client end is opened before the DACL changes, and read first */
    Client = CreateFileW(PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (Client != INVALID_HANDLE_VALUE)
    {
        TestSecurity(Client, "client end");
        CloseHandle(Client);
    }
    else
    {
        skip("no client end: %lu\n", GetLastError());
    }

    TestSecurity(Server, "server end");

    CloseHandle(Server);
}
