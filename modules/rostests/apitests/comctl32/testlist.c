#define STANDALONE
#include <apitest.h>

extern void func_buttonv6(void);
extern void func_combov6(void);
extern void func_DestroyNotifications(void);
extern void func_editv6(void);
extern void func_exports(void);
extern void func_ImageListApi(void);
extern void func_ImageListWriteEx(void);
extern void func_listviewlabel(void);
extern void func_listviewv6(void);
extern void func_propsheetv6(void);
extern void func_propsheet_title(void);
extern void func_statusbarsize(void);
extern void func_tabv6(void);
extern void func_treeviewcustomdraw(void);
extern void func_treeviewv6(void);
extern void func_toolbarv6(void);
extern void func_tooltipv6(void);
extern void func_comboinfov6(void);
extern void func_version(void);

const struct test winetest_testlist[] =
{
    { "buttonv6", func_buttonv6 },
    { "combov6", func_combov6 },
    { "DestroyNotifications", func_DestroyNotifications },
    { "editv6", func_editv6 },
    { "exports", func_exports },
    { "ImageListApi", func_ImageListApi },
    { "ImageListWriteEx", func_ImageListWriteEx },
    { "listviewlabel", func_listviewlabel },
    { "listviewv6", func_listviewv6 },
    { "propsheetv6", func_propsheetv6 },
    { "propsheet_title", func_propsheet_title },
    { "statusbarsize", func_statusbarsize },
    { "tabv6", func_tabv6 },
    { "treeviewcustomdraw", func_treeviewcustomdraw },
    { "treeviewv6", func_treeviewv6 },
    { "toolbarv6", func_toolbarv6 },
    { "tooltipv6", func_tooltipv6 },
    { "comboinfov6", func_comboinfov6 },
    { "version", func_version },
    { 0, 0 }
};
