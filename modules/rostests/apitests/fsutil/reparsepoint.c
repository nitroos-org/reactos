/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     fsutil reparsepoint query and delete on an NTFS volume. The expected text is the output
 *              of Windows 10 22H2 for the same reparse points (harness evidence fsutil-reparsepoint).
 */

#include <apitest.h>
#include <winioctl.h>
#include <winnls.h>
#include <wchar.h>
#include <stdio.h>
#include <string.h>

#include "run.h"

#define IO_TAG_MOUNT_POINT 0xA0000003

static char g_Dir[MAX_PATH];

static
BOOL
SetPoint(const char *Path, BOOL Directory, ULONG Tag, const GUID *Guid, const void *Data, USHORT DataLength)
{
    BYTE Buffer[512];
    HANDLE Handle;
    DWORD Bytes, Header = Guid ? 24 : 8;
    BOOL Ret;

    memset(Buffer, 0, sizeof(Buffer));
    *(ULONG *)Buffer = Tag;
    *(USHORT *)(Buffer + 4) = DataLength;
    if (Guid)
        memcpy(Buffer + 8, Guid, 16);
    memcpy(Buffer + Header, Data, DataLength);

    if (Directory)
        Ret = CreateDirectoryA(Path, NULL);
    else
        Ret = (Handle = CreateFileA(Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL)) != INVALID_HANDLE_VALUE
              ? (CloseHandle(Handle), TRUE) : FALSE;
    if (!Ret)
        return FALSE;

    Handle = CreateFileA(Path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                         FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (Handle == INVALID_HANDLE_VALUE)
        return FALSE;
    Ret = DeviceIoControl(Handle, FSCTL_SET_REPARSE_POINT, Buffer, Header + DataLength, NULL, 0, &Bytes, NULL);
    CloseHandle(Handle);
    return Ret;
}

static
void
Query(const char *Verb, const char *Path, const char *Expected, int ExpectedExit)
{
    char Cmd[MAX_PATH + 64], Want[4096];
    char *Output = NULL;
    DWORD ExitCode = 0xDEAD;

    sprintf(Cmd, "reparsepoint %s \"%s\"", Verb, Path);
    ExpectedToCrLf(Expected, Want);
    if (!RunFsutil(Cmd, &Output, &ExitCode))
    {
        skip("fsutil.exe cannot be started\n");
        return;
    }
    ok(strcmp(Output, Want) == 0, "%s: output differs:\n[%s]\nexpected:\n[%s]\n", Cmd, Output, Want);
    ok(ExitCode == (DWORD)ExpectedExit, "%s: exit code %lu, expected %d\n", Cmd, ExitCode, ExpectedExit);
    HeapFree(GetProcessHeap(), 0, Output);
}

static
void
Run(const char *Args, const char *Expected, int ExpectedExit)
{
    char Want[4096];
    char *Output = NULL;
    DWORD ExitCode = 0xDEAD;

    ExpectedToCrLf(Expected, Want);
    if (!RunFsutil(Args, &Output, &ExitCode))
    {
        skip("fsutil.exe cannot be started\n");
        return;
    }
    ok(strcmp(Output, Want) == 0, "%s: output differs:\n[%s]\nexpected:\n[%s]\n", Args, Output, Want);
    ok(ExitCode == (DWORD)ExpectedExit, "%s: exit code %lu, expected %d\n", Args, ExitCode, ExpectedExit);
    HeapFree(GetProcessHeap(), 0, Output);
}

static
void
Cleanup(void)
{
    char Path[MAX_PATH];
    static const char *Files[] = { "ms17", "ms0", "third", "msdir", "plain", "junc", "target", NULL };
    int i;

    for (i = 0; Files[i]; i++)
    {
        sprintf(Path, "%s\\%s", g_Dir, Files[i]);
        if (!DeleteFileA(Path))
            RemoveDirectoryA(Path);
    }
    RemoveDirectoryA(g_Dir);
}

START_TEST(reparsepoint)
{
    static const GUID Guid = { 0x11112222, 0x3333, 0x4444, { 1, 2, 3, 4, 5, 6, 7, 8 } };
    static const BYTE Bytes17[17] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    static const BYTE Third[4] = { 0x0a, 0x0b, 0x0c, 0x0d };
    static const BYTE Pair[2] = { 0xaa, 0xbb };
    char Temp[MAX_PATH], Path[MAX_PATH], Root[4] = "C:\\", Fs[32], Text[2048];
    char *Output = NULL;
    DWORD ExitCode;
    HANDLE Handle;
    BYTE Junction[256];
    WCHAR Wide[MAX_PATH];
    USHORT Subst, Print;
    int Len;

    GetTempPathA(sizeof(Temp), Temp);
    Root[0] = Temp[0];
    if (!GetVolumeInformationA(Root, NULL, 0, NULL, NULL, NULL, Fs, sizeof(Fs)) || strcmp(Fs, "NTFS") != 0)
    {
        skip("%s is not an NTFS volume\n", Root);
        return;
    }

    sprintf(g_Dir, "%sfsutil_rp_%lu", Temp, GetCurrentProcessId());
    if (!CreateDirectoryA(g_Dir, NULL))
    {
        skip("cannot create %s\n", g_Dir);
        return;
    }

    /* Usage, no path: exit 0; one path too many: exit 1 */
    Run("reparsepoint query",
        "Usage : fsutil reparsePoint query <filename>\n   Eg : fsutil reparsePoint query C:\\Server\n", 0);
    Run("reparsepoint delete",
        "Usage : fsutil reparsePoint delete <filename>\n   Eg : fsutil reparsePoint delete C:\\Server\n", 0);

    /* Not a reparse point, and no such file */
    sprintf(Path, "%s\\plain", g_Dir);
    Handle = CreateFileA(Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "cannot create the plain file\n");
    CloseHandle(Handle);
    Query("query", Path, "Error:  The file or directory is not a reparse point.\n", 1);
    Query("delete", Path, "Error:  The file or directory is not a reparse point.\n", 1);
    Query("query", g_Dir, "Error:  The file or directory is not a reparse point.\n", 1);
    sprintf(Path, "%s\\nonexistent", g_Dir);
    Query("query", Path, "Error:  The system cannot find the file specified.\n", 1);
    Query("delete", Path, "Error:  The system cannot find the file specified.\n", 1);

    /* A Microsoft tag, 17 bytes of data: two dump rows, the second one short */
    sprintf(Path, "%s\\ms17", g_Dir);
    if (!SetPoint(Path, FALSE, 0x80000098, NULL, Bytes17, sizeof(Bytes17)))
    {
        skip("the volume does not take a reparse point on a file (error %lu)\n", GetLastError());
        Cleanup();
        return;
    }
    Query("query", Path,
          "Reparse Tag Value : 0x80000098\n"
          "Tag value: Microsoft\n"
          "\n"
          "Reparse Data Length: 0x11      \n"
          "Reparse Data:\n"
          "0000:  00 01 02 03 04 05 06 07  08 09 0a 0b 0c 0d 0e 0f  ................\n"
          "0010:  10                                                .\n", 0);
    Query("delete", Path, "", 0);
    Query("query", Path, "Error:  The file or directory is not a reparse point.\n", 1);

    /* No data at all: no dump */
    sprintf(Path, "%s\\ms0", g_Dir);
    ok(SetPoint(Path, FALSE, 0x80000099, NULL, Pair, 0), "SetPoint failed: %lu\n", GetLastError());
    Query("query", Path,
          "Reparse Tag Value : 0x80000099\n"
          "Tag value: Microsoft\n"
          "\n"
          "Reparse Data Length: 0x0       \n", 0);

    /* Another vendor's tag: the GUID line, the GUID is not part of the data length */
    sprintf(Path, "%s\\third", g_Dir);
    ok(SetPoint(Path, FALSE, 0x00000099, &Guid, Third, sizeof(Third)), "SetPoint failed: %lu\n", GetLastError());
    Query("query", Path,
          "Reparse Tag Value : 0x00000099\n"
          "GUID : {11112222-3333-4444-0102-030405060708}\n"
          "\n"
          "Reparse Data Length: 0x4       \n"
          "Reparse Data:\n"
          "0000:  0a 0b 0c 0d                                       ....\n", 0);
    Query("delete", Path, "", 0);
    Query("query", Path, "Error:  The file or directory is not a reparse point.\n", 1);

    /* A directory with a Microsoft tag with the directory bit */
    sprintf(Path, "%s\\msdir", g_Dir);
    ok(SetPoint(Path, TRUE, 0x90000099, NULL, Pair, sizeof(Pair)), "SetPoint failed: %lu\n", GetLastError());
    Query("query", Path,
          "Reparse Tag Value : 0x90000099\n"
          "Tag value: Microsoft\n"
          "Tag value: Directory\n"
          "\n"
          "Reparse Data Length: 0x2       \n"
          "Reparse Data:\n"
          "0000:  aa bb                                             ..\n", 0);
    Query("delete", Path, "", 0);
    Query("query", Path, "Error:  The file or directory is not a reparse point.\n", 1);

    /* A junction, with and without a print name. The text names the target, so build it. */
    sprintf(Path, "%s\\target", g_Dir);
    ok(CreateDirectoryA(Path, NULL), "cannot create the target\n");
    MultiByteToWideChar(CP_ACP, 0, Path, -1, Wide, MAX_PATH);
    memset(Junction, 0, sizeof(Junction));
    {
        WCHAR *Names = (WCHAR *)(Junction + 8);
        int PrintLen = (int)wcslen(Wide), SubstLen = PrintLen + 4;

        wcscpy(Names, L"\\??\\");
        wcscpy(Names + 4, Wide);
        wcscpy(Names + SubstLen + 1, Wide);
        Subst = (USHORT)(SubstLen * 2);
        Print = (USHORT)(PrintLen * 2);
        *(USHORT *)(Junction + 0) = 0;
        *(USHORT *)(Junction + 2) = Subst;
        *(USHORT *)(Junction + 4) = (USHORT)(Subst + 2);
        *(USHORT *)(Junction + 6) = Print;
        sprintf(Path, "%s\\junc", g_Dir);
        CreateDirectoryA(Path, NULL);
        Handle = CreateFileA(Path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (Handle != INVALID_HANDLE_VALUE)
        {
            BYTE Req[300];
            DWORD Got, DataLen = 8 + Subst + 2 + Print + 2;

            memset(Req, 0, sizeof(Req));
            *(ULONG *)Req = IO_TAG_MOUNT_POINT;
            *(USHORT *)(Req + 4) = (USHORT)DataLen;
            memcpy(Req + 8, Junction, DataLen);
            ok(DeviceIoControl(Handle, FSCTL_SET_REPARSE_POINT, Req, 8 + DataLen, NULL, 0, &Got, NULL),
               "junction: %lu\n", GetLastError());
            CloseHandle(Handle);
        }
        Len = sprintf(Text,
                      "Reparse Tag Value : 0xa0000003\n"
                      "Tag value: Microsoft\n"
                      "Tag value: Name Surrogate\n"
                      "Tag value: Mount Point\n"
                      "Substitue Name offset: 0\n"
                      "Substitue Name length: %u\n"
                      "Print Name offset:     %u\n"
                      "Print Name Length:     %u\n"
                      "Substitute Name:       \\??\\%s\\target\n"
                      "Print Name:            %s\\target\n"
                      "\n"
                      "Reparse Data Length: 0x%-8x\n",
                      Subst, Subst + 2, Print, g_Dir, g_Dir, 8 + Subst + 2 + Print + 2);
    }
    sprintf(Path, "%s\\junc", g_Dir);
    {
        char Cmd[MAX_PATH + 64];

        sprintf(Cmd, "reparsepoint query \"%s\"", Path);
        if (RunFsutil(Cmd, &Output, &ExitCode))
        {
            ok(ExitCode == 0, "junction query: exit code %lu\n", ExitCode);
            /* Only the head: the dump below it repeats the same data */
            {
                char Want[4096];

                ExpectedToCrLf(Text, Want);
                ok(strncmp(Output, Want, strlen(Want)) == 0, "junction query: output differs:\n[%s]\nexpected head:\n[%s]\n",
                   Output, Want);
            }
            ok(strstr(Output, "Reparse Data:\r\n0000:  00 00 ") != NULL, "junction query: no dump\n");
            HeapFree(GetProcessHeap(), 0, Output);
        }
    }
    (void)Len;
    Query("delete", Path, "", 0);
    Query("query", Path, "Error:  The file or directory is not a reparse point.\n", 1);

    Cleanup();
}
