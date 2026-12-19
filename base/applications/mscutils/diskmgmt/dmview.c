/*
 * PROJECT:     Disk Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Disk Management view: the disk list, the volume list and the disk map in one window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "uicommon.h"
#include "dmview.h"

#define SPLITTER_H      4
#define BANNER_H        22
#define MIN_PANE_H      60
#define REFRESH_TIMER   1
#define REFRESH_RETRY   100

/* Per module: the instance, the fonts and whether the classes are registered. The fonts are only read after they are made. */
HINSTANCE g_hInst;
HFONT g_hFont;
HFONT g_hFontBold;
static BOOL g_UiReady;

/* Per process: how many actions are running. An action opens modal dialogs and a progress dialog whose job record is
 * shared by the whole process, and it holds pointers into the model of its view, so while one runs no other action
 * starts and no view collects its disks again. */
static LONG g_ActionDepth;

/* Everything one view knows. It lives in the window words of the view; no function below reads another view's. */
typedef struct _VIEW
{
    HWND hWnd;
    HWND hDiskList, hVolList, hGraph;
    HWND hBanner;               /* "some disks need an administrator", shown only while a disk was refused */
    HIMAGELIST hImages;
    PDM_MODEL Model;
    PDM_ROW Rows;
    ULONG RowCount;
    DM_SELECTION Sel;
    BOOL Syncing;
    DM_PANE TopPane;
    DM_PANE BottomPane;
    int SplitPos;
    BOOL Dragging;
    int SortColumn;
    BOOL SortAscending;
    BOOL RefreshPending;
    LONG Busy;                  /* actions of this view that are running (they hold pointers into this structure) */
    BOOL Dead;                  /* the window is gone while an action runs: the structure goes when the last action ends */
} VIEW;

static VIEW *GetView(HWND hWnd);

BOOL
LoadStringBuffer(UINT Id, PWSTR Buffer, int Count)
{
    if (LoadStringW(g_hInst, Id, Buffer, Count) == 0)
    {
        Buffer[0] = 0;
        return FALSE;
    }
    return TRUE;
}

/* ----------------------------------------------------------------- fonts */

static VOID
CreateFonts(VOID)
{
    NONCLIENTMETRICSW Metrics;

    ZeroMemory(&Metrics, sizeof(Metrics));
    Metrics.cbSize = sizeof(Metrics);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0))
    {
        g_hFont = CreateFontIndirectW(&Metrics.lfMessageFont);
        Metrics.lfMessageFont.lfWeight = FW_BOLD;
        g_hFontBold = CreateFontIndirectW(&Metrics.lfMessageFont);
    }
    if (g_hFont == NULL)
        g_hFont = GetStockObject(DEFAULT_GUI_FONT);
    if (g_hFontBold == NULL)
        g_hFontBold = g_hFont;
}

/* -------------------------------------------------------- notifications */

static VOID
Notify(VIEW *V, UINT Code)
{
    HWND hParent = GetParent(V->hWnd);
    NMHDR Header;

    if (hParent == NULL)
        return;
    Header.hwndFrom = V->hWnd;
    Header.idFrom = (UINT_PTR)GetDlgCtrlID(V->hWnd);
    Header.code = Code;
    SendMessageW(hParent, WM_NOTIFY, Header.idFrom, (LPARAM)&Header);
}

static VOID
NotifyStatus(VIEW *V, PCWSTR Text)
{
    HWND hParent = GetParent(V->hWnd);
    NMDMSTATUS Status;

    if (hParent == NULL)
        return;
    Status.hdr.hwndFrom = V->hWnd;
    Status.hdr.idFrom = (UINT_PTR)GetDlgCtrlID(V->hWnd);
    Status.hdr.code = DMN_STATUSTEXT;
    Status.Text = Text;
    SendMessageW(hParent, WM_NOTIFY, Status.hdr.idFrom, (LPARAM)&Status);
}

/* the owner of every dialog: the top-level window the view sits in, which a modal dialog disables as a whole */
static HWND
DialogOwner(VIEW *V)
{
    HWND hRoot = GetAncestor(V->hWnd, GA_ROOT);

    return hRoot ? hRoot : V->hWnd;
}

/* -------------------------------------------------------- selection helpers */

static BOOL
ResolveSelection(VIEW *V, PDM_DISK *Disk, PDM_REGION *Region)
{
    PDM_REGION Found = NULL;
    PDM_DISK Owner = NULL;

    *Disk = NULL;
    *Region = NULL;
    if (!V->Sel.Valid || V->Model == NULL)
        return FALSE;
    if (V->Sel.HasRegion)
    {
        Found = DmFindRegion(V->Model, V->Sel.Device, V->Sel.Number, V->Sel.Offset, &Owner);
        if (Found == NULL)
            return FALSE;
    }
    else
    {
        ULONG i;

        for (i = 0; i < V->Model->DiskCount; i++)
        {
            if (V->Model->Disks[i]->Number == V->Sel.Number &&
                (V->Model->Disks[i]->Device == DM_DEV_CDROM) == (V->Sel.Device == DM_DEV_CDROM))
            {
                Owner = V->Model->Disks[i];
                break;
            }
        }
        if (Owner == NULL)
            return FALSE;
    }
    *Disk = Owner;
    *Region = Found;
    return TRUE;
}

static BOOL
CanShowProperties(VIEW *V)
{
    PDM_DISK Disk;
    PDM_REGION Region;

    if (!ResolveSelection(V, &Disk, &Region))
        return FALSE;
    return Region == NULL || Region->Kind == DM_KIND_PRIMARY || Region->Kind == DM_KIND_LOGICAL ||
           Region->Kind == DM_KIND_UNALLOCATED;
}

/* ------------------------------------------------------------ list content */

static VOID
AddColumn(HWND hList, int Index, UINT Id, int Width)
{
    LVCOLUMNW Column;
    WCHAR Text[64];

    LoadStringBuffer(Id, Text, ARRAYSIZE(Text));
    ZeroMemory(&Column, sizeof(Column));
    Column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    Column.pszText = Text;
    Column.cx = Width;
    Column.iSubItem = Index;
    SendMessageW(hList, LVM_INSERTCOLUMNW, Index, (LPARAM)&Column);
}

static VOID
SetCell(HWND hList, int Item, int Column, PCWSTR Text)
{
    LVITEMW Entry;

    ZeroMemory(&Entry, sizeof(Entry));
    Entry.iSubItem = Column;
    Entry.pszText = (PWSTR)Text;
    SendMessageW(hList, LVM_SETITEMTEXTW, Item, (LPARAM)&Entry);
}

/* lParamSort is the view whose rows are sorted */
static int CALLBACK
VolumeCompare(LPARAM lParam1, LPARAM lParam2, LPARAM lParamSort)
{
    VIEW *V = (VIEW *)lParamSort;
    const DM_ROW *a = &V->Rows[lParam1], *b = &V->Rows[lParam2];
    int Result = 0;

    switch (V->SortColumn)
    {
        case 0: Result = _wcsicmp(a->Name, b->Name); break;
        case 1: Result = _wcsicmp(a->Layout, b->Layout); break;
        case 2: Result = _wcsicmp(a->Type, b->Type); break;
        case 3: Result = _wcsicmp(a->FileSystem, b->FileSystem); break;
        case 4: Result = _wcsicmp(a->Status, b->Status); break;
        case 5: Result = (a->CapacityBytes > b->CapacityBytes) - (a->CapacityBytes < b->CapacityBytes); break;
        case 6: Result = (a->FreeBytes > b->FreeBytes) - (a->FreeBytes < b->FreeBytes); break;
        case 7:
        {
            ULONGLONG pa = a->CapacityBytes ? a->FreeBytes * 1000 / a->CapacityBytes : 0;
            ULONGLONG pb = b->CapacityBytes ? b->FreeBytes * 1000 / b->CapacityBytes : 0;

            Result = (pa > pb) - (pa < pb);
            break;
        }
        case 8: Result = _wcsicmp(a->FaultTolerance, b->FaultTolerance); break;
        case 9: Result = _wcsicmp(a->Overhead, b->Overhead); break;
    }
    if (Result == 0)
        Result = (int)lParam1 - (int)lParam2;
    return V->SortAscending ? Result : -Result;
}

static VOID
PopulateVolumeList(VIEW *V)
{
    ULONG i;

    SendMessageW(V->hVolList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(V->hVolList);
    if (V->Rows)
        HeapFree(GetProcessHeap(), 0, V->Rows);
    V->Rows = V->Model ? DmBuildVolumeRows(V->Model, &V->RowCount) : NULL;
    if (V->Rows == NULL)
        V->RowCount = 0;

    for (i = 0; i < V->RowCount; i++)
    {
        const DM_ROW *Row = &V->Rows[i];
        LVITEMW Item;

        ZeroMemory(&Item, sizeof(Item));
        Item.mask = LVIF_TEXT | LVIF_PARAM | LVIF_IMAGE;
        Item.iItem = (int)i;
        Item.pszText = (PWSTR)Row->Name;
        Item.lParam = (LPARAM)i;
        Item.iImage = Row->Disk->Device == DM_DEV_CDROM ? 2 : Row->Disk->Device == DM_DEV_REMOVABLE ? 1 : 0;
        SendMessageW(V->hVolList, LVM_INSERTITEMW, 0, (LPARAM)&Item);
        SetCell(V->hVolList, (int)i, 1, Row->Layout);
        SetCell(V->hVolList, (int)i, 2, Row->Type);
        SetCell(V->hVolList, (int)i, 3, Row->FileSystem);
        SetCell(V->hVolList, (int)i, 4, Row->Status);
        SetCell(V->hVolList, (int)i, 5, Row->Capacity);
        SetCell(V->hVolList, (int)i, 6, Row->Free);
        SetCell(V->hVolList, (int)i, 7, Row->PercentFree);
        SetCell(V->hVolList, (int)i, 8, Row->FaultTolerance);
        SetCell(V->hVolList, (int)i, 9, Row->Overhead);
    }
    if (V->SortColumn != 0 || !V->SortAscending)
        ListView_SortItems(V->hVolList, VolumeCompare, (LPARAM)V);
    SendMessageW(V->hVolList, WM_SETREDRAW, TRUE, 0);
}

static VOID
PopulateDiskList(VIEW *V)
{
    ULONG i;

    SendMessageW(V->hDiskList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(V->hDiskList);
    for (i = 0; V->Model && i < V->Model->DiskCount; i++)
    {
        PDM_DISK Disk = V->Model->Disks[i];
        DM_LABEL_TEXT Label;
        LVITEMW Item;
        WCHAR Capacity[32], Unallocated[32], Style[32], Type[48];

        DmLabelText(Disk, &Label);
        ZeroMemory(&Item, sizeof(Item));
        Item.mask = LVIF_TEXT | LVIF_PARAM | LVIF_IMAGE;
        Item.iItem = (int)i;
        Item.pszText = Label.Line1;
        Item.lParam = (LPARAM)i;
        Item.iImage = Disk->Device == DM_DEV_CDROM ? 2 : Disk->Device == DM_DEV_REMOVABLE ? 1 : 0;
        SendMessageW(V->hDiskList, LVM_INSERTITEMW, 0, (LPARAM)&Item);

        if (Disk->Device == DM_DEV_CDROM)
            StringCchCopyW(Type, ARRAYSIZE(Type), Disk->MediaKind[0] ? Disk->MediaKind : L"CD-ROM");
        else if (Disk->Device == DM_DEV_REMOVABLE)
            StringCchCopyW(Type, ARRAYSIZE(Type), L"Removable");
        else
            StringCchCopyW(Type, ARRAYSIZE(Type), Disk->Dynamic ? L"Dynamic" : Disk->Style == DM_STYLE_RAW ? L"Unknown" : L"Basic");
        SetCell(V->hDiskList, (int)i, 1, Type);

        if (!Disk->HasMedia && Disk->Device != DM_DEV_DISK)
        {
            Capacity[0] = 0;
            Unallocated[0] = 0;
        }
        else
        {
            DmFormatSizeMB(Disk->CapacityMB, Capacity, ARRAYSIZE(Capacity));
            DmFormatSizeMB(Disk->UnallocatedMB, Unallocated, ARRAYSIZE(Unallocated));
        }
        SetCell(V->hDiskList, (int)i, 2, Capacity);
        SetCell(V->hDiskList, (int)i, 3, Unallocated);
        SetCell(V->hDiskList, (int)i, 4, Disk->StatusText);
        SetCell(V->hDiskList, (int)i, 5, Disk->BusText);
        /* Windows lists an optical drive as MBR */
        LoadStringBuffer(Disk->Style == DM_STYLE_GPT ? IDS_STYLE_GPT_SHORT :
                         (Disk->Style == DM_STYLE_MBR || Disk->Device == DM_DEV_CDROM) ? IDS_STYLE_MBR_SHORT : IDS_NOT_AVAILABLE,
                         Style, ARRAYSIZE(Style));
        SetCell(V->hDiskList, (int)i, 6, Style);
    }
    SendMessageW(V->hDiskList, WM_SETREDRAW, TRUE, 0);
}

/* --------------------------------------------------- selection and the lists */

static int
FindRowForSelection(VIEW *V)
{
    PDM_DISK Disk;
    PDM_REGION Region;
    ULONG i;

    if (!V->Sel.Valid || !V->Sel.HasRegion || !ResolveSelection(V, &Disk, &Region) || Region == NULL)
        return -1;
    for (i = 0; i < V->RowCount; i++)
        if (V->Rows[i].Region == Region)
            return (int)i;
    return -1;
}

static int
FindListItem(HWND hList, LPARAM Data)
{
    LVFINDINFOW Find;

    ZeroMemory(&Find, sizeof(Find));
    Find.flags = LVFI_PARAM;
    Find.lParam = Data;
    return (int)SendMessageW(hList, LVM_FINDITEMW, (WPARAM)-1, (LPARAM)&Find);
}

static VOID
SelectListItem(HWND hList, int Item)
{
    if (Item < 0)
    {
        ListView_SetItemState(hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        return;
    }
    ListView_SetItemState(hList, Item, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(hList, Item, FALSE);
}

/* Show the selection in every pane except the one it came from. */
static VOID
ShowSelection(VIEW *V, HWND hSource)
{
    int Row = FindRowForSelection(V);
    PDM_DISK Disk;
    PDM_REGION Region;

    V->Syncing = TRUE;
    if (hSource != V->hVolList)
        SelectListItem(V->hVolList, Row < 0 ? -1 : FindListItem(V->hVolList, Row));
    if (hSource != V->hDiskList)
    {
        int Item = -1;

        if (ResolveSelection(V, &Disk, &Region) && V->Model && Region == NULL)
        {
            ULONG i;

            for (i = 0; i < V->Model->DiskCount; i++)
                if (V->Model->Disks[i] == Disk)
                    Item = FindListItem(V->hDiskList, (LPARAM)i);
        }
        SelectListItem(V->hDiskList, Item);
    }
    if (hSource != V->hGraph)
        GraphSetSelection(V->hGraph, &V->Sel);
    V->Syncing = FALSE;
    Notify(V, DMN_SELCHANGED);
}

/* ------------------------------------------------------------------ layout */

static HWND
PaneWindow(VIEW *V, DM_PANE Pane)
{
    switch (Pane)
    {
        case DM_PANE_DISKLIST: return V->hDiskList;
        case DM_PANE_VOLLIST:  return V->hVolList;
        case DM_PANE_GRAPH:    return V->hGraph;
        default:               return NULL;
    }
}

static VOID
LayoutView(VIEW *V)
{
    RECT Client;
    int Avail, TopH, i, Base = 0;
    HWND hViews[3];
    RECT Pane[2];

    hViews[0] = V->hDiskList;
    hViews[1] = V->hVolList;
    hViews[2] = V->hGraph;
    GetClientRect(V->hWnd, &Client);
    if (V->hBanner)
    {
        if (DmModelAccessDenied(V->Model))
        {
            SetWindowPos(V->hBanner, HWND_TOP, 0, 0, Client.right, BANNER_H, SWP_SHOWWINDOW);
            Base = BANNER_H;
        }
        else
            ShowWindow(V->hBanner, SW_HIDE);
    }
    Avail = Client.bottom - Base;
    if (Avail < 0)
        Avail = 0;

    if (V->BottomPane == DM_PANE_HIDDEN)
    {
        SetRect(&Pane[0], 0, Base, Client.right, Client.bottom);
        SetRectEmpty(&Pane[1]);
    }
    else
    {
        /* the first real size decides the default split; a view made with no size waits for one */
        if (V->SplitPos < 0 && Avail > 0)
            V->SplitPos = Avail * 38 / 100;
        TopH = V->SplitPos;
        if (TopH > Avail - MIN_PANE_H - SPLITTER_H)
            TopH = Avail - MIN_PANE_H - SPLITTER_H;
        if (TopH < MIN_PANE_H)
            TopH = MIN_PANE_H;
        SetRect(&Pane[0], 0, Base, Client.right, Base + TopH);
        SetRect(&Pane[1], 0, Base + TopH + SPLITTER_H, Client.right, Client.bottom);
    }

    for (i = 0; i < 3; i++)
    {
        DM_PANE Which = (DM_PANE)i;
        int Slot = (V->TopPane == Which) ? 0 : (V->BottomPane == Which) ? 1 : -1;

        if (Slot < 0 || IsRectEmpty(&Pane[Slot]))
        {
            ShowWindow(hViews[i], SW_HIDE);
            continue;
        }
        SetWindowPos(hViews[i], HWND_TOP, Pane[Slot].left, Pane[Slot].top,
                     Pane[Slot].right - Pane[Slot].left, Pane[Slot].bottom - Pane[Slot].top, SWP_SHOWWINDOW);
    }
}

static VOID
GetSplitterRect(VIEW *V, LPRECT Rect)
{
    RECT Top;
    HWND hTop = PaneWindow(V, V->TopPane);

    SetRectEmpty(Rect);
    if (hTop == NULL || V->BottomPane == DM_PANE_HIDDEN)
        return;
    GetWindowRect(hTop, &Top);
    MapWindowPoints(NULL, V->hWnd, (LPPOINT)&Top, 2);
    SetRect(Rect, 0, Top.bottom, Top.right, Top.bottom + SPLITTER_H);
}

/* -------------------------------------------------------------- refreshing */

/* Shows a model (the view owns it from now on). */
static VOID
ApplyModel(VIEW *V, PDM_MODEL Model)
{
    V->Syncing = TRUE;
    if (V->Model)
        DmFreeModel(V->Model);
    V->Model = Model;
    PopulateVolumeList(V);
    PopulateDiskList(V);
    GraphSetModel(V->hGraph, V->Model);
    V->Syncing = FALSE;
    LayoutView(V);          /* the banner for a disk that needs an administrator comes and goes with the model */
    Notify(V, DMN_COUNTS);
    ShowSelection(V, NULL);
}

static VOID
RefreshNow(VIEW *V)
{
    HCURSOR OldCursor;

    if (V->Dead)
        return;         /* the window went away during an action: there is nothing to show it in */
    OldCursor = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    V->RefreshPending = FALSE;
    KillTimer(V->hWnd, REFRESH_TIMER);
    ApplyModel(V, DmCollect());
    SetCursor(OldCursor);
}

VOID
DmViewSetModel(HWND hView, PDM_MODEL Model)
{
    VIEW *V = GetView(hView);

    if (V == NULL)
    {
        DmFreeModel(Model);
        return;
    }
    ApplyModel(V, Model);
}

/* ------------------------------------------------------- views and commands */

static VOID
SetPanes(VIEW *V, DM_PANE Top, DM_PANE Bottom)
{
    V->TopPane = Top;
    V->BottomPane = Bottom;
    LayoutView(V);
    {
        HWND hFocus = GetFocus();

        if (hFocus == NULL || !IsWindowVisible(hFocus))
            SetFocus(PaneWindow(V, V->TopPane));
    }
}

static VOID
ChooseTop(VIEW *V, DM_PANE Pane)
{
    DM_PANE Bottom = V->BottomPane;

    if (Bottom == Pane)
        Bottom = V->TopPane;
    SetPanes(V, Pane, Bottom);
}

static VOID
ChooseBottom(VIEW *V, DM_PANE Pane)
{
    DM_PANE Top = V->TopPane;

    if (Pane != DM_PANE_HIDDEN && Top == Pane)
        Top = (V->BottomPane != DM_PANE_HIDDEN) ? V->BottomPane : (Pane == DM_PANE_VOLLIST ? DM_PANE_GRAPH : DM_PANE_VOLLIST);
    SetPanes(V, Top, Pane);
}

static VOID
FreeViewMemory(VIEW *V)
{
    if (V->Model)
        DmFreeModel(V->Model);
    if (V->Rows)
        HeapFree(GetProcessHeap(), 0, V->Rows);
    if (V->hImages)
        ImageList_Destroy(V->hImages);
    HeapFree(GetProcessHeap(), 0, V);
}

/*
 * Starts an action of the view V: FALSE (with a beep) when another one is running in this process. An action runs
 * modal loops inside the view's own window procedure and holds pointers into V, so V stays until the action has ended
 * even if the window is destroyed in the meantime (see WM_NCDESTROY, and V->Dead in the code that follows an action).
 */
static BOOL
BeginAction(VIEW *V)
{
    if (g_ActionDepth != 0)
    {
        MessageBeep(MB_OK);
        return FALSE;
    }
    InterlockedIncrement(&g_ActionDepth);
    V->Busy++;
    return TRUE;
}

static VOID
EndAction(VIEW *V)
{
    InterlockedDecrement(&g_ActionDepth);
    if (--V->Busy == 0 && V->Dead)
        FreeViewMemory(V);
}

static VOID
ShowPropertiesNow(VIEW *V)
{
    PDM_DISK Disk;
    PDM_REGION Region;

    if (!ResolveSelection(V, &Disk, &Region))
        return;
    if (Region == NULL || Region->Kind == DM_KIND_UNALLOCATED)
    {
        /* a volume renamed in the sheet of the disk shows in the main view too */
        if (ShowDiskProperties(DialogOwner(V), Disk))
            RefreshNow(V);
    }
    else if (Region->Kind == DM_KIND_PRIMARY || Region->Kind == DM_KIND_LOGICAL)
    {
        if (ShowRegionProperties(DialogOwner(V), Disk, Region))
            RefreshNow(V);
    }
}

static VOID
ShowProperties(VIEW *V)
{
    if (!BeginAction(V))
        return;
    ShowPropertiesNow(V);
    EndAction(V);
}

static VOID
ShowContextMenu(VIEW *V, int X, int Y)
{
    HMENU hPopup = CreatePopupMenu();
    PDM_DISK Disk;
    PDM_REGION Region;

    if (hPopup == NULL)
        return;
    ResolveSelection(V, &Disk, &Region);
    ActionsBuildMenu(hPopup, Disk, Region, TRUE);
    SetMenuDefaultItem(hPopup, ID_PROPERTIES, FALSE);
    TrackPopupMenu(hPopup, TPM_LEFTALIGN | TPM_RIGHTBUTTON, X, Y, 0, V->hWnd, NULL);
    DestroyMenu(hPopup);
}

/* Windows offers to initialize the disks that have no partition table as soon as it sees them */
static VOID
PromptInitializeNow(VIEW *V)
{
    ULONG i;
    BOOL Any = FALSE;

    if (V->Dead || V->Model == NULL)
        return;
    for (i = 0; i < V->Model->DiskCount; i++)
        if (DiskNeedsInit(V->Model->Disks[i]))
            Any = TRUE;
    if (Any && DlgInitialize(DialogOwner(V), V->Model, NULL))
        RefreshNow(V);
}

static VOID
DoAction(VIEW *V, UINT Id)
{
    PDM_DISK Disk = NULL;
    PDM_REGION Region = NULL;

    if (!BeginAction(V))
        return;
    ResolveSelection(V, &Disk, &Region);
    if (ActionsRun(DialogOwner(V), Id, Disk, Region, V->Model))
    {
        RefreshNow(V);
        if (Id == ID_RESCAN)
            PromptInitializeNow(V);
    }
    EndAction(V);
}

/* A greyed item says in the status bar why it is greyed. */
static VOID
OnMenuSelect(VIEW *V, WPARAM wParam, LPARAM lParam)
{
    UINT Id = LOWORD(wParam), Flags = HIWORD(wParam);
    PDM_DISK Disk;
    PDM_REGION Region;
    WCHAR Text[256];

    if (Flags == 0xFFFF && lParam == 0)
    {
        NotifyStatus(V, NULL);
        return;
    }
    if ((Flags & MF_POPUP) || !(Flags & MF_GRAYED) || Id < ID_ACT_FIRST || Id > ID_ACT_LAST)
    {
        NotifyStatus(V, NULL);
        return;
    }
    ResolveSelection(V, &Disk, &Region);
    if (ActionsReason(Id, Disk, Region, Text, ARRAYSIZE(Text)))
        NotifyStatus(V, Text);
    else
        NotifyStatus(V, NULL);
}

/* ---------------------------------------------------------------- creation */

static HWND
CreateList(VIEW *V, UINT Id)
{
    HWND hList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, NULL,
                                 WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS |
                                 LVS_SHAREIMAGELISTS,   /* both lists use the one image list, which the view destroys */
                                 0, 0, 0, 0, V->hWnd, (HMENU)(UINT_PTR)Id, g_hInst, NULL);

    if (hList)
    {
        SendMessageW(hList, WM_SETFONT, (WPARAM)g_hFont, FALSE);
        ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT | LVS_EX_HEADERDRAGDROP | LVS_EX_LABELTIP);
        ListView_SetImageList(hList, V->hImages, LVSIL_SMALL);
    }
    return hList;
}

static BOOL
CreateImages(VIEW *V)
{
    static const int Ids[] = { -9, -8, -12 };
    int i;

    V->hImages = ImageList_Create(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), ILC_MASK | ILC_COLOR32, 3, 1);
    if (V->hImages == NULL)
        return FALSE;
    for (i = 0; i < 3; i++)
    {
        HICON Icon = NULL;

        ExtractIconExW(L"shell32.dll", Ids[i], NULL, &Icon, 1);
        if (Icon)
        {
            ImageList_AddIcon(V->hImages, Icon);
            DestroyIcon(Icon);
        }
        else
        {
            ImageList_AddIcon(V->hImages, LoadIconW(NULL, IDI_APPLICATION));
        }
    }
    return TRUE;
}

static BOOL
CreateChildren(VIEW *V)
{
    if (!CreateImages(V))
        return FALSE;

    V->hVolList = CreateList(V, IDC_VOLLIST);
    V->hDiskList = CreateList(V, IDC_DISKLIST);
    V->hGraph = GraphCreate(V->hWnd, IDC_GRAPH);
    if (V->hVolList == NULL || V->hDiskList == NULL || V->hGraph == NULL)
        return FALSE;
    {
        WCHAR Text[256];

        LoadStringBuffer(IDS_NEEDS_ADMIN_BANNER, Text, ARRAYSIZE(Text));
        V->hBanner = CreateWindowExW(0, L"STATIC", Text, WS_CHILD | SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX,
                                     0, 0, 0, 0, V->hWnd, (HMENU)(UINT_PTR)IDC_BANNER, g_hInst, NULL);
        if (V->hBanner == NULL)
            return FALSE;
        SendMessageW(V->hBanner, WM_SETFONT, (WPARAM)g_hFontBold, FALSE);
    }

    AddColumn(V->hVolList, 0, IDS_COL_VOLUME, 130);
    AddColumn(V->hVolList, 1, IDS_COL_LAYOUT, 70);
    AddColumn(V->hVolList, 2, IDS_COL_TYPE, 60);
    AddColumn(V->hVolList, 3, IDS_COL_FS, 80);
    AddColumn(V->hVolList, 4, IDS_COL_STATUS, 250);
    AddColumn(V->hVolList, 5, IDS_COL_CAPACITY, 80);
    AddColumn(V->hVolList, 6, IDS_COL_FREE, 80);
    AddColumn(V->hVolList, 7, IDS_COL_PCTFREE, 60);
    AddColumn(V->hVolList, 8, IDS_COL_FAULT, 100);
    AddColumn(V->hVolList, 9, IDS_COL_OVERHEAD, 70);

    AddColumn(V->hDiskList, 0, IDS_COL_DISK, 100);
    AddColumn(V->hDiskList, 1, IDS_COL_TYPE, 90);
    AddColumn(V->hDiskList, 2, IDS_COL_CAPACITY, 90);
    AddColumn(V->hDiskList, 3, IDS_COL_UNALLOC, 120);
    AddColumn(V->hDiskList, 4, IDS_COL_STATUS, 100);
    AddColumn(V->hDiskList, 5, IDS_COL_DEVTYPE, 100);
    AddColumn(V->hDiskList, 6, IDS_COL_STYLE, 110);
    return TRUE;
}

static VOID
OnListNotify(VIEW *V, NMHDR *Header)
{
    NMLISTVIEW *List = (NMLISTVIEW *)Header;
    HWND hList = Header->hwndFrom;

    switch (Header->code)
    {
        case LVN_ITEMCHANGED:
        {
            if (V->Syncing || !(List->uChanged & LVIF_STATE) || !(List->uNewState & LVIS_SELECTED))
                break;
            ZeroMemory(&V->Sel, sizeof(V->Sel));
            if (hList == V->hVolList)
            {
                LVITEMW Item;

                ZeroMemory(&Item, sizeof(Item));
                Item.mask = LVIF_PARAM;
                Item.iItem = List->iItem;
                SendMessageW(hList, LVM_GETITEMW, 0, (LPARAM)&Item);
                if ((ULONG)Item.lParam < V->RowCount)
                {
                    const DM_ROW *Row = &V->Rows[Item.lParam];

                    V->Sel.Valid = TRUE;
                    V->Sel.Device = Row->Disk->Device;
                    V->Sel.Number = Row->Disk->Number;
                    V->Sel.HasRegion = TRUE;
                    V->Sel.Offset = Row->Region->Offset;
                }
            }
            else
            {
                LVITEMW Item;

                ZeroMemory(&Item, sizeof(Item));
                Item.mask = LVIF_PARAM;
                Item.iItem = List->iItem;
                SendMessageW(hList, LVM_GETITEMW, 0, (LPARAM)&Item);
                if (V->Model && (ULONG)Item.lParam < V->Model->DiskCount)
                {
                    V->Sel.Valid = TRUE;
                    V->Sel.Device = V->Model->Disks[Item.lParam]->Device;
                    V->Sel.Number = V->Model->Disks[Item.lParam]->Number;
                }
            }
            ShowSelection(V, hList);
            break;
        }

        case LVN_COLUMNCLICK:
            if (hList == V->hVolList)
            {
                if (V->SortColumn == List->iSubItem)
                    V->SortAscending = !V->SortAscending;
                else
                {
                    V->SortColumn = List->iSubItem;
                    V->SortAscending = TRUE;
                }
                ListView_SortItems(V->hVolList, VolumeCompare, (LPARAM)V);
            }
            break;

        case LVN_ITEMACTIVATE:
            ShowProperties(V);
            break;
    }
}

static VIEW *
GetView(HWND hWnd)
{
    return (VIEW *)GetWindowLongPtrW(hWnd, GWLP_USERDATA);
}

static LRESULT CALLBACK
ViewWndProc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    VIEW *V = GetView(hWnd);

    if (V == NULL)
    {
        if (Message == WM_NCCREATE)
        {
            V = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*V));
            if (V == NULL)
                return FALSE;
            V->hWnd = hWnd;
            V->TopPane = DM_PANE_VOLLIST;
            V->BottomPane = DM_PANE_GRAPH;
            V->SplitPos = -1;
            V->SortAscending = TRUE;
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, (LONG_PTR)V);
        }
        return DefWindowProcW(hWnd, Message, wParam, lParam);
    }

    switch (Message)
    {
        case WM_CREATE:
            if (!CreateChildren(V))
                return -1;
            return 0;

        case WM_SIZE:
            LayoutView(V);
            return 0;

        case WM_SETFOCUS:
            if (PaneWindow(V, V->TopPane))
                SetFocus(PaneWindow(V, V->TopPane));
            return 0;

        case WM_TIMER:
            if (wParam == REFRESH_TIMER)
            {
                if (g_ActionDepth == 0)
                    RefreshNow(V);
                return 0;
            }
            break;

        case WM_MENUSELECT:
            OnMenuSelect(V, wParam, lParam);
            return 0;

        case WM_DM_STARTED:
            if (BeginAction(V))
            {
                PromptInitializeNow(V);
                EndAction(V);
            }
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case ID_PROPERTIES:     ShowProperties(V); break;
                default:
                    if (LOWORD(wParam) >= ID_ACT_FIRST && LOWORD(wParam) <= ID_ACT_LAST)
                        DoAction(V, LOWORD(wParam));
                    break;
            }
            return 0;

        case WM_NOTIFY:
        {
            NMHDR *Header = (NMHDR *)lParam;

            if (Header->hwndFrom == V->hVolList || Header->hwndFrom == V->hDiskList)
            {
                OnListNotify(V, Header);
                return 0;
            }
            break;
        }

        case DMM_SELCHANGE:
            GraphGetSelection(V->hGraph, &V->Sel);
            ShowSelection(V, V->hGraph);
            return 0;

        case DMM_ACTIVATE:
            ShowProperties(V);
            return 0;

        case DMM_CONTEXT:
            ShowContextMenu(V, (short)LOWORD(lParam), (short)HIWORD(lParam));
            return 0;

        case WM_CONTEXTMENU:
            if ((HWND)wParam == V->hVolList || (HWND)wParam == V->hDiskList)
            {
                int X = (short)LOWORD(lParam), Y = (short)HIWORD(lParam);

                if (X == -1 && Y == -1)
                {
                    RECT rc;

                    GetWindowRect((HWND)wParam, &rc);
                    X = rc.left + 20;
                    Y = rc.top + 20;
                }
                ShowContextMenu(V, X, Y);
                return 0;
            }
            break;

        case WM_SETCURSOR:
        {
            RECT Split;
            POINT pt;

            GetSplitterRect(V, &Split);
            GetCursorPos(&pt);
            ScreenToClient(hWnd, &pt);
            if (!IsRectEmpty(&Split) && PtInRect(&Split, pt))
            {
                SetCursor(LoadCursorW(NULL, IDC_SIZENS));
                return TRUE;
            }
            break;
        }

        case WM_LBUTTONDOWN:
        {
            RECT Split;
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };

            GetSplitterRect(V, &Split);
            if (!IsRectEmpty(&Split) && PtInRect(&Split, pt))
            {
                V->Dragging = TRUE;
                SetCapture(hWnd);
            }
            return 0;
        }

        case WM_MOUSEMOVE:
            if (V->Dragging)
            {
                int Y = (short)HIWORD(lParam);

                V->SplitPos = Y - SPLITTER_H / 2 - (DmModelAccessDenied(V->Model) ? BANNER_H : 0);
                LayoutView(V);
            }
            return 0;

        case WM_LBUTTONUP:
            if (V->Dragging)
            {
                V->Dragging = FALSE;
                ReleaseCapture();
            }
            return 0;

        case WM_NCDESTROY:
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, 0);
            if (V->Busy)
                V->Dead = TRUE;     /* an action is running in this window: the last EndAction frees V */
            else
                FreeViewMemory(V);
            return DefWindowProcW(hWnd, Message, wParam, lParam);
    }
    return DefWindowProcW(hWnd, Message, wParam, lParam);
}

/* ------------------------------------------------------------------ public */

BOOL
DmUiInit(HINSTANCE hInstance)
{
    INITCOMMONCONTROLSEX Controls;
    WNDCLASSEXW wc;

    if (g_UiReady)
        return TRUE;
    g_hInst = hInstance;

    Controls.dwSize = sizeof(Controls);
    Controls.dwICC = ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&Controls);
    CreateFonts();
    if (!GraphRegisterClass(hInstance))
        return FALSE;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ViewWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = DMVIEW_CLASS;
    if (!RegisterClassExW(&wc))
        return FALSE;
    g_UiReady = TRUE;
    return TRUE;
}

VOID
DmUiShutdown(VOID)
{
    /* a module that can be unloaded takes its window classes and fonts away with it */
    if (!g_UiReady)
        return;
    UnregisterClassW(DMVIEW_CLASS, g_hInst);
    GraphUnregisterClass(g_hInst);
    if (g_hFontBold && g_hFontBold != g_hFont)
        DeleteObject(g_hFontBold);
    if (g_hFont && g_hFont != GetStockObject(DEFAULT_GUI_FONT))
        DeleteObject(g_hFont);
    g_hFont = g_hFontBold = NULL;
    g_UiReady = FALSE;
}

HWND
DmViewCreate(HWND hParent, UINT Id)
{
    return CreateWindowExW(0, DMVIEW_CLASS, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                           0, 0, 0, 0, hParent, (HMENU)(UINT_PTR)Id, g_hInst, NULL);
}

VOID
DmViewRefresh(HWND hView)
{
    VIEW *V = GetView(hView);

    if (V == NULL)
        return;
    if (g_ActionDepth != 0)
    {
        /* an action holds pointers into a model: collect again when it is over */
        V->RefreshPending = TRUE;
        SetTimer(hView, REFRESH_TIMER, REFRESH_RETRY, NULL);
        return;
    }
    RefreshNow(V);
}

BOOL
DmViewRunAction(HWND hView, UINT Id)
{
    VIEW *V = GetView(hView);

    if (V == NULL || Id < ID_ACT_FIRST || Id > ID_ACT_LAST)
        return FALSE;
    DoAction(V, Id);
    return TRUE;
}

BOOL
DmViewRunTestAction(HWND hView, DM_TEST_ACTION Func, PVOID Context)
{
    VIEW *V = GetView(hView);

    if (V == NULL || !BeginAction(V))
        return FALSE;
    if (Func(DialogOwner(V), Context))
    {
        RefreshNow(V);
        PromptInitializeNow(V);
    }
    EndAction(V);
    return TRUE;
}

BOOL
DmViewCanProperties(HWND hView)
{
    VIEW *V = GetView(hView);

    return V != NULL && CanShowProperties(V);
}

VOID
DmViewShowProperties(HWND hView)
{
    VIEW *V = GetView(hView);

    if (V)
        ShowProperties(V);
}

VOID
DmViewStart(HWND hView)
{
    PostMessageW(hView, WM_DM_STARTED, 0, 0);
}

VOID
DmViewPromptInitialize(HWND hView)
{
    VIEW *V = GetView(hView);

    if (V == NULL || !BeginAction(V))
        return;
    PromptInitializeNow(V);
    EndAction(V);
}

VOID
DmViewSetPanes(HWND hView, DM_PANE Top, DM_PANE Bottom)
{
    VIEW *V = GetView(hView);

    if (V)
        SetPanes(V, Top, Bottom);
}

VOID
DmViewGetPanes(HWND hView, DM_PANE *Top, DM_PANE *Bottom)
{
    VIEW *V = GetView(hView);

    *Top = V ? V->TopPane : DM_PANE_VOLLIST;
    *Bottom = V ? V->BottomPane : DM_PANE_GRAPH;
}

VOID
DmViewChoosePane(HWND hView, BOOL Bottom, DM_PANE Pane)
{
    VIEW *V = GetView(hView);

    if (V == NULL)
        return;
    if (Bottom)
        ChooseBottom(V, Pane);
    else
        ChooseTop(V, Pane);
}

BOOL
DmViewBuildMenu(HWND hView, HMENU hMenu, BOOL Context)
{
    VIEW *V = GetView(hView);
    PDM_DISK Disk = NULL;
    PDM_REGION Region = NULL;

    if (V)
        ResolveSelection(V, &Disk, &Region);
    ActionsBuildMenu(hMenu, Disk, Region, Context);
    return Disk != NULL;
}

VOID
DmViewMenuSelect(HWND hView, WPARAM wParam, LPARAM lParam)
{
    VIEW *V = GetView(hView);

    if (V)
        OnMenuSelect(V, wParam, lParam);
}

VOID
DmViewGetCounts(HWND hView, ULONG *Disks, ULONG *Volumes)
{
    VIEW *V = GetView(hView);

    *Disks = (V && V->Model) ? V->Model->DiskCount : 0;
    *Volumes = V ? V->RowCount : 0;
}

VOID
DmViewCycleFocus(HWND hView, BOOL Backwards)
{
    VIEW *V = GetView(hView);
    HWND Views[2], hFocus = GetFocus();
    int Count = 0, i, Current = -1;

    if (V == NULL)
        return;
    if (IsWindowVisible(PaneWindow(V, V->TopPane)))
        Views[Count++] = PaneWindow(V, V->TopPane);
    if (V->BottomPane != DM_PANE_HIDDEN && IsWindowVisible(PaneWindow(V, V->BottomPane)))
        Views[Count++] = PaneWindow(V, V->BottomPane);
    for (i = 0; i < Count; i++)
        if (Views[i] == hFocus)
            Current = i;
    if (Count > 0)
        SetFocus(Views[(Current + (Backwards ? Count - 1 : 1) + Count) % Count]);
}
