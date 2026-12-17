/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     OLE drag and drop from a window of one process to a window of another process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <ole2.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <strsafe.h>

#define TARGET_CLASS L"DragDropProcessesTarget"
#define SOURCE_CLASS L"DragDropProcessesSource"

static const char g_text[] = "text dragged between two processes";

/* the data the source offers: CF_TEXT, and CF_HDROP with one file when g_file is set */
static WCHAR g_file[MAX_PATH];

typedef struct { IDataObject iface; LONG ref; } DataObject;

static HRESULT STDMETHODCALLTYPE Data_QueryInterface(IDataObject *This, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDataObject))
    {
        *ppv = This;
        This->lpVtbl->AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE Data_AddRef(IDataObject *This)
{
    return InterlockedIncrement(&((DataObject *)This)->ref);
}

static ULONG STDMETHODCALLTYPE Data_Release(IDataObject *This)
{
    return InterlockedDecrement(&((DataObject *)This)->ref);
}

static HRESULT STDMETHODCALLTYPE Data_GetData(IDataObject *This, FORMATETC *fmt, STGMEDIUM *med)
{
    HGLOBAL mem;
    char *p;

    if (!(fmt->tymed & TYMED_HGLOBAL))
        return DV_E_TYMED;

    if (fmt->cfFormat == CF_TEXT)
    {
        mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(g_text));
        p = GlobalLock(mem);
        memcpy(p, g_text, sizeof(g_text));
        GlobalUnlock(mem);
    }
    else if (fmt->cfFormat == CF_HDROP && g_file[0])
    {
        DROPFILES *df;
        SIZE_T len = (wcslen(g_file) + 2) * sizeof(WCHAR);

        mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + len);
        df = GlobalLock(mem);
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        memcpy((char *)df + sizeof(DROPFILES), g_file, wcslen(g_file) * sizeof(WCHAR));
        GlobalUnlock(mem);
    }
    else
        return DV_E_FORMATETC;

    med->tymed = TYMED_HGLOBAL;
    med->hGlobal = mem;
    med->pUnkForRelease = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Data_GetDataHere(IDataObject *This, FORMATETC *fmt, STGMEDIUM *med)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Data_QueryGetData(IDataObject *This, FORMATETC *fmt)
{
    if (!(fmt->tymed & TYMED_HGLOBAL))
        return DV_E_TYMED;
    if (fmt->cfFormat == CF_TEXT || (fmt->cfFormat == CF_HDROP && g_file[0]))
        return S_OK;
    return DV_E_FORMATETC;
}

static HRESULT STDMETHODCALLTYPE Data_GetCanonicalFormatEtc(IDataObject *This, FORMATETC *in, FORMATETC *out)
{
    out->ptd = NULL;
    return DATA_S_SAMEFORMATETC;
}

static HRESULT STDMETHODCALLTYPE Data_SetData(IDataObject *This, FORMATETC *fmt, STGMEDIUM *med, BOOL release)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Data_EnumFormatEtc(IDataObject *This, DWORD dir, IEnumFORMATETC **e)
{
    FORMATETC fmts[2] =
    {
        { CF_TEXT, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL },
        { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL },
    };

    if (dir != DATADIR_GET)
        return E_NOTIMPL;
    return SHCreateStdEnumFmtEtc(g_file[0] ? 2 : 1, fmts, e);
}

static HRESULT STDMETHODCALLTYPE Data_DAdvise(IDataObject *This, FORMATETC *f, DWORD a, IAdviseSink *s, DWORD *c)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE Data_DUnadvise(IDataObject *This, DWORD c)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT STDMETHODCALLTYPE Data_EnumDAdvise(IDataObject *This, IEnumSTATDATA **e)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

static IDataObjectVtbl g_dataVtbl =
{
    Data_QueryInterface, Data_AddRef, Data_Release, Data_GetData, Data_GetDataHere, Data_QueryGetData,
    Data_GetCanonicalFormatEtc, Data_SetData, Data_EnumFormatEtc, Data_DAdvise, Data_DUnadvise, Data_EnumDAdvise
};

typedef struct { IDropSource iface; LONG ref; } DropSource;

static HRESULT STDMETHODCALLTYPE Source_QueryInterface(IDropSource *This, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropSource))
    {
        *ppv = This;
        This->lpVtbl->AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE Source_AddRef(IDropSource *This)
{
    return InterlockedIncrement(&((DropSource *)This)->ref);
}

static ULONG STDMETHODCALLTYPE Source_Release(IDropSource *This)
{
    return InterlockedDecrement(&((DropSource *)This)->ref);
}

static HRESULT STDMETHODCALLTYPE Source_QueryContinueDrag(IDropSource *This, BOOL esc, DWORD keys)
{
    if (esc)
        return DRAGDROP_S_CANCEL;
    if (!(keys & MK_LBUTTON))
        return DRAGDROP_S_DROP;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Source_GiveFeedback(IDropSource *This, DWORD effect)
{
    return DRAGDROP_S_USEDEFAULTCURSORS;
}

static IDropSourceVtbl g_sourceVtbl =
{
    Source_QueryInterface, Source_AddRef, Source_Release, Source_QueryContinueDrag, Source_GiveFeedback
};

/* the drop target of the child process */
typedef struct { IDropTarget iface; LONG ref; } DropTarget;

static volatile LONG g_dropped;
static WCHAR g_resultFile[MAX_PATH];

static HRESULT STDMETHODCALLTYPE Target_QueryInterface(IDropTarget *This, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropTarget))
    {
        *ppv = This;
        This->lpVtbl->AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE Target_AddRef(IDropTarget *This)
{
    return InterlockedIncrement(&((DropTarget *)This)->ref);
}

static ULONG STDMETHODCALLTYPE Target_Release(IDropTarget *This)
{
    return InterlockedDecrement(&((DropTarget *)This)->ref);
}

static HRESULT STDMETHODCALLTYPE Target_DragEnter(IDropTarget *This, IDataObject *data, DWORD keys, POINTL pt, DWORD *effect)
{
    *effect = DROPEFFECT_COPY;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Target_DragOver(IDropTarget *This, DWORD keys, POINTL pt, DWORD *effect)
{
    *effect = DROPEFFECT_COPY;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Target_DragLeave(IDropTarget *This)
{
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Target_Drop(IDropTarget *This, IDataObject *data, DWORD keys, POINTL pt, DWORD *effect)
{
    FORMATETC fmt = { CF_TEXT, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM med;
    FILE *fp;
    char line[MAX_PATH * 2] = "";

    *effect = DROPEFFECT_COPY;

    if (SUCCEEDED(data->lpVtbl->GetData(data, &fmt, &med)))
    {
        snprintf(line, sizeof(line), "text:%s", (char *)GlobalLock(med.hGlobal));
        GlobalUnlock(med.hGlobal);
        ReleaseStgMedium(&med);
    }
    fmt.cfFormat = CF_HDROP;
    if (SUCCEEDED(data->lpVtbl->QueryGetData(data, &fmt)) && SUCCEEDED(data->lpVtbl->GetData(data, &fmt, &med)))
    {
        WCHAR path[MAX_PATH] = L"";

        if (DragQueryFileW(med.hGlobal, 0, path, MAX_PATH))
            snprintf(line + strlen(line), sizeof(line) - strlen(line), "|file:%ls", path);
        ReleaseStgMedium(&med);
    }

    fp = _wfopen(g_resultFile, L"w");
    if (fp)
    {
        fputs(line, fp);
        fclose(fp);
    }
    g_dropped = 1;
    return S_OK;
}

static IDropTargetVtbl g_targetVtbl =
{
    Target_QueryInterface, Target_AddRef, Target_Release, Target_DragEnter, Target_DragOver, Target_DragLeave, Target_Drop
};

/* the drag the source window starts when the button goes down on it, as programs do */
typedef struct
{
    IDataObject *data;
    IDropSource *source;
    HRESULT hr;
    DWORD effect;
    BOOL started, done;
} DragContext;

static DragContext *g_drag;

static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_LBUTTONDOWN && g_drag && !g_drag->started)
    {
        g_drag->started = TRUE;
        g_drag->hr = DoDragDrop(g_drag->data, g_drag->source, DROPEFFECT_COPY, &g_drag->effect);
        g_drag->done = TRUE;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static HWND CreateTestWindow(PCWSTR Class, PCWSTR Title, int x, int y)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = WindowProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = Class;
    wc.hbrBackground = (HBRUSH)GetStockObject(GRAY_BRUSH);
    RegisterClassW(&wc);
    return CreateWindowExW(WS_EX_TOPMOST, Class, Title, WS_POPUP | WS_VISIBLE | WS_BORDER, x, y, 200, 150, NULL, NULL, wc.hInstance, NULL);
}

static void PumpMessages(DWORD ms)
{
    DWORD start = GetTickCount();
    MSG msg;

    while (GetTickCount() - start < ms)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

/* child: -target RESULTFILE X Y */
static int RunTarget(PCWSTR ResultFile, int x, int y)
{
    DropTarget target;
    HWND hwnd;
    DWORD start = GetTickCount();
    HRESULT hr;

    wcscpy(g_resultFile, ResultFile);
    hr = OleInitialize(NULL);
    if (FAILED(hr))
        return 2;
    hwnd = CreateTestWindow(TARGET_CLASS, L"DragDropProcesses target", x, y);
    if (!hwnd)
        return 3;
    target.iface.lpVtbl = &g_targetVtbl;
    target.ref = 1;
    hr = RegisterDragDrop(hwnd, &target.iface);
    if (FAILED(hr))
        return 4;

    while (GetTickCount() - start < 40000 && !g_dropped)
        PumpMessages(20);
    PumpMessages(500);
    RevokeDragDrop(hwnd);
    DestroyWindow(hwnd);
    OleUninitialize();
    return g_dropped ? 0 : 5;
}

static void MouseEvent(int x, int y, DWORD flags)
{
    INPUT in = { 0 };
    int cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN);

    in.type = INPUT_MOUSE;
    in.mi.dx = x * 65535 / (cx - 1);
    in.mi.dy = y * 65535 / (cy - 1);
    in.mi.dwFlags = flags | MOUSEEVENTF_ABSOLUTE;
    SendInput(1, &in, sizeof(in));
}

static DWORD WINAPI DragMouse(LPVOID param)
{
    POINT *pt = param;
    int i;

    MouseEvent(pt[0].x, pt[0].y, MOUSEEVENTF_MOVE);
    Sleep(300);
    MouseEvent(pt[0].x, pt[0].y, MOUSEEVENTF_LEFTDOWN);
    Sleep(500);
    for (i = 1; i <= 20; i++)
    {
        MouseEvent(pt[0].x + (pt[1].x - pt[0].x) * i / 20, pt[0].y + (pt[1].y - pt[0].y) * i / 20, MOUSEEVENTF_MOVE);
        Sleep(50);
    }
    Sleep(1000);
    MouseEvent(pt[1].x, pt[1].y, MOUSEEVENTF_LEFTUP);
    return 0;
}

static void ReadResult(PCWSTR File, char *Buffer, size_t Size)
{
    FILE *fp = _wfopen(File, L"r");

    Buffer[0] = 0;
    if (fp)
    {
        size_t n = fread(Buffer, 1, Size - 1, fp);

        Buffer[n] = 0;
        fclose(fp);
    }
}

/* one drag from this process to a window of a second process; File is a path to offer as CF_HDROP or NULL */
static void TestDrag(PCWSTR File, const char *Expected)
{
    WCHAR exe[MAX_PATH], temp[MAX_PATH], result[MAX_PATH], cmd[MAX_PATH * 3];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DataObject data;
    DropSource source;
    DragContext drag = { 0 };
    HWND src, tgt = NULL;
    POINT pt[2];
    RECT rc;
    HANDLE thread;
    DWORD effect = 0, exitcode = 99, wait;
    HRESULT hr;
    char got[MAX_PATH * 2];
    int i;

    GetTempPathW(MAX_PATH, temp);
    StringCchPrintfW(result, MAX_PATH, L"%lsddp-%lu-%lu.txt", temp, GetCurrentProcessId(), GetTickCount());
    DeleteFileW(result);
    wcscpy(g_file, File ? File : L"");

    GetModuleFileNameW(NULL, exe, MAX_PATH);
    StringCchPrintfW(cmd, ARRAYSIZE(cmd), L"\"%ls\" DragDropProcesses target \"%ls\" 420 120", exe, result);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("cannot start the target process: %lu\n", GetLastError());
        return;
    }

    for (i = 0; i < 200 && !tgt; i++)
    {
        tgt = FindWindowW(TARGET_CLASS, NULL);
        Sleep(100);
    }
    ok(tgt != NULL, "the window of the target process did not appear\n");
    if (!tgt)
        goto Done;

    src = CreateTestWindow(SOURCE_CLASS, L"DragDropProcesses source", 20, 120);
    ok(src != NULL, "no source window\n");
    if (!src)
        goto Done;
    /* the target registers its window after creating it */
    PumpMessages(1500);

    GetWindowRect(src, &rc);
    pt[0].x = (rc.left + rc.right) / 2;
    pt[0].y = (rc.top + rc.bottom) / 2;
    GetWindowRect(tgt, &rc);
    pt[1].x = (rc.left + rc.right) / 2;
    pt[1].y = (rc.top + rc.bottom) / 2;

    data.iface.lpVtbl = &g_dataVtbl;
    data.ref = 1;
    source.iface.lpVtbl = &g_sourceVtbl;
    source.ref = 1;

    drag.data = &data.iface;
    drag.source = &source.iface;
    g_drag = &drag;
    SetForegroundWindow(src);
    thread = CreateThread(NULL, 0, DragMouse, pt, 0, NULL);
    for (i = 0; i < 1000 && !drag.done; i++)
        PumpMessages(20);
    g_drag = NULL;
    ok(drag.started, "the button press did not reach the source window\n");
    hr = drag.hr;
    effect = drag.effect;
    ok(hr == DRAGDROP_S_DROP, "DoDragDrop returned %08lx\n", hr);
    ok(effect == DROPEFFECT_COPY, "the drop effect is %lu\n", effect);
    WaitForSingleObject(thread, 5000);
    CloseHandle(thread);
    DestroyWindow(src);

    wait = WaitForSingleObject(pi.hProcess, 10000);
    ok(wait == WAIT_OBJECT_0, "the target process did not end after the drop\n");
    GetExitCodeProcess(pi.hProcess, &exitcode);
    ok(exitcode == 0, "the target process exit code is %lu\n", exitcode);
    ReadResult(result, got, sizeof(got));
    ok(!strcmp(got, Expected), "the target received '%s', expected '%s'\n", got, Expected);

Done:
    if (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    DeleteFileW(result);
}

START_TEST(DragDropProcesses)
{
    WCHAR file[MAX_PATH], temp[MAX_PATH];
    char **argv;
    char expected[MAX_PATH * 2];
    int argc = winetest_get_mainargs(&argv);
    HANDLE h;

    if (argc >= 6 && !strcmp(argv[2], "target"))
    {
        WCHAR res[MAX_PATH];

        MultiByteToWideChar(CP_ACP, 0, argv[3], -1, res, MAX_PATH);
        ExitProcess(RunTarget(res, atoi(argv[4]), atoi(argv[5])));
    }

    if (FAILED(OleInitialize(NULL)))
    {
        skip("OleInitialize failed\n");
        return;
    }
    if (!GetSystemMetrics(SM_CXSCREEN) || !GetForegroundWindow())
    {
        skip("no interactive desktop\n");
        OleUninitialize();
        return;
    }

    /* text */
    TestDrag(NULL, "text:text dragged between two processes");

    /* text and a file (as an explorer window offers them) */
    GetTempPathW(MAX_PATH, temp);
    StringCchPrintfW(file, MAX_PATH, L"%lsddp-file-%lu.txt", temp, GetCurrentProcessId());
    h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE)
    {
        CloseHandle(h);
        snprintf(expected, sizeof(expected), "text:text dragged between two processes|file:%ls", file);
        TestDrag(file, expected);
        DeleteFileW(file);
    }

    OleUninitialize();
}
