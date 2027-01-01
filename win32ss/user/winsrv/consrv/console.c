/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/console.c
 * PURPOSE:         Console Management Functions
 * PROGRAMMERS:     Gé van Geldorp
 *                  Jeffrey Morlan
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include "consrv.h"
#include <reactos/buildno.h>

/* This is for COM usage */
#define COBJMACROS
#include <shlobj.h>

#include "../concfg/font.h"
#include <alias.h>
#include <history.h>
#include "procinit.h"

#define NDEBUG
#include <debug.h>


/* GLOBALS ********************************************************************/

// static ULONG CurrentConsoleID = 0;

/* The list of the ConSrv consoles */
static ULONG ConsoleListSize;
static PCONSRV_CONSOLE* ConsoleList;
// static LIST_ENTRY ConDrvConsoleList;
static RTL_RESOURCE ListLock;

#define ConSrvLockConsoleListExclusive()    \
    RtlAcquireResourceExclusive(&ListLock, TRUE)

#define ConSrvLockConsoleListShared()       \
    RtlAcquireResourceShared(&ListLock, TRUE)

#define ConSrvUnlockConsoleList()           \
    RtlReleaseResource(&ListLock)

#if 0
static NTSTATUS
ConDrvInsertConsole(
    IN PCONSOLE Console)
{
    ASSERT(Console);

    /* All went right, so add the console to the list */
    ConSrvLockConsoleListExclusive();

    DPRINT("Insert in the list\n");
    InsertTailList(&ConDrvConsoleList, &Console->ListEntry);

    // FIXME: Move this code to the caller function!!
    /* Get a new console ID */
    _InterlockedExchange((PLONG)&Console->ConsoleID, CurrentConsoleID);
    _InterlockedIncrement((PLONG)&CurrentConsoleID);

    /* Unlock the console list and return success */
    ConSrvUnlockConsoleList();
    return STATUS_SUCCESS;
}
#endif

static NTSTATUS
InsertConsole(
    OUT PHANDLE Handle,
    IN PCONSRV_CONSOLE Console)
{
#define CONSOLE_HANDLES_INCREMENT   2 * 3

    NTSTATUS Status = STATUS_SUCCESS;
    ULONG i = 0;
    PCONSRV_CONSOLE* Block;

    ASSERT( (ConsoleList == NULL && ConsoleListSize == 0) ||
            (ConsoleList != NULL && ConsoleListSize != 0) );

    /* All went right, so add the console to the list */
    ConSrvLockConsoleListExclusive();
    DPRINT("Insert in the list\n");

    if (ConsoleList)
    {
        for (i = 0; i < ConsoleListSize; i++)
        {
            if (ConsoleList[i] == NULL) break;
        }
    }

    if (i >= ConsoleListSize)
    {
        DPRINT("Creation of a new handles table\n");
        /* Allocate a new handles table */
        Block = ConsoleAllocHeap(HEAP_ZERO_MEMORY,
                                 (ConsoleListSize +
                                    CONSOLE_HANDLES_INCREMENT) * sizeof(PCONSRV_CONSOLE));
        if (Block == NULL)
        {
            Status = STATUS_UNSUCCESSFUL;
            goto Quit;
        }

        /* If we previously had a handles table, free it and use the new one */
        if (ConsoleList)
        {
            /* Copy the handles from the old table to the new one */
            RtlCopyMemory(Block,
                          ConsoleList,
                          ConsoleListSize * sizeof(PCONSRV_CONSOLE));
            ConsoleFreeHeap(ConsoleList);
        }
        ConsoleList = Block;
        ConsoleListSize += CONSOLE_HANDLES_INCREMENT;
    }

    ConsoleList[i] = Console;
    *Handle = ULongToHandle((i << 2) | 0x3);

Quit:
    /* Unlock the console list and return status */
    ConSrvUnlockConsoleList();
    return Status;
}

/* Unused */
#if 0
static NTSTATUS
RemoveConsoleByHandle(IN HANDLE Handle)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PCONSRV_CONSOLE Console;

    BOOLEAN ValidHandle = ((HandleToULong(Handle) & 0x3) == 0x3);
    ULONG Index = HandleToULong(Handle) >> 2;

    if (!ValidHandle) return STATUS_INVALID_HANDLE;

    ASSERT( (ConsoleList == NULL && ConsoleListSize == 0) ||
            (ConsoleList != NULL && ConsoleListSize != 0) );

    /* Remove the console from the list */
    ConSrvLockConsoleListExclusive();

    if (Index >= ConsoleListSize ||
        (Console = ConsoleList[Index]) == NULL)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    ConsoleList[Index] = NULL;

Quit:
    /* Unlock the console list and return status */
    ConSrvUnlockConsoleList();
    return Status;
}
#endif

static NTSTATUS
RemoveConsoleByPointer(IN PCONSRV_CONSOLE Console)
{
    ULONG i = 0;

    if (!Console) return STATUS_INVALID_PARAMETER;

    ASSERT( (ConsoleList == NULL && ConsoleListSize == 0) ||
            (ConsoleList != NULL && ConsoleListSize != 0) );

    /* Remove the console from the list */
    ConSrvLockConsoleListExclusive();

    if (ConsoleList)
    {
        for (i = 0; i < ConsoleListSize; i++)
        {
            if (ConsoleList[i] == Console) ConsoleList[i] = NULL;
        }
    }

    /* Unlock the console list and return */
    ConSrvUnlockConsoleList();
    return STATUS_SUCCESS;
}

#if 0
static NTSTATUS
RemoveConsole(IN PCONSOLE Console)
{
    // ASSERT(Console);
    if (!Console) return STATUS_INVALID_PARAMETER;

    /* Remove the console from the list */
    ConSrvLockConsoleListExclusive();

    RemoveEntryList(&Console->ListEntry);

    /* Unlock the console list and return success */
    ConSrvUnlockConsoleList();
    return STATUS_SUCCESS;
}
#endif


/* PRIVATE FUNCTIONS **********************************************************/

// Adapted from reactos/lib/rtl/unicode.c, RtlCreateUnicodeString line 2180
static BOOLEAN
ConsoleCreateUnicodeString(IN OUT PUNICODE_STRING UniDest,
                           IN PCWSTR Source)
{
    SIZE_T Size = (wcslen(Source) + 1) * sizeof(WCHAR);
    if (Size > MAXUSHORT) return FALSE;

    UniDest->Buffer = ConsoleAllocHeap(HEAP_ZERO_MEMORY, Size);
    if (UniDest->Buffer == NULL) return FALSE;

    RtlCopyMemory(UniDest->Buffer, Source, Size);
    UniDest->MaximumLength = (USHORT)Size;
    UniDest->Length = (USHORT)Size - sizeof(WCHAR);

    return TRUE;
}

// Adapted from reactos/lib/rtl/unicode.c, RtlFreeUnicodeString line 431
static VOID
ConsoleFreeUnicodeString(IN PUNICODE_STRING UnicodeString)
{
    if (UnicodeString->Buffer)
    {
        ConsoleFreeHeap(UnicodeString->Buffer);
        RtlZeroMemory(UnicodeString, sizeof(UNICODE_STRING));
    }
}


static BOOLEAN
ConsoleTitleCreate(IN OUT PCONSOLE_TITLE Title,
                   IN PCWSTR Source)
{
    SIZE_T Size = (wcslen(Source) + 1) * sizeof(WCHAR);

    Title->Buffer = ConsoleAllocHeap(HEAP_ZERO_MEMORY, Size);
    if (Title->Buffer == NULL) return FALSE;

    RtlCopyMemory(Title->Buffer, Source, Size);
    Title->MaximumLength = (ULONG)Size;
    Title->Length = (ULONG)Size - sizeof(WCHAR);

    return TRUE;
}

static VOID
ConsoleTitleFree(IN PCONSOLE_TITLE Title)
{
    if (Title->Buffer)
    {
        ConsoleFreeHeap(Title->Buffer);
        RtlZeroMemory(Title, sizeof(*Title));
    }
}


/* CONSOLE VALIDATION FUNCTIONS ***********************************************/

/*
 * Frees the console allocation. The console must have been removed from the
 * console list, its terminal and buffers destroyed, and nobody may use it again.
 */
static VOID
ConSrvFreeConsole(IN PCONSRV_CONSOLE Console)
{
    ConsoleFreeHeap(Console);
}

/*
 * Drops the lookup count taken by ConSrvValidateConsole. If the console was
 * deleted in the meantime and this was the last lookup, it frees the memory.
 * A validation that succeeded left the console running and locked, so the
 * deletion (which has to enter its lock first) cannot have completed.
 */
static VOID
ConSrvEndConsoleLookup(IN PCONSRV_CONSOLE Console)
{
    if (_InterlockedDecrement(&Console->LookupState) == CONSRV_CONSOLE_DELETED)
        ConSrvFreeConsole(Console);
}

BOOLEAN NTAPI
ConSrvValidateConsole(OUT PCONSRV_CONSOLE* Console,
                      IN HANDLE ConsoleHandle,
                      IN CONSOLE_STATE ExpectedState,
                      IN BOOLEAN LockConsole)
{
    BOOLEAN RetVal = FALSE;
    PCONSRV_CONSOLE ValidatedConsole;

    BOOLEAN ValidHandle = ((HandleToULong(ConsoleHandle) & 0x3) == 0x3);
    ULONG Index = HandleToULong(ConsoleHandle) >> 2;

    if (!ValidHandle) return FALSE;

    if (!Console) return FALSE;
    *Console = NULL;

    /*
     * Forbid creation or deletion of consoles when
     * checking for the existence of a console.
     */
    ConSrvLockConsoleListShared();

    if (Index >= ConsoleListSize ||
        (ValidatedConsole = ConsoleList[Index]) == NULL)
    {
        /* Unlock the console list and return */
        ConSrvUnlockConsoleList();
        return FALSE;
    }

    ValidatedConsole = ConsoleList[Index];

    /*
     * Keep the allocation alive while we validate it: the console can be
     * deleted as soon as the list is unlocked. A console that is no longer in
     * the list gets no new lookups, so the deleting thread only has to wait for
     * the lookups that are already counted here.
     */
    _InterlockedIncrement(&ValidatedConsole->LookupState);

    /* Unlock the console list */
    ConSrvUnlockConsoleList();

    RetVal = ConDrvValidateConsoleUnsafe((PCONSOLE)ValidatedConsole,
                                         ExpectedState,
                                         LockConsole);
    if (RetVal) *Console = ValidatedConsole;

    /* We are done with the lookup; free the console if it was deleted meanwhile */
    ConSrvEndConsoleLookup(ValidatedConsole);

    return RetVal;
}

NTSTATUS
ConSrvGetConsole(IN PCONSOLE_PROCESS_DATA ProcessData,
                 OUT PCONSRV_CONSOLE* Console,
                 IN BOOLEAN LockConsole)
{
    NTSTATUS Status = STATUS_INVALID_HANDLE;
    PCONSRV_CONSOLE GrabConsole;

    // if (Console == NULL) return STATUS_INVALID_PARAMETER;
    ASSERT(Console);
    *Console = NULL;

    if (ConSrvValidateConsole(&GrabConsole,
                              ProcessData->ConsoleHandle,
                              CONSOLE_RUNNING,
                              LockConsole))
    {
        _InterlockedIncrement(&GrabConsole->ReferenceCount);
        *Console = GrabConsole;
        Status = STATUS_SUCCESS;
    }

    return Status;
}

VOID
ConSrvReleaseConsole(IN PCONSRV_CONSOLE Console,
                     IN BOOLEAN IsConsoleLocked)
{
    LONG RefCount = 0;

    if (!Console) return;
    // if (Console->ReferenceCount == 0) return; // This shouldn't happen
    ASSERT(Console->ReferenceCount > 0);

    /* The console must be locked */
    // ASSERT(Console_locked);

    /*
     * Decrement the reference count. Save the new value too,
     * because Console->ReferenceCount might be modified after
     * the console gets unlocked but before we check whether we
     * can destroy it.
     */
    RefCount = _InterlockedDecrement(&Console->ReferenceCount);

    /* Unlock the console if needed */
    if (IsConsoleLocked) LeaveCriticalSection(&Console->Lock);

    /* Delete the console if needed */
    if (RefCount <= 0) ConSrvDeleteConsole(Console);
}


/* CONSOLE INITIALIZATION FUNCTIONS *******************************************/

/*
 * Make a string of Length bytes, in the server's own copy, end within those
 * bytes: a string without a NUL there is cut at its last whole character.
 * FALSE for a NULL string or one shorter than one character.
 */
BOOLEAN
ConSrvTerminateString(IN OUT PWSTR String,
                      IN ULONG Length)
{
    ULONG Count, i;

    if (String == NULL || Length < sizeof(WCHAR)) return FALSE;
    Count = Length / sizeof(WCHAR);
    for (i = 0; i < Count; ++i)
    {
        if (String[i] == UNICODE_NULL) return TRUE;
    }
    String[Count - 1] = UNICODE_NULL;
    return TRUE;
}

static VOID
ConSrvInitCtrlEvents(VOID);

VOID NTAPI
ConSrvInitConsoleSupport(VOID)
{
    DPRINT("CONSRV: ConSrvInitConsoleSupport()\n");

    /* Initialize the console list and its lock */
    ConsoleListSize = 0;
    ConsoleList = NULL;
    // InitializeListHead(&ConDrvConsoleList);
    RtlInitializeResource(&ListLock);

    ConSrvInitCtrlEvents();

    /* Should call LoadKeyboardLayout */
}

NTSTATUS NTAPI
ConSrvInitTerminal(IN OUT PTERMINAL Terminal,
                   IN OUT PCONSOLE_STATE_INFO ConsoleInfo,
                   IN OUT PCONSOLE_INIT_INFO ConsoleInitInfo,
                   IN HANDLE ConsoleLeaderProcessHandle);
NTSTATUS NTAPI
ConSrvDeinitTerminal(IN OUT PTERMINAL Terminal);


static BOOL
LoadShellLinkConsoleInfo(IN OUT PCONSOLE_STATE_INFO ConsoleInfo,
                         IN OUT PCONSOLE_INIT_INFO ConsoleInitInfo)
{
#define PATH_SEPARATOR L'\\'

    BOOL    RetVal   = FALSE;
    HRESULT hRes     = S_OK;
    SIZE_T  Length   = 0;
    LPWSTR  LinkName = NULL;
    LPWSTR  IconPath = NULL;
    WCHAR   Buffer[MAX_PATH + 1];

    ConsoleInitInfo->ConsoleStartInfo->IconIndex = 0;

    if ((ConsoleInitInfo->ConsoleStartInfo->dwStartupFlags & STARTF_TITLEISLINKNAME) == 0)
    {
        // return FALSE; // FIXME!! (for icon loading)
        RetVal = TRUE;
        goto Finish;
    }

    /* 1- Find the last path separator if any */
    LinkName = wcsrchr(ConsoleInfo->ConsoleTitle, PATH_SEPARATOR);
    if (LinkName == NULL)
        LinkName = ConsoleInfo->ConsoleTitle;
    else
        ++LinkName; // Skip the path separator

    /* 2- Check for the link extension. The name ".lnk" is considered invalid. */
    Length = wcslen(LinkName);
    if ( (Length <= 4) || (_wcsicmp(LinkName + (Length - 4), L".lnk") != 0) )
        return FALSE;

    /* 3- It may be a link. Try to retrieve some properties */
    hRes = CoInitialize(NULL);
    if (SUCCEEDED(hRes))
    {
        /* Get a pointer to the IShellLink interface */
        IShellLinkW* pshl = NULL;
        hRes = CoCreateInstance(&CLSID_ShellLink,
                                NULL,
                                CLSCTX_INPROC_SERVER,
                                &IID_IShellLinkW,
                                (LPVOID*)&pshl);
        if (SUCCEEDED(hRes))
        {
            /* Get a pointer to the IPersistFile interface */
            IPersistFile* ppf = NULL;
            hRes = IPersistFile_QueryInterface(pshl, &IID_IPersistFile, (LPVOID*)&ppf);
            if (SUCCEEDED(hRes))
            {
                /* Load the shortcut */
                hRes = IPersistFile_Load(ppf, ConsoleInfo->ConsoleTitle, STGM_READ);
                if (SUCCEEDED(hRes))
                {
                    /*
                     * Finally we can get the properties !
                     * Update the old ones if needed.
                     */
                    INT ShowCmd = 0;
                    // WORD HotKey = 0;

                    /* Reset the name of the console with the name of the shortcut */
                    Length = min(/*Length*/ Length - 4, // 4 == len(".lnk")
                                 CONSOLE_STATE_INFO_TITLE_CCH(ConsoleInfo->cbSize));
                    wcsncpy(ConsoleInfo->ConsoleTitle, LinkName, Length);
                    ConsoleInfo->ConsoleTitle[Length] = UNICODE_NULL;

                    /* Get the window showing command */
                    hRes = IShellLinkW_GetShowCmd(pshl, &ShowCmd);
                    if (SUCCEEDED(hRes)) ConsoleInitInfo->ConsoleStartInfo->wShowWindow = (WORD)ShowCmd;

                    /* Get the hotkey */
                    // hRes = pshl->GetHotkey(&ShowCmd);
                    // if (SUCCEEDED(hRes)) ConsoleInitInfo->ConsoleStartInfo->HotKey = HotKey;

                    /* Get the icon location, if any */
                    hRes = IShellLinkW_GetIconLocation(pshl,
                                                       Buffer,
                                                       sizeof(Buffer)/sizeof(Buffer[0]) - 1, // == MAX_PATH
                                                       &ConsoleInitInfo->ConsoleStartInfo->IconIndex);
                    if (!SUCCEEDED(hRes))
                    {
                        ConsoleInitInfo->ConsoleStartInfo->IconIndex = 0;
                    }
                    else
                    {
                        IconPath = Buffer;
                    }

                    // FIXME: Since we still don't load console properties from the shortcut,
                    // return false. When this will be done, we will return true instead.
                    RetVal = TRUE; // FALSE;
                }
                IPersistFile_Release(ppf);
            }
            IShellLinkW_Release(pshl);
        }
        CoUninitialize();
    }

Finish:

    if (RetVal)
    {
        /* Get the associated icon, if any */
        if (IconPath == NULL)
        {
            // Question: How to retrieve the full path name
            // of the app we are going to run??
            Length = RtlDosSearchPath_U(ConsoleInitInfo->CurDir,
                                        ConsoleInitInfo->AppName,
                                        NULL,
                                        sizeof(Buffer),
                                        Buffer,
                                        NULL);
            if (Length > 0 && Length < sizeof(Buffer))
                IconPath = Buffer;
            else
                IconPath = ConsoleInitInfo->AppName;

            // ConsoleInitInfo->ConsoleStartInfo->IconIndex = 0;
        }
        DPRINT("IconPath = '%S' ; IconIndex = %lu\n",
               IconPath, ConsoleInitInfo->ConsoleStartInfo->IconIndex);
        if (IconPath && *IconPath)
        {
            HICON hIcon = NULL, hIconSm = NULL;
            /*
             * FIXME!! Because of a strange bug we have in PrivateExtractIconExW
             * (see r65683 for more details), we cannot use this API to extract
             * at the same time the large and small icons from the app.
             * Instead we just use PrivateExtractIconsW.
             *
            PrivateExtractIconExW(IconPath,
                                  ConsoleInitInfo->ConsoleStartInfo->IconIndex,
                                  &hIcon,
                                  &hIconSm,
                                  1);
             */
            PrivateExtractIconsW(IconPath,
                                 ConsoleInitInfo->ConsoleStartInfo->IconIndex,
                                 32, 32,
                                 &hIcon, NULL, 1, LR_COPYFROMRESOURCE);
            PrivateExtractIconsW(IconPath,
                                 ConsoleInitInfo->ConsoleStartInfo->IconIndex,
                                 16, 16,
                                 &hIconSm, NULL, 1, LR_COPYFROMRESOURCE);

            DPRINT("hIcon = 0x%p ; hIconSm = 0x%p\n", hIcon, hIconSm);
            if (hIcon   != NULL) ConsoleInitInfo->ConsoleStartInfo->hIcon   = hIcon;
            if (hIconSm != NULL) ConsoleInitInfo->ConsoleStartInfo->hIconSm = hIconSm;
        }
    }

    // FIXME: See the previous FIXME above.
    RetVal = FALSE;

    return RetVal;
}

/*
 * Who can use a console. A console shows what its programs write and takes the keys for them, so it
 * is guarded like an object that the program which made it creates: by the default access list of
 * that program and by its integrity level. Administrators can use it as well, also when it is one of
 * another account. Who joins a console needs the right to read it.
 */
#define CONSOLE_ACCESS_JOIN     0x0001
#define CONSOLE_ACCESS_WRITE    0x0002
#define CONSOLE_ACCESS_ALL      (CONSOLE_ACCESS_JOIN | CONSOLE_ACCESS_WRITE)

static GENERIC_MAPPING ConsoleMapping =
{
    STANDARD_RIGHTS_READ | CONSOLE_ACCESS_JOIN,
    STANDARD_RIGHTS_WRITE | CONSOLE_ACCESS_WRITE,
    STANDARD_RIGHTS_EXECUTE,
    STANDARD_RIGHTS_REQUIRED | CONSOLE_ACCESS_ALL
};

/* The default access list of the token, and the administrators. NULL in the list: everybody has all rights */
static NTSTATUS
CreateConsoleDacl(IN HANDLE TokenHandle,
                  OUT PACL *NewDacl)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    ULONG AdminsBuffer[(FIELD_OFFSET(SID, SubAuthority) + 2 * sizeof(ULONG)) / sizeof(ULONG)];
    PSID Admins = (PSID)AdminsBuffer;
    PTOKEN_DEFAULT_DACL Default;
    ACL_SIZE_INFORMATION Size;
    ULONG Length = 0, DaclLength;
    NTSTATUS Status;

    *NewDacl = NULL;
    Status = NtQueryInformationToken(TokenHandle, TokenDefaultDacl, NULL, 0, &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL)
        return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;
    Default = ConsoleAllocHeap(0, Length);
    if (!Default)
        return STATUS_NO_MEMORY;

    Status = NtQueryInformationToken(TokenHandle, TokenDefaultDacl, Default, Length, &Length);
    if (NT_SUCCESS(Status) && Default->DefaultDacl)
        Status = RtlQueryInformationAcl(Default->DefaultDacl, &Size, sizeof(Size), AclSizeInformation);
    if (!NT_SUCCESS(Status) || !Default->DefaultDacl)
        goto Quit;

    RtlInitializeSid(Admins, &NtAuthority, 2);
    *RtlSubAuthoritySid(Admins, 0) = SECURITY_BUILTIN_DOMAIN_RID;
    *RtlSubAuthoritySid(Admins, 1) = DOMAIN_ALIAS_RID_ADMINS;

    DaclLength = Size.AclBytesInUse + FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + RtlLengthSid(Admins);
    *NewDacl = ConsoleAllocHeap(0, DaclLength);
    if (!*NewDacl)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }
    Status = RtlCreateAcl(*NewDacl, DaclLength, Default->DefaultDacl->AclRevision);
    if (NT_SUCCESS(Status) && Size.AceCount)
    {
        Status = RtlAddAce(*NewDacl, Default->DefaultDacl->AclRevision, MAXULONG,
                           Default->DefaultDacl + 1, Size.AclBytesInUse - sizeof(ACL));
    }
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(*NewDacl, Default->DefaultDacl->AclRevision, GENERIC_ALL, Admins);
    if (!NT_SUCCESS(Status))
    {
        ConsoleFreeHeap(*NewDacl);
        *NewDacl = NULL;
    }

Quit:
    ConsoleFreeHeap(Default);
    return Status;
}

static NTSTATUS
CreateConsoleSecurity(IN HANDLE ProcessHandle,
                      OUT PSECURITY_DESCRIPTOR *Security)
{
    union
    {
        TOKEN_MANDATORY_LABEL Label;
        UCHAR Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    } Level;
    union
    {
        ACL Acl;
        UCHAR Buffer[sizeof(ACL) + sizeof(SYSTEM_MANDATORY_LABEL_ACE) + SECURITY_MAX_SID_SIZE];
    } Sacl;
    SECURITY_DESCRIPTOR Descriptor;
    HANDLE TokenHandle;
    PACL Dacl = NULL;
    ULONG Length;
    NTSTATUS Status;

    *Security = NULL;
    Status = NtOpenProcessToken(ProcessHandle, TOKEN_QUERY, &TokenHandle);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtQueryInformationToken(TokenHandle, TokenIntegrityLevel, &Level, sizeof(Level), &Length);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(&Sacl.Acl, sizeof(Sacl), ACL_REVISION);
    if (NT_SUCCESS(Status))
    {
        Status = RtlAddMandatoryAce(&Sacl.Acl,
                                    ACL_REVISION,
                                    0,
                                    Level.Label.Label.Sid,
                                    SYSTEM_MANDATORY_LABEL_ACE_TYPE,
                                    SYSTEM_MANDATORY_LABEL_NO_WRITE_UP | SYSTEM_MANDATORY_LABEL_NO_READ_UP);
    }
    if (NT_SUCCESS(Status))
        Status = RtlCreateSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlSetSaclSecurityDescriptor(&Descriptor, TRUE, &Sacl.Acl, FALSE);
    if (NT_SUCCESS(Status))
        Status = CreateConsoleDacl(TokenHandle, &Dacl);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&Descriptor, TRUE, Dacl, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlNewSecurityObject(NULL, &Descriptor, Security, FALSE, TokenHandle, &ConsoleMapping);

    if (Dacl) ConsoleFreeHeap(Dacl);
    NtClose(TokenHandle);
    return Status;
}

/* Whether the calling program has the access. Nobody has it without a descriptor */
static NTSTATUS
CheckConsoleAccess(IN PSECURITY_DESCRIPTOR Security,
                   IN ACCESS_MASK Access)
{
    PRIVILEGE_SET Privileges;
    ULONG Length = sizeof(Privileges);
    NTSTATUS Status, AccessStatus;
    ACCESS_MASK Granted;
    HANDLE TokenHandle;

    if (!Security)
        return STATUS_ACCESS_DENIED;

    if (!CsrImpersonateClient(NULL))
        return STATUS_BAD_IMPERSONATION_LEVEL;
    Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, &TokenHandle);
    CsrRevertToSelf();
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtAccessCheck(Security, TokenHandle, Access, &ConsoleMapping, &Privileges, &Length, &Granted, &AccessStatus);
    NtClose(TokenHandle);
    return NT_SUCCESS(Status) ? AccessStatus : Status;
}

/*
 * Whether the calling program has all rights on a console of its own. Not one with a token that takes
 * the rights away which it gives to its objects, for instance one restricted to other groups.
 */
NTSTATUS
ConSrvCheckOwnConsoleAccess(IN HANDLE ProcessHandle)
{
    PSECURITY_DESCRIPTOR Security;
    NTSTATUS Status;

    Status = CreateConsoleSecurity(ProcessHandle, &Security);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = CheckConsoleAccess(Security, CONSOLE_ACCESS_ALL);
    RtlDeleteSecurityObject(&Security);
    return Status;
}

NTSTATUS NTAPI
ConSrvInitConsole(OUT PHANDLE NewConsoleHandle,
                  OUT PCONSRV_CONSOLE* NewConsole,
                  IN OUT PCONSOLE_INIT_INFO ConsoleInitInfo,
                  IN PCSR_PROCESS ConsoleLeaderProcess)
{
    NTSTATUS Status;
    HANDLE ConsoleHandle;
    PCONSRV_CONSOLE Console;

    /* CONSRV console information: the title, then the CONSOLE_STATE_INFO_EX block. ULONGs for the alignment. */
    ULONG ConsoleInfoBuffer[(sizeof(CONSOLE_STATE_INFO) + MAX_PATH * sizeof(WCHAR) + sizeof(CONSOLE_STATE_INFO_EX)) / sizeof(ULONG)];
    PCONSOLE_STATE_INFO_EX ConsoleInfoEx;
    PCONSOLE_STATE_INFO ConsoleInfo = (PCONSOLE_STATE_INFO)&ConsoleInfoBuffer;
    CONSOLE_INFO DrvConsoleInfo; // Console information for CONDRV

    SIZE_T Length = 0;

    TERMINAL Terminal; /* The ConSrv terminal for this console */

    if (NewConsole == NULL || ConsoleInitInfo == NULL)
        return STATUS_INVALID_PARAMETER;

    *NewConsole = NULL;

    DPRINT("Initialization of console '%S' for process '%S' on desktop '%S'\n",
           ConsoleInitInfo->ConsoleTitle ? ConsoleInitInfo->ConsoleTitle : L"n/a",
           ConsoleInitInfo->AppName ? ConsoleInitInfo->AppName : L"n/a",
           ConsoleInitInfo->Desktop ? ConsoleInitInfo->Desktop : L"n/a");

    /*
     * Load the console settings
     */
    RtlZeroMemory(ConsoleInfo, sizeof(ConsoleInfoBuffer));
    ConsoleInfo->cbSize = sizeof(ConsoleInfoBuffer);

    /* 1. Get the title of the console (initialize ConsoleInfo->ConsoleTitle) */
    /* TitleLength is in bytes (client-supplied): the copy is bounded in WCHARs */
    Length = min(ConsoleInitInfo->TitleLength / sizeof(WCHAR),
                 CONSOLE_STATE_INFO_TITLE_CCH(ConsoleInfo->cbSize));
    wcsncpy(ConsoleInfo->ConsoleTitle, ConsoleInitInfo->ConsoleTitle, Length);
    ConsoleInfo->ConsoleTitle[Length] = UNICODE_NULL; // NULL-terminate it.

    /* 2. Impersonate the caller in order to retrieve settings in its context */
    if (!CsrImpersonateClient(NULL))
        return STATUS_BAD_IMPERSONATION_LEVEL;

    /* 3. Load the default settings */
    ConCfgGetDefaultSettings(ConsoleInfo);

    /*
     * 4. Load per-application terminal settings.
     *
     * Check whether the process creating the console was launched via
     * a shell-link. ConsoleInfo->ConsoleTitle may be updated with the
     * name of the shortcut, and ConsoleStartInfo->Icon[Path|Index] too.
     */
    // if (ConsoleInitInfo->ConsoleStartInfo->dwStartupFlags & STARTF_TITLEISLINKNAME) // FIXME!! (for icon loading)
    {
        if (!LoadShellLinkConsoleInfo(ConsoleInfo, ConsoleInitInfo))
        {
            ConsoleInitInfo->ConsoleStartInfo->dwStartupFlags &= ~STARTF_TITLEISLINKNAME;
        }
    }

    /*
     * 5. Load the remaining console settings via the registry.
     */
    if ((ConsoleInitInfo->ConsoleStartInfo->dwStartupFlags & STARTF_TITLEISLINKNAME) == 0)
    {
        /*
         * Either we weren't created by an app launched via a shell-link,
         * or we failed to load shell-link console properties.
         * Therefore, load the console infos for the application from the registry.
         */
        ConCfgReadUserSettings(ConsoleInfo, FALSE);

        /*
         * Now, update them with the properties the user might gave to us
         * via the STARTUPINFO structure before calling CreateProcess
         * (and which was transmitted via the ConsoleStartInfo structure).
         * We therefore overwrite the values read in the registry.
         */
        if (ConsoleInitInfo->ConsoleStartInfo->dwStartupFlags & STARTF_USEFILLATTRIBUTE)
        {
            ConsoleInfo->ScreenAttributes = (USHORT)ConsoleInitInfo->ConsoleStartInfo->wFillAttribute;
        }
        if (ConsoleInitInfo->ConsoleStartInfo->dwStartupFlags & STARTF_USECOUNTCHARS)
        {
            ConsoleInfo->ScreenBufferSize = ConsoleInitInfo->ConsoleStartInfo->dwScreenBufferSize;
        }
        /*
         * STARTF_USESIZE (dwWindowSize) is the size of the window of the
         * process, not of the console window: the console window size comes
         * from the registry or the defaults.
         */

#if 0
        /*
         * Now, update them with the properties the user might gave to us
         * via the STARTUPINFO structure before calling CreateProcess
         * (and which was transmitted via the ConsoleStartInfo structure).
         * We therefore overwrite the values read in the registry.
         */
        if (ConsoleInitInfo->ConsoleStartInfo->dwStartupFlags & STARTF_USEPOSITION)
        {
            ConsoleInfo->AutoPosition = FALSE;
            ConsoleInfo->WindowPosition.x = ConsoleInitInfo->ConsoleStartInfo->dwWindowOrigin.X;
            ConsoleInfo->WindowPosition.y = ConsoleInitInfo->ConsoleStartInfo->dwWindowOrigin.Y;
        }
        if (ConsoleInitInfo->ConsoleStartInfo->dwStartupFlags & STARTF_RUNFULLSCREEN)
        {
            ConsoleInfo->FullScreen = TRUE;
        }
#endif
    }

    /* 6. Revert impersonation */
    CsrRevertToSelf();

    /*
     * The sizes come from the registry and from the STARTUPINFO of the caller.
     * Keep them within what the size-setting calls accept: a window of at least
     * one cell, a buffer that is not smaller than the window (a smaller or not
     * positive count is raised to the window size: Windows 10 22H2 measured
     * 120 x 30 for a count of 0, 80 x 25, 10 x 5 and negative ones), and whose
     * cells fit in CONIO_BUFFER_MAX_BYTES. Otherwise use the defaults.
     */
    if (ConsoleInfo->WindowSize.X <= 0) ConsoleInfo->WindowSize.X = 120;
    if (ConsoleInfo->WindowSize.Y <= 0) ConsoleInfo->WindowSize.Y = 30;
    if (ConsoleInfo->ScreenBufferSize.X < ConsoleInfo->WindowSize.X)
        ConsoleInfo->ScreenBufferSize.X = ConsoleInfo->WindowSize.X;
    if (ConsoleInfo->ScreenBufferSize.Y < ConsoleInfo->WindowSize.Y)
        ConsoleInfo->ScreenBufferSize.Y = ConsoleInfo->WindowSize.Y;
    if ((ULONGLONG)ConsoleInfo->ScreenBufferSize.X * ConsoleInfo->ScreenBufferSize.Y *
            sizeof(CHAR_INFO) > CONIO_BUFFER_MAX_BYTES)
    {
        ConsoleInfo->ScreenBufferSize.X = 120;
        ConsoleInfo->ScreenBufferSize.Y = 9001;
        ConsoleInfo->WindowSize.X = min(ConsoleInfo->WindowSize.X, ConsoleInfo->ScreenBufferSize.X);
        ConsoleInfo->WindowSize.Y = min(ConsoleInfo->WindowSize.Y, ConsoleInfo->ScreenBufferSize.Y);
    }

    /* Set-up the code page */
    ConsoleInfo->CodePage = GetOEMCP();

    /* The window of the console must hold the ids of its leader from the moment it exists */
    ConsoleInitInfo->LeaderId = ConsoleLeaderProcess->ClientId;

    /*
     * Initialize the ConSrv terminal and give it a chance to load
     * its own settings and override the console settings.
     */
    Status = ConSrvInitTerminal(&Terminal,
                                ConsoleInfo,
                                ConsoleInitInfo,
                                ConsoleLeaderProcess->ProcessHandle);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("CONSRV: Failed to initialize a terminal, Status = 0x%08lx\n", Status);
        return Status;
    }
    DPRINT("CONSRV: Terminal initialized\n");

    /* Initialize a new console via the driver */
    // DrvConsoleInfo.InputBufferSize = 0;
    DrvConsoleInfo.ScreenBufferSize = ConsoleInfo->ScreenBufferSize;
    DrvConsoleInfo.ConsoleSize = ConsoleInfo->WindowSize;
    DrvConsoleInfo.CursorSize = ConsoleInfo->CursorSize;
    // DrvConsoleInfo.CursorBlinkOn = ConsoleInfo->CursorBlinkOn;
    DrvConsoleInfo.ScreenAttrib = ConsoleInfo->ScreenAttributes;
    DrvConsoleInfo.PopupAttrib = ConsoleInfo->PopupAttributes;
    DrvConsoleInfo.CodePage = ConsoleInfo->CodePage;

    /*
     * Allocate a new console
     */
    Console = ConsoleAllocHeap(HEAP_ZERO_MEMORY, sizeof(*Console));
    if (Console == NULL)
    {
        DPRINT1("Not enough memory for console creation.\n");
        ConSrvDeinitTerminal(&Terminal);
        return STATUS_NO_MEMORY;
    }

    Status = ConDrvInitConsole((PCONSOLE)Console, &DrvConsoleInfo);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Creating a new console failed, Status = 0x%08lx\n", Status);
        ConsoleFreeHeap(Console);
        ConSrvDeinitTerminal(&Terminal);
        return Status;
    }

    DPRINT("Console initialized\n");

    /*** Register ConSrv features ***/

    /* Initialize the console title */
#if 0
    WCHAR DefaultTitle[128];
#endif
    ConsoleCreateUnicodeString(&Console->OriginalTitle, ConsoleInfo->ConsoleTitle);
#if 0
    if (ConsoleInfo->ConsoleTitle[0] == UNICODE_NULL)
    {
        if (LoadStringW(ConSrvDllInstance, IDS_CONSOLE_TITLE, DefaultTitle, sizeof(DefaultTitle) / sizeof(DefaultTitle[0])))
        {
            ConsoleTitleCreate(&Console->Title, DefaultTitle);
        }
        else
        {
            ConsoleTitleCreate(&Console->Title, BRAND_PRODUCT_NAME_W L" Console");
        }
    }
    else
    {
#endif
        ConsoleTitleCreate(&Console->Title, ConsoleInfo->ConsoleTitle);
#if 0
    }
#endif

    /* Initialize process support */
    // InitProcessSupport(Console);
    InitializeListHead(&Console->ProcessList);
    Console->NotifiedLastCloseProcess = NULL;
    Console->NotifyLastClose = FALSE;
    Console->HasFocus = FALSE;

    /* Initialize pausing support */
    Console->PauseFlags = 0;
    InitializeListHead(&Console->ReadWaitQueue);
    InitializeListHead(&Console->WriteWaitQueue);

    /* Initialize the alias and history buffers */
    // InitAliasesHistory(Console);
    Console->Aliases = NULL;
    InitializeListHead(&Console->HistoryBuffers);
    Console->NumberOfHistoryBuffers = 0;
    Console->MaxNumberOfHistoryBuffers = ConsoleInfo->NumberOfHistoryBuffers;
    Console->HistoryBufferSize = ConsoleInfo->HistoryBufferSize;
    Console->HistoryNoDup      = ConsoleInfo->HistoryNoDup;
    Console->HistoryFlagsExtra = 0;

    /* Initialize the Input Line Discipline */
    // InitLineInput(Console);
    Console->LineBuffer = NULL;
    Console->LinePos = Console->LineMaxSize = Console->LineSize = 0;
    Console->LineComplete = Console->LineUpPressed = FALSE;
    // LineWakeupMask
    Console->LineInsertToggle =
    Console->InsertMode = ConsoleInfo->InsertMode;
    Console->QuickEdit  = ConsoleInfo->QuickEdit;
    Console->ExtendedFlags = FALSE;
    Console->AutoPosition = TRUE;
    ConsoleInfoEx = ConCfgGetStateInfoEx(ConsoleInfo, ConsoleInfo->cbSize);
    Console->CtrlKeyShortcutsDisabled = ConsoleInfoEx ? !!ConsoleInfoEx->CtrlKeyShortcutsDisabled : FALSE;
    Console->LineSelection = ConsoleInfoEx ? !!ConsoleInfoEx->LineSelection : TRUE;
    Console->FilterOnPaste = ConsoleInfoEx ? !!ConsoleInfoEx->FilterOnPaste : TRUE;

    /* Popup windows */
    InitializeListHead(&Console->PopupWindows);

    /* Colour table */
    RtlCopyMemory(Console->Colors, ConsoleInfo->ColorTable,
                  sizeof(ConsoleInfo->ColorTable));

    /* Create the Initialization Events */
    Status = NtCreateEvent(&Console->InitEvents[INIT_SUCCESS], EVENT_ALL_ACCESS,
                           NULL, NotificationEvent, FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtCreateEvent(InitEvents[INIT_SUCCESS]) failed: %lu\n", Status);
        ConDrvDeleteConsole((PCONSOLE)Console);
        ConSrvDeinitTerminal(&Terminal);
        ConsoleFreeHeap(Console); /* never inserted in the console list */
        return Status;
    }
    Status = NtCreateEvent(&Console->InitEvents[INIT_FAILURE], EVENT_ALL_ACCESS,
                           NULL, NotificationEvent, FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtCreateEvent(InitEvents[INIT_FAILURE]) failed: %lu\n", Status);
        NtClose(Console->InitEvents[INIT_SUCCESS]);
        ConDrvDeleteConsole((PCONSOLE)Console);
        ConSrvDeinitTerminal(&Terminal);
        ConsoleFreeHeap(Console); /* never inserted in the console list */
        return Status;
    }

    /*
     * Attach the ConSrv terminal to the console.
     * This call makes a copy of our local Terminal variable.
     */
    Status = ConDrvAttachTerminal((PCONSOLE)Console, &Terminal);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to register terminal to the given console, Status = 0x%08lx\n", Status);

        /* The terminal did not start in time and can still use the console: nothing of both is freed */
        if (Console->TerminalLeft) return Status;

        NtClose(Console->InitEvents[INIT_FAILURE]);
        NtClose(Console->InitEvents[INIT_SUCCESS]);
        ConDrvDeleteConsole((PCONSOLE)Console);
        ConSrvDeinitTerminal(&Terminal);
        ConsoleFreeHeap(Console); /* never inserted in the console list */
        return Status;
    }
    DPRINT("Terminal attached\n");

    /*
     * A window larger than the display can show (the 120x30 default on a small
     * screen, or settings saved on a larger one) is cut to the largest window
     * the terminal allows, as on Windows: otherwise the console starts with a
     * window that SetConsoleWindowInfo itself would refuse to set.
     */
    if (GetType(Console->ActiveBuffer) == TEXTMODE_BUFFER)
    {
        PTEXTMODE_SCREEN_BUFFER TextBuffer = (PTEXTMODE_SCREEN_BUFFER)Console->ActiveBuffer;
        COORD LargestWindowSize = {0, 0};

        EnterCriticalSection(&Console->Lock);
        TermGetLargestConsoleWindowSize(Console, &LargestWindowSize);
        LargestWindowSize.X = min(LargestWindowSize.X, TextBuffer->ScreenBufferSize.X);
        LargestWindowSize.Y = min(LargestWindowSize.Y, TextBuffer->ScreenBufferSize.Y);
        if ((LargestWindowSize.X > 0) && (LargestWindowSize.Y > 0) &&
            ((TextBuffer->ViewSize.X > LargestWindowSize.X) ||
             (TextBuffer->ViewSize.Y > LargestWindowSize.Y)))
        {
            TextBuffer->ViewSize.X = min(TextBuffer->ViewSize.X, LargestWindowSize.X);
            TextBuffer->ViewSize.Y = min(TextBuffer->ViewSize.Y, LargestWindowSize.Y);
            TextBuffer->OldViewSize = TextBuffer->ViewSize;
            TermResizeTerminal(Console);
        }
        LeaveCriticalSection(&Console->Lock);
    }

    /* The program that makes the console is part of it in any case. Without this no other one can join */
    Status = CreateConsoleSecurity(ConsoleLeaderProcess->ProcessHandle, &Console->Security);
    if (!NT_SUCCESS(Status))
        DPRINT1("No access list for the console, Status = 0x%08lx\n", Status);

    /* All went right, so add the console to the list */
#if 0
    Status = ConDrvInsertConsole((PCONSOLE)Console);
    if (!NT_SUCCESS(Status))
    {
        /* Fail */
        ConDrvDeleteConsole((PCONSOLE)Console);
        return Status;
    }
#endif
    Status = InsertConsole(&ConsoleHandle, Console);

    // FIXME! We do not support at all asynchronous console creation!
    NtSetEvent(Console->InitEvents[INIT_SUCCESS], NULL);
    // NtSetEvent(Console->InitEvents[INIT_FAILURE], NULL);

    /* Return the newly created console to the caller and a success code too */
    *NewConsoleHandle = ConsoleHandle;
    *NewConsole       = Console;
    return STATUS_SUCCESS;
}

VOID NTAPI
ConSrvDeleteConsole(PCONSRV_CONSOLE Console)
{
    /* The frontend ConSrvInitTerminal allocated; detaching the terminal below forgets it */
    PFRONTEND FrontEnd = Console->TermIFace.Context;

    DPRINT("ConSrvDeleteConsole\n");

    // FIXME: Send a terminate message to all the processes owning this console.
    // NOTE: In principle there should be none, because such processes would
    // have a reference to the console and thus this function would not have
    // been called in the first place.

    /* Remove the console from the list */
    RemoveConsoleByPointer(Console);

    /* Release the VDM registration, if any */
    ConSrvReleaseVDM(Console);

    /* Destroy the Initialization Events */
    NtClose(Console->InitEvents[INIT_FAILURE]);
    NtClose(Console->InitEvents[INIT_SUCCESS]);

    /*
     * Now, call the driver. ConDrvDetachTerminal is called on-demand.
     * It marks the console as terminating and destroys the terminal window,
     * so free what the window thread reads (title, line input, history)
     * only afterwards.
     */
    ConDrvDeleteConsole((PCONSOLE)Console);

    /* The terminal did not end and can still use the console: nothing of it is freed */
    if (Console->TerminalLeft) return;

    /* Clean the Input Line Discipline */
    if (Console->LineBuffer) ConsoleFreeHeap(Console->LineBuffer);
    Console->LineBuffer = NULL;

    /* Clean aliases and history */
    IntDeleteAllAliases(Console);
    HistoryDeleteBuffers(Console);

    /* Free the console title */
    ConsoleFreeUnicodeString(&Console->OriginalTitle);
    ConsoleTitleFree(&Console->Title);

    if (Console->Security) RtlDeleteSecurityObject(&Console->Security);

    /*
     * Deinit the ConSrv terminal: the frontend itself was deinitialised when the
     * terminal was detached (ConDrvDeleteConsole); free what ConSrvInitTerminal
     * allocated for it, if the console was really destroyed above.
     */
    if (FrontEnd != NULL && Console->State == CONSOLE_IN_DESTRUCTION)
    {
        TERMINAL Terminal;

        RtlZeroMemory(&Terminal, sizeof(Terminal));
        Terminal.Context = FrontEnd;
        ConSrvDeinitTerminal(&Terminal);
    }

    /*
     * Free the console itself. It left the console list above, so no new lookup
     * can find it; free it now if no lookup is still validating it, otherwise the
     * last of them frees it (ConSrvEndConsoleLookup).
     */
    if (!(_InterlockedOr(&Console->LookupState, CONSRV_CONSOLE_DELETED) & ~CONSRV_CONSOLE_DELETED))
        ConSrvFreeConsole(Console);
}


VOID
ConioPause(PCONSRV_CONSOLE Console, UCHAR Flags)
{
    Console->PauseFlags |= Flags;
    ConDrvPause((PCONSOLE)Console);
}

VOID
ConioUnpause(PCONSRV_CONSOLE Console, UCHAR Flags)
{
    Console->PauseFlags &= ~Flags;

    // if ((Console->PauseFlags & (PAUSED_FROM_KEYBOARD | PAUSED_FROM_SCROLLBAR | PAUSED_FROM_SELECTION)) == 0)
    if (Console->PauseFlags == 0)
    {
        ConDrvUnpause((PCONSOLE)Console);

        CsrNotifyWait(&Console->WriteWaitQueue,
                      TRUE,
                      NULL,
                      NULL);
        if (!IsListEmpty(&Console->WriteWaitQueue))
        {
            CsrDereferenceWait(&Console->WriteWaitQueue);
        }
    }
}


/* CONSOLE PROCESS INITIALIZATION FUNCTIONS ***********************************/

static NTSTATUS
ConSrvInitProcessHandles(
    IN OUT PCONSOLE_PROCESS_DATA ProcessData,
    IN PCONSRV_CONSOLE Console,
    OUT PHANDLE pInputHandle,
    OUT PHANDLE pOutputHandle,
    OUT PHANDLE pErrorHandle)
{
    NTSTATUS Status;
    HANDLE InputHandle  = INVALID_HANDLE_VALUE,
           OutputHandle = INVALID_HANDLE_VALUE,
           ErrorHandle  = INVALID_HANDLE_VALUE;

    /*
     * Initialize the process handles. Use temporary variables to store
     * the handles values in such a way that, if we fail, we don't
     * return to the caller invalid handle values.
     *
     * Insert the IO handles.
     */

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    /* Insert the Input handle */
    Status = ConSrvInsertObject(ProcessData,
                                &InputHandle,
                                &Console->InputBuffer.Header,
                                GENERIC_READ | GENERIC_WRITE,
                                TRUE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to insert the input handle\n");
        RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
        ConSrvFreeHandlesTable(ProcessData);
        return Status;
    }

    /* Insert the Output handle */
    Status = ConSrvInsertObject(ProcessData,
                                &OutputHandle,
                                &Console->ActiveBuffer->Header,
                                GENERIC_READ | GENERIC_WRITE,
                                TRUE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to insert the output handle\n");
        RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
        ConSrvFreeHandlesTable(ProcessData);
        return Status;
    }

    /* Insert the Error handle */
    Status = ConSrvInsertObject(ProcessData,
                                &ErrorHandle,
                                &Console->ActiveBuffer->Header,
                                GENERIC_READ | GENERIC_WRITE,
                                TRUE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to insert the error handle\n");
        RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
        ConSrvFreeHandlesTable(ProcessData);
        return Status;
    }

    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    /* Return the newly created handles */
    *pInputHandle  = InputHandle;
    *pOutputHandle = OutputHandle;
    *pErrorHandle  = ErrorHandle;

    return STATUS_SUCCESS;
}

NTSTATUS
ConSrvAllocateConsole(
    IN OUT PCONSOLE_PROCESS_DATA ProcessData,
    OUT PHANDLE pInputHandle,
    OUT PHANDLE pOutputHandle,
    OUT PHANDLE pErrorHandle,
    IN OUT PCONSOLE_INIT_INFO ConsoleInitInfo)
{
    NTSTATUS Status = STATUS_SUCCESS;
    HANDLE ConsoleHandle;
    PCONSRV_CONSOLE Console;

    /*
     * We are about to create a new console. However when ConSrvNewProcess()
     * was called, we didn't know that we wanted to create a new console and
     * therefore, we by default inherited the handle table from our parent
     * process. It's only now that we notice that in fact we do not need
     * them, because we've created a new console and thus we must use it.
     *
     * Therefore, free the handle table so that we can recreate
     * a new one later on.
     */
    ConSrvFreeHandlesTable(ProcessData);

    /* Initialize a new Console owned by this process */
    Status = ConSrvInitConsole(&ConsoleHandle,
                               &Console,
                               ConsoleInitInfo,
                               ProcessData->Process);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Console initialization failed\n");
        return Status;
    }

    /* Assign the new console handle */
    ProcessData->ConsoleHandle = ConsoleHandle;

    /* Initialize the process handles */
    Status = ConSrvInitProcessHandles(ProcessData,
                                      Console,
                                      pInputHandle,
                                      pOutputHandle,
                                      pErrorHandle);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to initialize the process handles\n");
        ConSrvDeleteConsole(Console);
        ProcessData->ConsoleHandle = NULL;
        return Status;
    }

    /* Duplicate the Initialization Events */
    Status = NtDuplicateObject(NtCurrentProcess(),
                               Console->InitEvents[INIT_SUCCESS],
                               ProcessData->Process->ProcessHandle,
                               &ConsoleInitInfo->ConsoleStartInfo->InitEvents[INIT_SUCCESS],
                               EVENT_ALL_ACCESS, 0, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtDuplicateObject(InitEvents[INIT_SUCCESS]) failed: %lu\n", Status);
        ConSrvFreeHandlesTable(ProcessData);
        ConSrvDeleteConsole(Console);
        ProcessData->ConsoleHandle = NULL;
        return Status;
    }

    Status = NtDuplicateObject(NtCurrentProcess(),
                               Console->InitEvents[INIT_FAILURE],
                               ProcessData->Process->ProcessHandle,
                               &ConsoleInitInfo->ConsoleStartInfo->InitEvents[INIT_FAILURE],
                               EVENT_ALL_ACCESS, 0, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtDuplicateObject(InitEvents[INIT_FAILURE]) failed: %lu\n", Status);
        NtDuplicateObject(ProcessData->Process->ProcessHandle,
                          ConsoleInitInfo->ConsoleStartInfo->InitEvents[INIT_SUCCESS],
                          NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
        ConSrvFreeHandlesTable(ProcessData);
        ConSrvDeleteConsole(Console);
        ProcessData->ConsoleHandle = NULL;
        return Status;
    }

    /* Duplicate the Input Event */
    Status = NtDuplicateObject(NtCurrentProcess(),
                               Console->InputBuffer.ActiveEvent,
                               ProcessData->Process->ProcessHandle,
                               &ConsoleInitInfo->ConsoleStartInfo->InputWaitHandle,
                               EVENT_ALL_ACCESS, 0, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtDuplicateObject(InputWaitHandle) failed: %lu\n", Status);
        NtDuplicateObject(ProcessData->Process->ProcessHandle,
                          ConsoleInitInfo->ConsoleStartInfo->InitEvents[INIT_FAILURE],
                          NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
        NtDuplicateObject(ProcessData->Process->ProcessHandle,
                          ConsoleInitInfo->ConsoleStartInfo->InitEvents[INIT_SUCCESS],
                          NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
        ConSrvFreeHandlesTable(ProcessData);
        ConSrvDeleteConsole(Console);
        ProcessData->ConsoleHandle = NULL;
        return Status;
    }

    /* Mark the process as having a console */
    ProcessData->ConsoleApp = TRUE;
    ProcessData->Process->Flags |= CsrProcessIsConsoleApp;

    /* Return the console handle to the caller */
    ConsoleInitInfo->ConsoleStartInfo->ConsoleHandle = ProcessData->ConsoleHandle;

    /*
     * Insert the process into the processes list of the console,
     * and set its foreground priority.
     */
    InsertHeadList(&Console->ProcessList, &ProcessData->ConsoleLink);
    ConSrvSetProcessFocus(ProcessData->Process, Console->HasFocus);

    /* Add a reference count because the process is tied to the console */
    _InterlockedIncrement(&Console->ReferenceCount);

    /* Update the internal info of the terminal */
    TermRefreshInternalInfo(Console);

    /* A new console: its window is laid out, and its first program starts (WinEvent hooks) */
    if (TermWinEventsWanted(Console))
    {
        TermWinEvent(Console, EVENT_CONSOLE_LAYOUT, 0, 0);
        TermWinEvent(Console, EVENT_CONSOLE_START_APPLICATION,
                     HandleToLong(ProcessData->Process->ClientId.UniqueProcess), 0);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
ConSrvInheritConsole(
    IN OUT PCONSOLE_PROCESS_DATA ProcessData,
    IN HANDLE ConsoleHandle,
    IN BOOLEAN CreateNewHandleTable,
    OUT PHANDLE pInputHandle,
    OUT PHANDLE pOutputHandle,
    OUT PHANDLE pErrorHandle,
    IN OUT PCONSOLE_START_INFO ConsoleStartInfo)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PCONSRV_CONSOLE Console;

    /* Validate and lock the console */
    if (!ConSrvValidateConsole(&Console,
                               ConsoleHandle,
                               CONSOLE_RUNNING, TRUE))
    {
        // FIXME: Find another status code
        return STATUS_UNSUCCESSFUL;
    }

    /* Inherit the console */
    ProcessData->ConsoleHandle = ConsoleHandle;

    if (CreateNewHandleTable)
    {
        /*
         * We are about to create a new console. However when ConSrvNewProcess()
         * was called, we didn't know that we wanted to create a new console and
         * therefore, we by default inherited the handle table from our parent
         * process. It's only now that we notice that in fact we do not need
         * them, because we've created a new console and thus we must use it.
         *
         * Therefore, free the handle table so that we can recreate
         * a new one later on.
         */
        ConSrvFreeHandlesTable(ProcessData);

        /* Initialize the process handles */
        Status = ConSrvInitProcessHandles(ProcessData,
                                          Console,
                                          pInputHandle,
                                          pOutputHandle,
                                          pErrorHandle);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Failed to initialize the process handles\n");
            ProcessData->ConsoleHandle = NULL;
            goto Quit;
        }
    }

    /* Duplicate the Initialization Events */
    Status = NtDuplicateObject(NtCurrentProcess(),
                               Console->InitEvents[INIT_SUCCESS],
                               ProcessData->Process->ProcessHandle,
                               &ConsoleStartInfo->InitEvents[INIT_SUCCESS],
                               EVENT_ALL_ACCESS, 0, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtDuplicateObject(InitEvents[INIT_SUCCESS]) failed: %lu\n", Status);
        ConSrvFreeHandlesTable(ProcessData);
        ProcessData->ConsoleHandle = NULL;
        goto Quit;
    }

    Status = NtDuplicateObject(NtCurrentProcess(),
                               Console->InitEvents[INIT_FAILURE],
                               ProcessData->Process->ProcessHandle,
                               &ConsoleStartInfo->InitEvents[INIT_FAILURE],
                               EVENT_ALL_ACCESS, 0, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtDuplicateObject(InitEvents[INIT_FAILURE]) failed: %lu\n", Status);
        NtDuplicateObject(ProcessData->Process->ProcessHandle,
                          ConsoleStartInfo->InitEvents[INIT_SUCCESS],
                          NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
        ConSrvFreeHandlesTable(ProcessData);
        ProcessData->ConsoleHandle = NULL;
        goto Quit;
    }

    /* Duplicate the Input Event */
    Status = NtDuplicateObject(NtCurrentProcess(),
                               Console->InputBuffer.ActiveEvent,
                               ProcessData->Process->ProcessHandle,
                               &ConsoleStartInfo->InputWaitHandle,
                               EVENT_ALL_ACCESS, 0, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtDuplicateObject(InputWaitHandle) failed: %lu\n", Status);
        NtDuplicateObject(ProcessData->Process->ProcessHandle,
                          ConsoleStartInfo->InitEvents[INIT_FAILURE],
                          NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
        NtDuplicateObject(ProcessData->Process->ProcessHandle,
                          ConsoleStartInfo->InitEvents[INIT_SUCCESS],
                          NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
        ConSrvFreeHandlesTable(ProcessData); // NOTE: Always free the handle table.
        ProcessData->ConsoleHandle = NULL;
        goto Quit;
    }

    /* Mark the process as having a console */
    ProcessData->ConsoleApp = TRUE;
    ProcessData->Process->Flags |= CsrProcessIsConsoleApp;

    /* Return the console handle to the caller */
    ConsoleStartInfo->ConsoleHandle = ProcessData->ConsoleHandle;

    /*
     * Insert the process into the processes list of the console,
     * and set its foreground priority.
     */
    InsertHeadList(&Console->ProcessList, &ProcessData->ConsoleLink);
    ConSrvSetProcessFocus(ProcessData->Process, Console->HasFocus);

    /* Add a reference count because the process is tied to the console */
    _InterlockedIncrement(&Console->ReferenceCount);

    /* Update the internal info of the terminal */
    TermRefreshInternalInfo(Console);

    if (TermWinEventsWanted(Console))
        TermWinEvent(Console, EVENT_CONSOLE_START_APPLICATION,
                     HandleToLong(ProcessData->Process->ClientId.UniqueProcess), 0);

    Status = STATUS_SUCCESS;

Quit:
    /* Unlock the console and return */
    LeaveCriticalSection(&Console->Lock);
    return Status;
}

/*
 * Drop the reference that ConSrvNewProcess took on the console a new process
 * was going to join. The reference keeps the console alive when its last
 * process exits between the creation of the new process and its connection
 * to the console server (a batch file that ends with "start /b program").
 */
VOID
ConSrvReleasePendingConsole(
    IN OUT PCONSOLE_PROCESS_DATA ProcessData)
{
    PCONSRV_CONSOLE Console;
    HANDLE ConsoleHandle = ProcessData->PendingConsoleHandle;

    if (!ConsoleHandle) return;
    ProcessData->PendingConsoleHandle = NULL;

    if (ConSrvValidateConsole(&Console, ConsoleHandle, CONSOLE_RUNNING, TRUE))
        ConSrvReleaseConsole(Console, TRUE);
}

NTSTATUS
ConSrvRemoveConsole(
    IN OUT PCONSOLE_PROCESS_DATA ProcessData)
{
    PCONSRV_CONSOLE Console;
    PCONSOLE_PROCESS_DATA ConsoleLeaderProcess;

    DPRINT("ConSrvRemoveConsole\n");

    /* Mark the process as not having a console anymore */
    ProcessData->ConsoleApp = FALSE;
    ProcessData->Process->Flags &= ~CsrProcessIsConsoleApp;

    /* Validate and lock the console */
    if (!ConSrvValidateConsole(&Console,
                               ProcessData->ConsoleHandle,
                               CONSOLE_RUNNING, TRUE))
    {
        // FIXME: Find another status code
        return STATUS_UNSUCCESSFUL;
    }

    DPRINT("ConSrvRemoveConsole - Locking OK\n");

    /* Retrieve the console leader process */
    ConsoleLeaderProcess = ConSrvGetConsoleLeaderProcess(Console);

    /* Close all console handles and free the handle table */
    ConSrvFreeHandlesTable(ProcessData);

    /* Detach the process from the console */
    ProcessData->ConsoleHandle = NULL;

    /* Remove the process from the console's list of processes */
    RemoveEntryList(&ProcessData->ConsoleLink);

    /* Check whether the console should send a last close notification */
    if (Console->NotifyLastClose)
    {
        /* If we are removing the process which wants the last close notification... */
        if (ProcessData == Console->NotifiedLastCloseProcess)
        {
            /* ... just reset the flag and the pointer... */
            Console->NotifyLastClose = FALSE;
            Console->NotifiedLastCloseProcess = NULL;
        }
        /*
         * ... otherwise, if we are removing the console leader process
         * (that cannot be the process wanting the notification, because
         * the previous case already dealt with it)...
         */
        else if (ProcessData == ConsoleLeaderProcess)
        {
            /*
             * ... reset the flag first (so that we avoid multiple notifications)
             * and then send the last close notification.
             */
            Console->NotifyLastClose = FALSE;
            if (!NT_SUCCESS(ConSrvConsoleCtrlEvent(CTRL_LAST_CLOSE_EVENT, Console->NotifiedLastCloseProcess)))
                DPRINT1("CONSRV: Last-close notification could not be queued for delivery\n");

            /* Only now, reset the pointer */
            Console->NotifiedLastCloseProcess = NULL;
        }
    }

    /* Update the internal info of the terminal */
    TermRefreshInternalInfo(Console);

    /* The program ends: raised by the window thread, also when this was the last one and the window goes */
    if (TermWinEventsWanted(Console))
        TermWinEvent(Console, EVENT_CONSOLE_END_APPLICATION,
                     HandleToLong(ProcessData->Process->ClientId.UniqueProcess), 0);

    /* Release the console */
    DPRINT("ConSrvRemoveConsole - Decrement Console->ReferenceCount = %lu\n", Console->ReferenceCount);
    ConSrvReleaseConsole(Console, TRUE);

    return STATUS_SUCCESS;
}


/* CONSOLE PROCESS MANAGEMENT FUNCTIONS ***************************************/

/*
 * Control events are queued and delivered by one worker thread, in order.
 * CreateRemoteThread takes the CSR process lock (CsrCreateRemoteThread), and
 * CSR holds that lock while it calls us to lock a console (ConSrvNewProcess,
 * SrvAttachConsole), so it must never be called with a console locked.
 * Every event is queued, in order (identical consecutive ones included: they
 * are not coalesced); the queue is capped. Each is delivered by a thread of
 * its own in the target process, and the thread count is not limited: Windows
 * does the same (oracle, Windows 10 22H2, 2026-11-12: 1000 Ctrl+Break events
 * sent in a tight loop to a console process with a 100 ms handler gave 1003
 * threads in a 64-bit process and 898 in a 32-bit one, every event accepted;
 * the handlers run one at a time, in the dispatcher of kernel32, none
 * coalesced. A 32-bit process runs out of address space at about 900 such
 * threads and loses the events whose thread cannot be created).
 * Without the worker, requests fail: delivering from the caller would bring
 * back the lock order inversion. CtrlEventLock is a leaf lock.
 */
#define CONSRV_MAX_CTRL_EVENTS 1024

typedef struct _CONSRV_CTRL_EVENT
{
    LIST_ENTRY ListEntry;
    HANDLE ProcessHandle;
    HANDLE ProcessId;
    LPTHREAD_START_ROUTINE CtrlRoutine;
    ULONG CtrlEvent;
} CONSRV_CTRL_EVENT, *PCONSRV_CTRL_EVENT;

static RTL_CRITICAL_SECTION CtrlEventLock;
static LIST_ENTRY CtrlEventQueue;
static HANDLE CtrlEventWake;
static ULONG CtrlEventCount;
static NTSTATUS CtrlEventStatus = STATUS_UNSUCCESSFUL;

/*
 * Events that end the process: the console server waits for the handler
 * thread, and terminates the process when a handler took the event (the
 * thread's exit code is non-zero) or when the handler does not finish in time.
 * Windows ends the process with STATUS_CONTROL_C_EXIT in both cases.
 *
 * CTRL_LOGOFF_EVENT and CTRL_SHUTDOWN_EVENT carry CTRL_EVENT_SERVICE_FLAG for
 * a system or service process: the flag kernel32's control dispatcher reads
 * (it then skips the default handler, and a handler that took the event makes
 * the thread exit code carry the flag). Such a process is told about the
 * event, but a handler returning TRUE means "keep running", as the
 * SetConsoleCtrlHandler documentation describes for services: it is not
 * terminated for it. A service handler that is still running when the time is
 * up is terminated at shutdown only: a logoff does not end services.
 */
#define CTRL_EVENT_SERVICE_FLAG 0x80000000UL

static BOOLEAN
ConSrvIsTerminatingCtrlEvent(IN ULONG CtrlEvent)
{
    CtrlEvent &= ~CTRL_EVENT_SERVICE_FLAG;
    return (CtrlEvent == CTRL_CLOSE_EVENT ||
            CtrlEvent == CTRL_LOGOFF_EVENT ||
            CtrlEvent == CTRL_SHUTDOWN_EVENT);
}

/*
 * The service control manager answers CTRL_SHUTDOWN_EVENT by telling its services to shut down, and a service
 * that is entitled to a long preshutdown (its PreshutdownTimeout, as long as it reports progress) needs more
 * time than WaitToKillServiceTimeout. The SCM counts every sign of progress of that phase in the volatile value
 * Progress of the key below; the wait for its handler ends when no progress has been counted for the whole
 * WaitToKillServiceTimeout (without a counter it ends then, as before), and in any case after
 * CONSRV_SERVICE_SHUTDOWN_MAX_WAIT, so an SCM that counts for ever cannot hold the shutdown.
 */
#define CONSRV_SERVICE_SHUTDOWN_MAX_WAIT 600000
#define CONSRV_SERVICE_SHUTDOWN_POLL     250

static BOOLEAN
ConSrvReadScmShutdownProgress(OUT PULONG Progress)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE KeyHandle;
    UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PVOID)Buffer;
    ULONG Length;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\ScmShutdown");
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&KeyHandle, KEY_QUERY_VALUE, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return FALSE;

    RtlInitUnicodeString(&Name, L"Progress");
    Status = NtQueryValueKey(KeyHandle, &Name, KeyValuePartialInformation, Buffer, sizeof(Buffer), &Length);
    NtClose(KeyHandle);
    if (!NT_SUCCESS(Status) || Info->Type != REG_DWORD || Info->DataLength != sizeof(ULONG))
        return FALSE;

    *Progress = *(PULONG)Info->Data;
    return TRUE;
}

static ULONG
ConSrvWaitServiceShutdown(IN HANDLE Thread,
                          IN ULONG Timeout)
{
    ULONG Idle = 0, Total = 0, Slice, Progress, Last = 0;
    BOOLEAN HaveLast = FALSE;
    ULONG Wait;

    if (Timeout == 0)
        return WaitForSingleObject(Thread, 0);

    for (;;)
    {
        Slice = min(CONSRV_SERVICE_SHUTDOWN_POLL, Timeout - Idle);
        Wait = WaitForSingleObject(Thread, Slice);
        if (Wait != WAIT_TIMEOUT)
            return Wait;

        Idle += Slice;
        Total += Slice;
        if (ConSrvReadScmShutdownProgress(&Progress) && (!HaveLast || Progress != Last))
        {
            /* The first value is progress too: the SCM has begun the phase */
            Last = Progress;
            HaveLast = TRUE;
            Idle = 0;
        }
        if (Idle >= Timeout || Total >= CONSRV_SERVICE_SHUTDOWN_MAX_WAIT)
            return WAIT_TIMEOUT;
    }
}

static NTSTATUS
ConSrvSendCtrlEvent(IN HANDLE ProcessHandle,
                    IN LPTHREAD_START_ROUTINE CtrlRoutine,
                    IN ULONG CtrlEvent,
                    IN ULONG Timeout)
{
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        HANDLE Thread = NULL;

        _SEH2_TRY
        {
            Thread = CreateRemoteThread(ProcessHandle, NULL, 0,
                                        CtrlRoutine,
                                        UlongToPtr(CtrlEvent), 0, NULL);
            if (NULL == Thread)
            {
                Status = RtlGetLastNtStatus();
                DPRINT1("Failed thread creation, Status = 0x%08lx\n", Status);
            }
            else if (ConSrvIsTerminatingCtrlEvent(CtrlEvent))
            {
                DWORD ExitCode = 0;
                BOOLEAN Terminate = FALSE;
                BOOLEAN Service = (CtrlEvent & CTRL_EVENT_SERVICE_FLAG) != 0;

                ULONG Wait;

                if (Service && (CtrlEvent & ~CTRL_EVENT_SERVICE_FLAG) == CTRL_SHUTDOWN_EVENT)
                    Wait = ConSrvWaitServiceShutdown(Thread, Timeout);
                else
                    Wait = WaitForSingleObject(Thread, Timeout);

                if (Wait != WAIT_OBJECT_0)
                {
                    /* The handler did not return in time */
                    Terminate = !Service || (CtrlEvent & ~CTRL_EVENT_SERVICE_FLAG) == CTRL_SHUTDOWN_EVENT;
                }
                else if (GetExitCodeThread(Thread, &ExitCode) && ExitCode != 0)
                {
                    /* A handler handled the event */
                    Terminate = !Service;
                }

                if (Terminate)
                    NtTerminateProcess(ProcessHandle, STATUS_CONTROL_C_EXIT);
            }
            else
            {
                WaitForSingleObject(Thread, Timeout);
            }
        }
        _SEH2_FINALLY
        {
            CloseHandle(Thread);
        }
        _SEH2_END;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        DPRINT1("ConSrvSendCtrlEvent - Caught an exception, Status = 0x%08lx\n", Status);
    }
    _SEH2_END;

    return Status;
}

/* Delivers one terminating event, waiting for its handler without holding up the queue */
static DWORD WINAPI
ConSrvCtrlWaiterThread(IN LPVOID Parameter)
{
    PCONSRV_CTRL_EVENT Event = Parameter;
    NTSTATUS Status;

    Status = ConSrvSendCtrlEvent(Event->ProcessHandle, Event->CtrlRoutine, Event->CtrlEvent,
                                 ShutdownSettings.HungAppTimeout);
    if (!NT_SUCCESS(Status))
        DPRINT1("CONSRV: Control event %lu delivery failed, Status = 0x%08lx\n", Event->CtrlEvent, Status);
    NtClose(Event->ProcessHandle);
    ConsoleFreeHeap(Event);
    return 0;
}

static ULONG NTAPI
ConSrvCtrlEventThread(IN PVOID Parameter)
{
    PLIST_ENTRY Entry;
    PCONSRV_CTRL_EVENT Event;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Parameter);

    for (;;)
    {
        NtWaitForSingleObject(CtrlEventWake, FALSE, NULL);

        for (;;)
        {
            RtlEnterCriticalSection(&CtrlEventLock);
            if (IsListEmpty(&CtrlEventQueue))
            {
                RtlLeaveCriticalSection(&CtrlEventLock);
                break;
            }
            Entry = RemoveHeadList(&CtrlEventQueue);
            CtrlEventCount--;
            RtlLeaveCriticalSection(&CtrlEventLock);

            Event = CONTAINING_RECORD(Entry, CONSRV_CTRL_EVENT, ListEntry);

            if (ConSrvIsTerminatingCtrlEvent(Event->CtrlEvent))
            {
                /* The waiter thread owns the event from here on */
                HANDLE Waiter = CreateThread(NULL, 0, ConSrvCtrlWaiterThread, Event, 0, NULL);
                if (Waiter)
                {
                    CloseHandle(Waiter);
                    continue;
                }
                DPRINT1("CONSRV: Cannot create the control event waiter thread, delivering inline\n");
                ConSrvCtrlWaiterThread(Event);
                continue;
            }

            Status = ConSrvSendCtrlEvent(Event->ProcessHandle, Event->CtrlRoutine, Event->CtrlEvent, 0);
            /* Delivery is asynchronous; a failed handler-thread creation cannot be returned to the caller, so record it */
            if (!NT_SUCCESS(Status))
                DPRINT1("CONSRV: Control event %lu delivery failed, Status = 0x%08lx\n", Event->CtrlEvent, Status);
            NtClose(Event->ProcessHandle);
            ConsoleFreeHeap(Event);
        }
    }

    return 0;
}

static VOID
ConSrvInitCtrlEvents(VOID)
{
    NTSTATUS Status;
    HANDLE Thread;
    CLIENT_ID ClientId;

    Status = RtlInitializeCriticalSection(&CtrlEventLock);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("CONSRV: Cannot initialize the control event lock, Status = 0x%08lx\n", Status);
        CtrlEventStatus = Status;
        return;
    }
    InitializeListHead(&CtrlEventQueue);

    Status = NtCreateEvent(&CtrlEventWake, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("CONSRV: Cannot create the control event wake event, Status = 0x%08lx\n", Status);
        CtrlEventStatus = Status;
        return;
    }

    Status = RtlCreateUserThread(NtCurrentProcess(), NULL, TRUE, 0, 0, 0,
                                 ConSrvCtrlEventThread, NULL, &Thread, &ClientId);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("CONSRV: Cannot create the control event thread, Status = 0x%08lx\n", Status);
        NtClose(CtrlEventWake);
        CtrlEventWake = NULL;
        CtrlEventStatus = Status;
        return;
    }
    CsrAddStaticServerThread(Thread, &ClientId, 0);

    /* Only report ready once the worker is actually running */
    Status = NtResumeThread(Thread, NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("CONSRV: Cannot resume the control event thread, Status = 0x%08lx\n", Status);
        CtrlEventStatus = Status;
        return;
    }
    CtrlEventStatus = STATUS_SUCCESS;
}

NTSTATUS
ConSrvConsoleCtrlEventTimeout(IN ULONG CtrlEvent,
                              IN PCONSOLE_PROCESS_DATA ProcessData,
                              IN ULONG Timeout)
{
    DPRINT("ConSrvConsoleCtrlEventTimeout Parent ProcessId = %x\n", ProcessData->Process->ClientId.UniqueProcess);

    /*
     * Be sure we effectively have a control routine. It resides in kernel32.dll (client).
     */
    if (ProcessData->CtrlRoutine == NULL) return STATUS_SUCCESS;

    return ConSrvSendCtrlEvent(ProcessData->Process->ProcessHandle,
                               ProcessData->CtrlRoutine,
                               CtrlEvent,
                               Timeout);
}

/* Called with the console locked: queue the event, do not wait for it */
NTSTATUS
ConSrvConsoleCtrlEvent(IN ULONG CtrlEvent,
                       IN PCONSOLE_PROCESS_DATA ProcessData)
{
    NTSTATUS Status;
    PCONSRV_CTRL_EVENT Event;

    if (ProcessData->CtrlRoutine == NULL) return STATUS_SUCCESS;
    if (!NT_SUCCESS(CtrlEventStatus)) return CtrlEventStatus;

    Event = ConsoleAllocHeap(0, sizeof(*Event));
    if (!Event) return STATUS_NO_MEMORY;

    /* Our own handle: the CSR process can go away before the event is delivered */
    Status = NtDuplicateObject(NtCurrentProcess(),
                               ProcessData->Process->ProcessHandle,
                               NtCurrentProcess(),
                               &Event->ProcessHandle,
                               0, 0, DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Cannot duplicate the process handle, Status = 0x%08lx\n", Status);
        ConsoleFreeHeap(Event);
        return Status;
    }
    /* Our handle keeps the process, so its id cannot be reused while the event is queued */
    Event->ProcessId = ProcessData->Process->ClientId.UniqueProcess;
    Event->CtrlRoutine = ProcessData->CtrlRoutine;
    Event->CtrlEvent = CtrlEvent;

    RtlEnterCriticalSection(&CtrlEventLock);

    /* Every event is distinct and must reach the handler: do not coalesce (Windows delivers each) */
    if (CtrlEventCount >= CONSRV_MAX_CTRL_EVENTS)
    {
        RtlLeaveCriticalSection(&CtrlEventLock);
        NtClose(Event->ProcessHandle);
        ConsoleFreeHeap(Event);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    InsertTailList(&CtrlEventQueue, &Event->ListEntry);
    CtrlEventCount++;
    RtlLeaveCriticalSection(&CtrlEventLock);
    NtSetEvent(CtrlEventWake, NULL);

    return STATUS_SUCCESS;
}

PCONSOLE_PROCESS_DATA NTAPI
ConSrvGetConsoleLeaderProcess(IN PCONSRV_CONSOLE Console)
{
    if (Console == NULL) return NULL;

    return CONTAINING_RECORD(Console->ProcessList.Blink,
                             CONSOLE_PROCESS_DATA,
                             ConsoleLink);
}

NTSTATUS NTAPI
ConSrvGetConsoleProcessList(IN PCONSRV_CONSOLE Console,
                            IN OUT PULONG ProcessIdsList,
                            IN ULONG MaxIdListItems,
                            OUT PULONG ProcessIdsTotal)
{
    PCONSOLE_PROCESS_DATA current;
    PLIST_ENTRY current_entry;

    if (Console == NULL || ProcessIdsList == NULL || ProcessIdsTotal == NULL)
        return STATUS_INVALID_PARAMETER;

    *ProcessIdsTotal = 0;

    for (current_entry = Console->ProcessList.Flink;
         current_entry != &Console->ProcessList;
         current_entry = current_entry->Flink)
    {
        current = CONTAINING_RECORD(current_entry, CONSOLE_PROCESS_DATA, ConsoleLink);
        if (++(*ProcessIdsTotal) <= MaxIdListItems)
        {
            *ProcessIdsList++ = HandleToUlong(current->Process->ClientId.UniqueProcess);
        }
    }

    return STATUS_SUCCESS;
}

// ConSrvGenerateConsoleCtrlEvent
NTSTATUS NTAPI
ConSrvConsoleProcessCtrlEvent(IN PCONSRV_CONSOLE Console,
                              IN ULONG ProcessGroupId,
                              IN ULONG CtrlEvent)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PLIST_ENTRY current_entry;
    PCONSOLE_PROCESS_DATA current;

    /* If the console is already being destroyed, just return */
    if (!ConDrvValidateConsoleState((PCONSOLE)Console, CONSOLE_RUNNING))
        return STATUS_UNSUCCESSFUL;

    /*
     * Loop through the process list, from the most recent process
     * (the active one) to the oldest one (the first created, i.e.
     * the console leader process), and for each, send an event
     * (new processes are inserted at the head of the console process list).
     */
    current_entry = Console->ProcessList.Flink;
    while (current_entry != &Console->ProcessList)
    {
        current = CONTAINING_RECORD(current_entry, CONSOLE_PROCESS_DATA, ConsoleLink);
        current_entry = current_entry->Flink;

        /*
         * Only processes belonging to the same process group are signaled.
         * If the process group ID is zero, then all the processes are signaled.
         */
        if (ProcessGroupId == 0 || current->Process->ProcessGroupId == ProcessGroupId)
        {
            NTSTATUS EventStatus = ConSrvConsoleCtrlEvent(CtrlEvent, current);
            /* A failed recipient must not be masked by a later success */
            if (!NT_SUCCESS(EventStatus)) Status = EventStatus;
        }
    }

    return Status;
}

VOID
ConSrvSetProcessFocus(IN PCSR_PROCESS CsrProcess,
                      IN BOOLEAN SetForeground)
{
    // FIXME: Call NtUserSetInformationProcess (currently unimplemented!)
    // for setting Win32 foreground/background flags.

    if (SetForeground)
        CsrSetForegroundPriority(CsrProcess);
    else
        CsrSetBackgroundPriority(CsrProcess);
}

NTSTATUS NTAPI
ConSrvSetConsoleProcessFocus(IN PCONSRV_CONSOLE Console,
                             IN BOOLEAN SetForeground)
{
    PLIST_ENTRY current_entry;
    PCONSOLE_PROCESS_DATA current;

    /* If the console is already being destroyed, just return */
    if (!ConDrvValidateConsoleState((PCONSOLE)Console, CONSOLE_RUNNING))
        return STATUS_UNSUCCESSFUL;

    /*
     * Loop through the process list, from the most recent process
     * to the oldest one, and for each, set its foreground priority.
     */
    current_entry = Console->ProcessList.Flink;
    while (current_entry != &Console->ProcessList)
    {
        current = CONTAINING_RECORD(current_entry, CONSOLE_PROCESS_DATA, ConsoleLink);
        current_entry = current_entry->Flink;

        ConSrvSetProcessFocus(current->Process, SetForeground);
    }

    return STATUS_SUCCESS;
}


/* PUBLIC SERVER APIS *********************************************************/

/* API_NUMBER: ConsolepAlloc */
CON_API_NOCONSOLE(SrvAllocConsole,
                  CONSOLE_ALLOCCONSOLE, AllocConsoleRequest)
{
    NTSTATUS Status = STATUS_SUCCESS;
    CONSOLE_INIT_INFO ConsoleInitInfo;

    if (ProcessData->ConsoleHandle != NULL)
    {
        DPRINT1("Process already has a console\n");
        return STATUS_ACCESS_DENIED;
    }

    if ( !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&AllocConsoleRequest->ConsoleStartInfo,
                                   1,
                                   sizeof(CONSOLE_START_INFO))      ||
         !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&AllocConsoleRequest->ConsoleTitle,
                                   AllocConsoleRequest->TitleLength,
                                   sizeof(BYTE))                    ||
         !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&AllocConsoleRequest->Desktop,
                                   AllocConsoleRequest->DesktopLength,
                                   sizeof(BYTE))                    ||
         !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&AllocConsoleRequest->CurDir,
                                   AllocConsoleRequest->CurDirLength,
                                   sizeof(BYTE))                    ||
         !CsrValidateMessageBuffer(ApiMessage,
                                   (PVOID*)&AllocConsoleRequest->AppName,
                                   AllocConsoleRequest->AppNameLength,
                                   sizeof(BYTE)) )
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* The directory and the application name are used as strings: each ends inside its captured buffer */
    if (!ConSrvTerminateString(AllocConsoleRequest->CurDir, AllocConsoleRequest->CurDirLength) ||
        !ConSrvTerminateString(AllocConsoleRequest->AppName, AllocConsoleRequest->AppNameLength))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Initialize the console initialization info structure */
    ConsoleInitInfo.ConsoleStartInfo = AllocConsoleRequest->ConsoleStartInfo;
    ConsoleInitInfo.IsWindowVisible  = TRUE; // The console window is always visible.
    ConsoleInitInfo.TitleLength      = AllocConsoleRequest->TitleLength;
    ConsoleInitInfo.ConsoleTitle     = AllocConsoleRequest->ConsoleTitle;
    ConsoleInitInfo.DesktopLength    = AllocConsoleRequest->DesktopLength;
    ConsoleInitInfo.Desktop          = AllocConsoleRequest->Desktop;
    ConsoleInitInfo.AppNameLength    = AllocConsoleRequest->AppNameLength;
    ConsoleInitInfo.AppName          = AllocConsoleRequest->AppName;
    ConsoleInitInfo.CurDirLength     = AllocConsoleRequest->CurDirLength;
    ConsoleInitInfo.CurDir           = AllocConsoleRequest->CurDir;

    /* Initialize a new Console owned by the Console Leader Process */
    Status = ConSrvAllocateConsole(ProcessData,
                                   &AllocConsoleRequest->ConsoleStartInfo->InputHandle,
                                   &AllocConsoleRequest->ConsoleStartInfo->OutputHandle,
                                   &AllocConsoleRequest->ConsoleStartInfo->ErrorHandle,
                                   &ConsoleInitInfo);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Console allocation failed\n");
        return Status;
    }

    /* Set the Property-Dialog and Control-Dispatcher handlers */
    ProcessData->PropRoutine = AllocConsoleRequest->PropRoutine;
    ProcessData->CtrlRoutine = AllocConsoleRequest->CtrlRoutine;

    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepAttach */
CON_API_NOCONSOLE(SrvAttachConsole,
                  CONSOLE_ATTACHCONSOLE, AttachConsoleRequest)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PCSR_PROCESS SourceProcess = NULL;  // The parent process.
    PCSR_PROCESS TargetProcess = CsrGetClientThread()->Process; // Ourselves.
    HANDLE ProcessId = ULongToHandle(AttachConsoleRequest->ProcessId);
    PCONSOLE_PROCESS_DATA SourceProcessData, TargetProcessData;
    PCONSRV_CONSOLE Console;

    TargetProcessData = ConsoleGetPerProcessData(TargetProcess);

    if (TargetProcessData->ConsoleHandle != NULL)
    {
        DPRINT1("Process already has a console\n");
        return STATUS_ACCESS_DENIED;
    }

    if (!CsrValidateMessageBuffer(ApiMessage,
                                  (PVOID*)&AttachConsoleRequest->ConsoleStartInfo,
                                  1,
                                  sizeof(CONSOLE_START_INFO)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Check whether we try to attach to the parent's console */
    if (ProcessId == ULongToHandle(ATTACH_PARENT_PROCESS))
    {
        PROCESS_BASIC_INFORMATION ProcessInfo;
        ULONG Length = sizeof(ProcessInfo);

        /* Get the real parent's PID */

        Status = NtQueryInformationProcess(TargetProcess->ProcessHandle,
                                           ProcessBasicInformation,
                                           &ProcessInfo,
                                           Length, &Length);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("SrvAttachConsole - Cannot retrieve basic process info, Status = 0x%08lx\n", Status);
            return Status;
        }

        ProcessId = ULongToHandle(ProcessInfo.InheritedFromUniqueProcessId);
    }

    /* Lock the source process via its PID */
    Status = CsrLockProcessByClientId(ProcessId, &SourceProcess);
    if (!NT_SUCCESS(Status)) return Status;

    SourceProcessData = ConsoleGetPerProcessData(SourceProcess);

    if (SourceProcessData->ConsoleHandle == NULL)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    /* It stays locked from the check until this process belongs to it */
    if (!ConSrvValidateConsole(&Console, SourceProcessData->ConsoleHandle, CONSOLE_RUNNING, TRUE))
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    Status = CheckConsoleAccess(Console->Security, CONSOLE_ACCESS_JOIN);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("The program may not join the console of %p\n", ProcessId);
        LeaveCriticalSection(&Console->Lock);
        goto Quit;
    }

    /*
     * Inherit the console from the parent,
     * if any, otherwise return an error.
     */
    Status = ConSrvInheritConsole(TargetProcessData,
                                  SourceProcessData->ConsoleHandle,
                                  TRUE,
                                  &AttachConsoleRequest->ConsoleStartInfo->InputHandle,
                                  &AttachConsoleRequest->ConsoleStartInfo->OutputHandle,
                                  &AttachConsoleRequest->ConsoleStartInfo->ErrorHandle,
                                  AttachConsoleRequest->ConsoleStartInfo);
    LeaveCriticalSection(&Console->Lock);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Console inheritance failed\n");
        goto Quit;
    }

    /* Set the Property-Dialog and Control-Dispatcher handlers */
    TargetProcessData->PropRoutine = AttachConsoleRequest->PropRoutine;
    TargetProcessData->CtrlRoutine = AttachConsoleRequest->CtrlRoutine;

    Status = STATUS_SUCCESS;

Quit:
    /* Unlock the "source" process and exit */
    CsrUnlockProcess(SourceProcess);
    return Status;
}

/* API_NUMBER: ConsolepFree */
CON_API_NOCONSOLE(SrvFreeConsole,
                  CONSOLE_FREECONSOLE, FreeConsoleRequest)
{
    /*
     * If this process doesn't have a console handle, bail out immediately.
     * Also the passed console handle should be the same as the process' one.
     */
    if ((FreeConsoleRequest->ConsoleHandle == NULL) ||
        (FreeConsoleRequest->ConsoleHandle != ProcessData->ConsoleHandle))
    {
        return STATUS_INVALID_HANDLE; // STATUS_ACCESS_DENIED;
    }

    return ConSrvRemoveConsole(ProcessData);
}

NTSTATUS NTAPI
ConDrvGetConsoleMode(IN PCONSOLE Console,
                     IN PCONSOLE_IO_OBJECT Object,
                     OUT PULONG ConsoleMode);
/* API_NUMBER: ConsolepGetMode */
CON_API(SrvGetConsoleMode,
        CONSOLE_GETSETCONSOLEMODE, ConsoleModeRequest)
{
    NTSTATUS Status;
    PCONSOLE_IO_OBJECT Object;
    PULONG ConsoleMode = &ConsoleModeRequest->Mode;

    Status = ConSrvGetObject(ProcessData,
                             ConsoleModeRequest->Handle,
                             &Object, NULL, GENERIC_READ, TRUE, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Object->Console);

    /* Get the standard console modes */
    Status = ConDrvGetConsoleMode((PCONSOLE)Console, Object, ConsoleMode);
    if (NT_SUCCESS(Status))
    {
        /*
         * If getting the console modes succeeds, then retrieve
         * the extended CONSRV-specific input modes.
         */
        if (INPUT_BUFFER == Object->Type)
        {
            if (Console->InsertMode || Console->QuickEdit || Console->AutoPosition || Console->ExtendedFlags)
            {
                /* Windows also adds ENABLE_EXTENDED_FLAGS, even if it's not documented on MSDN */
                *ConsoleMode |= ENABLE_EXTENDED_FLAGS;

                if (Console->InsertMode) *ConsoleMode |= ENABLE_INSERT_MODE;
                if (Console->QuickEdit ) *ConsoleMode |= ENABLE_QUICK_EDIT_MODE;
                if (Console->AutoPosition) *ConsoleMode |= ENABLE_AUTO_POSITION;
            }
        }
    }

    ConSrvReleaseObject(Object, TRUE);
    return Status;
}

NTSTATUS NTAPI
ConDrvSetConsoleMode(IN PCONSOLE Console,
                     IN PCONSOLE_IO_OBJECT Object,
                     IN ULONG ConsoleMode);
/* API_NUMBER: ConsolepSetMode */
CON_API(SrvSetConsoleMode,
        CONSOLE_GETSETCONSOLEMODE, ConsoleModeRequest)
{
#define CONSOLE_VALID_CONTROL_MODES ( ENABLE_EXTENDED_FLAGS | \
                                      ENABLE_INSERT_MODE    | ENABLE_QUICK_EDIT_MODE | \
                                      ENABLE_AUTO_POSITION )

    NTSTATUS Status;
    PCONSOLE_IO_OBJECT Object;
    ULONG ConsoleMode = ConsoleModeRequest->Mode;

    Status = ConSrvGetObject(ProcessData,
                             ConsoleModeRequest->Handle,
                             &Object, NULL, GENERIC_WRITE, TRUE, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT((PCONSOLE)Console == Object->Console);

    /*
     * Set the standard console modes (without the CONSRV-specific input modes).
     * The control modes only exist for the input buffer: for a screen buffer
     * they are invalid like any other unknown mode (Windows rejects 0x20).
     */
    if (INPUT_BUFFER == Object->Type)
        ConsoleMode &= ~CONSOLE_VALID_CONTROL_MODES; // Remove CONSRV-specific input modes.
    Status = ConDrvSetConsoleMode((PCONSOLE)Console, Object, ConsoleMode);
    if (NT_SUCCESS(Status))
    {
        /*
         * If setting the console modes succeeds, then set
         * the extended CONSRV-specific input modes.
         */
        if (INPUT_BUFFER == Object->Type)
        {
            ConsoleMode = ConsoleModeRequest->Mode;

            if (ConsoleMode & CONSOLE_VALID_CONTROL_MODES)
            {
                if (ConsoleMode & ENABLE_EXTENDED_FLAGS)
                {
                    Console->InsertMode = !!(ConsoleMode & ENABLE_INSERT_MODE);
                    Console->QuickEdit  = !!(ConsoleMode & ENABLE_QUICK_EDIT_MODE);
                    Console->AutoPosition = !!(ConsoleMode & ENABLE_AUTO_POSITION);
                    Console->ExtendedFlags = TRUE;
                }
                else if (ConsoleMode & (ENABLE_INSERT_MODE | ENABLE_QUICK_EDIT_MODE))
                {
                    /* Insert mode and QuickEdit without ENABLE_EXTENDED_FLAGS are invalid */
                    Status = STATUS_INVALID_PARAMETER;
                }
                else
                {
                    /*
                     * ENABLE_AUTO_POSITION alone is accepted: it is kept, insert
                     * mode and QuickEdit go off, and GetConsoleMode reports it
                     * with ENABLE_EXTENDED_FLAGS.
                     */
                    Console->InsertMode = FALSE;
                    Console->QuickEdit  = FALSE;
                    Console->AutoPosition = TRUE;
                    Console->ExtendedFlags = TRUE;
                }
            }
            else
            {
                /*
                 * A mode without ENABLE_EXTENDED_FLAGS turns insert mode and
                 * QuickEdit off, as on Windows 10 (GetConsoleMode then reports
                 * neither). This is how a program that sets its own input mode
                 * (for example only ENABLE_MOUSE_INPUT) gets the mouse events:
                 * with QuickEdit on, the mouse selects text instead.
                 */
                Console->InsertMode = FALSE;
                Console->QuickEdit  = FALSE;
                Console->AutoPosition = FALSE;
                Console->ExtendedFlags = FALSE;
            }
        }
    }

    ConSrvReleaseObject(Object, TRUE);
    return Status;
}

/* API_NUMBER: ConsolepGetTitle */
CON_API(SrvGetConsoleTitle,
        CONSOLE_GETSETCONSOLETITLE, TitleRequest)
{
    ULONG Length;

    if (!CsrValidateMessageBuffer(ApiMessage,
                                  (PVOID)&TitleRequest->Title,
                                  TitleRequest->Length,
                                  sizeof(BYTE)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Copy title of the console to the user title buffer */
    if (TitleRequest->Unicode)
    {
        if (TitleRequest->Length >= sizeof(WCHAR))
        {
            Length = min(TitleRequest->Length - sizeof(WCHAR), Console->Title.Length);
            RtlCopyMemory(TitleRequest->Title, Console->Title.Buffer, Length);
            ((PWCHAR)TitleRequest->Title)[Length / sizeof(WCHAR)] = UNICODE_NULL;
        }

        /* The length of the whole title, also when the buffer has only a part of it */
        TitleRequest->Length = Console->Title.Length;
    }
    else
    {
        if (TitleRequest->Length >= sizeof(CHAR))
        {
            /* The title comes as a whole or not at all, and needs no room for a terminator */
            Length = WideCharToMultiByte(Console->InputCodePage, 0,
                                         Console->Title.Buffer, Console->Title.Length / sizeof(WCHAR),
                                         NULL, 0, NULL, NULL);
            if (Length > TitleRequest->Length)
                return STATUS_BUFFER_TOO_SMALL;

            Length = WideCharToMultiByte(Console->InputCodePage, 0,
                                         Console->Title.Buffer, Console->Title.Length / sizeof(WCHAR),
                                         TitleRequest->Title, TitleRequest->Length, NULL, NULL);
            TitleRequest->Length = Length;
        }
        else
        {
            TitleRequest->Length = Console->Title.Length / sizeof(WCHAR);
        }
    }

    return STATUS_SUCCESS;
}

/*
 * The first program that connects to a pseudoconsole gives the console its title, as
 * the program that a console is made for does. The console was made for its host.
 * Length is in bytes.
 */
VOID
ConSrvSetFirstTitle(PCONSOLE_PROCESS_DATA ProcessData,
                    PCWCH Title,
                    ULONG Length)
{
    PCONSRV_CONSOLE Console;
    PWCHAR Buffer;

    if (!NT_SUCCESS(ConSrvGetConsole(ProcessData, &Console, TRUE)))
        return;

    if (Console->TitlePending)
    {
        Console->TitlePending = FALSE;
        Length -= Length % sizeof(WCHAR);
        Buffer = ConsoleAllocHeap(HEAP_ZERO_MEMORY, Length + sizeof(WCHAR));
        if (Buffer)
        {
            RtlCopyMemory(Buffer, Title, Length);
            if (Console->Title.Buffer) ConsoleFreeHeap(Console->Title.Buffer);
            Console->Title.Buffer = Buffer;
            Console->Title.Length = (USHORT)Length;
            Console->Title.MaximumLength = Console->Title.Length + sizeof(WCHAR);
            TermChangeTitle(Console);
        }
    }

    ConSrvReleaseConsole(Console, TRUE);
}

/* API_NUMBER: ConsolepSetTitle */
CON_API(SrvSetConsoleTitle,
        CONSOLE_GETSETCONSOLETITLE, TitleRequest)
{
    PWCHAR Buffer;
    ULONG  Length;

    if (!CsrValidateMessageBuffer(ApiMessage,
                                  (PVOID)&TitleRequest->Title,
                                  TitleRequest->Length,
                                  sizeof(BYTE)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (TitleRequest->Unicode)
    {
        /* Length is in bytes */
        Length = TitleRequest->Length;
    }
    else
    {
        /* Use the console input CP for the conversion */
        Length = MultiByteToWideChar(Console->InputCodePage, 0,
                                     TitleRequest->Title, TitleRequest->Length,
                                     NULL, 0);
        /* The returned Length was in number of wchars, convert it in bytes */
        Length *= sizeof(WCHAR);
    }

    /* The length of the title and its terminator are kept in ULONGs, which a request cannot make wrap */
    if (Length > MAXULONG - sizeof(WCHAR))
        return STATUS_INVALID_PARAMETER;

    /* Allocate a new buffer to hold the new title (NULL-terminated) */
    Buffer = ConsoleAllocHeap(HEAP_ZERO_MEMORY, Length + sizeof(WCHAR));
    if (!Buffer)
        return STATUS_NO_MEMORY;

    /* Free the old title */
    ConsoleTitleFree(&Console->Title);

    /* Copy title to console */
    Console->Title.Buffer = Buffer;
    Console->Title.Length = Length;
    Console->Title.MaximumLength = Console->Title.Length + sizeof(WCHAR);

    if (TitleRequest->Unicode)
    {
        RtlCopyMemory(Console->Title.Buffer, TitleRequest->Title, Console->Title.Length);
    }
    else
    {
        MultiByteToWideChar(Console->InputCodePage, 0,
                            TitleRequest->Title, TitleRequest->Length,
                            Console->Title.Buffer,
                            Console->Title.Length / sizeof(WCHAR));
    }

    /* NULL-terminate */
    Console->Title.Buffer[Console->Title.Length / sizeof(WCHAR)] = UNICODE_NULL;

    TermChangeTitle(Console);

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
ConDrvGetConsoleCP(IN PCONSOLE Console,
                   OUT PUINT CodePage,
                   IN BOOLEAN OutputCP);
/* API_NUMBER: ConsolepGetCP */
CON_API(SrvGetConsoleCP,
        CONSOLE_GETINPUTOUTPUTCP, GetConsoleCPRequest)
{
    DPRINT("SrvGetConsoleCP, getting %s Code Page\n",
            GetConsoleCPRequest->OutputCP ? "Output" : "Input");

    return ConDrvGetConsoleCP((PCONSOLE)Console,
                              &GetConsoleCPRequest->CodePage,
                              GetConsoleCPRequest->OutputCP);
}

NTSTATUS NTAPI
ConDrvSetConsoleCP(IN PCONSOLE Console,
                   IN UINT CodePage,
                   IN BOOLEAN OutputCP);
/* API_NUMBER: ConsolepSetCP */
CON_API(SrvSetConsoleCP,
        CONSOLE_SETINPUTOUTPUTCP, SetConsoleCPRequest)
{
    DPRINT("SrvSetConsoleCP, setting %s Code Page\n",
            SetConsoleCPRequest->OutputCP ? "Output" : "Input");

    return ConDrvSetConsoleCP((PCONSOLE)Console,
                              SetConsoleCPRequest->CodePage,
                              SetConsoleCPRequest->OutputCP);
}

/* API_NUMBER: ConsolepGetProcessList */
CON_API(SrvGetConsoleProcessList,
        CONSOLE_GETPROCESSLIST, GetProcessListRequest)
{
    if (!CsrValidateMessageBuffer(ApiMessage,
                                  (PVOID)&GetProcessListRequest->ProcessIdsList,
                                  GetProcessListRequest->ProcessCount,
                                  sizeof(DWORD)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    return ConSrvGetConsoleProcessList(Console,
                                       GetProcessListRequest->ProcessIdsList,
                                       GetProcessListRequest->ProcessCount,
                                       &GetProcessListRequest->ProcessCount);
}

/* API_NUMBER: ConsolepGenerateCtrlEvent */
CON_API(SrvGenerateConsoleCtrlEvent,
        CONSOLE_GENERATECTRLEVENT, GenerateCtrlEventRequest)
{
    if (GenerateCtrlEventRequest->CtrlEvent != CTRL_C_EVENT &&
        GenerateCtrlEventRequest->CtrlEvent != CTRL_BREAK_EVENT)
    {
        return STATUS_INVALID_PARAMETER;
    }
    return ConSrvConsoleProcessCtrlEvent(Console,
                                         GenerateCtrlEventRequest->ProcessGroupId,
                                         GenerateCtrlEventRequest->CtrlEvent);
}

/* API_NUMBER: ConsolepNotifyLastClose */
CON_API(SrvConsoleNotifyLastClose,
        CONSOLE_NOTIFYLASTCLOSE, NotifyLastCloseRequest)
{
    /* Only one process is allowed to be registered for last close notification */
    if (Console->NotifyLastClose)
        return STATUS_ACCESS_DENIED;

    Console->NotifyLastClose = TRUE;
    Console->NotifiedLastCloseProcess = ProcessData;
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepGetMouseInfo */
CON_API(SrvGetConsoleMouseInfo,
        CONSOLE_GETMOUSEINFO, GetMouseInfoRequest)
{
    /* Just retrieve the number of buttons of the mouse attached to this console */
    GetMouseInfoRequest->NumButtons = GetSystemMetrics(SM_CMOUSEBUTTONS);
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepSetKeyShortcuts */
CSR_API(SrvSetConsoleKeyShortcuts)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}

/* API_NUMBER: ConsolepGetKeyboardLayoutName */
CON_API(SrvGetConsoleKeyboardLayoutName,
        CONSOLE_GETKBDLAYOUTNAME, GetKbdLayoutNameRequest)
{
    /* Windows 10 answers the Unicode call with "not implemented" */
    if (!GetKbdLayoutNameRequest->Ansi)
        return STATUS_NOT_IMPLEMENTED;

    /* Retrieve the keyboard layout name of the system */
    GetKeyboardLayoutNameA((PCHAR)GetKbdLayoutNameRequest->LayoutBuffer);
    return STATUS_SUCCESS;
}

/* API_NUMBER: ConsolepCharType */
CSR_API(SrvGetConsoleCharType)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}

/* API_NUMBER: ConsolepSetLocalEUDC */
CSR_API(SrvSetConsoleLocalEUDC)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}

/* API_NUMBER: ConsolepSetCursorMode */
CSR_API(SrvSetConsoleCursorMode)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}

/* API_NUMBER: ConsolepGetCursorMode */
CSR_API(SrvGetConsoleCursorMode)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}

/* API_NUMBER: ConsolepGetNlsMode */
CSR_API(SrvGetConsoleNlsMode)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}

/* API_NUMBER: ConsolepSetNlsMode */
CSR_API(SrvSetConsoleNlsMode)
{
    DPRINT1("%s not yet implemented\n", __FUNCTION__);
    return STATUS_NOT_IMPLEMENTED;
}

/* API_NUMBER: ConsolepGetLangId */
CON_API(SrvGetConsoleLangId,
        CONSOLE_GETLANGID, LangIdRequest)
{
    /*
     * Quoting MS Terminal, see function GetConsoleLangId() at
     * https://github.com/microsoft/terminal/blob/1e00843598d980c5009d17ff943cb78b78d4af9e/src/host/srvinit.cpp#L694
     * "Only attempt to return the Lang ID if the Windows ACP on console
     * launch was an East Asian Code Page."
     *
     * The underlying logic is as follows:
     *
     * - When the current user's UI language is *not* CJK, the user expects
     *   to not see any CJK output to the console by default, even if its
     *   output has been set to a CJK code page (this is possible when CJK
     *   fonts are installed on the system). That is, of course, unless if
     *   the attached console program chooses to actually output CJK text.
     *   Whatever current language of the running program's thread should
     *   be kept: STATUS_NOT_SUPPORTED is returned.
     *
     * - When the current user's UI language *is* CJK, the user expects to
     *   see CJK output to the console by default when its code page is CJK.
     *   A valid LangId is returned in this case to ensure this.
     *   However, if the console code page is not CJK, then it is evident
     *   that CJK text will not be able to be correctly shown, and therefore
     *   we should fall back to a standard language that can be shown, namely
     *   en-US english, instead of keeping the current language.
     */

    BYTE UserCharSet = CodePageToCharSet(GetACP());
    if (!IsCJKCharSet(UserCharSet))
        return STATUS_NOT_SUPPORTED;

    /* Return a "best-suited" language ID corresponding
     * to the active console output code page. */
    switch (Console->OutputCodePage)
    {
/** ReactOS-specific: do nothing if the code page is UTF-8. This will allow
 ** programs to naturally output in whatever current language they are. **/
    case CP_UTF8:
        return STATUS_NOT_SUPPORTED;
/** End ReactOS-specific **/
    case CP_JAPANESE:
        LangIdRequest->LangId = MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT);
        break;
    case CP_KOREAN:
        LangIdRequest->LangId = MAKELANGID(LANG_KOREAN, SUBLANG_KOREAN);
        break;
    case CP_CHINESE_SIMPLIFIED:
        LangIdRequest->LangId = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
        break;
    case CP_CHINESE_TRADITIONAL:
        LangIdRequest->LangId = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL);
        break;
    default:
        /* Default to en-US english otherwise */
        LangIdRequest->LangId = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
        break;
    }

    return STATUS_SUCCESS;
}

/* EOF */
