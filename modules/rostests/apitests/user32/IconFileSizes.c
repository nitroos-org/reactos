/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Icon files whose offsets and sizes point outside the file
 */

#include "precomp.h"
#include <pseh/pseh2.h>
#include "iconfile.h"

/* The file is mapped: whatever its numbers say, the call returns. Wanted: 1 an icon, 0 none, -1 either */
static void Check(const char *Name, const WCHAR *Path, const void *Data, DWORD Size, int Wanted)
{
    HICON Icons[2] = { NULL, NULL };
    UINT Ret = 0, i;

    ok(WriteTestFile(Path, Data, Size), "%s: cannot write the file\n", Name);
    _SEH2_TRY
    {
        Ret = PrivateExtractIconsW(Path, 0, 16, 16, Icons, NULL, 1, 0);
        if (Wanted >= 0)
            ok((Icons[0] != NULL) == Wanted, "%s: ret %u icon %p\n", Name, Ret, Icons[0]);
        if (Icons[0])
            DestroyIcon(Icons[0]);
        Icons[0] = NULL;
        /* and as a pair, by position and by the number of icons */
        PrivateExtractIconsW(Path, 0, MAKELONG(32, 16), MAKELONG(32, 16), Icons, NULL, 2, 0);
        for (i = 0; i < 2; i++)
        {
            if (Icons[i])
                DestroyIcon(Icons[i]);
        }
        PrivateExtractIconsW(Path, 0, 16, 16, NULL, NULL, 0, 0);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ok(0, "%s: exception %08lx\n", Name, _SEH2_GetExceptionCode());
    }
    _SEH2_END;
    ok(1, "%s done\n", Name);
    DeleteFileW(Path);
}

START_TEST(IconFileSizes)
{
    static const DWORD Huge[] = { 0x10000, 0x7FFFFFF0, 0x80000000, 0xFFFFFFF0, 0xFFFFFFFF };
    static const WORD Depths[] = { 8, 24, 32 };
    WCHAR Temp[MAX_PATH], Path[MAX_PATH], System[MAX_PATH];
    BYTE File[2048], *Module;
    char Name[64];
    ICONSPEC Spec = { 1, 8, FALSE, 0, FALSE };
    DWORD Size, FileSize, Got;
    UINT i, j, Type;
    HANDLE Handle;

    GetTempPathW(MAX_PATH, Temp);

    for (Type = 1; Type <= 2; Type++)
    {
        wsprintfW(Path, L"%sicobad.%s", Temp, Type == 1 ? L"ico" : L"cur");
        Spec.Type = Type;
        for (i = 0; i < _countof(Depths); i++)
        {
            Spec.Bpp = Depths[i];
            for (j = 0; j < _countof(Huge); j++)
            {
                /* biSizeImage: the bitmaps are there, so the image still loads */
                Size = BuildIconFile(File, &Spec);
                Set32(File + ICONDATA_OFFSET + 20, Huge[j]);
                sprintf(Name, "type %u bpp %u biSizeImage %lx", Type, Depths[i], Huge[j]);
                Check(Name, Path, File, Size, 1);

                Size = BuildIconFile(File, &Spec);
                Set32(File + 14, Huge[j]);
                sprintf(Name, "type %u bpp %u bytes %lx", Type, Depths[i], Huge[j]);
                Check(Name, Path, File, Size, 0);

                Size = BuildIconFile(File, &Spec);
                Set32(File + 18, Huge[j]);
                sprintf(Name, "type %u bpp %u offset %lx", Type, Depths[i], Huge[j]);
                Check(Name, Path, File, Size, 0);

                Size = BuildIconFile(File, &Spec);
                Set32(File + ICONDATA_OFFSET + 32, Huge[j]);
                sprintf(Name, "type %u bpp %u biClrUsed %lx", Type, Depths[i], Huge[j]);
                Check(Name, Path, File, Size, -1);

                Size = BuildIconFile(File, &Spec);
                Set32(File + ICONDATA_OFFSET + 4, Huge[j]);
                sprintf(Name, "type %u bpp %u width %lx", Type, Depths[i], Huge[j]);
                Check(Name, Path, File, Size, 0);

                Size = BuildIconFile(File, &Spec);
                Set32(File + ICONDATA_OFFSET + 8, Huge[j]);
                sprintf(Name, "type %u bpp %u height %lx", Type, Depths[i], Huge[j]);
                Check(Name, Path, File, Size, -1);

                Size = BuildIconFile(File, &Spec);
                Set32(File + ICONDATA_OFFSET, Huge[j]);
                sprintf(Name, "type %u bpp %u biSize %lx", Type, Depths[i], Huge[j]);
                Check(Name, Path, File, Size, 0);
            }

            /* cut at every length up to the middle of the color bitmap */
            Size = BuildIconFile(File, &Spec);
            for (j = 1; j < Size - 200; j += (j < 80 ? 1 : 37))
            {
                sprintf(Name, "type %u bpp %u cut at %u", Type, Depths[i], j);
                Check(Name, Path, File, j, 0);
            }
        }
        Size = BuildIconFile(File, &Spec);
        Set16(File + 4, 0xFFFF);
        Check("directory count 65535", Path, File, Size, -1);
    }

    /* 16-bit module */
    wsprintfW(Path, L"%sicobadne.dll", Temp);
    Size = BuildNeFile(File);
    Set16(File + NE_ICON_NAME, 0xFFFF);
    Check("ne image offset", Path, File, Size, 0);
    Size = BuildNeFile(File);
    Set16(File + NE_GROUP_NAME, 0xFFFF);
    Check("ne group offset", Path, File, Size, 0);
    Size = BuildNeFile(File);
    Set16(File + NE_ICON_NAME + 2, 0xFFFF);
    Check("ne image length", Path, File, Size, -1);
    Size = BuildNeFile(File);
    Set16(File + NE_TABLE_AT, 31);
    Check("ne shift", Path, File, Size, 0);
    Size = BuildNeFile(File);
    Set16(File + NE_GROUP_NAME - 6, 0xFFFF);
    Check("ne name count", Path, File, Size, 0);
    Size = BuildNeFile(File);
    Set16(File + NE_GROUP_AT + 4, 0xFFFF);
    Check("ne group count", Path, File, Size, 0);
    Size = BuildNeFile(File);
    Set16(File + NE_HEADER_AT + 36, 0x7000);
    Set16(File + NE_HEADER_AT + 38, 0x7100);
    Check("ne table offset", Path, File, Size, 0);
    Size = BuildNeFile(File);
    Set32(File + 60, 0x7FFFFFF0);
    Check("header offset", Path, File, Size, 0);
    Set32(File + 60, 0x80000000);
    Check("header offset negative", Path, File, Size, 0);
    Size = BuildNeFile(File);
    for (j = 2; j < Size - 200; j += (j < 300 ? 3 : 37))
    {
        sprintf(Name, "ne cut at %u", j);
        Check(Name, Path, File, j, 0);
    }

    /* 32-bit module: a system module cut short at many lengths */
    GetSystemDirectoryW(System, MAX_PATH);
    wcscat(System, L"\\shell32.dll");
    Handle = CreateFileW(System, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "cannot open shell32.dll\n");
    if (Handle == INVALID_HANDLE_VALUE)
        return;
    FileSize = GetFileSize(Handle, NULL);
    Module = HeapAlloc(GetProcessHeap(), 0, FileSize);
    Got = 0;
    if (Module)
        ReadFile(Handle, Module, FileSize, &Got, NULL);
    CloseHandle(Handle);
    ok(Got == FileSize, "cannot read shell32.dll\n");
    if (Got == FileSize)
    {
        wsprintfW(Path, L"%sicobadpe.dll", Temp);
        for (i = 1; i < 40; i++)
        {
            sprintf(Name, "pe cut to %u/40", i);
            Check(Name, Path, Module, (DWORD)((ULONGLONG)FileSize * i / 40), -1);
        }
        Check("pe cut inside the headers", Path, Module, 0x100, 0);
        Check("pe cut to one page", Path, Module, 0x1000, 0);
    }
    HeapFree(GetProcessHeap(), 0, Module);
}
