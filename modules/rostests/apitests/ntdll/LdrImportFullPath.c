/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.0-or-later (https://spdx.org/licenses/LGPL-2.0-or-later)
 * PURPOSE:     A static import that names its DLL by a full path uses the module loaded from there
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The test writes small DLLs of its own (one section, no entry point, no code) into a directory under %TEMP%:
 * one that exports a value and one for every case that imports it by the names of the case.
 */

#include "precomp.h"

#ifdef _WIN64
#define TEST_MACHINE IMAGE_FILE_MACHINE_AMD64
#define TEST_MACHINE_FLAG IMAGE_FILE_LARGE_ADDRESS_AWARE
#else
#define TEST_MACHINE IMAGE_FILE_MACHINE_I386
#define TEST_MACHINE_FLAG IMAGE_FILE_32BIT_MACHINE
#endif

#define SECTION_RVA 0x1000
#define SECTION_RAW 0x200
#define SECTION_SIZE 0x1000
#define THUNKS(i) (0x100 + 0x40 * (i))      /* import lookup table and import address table, two entries each */
#define NAME_SIZE 0x180
#define NAMES(i) (0x400 + NAME_SIZE * (i))
#define EMPTY_RELOC 0xff0
#define MAX_IMPORTS 3

static CHAR TestDir[MAX_PATH], DirA[MAX_PATH], DirB[MAX_PATH], DepA[MAX_PATH], DepB[MAX_PATH];

/* Imports is NULL for the DLL that is imported. It exports ordinal 1, the others import ordinal 1 of every name */
static BOOL WriteDll(PCSTR Path, PCSTR *Imports, ULONG Count)
{
    static BYTE Image[SECTION_RAW + SECTION_SIZE];
    PIMAGE_DOS_HEADER Dos = (PIMAGE_DOS_HEADER)Image;
    PIMAGE_NT_HEADERS Nt = (PIMAGE_NT_HEADERS)(Image + sizeof(*Dos));
    PIMAGE_SECTION_HEADER Section;
    PIMAGE_BASE_RELOCATION Reloc;
    PIMAGE_EXPORT_DIRECTORY Export;
    PIMAGE_IMPORT_DESCRIPTOR Import;
    PIMAGE_THUNK_DATA Thunk;
    PBYTE Data = Image + SECTION_RAW;
    HANDLE File;
    DWORD Written = 0;
    BOOL Ret;
    ULONG i;

    ZeroMemory(Image, sizeof(Image));
    Dos->e_magic = IMAGE_DOS_SIGNATURE;
    Dos->e_lfanew = sizeof(*Dos);
    Nt->Signature = IMAGE_NT_SIGNATURE;
    Nt->FileHeader.Machine = TEST_MACHINE;
    Nt->FileHeader.NumberOfSections = 1;
    Nt->FileHeader.TimeDateStamp = 0x5a000000;
    Nt->FileHeader.SizeOfOptionalHeader = sizeof(Nt->OptionalHeader);
    Nt->FileHeader.Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_DLL | TEST_MACHINE_FLAG;
    Nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR_MAGIC;
    Nt->OptionalHeader.ImageBase = 0x21000000;
    Nt->OptionalHeader.SectionAlignment = 0x1000;
    Nt->OptionalHeader.FileAlignment = 0x200;
    Nt->OptionalHeader.MajorOperatingSystemVersion = 5;
    Nt->OptionalHeader.MinorOperatingSystemVersion = 2;
    Nt->OptionalHeader.MajorSubsystemVersion = 5;
    Nt->OptionalHeader.MinorSubsystemVersion = 1;
    Nt->OptionalHeader.SizeOfInitializedData = SECTION_SIZE;
    Nt->OptionalHeader.SizeOfImage = SECTION_RVA + SECTION_SIZE;
    Nt->OptionalHeader.SizeOfHeaders = SECTION_RAW;
    Nt->OptionalHeader.Subsystem = IMAGE_SUBSYSTEM_WINDOWS_CUI;
    Nt->OptionalHeader.DllCharacteristics = IMAGE_DLLCHARACTERISTICS_NX_COMPAT;
    Nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
    Section = IMAGE_FIRST_SECTION(Nt);
    CopyMemory(Section->Name, ".data", 5);
    Section->Misc.VirtualSize = SECTION_SIZE;
    Section->VirtualAddress = SECTION_RVA;
    Section->SizeOfRawData = SECTION_SIZE;
    Section->PointerToRawData = SECTION_RAW;
    Section->Characteristics = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE;

    /* Nothing to relocate, but the image may go to any address */
    Reloc = (PIMAGE_BASE_RELOCATION)(Data + EMPTY_RELOC);
    Reloc->VirtualAddress = SECTION_RVA;
    Reloc->SizeOfBlock = sizeof(*Reloc) + 2 * sizeof(USHORT);
    Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC].VirtualAddress = SECTION_RVA + EMPTY_RELOC;
    Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC].Size = Reloc->SizeOfBlock;

    if (!Imports)
    {
        Export = (PIMAGE_EXPORT_DIRECTORY)Data;
        Export->Name = SECTION_RVA + 0x100;
        CopyMemory(Data + 0x100, "fullpathdep.dll", sizeof("fullpathdep.dll"));
        Export->Base = 1;
        Export->NumberOfFunctions = 1;
        Export->AddressOfFunctions = SECTION_RVA + 0x80;
        *(PULONG)(Data + 0x80) = SECTION_RVA + 0x90;
        Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress = SECTION_RVA;
        Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].Size = 0x80;
    }
    else
    {
        Import = (PIMAGE_IMPORT_DESCRIPTOR)Data;
        for (i = 0; i < Count; i++)
        {
            Thunk = (PIMAGE_THUNK_DATA)(Data + THUNKS(i));
            Thunk[0].u1.Ordinal = Thunk[2].u1.Ordinal = IMAGE_ORDINAL_FLAG | 1;
            Import[i].OriginalFirstThunk = SECTION_RVA + THUNKS(i);
            Import[i].FirstThunk = SECTION_RVA + THUNKS(i) + 2 * sizeof(*Thunk);
            Import[i].Name = SECTION_RVA + NAMES(i);
            lstrcpynA((PSTR)Data + NAMES(i), Imports[i], NAME_SIZE);
        }
        Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress = SECTION_RVA;
        Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].Size = sizeof(*Import) * (Count + 1);
    }

    File = CreateFileA(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Ret = WriteFile(File, Image, sizeof(Image), &Written, NULL) && Written == sizeof(Image);
    CloseHandle(File);
    return Ret;
}

static BOOL IsLoaded(HMODULE Module)
{
    CHAR File[MAX_PATH];

    return GetModuleFileNameA(Module, File, _countof(File)) != 0;
}

/* Loads Preload first (unless NULL), then a DLL with the imports. Import i is expected to be bound to the module of
   import Same[i], or to the preloaded module where Same[i] is -1 */
static void TestImports(PCSTR Case, PCSTR Preload, PCSTR *Imports, const LONG *Same, ULONG Count)
{
    HMODULE First = NULL, User, Expected, Bound[MAX_IMPORTS] = { NULL };
    MEMORY_BASIC_INFORMATION Info;
    CHAR Path[MAX_PATH];
    PIMAGE_THUNK_DATA Thunk;
    ULONG i, j;

    StringCchPrintfA(Path, _countof(Path), "%s\\user.dll", TestDir);
    ok(WriteDll(Path, Imports, Count), "%s: could not write %s\n", Case, Path);
    if (Preload)
    {
        First = LoadLibraryA(Preload);
        ok(First != NULL, "%s: LoadLibrary failed with %lu\n", Case, GetLastError());
    }

    User = LoadLibraryA(Path);
    ok(User != NULL, "%s: the DLL with the imports: LoadLibrary failed with %lu\n", Case, GetLastError());
    if (User)
    {
        for (i = 0; i < Count; i++)
        {
            Thunk = (PIMAGE_THUNK_DATA)((PBYTE)User + SECTION_RVA + THUNKS(i));
            if (VirtualQuery((PVOID)Thunk[2].u1.Function, &Info, sizeof(Info)))
                Bound[i] = (HMODULE)Info.AllocationBase;
            Expected = Same[i] < 0 ? First : Bound[Same[i]];
            ok(Bound[i] != NULL && Bound[i] == Expected, "%s: import %lu is bound to %p, expected %p\n", Case, i, Bound[i], Expected);
            for (j = 0; j < i; j++)
            {
                if (Same[j] != Same[i])
                    ok(Bound[j] != Bound[i], "%s: imports %lu and %lu are bound to one module\n", Case, j, i);
            }
        }

        /* The DLL with the imports holds them by itself */
        if (First)
        {
            FreeLibrary(First);
            First = NULL;
            ok(IsLoaded(Bound[0]), "%s: the imported module is gone while it is in use\n", Case);
        }
        FreeLibrary(User);
    }
    if (First)
        FreeLibrary(First);

    /* Freed as often as loaded. What is left is freed for the next case */
    for (i = 0; i < Count; i++)
    {
        ok(!Bound[i] || !IsLoaded(Bound[i]), "%s: import %lu is still loaded\n", Case, i);
        for (j = 0; Bound[i] && j < 10 && IsLoaded(Bound[i]); j++)
            FreeLibrary(Bound[i]);
    }
    DeleteFileA(Path);
}

START_TEST(LdrImportFullPath)
{
    static const LONG Loaded[] = { -1 }, OneModule[] = { 0, 0, 0 }, TwoModules[] = { 0, 1 };
    CHAR Temp[MAX_PATH], Name[MAX_PATH];
    PCSTR Imports[MAX_IMPORTS];
    UINT OldMode = SetErrorMode(SEM_FAILCRITICALERRORS);

    GetTempPathA(_countof(Temp), Temp);
    GetLongPathNameA(Temp, Temp, _countof(Temp));
    StringCchPrintfA(TestDir, _countof(TestDir), "%sLdrImportFullPath%lu", Temp, GetCurrentProcessId());
    StringCchPrintfA(DirA, _countof(DirA), "%s\\A", TestDir);
    StringCchPrintfA(DirB, _countof(DirB), "%s\\B", TestDir);
    StringCchPrintfA(DepA, _countof(DepA), "%s\\fullpathdep.dll", DirA);
    StringCchPrintfA(DepB, _countof(DepB), "%s\\fullpathdep.dll", DirB);
    CreateDirectoryA(TestDir, NULL);
    CreateDirectoryA(DirA, NULL);
    CreateDirectoryA(DirB, NULL);
    if (!WriteDll(DepA, NULL, 0) || !WriteDll(DepB, NULL, 0))
    {
        skip("Could not write the DLLs, error %lu\n", GetLastError());
        goto Cleanup;
    }

    /* The base name, as before */
    Imports[0] = "fullpathdep.dll";
    TestImports("base name", DepA, Imports, Loaded, 1);
    Imports[0] = "fullpathdep";
    TestImports("base name without extension", DepA, Imports, Loaded, 1);

    /* The full path of the loaded module, also in other spellings */
    Imports[0] = DepA;
    TestImports("full path", DepA, Imports, Loaded, 1);
    StringCchCopyA(Name, _countof(Name), DepA);
    _strupr(Name);
    Imports[0] = Name;
    TestImports("full path in upper case", DepA, Imports, Loaded, 1);
    StringCchPrintfA(Name, _countof(Name), "%s\\..\\A\\fullpathdep.dll", DirB);
    TestImports("full path with ..", DepA, Imports, Loaded, 1);
    StringCchPrintfA(Name, _countof(Name), "%s\\fullpathdep", DirA);
    TestImports("full path without extension", DepA, Imports, Loaded, 1);

    /* The same path twice and the base name in one import table */
    Imports[0] = Imports[1] = DepA;
    Imports[2] = "fullpathdep.dll";
    TestImports("full path twice", NULL, Imports, OneModule, 3);

    /* Another file of the same name is another module */
    Imports[1] = DepB;
    TestImports("two directories", NULL, Imports, TwoModules, 2);

Cleanup:
    DeleteFileA(DepA);
    DeleteFileA(DepB);
    RemoveDirectoryA(DirA);
    RemoveDirectoryA(DirB);
    ok(RemoveDirectoryA(TestDir), "Could not remove %s, error %lu\n", TestDir, GetLastError());
    SetErrorMode(OldMode);
}
