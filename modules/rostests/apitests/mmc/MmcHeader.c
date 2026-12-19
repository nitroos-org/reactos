/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Checks the MMC declarations (mmc.h) as seen from C: interface ids, method order, constants
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected ids, constants and method orders below were typed in separately from the IDL, from the
 * public MMC reference documentation, so that a slip in either place shows up here.
 */

#include <apitest.h>
#include <stddef.h>
#include <objbase.h>
#include <mmc.h>

typedef struct
{
    const char *Name;
    const IID *Actual;
    IID Expected;
} IID_ROW;

static const IID_ROW g_IidRows[] =
{
    { "IComponentData", &IID_IComponentData, { 0x955ab28a, 0x5218, 0x11d0, { 0xa9, 0x85, 0x00, 0xc0, 0x4f, 0xd8, 0xd5, 0x65 } } },
    { "IComponent", &IID_IComponent, { 0x43136eb2, 0xd36c, 0x11cf, { 0xad, 0xbc, 0x00, 0xaa, 0x00, 0xa8, 0x00, 0x33 } } },
    { "IConsole", &IID_IConsole, { 0x43136eb1, 0xd36c, 0x11cf, { 0xad, 0xbc, 0x00, 0xaa, 0x00, 0xa8, 0x00, 0x33 } } },
    { "IConsole2", &IID_IConsole2, { 0x103d842a, 0xaa63, 0x11d1, { 0xa7, 0xe1, 0x00, 0xc0, 0x4f, 0xd8, 0xd5, 0x65 } } },
    { "IConsoleNameSpace", &IID_IConsoleNameSpace, { 0xbedeb620, 0xf24d, 0x11cf, { 0x8a, 0xfc, 0x00, 0xaa, 0x00, 0x3c, 0xa9, 0xf6 } } },
    { "IConsoleNameSpace2", &IID_IConsoleNameSpace2, { 0x255f18cc, 0x65db, 0x11d1, { 0xa7, 0xdc, 0x00, 0xc0, 0x4f, 0xd8, 0xd5, 0x65 } } },
    { "IHeaderCtrl", &IID_IHeaderCtrl, { 0x43136eb3, 0xd36c, 0x11cf, { 0xad, 0xbc, 0x00, 0xaa, 0x00, 0xa8, 0x00, 0x33 } } },
    { "IToolbar", &IID_IToolbar, { 0x43136eb9, 0xd36c, 0x11cf, { 0xad, 0xbc, 0x00, 0xaa, 0x00, 0xa8, 0x00, 0x33 } } },
    { "IImageList", &IID_IImageList, { 0x43136eb8, 0xd36c, 0x11cf, { 0xad, 0xbc, 0x00, 0xaa, 0x00, 0xa8, 0x00, 0x33 } } },
    { "IConsoleVerb", &IID_IConsoleVerb, { 0xe49f7a60, 0x74af, 0x11d0, { 0xa2, 0x86, 0x00, 0xc0, 0x4f, 0xd8, 0xfe, 0x93 } } },
    { "ISnapinAbout", &IID_ISnapinAbout, { 0x1245208c, 0xa151, 0x11d0, { 0xa7, 0xd7, 0x00, 0xc0, 0x4f, 0xd9, 0x09, 0xdd } } },
    { "IPropertySheetCallback", &IID_IPropertySheetCallback, { 0x85de64dd, 0xef21, 0x11cf, { 0xa2, 0x85, 0x00, 0xc0, 0x4f, 0xd8, 0xdb, 0xe6 } } },
    { "IPropertySheetProvider", &IID_IPropertySheetProvider, { 0x85de64de, 0xef21, 0x11cf, { 0xa2, 0x85, 0x00, 0xc0, 0x4f, 0xd8, 0xdb, 0xe6 } } },
    { "IExtendPropertySheet", &IID_IExtendPropertySheet, { 0x85de64dc, 0xef21, 0x11cf, { 0xa2, 0x85, 0x00, 0xc0, 0x4f, 0xd8, 0xdb, 0xe6 } } },
    { "IExtendPropertySheet2", &IID_IExtendPropertySheet2, { 0xb7a87232, 0x4a51, 0x11d1, { 0xa7, 0xea, 0x00, 0xc0, 0x4f, 0xd9, 0x09, 0xdd } } },
    { "IResultData", &IID_IResultData, { 0x31da5fa0, 0xe0eb, 0x11cf, { 0x9f, 0x21, 0x00, 0xaa, 0x00, 0x3c, 0xa9, 0xf6 } } },
    { "IResultData2", &IID_IResultData2, { 0x0f36e0eb, 0xa7f1, 0x4a81, { 0xbe, 0x5a, 0x92, 0x47, 0xf7, 0xde, 0x4b, 0x1b } } },
    { "IHeaderCtrl2", &IID_IHeaderCtrl2, { 0x9757abb8, 0x1b32, 0x11d1, { 0xa7, 0xce, 0x00, 0xc0, 0x4f, 0xd8, 0xd5, 0x65 } } },
    { "IConsole3", &IID_IConsole3, { 0x4f85efdb, 0xd0e1, 0x498c, { 0x8d, 0x4a, 0xd0, 0x10, 0xdf, 0xdd, 0x40, 0x4f } } },
    { "IComponentData2", &IID_IComponentData2, { 0xcca0f2d2, 0x82de, 0x41b5, { 0xbf, 0x47, 0x3b, 0x20, 0x76, 0x27, 0x3d, 0x5c } } },
    { "IComponent2", &IID_IComponent2, { 0x79a2d615, 0x4a10, 0x4ed4, { 0x8c, 0x65, 0x86, 0x33, 0xf9, 0x33, 0x50, 0x95 } } },
    { "IExtendContextMenu", &IID_IExtendContextMenu, { 0x4f3b7a4f, 0xcfac, 0x11cf, { 0xb8, 0xe3, 0x00, 0xc0, 0x4f, 0xd8, 0xd5, 0xb0 } } },
    { "IContextMenuCallback", &IID_IContextMenuCallback, { 0x43136eb7, 0xd36c, 0x11cf, { 0xad, 0xbc, 0x00, 0xaa, 0x00, 0xa8, 0x00, 0x33 } } },
    { "IContextMenuCallback2", &IID_IContextMenuCallback2, { 0xe178bc0e, 0x2ed0, 0x4b5e, { 0x80, 0x97, 0x42, 0xc9, 0x08, 0x7e, 0x8b, 0x33 } } },
    { "IContextMenuProvider", &IID_IContextMenuProvider, { 0x43136eb6, 0xd36c, 0x11cf, { 0xad, 0xbc, 0x00, 0xaa, 0x00, 0xa8, 0x00, 0x33 } } },
    { "IControlbar", &IID_IControlbar, { 0x69fb811e, 0x6c1c, 0x11d0, { 0xa2, 0xcb, 0x00, 0xc0, 0x4f, 0xd9, 0x09, 0xdd } } },
    { "IExtendControlbar", &IID_IExtendControlbar, { 0x49506520, 0x6f40, 0x11d0, { 0xa9, 0x8b, 0x00, 0xc0, 0x4f, 0xd8, 0xd5, 0x65 } } },
    { "IMenuButton", &IID_IMenuButton, { 0x951ed750, 0xd080, 0x11d0, { 0xb1, 0x97, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } } },
    { "IResultOwnerData", &IID_IResultOwnerData, { 0x9cb396d8, 0xea83, 0x11d0, { 0xae, 0xf1, 0x00, 0xc0, 0x4f, 0xb6, 0xdd, 0x2c } } },
    { "IResultDataCompare", &IID_IResultDataCompare, { 0xe8315a52, 0x7a1a, 0x11d0, { 0xa2, 0xd2, 0x00, 0xc0, 0x4f, 0xd9, 0x09, 0xdd } } },
    { "IResultDataCompareEx", &IID_IResultDataCompareEx, { 0x96933476, 0x0251, 0x11d3, { 0xae, 0xb0, 0x00, 0xc0, 0x4f, 0x8e, 0xcd, 0x78 } } },
    { "ISnapinHelp", &IID_ISnapinHelp, { 0xa6b15ace, 0xdf59, 0x11d0, { 0xa7, 0xdd, 0x00, 0xc0, 0x4f, 0xd9, 0x09, 0xdd } } },
    { "ISnapinHelp2", &IID_ISnapinHelp2, { 0x4861a010, 0x20f9, 0x11d2, { 0xa5, 0x10, 0x00, 0xc0, 0x4f, 0xb6, 0xdd, 0x2c } } },
    { "IDisplayHelp", &IID_IDisplayHelp, { 0xcc593830, 0xb926, 0x11d1, { 0x80, 0x63, 0x00, 0x00, 0xf8, 0x75, 0xa9, 0xce } } },
    { "IRequiredExtensions", &IID_IRequiredExtensions, { 0x72782d7a, 0xa4a0, 0x11d1, { 0xaf, 0x0f, 0x00, 0xc0, 0x4f, 0xb6, 0xdd, 0x2c } } },
    { "IStringTable", &IID_IStringTable, { 0xde40b7a4, 0x0f65, 0x11d2, { 0x8e, 0x25, 0x00, 0xc0, 0x4f, 0x8e, 0xcd, 0x78 } } },
    { "IColumnData", &IID_IColumnData, { 0x547c1354, 0x024d, 0x11d3, { 0xa7, 0x07, 0x00, 0xc0, 0x4f, 0x8e, 0xf4, 0xcb } } },
    { "IMessageView", &IID_IMessageView, { 0x80f94174, 0xfccc, 0x11d2, { 0xb9, 0x91, 0x00, 0xc0, 0x4f, 0x8e, 0xcd, 0x78 } } },
    { "IExtendTaskPad", &IID_IExtendTaskPad, { 0x8dee6511, 0x554d, 0x11d1, { 0x9f, 0xea, 0x00, 0x60, 0x08, 0x32, 0xdb, 0x4a } } },
    { "IEnumTASK", &IID_IEnumTASK, { 0x338698b1, 0x5a02, 0x11d1, { 0x9f, 0xec, 0x00, 0x60, 0x08, 0x32, 0xdb, 0x4a } } },
    { "IConsolePower", &IID_IConsolePower, { 0x1cfbdd0e, 0x62ca, 0x49ce, { 0xa3, 0xaf, 0xdb, 0xb2, 0xde, 0x61, 0xb0, 0x68 } } },
    { "IConsolePowerSink", &IID_IConsolePowerSink, { 0x3333759f, 0xfe4f, 0x4975, { 0xb1, 0x43, 0xfe, 0xc0, 0xa5, 0xdd, 0x6d, 0x65 } } },
    { "IExtendView", &IID_IExtendView, { 0x89995cee, 0xd2ed, 0x4c0e, { 0xae, 0x5e, 0xdf, 0x7e, 0x76, 0xf3, 0xfa, 0x53 } } },
    { "IViewExtensionCallback", &IID_IViewExtensionCallback, { 0x34dd928a, 0x7599, 0x41e5, { 0x9f, 0x5e, 0xd6, 0xbc, 0x30, 0x62, 0xc2, 0xda } } },
};

/*
 * Method order: a method added or moved in the middle changes the vtable layout and breaks every snap-in.
 * Each row names the first and the last method of the interface itself (not of its base) and the number of
 * vtable slots including IUnknown and the base interface.
 */
typedef struct
{
    const char *Name;
    size_t FirstOffset;
    size_t LastOffset;
    size_t Slots;
    size_t VtblSize;
} VTABLE_ROW;

#define VTABLE_ENTRY(i, first, last, slots) \
    { #i, offsetof(i##Vtbl, first), offsetof(i##Vtbl, last), slots, sizeof(i##Vtbl) }

static const VTABLE_ROW g_VtableRows[] =
{
    VTABLE_ENTRY(IComponentData, Initialize, CompareObjects, 10),
    VTABLE_ENTRY(IComponent, Initialize, CompareObjects, 10),
    VTABLE_ENTRY(IConsole, SetHeader, NewWindow, 14),
    VTABLE_ENTRY(IConsole2, Expand, SetStatusText, 17),
    VTABLE_ENTRY(IConsoleNameSpace, InsertItem, GetParentItem, 10),
    VTABLE_ENTRY(IConsoleNameSpace2, Expand, AddExtension, 12),
    VTABLE_ENTRY(IHeaderCtrl, InsertColumn, GetColumnWidth, 9),
    VTABLE_ENTRY(IToolbar, AddBitmap, SetButtonState, 9),
    VTABLE_ENTRY(IImageList, ImageListSetIcon, ImageListSetStrip, 5),
    VTABLE_ENTRY(IConsoleVerb, GetVerbState, GetDefaultVerb, 7),
    VTABLE_ENTRY(ISnapinAbout, GetSnapinDescription, GetStaticFolderImage, 8),
    VTABLE_ENTRY(IPropertySheetCallback, AddPage, RemovePage, 5),
    VTABLE_ENTRY(IPropertySheetProvider, CreatePropertySheet, Show, 8),
    VTABLE_ENTRY(IExtendPropertySheet, CreatePropertyPages, QueryPagesFor, 5),
    VTABLE_ENTRY(IExtendPropertySheet2, GetWatermarks, GetWatermarks, 6),
    VTABLE_ENTRY(IResultData, InsertItem, SetItemCount, 18),
    VTABLE_ENTRY(IResultData2, RenameResultItem, RenameResultItem, 19),
    VTABLE_ENTRY(IHeaderCtrl2, SetChangeTimeOut, GetColumnFilter, 12),
    VTABLE_ENTRY(IConsole3, RenameScopeItem, RenameScopeItem, 18),
    VTABLE_ENTRY(IComponentData2, QueryDispatch, QueryDispatch, 11),
    VTABLE_ENTRY(IComponent2, QueryDispatch, RestoreResultView, 13),
    VTABLE_ENTRY(IExtendContextMenu, AddMenuItems, Command, 5),
    VTABLE_ENTRY(IContextMenuCallback, AddItem, AddItem, 4),
    VTABLE_ENTRY(IContextMenuCallback2, AddItem, AddItem, 4),
    VTABLE_ENTRY(IContextMenuProvider, EmptyMenuList, ShowContextMenu, 8),
    VTABLE_ENTRY(IControlbar, Create, Detach, 6),
    VTABLE_ENTRY(IExtendControlbar, SetControlbar, ControlbarNotify, 5),
    VTABLE_ENTRY(IMenuButton, AddButton, SetButtonState, 6),
    VTABLE_ENTRY(IResultOwnerData, FindItem, SortItems, 6),
    VTABLE_ENTRY(IResultDataCompare, Compare, Compare, 4),
    VTABLE_ENTRY(IResultDataCompareEx, Compare, Compare, 4),
    VTABLE_ENTRY(ISnapinHelp, GetHelpTopic, GetHelpTopic, 4),
    VTABLE_ENTRY(ISnapinHelp2, GetLinkedTopics, GetLinkedTopics, 5),
    VTABLE_ENTRY(IDisplayHelp, ShowTopic, ShowTopic, 4),
    VTABLE_ENTRY(IRequiredExtensions, EnableAllExtensions, GetNextExtension, 6),
    VTABLE_ENTRY(IStringTable, AddString, Enumerate, 10),
    VTABLE_ENTRY(IColumnData, SetColumnConfigData, GetColumnSortData, 7),
    VTABLE_ENTRY(IMessageView, SetTitleText, Clear, 7),
    VTABLE_ENTRY(IExtendTaskPad, TaskNotify, GetListPadInfo, 9),
    VTABLE_ENTRY(IEnumTASK, Next, Clone, 7),
    VTABLE_ENTRY(IConsolePower, SetExecutionState, ResetIdleTimer, 5),
    VTABLE_ENTRY(IConsolePowerSink, OnPowerBroadcast, OnPowerBroadcast, 4),
    VTABLE_ENTRY(IExtendView, GetViews, GetViews, 4),
    VTABLE_ENTRY(IViewExtensionCallback, AddView, AddView, 4),
};

static void test_iids(void)
{
    size_t i;

    for (i = 0; i < ARRAYSIZE(g_IidRows); i++)
    {
        ok(IsEqualGUID(g_IidRows[i].Actual, &g_IidRows[i].Expected), "%s: wrong IID %s\n",
           g_IidRows[i].Name, wine_dbgstr_guid(g_IidRows[i].Actual));
    }
}

static void test_vtables(void)
{
    size_t i;

    for (i = 0; i < ARRAYSIZE(g_VtableRows); i++)
    {
        const VTABLE_ROW *Row = &g_VtableRows[i];

        ok(Row->VtblSize == Row->Slots * sizeof(void *), "%s: vtable has %lu bytes, expected %lu slots\n",
           Row->Name, (unsigned long)Row->VtblSize, (unsigned long)Row->Slots);
        ok(Row->LastOffset == (Row->Slots - 1) * sizeof(void *), "%s: last method at slot %lu, expected %lu\n",
           Row->Name, (unsigned long)(Row->LastOffset / sizeof(void *)), (unsigned long)(Row->Slots - 1));
        ok(Row->FirstOffset <= Row->LastOffset, "%s: first method after the last one\n", Row->Name);
    }
}

#define CHECK_VALUE(name, value) \
    ok((unsigned long)(name) == (unsigned long)(value), #name " is 0x%lx, expected 0x%lx\n", \
       (unsigned long)(name), (unsigned long)(value))

static void test_constants(void)
{
    /* The handle and cookie types carry a pointer, not a 32 bit value */
    ok(sizeof(MMC_COOKIE) == sizeof(void *), "MMC_COOKIE has %lu bytes\n", (unsigned long)sizeof(MMC_COOKIE));
    ok(sizeof(HSCOPEITEM) == sizeof(void *), "HSCOPEITEM has %lu bytes\n", (unsigned long)sizeof(HSCOPEITEM));
    ok(sizeof(HRESULTITEM) == sizeof(void *), "HRESULTITEM has %lu bytes\n", (unsigned long)sizeof(HRESULTITEM));

    /* Notifications */
    CHECK_VALUE(MMCN_ACTIVATE, 0x8001);
    CHECK_VALUE(MMCN_ADD_IMAGES, 0x8002);
    CHECK_VALUE(MMCN_CONTEXTMENU, 0x8006);
    CHECK_VALUE(MMCN_DBLCLICK, 0x8008);
    CHECK_VALUE(MMCN_EXPAND, 0x800B);
    CHECK_VALUE(MMCN_REFRESH, 0x8012);
    CHECK_VALUE(MMCN_REMOVE_CHILDREN, 0x8013);
    CHECK_VALUE(MMCN_SELECT, 0x8015);
    CHECK_VALUE(MMCN_SHOW, 0x8016);
    CHECK_VALUE(MMCN_VIEW_CHANGE, 0x8017);
    CHECK_VALUE(MMCN_INITOCX, 0x801A);
    CHECK_VALUE(MMCN_PRELOAD, 0x801F);
    CHECK_VALUE(MMCN_CANPASTE_OUTOFPROC, 0x8023);

    /* Verbs */
    CHECK_VALUE(MMC_VERB_OPEN, 0x8000);
    CHECK_VALUE(MMC_VERB_PROPERTIES, 0x8004);
    CHECK_VALUE(MMC_VERB_REFRESH, 0x8006);
    CHECK_VALUE(MMC_VERB_CUT, 0x8008);

    /* Menus */
    CHECK_VALUE(CCM_INSERTIONPOINTID_PRIMARY_TOP, 0xA0000000);
    CHECK_VALUE(CCM_INSERTIONPOINTID_PRIMARY_NEW, 0xA0000001);
    CHECK_VALUE(CCM_INSERTIONPOINTID_PRIMARY_TASK, 0xA0000002);
    CHECK_VALUE(CCM_INSERTIONPOINTID_PRIMARY_VIEW, 0xA0000003);
    CHECK_VALUE(CCM_INSERTIONPOINTID_PRIMARY_HELP, 0xA0000004);
    CHECK_VALUE(CCM_INSERTIONPOINTID_3RDPARTY_NEW, 0x90000001);
    CHECK_VALUE(CCM_INSERTIONPOINTID_3RDPARTY_TASK, 0x90000002);
    CHECK_VALUE(CCM_INSERTIONPOINTID_ROOT_MENU, 0x80000000);
    CHECK_VALUE(CCM_INSERTIONPOINTID_MASK_SPECIAL, 0xFFFF0000);
    CHECK_VALUE(CCM_INSERTIONPOINTID_MASK_FLAGINDEX, 0x1F);
    CHECK_VALUE(CCM_INSERTIONALLOWED_TOP, 1);
    CHECK_VALUE(CCM_INSERTIONALLOWED_NEW, 2);
    CHECK_VALUE(CCM_INSERTIONALLOWED_TASK, 4);
    CHECK_VALUE(CCM_INSERTIONALLOWED_VIEW, 8);
    CHECK_VALUE(CCM_SPECIAL_SEPARATOR, 1);
    CHECK_VALUE(CCM_SPECIAL_SUBMENU, 2);
    CHECK_VALUE(CCM_SPECIAL_DEFAULT_ITEM, 4);
    CHECK_VALUE(CCM_SPECIAL_INSERTION_POINT, 8);
    CHECK_VALUE(CCM_SPECIAL_TESTONLY, 16);
    CHECK_VALUE(CCM_COMMANDID_MASK_RESERVED, 0xFFFF0000);

    /* Result items and views */
    CHECK_VALUE(RDI_STR, 0x02);
    CHECK_VALUE(RDI_IMAGE, 0x04);
    CHECK_VALUE(RDI_STATE, 0x08);
    CHECK_VALUE(RDI_PARAM, 0x10);
    CHECK_VALUE(RDI_INDEX, 0x20);
    CHECK_VALUE(RDI_INDENT, 0x40);
    CHECK_VALUE(MMC_VIEW_TYPE_LIST, 0);
    CHECK_VALUE(MMC_VIEW_TYPE_HTML, 1);
    CHECK_VALUE(MMC_VIEW_TYPE_OCX, 2);
    CHECK_VALUE(MMC_VIEW_OPTIONS_NOLISTVIEWS, 1);
    CHECK_VALUE(MMC_VIEW_OPTIONS_MULTISELECT, 2);
    CHECK_VALUE(MMC_VIEW_OPTIONS_OWNERDATALIST, 4);
    CHECK_VALUE(MMC_VIEW_OPTIONS_FILTERED, 8);
    CHECK_VALUE(MMC_VIEW_OPTIONS_CREATENEW, 16);
    CHECK_VALUE(MMC_VIEW_OPTIONS_LEXICAL_SORT, 128);
    CHECK_VALUE(MMCLV_VIEWSTYLE_ICON, 0);
    CHECK_VALUE(MMCLV_VIEWSTYLE_REPORT, 1);
    CHECK_VALUE(MMCLV_VIEWSTYLE_SMALLICON, 2);
    CHECK_VALUE(MMCLV_VIEWSTYLE_LIST, 3);
    CHECK_VALUE(MMCLV_VIEWSTYLE_FILTERED, 4);
    CHECK_VALUE(MMC_NW_OPTION_NOSCOPEPANE, 1);
    CHECK_VALUE(MMC_NW_OPTION_NOPERSIST, 16);
    CHECK_VALUE(MMC_SINGLESEL, 1);
    CHECK_VALUE(MMC_ENSUREFOCUSVISIBLE, 8);
    CHECK_VALUE(RSI_DESCENDING, 1);
    CHECK_VALUE(RSI_NOSORTICON, 2);
    CHECK_VALUE(TOOLBAR, 0);
    CHECK_VALUE(MENUBUTTON, 1);
    CHECK_VALUE(COMBOBOXBAR, 2);
    CHECK_VALUE(MMC_SCOPE_ITEM_STATE_EXPANDEDONCE, 3);

    /* Special cookies and data objects */
    ok(MMC_MULTI_SELECT_COOKIE == (MMC_COOKIE)-2, "MMC_MULTI_SELECT_COOKIE\n");
    ok(MMC_WINDOW_COOKIE == (MMC_COOKIE)-3, "MMC_WINDOW_COOKIE\n");
    ok(IS_SPECIAL_COOKIE(MMC_MULTI_SELECT_COOKIE), "multi select cookie is special\n");
    ok(IS_SPECIAL_COOKIE(MMC_WINDOW_COOKIE), "window cookie is special\n");
    ok(!IS_SPECIAL_COOKIE(0), "cookie 0 (the static node) is not special\n");
    ok(!IS_SPECIAL_COOKIE(1), "cookie 1 is not special\n");
    ok(!IS_SPECIAL_COOKIE((MMC_COOKIE)-11), "cookie -11 is not special\n");
    ok(IS_SPECIAL_DATAOBJECT((LPDATAOBJECT)(LONG_PTR)-1), "data object -1 is special\n");
    ok(!IS_SPECIAL_DATAOBJECT((LPDATAOBJECT)(LONG_PTR)0x1000), "a pointer is not special\n");
}

static void test_clipboard_names(void)
{
    ok(!wcscmp(CCF_NODETYPE, L"CCF_NODETYPE"), "CCF_NODETYPE\n");
    ok(!wcscmp(CCF_SZNODETYPE, L"CCF_SZNODETYPE"), "CCF_SZNODETYPE\n");
    ok(!wcscmp(CCF_DISPLAY_NAME, L"CCF_DISPLAY_NAME"), "CCF_DISPLAY_NAME\n");
    ok(!wcscmp(CCF_SNAPIN_CLASSID, L"CCF_SNAPIN_CLASSID"), "CCF_SNAPIN_CLASSID\n");
}

static void test_structures(void)
{
    RESULT_VIEW_TYPE_INFO Info;

    /* The union members share their storage */
    Info.dwListOptions = 0x1234;
    ok(Info.dwHTMLOptions == 0x1234, "dwHTMLOptions overlaps dwListOptions\n");
    ok(Info.dwOCXOptions == 0x1234, "dwOCXOptions overlaps dwListOptions\n");
    ok(offsetof(RESULT_VIEW_TYPE_INFO, pstrURL) == offsetof(RESULT_VIEW_TYPE_INFO, pUnkControl),
       "pstrURL and pUnkControl overlap\n");
    ok(offsetof(RESULT_VIEW_TYPE_INFO, dwListOptions) > offsetof(RESULT_VIEW_TYPE_INFO, dwMiscOptions),
       "the union follows dwMiscOptions\n");

    ok(offsetof(CONTEXTMENUITEM, fSpecialFlags) == 2 * sizeof(void *) + 3 * sizeof(LONG),
       "CONTEXTMENUITEM layout\n");
    ok(sizeof(CONTEXTMENUITEM) == 2 * sizeof(void *) + 4 * sizeof(LONG),
       "CONTEXTMENUITEM has %lu bytes\n", (unsigned long)sizeof(CONTEXTMENUITEM));
    ok(offsetof(CONTEXTMENUITEM2, strLanguageIndependentName) >= offsetof(CONTEXTMENUITEM, fSpecialFlags) + sizeof(LONG),
       "CONTEXTMENUITEM2 extends CONTEXTMENUITEM\n");

    ok(offsetof(MMC_TASK, nCommandID) == offsetof(MMC_TASK, szActionURL), "task action union\n");
    ok(offsetof(MMC_TASK, nCommandID) == offsetof(MMC_TASK, szScript), "task action union\n");
}

START_TEST(MmcHeader)
{
    test_iids();
    test_vtables();
    test_constants();
    test_clipboard_names();
    test_structures();
}
