#define STANDALONE
#include <apitest.h>

extern void func_AttachmentExecute(void);
extern void func_DownloadNames(void);
extern void func_FileDownload(void);
extern void func_GeckoControl(void);
extern void func_HtmlStream(void);
extern void func_IexploreGecko(void);
extern void func_InternetShortcut(void);
extern void func_MRUList(void);
extern void func_StyleSheetText(void);
extern void func_WinList(void);

const struct test winetest_testlist[] =
{
    { "AttachmentExecute", func_AttachmentExecute },
    { "DownloadNames", func_DownloadNames },
    { "FileDownload", func_FileDownload },
    { "GeckoControl", func_GeckoControl },
    { "HtmlStream", func_HtmlStream },
    { "IexploreGecko", func_IexploreGecko },
    { "InternetShortcut", func_InternetShortcut },
    { "MRUList", func_MRUList },
    { "StyleSheetText", func_StyleSheetText },
    { "WinList", func_WinList },
    { 0, 0 }
};
