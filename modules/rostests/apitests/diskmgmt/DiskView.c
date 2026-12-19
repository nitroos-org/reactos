/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the Disk Management view: two views in one process keep their own state
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The views read the disks of the machine they run on (they only read). What the test checks does not depend on
 * which disks there are, as long as there is at least one.
 */

#include <apitest.h>
#include <wchar.h>

#include "dmview.h"

static HWND
MakeFrame(VOID)
{
    return CreateWindowExW(0, L"STATIC", L"DiskViewTest", WS_POPUP, 0, 0, 640, 480, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
}

static HWND
MakeView(HWND hFrame)
{
    HWND hView = DmViewCreate(hFrame, IDC_VIEW);

    if (hView)
    {
        MoveWindow(hView, 0, 0, 640, 480, TRUE);
        DmViewRefresh(hView);
    }
    return hView;
}

static VOID
SelectItem(HWND hList, int Item)
{
    ListView_SetItemState(hList, Item, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

static BOOL
SameSelection(const DM_SELECTION *a, const DM_SELECTION *b)
{
    return a->Valid == b->Valid && a->HasRegion == b->HasRegion && a->Device == b->Device &&
           a->Number == b->Number && a->Offset == b->Offset;
}

static PDM_MODEL
OneDiskModel(ULONG LayoutError)
{
    DM_DISK_INPUT Input;
    PDM_DISK Disk = NULL;
    PDM_MODEL Model = DmCreateModel();

    ZeroMemory(&Input, sizeof(Input));
    Input.Device = DM_DEV_DISK;
    Input.Number = 9;
    Input.BytesPerSector = 512;
    Input.DiskLength = 1024ULL * 1024 * 1024;
    Input.HasMedia = TRUE;
    Input.LayoutError = LayoutError;
    Input.BusType = 0xFF;
    Input.ScsiPath = Input.ScsiTarget = Input.ScsiLun = -1;
    ok(Model && DmBuildDisk(&Input, &Disk) && DmAddDisk(Model, Disk), "could not make a model\n");
    return Model;
}

/* a disk the user may not open: listed, the actions that change it unavailable, the reason said, a banner shown */
static VOID
Test_NeedsAdmin(VOID)
{
    HWND hFrame = MakeFrame(), hView, hBanner, hDisks;
    PDM_MODEL Model;
    PDM_DISK Disk;
    HMENU hMenu;
    int Item, Count, Grayed = 0;

    hView = DmViewCreate(hFrame, IDC_VIEW);
    ok(hView != NULL, "no view\n");
    if (hView == NULL)
        return;
    MoveWindow(hView, 0, 0, 640, 480, TRUE);
    hBanner = GetDlgItem(hView, IDC_BANNER);
    hDisks = GetDlgItem(hView, IDC_DISKLIST);
    ok(hBanner != NULL, "the view has no banner\n");

    /* an ordinary model: no banner */
    DmViewSetModel(hView, OneDiskModel(ERROR_NOT_READY));
    ok(!IsWindowVisible(hBanner) && !(GetWindowLongW(hBanner, GWL_STYLE) & WS_VISIBLE), "banner without a refused disk\n");

    /* a refused disk */
    Model = OneDiskModel(ERROR_ACCESS_DENIED);
    Disk = Model->Disks[0];
    DmViewSetModel(hView, Model);
    ok(GetWindowLongW(hBanner, GWL_STYLE) & WS_VISIBLE, "no banner for a refused disk\n");
    ok(ListView_GetItemCount(hDisks) == 1, "the refused disk is listed\n");
    SelectItem(hDisks, 0);

    hMenu = CreatePopupMenu();
    ok(DmViewBuildMenu(hView, hMenu, TRUE), "the refused disk is not selected\n");
    Count = GetMenuItemCount(hMenu);
    for (Item = 0; Item < Count; Item++)
    {
        UINT Id = GetMenuItemID(hMenu, Item);

        if (Id >= ID_ACT_FIRST && Id <= ID_ACT_LAST && Id != ID_RESCAN && (GetMenuState(hMenu, Id, MF_BYCOMMAND) & MF_GRAYED))
            Grayed++;
    }
    ok(Grayed >= 3, "the actions that change the disk are grayed: %d\n", Grayed);
    ok((GetMenuState(hMenu, ID_INIT_DISK, MF_BYCOMMAND) & MF_GRAYED) || GetMenuState(hMenu, ID_INIT_DISK, MF_BYCOMMAND) == (UINT)-1,
       "Initialize Disk is not available\n");
    {
        UINT State = GetMenuState(hMenu, ID_RESCAN, MF_BYCOMMAND);

        ok(State == (UINT)-1 || !(State & MF_GRAYED), "Rescan stays available when it is offered\n");
    }
    DestroyMenu(hMenu);

    ok(ActionsWhy(ID_INIT_DISK, Disk, NULL) == IDS_WHY_NEEDS_ADMIN, "Initialize Disk: the reason is the administrator\n");
    ok(ActionsWhy(ID_NEW_VOLUME, Disk, NULL) == IDS_WHY_NEEDS_ADMIN, "New Volume: the same\n");
    ok(ActionsWhy(ID_RESCAN, Disk, NULL) == 0, "Rescan has no reason\n");

    /* a disk that is unreadable for another reason keeps its old reason */
    Model = OneDiskModel(ERROR_NOT_READY);
    Disk = Model->Disks[0];
    DmViewSetModel(hView, Model);
    ok(ActionsWhy(ID_INIT_DISK, Disk, NULL) == IDS_WHY_DISK_STATE, "another error: the old reason\n");
    DestroyWindow(hFrame);
}

/* ---------------------------------------------------------------- the window goes away during an action */

typedef struct _GONE
{
    HWND hFrame;
    BOOL Destroy;
    BOOL Result;
    int Pumped;
} GONE;

/* An action that is slow: it lets messages through for a while, and the window of the view is destroyed in the middle of it
 * (the console closing, or the host taking the control down). */
static BOOL
SlowAction(HWND hOwner, PVOID Context)
{
    GONE *Gone = Context;
    DWORD Start;
    MSG Msg;

    if (Gone->Destroy)
        DestroyWindow(Gone->hFrame);
    for (Start = GetTickCount(); GetTickCount() - Start < 300; Sleep(10))
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            Gone->Pumped++;
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    return Gone->Result;
}

static VOID
Test_WindowGoneDuringAction(VOID)
{
    GONE Gone;
    HWND hFrame, hView;
    BOOL Ran;

    /* the window is destroyed while the action runs, and the action asks for a refresh when it ends */
    hFrame = MakeFrame();
    hView = DmViewCreate(hFrame, IDC_VIEW);
    ok(hView != NULL, "no view\n");
    if (hView == NULL)
        return;
    MoveWindow(hView, 0, 0, 640, 480, TRUE);
    DmViewSetModel(hView, OneDiskModel(ERROR_NOT_READY));
    Gone.hFrame = hFrame;
    Gone.Destroy = TRUE;
    Gone.Result = TRUE;
    Gone.Pumped = 0;
    Ran = DmViewRunTestAction(hView, SlowAction, &Gone);
    ok(Ran, "the action ran\n");
    ok(!IsWindow(hView) && !IsWindow(hFrame), "the window is gone\n");

    /* the same, the action asks for nothing after it */
    hFrame = MakeFrame();
    hView = DmViewCreate(hFrame, IDC_VIEW);
    DmViewSetModel(hView, OneDiskModel(ERROR_NOT_READY));
    Gone.hFrame = hFrame;
    Gone.Result = FALSE;
    ok(DmViewRunTestAction(hView, SlowAction, &Gone), "the second action ran\n");
    ok(!IsWindow(hView), "the window is gone again\n");

    /* nothing is left running: a view that stays works as before, and its own action can run */
    hFrame = MakeFrame();
    hView = DmViewCreate(hFrame, IDC_VIEW);
    DmViewSetModel(hView, OneDiskModel(ERROR_NOT_READY));
    Gone.hFrame = hFrame;
    Gone.Destroy = FALSE;
    Gone.Result = TRUE;
    ok(DmViewRunTestAction(hView, SlowAction, &Gone), "an action of a view that stays\n");
    ok(IsWindow(hView), "the view is still there\n");
    DestroyWindow(hFrame);
}

START_TEST(DiskView)
{
    HWND hFrame1, hFrame2, hView1, hView2;
    HWND hDisks1, hVols1, hGraph1, hDisks2, hVols2, hGraph2;
    ULONG Disks1, Vols1, Disks2, Vols2;
    DM_SELECTION Sel1, Sel2, Sel2Before;
    DM_PANE Top, Bottom;
    HMENU hMenu;
    BOOL Result1, Result2;
    WNDCLASSW Class;

    ok(DmUiInit(GetModuleHandleW(NULL)), "DmUiInit failed, %lu\n", GetLastError());
    ok(DmUiInit(GetModuleHandleW(NULL)), "DmUiInit a second time failed\n");
    Test_NeedsAdmin();
    Test_WindowGoneDuringAction();
    ok(GetClassInfoW(GetModuleHandleW(NULL), DMVIEW_CLASS, &Class), "the view class is not registered\n");

    hFrame1 = MakeFrame();
    hFrame2 = MakeFrame();
    ok(hFrame1 && hFrame2, "no frames\n");
    hView1 = MakeView(hFrame1);
    hView2 = MakeView(hFrame2);
    ok(hView1 != NULL && hView2 != NULL && hView1 != hView2, "views %p %p\n", hView1, hView2);
    if (!hView1 || !hView2)
        return;

    hDisks1 = GetDlgItem(hView1, IDC_DISKLIST);
    hVols1 = GetDlgItem(hView1, IDC_VOLLIST);
    hGraph1 = GetDlgItem(hView1, IDC_GRAPH);
    hDisks2 = GetDlgItem(hView2, IDC_DISKLIST);
    hVols2 = GetDlgItem(hView2, IDC_VOLLIST);
    hGraph2 = GetDlgItem(hView2, IDC_GRAPH);
    ok(hDisks1 && hVols1 && hGraph1 && hDisks2 && hVols2 && hGraph2, "a view has no list or no map\n");
    ok(hDisks1 != hDisks2 && hVols1 != hVols2 && hGraph1 != hGraph2, "the views share a child\n");

    DmViewGetCounts(hView1, &Disks1, &Vols1);
    DmViewGetCounts(hView2, &Disks2, &Vols2);
    ok(Disks1 == Disks2 && Vols1 == Vols2, "views list %lu/%lu and %lu/%lu\n", Disks1, Vols1, Disks2, Vols2);
    ok((ULONG)ListView_GetItemCount(hDisks1) == Disks1, "disk list of view 1 has %d items for %lu disks\n",
       ListView_GetItemCount(hDisks1), Disks1);
    ok((ULONG)ListView_GetItemCount(hVols2) == Vols2, "volume list of view 2 has %d items for %lu volumes\n",
       ListView_GetItemCount(hVols2), Vols2);
    if (Disks1 == 0 || Vols1 == 0)
    {
        skip("the machine shows no disk or no volume to select\n");
        goto Done;
    }

    /* no selection yet: nothing to act on in either view */
    hMenu = CreatePopupMenu();
    ok(!DmViewBuildMenu(hView1, hMenu, TRUE), "view 1 has a disk before anything is selected\n");
    ok(!DmViewBuildMenu(hView2, hMenu, TRUE), "view 2 has a disk before anything is selected\n");

    /* view 1 picks a disk, view 2 picks a volume */
    SelectItem(hDisks1, 0);
    SelectItem(hVols2, 0);
    ZeroMemory(&Sel1, sizeof(Sel1));
    ZeroMemory(&Sel2, sizeof(Sel2));
    GraphGetSelection(hGraph1, &Sel1);
    GraphGetSelection(hGraph2, &Sel2);
    ok(Sel1.Valid && !Sel1.HasRegion, "view 1 should show a disk: valid %d region %d\n", Sel1.Valid, Sel1.HasRegion);
    ok(Sel2.Valid && Sel2.HasRegion, "view 2 should show a volume: valid %d region %d\n", Sel2.Valid, Sel2.HasRegion);
    ok(ListView_GetItemState(hVols1, 0, LVIS_SELECTED) == 0, "view 1 shows the volume that only view 2 picked\n");
    ok(ListView_GetItemState(hDisks2, 0, LVIS_SELECTED) == 0, "view 2 shows the disk that only view 1 picked\n");
    ok(ListView_GetItemState(hDisks1, 0, LVIS_SELECTED) != 0, "view 1 lost its own disk\n");
    ok(ListView_GetItemState(hVols2, 0, LVIS_SELECTED) != 0, "view 2 lost its own volume\n");

    /* the menus and the actions resolve the selection of the view they belong to */
    Result1 = DmViewBuildMenu(hView1, hMenu, TRUE);
    Result2 = DmViewBuildMenu(hView2, hMenu, TRUE);
    ok(Result1 && Result2, "both views have something selected: %d %d\n", Result1, Result2);

    /* a change in one view's selection or panes does not reach the other */
    Sel2Before = Sel2;
    SelectItem(hDisks1, Disks1 - 1);
    DmViewChoosePane(hView1, TRUE, DM_PANE_HIDDEN);
    DmViewChoosePane(hView1, FALSE, DM_PANE_DISKLIST);
    GraphGetSelection(hGraph2, &Sel2);
    ok(SameSelection(&Sel2, &Sel2Before), "the selection of view 2 moved with view 1\n");
    DmViewGetPanes(hView1, &Top, &Bottom);
    ok(Top == DM_PANE_DISKLIST && Bottom == DM_PANE_HIDDEN, "view 1 panes %d %d\n", Top, Bottom);
    DmViewGetPanes(hView2, &Top, &Bottom);
    ok(Top == DM_PANE_VOLLIST && Bottom == DM_PANE_GRAPH, "view 2 panes changed to %d %d\n", Top, Bottom);

    /* destroying one view leaves the other working */
    DestroyWindow(hFrame1);
    ok(!IsWindow(hView1), "view 1 still exists\n");
    ok(IsWindow(hView2), "view 2 went away with view 1\n");
    GraphGetSelection(hGraph2, &Sel2);
    ok(SameSelection(&Sel2, &Sel2Before), "the selection of view 2 changed when view 1 was destroyed\n");
    DmViewRefresh(hView2);
    DmViewGetCounts(hView2, &Disks2, &Vols2);
    ok(Disks2 == Disks1 && Vols2 == Vols1, "view 2 lists %lu/%lu after a refresh\n", Disks2, Vols2);
    ok(DmViewBuildMenu(hView2, hMenu, TRUE), "view 2 lost its selection in the refresh\n");
    ok(ListView_GetItemState(hVols2, 0, LVIS_SELECTED) != 0, "view 2 lost its volume in the refresh\n");

    /* and a new view can be made next to the survivor */
    hFrame1 = MakeFrame();
    hView1 = MakeView(hFrame1);
    ok(hView1 != NULL, "no new view\n");
    DmViewGetCounts(hView1, &Disks1, &Vols1);
    ok(Disks1 == Disks2 && Vols1 == Vols2, "the new view lists %lu/%lu\n", Disks1, Vols1);
    ok(!DmViewBuildMenu(hView1, hMenu, TRUE), "the new view starts with a selection\n");
    DestroyMenu(hMenu);

Done:
    if (IsWindow(hFrame1))
        DestroyWindow(hFrame1);
    DestroyWindow(hFrame2);
    ok(!IsWindow(hView2), "view 2 outlives its frame\n");
}
