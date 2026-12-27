/*
 * LICENSE:         GPL - See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/alias.c
 * PURPOSE:         Alias support functions
 * PROGRAMMERS:     Christoph Wittich
 *                  Johannes Anderwald
 */

/* INCLUDES *******************************************************************/

#include "consrv.h"

#define NDEBUG
#include <debug.h>

/* TYPES **********************************************************************/

/*
 * A Unicode string with its length in bytes. An ANSI string of up to
 * 65535 characters is longer than what a UNICODE_STRING can describe.
 */
typedef struct _ALIAS_STRING
{
    PWCHAR Buffer;
    ULONG  Length;
} ALIAS_STRING, *PALIAS_STRING;

typedef struct _ALIAS_ENTRY
{
    struct _ALIAS_ENTRY* Next;
    ALIAS_STRING Source;
    ALIAS_STRING Target;
} ALIAS_ENTRY, *PALIAS_ENTRY;

typedef struct _ALIAS_HEADER
{
    struct _ALIAS_HEADER* Next;
    ALIAS_STRING ExeName;
    PALIAS_ENTRY Data;
} ALIAS_HEADER, *PALIAS_HEADER;

/*
 * What the aliases and the program names of one console may take, in bytes.
 * They are kept in the memory of the server until they are deleted or the
 * console ends, and any program that has a console can add them.
 */
#define MAX_ALIAS_BYTES (1024 * 1024)

/*
 * What the list calls return when the buffer is too small. No NTSTATUS
 * is mapped to ERROR_BUFFER_OVERFLOW, but RtlNtStatusToDosError() gives back
 * a Win32 error in this form.
 */
#define STATUS_ALIAS_LIST_TOO_SMALL  ((NTSTATUS)HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW))




BOOLEAN
ConvertInputAnsiToUnicode(PCONSRV_CONSOLE Console,
                          PVOID    Source,
                          USHORT   SourceLength,
                          // BOOLEAN  IsUnicode,
                          PWCHAR*  Target,
                          PUSHORT  TargetLength)
{
    if (Target == NULL || TargetLength == NULL)
        return FALSE;

    /* No source means an empty string */
    if (Source == NULL)
        SourceLength = 0;

    /* Use the console input CP for the conversion */
    *TargetLength = (SourceLength == 0) ? 0 :
                    MultiByteToWideChar(Console->InputCodePage, 0,
                                        Source, SourceLength,
                                        NULL, 0);
    *Target = ConsoleAllocHeap(0, *TargetLength * sizeof(WCHAR));
    if (*Target == NULL) return FALSE;

    if (*TargetLength != 0)
    {
        MultiByteToWideChar(Console->InputCodePage, 0,
                            Source, SourceLength,
                            *Target, *TargetLength);
    }

    /* The returned Length was in number of WCHARs, convert it in bytes */
    *TargetLength *= sizeof(WCHAR);

    return TRUE;
}

BOOLEAN
ConvertInputUnicodeToAnsi(PCONSRV_CONSOLE Console,
                          PVOID    Source,
                          USHORT   SourceLength,
                          // BOOLEAN  IsAnsi,
                          PCHAR/* * */   Target,
                          /*P*/USHORT  TargetLength)
{
    /* An empty string has nothing to convert */
    if (Source == NULL || SourceLength == 0 || TargetLength == 0)
        return TRUE;

    /*
     * From MSDN:
     * "The lpMultiByteStr and lpWideCharStr pointers must not be the same.
     *  If they are the same, the function fails, and GetLastError returns
     *  ERROR_INVALID_PARAMETER."
     */
    if (Target == NULL || (ULONG_PTR)Source == (ULONG_PTR)Target)
        return FALSE;

    /* Use the console input CP for the conversion */
    // *TargetLength = WideCharToMultiByte(Console->InputCodePage, 0,
                                        // Source, SourceLength,
                                        // NULL, 0, NULL, NULL);
    // *Target = ConsoleAllocHeap(0, *TargetLength * sizeof(WCHAR));
    // if (*Target == NULL) return FALSE;

    WideCharToMultiByte(Console->InputCodePage, 0,
                        Source, SourceLength,
                        /* * */Target, /* * */TargetLength,
                        NULL, NULL);

    // /* The returned Length was in number of WCHARs, convert it in bytes */
    // *TargetLength *= sizeof(WCHAR);

    return TRUE;
}




/* PRIVATE FUNCTIONS **********************************************************/

/*
 * The number of bytes that the Unicode string of SourceLength bytes
 * takes in the console input code page.
 */
static ULONG
IntAnsiLength(PCONSRV_CONSOLE Console,
              PWCHAR   Source,
              ULONG    SourceLength)
{
    if (Source == NULL || SourceLength < sizeof(WCHAR))
        return 0;

    return WideCharToMultiByte(Console->InputCodePage, 0,
                               Source, SourceLength / sizeof(WCHAR),
                               NULL, 0, NULL, NULL);
}

/*
 * Converts the Unicode string of SourceLength bytes into at most TargetSize
 * bytes in the console input code page, and returns the number of bytes written.
 */
static ULONG
IntUnicodeToAnsi(PCONSRV_CONSOLE Console,
                 PWCHAR   Source,
                 ULONG    SourceLength,
                 PCHAR    Target,
                 ULONG    TargetSize)
{
    if (Source == NULL || SourceLength < sizeof(WCHAR) || Target == NULL || TargetSize == 0)
        return 0;

    return WideCharToMultiByte(Console->InputCodePage, 0,
                               Source, SourceLength / sizeof(WCHAR),
                               Target, TargetSize,
                               NULL, NULL);
}

/*
 * Describes the string of a request in Unicode: the string itself when it is
 * Unicode already, else a converted copy. IntFreeAliasString() releases it.
 */
static BOOLEAN
IntGetAliasString(PCONSRV_CONSOLE Console,
                  PVOID    Source,
                  USHORT   SourceLength,
                  BOOLEAN  Unicode,
                  PALIAS_STRING String)
{
    ULONG Count;

    String->Buffer = NULL;
    String->Length = 0;

    if (Unicode)
    {
        String->Buffer = Source;
        /* Length is in bytes */
        String->Length = SourceLength;
        return TRUE;
    }

    if (Source == NULL || SourceLength == 0)
        return TRUE;

    /* Use the console input CP for the conversion */
    Count = MultiByteToWideChar(Console->InputCodePage, 0,
                                Source, SourceLength,
                                NULL, 0);
    if (Count == 0)
        return TRUE;

    String->Buffer = ConsoleAllocHeap(0, Count * sizeof(WCHAR));
    if (String->Buffer == NULL)
        return FALSE;

    Count = MultiByteToWideChar(Console->InputCodePage, 0,
                                Source, SourceLength,
                                String->Buffer, Count);
    String->Length = Count * sizeof(WCHAR);
    return TRUE;
}

static VOID
IntFreeAliasString(PALIAS_STRING String,
                   BOOLEAN  Unicode)
{
    if (!Unicode && String->Buffer != NULL)
        ConsoleFreeHeap(String->Buffer);
}

/* Compares without the case of the letters, as RtlCompareUnicodeString() does */
static INT
IntCompareAliasStrings(PALIAS_STRING String1,
                       PALIAS_STRING String2)
{
    ULONG Length1 = String1->Length / sizeof(WCHAR);
    ULONG Length2 = String2->Length / sizeof(WCHAR);
    ULONG i;
    INT Diff;

    for (i = 0; i < min(Length1, Length2); i++)
    {
        Diff = (INT)RtlUpcaseUnicodeChar(String1->Buffer[i]) -
               (INT)RtlUpcaseUnicodeChar(String2->Buffer[i]);
        if (Diff) return Diff;
    }

    return (INT)Length1 - (INT)Length2;
}

static PALIAS_HEADER
IntFindAliasHeader(PCONSRV_CONSOLE Console,
                   PVOID    ExeName,
                   USHORT   ExeLength,
                   BOOLEAN  UnicodeExe)
{
    ALIAS_STRING ExeNameU;

    PALIAS_HEADER RootHeader = Console->Aliases;
    INT Diff;

    if (ExeName == NULL) return NULL;

    if (!IntGetAliasString(Console, ExeName, ExeLength, UnicodeExe, &ExeNameU))
        return NULL;

    while (RootHeader)
    {
        Diff = IntCompareAliasStrings(&RootHeader->ExeName, &ExeNameU);
        if (Diff == 0) break;
        if (Diff > 0)
        {
            RootHeader = NULL;
            break;
        }

        RootHeader = RootHeader->Next;
    }

    IntFreeAliasString(&ExeNameU, UnicodeExe);
    return RootHeader;
}

static PALIAS_HEADER
IntCreateAliasHeader(PCONSRV_CONSOLE Console,
                     PVOID    ExeName,
                     USHORT   ExeLength,
                     BOOLEAN  UnicodeExe)
{
    ALIAS_STRING ExeNameU;

    PALIAS_HEADER Entry;

    if (ExeName == NULL) return NULL;

    if (!IntGetAliasString(Console, ExeName, ExeLength, UnicodeExe, &ExeNameU))
        return NULL;

    Entry = ConsoleAllocHeap(0, sizeof(ALIAS_HEADER) + ExeNameU.Length);
    if (Entry)
    {
        Entry->ExeName.Buffer = (PWCHAR)(Entry + 1);
        Entry->ExeName.Length = ExeNameU.Length;
        RtlCopyMemory(Entry->ExeName.Buffer, ExeNameU.Buffer, ExeNameU.Length);

        Entry->Data = NULL;
        Entry->Next = NULL;
    }

    IntFreeAliasString(&ExeNameU, UnicodeExe);
    return Entry;
}

static VOID
IntInsertAliasHeader(PALIAS_HEADER* RootHeader,
                     PALIAS_HEADER  NewHeader)
{
    PALIAS_HEADER CurrentHeader;
    PALIAS_HEADER *LastLink = RootHeader;
    INT Diff;

    while ((CurrentHeader = *LastLink) != NULL)
    {
        Diff = IntCompareAliasStrings(&NewHeader->ExeName, &CurrentHeader->ExeName);
        if (Diff < 0) break;

        LastLink = &CurrentHeader->Next;
    }

    *LastLink = NewHeader;
    NewHeader->Next = CurrentHeader;
}

static PALIAS_ENTRY
IntGetAliasEntry(PCONSRV_CONSOLE Console,
                 PALIAS_HEADER Header,
                 PVOID    Source,
                 USHORT   SourceLength,
                 BOOLEAN  Unicode)
{
    ALIAS_STRING SourceU;

    PALIAS_ENTRY Entry;

    if (Header == NULL || Source == NULL) return NULL;

    if (!IntGetAliasString(Console, Source, SourceLength, Unicode, &SourceU))
        return NULL;

    /* The aliases are in the order in which they were added */
    for (Entry = Header->Data; Entry; Entry = Entry->Next)
    {
        if (IntCompareAliasStrings(&Entry->Source, &SourceU) == 0)
            break;
    }

    IntFreeAliasString(&SourceU, Unicode);
    return Entry;
}

static PALIAS_ENTRY
IntCreateAliasEntry(PCONSRV_CONSOLE Console,
                    PVOID    Source,
                    USHORT   SourceLength,
                    PVOID    Target,
                    USHORT   TargetLength,
                    BOOLEAN  Unicode)
{
    ALIAS_STRING SourceU;
    ALIAS_STRING TargetU;

    PALIAS_ENTRY Entry;

    if (!IntGetAliasString(Console, Source, SourceLength, Unicode, &SourceU))
        return NULL;

    if (!IntGetAliasString(Console, Target, TargetLength, Unicode, &TargetU))
    {
        IntFreeAliasString(&SourceU, Unicode);
        return NULL;
    }

    Entry = ConsoleAllocHeap(0, sizeof(ALIAS_ENTRY) +
                                SourceU.Length + TargetU.Length);
    if (Entry)
    {
        Entry->Source.Buffer = (PWCHAR)(Entry + 1);
        Entry->Source.Length = SourceU.Length;
        RtlCopyMemory(Entry->Source.Buffer, SourceU.Buffer, SourceU.Length);

        Entry->Target.Buffer = (PWCHAR)((ULONG_PTR)Entry->Source.Buffer + Entry->Source.Length);
        Entry->Target.Length = TargetU.Length;
        RtlCopyMemory(Entry->Target.Buffer, TargetU.Buffer, TargetU.Length);

        Entry->Next = NULL;
    }

    IntFreeAliasString(&TargetU, Unicode);
    IntFreeAliasString(&SourceU, Unicode);
    return Entry;
}

/*
 * Adds the alias at the end of the list, or puts it in the place of the alias
 * of the same name. That name keeps the case in which it was added first.
 */
static VOID
IntInsertAliasEntry(PALIAS_HEADER Header,
                    PALIAS_ENTRY  NewEntry)
{
    PALIAS_ENTRY CurrentEntry;
    PALIAS_ENTRY *LastLink = &Header->Data;

    while ((CurrentEntry = *LastLink) != NULL)
    {
        if (IntCompareAliasStrings(&NewEntry->Source, &CurrentEntry->Source) == 0)
        {
            /* Equal names have the same number of characters; only a length in bytes can be odd */
            RtlCopyMemory(NewEntry->Source.Buffer,
                          CurrentEntry->Source.Buffer,
                          min(NewEntry->Source.Length, CurrentEntry->Source.Length));
            NewEntry->Next = CurrentEntry->Next;
            *LastLink = NewEntry;
            ConsoleFreeHeap(CurrentEntry);
            return;
        }

        LastLink = &CurrentEntry->Next;
    }

    *LastLink = NewEntry;
}

static VOID
IntDeleteAliasEntry(PALIAS_HEADER Header,
                    PALIAS_ENTRY  Entry)
{
    PALIAS_ENTRY *LastLink = &Header->Data;
    PALIAS_ENTRY CurEntry;

    while ((CurEntry = *LastLink) != NULL)
    {
        if (CurEntry == Entry)
        {
            *LastLink = Entry->Next;
            ConsoleFreeHeap(Entry);
            return;
        }
        LastLink = &CurEntry->Next;
    }
}

static SIZE_T
IntAliasHeaderBytes(PALIAS_HEADER Header)
{
    return sizeof(*Header) + Header->ExeName.Length;
}

static SIZE_T
IntAliasEntryBytes(PALIAS_ENTRY Entry)
{
    return sizeof(*Entry) + (SIZE_T)Entry->Source.Length + Entry->Target.Length;
}

/* The bytes that all aliases and program names of a console take */
static SIZE_T
IntAllAliasBytes(PCONSRV_CONSOLE Console)
{
    PALIAS_HEADER Header;
    PALIAS_ENTRY Entry;
    SIZE_T Bytes = 0;

    for (Header = Console->Aliases; Header; Header = Header->Next)
    {
        Bytes += IntAliasHeaderBytes(Header);
        for (Entry = Header->Data; Entry; Entry = Entry->Next)
            Bytes += IntAliasEntryBytes(Entry);
    }

    return Bytes;
}

/* The length in bytes of the list of the executables: in the console input code page when it is not Unicode */
static UINT
IntGetConsoleAliasesExesLength(PCONSRV_CONSOLE Console,
                               PALIAS_HEADER RootHeader,
                               BOOLEAN IsUnicode)
{
    UINT Length = 0;

    while (RootHeader)
    {
        if (IsUnicode)
            Length += RootHeader->ExeName.Length + sizeof(WCHAR); // NULL-termination
        else
            Length += IntAnsiLength(Console, RootHeader->ExeName.Buffer, RootHeader->ExeName.Length) + 1;
        RootHeader = RootHeader->Next;
    }

    return Length;
}

/* The length in bytes of the list of the aliases: in the console input code page when it is not Unicode */
static UINT
IntGetAllConsoleAliasesLength(PCONSRV_CONSOLE Console,
                              PALIAS_HEADER Header,
                              BOOLEAN IsUnicode)
{
    UINT Length = 0;
    PALIAS_ENTRY CurEntry = Header->Data;

    while (CurEntry)
    {
        if (IsUnicode)
        {
            Length += CurEntry->Source.Length;
            Length += CurEntry->Target.Length;
            Length += 2 * sizeof(WCHAR); // '=' and NULL-termination
        }
        else
        {
            Length += IntAnsiLength(Console, CurEntry->Source.Buffer, CurEntry->Source.Length);
            Length += IntAnsiLength(Console, CurEntry->Target.Buffer, CurEntry->Target.Length);
            Length += 2; // '=' and NULL-termination
        }
        CurEntry = CurEntry->Next;
    }

    return Length;
}

VOID
IntDeleteAllAliases(PCONSRV_CONSOLE Console)
{
    PALIAS_HEADER Header, NextHeader;
    PALIAS_ENTRY Entry, NextEntry;

    for (Header = Console->Aliases; Header; Header = NextHeader)
    {
        NextHeader = Header->Next;
        for (Entry = Header->Data; Entry; Entry = NextEntry)
        {
            NextEntry = Entry->Next;
            ConsoleFreeHeap(Entry);
        }
        ConsoleFreeHeap(Header);
    }
}


/* PUBLIC SERVER APIS *********************************************************/

/* API_NUMBER: ConsolepAddAlias */
CON_API(SrvAddConsoleAlias,
        CONSOLE_ADDGETALIAS, ConsoleAliasRequest)
{
    PALIAS_HEADER Header;
    PALIAS_ENTRY Entry;
    PVOID lpTarget;

    if ( !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&ConsoleAliasRequest->Source,
                                   ConsoleAliasRequest->SourceLength,
                                   sizeof(BYTE))                    ||
         !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&ConsoleAliasRequest->Target,
                                   ConsoleAliasRequest->TargetLength,
                                   sizeof(BYTE))                    ||
         !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&ConsoleAliasRequest->ExeName,
                                   ConsoleAliasRequest->ExeLength,
                                   sizeof(BYTE)) )
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* An alias has a name */
    if (ConsoleAliasRequest->SourceLength == 0)
        return STATUS_INVALID_PARAMETER;

    lpTarget = (ConsoleAliasRequest->TargetLength != 0 ? ConsoleAliasRequest->Target : NULL);

    Header = IntFindAliasHeader(Console,
                                ConsoleAliasRequest->ExeName,
                                ConsoleAliasRequest->ExeLength,
                                ConsoleAliasRequest->Unicode2);
    if (lpTarget == NULL) // Delete the entry
    {
        /* It is no error when the executable has no alias of this name, or none at all */
        Entry = IntGetAliasEntry(Console, Header,
                                 ConsoleAliasRequest->Source,
                                 ConsoleAliasRequest->SourceLength,
                                 ConsoleAliasRequest->Unicode);
        if (Entry)
            IntDeleteAliasEntry(Header, Entry);
    }
    else // Add the entry
    {
        PALIAS_HEADER NewHeader = NULL;
        PALIAS_ENTRY Replaced;
        SIZE_T Bytes;

        Entry = IntCreateAliasEntry(Console,
                                    ConsoleAliasRequest->Source,
                                    ConsoleAliasRequest->SourceLength,
                                    ConsoleAliasRequest->Target,
                                    ConsoleAliasRequest->TargetLength,
                                    ConsoleAliasRequest->Unicode);
        if (!Entry)
            return STATUS_NO_MEMORY;

        Bytes = IntAllAliasBytes(Console) + IntAliasEntryBytes(Entry);

        if (!Header)
        {
            NewHeader = IntCreateAliasHeader(Console,
                                             ConsoleAliasRequest->ExeName,
                                             ConsoleAliasRequest->ExeLength,
                                             ConsoleAliasRequest->Unicode2);
            if (!NewHeader)
            {
                ConsoleFreeHeap(Entry);
                return STATUS_NO_MEMORY;
            }

            Bytes += IntAliasHeaderBytes(NewHeader);
        }
        else
        {
            /* The alias of the same name goes when the new one comes */
            Replaced = IntGetAliasEntry(Console, Header,
                                        ConsoleAliasRequest->Source,
                                        ConsoleAliasRequest->SourceLength,
                                        ConsoleAliasRequest->Unicode);
            if (Replaced)
                Bytes -= IntAliasEntryBytes(Replaced);
        }

        /* An add that does not fit leaves the lists as they are */
        if (Bytes > MAX_ALIAS_BYTES)
        {
            if (NewHeader) ConsoleFreeHeap(NewHeader);
            ConsoleFreeHeap(Entry);
            return STATUS_NO_MEMORY;
        }

        if (NewHeader)
        {
            IntInsertAliasHeader(&Console->Aliases, NewHeader);
            Header = NewHeader;
        }

        IntInsertAliasEntry(Header, Entry);
    }

    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepGetAlias */
CON_API(SrvGetConsoleAlias,
        CONSOLE_ADDGETALIAS, ConsoleAliasRequest)
{
    PALIAS_HEADER Header;
    PALIAS_ENTRY Entry;
    UINT Length;
    PVOID lpTarget;

    if ( !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&ConsoleAliasRequest->Source,
                                   ConsoleAliasRequest->SourceLength,
                                   sizeof(BYTE))                    ||
         !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&ConsoleAliasRequest->Target,
                                   ConsoleAliasRequest->TargetLength,
                                   sizeof(BYTE))                    ||
         !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&ConsoleAliasRequest->ExeName,
                                   ConsoleAliasRequest->ExeLength,
                                   sizeof(BYTE)) )
    {
        return STATUS_INVALID_PARAMETER;
    }

    lpTarget = ConsoleAliasRequest->Target;

    if (ConsoleAliasRequest->ExeLength == 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Header = IntFindAliasHeader(Console,
                                ConsoleAliasRequest->ExeName,
                                ConsoleAliasRequest->ExeLength,
                                ConsoleAliasRequest->Unicode2);
    if (!Header)
        return STATUS_UNSUCCESSFUL;

    Entry = IntGetAliasEntry(Console, Header,
                             ConsoleAliasRequest->Source,
                             ConsoleAliasRequest->SourceLength,
                             ConsoleAliasRequest->Unicode);
    if (!Entry)
        return STATUS_UNSUCCESSFUL;

    if (ConsoleAliasRequest->Unicode)
    {
        Length = Entry->Target.Length + sizeof(WCHAR);
        if (Length > ConsoleAliasRequest->TargetLength)
        {
            /* The caller gets the size of its buffer in whole characters */
            ConsoleAliasRequest->TargetLength &= ~(sizeof(WCHAR) - 1);
            return STATUS_BUFFER_TOO_SMALL;
        }

        RtlCopyMemory(lpTarget, Entry->Target.Buffer, Entry->Target.Length);
        RtlZeroMemory((PUCHAR)lpTarget + Entry->Target.Length, sizeof(WCHAR));
        ConsoleAliasRequest->TargetLength = Length;
    }
    else
    {
        /* The length in the console input code page, with the NULL-termination */
        Length = IntAnsiLength(Console, Entry->Target.Buffer, Entry->Target.Length) + 1;
        if (Length > ConsoleAliasRequest->TargetLength)
        {
            /* The caller gets the double of the size of its buffer, if the request can describe it */
            if (ConsoleAliasRequest->TargetLength > MAXUSHORT / 2)
                return STATUS_INTEGER_OVERFLOW;

            ConsoleAliasRequest->TargetLength *= 2;
            return STATUS_BUFFER_TOO_SMALL;
        }

        IntUnicodeToAnsi(Console,
                         Entry->Target.Buffer, Entry->Target.Length,
                         lpTarget, Length - 1);
        ((PCHAR)lpTarget)[Length - 1] = '\0';
        ConsoleAliasRequest->TargetLength = Length;
    }

    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepGetAliases */
CON_API(SrvGetConsoleAliases,
        CONSOLE_GETALLALIASES, GetAllAliasesRequest)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG BytesWritten = 0;
    PALIAS_HEADER Header;

    if ( !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID)&GetAllAliasesRequest->ExeName,
                                   GetAllAliasesRequest->ExeLength,
                                   sizeof(BYTE))                    ||
         !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID)&GetAllAliasesRequest->AliasesBuffer,
                                   GetAllAliasesRequest->AliasesBufferLength,
                                   sizeof(BYTE)) )
    {
        return STATUS_INVALID_PARAMETER;
    }

    Header = IntFindAliasHeader(Console,
                                GetAllAliasesRequest->ExeName,
                                GetAllAliasesRequest->ExeLength,
                                GetAllAliasesRequest->Unicode2);
    if (!Header)
    {
        /* The list of an executable without aliases is empty; one without a name is not valid */
        if (GetAllAliasesRequest->ExeLength == 0)
            Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    if (IntGetAllConsoleAliasesLength(Console, Header, GetAllAliasesRequest->Unicode) > GetAllAliasesRequest->AliasesBufferLength)
    {
        Status = STATUS_ALIAS_LIST_TOO_SMALL;
        goto Quit;
    }

    {
        LPSTR  TargetBufferA;
        LPWSTR TargetBufferW;
        UINT TargetBufferLength = GetAllAliasesRequest->AliasesBufferLength;

        PALIAS_ENTRY CurEntry = Header->Data;
        UINT Offset = 0;
        UINT SourceLength, TargetLength;

        if (GetAllAliasesRequest->Unicode)
        {
            TargetBufferW = GetAllAliasesRequest->AliasesBuffer;
            TargetBufferLength /= sizeof(WCHAR);
        }
        else
        {
            TargetBufferA = GetAllAliasesRequest->AliasesBuffer;
        }

        while (CurEntry)
        {
            if (GetAllAliasesRequest->Unicode)
            {
                SourceLength = CurEntry->Source.Length / sizeof(WCHAR);
                TargetLength = CurEntry->Target.Length / sizeof(WCHAR);
            }
            else
            {
                /* The lengths in the console input code page */
                SourceLength = IntAnsiLength(Console, CurEntry->Source.Buffer, CurEntry->Source.Length);
                TargetLength = IntAnsiLength(Console, CurEntry->Target.Buffer, CurEntry->Target.Length);
            }
            if (Offset + TargetLength + SourceLength + 2 > TargetBufferLength)
            {
                Status = STATUS_BUFFER_OVERFLOW;
                break;
            }

            if (GetAllAliasesRequest->Unicode)
            {
                RtlCopyMemory(&TargetBufferW[Offset], CurEntry->Source.Buffer, SourceLength * sizeof(WCHAR));
                Offset += SourceLength;
                TargetBufferW[Offset++] = L'=';
                RtlCopyMemory(&TargetBufferW[Offset], CurEntry->Target.Buffer, TargetLength * sizeof(WCHAR));
                Offset += TargetLength;
                TargetBufferW[Offset++] = L'\0';
            }
            else
            {
                IntUnicodeToAnsi(Console,
                                 CurEntry->Source.Buffer, CurEntry->Source.Length,
                                 &TargetBufferA[Offset], SourceLength);
                Offset += SourceLength;
                TargetBufferA[Offset++] = '=';
                IntUnicodeToAnsi(Console,
                                 CurEntry->Target.Buffer, CurEntry->Target.Length,
                                 &TargetBufferA[Offset], TargetLength);
                Offset += TargetLength;
                TargetBufferA[Offset++] = '\0';
            }

            CurEntry = CurEntry->Next;
        }

        if (GetAllAliasesRequest->Unicode)
            BytesWritten = Offset * sizeof(WCHAR);
        else
            BytesWritten = Offset;
    }

Quit:
    GetAllAliasesRequest->AliasesBufferLength = BytesWritten;

    return Status;
}

/* API_NUMBER: ConsolepGetAliasesLength */
CON_API(SrvGetConsoleAliasesLength,
        CONSOLE_GETALLALIASESLENGTH, GetAllAliasesLengthRequest)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PALIAS_HEADER Header;

    if (!CsrValidateMessageBuffer(ApiMessage,
                                  (PVOID)&GetAllAliasesLengthRequest->ExeName,
                                  GetAllAliasesLengthRequest->ExeLength,
                                  sizeof(BYTE)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Header = IntFindAliasHeader(Console,
                                GetAllAliasesLengthRequest->ExeName,
                                GetAllAliasesLengthRequest->ExeLength,
                                GetAllAliasesLengthRequest->Unicode2);
    if (Header)
    {
        GetAllAliasesLengthRequest->Length =
            IntGetAllConsoleAliasesLength(Console, Header,
                                          GetAllAliasesLengthRequest->Unicode);
        Status = STATUS_SUCCESS;
    }
    else
    {
        GetAllAliasesLengthRequest->Length = 0;
    }

    return Status;
}

/* API_NUMBER: ConsolepGetAliasExes */
CON_API(SrvGetConsoleAliasExes,
        CONSOLE_GETALIASESEXES, GetAliasesExesRequest)
{
    NTSTATUS Status = STATUS_SUCCESS;
    UINT BytesWritten = 0;

    if (!CsrValidateMessageBuffer(ApiMessage,
                                  (PVOID*)&GetAliasesExesRequest->ExeNames,
                                  GetAliasesExesRequest->Length,
                                  sizeof(BYTE)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (IntGetConsoleAliasesExesLength(Console, Console->Aliases, GetAliasesExesRequest->Unicode) > GetAliasesExesRequest->Length)
    {
        Status = STATUS_ALIAS_LIST_TOO_SMALL;
        goto Quit;
    }

    {
        PALIAS_HEADER RootHeader = Console->Aliases;

        LPSTR  TargetBufferA;
        LPWSTR TargetBufferW;
        UINT TargetBufferSize = GetAliasesExesRequest->Length;

        UINT Offset = 0;
        UINT Length;

        if (GetAliasesExesRequest->Unicode)
        {
            TargetBufferW = GetAliasesExesRequest->ExeNames;
            TargetBufferSize /= sizeof(WCHAR);
        }
        else
        {
            TargetBufferA = GetAliasesExesRequest->ExeNames;
        }

        while (RootHeader)
        {
            if (GetAliasesExesRequest->Unicode)
                Length = RootHeader->ExeName.Length / sizeof(WCHAR);
            else
                Length = IntAnsiLength(Console, RootHeader->ExeName.Buffer, RootHeader->ExeName.Length);
            if (Offset + Length + 1 > TargetBufferSize)
            {
                Status = STATUS_BUFFER_OVERFLOW;
                break;
            }

            if (GetAliasesExesRequest->Unicode)
            {
                RtlCopyMemory(&TargetBufferW[Offset], RootHeader->ExeName.Buffer, Length * sizeof(WCHAR));
                Offset += Length;
                TargetBufferW[Offset++] = L'\0';
            }
            else
            {
                IntUnicodeToAnsi(Console,
                                 RootHeader->ExeName.Buffer, RootHeader->ExeName.Length,
                                 &TargetBufferA[Offset], Length);
                Offset += Length;
                TargetBufferA[Offset++] = '\0';
            }

            RootHeader = RootHeader->Next;
        }

        if (GetAliasesExesRequest->Unicode)
            BytesWritten = Offset * sizeof(WCHAR);
        else
            BytesWritten = Offset;
    }

Quit:
    GetAliasesExesRequest->Length = BytesWritten;

    return Status;
}

/* API_NUMBER: ConsolepGetAliasExesLength */
CON_API(SrvGetConsoleAliasExesLength,
        CONSOLE_GETALIASESEXESLENGTH, GetAliasesExesLengthRequest)
{
    GetAliasesExesLengthRequest->Length =
        IntGetConsoleAliasesExesLength(Console, Console->Aliases,
                                       GetAliasesExesLengthRequest->Unicode);

    return STATUS_SUCCESS;
}

/* EOF */
