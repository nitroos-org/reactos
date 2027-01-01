#define STANDALONE
#include <apitest.h>

extern void func_AttachEvent(void);
extern void func_AttachmentExecute(void);
extern void func_CommandQueries(void);
extern void func_DownloadNames(void);
extern void func_FileDownload(void);
extern void func_StyleNames(void);
extern void func_GeckoControl(void);
extern void func_HtmlMoniker(void);
extern void func_HtmlStream(void);
extern void func_IexploreGecko(void);
extern void func_InternetShortcut(void);
extern void func_TagNumbers(void);
extern void func_MRUList(void);
extern void func_StyleSheetText(void);
extern void func_WinList(void);

const struct test winetest_testlist[] =
{
    { "AttachEvent", func_AttachEvent },
    { "AttachmentExecute", func_AttachmentExecute },
    { "CommandQueries", func_CommandQueries },
    { "DownloadNames", func_DownloadNames },
    { "FileDownload", func_FileDownload },
    { "StyleNames", func_StyleNames },
    { "GeckoControl", func_GeckoControl },
    { "HtmlMoniker", func_HtmlMoniker },
    { "HtmlStream", func_HtmlStream },
    { "IexploreGecko", func_IexploreGecko },
    { "InternetShortcut", func_InternetShortcut },
    { "TagNumbers", func_TagNumbers },
    { "MRUList", func_MRUList },
    { "StyleSheetText", func_StyleSheetText },
    { "WinList", func_WinList },
    { 0, 0 }
};
