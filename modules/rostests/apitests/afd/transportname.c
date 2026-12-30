/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     The transport name of a socket's create packet: a socket is made only on a transport device, and its
 *              address is opened on the device the name stood for when the socket was made
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "precomp.h"

#include <strsafe.h>

#define LINK_NAME L"\\BaseNamedObjects\\AfdTransportNameTestLink"

static
NTSTATUS
BindLoopback(
    _In_ HANDLE Socket)
{
    struct sockaddr_in Addr;

    memset(&Addr, 0, sizeof(Addr));
    Addr.sin_family = AF_INET;
    Addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    Addr.sin_port = 0;
    return AfdBind(Socket, (const struct sockaddr *)&Addr, sizeof(Addr));
}

/* A socket on Name is made and binds to the loopback address */
static
void
ExpectTransport(
    _In_ PCWSTR Name,
    _In_ int Type,
    _In_ int Protocol)
{
    HANDLE Socket = NULL;
    NTSTATUS Status;

    Status = AfdCreateSocketOnTransport(&Socket, AF_INET, Type, Protocol, Name);
    ok(Status == STATUS_SUCCESS, "%ls: create gave 0x%lx\n", Name, Status);
    if (!NT_SUCCESS(Status))
        return;

    Status = BindLoopback(Socket);
    ok(Status == STATUS_SUCCESS, "%ls: bind gave 0x%lx\n", Name, Status);
    NtClose(Socket);
}

/* No socket is made on Name */
static
void
ExpectRefused(
    _In_ PCWSTR Name,
    _In_ NTSTATUS Expected)
{
    HANDLE Socket = NULL;
    NTSTATUS Status;

    Status = AfdCreateSocketOnTransport(&Socket, AF_INET, SOCK_DGRAM, IPPROTO_UDP, Name);
    if (Expected != 0)
        ok(Status == Expected, "%ls: create gave 0x%lx, expected 0x%lx\n", Name, Status, Expected);
    else
        ok(!NT_SUCCESS(Status), "%ls: create gave 0x%lx\n", Name, Status);
    if (NT_SUCCESS(Status))
        NtClose(Socket);
}

static
NTSTATUS
MakeLink(
    _Out_ PHANDLE Link,
    _In_ PCWSTR Target)
{
    UNICODE_STRING Name, TargetName;
    OBJECT_ATTRIBUTES Attr;

    RtlInitUnicodeString(&Name, LINK_NAME);
    RtlInitUnicodeString(&TargetName, Target);
    InitializeObjectAttributes(&Attr, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtCreateSymbolicLinkObject(Link, SYMBOLIC_LINK_ALL_ACCESS, &Attr, &TargetName);
}

static
void
TestTransports(void)
{
    /* The names the Winsock helper sends, and other spellings of them */
    ExpectTransport(L"\\Device\\Tcp", SOCK_STREAM, IPPROTO_TCP);
    ExpectTransport(L"\\Device\\Udp", SOCK_DGRAM, IPPROTO_UDP);
    ExpectTransport(L"\\Device\\RawIp\\1", SOCK_RAW, IPPROTO_ICMP);
    ExpectTransport(L"\\DEVICE\\TCP", SOCK_STREAM, IPPROTO_TCP);
    ExpectTransport(L"\\device\\udp", SOCK_DGRAM, IPPROTO_UDP);
}

static
void
TestNotTransports(void)
{
    WCHAR TempDir[MAX_PATH], TempFile[MAX_PATH], NtName[MAX_PATH + 8];
    WIN32_FILE_ATTRIBUTE_DATA Before, After;

    /* A device that is not a transport */
    ExpectRefused(L"\\Device\\Null", STATUS_OBJECT_TYPE_MISMATCH);

    /* A name that is not there */
    ExpectRefused(L"\\Device\\AfdTransportNameTestNoSuchDevice", STATUS_OBJECT_NAME_NOT_FOUND);

    /* Things that are not devices at all */
    ExpectRefused(L"\\Device", 0);
    ExpectRefused(L"\\BaseNamedObjects", 0);

    /* The file system's own device and the named pipe file system */
    ExpectRefused(L"\\Device\\NamedPipe\\", 0);
    ExpectRefused(L"\\??\\C:\\", 0);

    /* An existing file: refused, and it stays as it was */
    if (!GetTempPathW(RTL_NUMBER_OF(TempDir), TempDir) ||
        !GetTempFileNameW(TempDir, L"afd", 0, TempFile))
    {
        skip("No temporary file (%lu)\n", GetLastError());
        return;
    }
    ok(GetFileAttributesExW(TempFile, GetFileExInfoStandard, &Before), "attributes: %lu\n", GetLastError());
    StringCbPrintfW(NtName, sizeof(NtName), L"\\??\\%ls", TempFile);
    ExpectRefused(NtName, STATUS_OBJECT_TYPE_MISMATCH);
    ok(GetFileAttributesExW(TempFile, GetFileExInfoStandard, &After), "attributes: %lu\n", GetLastError());
    ok(After.nFileSizeLow == 0 && After.nFileSizeHigh == 0, "the file has %lu bytes\n", After.nFileSizeLow);
    ok(After.dwFileAttributes == Before.dwFileAttributes, "attributes 0x%lx, were 0x%lx\n",
       After.dwFileAttributes, Before.dwFileAttributes);
    ok(After.ftLastWriteTime.dwLowDateTime == Before.ftLastWriteTime.dwLowDateTime &&
       After.ftLastWriteTime.dwHighDateTime == Before.ftLastWriteTime.dwHighDateTime, "the file was written\n");
    ok(DeleteFileW(TempFile), "delete: %lu\n", GetLastError());

    /* A file that is not there is not created */
    StringCbPrintfW(NtName, sizeof(NtName), L"\\??\\%lsafd-transport-name-test.tmp", TempDir);
    ExpectRefused(NtName, 0);
    StringCbPrintfW(NtName, sizeof(NtName), L"%lsafd-transport-name-test.tmp", TempDir);
    ok(GetFileAttributesW(NtName) == INVALID_FILE_ATTRIBUTES, "the file was created\n");
}

static
void
TestLinks(void)
{
    HANDLE Link, Socket = NULL;
    NTSTATUS Status;

    /* A link to something that is not a transport: where the open ends is what counts */
    Status = MakeLink(&Link, L"\\Device\\Null");
    if (!NT_SUCCESS(Status))
    {
        skip("No symbolic link (0x%lx)\n", Status);
        return;
    }
    ExpectRefused(LINK_NAME, STATUS_OBJECT_TYPE_MISMATCH);
    NtClose(Link);

    /* A link to a transport: a socket on that transport */
    Status = MakeLink(&Link, L"\\Device\\Udp");
    ok(Status == STATUS_SUCCESS, "link gave 0x%lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;
    ExpectTransport(LINK_NAME, SOCK_DGRAM, IPPROTO_UDP);

    /* The socket keeps the transport the name stood for when it was made: the link then goes elsewhere, and the
       bind is still done on the transport */
    Status = AfdCreateSocketOnTransport(&Socket, AF_INET, SOCK_DGRAM, IPPROTO_UDP, LINK_NAME);
    ok(Status == STATUS_SUCCESS, "create through the link gave 0x%lx\n", Status);
    NtClose(Link);
    if (!NT_SUCCESS(Status))
        return;

    Status = MakeLink(&Link, L"\\Device\\Null");
    ok(Status == STATUS_SUCCESS, "second link gave 0x%lx\n", Status);
    Status = BindLoopback(Socket);
    ok(Status == STATUS_SUCCESS, "bind after the link changed gave 0x%lx\n", Status);
    NtClose(Socket);
    if (Link)
        NtClose(Link);

    /* And with the link gone */
    Status = MakeLink(&Link, L"\\Device\\Udp");
    ok(Status == STATUS_SUCCESS, "third link gave 0x%lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;
    Socket = NULL;
    Status = AfdCreateSocketOnTransport(&Socket, AF_INET, SOCK_DGRAM, IPPROTO_UDP, LINK_NAME);
    ok(Status == STATUS_SUCCESS, "create through the link gave 0x%lx\n", Status);
    NtClose(Link);
    if (NT_SUCCESS(Status))
    {
        Status = BindLoopback(Socket);
        ok(Status == STATUS_SUCCESS, "bind after the link was deleted gave 0x%lx\n", Status);
        NtClose(Socket);
    }
}

START_TEST(transportname)
{
    TestTransports();
    TestNotTransports();
    TestLinks();
}
