/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The places in the navigation pane of the item dialog
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The navigation pane of the item dialog has three top nodes, all expanded when the dialog opens: the places of
 * the user (Desktop, Downloads, Documents, Pictures, those that exist), the folders given to IFileDialog::AddPlace
 * (the FDAP_TOP one above the FDAP_BOTTOM one), and the Desktop. Selecting a place shows it. A position that is
 * neither FDAP_TOP nor FDAP_BOTTOM is refused with E_INVALIDARG. Windows does the same, for one folder of each
 * position added top first; the names of the nodes themselves are not checked.
 *
 * AddPlace without a folder faults on Windows; here it returns E_INVALIDARG.
 */

#define COBJMACROS
#define CONST_VTABLE
#include <apitest.h>
#include <windows.h>
#include <stdio.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <initguid.h>
#include <knownfolders.h>

#define PLACES 4 /* Desktop, Downloads, Documents, Pictures */
#define LIMIT_MS 45000

static const KNOWNFOLDERID *const g_Ids[PLACES] =
    { &FOLDERID_Desktop, &FOLDERID_Downloads, &FOLDERID_Documents, &FOLDERID_Pictures };
static WCHAR g_Names[PLACES][MAX_PATH], g_Paths[PLACES][MAX_PATH];
static WCHAR g_Top[MAX_PATH], g_Bottom[MAX_PATH];
static IFileDialog *g_Dialog;
static HWND g_Owner;
static UINT g_Ticks;
static BOOL g_Seen, g_Expanded[3], g_Listed[PLACES], g_Grouped, g_Shown;
static UINT g_Roots, g_Selected;

static HWND g_Tree;

static BOOL CALLBACK FindTree(HWND hWnd, LPARAM lParam)
{
    WCHAR Class[32];

    GetClassNameW(hWnd, Class, ARRAYSIZE(Class));
    if (!lstrcmpiW(Class, WC_TREEVIEWW) && IsWindowVisible(hWnd))
    {
        g_Tree = hWnd;
        return FALSE;
    }
    return TRUE;
}

static HTREEITEM Next(HTREEITEM Item, UINT Which)
{
    return (HTREEITEM)SendMessageW(g_Tree, TVM_GETNEXTITEM, Which, (LPARAM)Item);
}

static void Text(HTREEITEM Item, WCHAR *Buffer)
{
    TVITEMW Info = { 0 };

    Buffer[0] = 0;
    Info.mask = TVIF_TEXT;
    Info.hItem = Item;
    Info.pszText = Buffer;
    Info.cchTextMax = MAX_PATH;
    SendMessageW(g_Tree, TVM_GETITEMW, 0, (LPARAM)&Info);
}

/* the name of the last folder of a path */
static const WCHAR *Leaf(const WCHAR *Path)
{
    const WCHAR *Slash = wcsrchr(Path, L'\\');
    return Slash ? Slash + 1 : Path;
}

static void ReadTree(void)
{
    HTREEITEM Root, Child, Found[PLACES] = { 0 };
    WCHAR Name[MAX_PATH];
    UINT i;

    Root = Next(NULL, TVGN_ROOT);
    if (!Root)
        return;
    g_Seen = TRUE;

    for (; Root; Root = Next(Root, TVGN_NEXT), g_Roots++)
    {
        if (g_Roots < ARRAYSIZE(g_Expanded))
            g_Expanded[g_Roots] = !!(SendMessageW(g_Tree, TVM_GETITEMSTATE, (WPARAM)Root, TVIS_EXPANDED)
                                     & TVIS_EXPANDED);
        if (g_Roots == 0)
        {
            for (Child = Next(Root, TVGN_CHILD); Child; Child = Next(Child, TVGN_NEXT))
            {
                Text(Child, Name);
                for (i = 0; i < ARRAYSIZE(g_Ids); i++)
                {
                    if (g_Names[i][0] && !Found[i] && !lstrcmpiW(Name, g_Names[i]))
                    {
                        Found[i] = Child;
                        g_Listed[i] = TRUE;
                    }
                }
            }
        }
        else if (g_Roots == 1)
        {
            Child = Next(Root, TVGN_CHILD);
            Text(Child, Name);
            g_Grouped = Child && !lstrcmpiW(Name, Leaf(g_Top));
            Child = Child ? Next(Child, TVGN_NEXT) : NULL;
            Text(Child, Name);
            g_Grouped = g_Grouped && Child && !lstrcmpiW(Name, Leaf(g_Bottom)) && !Next(Child, TVGN_NEXT);
        }
    }

    /* choose Downloads, or Documents where there is no Downloads */
    g_Selected = Found[1] ? 1 : 2;
    if (Found[g_Selected])
        SendMessageW(g_Tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)Found[g_Selected]);
}

static void ReadFolder(void)
{
    IShellItem *Folder;
    WCHAR *Path;

    if (IFileDialog_GetFolder(g_Dialog, &Folder) != S_OK)
        return;
    if (SUCCEEDED(IShellItem_GetDisplayName(Folder, SIGDN_FILESYSPATH, &Path)))
    {
        g_Shown = !lstrcmpiW(Path, g_Paths[g_Selected]);
        CoTaskMemFree(Path);
    }
    IShellItem_Release(Folder);
}

static VOID CALLBACK Tick(HWND hWnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    HWND hDialog = NULL;
    DWORD Process;

    while ((hDialog = FindWindowExW(NULL, hDialog, L"#32770", NULL)))
    {
        GetWindowThreadProcessId(hDialog, &Process);
        if (Process == GetCurrentProcessId() && IsWindowVisible(hDialog) && GetWindow(hDialog, GW_OWNER) == g_Owner)
            break;
    }
    if (!hDialog)
        return;

    if (++g_Ticks == 4)
    {
        g_Tree = NULL;
        EnumChildWindows(hDialog, FindTree, 0);
        if (g_Tree)
            ReadTree();
    }
    else if (g_Ticks == 8)
    {
        ReadFolder();
    }
    if (g_Ticks >= 8)
        PostMessageW(hDialog, WM_COMMAND, IDCANCEL, 0);
}

static IShellItem *MakePlace(WCHAR *Path, const WCHAR *Name)
{
    WCHAR Temp[MAX_PATH], Long[MAX_PATH];
    IShellItem *Item = NULL;

    GetTempPathW(ARRAYSIZE(Temp), Temp);
    wsprintfW(Path, L"%s%s%lu", Temp, Name, GetCurrentProcessId());
    ok(CreateDirectoryW(Path, NULL), "no folder %S\n", Path);
    if (GetLongPathNameW(Path, Long, ARRAYSIZE(Long)))
        lstrcpyW(Path, Long);
    ok(SHCreateItemFromParsingName(Path, NULL, &IID_IShellItem, (void **)&Item) == S_OK, "no item for %S\n", Path);
    return Item;
}

/* A dialog the timer never finds keeps Show from returning: the process ends then. */
static DWORD WINAPI Watchdog(LPVOID Done)
{
    if (WaitForSingleObject(Done, LIMIT_MS) == WAIT_TIMEOUT)
    {
        ok(0, "the test did not end within %u seconds\n", LIMIT_MS / 1000);
        TerminateProcess(GetCurrentProcess(), 1);
    }
    return 0;
}

START_TEST(FileDialogPlaces)
{
    HANDLE Done = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE Thread = CreateThread(NULL, 0, Watchdog, Done, 0, NULL);
    IShellItem *Top, *Bottom, *Item;
    UINT_PTR Timer;
    UINT i;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    for (i = 0; i < ARRAYSIZE(g_Ids); i++)
    {
        WCHAR *Value;

        if (FAILED(SHGetKnownFolderItem(g_Ids[i], 0, NULL, &IID_IShellItem, (void **)&Item)))
            continue;
        if (SUCCEEDED(IShellItem_GetDisplayName(Item, SIGDN_NORMALDISPLAY, &Value)))
        {
            lstrcpynW(g_Names[i], Value, MAX_PATH);
            CoTaskMemFree(Value);
        }
        if (SUCCEEDED(IShellItem_GetDisplayName(Item, SIGDN_FILESYSPATH, &Value)))
        {
            lstrcpynW(g_Paths[i], Value, MAX_PATH);
            CoTaskMemFree(Value);
        }
        IShellItem_Release(Item);
    }
    Top = MakePlace(g_Top, L"PlaceAbove");
    Bottom = MakePlace(g_Bottom, L"PlaceBelow");
    g_Owner = CreateWindowW(L"static", L"FileDialogPlaces", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 30, 500, 300,
                            NULL, NULL, GetModuleHandleW(NULL), NULL);

    hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileDialog, (void **)&g_Dialog);
    ok(hr == S_OK, "CoCreateInstance returned %lx\n", hr);
    if (hr == S_OK && Top && Bottom)
    {
        hr = IFileDialog_AddPlace(g_Dialog, Top, FDAP_TOP);
        ok(hr == S_OK, "AddPlace returned %lx\n", hr);
        hr = IFileDialog_AddPlace(g_Dialog, Bottom, FDAP_BOTTOM);
        ok(hr == S_OK, "AddPlace returned %lx\n", hr);

        Timer = SetTimer(g_Owner, 1, 300, Tick);
        IFileDialog_Show(g_Dialog, g_Owner);
        KillTimer(g_Owner, Timer);

        ok(g_Seen, "no tree in the dialog\n");
        ok(g_Roots == 3, "%u top nodes\n", g_Roots);
        for (i = 0; i < ARRAYSIZE(g_Expanded); i++)
            ok(g_Expanded[i], "top node %u is not expanded\n", i);
        for (i = 0; i < ARRAYSIZE(g_Ids); i++)
        {
            if (g_Names[i][0])
                ok(g_Listed[i], "%S is not listed\n", g_Names[i]);
            else
                skip("The user has no folder %u\n", i);
        }
        ok(g_Grouped, "the added folders are not alone under the second node, the top one first\n");
        ok(g_Shown, "selecting %S did not show it\n", g_Names[g_Selected]);

        hr = IFileDialog_AddPlace(g_Dialog, Top, (FDAP)2);
        ok(hr == E_INVALIDARG, "AddPlace with a bad position returned %lx\n", hr);
        /* Windows 10 takes an access violation here */
        if (is_reactos())
        {
            hr = IFileDialog_AddPlace(g_Dialog, NULL, FDAP_TOP);
            ok(hr == E_INVALIDARG, "AddPlace without a folder returned %lx\n", hr);
        }
        else
        {
            trace("AddPlace without a folder is not called: it faults on Windows\n");
        }
        IFileDialog_Release(g_Dialog);
    }

    if (Top)
        IShellItem_Release(Top);
    if (Bottom)
        IShellItem_Release(Bottom);
    RemoveDirectoryW(g_Top);
    RemoveDirectoryW(g_Bottom);
    DestroyWindow(g_Owner);
    CoUninitialize();

    SetEvent(Done);
    WaitForSingleObject(Thread, 5000);
    CloseHandle(Thread);
    CloseHandle(Done);
}
