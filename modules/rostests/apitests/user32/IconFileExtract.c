/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Icons taken from well-formed .ico, .cur, 16-bit and 32-bit module files
 */

#include "precomp.h"
#include <pseh/pseh2.h>
#include <wincon.h>
#include <shlobj.h>
#include "iconfile.h"

static DWORD Sum(HDC hdc, HBITMAP Bitmap, DWORD *Middle)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 0, -16, 1, 32, BI_RGB } };
    DWORD Bits[64 * 64], Hash = 2166136261u, i, Count;
    BITMAP bm;

    if (!Bitmap || !GetObjectW(Bitmap, sizeof(bm), &bm) || bm.bmWidth > 64 || bm.bmHeight > 64)
        return 0;
    bmi.bmiHeader.biWidth = bm.bmWidth;
    bmi.bmiHeader.biHeight = -bm.bmHeight;
    if (!GetDIBits(hdc, Bitmap, 0, bm.bmHeight, Bits, &bmi, DIB_RGB_COLORS))
        return 0;
    Count = bm.bmWidth * bm.bmHeight;
    for (i = 0; i < Count; i++)
        Hash = (Hash ^ (Bits[i] & 0xFFFFFF)) * 16777619u;
    if (Middle)
        *Middle = Bits[(bm.bmHeight / 2) * bm.bmWidth + (bm.bmWidth * 3 / 4)] & 0xFFFFFF;
    return Hash;
}

/* What was made: the line is compared between builds */
static void Describe(const char *Name, UINT Ret, HICON Icon)
{
    ICONINFO Info = { 0 };
    DWORD Color = 0, Mask = 0, Middle = 0;
    HDC hdc = GetDC(NULL);

    if (Icon && GetIconInfo(Icon, &Info))
    {
        Color = Sum(hdc, Info.hbmColor, &Middle);
        Mask = Sum(hdc, Info.hbmMask, NULL);
        DeleteObject(Info.hbmColor);
        DeleteObject(Info.hbmMask);
    }
    ReleaseDC(NULL, hdc);
    trace("%s: ret %u icon %d type %d hot %lu,%lu color %08lx mask %08lx pixel %06lx\n",
          Name, Ret, Icon != NULL, Info.fIcon, Info.xHotspot, Info.yHotspot, Color, Mask, Middle);
}

/* Takes the first icon of the file and requires a red one */
static void Extract(const char *Name, const WCHAR *Path, const void *Data, DWORD Size)
{
    HICON Icon = NULL;
    ICONINFO Info;
    DWORD Middle = 0;
    UINT Ret = 0;
    HDC hdc;

    ok(WriteTestFile(Path, Data, Size), "%s: cannot write the file\n", Name);
    _SEH2_TRY
    {
        Ret = PrivateExtractIconsW(Path, 0, 16, 16, &Icon, NULL, 1, 0);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ok(0, "%s: exception %08lx\n", Name, _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    ok(Ret == 1, "%s: %u icons\n", Name, Ret);
    ok(Icon != NULL, "%s: no icon\n", Name);
    Describe(Name, Ret, Icon);
    if (Icon && GetIconInfo(Icon, &Info))
    {
        hdc = GetDC(NULL);
        Sum(hdc, Info.hbmColor, &Middle);
        ReleaseDC(NULL, hdc);
        ok((Middle >> 16) >= 0xF0 && !(Middle & 0xF0F0), "%s: pixel %06lx is not red\n", Name, Middle);
        DeleteObject(Info.hbmColor);
        DeleteObject(Info.hbmMask);
    }
    if (Icon)
        DestroyIcon(Icon);
    DeleteFileW(Path);
}

/* TRUE when the window of this process's console shows a red icon */
static BOOL ConsoleIconIsRed(void)
{
    HWND Window = GetConsoleWindow();
    HICON Icon;
    ICONINFO Info;
    DWORD Middle = 0;
    HDC hdc;

    if (!Window)
        return FALSE;
    Icon = (HICON)SendMessageW(Window, WM_GETICON, ICON_BIG, 0);
    if (!Icon || !GetIconInfo(Icon, &Info))
        return FALSE;
    hdc = GetDC(NULL);
    Sum(hdc, Info.hbmColor, &Middle);
    ReleaseDC(NULL, hdc);
    DeleteObject(Info.hbmColor);
    DeleteObject(Info.hbmMask);
    return (Middle >> 16) >= 0xF0 && !(Middle & 0xF0F0);
}

static BOOL CreateLink(const WCHAR *Link, const WCHAR *Target, const WCHAR *Icon)
{
    static const GUID LinkClass = { 0x00021401, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
    static const GUID LinkIface = { 0x000214F9, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
    static const GUID FileIface = { 0x0000010B, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
    HMODULE Ole = LoadLibraryW(L"ole32.dll");
    HRESULT (WINAPI *Initialize)(void *) = (void *)GetProcAddress(Ole, "CoInitialize");
    HRESULT (WINAPI *Create)(REFCLSID, IUnknown *, DWORD, REFIID, void **) =
        (void *)GetProcAddress(Ole, "CoCreateInstance");
    void (WINAPI *Uninitialize)(void) = (void *)GetProcAddress(Ole, "CoUninitialize");
    IShellLinkW *Shell = NULL;
    IPersistFile *File = NULL;
    HRESULT hr;

    if (!Initialize || !Create || !Uninitialize || FAILED(Initialize(NULL)))
        return FALSE;
    hr = Create(&LinkClass, NULL, CLSCTX_INPROC_SERVER, &LinkIface, (void **)&Shell);
    if (SUCCEEDED(hr))
    {
        Shell->lpVtbl->SetPath(Shell, Target);
        Shell->lpVtbl->SetIconLocation(Shell, Icon, 0);
        hr = Shell->lpVtbl->QueryInterface(Shell, &FileIface, (void **)&File);
        if (SUCCEEDED(hr))
        {
            hr = File->lpVtbl->Save(File, Link, TRUE);
            File->lpVtbl->Release(File);
        }
        Shell->lpVtbl->Release(Shell);
    }
    Uninitialize();
    return SUCCEEDED(hr);
}

/* The console server takes the icon of a new console from the file the shell link names */
static void ConsoleStart(const WCHAR *Temp)
{
    static const ICONSPEC Spec = { 1, 32, FALSE, 0, FALSE };
    WCHAR Icon[MAX_PATH], Link[MAX_PATH], Self[MAX_PATH], Command[MAX_PATH + 40];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    BYTE File[2048];
    DWORD Exit = 0;
    BOOL Ret;

    wsprintfW(Icon, L"%sicoextcon.ico", Temp);
    wsprintfW(Link, L"%sicoextcon.lnk", Temp);
    ok(WriteTestFile(Icon, File, BuildIconFile(File, &Spec)), "cannot write the icon file\n");
    GetModuleFileNameW(NULL, Self, MAX_PATH);
    ok(CreateLink(Link, Self, Icon), "cannot write the shell link\n");

    wsprintfW(Command, L"\"%s\" IconFileExtract console", Self);
    si.dwFlags = STARTF_TITLEISLINKNAME;
    si.lpTitle = Link;
    Ret = CreateProcessW(Self, Command, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &si, &pi);
    ok(Ret, "CreateProcess failed: %lu\n", GetLastError());
    if (Ret)
    {
        ok(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0, "the child did not end\n");
        GetExitCodeProcess(pi.hProcess, &Exit);
        ok(Exit == 42, "the console icon is not the one of the file (child %lu)\n", Exit);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    DeleteFileW(Link);
    DeleteFileW(Icon);
}

START_TEST(IconFileExtract)
{
    static const WORD Depths[] = { 1, 4, 8, 16, 24, 32 };
    static const char *Layouts[] = { "size 0", "size both", "size color", "no mask" };
    WCHAR Temp[MAX_PATH], Path[MAX_PATH], System[MAX_PATH];
    BYTE File[2048];
    char Name[64];
    ICONSPEC Spec;
    UINT i, j, Type, Count, Ret;
    HICON Icons[2];
    char **argv;

    if (winetest_get_mainargs(&argv) > 2)
        ExitProcess(ConsoleIconIsRed() ? 42 : 1);

    GetTempPathW(MAX_PATH, Temp);
    ConsoleStart(Temp);

    for (Type = 1; Type <= 2; Type++)
    {
        for (i = 0; i < _countof(Depths); i++)
        {
            for (j = 0; j < _countof(Layouts); j++)
            {
                /* A cursor file of 8 bits or less whose biSizeImage counts the colour bitmap alone
                   gives no icon, so there is nothing to require of it */
                if (Type == 2 && Depths[i] <= 8 && j == 2)
                    continue;

                Spec.Type = Type;
                Spec.Bpp = Depths[i];
                Spec.Core = FALSE;
                Spec.SizeImage = j < 3 ? j : 0;
                Spec.NoMask = (j == 3);
                sprintf(Name, "%s %u bpp %s", Type == 1 ? "ico" : "cur", Depths[i], Layouts[j]);
                wsprintfW(Path, L"%sicoext%u_%u.%s", Temp, i, j, Type == 1 ? L"ico" : L"cur");
                Extract(Name, Path, File, BuildIconFile(File, &Spec));
            }
        }

        Spec.Type = Type;
        Spec.Bpp = 8;
        Spec.Core = TRUE;
        Spec.SizeImage = 0;
        Spec.NoMask = FALSE;
        wsprintfW(Path, L"%sicoextcore.%s", Temp, Type == 1 ? L"ico" : L"cur");
        Extract(Type == 1 ? "ico core header" : "cur core header", Path, File, BuildIconFile(File, &Spec));
    }

    wsprintfW(Path, L"%sicoextne.dll", Temp);
    Extract("16-bit module", Path, File, BuildNeFile(File));

    /* A 32-bit module of the system: every group it has, large and small */
    GetSystemDirectoryW(System, MAX_PATH);
    wcscat(System, L"\\shell32.dll");
    Count = PrivateExtractIconsW(System, 0, 16, 16, NULL, NULL, 0, 0);
    ok(Count > 20 && Count != ~0u, "shell32.dll: %u icons\n", Count);
    for (i = 0; i < 40 && i < Count; i++)
    {
        Icons[0] = Icons[1] = NULL;
        Ret = PrivateExtractIconsW(System, i, MAKELONG(32, 16), MAKELONG(32, 16), Icons, NULL, 2, 0);
        ok(Ret == 2 && Icons[0] && Icons[1], "shell32.dll %u: ret %u %p %p\n", i, Ret, Icons[0], Icons[1]);
        sprintf(Name, "shell32.dll %u large", i);
        Describe(Name, Ret, Icons[0]);
        sprintf(Name, "shell32.dll %u small", i);
        Describe(Name, Ret, Icons[1]);
        DestroyIcon(Icons[0]);
        DestroyIcon(Icons[1]);
    }
}
