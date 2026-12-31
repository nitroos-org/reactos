/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The records of a backup event log are checked when it is opened, and a backup log belongs to its handle
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The test writes a backup log of two records of its own. As it is written, it opens and both ReadEventLogW and
 * ReadEventLogA return its records; the same file with one field of its second record (or of its header) out of range
 * is refused with ERROR_EVENTLOG_FILE_CORRUPT. Then, with the backup log open, a log opened by an empty name is not
 * that backup log, and closing either handle leaves the other one working.
 */

#include "precomp.h"
#include <evtlib.h>
#include "EventLogNamesRpc.h"

/* Far from the numbers of a log that is in use, to tell the backup log from any other */
#define FIRST_RECORD 0x70000001

static const WCHAR Source[] = L"BackupSource";
static const WCHAR Computer[] = L"BACKUPPC";
static const WCHAR String1[] = L"first";
static const WCHAR String2[] = L"second string";
static const BYTE Data[] = { 1, 2, 3, 4, 5 };

/* The file, made anew for each row */
static BYTE File[1024];
static ULONG FileLength;
static PEVENTLOGHEADER Header;
static PEVENTLOGRECORD Record1, Record2;

static PEVENTLOGRECORD
AddRecord(ULONG Number)
{
    SID_IDENTIFIER_AUTHORITY World = { SECURITY_WORLD_SID_AUTHORITY };
    PEVENTLOGRECORD Record = (PEVENTLOGRECORD)(File + FileLength);
    PBYTE Pos = (PBYTE)(Record + 1);
    PISID Sid;

    Record->Reserved = LOGFILE_SIGNATURE;
    Record->RecordNumber = Number;
    Record->TimeGenerated = Record->TimeWritten = 0x5a000000;
    Record->EventID = 7;
    Record->EventType = EVENTLOG_INFORMATION_TYPE;

    CopyMemory(Pos, Source, sizeof(Source));
    Pos += sizeof(Source);
    CopyMemory(Pos, Computer, sizeof(Computer));
    Pos += sizeof(Computer);
    Pos = (PBYTE)Record + ((Pos - (PBYTE)Record + 3) & ~3);

    Sid = (PISID)Pos;
    Sid->Revision = SID_REVISION;
    Sid->SubAuthorityCount = 1;
    Sid->IdentifierAuthority = World;
    Sid->SubAuthority[0] = SECURITY_WORLD_RID;
    Record->UserSidOffset = Pos - (PBYTE)Record;
    Record->UserSidLength = GetLengthSid(Sid);
    Pos += Record->UserSidLength;

    Record->StringOffset = Pos - (PBYTE)Record;
    Record->NumStrings = 2;
    CopyMemory(Pos, String1, sizeof(String1));
    Pos += sizeof(String1);
    CopyMemory(Pos, String2, sizeof(String2));
    Pos += sizeof(String2);

    Record->DataOffset = Pos - (PBYTE)Record;
    Record->DataLength = sizeof(Data);
    CopyMemory(Pos, Data, sizeof(Data));
    Pos += sizeof(Data);
    Pos = (PBYTE)Record + ((Pos - (PBYTE)Record + 3) & ~3);

    Record->Length = Pos - (PBYTE)Record + sizeof(ULONG);
    *(PULONG)Pos = Record->Length;

    FileLength += Record->Length;
    return Record;
}

static void
MakeFile(void)
{
    static const EVENTLOGEOF Eof = { sizeof(EVENTLOGEOF), 0x11111111, 0x22222222, 0x33333333, 0x44444444,
                                     0, 0, 0, 0, sizeof(EVENTLOGEOF) };
    PEVENTLOGEOF End;

    ZeroMemory(File, sizeof(File));
    Header = (PEVENTLOGHEADER)File;
    FileLength = sizeof(*Header);
    Record1 = AddRecord(FIRST_RECORD);
    Record2 = AddRecord(FIRST_RECORD + 1);

    Header->HeaderSize = Header->EndHeaderSize = sizeof(*Header);
    Header->Signature = LOGFILE_SIGNATURE;
    Header->MajorVersion = MAJORVER;
    Header->MinorVersion = MINORVER;
    Header->StartOffset = sizeof(*Header);
    Header->EndOffset = FileLength;
    Header->CurrentRecordNumber = FIRST_RECORD + 2;
    Header->OldestRecordNumber = FIRST_RECORD;

    End = (PEVENTLOGEOF)(File + FileLength);
    *End = Eof;
    End->BeginRecord = Header->StartOffset;
    End->EndRecord = Header->EndOffset;
    End->CurrentRecordNumber = Header->CurrentRecordNumber;
    End->OldestRecordNumber = Header->OldestRecordNumber;
    FileLength += sizeof(*End);
    Header->MaxSize = FileLength;
}

static BOOL
WriteFileTo(PCWSTR Path)
{
    HANDLE hFile;
    DWORD Written = 0;

    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    WriteFile(hFile, File, FileLength, &Written, NULL);
    CloseHandle(hFile);
    return Written == FileLength;
}

static void
TestGoodFile(PCWSTR Path)
{
    union
    {
        EVENTLOGRECORD Record;
        BYTE Bytes[1024];
    } Buffer;
    HANDLE hLog;
    DWORD Read, Needed, Count, Oldest, Exact;
    PCSTR StringA;
    BOOL Ret;

    MakeFile();
    ok(WriteFileTo(Path), "the backup log was not written: %lu\n", GetLastError());
    hLog = OpenBackupEventLogW(NULL, Path);
    ok(hLog != NULL, "OpenBackupEventLogW: %lu\n", GetLastError());
    if (!hLog)
        return;

    Count = Oldest = 0;
    ok(GetNumberOfEventLogRecords(hLog, &Count) && Count == 2, "%lu records, expected 2\n", Count);
    ok(GetOldestEventLogRecord(hLog, &Oldest) && Oldest == FIRST_RECORD, "oldest record 0x%lx\n", Oldest);

    /* Both records at once, as they are in the file */
    Ret = ReadEventLogW(hLog, EVENTLOG_SEQUENTIAL_READ | EVENTLOG_FORWARDS_READ, 0, &Buffer, sizeof(Buffer), &Read, &Needed);
    ok(Ret, "ReadEventLogW: %lu\n", GetLastError());
    if (Ret)
    {
        ok(Read == Record1->Length + Record2->Length, "ReadEventLogW returned %lu bytes\n", Read);
        ok(!memcmp(&Buffer, Record1, Read), "ReadEventLogW changed the records\n");
    }
    SetLastError(0xdeadbeef);
    Ret = ReadEventLogW(hLog, EVENTLOG_SEQUENTIAL_READ | EVENTLOG_FORWARDS_READ, 0, &Buffer, sizeof(Buffer), &Read, &Needed);
    ok(!Ret && GetLastError() == ERROR_HANDLE_EOF, "the read behind the last record: %d, %lu\n", Ret, GetLastError());

    /* ReadEventLogA: the size it asks for is enough */
    Needed = 0;
    SetLastError(0xdeadbeef);
    Ret = ReadEventLogA(hLog, EVENTLOG_SEEK_READ | EVENTLOG_FORWARDS_READ, FIRST_RECORD + 1, &Buffer,
                        sizeof(EVENTLOGRECORD), &Read, &Needed);
    ok(!Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "ReadEventLogA in a small buffer: %d, %lu\n", Ret, GetLastError());
    Exact = Needed;
    ok(Exact > sizeof(EVENTLOGRECORD) && Exact <= sizeof(Buffer), "ReadEventLogA needs %lu bytes\n", Exact);
    if (Exact <= sizeof(Buffer))
    {
        FillMemory(&Buffer, sizeof(Buffer), 0xcc);
        Ret = ReadEventLogA(hLog, EVENTLOG_SEEK_READ | EVENTLOG_FORWARDS_READ, FIRST_RECORD + 1, &Buffer, Exact, &Read, &Needed);
        ok(Ret, "ReadEventLogA with %lu bytes: %lu\n", Exact, GetLastError());
        if (Ret)
        {
            ok(Read <= Exact && Read == Buffer.Record.Length, "ReadEventLogA returned %lu bytes, the record has %lu\n",
               Read, Buffer.Record.Length);
            ok(Buffer.Record.RecordNumber == FIRST_RECORD + 1, "record 0x%lx\n", Buffer.Record.RecordNumber);
            StringA = (PCSTR)(&Buffer.Record + 1);
            ok(!strcmp(StringA, "BackupSource"), "source %s\n", StringA);
            StringA += strlen(StringA) + 1;
            ok(!strcmp(StringA, "BACKUPPC"), "computer %s\n", StringA);
            ok(Buffer.Record.UserSidLength == Record2->UserSidLength &&
               !memcmp(Buffer.Bytes + Buffer.Record.UserSidOffset, (PBYTE)Record2 + Record2->UserSidOffset, Record2->UserSidLength),
               "the user SID is another one\n");
            ok(Buffer.Record.NumStrings == 2, "%u strings\n", Buffer.Record.NumStrings);
            StringA = (PCSTR)Buffer.Bytes + Buffer.Record.StringOffset;
            ok(!strcmp(StringA, "first"), "string 1 %s\n", StringA);
            StringA += strlen(StringA) + 1;
            ok(!strcmp(StringA, "second string"), "string 2 %s\n", StringA);
            ok(Buffer.Record.DataLength == sizeof(Data) && !memcmp(Buffer.Bytes + Buffer.Record.DataOffset, Data, sizeof(Data)),
               "the data is another one\n");
            ok(*(PDWORD)(Buffer.Bytes + Read - sizeof(DWORD)) == Read, "no length at the end of the record\n");
        }
    }

    CloseEventLog(hLog);
}

/* The field, made for a row by MakeFile, and the value that does not fit */
typedef struct
{
    PCSTR Name;
    ULONG Offset;   /* in the second record, or in the file for the header */
    BOOL InHeader;
    BOOL Short;     /* a USHORT */
    ULONG Value;
} BAD_FIELD;

#define RECORD_FIELD(Field, Value) { #Field, FIELD_OFFSET(EVENTLOGRECORD, Field), FALSE, FALSE, Value }

static const BAD_FIELD BadFields[] =
{
    RECORD_FIELD(Length, 0x10000),
    RECORD_FIELD(StringOffset, 0x10000),
    RECORD_FIELD(StringOffset, 4),
    RECORD_FIELD(UserSidLength, 0x10000),
    RECORD_FIELD(UserSidLength, 8),         /* less than the SID there has */
    RECORD_FIELD(UserSidOffset, 0x10000),
    RECORD_FIELD(DataLength, 0x10000),
    RECORD_FIELD(DataLength, 0xffffffff),
    RECORD_FIELD(DataOffset, 0x10000),
    { "NumStrings", FIELD_OFFSET(EVENTLOGRECORD, NumStrings), FALSE, TRUE, 500 },
    { "HeaderSize", FIELD_OFFSET(EVENTLOGHEADER, HeaderSize), TRUE, FALSE, 0x31 },
};

static void
TestBadFiles(PCWSTR Path)
{
    HANDLE hLog;
    PBYTE Field;
    ULONG i;
    DWORD Error;

    for (i = 0; i < _countof(BadFields); i++)
    {
        MakeFile();
        Field = (BadFields[i].InHeader ? File : (PBYTE)Record2) + BadFields[i].Offset;
        if (BadFields[i].Short)
            *(PUSHORT)Field = (USHORT)BadFields[i].Value;
        else
            *(PULONG)Field = BadFields[i].Value;
        ok(WriteFileTo(Path), "the backup log was not written: %lu\n", GetLastError());

        SetLastError(0xdeadbeef);
        hLog = OpenBackupEventLogW(NULL, Path);
        Error = GetLastError();
        ok(hLog == NULL && Error == ERROR_EVENTLOG_FILE_CORRUPT, "%s 0x%lx: OpenBackupEventLogW gives %p, %lu\n",
           BadFields[i].Name, BadFields[i].Value, hLog, Error);
        if (hLog)
            CloseEventLog(hLog);
    }
}

/* The number of records and the oldest one of a log, and whether the call was answered */
static BOOL
Records(HANDLE hLog, PDWORD Oldest)
{
    DWORD Count;

    *Oldest = 0;
    return GetNumberOfEventLogRecords(hLog, &Count) && GetOldestEventLogRecord(hLog, Oldest);
}

static void
TestOwnLogs(PCWSTR Path)
{
    HANDLE hBackup, hBackup2, hEmpty[2];
    DWORD Oldest;
    LONG Status;
    int i;

    MakeFile();
    ok(WriteFileTo(Path), "the backup log was not written: %lu\n", GetLastError());
    hBackup = OpenBackupEventLogW(NULL, Path);
    hBackup2 = OpenBackupEventLogW(NULL, Path);
    ok(hBackup != NULL && hBackup2 != NULL, "OpenBackupEventLogW twice: %p, %p\n", hBackup, hBackup2);

    /* An empty name (advapi32 does not send one) is the name of no log: the Application log, as for unknown names */
    for (i = 0; i < 2; i++)
    {
        hEmpty[i] = NULL;
        Status = ElnOpenW(FALSE, L"", 0, sizeof(WCHAR), &hEmpty[i]);
        ok(Status == 0 && hEmpty[i] != NULL, "a log with an empty name: 0x%lx\n", Status);
        if (hEmpty[i])
        {
            ok(Records(hEmpty[i], &Oldest), "the log with an empty name does not answer: %lu\n", GetLastError());
            ok(Oldest != FIRST_RECORD, "the log with an empty name is the backup log\n");
        }
    }

    /* Each handle goes on working when another one is closed, in either order */
    if (hEmpty[0])
        CloseEventLog(hEmpty[0]);
    ok(Records(hBackup, &Oldest) && Oldest == FIRST_RECORD, "the backup log after a close: 0x%lx, %lu\n", Oldest, GetLastError());
    ok(CloseEventLog(hBackup), "CloseEventLog: %lu\n", GetLastError());
    ok(Records(hBackup2, &Oldest) && Oldest == FIRST_RECORD, "the second handle after a close: 0x%lx, %lu\n", Oldest, GetLastError());
    if (hEmpty[1])
    {
        ok(Records(hEmpty[1], &Oldest) && Oldest != FIRST_RECORD, "the log with an empty name after a close: 0x%lx, %lu\n",
           Oldest, GetLastError());
        CloseEventLog(hEmpty[1]);
    }
    ok(CloseEventLog(hBackup2), "CloseEventLog: %lu\n", GetLastError());

    /* Nothing holds the file any more */
    ok(DeleteFileW(Path), "the backup log is still open: %lu\n", GetLastError());
}

START_TEST(EventLogBackupRecords)
{
    WCHAR Path[MAX_PATH + 32];
    DWORD Length;

    Length = GetTempPathW(MAX_PATH, Path);
    if (!Length || Length >= MAX_PATH)
    {
        skip("no temporary directory\n");
        return;
    }
    StringCchPrintfW(Path + Length, _countof(Path) - Length, L"evtbackup-%lu.evt", GetCurrentProcessId());

    /* What another system says about these files is not known */
    if (!is_reactos())
    {
        skip("only for the event log service of ReactOS\n");
        return;
    }

    TestGoodFile(Path);
    TestBadFiles(Path);
    TestOwnLogs(Path);
    DeleteFileW(Path);
}
