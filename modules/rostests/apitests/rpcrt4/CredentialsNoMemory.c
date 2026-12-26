/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     RpcBindingSetAuthInfoEx: the longest strings of the HTTP credentials, and no memory for a copy of them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The results are those of Windows 10 (19045), 32-bit and 64-bit. No connection is made.
 */

#include <apitest.h>

#include <windows.h>
#include <rpc.h>
#include <rpcdce.h>

#define LONGEST 32765
#define MAX_CHARS 0x200000
#define SHORT_CHARS 5

static const char *const Names[] = { "user", "domain", "password" };
static HANDLE Job;
static void *Ranges[16384];
static unsigned RangeCount;
static void **Blocks;

static BOOL LimitCommit(BOOL On)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Info;

    memset(&Info, 0, sizeof(Info));
    if (On)
    {
        /* less than is in use: every further page is refused */
        Info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        Info.ProcessMemoryLimit = 0x10000;
    }
    return SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Info, sizeof(Info));
}

static void TakeBlocks(SIZE_T Size)
{
    void *Block;

    while ((Block = HeapAlloc(GetProcessHeap(), 0, Size)) != NULL)
    {
        *(void **)Block = Blocks;
        Blocks = Block;
    }
}

/* Reserves the free address ranges, lets no page be committed and takes the heap blocks of Bytes and more.
 * FALSE: there is still memory */
static BOOL TakeMemory(SIZE_T Bytes)
{
    void *Page = VirtualAlloc(NULL, 0x1000, MEM_RESERVE, PAGE_READWRITE);
    void *Range;
    SIZE_T Size;
    BOOL Taken;

    for (Size = (SIZE_T)1 << (sizeof(void *) == 8 ? 46 : 30); Size >= 0x10000; Size /= 2)
    {
        while (RangeCount < ARRAYSIZE(Ranges) && (Range = VirtualAlloc(NULL, Size, MEM_RESERVE, PAGE_NOACCESS)) != NULL)
            Ranges[RangeCount++] = Range;
    }
    Taken = RangeCount < ARRAYSIZE(Ranges) && LimitCommit(TRUE);
    if (Taken)
    {
        for (Size = 0x100000; Size > Bytes; Size /= 2)
            TakeBlocks(Size);
        TakeBlocks(Bytes);
        Taken = Page && !VirtualAlloc(Page, 0x1000, MEM_COMMIT, PAGE_READWRITE);
    }
    if (Page)
        VirtualFree(Page, 0, MEM_RELEASE);
    return Taken;
}

static void GiveBack(void)
{
    LimitCommit(FALSE);
    while (Blocks)
    {
        void **Next = *Blocks;

        HeapFree(GetProcessHeap(), 0, Blocks);
        Blocks = Next;
    }
    while (RangeCount)
        VirtualFree(Ranges[--RangeCount], 0, MEM_RELEASE);
}

/* The call with Text as the string number Field (user, domain, password) and short ones as the others.
 * *Taken: there is to be no memory during the call; set to FALSE when that cannot be had */
static RPC_STATUS SetCredentials(BOOL Unicode, int Field, void *Text, ULONG Chars, BOOL *Taken)
{
    static WCHAR ShortW[] = L"short";
    static char ShortA[] = "short";
    unsigned short *Short = Unicode ? (unsigned short *)ShortW : (unsigned short *)ShortA;
    RPC_WSTR String = NULL;
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_SECURITY_QOS_V2_W Qos;
    RPC_HTTP_TRANSPORT_CREDENTIALS_W Http;
    SEC_WINNT_AUTH_IDENTITY_W Identity;
    ULONG Scheme = RPC_C_HTTP_AUTHN_SCHEME_NTLM;
    RPC_STATUS Status;

    memset(&Identity, 0, sizeof(Identity));
    Identity.User = Field == 0 ? Text : Short;
    Identity.UserLength = Field == 0 ? Chars : SHORT_CHARS;
    Identity.Domain = Field == 1 ? Text : Short;
    Identity.DomainLength = Field == 1 ? Chars : SHORT_CHARS;
    Identity.Password = Field == 2 ? Text : Short;
    Identity.PasswordLength = Field == 2 ? Chars : SHORT_CHARS;
    Identity.Flags = Unicode ? SEC_WINNT_AUTH_IDENTITY_UNICODE : SEC_WINNT_AUTH_IDENTITY_ANSI;
    memset(&Http, 0, sizeof(Http));
    Http.TransportCredentials = &Identity;
    Http.Flags = RPC_C_HTTP_FLAG_USE_SSL;
    Http.AuthenticationTarget = RPC_C_HTTP_AUTHN_TARGET_SERVER;
    Http.NumberOfAuthnSchemes = 1;
    Http.AuthnSchemes = &Scheme;
    memset(&Qos, 0, sizeof(Qos));
    Qos.Version = 2;
    Qos.ImpersonationType = RPC_C_IMP_LEVEL_IMPERSONATE;
    Qos.AdditionalSecurityInfoType = RPC_C_AUTHN_INFO_TYPE_HTTP;
    Qos.u.HttpCredentials = &Http;

    Status = RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncacn_http", (RPC_WSTR)L"127.0.0.1", (RPC_WSTR)L"1", NULL, &String);
    if (Status == RPC_S_OK)
    {
        Status = RpcBindingFromStringBindingW(String, &Binding);
        RpcStringFreeW(&String);
    }
    ok(Status == RPC_S_OK, "The binding cannot be made: %lu\n", (ULONG)Status);
    if (Status != RPC_S_OK)
        return Status;

    if (Taken)
        *Taken = TakeMemory(Unicode ? Chars * sizeof(WCHAR) : Chars);
    if (Unicode)
        Status = RpcBindingSetAuthInfoExW(Binding, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, NULL, RPC_C_AUTHZ_NONE,
                                          (RPC_SECURITY_QOS *)&Qos);
    else
        Status = RpcBindingSetAuthInfoExA(Binding, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, NULL, RPC_C_AUTHZ_NONE,
                                          (RPC_SECURITY_QOS *)&Qos);
    if (Taken)
        GiveBack();
    RpcBindingFree(&Binding);
    return Status;
}

static DWORD WINAPI TestThread(void *Parameter)
{
    static const ULONG Lengths[] = { SHORT_CHARS, 1024, 16384, LONGEST, LONGEST + 1, 32767, 32768, 65535, 65536, MAX_CHARS };
    static const ULONG NoMemoryLengths[] = { 1024, LONGEST };
    void *Text = Parameter;
    RPC_STATUS Status, Expected;
    int Unicode, Field, i;
    BOOL Taken;

    for (Unicode = 0; Unicode < 2; Unicode++)
    {
        const char *Kind = Unicode ? "Unicode" : "ANSI";

        if (Unicode)
        {
            for (i = 0; i < MAX_CHARS; i++)
                ((WCHAR *)Text)[i] = L'a';
        }
        else
            memset(Text, 'a', MAX_CHARS);

        for (Field = 0; Field < 3; Field++)
        {
            for (i = 0; i < ARRAYSIZE(Lengths); i++)
            {
                Expected = Lengths[i] > LONGEST ? ERROR_INVALID_PARAMETER : RPC_S_OK;
                Status = SetCredentials(Unicode, Field, Text, Lengths[i], NULL);
                ok(Status == Expected, "%s %s of %lu characters: %lu, expected %lu\n", Kind, Names[Field], Lengths[i],
                   (ULONG)Status, (ULONG)Expected);
            }
            for (i = 0; i < ARRAYSIZE(NoMemoryLengths); i++)
            {
                Status = SetCredentials(Unicode, Field, Text, NoMemoryLengths[i], &Taken);
                if (!Taken)
                {
                    skip("%s %s of %lu characters: there is still memory\n", Kind, Names[Field], NoMemoryLengths[i]);
                    continue;
                }
                ok(Status == ERROR_OUTOFMEMORY, "%s %s of %lu characters without memory: %lu\n", Kind, Names[Field],
                   NoMemoryLengths[i], (ULONG)Status);
            }
            Status = SetCredentials(Unicode, Field, Text, SHORT_CHARS, NULL);
            ok(Status == RPC_S_OK, "%s %s, memory again: %lu\n", Kind, Names[Field], (ULONG)Status);
        }
    }
    return 0;
}

START_TEST(CredentialsNoMemory)
{
    void *Text;
    HANDLE Thread;

    Text = VirtualAlloc(NULL, MAX_CHARS * sizeof(WCHAR), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(Text != NULL, "There is no memory for the string\n");
    Job = CreateJobObjectW(NULL, NULL);
    ok(Job != NULL, "CreateJobObjectW failed: %lu\n", GetLastError());
    if (Text && Job)
    {
        if (AssignProcessToJobObject(Job, GetCurrentProcess()))
        {
            /* the whole stack is committed at the start, so that the calls need no page for it */
            Thread = CreateThread(NULL, 0x200000, TestThread, Text, 0, NULL);
            ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
            if (Thread)
            {
                WaitForSingleObject(Thread, INFINITE);
                CloseHandle(Thread);
            }
        }
        else
            skip("The process cannot be put into a job: %lu\n", GetLastError());
    }
    if (Job)
        CloseHandle(Job);
    if (Text)
        VirtualFree(Text, 0, MEM_RELEASE);
}
