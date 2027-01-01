/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     cabinet.dll Extract writes nothing outside the destination
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <fci.h>
#include <fcntl.h>
#include <stdio.h>
#include <reactos/archivename.h>

/* the SESSION of Extract */
typedef struct
{
    INT FileSize;
    ERF Error;
    void *FileList;
    INT FileCount;
    INT Operation;
    CHAR Destination[MAX_PATH];
    CHAR CurrentFile[MAX_PATH];
    CHAR Reserved[MAX_PATH];
    void *FilterList;
} SESSION;

typedef HRESULT (WINAPI *EXTRACT)(SESSION *, LPCSTR);

static void * CDECL mem_alloc(ULONG cb) { return HeapAlloc(GetProcessHeap(), 0, cb); }
static void CDECL mem_free(void *p) { HeapFree(GetProcessHeap(), 0, p); }

static INT_PTR CDECL fci_open(char *name, int oflag, int pmode, int *err, void *pv)
{
    DWORD disposition = (oflag & _O_CREAT) ? CREATE_ALWAYS : OPEN_EXISTING;

    return (INT_PTR)CreateFileA(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, disposition, 0, NULL);
}

static UINT CDECL fci_read(INT_PTR hf, void *memory, UINT cb, int *err, void *pv)
{
    DWORD read = 0;
    ReadFile((HANDLE)hf, memory, cb, &read, NULL);
    return read;
}

static UINT CDECL fci_write(INT_PTR hf, void *memory, UINT cb, int *err, void *pv)
{
    DWORD written = 0;
    WriteFile((HANDLE)hf, memory, cb, &written, NULL);
    return written;
}

static int CDECL fci_close(INT_PTR hf, int *err, void *pv) { return CloseHandle((HANDLE)hf) ? 0 : -1; }

static long CDECL fci_seek(INT_PTR hf, long dist, int type, int *err, void *pv)
{
    return SetFilePointer((HANDLE)hf, dist, NULL, type);
}

static int CDECL fci_delete(char *name, int *err, void *pv) { return DeleteFileA(name) ? 0 : -1; }

static BOOL CDECL fci_temp(char *name, int size, void *pv)
{
    char path[MAX_PATH], file[MAX_PATH];

    GetTempPathA(MAX_PATH, path);
    if (!GetTempFileNameA(path, "row", 0, file) || (int)strlen(file) >= size)
        return FALSE;
    DeleteFileA(file);
    strcpy(name, file);
    return TRUE;
}

static int CDECL fci_placed(PCCAB cab, char *file, long size, BOOL continuation, void *pv) { return 0; }
static BOOL CDECL fci_next(PCCAB cab, ULONG prev, void *pv) { return FALSE; }
static long CDECL fci_status(UINT type, ULONG cb1, ULONG cb2, void *pv) { return 0; }

static INT_PTR CDECL fci_info(char *name, USHORT *date, USHORT *time, USHORT *attribs, int *err, void *pv)
{
    *date = 0x5B21;
    *time = 0x6000;
    *attribs = 0;
    return fci_open(name, _O_RDONLY, 0, err, pv);
}

static BOOL MakeCab(const char *folder, const char *source, char **names, UINT count)
{
    CCAB cab = { 0 };
    ERF erf;
    HFCI fci;
    UINT i;
    BOOL ret = TRUE;

    cab.cb = 0x7FFFFFFF;
    cab.cbFolderThresh = 0x7FFFFFFF;
    strcpy(cab.szCab, "in.cab");
    sprintf(cab.szCabPath, "%s\\", folder);
    fci = FCICreate(&erf, fci_placed, mem_alloc, mem_free, fci_open, fci_read, fci_write, fci_close, fci_seek,
                    fci_delete, fci_temp, &cab, NULL);
    if (!fci)
        return FALSE;
    for (i = 0; i < count; i++)
        ret = FCIAddFile(fci, (char *)source, names[i], FALSE, fci_next, fci_status, fci_info, tcompTYPE_NONE) && ret;
    ret = FCIFlushCabinet(fci, FALSE, fci_next, fci_status) && ret;
    FCIDestroy(fci);
    return ret;
}

/* The files below a folder; everything is removed */
static void ListFiles(const char *folder, size_t root, char *list)
{
    char path[MAX_PATH];
    WIN32_FIND_DATAA find;
    HANDLE search;

    sprintf(path, "%s\\*", folder);
    search = FindFirstFileA(path, &find);
    if (search == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!strcmp(find.cFileName, ".") || !strcmp(find.cFileName, ".."))
            continue;
        sprintf(path, "%s\\%s", folder, find.cFileName);
        if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            ListFiles(path, root, list);
            RemoveDirectoryA(path);
        }
        else
        {
            strcat(list, path + root);
            strcat(list, ";");
            DeleteFileA(path);
        }
    } while (FindNextFileA(search, &find));
    FindClose(search);
}

static void test_names(void)
{
    static const struct { const WCHAR *name; BOOL leaves; } tests[] =
    {
        { L"a.txt", FALSE }, { L"a\\b\\c.txt", FALSE }, { L"a..b", FALSE }, { L"..a", FALSE }, { L"a..", FALSE },
        { L".\\a", FALSE }, { L"\\a", FALSE }, { L"//srv/share/a", FALSE }, { L"a b\\. \\c", FALSE }, { L"", FALSE },
        { L"..", TRUE }, { L"..\\a", TRUE }, { L"../a", TRUE }, { L"a\\..", TRUE }, { L"a/../b", TRUE },
        { L"a\\...\\b", TRUE }, { L".. \\a", TRUE }, { L".. . .", TRUE }, { L"\\..\\a", TRUE },
        { L"C:\\a", TRUE }, { L"c:a", TRUE },
        /* a drive behind separators, which a caller removes before it joins */
        { L"\\C:\\a", TRUE }, { L"/C:\\a", TRUE }, { L"/c:a", TRUE }, { L"\\\\C:\\a", TRUE }, { L"//C:/a", TRUE },
        { L"\\/\\C:\\a", TRUE }, { L"/1:a", TRUE },
        /* not at the front after the separators */
        { L"//?/C:/a", FALSE }, { L"sub/C:a", FALSE }, { L"/a", FALSE }
    };
    UINT i;

    for (i = 0; i < ARRAYSIZE(tests); i++)
        ok(ArchiveNameLeavesFolder(tests[i].name) == tests[i].leaves, "%s\n", wine_dbgstr_w(tests[i].name));
}

START_TEST(ArchiveNames)
{
    static char absolute[MAX_PATH];
    static char *names[] =
    {
        "..\\up1.txt", "../up2.txt", "sub\\..\\..\\up3.txt", ".. \\up4.txt", "good.txt", "sub\\nested.txt", absolute
    };
    char root[MAX_PATH], path[MAX_PATH], cab[MAX_PATH], source[MAX_PATH], list[4096] = "";
    static SESSION session;
    EXTRACT pExtract;
    HANDLE file;
    DWORD written;
    HRESULT hr;

    test_names();

    pExtract = (EXTRACT)GetProcAddress(LoadLibraryA("cabinet.dll"), "Extract");
    ok(pExtract != NULL, "no Extract\n");
    if (!pExtract)
        return;

    GetTempPathA(MAX_PATH, path);
    sprintf(root, "%srowcab", path);
    CreateDirectoryA(root, NULL);
    sprintf(path, "%s\\a", root);
    CreateDirectoryA(path, NULL);
    sprintf(session.Destination, "%s\\a\\out", root);
    CreateDirectoryA(session.Destination, NULL);
    sprintf(absolute, "%s\\absolute.txt", root);
    sprintf(source, "%s\\source", root);
    file = CreateFileA(source, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    WriteFile(file, "text", 4, &written, NULL);
    CloseHandle(file);
    ok(MakeCab(root, source, names, ARRAYSIZE(names)), "cannot make the cabinet\n");
    DeleteFileA(source);

    sprintf(cab, "%s\\in.cab", root);
    session.Operation = 1 | 2; /* list and extract all files */
    hr = pExtract(&session, cab);
    trace("Extract %08lx, %d files listed\n", hr, session.FileCount);

    DeleteFileA(cab);
    ListFiles(root, strlen(root), list);
    RemoveDirectoryA(root);
    ok(strstr(list, "\\a\\out\\good.txt;") != NULL, "good.txt is missing: %s\n", list);
    ok(strstr(list, "\\a\\out\\sub\\nested.txt;") != NULL, "nested.txt is missing: %s\n", list);
    ok(strlen(list) == strlen("\\a\\out\\good.txt;\\a\\out\\sub\\nested.txt;"), "files: %s\n", list);
}
