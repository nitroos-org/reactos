/* ReactOS WoW64 USER IME and input-context translation.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "wow64win.h"
#include <reactos/undocuser.h>

typedef struct {
    ULONG hkl; IMEINFO ImeInfo; WCHAR wszUIClass[16];
    ULONG fdwInitConvMode; INT fInitOpen, fLoadFlag; DWORD dwProdVersion, dwImeWinVersion;
    WCHAR wszImeDescription[50], wszImeFile[80]; ULONG Flags;
} IMEINFOEX32;
C_ASSERT(sizeof(IMEINFO) == 28);
C_ASSERT(sizeof(IMEINFOEX32) == 348);
C_ASSERT(sizeof(IMEINFOEX) == 352);
C_ASSERT(FIELD_OFFSET(IMEINFOEX32, ImeInfo) == 4 && FIELD_OFFSET(IMEINFOEX32, wszImeDescription) == 84);
C_ASSERT(FIELD_OFFSET(IMEINFOEX32, wszImeFile) == 184 && FIELD_OFFSET(IMEINFOEX32, Flags) == 344);
C_ASSERT(FIELD_OFFSET(IMEINFOEX, ImeInfo) == 8 && FIELD_OFFSET(IMEINFOEX, wszImeDescription) == 88);
C_ASSERT(FIELD_OFFSET(IMEINFOEX, wszImeFile) == 188 && FIELD_OFFSET(IMEINFOEX, wszImeFile) + sizeof(((IMEINFOEX *)0)->wszImeFile) == 348);

/* NtUserLoadKeyboardLayoutEx: the layout tables of a multi-table layout (kbdjpn, kbdkor) with the handles of
   their files, which are 32 bits wide in the guest */
typedef struct {
    ULONG hFile; ULONG offTable;
} KBDTABLE_MULTI_AUX_ENTRY32;
typedef struct {
    KBDTABLE_MULTI Multi; WCHAR szRealDllName[MAX_LAYOUT_FILENAME];
    KBDTABLE_MULTI_AUX_ENTRY32 AuxEntries[KBDTABLE_MULTI_MAX];
} KBDTABLE_MULTI_EX32;
C_ASSERT(sizeof(KBDTABLE_MULTI) == 4 + KBDTABLE_MULTI_MAX * 72);
C_ASSERT(sizeof(KBDTABLE_MULTI_EX32) == sizeof(KBDTABLE_MULTI) + MAX_LAYOUT_FILENAME * sizeof(WCHAR) + KBDTABLE_MULTI_MAX * 8);

/* A 32-bit user32 cannot load the layout DLLs (64-bit images for the 64-bit win32k). It calls
   NtUserLoadKeyboardLayoutEx without a file and with table offset 0, and names the DLL in
   KBDTABLE_MULTI_EX.szRealDllName. Here the native DLL is loaded the way the 64-bit user32 does it:
   the "real" DLL it may redirect to is followed, the offsets of the main and NLS tables are taken
   from KbdLayerDescriptor / KbdNlsLayerDescriptor, and the file is opened for win32k. */
typedef PVOID (WINAPI *PFN_KBD_DESCRIPTOR)(VOID);
typedef BOOL (WINAPI *PFN_KBD_REALDLL)(ULONG, PWSTR, PVOID, PVOID);
typedef BOOL (WINAPI *PFN_KBD_REALDLL_NT4)(PWSTR);

static BOOL KbdValidDllName(const WCHAR *Name)
{
    SIZE_T i;
    for (i = 0; i < MAX_LAYOUT_FILENAME && Name[i]; i++)
        if (Name[i] == L'\\' || Name[i] == L'/' || Name[i] == L':') return FALSE;
    return i > 0 && i < MAX_LAYOUT_FILENAME;
}

/* Path = <SystemRoot>\System32\<Name>, zero-terminated */
static BOOL KbdSystemPath(WCHAR *Path, SIZE_T cchPath, const WCHAR *Name)
{
    UNICODE_STRING Us;
    RtlInitEmptyUnicodeString(&Us, Path, (USHORT)((cchPath - 1) * sizeof(WCHAR)));
    if (!KbdValidDllName(Name) ||
        !NT_SUCCESS(RtlAppendUnicodeToString(&Us, SharedUserData->NtSystemRoot)) ||
        !NT_SUCCESS(RtlAppendUnicodeToString(&Us, L"\\System32\\")) ||
        !NT_SUCCESS(RtlAppendUnicodeToString(&Us, Name)))
        return FALSE;
    Path[Us.Length / sizeof(WCHAR)] = UNICODE_NULL;
    return TRUE;
}

static PVOID KbdLoadNative(const WCHAR *Name, WCHAR *Path, SIZE_T cchPath)
{
    UNICODE_STRING Us;
    PVOID Base = NULL;
    if (!KbdSystemPath(Path, cchPath, Name))
        return NULL;
    RtlInitUnicodeString(&Us, Path);
    return NT_SUCCESS(LdrLoadDll(NULL, NULL, &Us, &Base)) ? Base : NULL;
}

static PVOID KbdProc(PVOID Base, PCSTR Name)
{
    ANSI_STRING As;
    PVOID Proc = NULL;
    RtlInitAnsiString(&As, Name);
    return NT_SUCCESS(LdrGetProcedureAddress(Base, &As, 0, &Proc)) ? Proc : NULL;
}

static HANDLE KbdOpenNativeLayout(const WCHAR *DllName, ULONG Klid, PULONG OffTable)
{
    WCHAR Path[MAX_PATH], RealName[MAX_PATH];
    PVOID Base, RealBase;
    PFN_KBD_DESCRIPTOR Main, Nls;
    PFN_KBD_REALDLL Real;
    PFN_KBD_REALDLL_NT4 RealNT4;
    UNICODE_STRING NtPath;
    OBJECT_ATTRIBUTES Oa;
    IO_STATUS_BLOCK Iosb;
    HANDLE File = NULL;
    INT_PTR MainOff = 0, NlsOff = 0;
    BOOL Ok = FALSE;

    Base = KbdLoadNative(DllName, Path, ARRAYSIZE(Path));
    if (!Base)
        return NULL;
    /* The layout DLL code can fault */
    _SEH2_TRY
    {
        if (_wcsicmp(DllName, L"kbdus.dll") != 0)
        {
            Real = (PFN_KBD_REALDLL)KbdProc(Base, "KbdLayerRealDllFile");
            RealNT4 = (PFN_KBD_REALDLL_NT4)KbdProc(Base, "KbdLayerRealDllFileNT4");
            RealName[0] = UNICODE_NULL;
            if ((Real && Real(Klid, RealName, NULL, NULL)) || (RealNT4 && RealNT4(RealName)))
            {
                RealName[MAX_PATH - 1] = UNICODE_NULL;
                RealBase = KbdLoadNative(RealName, Path, ARRAYSIZE(Path));
                if (RealBase)
                {
                    LdrUnloadDll(Base);
                    Base = RealBase;
                }
                else if (!KbdSystemPath(Path, ARRAYSIZE(Path), DllName))
                {
                    _SEH2_LEAVE;
                }
            }
        }
        Main = (PFN_KBD_DESCRIPTOR)KbdProc(Base, "KbdLayerDescriptor");
        Nls = (PFN_KBD_DESCRIPTOR)KbdProc(Base, "KbdNlsLayerDescriptor");
        if (Main)
            MainOff = (PBYTE)Main() - (PBYTE)Base;
        if (Nls)
            NlsOff = (PBYTE)Nls() - (PBYTE)Base;
        Ok = MainOff > 0 && MainOff <= MAXWORD && NlsOff >= 0 && NlsOff <= MAXWORD;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Ok = FALSE; }
    _SEH2_END;
    LdrUnloadDll(Base);
    if (!Ok || !RtlDosPathNameToNtPathName_U(Path, &NtPath, NULL, NULL))
        return NULL;
    InitializeObjectAttributes(&Oa, &NtPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(NtOpenFile(&File, FILE_GENERIC_READ, &Oa, &Iosb, FILE_SHARE_READ,
                               FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE)))
        File = NULL;
    RtlFreeUnicodeString(&NtPath);
    if (File)
        *OffTable = MAKELONG(MainOff, NlsOff);
    return File;
}

/* The handle table holds fewer than 0x8000 objects, which bounds any HIMC list. */
#define HIMC_LIST_MAX 0x10000

static BOOL GuestRange(ULONG Address, ULONG64 Size)
{
    return Address && (ULONG64)Address + Size <= 0x100000000ULL;
}

/* Mirrors ProbeForWrite: touching each page lets a stack guard page grow the stack instead of failing. */
static BOOL GuestWritable(ULONG Address, ULONG64 Size)
{
    ULONG64 Off;
    BOOL Ok = TRUE;
    if (!Size) return TRUE;
    if (!GuestRange(Address, Size)) return FALSE;
    _SEH2_TRY
    {
        for (Off = 0; Off < Size; Off += 0x1000)
            *(volatile BYTE *)P32(Address + Off) = *(volatile BYTE *)P32(Address + Off);
        *(volatile BYTE *)P32(Address + Size - 1) = *(volatile BYTE *)P32(Address + Size - 1);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Ok = FALSE; }
    _SEH2_END;
    return Ok;
}

static VOID ImeInfoExIn(IMEINFOEX *To, const IMEINFOEX32 *From)
{
    RtlZeroMemory(To, sizeof(*To));
    To->hkl = H32(From->hkl);
    To->ImeInfo = From->ImeInfo;
    RtlCopyMemory(To->wszUIClass, From->wszUIClass, sizeof(To->wszUIClass));
    To->fdwInitConvMode = From->fdwInitConvMode; To->fInitOpen = From->fInitOpen; To->fLoadFlag = From->fLoadFlag;
    To->dwProdVersion = From->dwProdVersion; To->dwImeWinVersion = From->dwImeWinVersion;
    RtlCopyMemory(To->wszImeDescription, From->wszImeDescription, sizeof(To->wszImeDescription));
    RtlCopyMemory(To->wszImeFile, From->wszImeFile, sizeof(To->wszImeFile));
    /* The bitfield word closes both layouts; copying it whole keeps reserved bits. */
    RtlCopyMemory((PUCHAR)To + sizeof(*To) - sizeof(ULONG), &From->Flags, sizeof(ULONG));
}

static VOID ImeInfoExOut(IMEINFOEX32 *To, const IMEINFOEX *From)
{
    To->hkl = HandleToUlong(From->hkl);
    To->ImeInfo = From->ImeInfo;
    RtlCopyMemory(To->wszUIClass, From->wszUIClass, sizeof(To->wszUIClass));
    To->fdwInitConvMode = From->fdwInitConvMode; To->fInitOpen = From->fInitOpen; To->fLoadFlag = From->fLoadFlag;
    To->dwProdVersion = From->dwProdVersion; To->dwImeWinVersion = From->dwImeWinVersion;
    RtlCopyMemory(To->wszImeDescription, From->wszImeDescription, sizeof(To->wszImeDescription));
    RtlCopyMemory(To->wszImeFile, From->wszImeFile, sizeof(To->wszImeFile));
    RtlCopyMemory(&To->Flags, (const UCHAR *)From + sizeof(*From) - sizeof(ULONG), sizeof(ULONG));
}

static ULONG_PTR BuildHimcList(ULONG *a)
{
    HIMC *List = NULL; ULONG Native = min(a[1], HIMC_LIST_MAX), Real = 0, i; NTSTATUS Status = STATUS_UNSUCCESSFUL;
    /* Native probes the list, then the count, before writing either; failure leaves them untouched. */
    if (!GuestWritable(a[2], (ULONG64)a[1] * sizeof(ULONG)) || !GuestWritable(a[3], sizeof(ULONG)))
        return STATUS_UNSUCCESSFUL;
    if (Native)
    {
        List = RtlAllocateHeap(RtlGetProcessHeap(), 0, (SIZE_T)Native * sizeof(HIMC));
        if (!List) return STATUS_NO_MEMORY;
    }
    _SEH2_TRY
    {
        Status = NtUserBuildHimcList(a[0], Native, List, &Real);
        /* The native service fills the count and list for both of these results. */
        if (Status == STATUS_SUCCESS || Status == STATUS_BUFFER_TOO_SMALL)
        {
            for (i = 0; i < min(Real, Native); ++i) ((ULONG *)P(2))[i] = HandleToUlong(List[i]);
            *(ULONG *)P(3) = Real;
        }
    }
    _SEH2_FINALLY { if (List) RtlFreeHeap(RtlGetProcessHeap(), 0, List); }
    _SEH2_END;
    return Status;
}

ULONG_PTR Wow64WinUserImeService(ULONG Number, ULONG *a)
{
    switch (Number)
    {
    case W64_NtUserBuildHimcList: return BuildHimcList(a);
    case W64_NtUserGetImeHotKey:
    {
        UINT Modifiers = 0, Key = 0; HKL Layout = NULL; BOOL Ret;
        if (!GuestWritable(a[1], sizeof(ULONG)) || !GuestWritable(a[2], sizeof(ULONG)) || (a[3] && !GuestWritable(a[3], sizeof(ULONG))))
            return FALSE;
        Ret = NtUserGetImeHotKey(a[0], &Modifiers, &Key, a[3] ? &Layout : NULL);
        if (Ret)
        {
            *(ULONG *)P(1) = Modifiers; *(ULONG *)P(2) = Key;
            if (a[3]) *(ULONG *)P(3) = HandleToUlong(Layout);
        }
        return Ret;
    }
    case W64_NtUserGetImeInfoEx:
    {
        IMEINFOEX Info; IMEINFOEX32 Guest; BOOL Ret;
        if (!GuestRange(a[0], sizeof(Guest))) return FALSE;
        Guest = *(const IMEINFOEX32 *)P(0);
        ImeInfoExIn(&Info, &Guest);
        Ret = NtUserGetImeInfoEx(&Info, (IMEINFOEXCLASS)a[1]);
        if (!Ret || !GuestWritable(a[0], sizeof(Guest))) return FALSE;
        ImeInfoExOut(&Guest, &Info); *(IMEINFOEX32 *)P(0) = Guest;
        return TRUE;
    }
    case W64_NtUserSetImeInfoEx:
    {
        IMEINFOEX Info; IMEINFOEX32 Guest;
        if (!GuestRange(a[0], sizeof(Guest))) return FALSE;
        Guest = *(const IMEINFOEX32 *)P(0);
        ImeInfoExIn(&Info, &Guest);
        return NtUserSetImeInfoEx(&Info);
    }
    case W64_NtUserLoadKeyboardLayoutEx:
    {
        UNICODE_STRING Id; const STRING32 *Guest = P(4); BOOL Valid = GuestRange(a[4], sizeof(*Guest));
        KBDTABLE_MULTI_EX Multi; PKBDTABLE_MULTI_EX pMulti = P(2);
        ULONG i;
        if (Valid)
        {
            _SEH2_TRY { Id.Length = Guest->Length; Id.MaximumLength = Guest->MaximumLength; Id.Buffer = P32(Guest->Buffer); }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { Valid = FALSE; }
            _SEH2_END;
        }
        /* The tables are translated when they can be read; otherwise the guest pointer goes down and the kernel's
           probe reports the fault */
        if (a[2] && GuestRange(a[2], sizeof(KBDTABLE_MULTI_EX32)))
        {
            const KBDTABLE_MULTI_EX32 *GuestMulti = P(2);
            _SEH2_TRY
            {
                RtlZeroMemory(&Multi, sizeof(Multi));
                Multi.Multi = GuestMulti->Multi;
                RtlCopyMemory(Multi.szRealDllName, GuestMulti->szRealDllName, sizeof(Multi.szRealDllName));
                for (i = 0; i < KBDTABLE_MULTI_MAX; i++)
                {
                    Multi.AuxEntries[i].hFile = H32(GuestMulti->AuxEntries[i].hFile);
                    Multi.AuxEntries[i].offTable = GuestMulti->AuxEntries[i].offTable;
                }
                pMulti = &Multi;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { }
            _SEH2_END;
        }
        /* No file and offset 0, with a DLL name: the 32-bit user32 asks for the native layout DLL */
        if (a[0] == 0 && a[1] == 0 && pMulti == &Multi && Multi.szRealDllName[0])
        {
            HANDLE File;
            ULONG Off = 0, Klid = 0;
            HKL Ret;
            WCHAR KlidText[KL_NAMELENGTH] = { 0 };
            UNICODE_STRING KlidStr;
            Multi.szRealDllName[MAX_LAYOUT_FILENAME - 1] = UNICODE_NULL;
            Multi.Multi.nTables = 0;
            if (Valid)
            {
                _SEH2_TRY { RtlCopyMemory(KlidText, Id.Buffer, min(Id.Length, (KL_NAMELENGTH - 1) * sizeof(WCHAR))); }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { KlidText[0] = UNICODE_NULL; }
                _SEH2_END;
                RtlInitUnicodeString(&KlidStr, KlidText);
                RtlUnicodeStringToInteger(&KlidStr, 16, &Klid);
            }
            File = KbdOpenNativeLayout(Multi.szRealDllName, Klid, &Off);
            if (!File)
            {
                NtCurrentTeb()->LastErrorValue = ERROR_MOD_NOT_FOUND;
                return 0;
            }
            Ret = NtUserLoadKeyboardLayoutEx(File, Off, &Multi, H(3), Valid ? &Id : NULL, a[5], a[6]);
            NtClose(File);
            return HandleToUlong(Ret);
        }
        /* An unreadable ID goes down as NULL so the kernel validates Flags before it faults on the ID. */
        return HandleToUlong(NtUserLoadKeyboardLayoutEx(H(0), a[1], pMulti, H(3), Valid ? &Id : NULL, a[5], a[6]));
    }
    default:
        return Wow64WinUserDisplayService(Number, a);
    }
}
