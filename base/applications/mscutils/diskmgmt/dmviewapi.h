/*
 * PROJECT:     Disk Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The programming interface of the Disk Management view, for C and C++ callers
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A DiskMgmtView window owns everything it shows: the model, the rows, the selection, the choice of panes and the
 * splitter. Any number of views can live in one process; every function below takes the window of the view it
 * acts on and uses only that view's selection.
 */

#ifndef _DMVIEWAPI_H_
#define _DMVIEWAPI_H_

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <commctrl.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DMVIEW_CLASS    L"DiskMgmtView"

typedef enum _DM_PANE
{
    DM_PANE_DISKLIST = 0,
    DM_PANE_VOLLIST,
    DM_PANE_GRAPH,
    DM_PANE_HIDDEN
} DM_PANE;

/* Notifications a view sends to its parent window with WM_NOTIFY (hwndFrom is the view). */
#define DMN_SELCHANGED  1000    /* the selection or the set of rows changed */
#define DMN_COUNTS      1001    /* the number of disks or volumes changed */
#define DMN_STATUSTEXT  1002    /* NMDMSTATUS: a menu item of the view is highlighted */

typedef struct _NMDMSTATUS
{
    NMHDR hdr;
    PCWSTR Text;                /* NULL: show the counts again */
} NMDMSTATUS;

/* Once per module, before the first view is created: common controls, fonts and window classes. */
BOOL DmUiInit(HINSTANCE hInstance);

/* For a module that can be unloaded, when it is: no view may exist any more. */
VOID DmUiShutdown(VOID);

HWND DmViewCreate(HWND hParent, UINT Id);

/* collect the disks again; deferred while an action of any view of the process is running */
VOID DmViewRefresh(HWND hView);
BOOL DmViewRunAction(HWND hView, UINT Id);             /* ID_RESCAN or an ID in ID_ACT_FIRST..ID_ACT_LAST */
BOOL DmViewCanProperties(HWND hView);

/* For the tests: runs Func as an action of the view, in the same envelope as the actions of the menus (one action per process,
 * the view's state kept until it ends, a refresh afterwards when Func returns TRUE), to see what happens when the window goes
 * away during an action. Only the tests call it. It is part of the view library, so it is also in the programs that
 * link that library (not exported, not called there). */
typedef BOOL (*DM_TEST_ACTION)(HWND hOwner, PVOID Context);
BOOL DmViewRunTestAction(HWND hView, DM_TEST_ACTION Func, PVOID Context);
VOID DmViewShowProperties(HWND hView);
VOID DmViewPromptInitialize(HWND hView);               /* offers to initialize the disks that have no table */
VOID DmViewStart(HWND hView);                          /* the same, later, from the message loop of the view's thread */

VOID DmViewSetPanes(HWND hView, DM_PANE Top, DM_PANE Bottom);
VOID DmViewGetPanes(HWND hView, DM_PANE *Top, DM_PANE *Bottom);
VOID DmViewChoosePane(HWND hView, BOOL Bottom, DM_PANE Pane);   /* the other pane gives way if it showed Pane */

/* Appends the actions that fit the selected disk or volume; FALSE when nothing is selected. */
BOOL DmViewBuildMenu(HWND hView, HMENU hMenu, BOOL Context);
VOID DmViewMenuSelect(HWND hView, WPARAM wParam, LPARAM lParam);   /* the frame's WM_MENUSELECT */
VOID DmViewGetCounts(HWND hView, ULONG *Disks, ULONG *Volumes);
VOID DmViewCycleFocus(HWND hView, BOOL Backwards);

#ifdef __cplusplus
}
#endif

#endif /* _DMVIEWAPI_H_ */
