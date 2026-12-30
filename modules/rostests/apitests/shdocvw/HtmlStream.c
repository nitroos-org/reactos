/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The HTML document reads UTF-16 text from a stream, with and without a byte order mark
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#define COBJMACROS
#include <ole2.h>
#include <mshtml.h>
#include <shlwapi.h>

/* Without the engine the document would ask to download one and wait for a click */
static BOOL IsEngineMissing(void)
{
    WCHAR szPath[MAX_PATH];

    if (!is_reactos())
        return FALSE;
    GetSystemDirectoryW(szPath, _countof(szPath));
    PathAppendW(szPath, L"gecko\\2.47.4\\wine_gecko\\VERSION");
    return GetFileAttributesW(szPath) == INVALID_FILE_ATTRIBUTES;
}

static BOOL WaitForDocument(IHTMLDocument2 *Doc)
{
    DWORD dwStart = GetTickCount();
    BOOL bComplete = FALSE;
    BSTR State;
    MSG msg;

    while (!bComplete && GetTickCount() - dwStart < 10000)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        State = NULL;
        if (IHTMLDocument2_get_readyState(Doc, &State) == S_OK && State)
            bComplete = !lstrcmpW(State, L"complete");
        SysFreeString(State);
        if (!bComplete)
            Sleep(20);
    }
    return bComplete;
}

/* bUtf16: the document says that its text is UTF-16 */
static void TestText(PCSTR pszName, const void *pvText, ULONG cbText, PCWSTR pszExpected, BOOL bUtf16, BOOL bTodoText)
{
    IPersistStreamInit *Persist = NULL;
    IHTMLDocument2 *Doc = NULL;
    IHTMLElement *Body = NULL;
    IStream *Stream = NULL;
    BSTR Text = NULL, Charset = NULL;
    HRESULT hr;

    hr = CoCreateInstance(&CLSID_HTMLDocument, NULL, CLSCTX_INPROC_SERVER, &IID_IHTMLDocument2, (void **)&Doc);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr != S_OK)
        return;
    hr = IHTMLDocument2_QueryInterface(Doc, &IID_IPersistStreamInit, (void **)&Persist);
    ok(hr == S_OK, "no IPersistStreamInit, 0x%lx\n", hr);
    Stream = SHCreateMemStream(pvText, cbText);
    ok(Stream != NULL, "SHCreateMemStream failed\n");
    if (Persist && Stream)
    {
        hr = IPersistStreamInit_Load(Persist, Stream);
        ok(hr == S_OK, "%s: Load returned 0x%lx\n", pszName, hr);
        ok(WaitForDocument(Doc), "%s: the document is not complete\n", pszName);

        hr = IHTMLDocument2_get_charset(Doc, &Charset);
        ok(hr == S_OK && Charset, "%s: get_charset returned 0x%lx\n", pszName, hr);
        if (Charset)
        {
            /* Windows calls it unicode, and unicodeFEFF when the high byte comes first */
            ok((!_wcsnicmp(Charset, L"unicode", 7) || !_wcsnicmp(Charset, L"utf-16", 6)) == bUtf16, "%s: charset %ls\n", pszName, Charset);
        }

        hr = IHTMLDocument2_get_body(Doc, &Body);
        ok(hr == S_OK && Body, "%s: get_body returned 0x%lx\n", pszName, hr);
        if (Body)
        {
            hr = IHTMLElement_get_innerText(Body, &Text);
            ok(hr == S_OK, "%s: get_innerText returned 0x%lx\n", pszName, hr);
            todo_if(bTodoText)
            ok(!lstrcmpW(Text ? Text : L"", pszExpected), "%s: the text is %s\n", pszName, wine_dbgstr_w(Text));
            IHTMLElement_Release(Body);
        }
    }
    SysFreeString(Text);
    SysFreeString(Charset);
    if (Stream)
        IStream_Release(Stream);
    if (Persist)
        IPersistStreamInit_Release(Persist);
    IHTMLDocument2_Release(Doc);
}

#define TEST(name, text, expected, utf16) TestText(name, text, sizeof(text) - sizeof(text[0]), expected, utf16, FALSE)

/* UTF-16 text with the high byte first */
static void TestSwapped(PCSTR pszName, PCWSTR pszText, PCWSTR pszExpected)
{
    WCHAR szSwapped[64];
    UINT i, cch = lstrlenW(pszText);

    for (i = 0; i < cch; i++)
        szSwapped[i] = MAKEWORD(HIBYTE(pszText[i]), LOBYTE(pszText[i]));
    TestText(pszName, szSwapped, cch * sizeof(WCHAR), pszExpected, TRUE, FALSE);
}

/* A Cyrillic word, and what its bytes are when each one is a character */
#define CYRILLIC L"\x0441\x043B\x043E\x0432\x043E"
#define CYRILLIC_ANSI L"A\x0004;\x0004>\x0004" L"2\x0004>\x0004"
static const WCHAR s_LongText[] = L"<b>" CYRILLIC CYRILLIC CYRILLIC CYRILLIC L"</b>";

START_TEST(HtmlStream)
{
    if (IsEngineMissing())
    {
        skip("No HTML engine\n");
        return;
    }
    OleInitialize(NULL);

    TEST("UTF-16, empty body", L"<BODY></BODY>", L"", TRUE);
    TEST("UTF-16, word", L"<BODY><b>word</b> \x017E</BODY>", L"word \x017E", TRUE);
    TEST("UTF-16, whole page", L"<HTML><HEAD></HEAD><BODY><b>word</b></BODY></HTML>", L"word", TRUE);
    TEST("UTF-16, no tag", L"plain words", L"plain words", TRUE);
    TEST("UTF-16 with a mark, empty body", L"\xFEFF<BODY></BODY>", L"", TRUE);
    TEST("UTF-16 with a mark, word", L"\xFEFF<BODY><b>word</b> \x017E</BODY>", L"word \x017E", TRUE);
    TEST("UTF-8 with a mark, word", "\xEF\xBB\xBF<BODY><b>word</b> \xC5\xBE</BODY>", L"word \x017E", FALSE);
    TEST("ANSI, word", "<BODY><b>word</b></BODY>", L"word", FALSE);

    /* The first character does not matter */
    TEST("UTF-16, capital letter", L"Word", L"Word", TRUE);
    TEST("UTF-16, short tag", L"<b>word</b>", L"word", TRUE);
    TEST("UTF-16, digit", L"1 word", L"1 word", TRUE);
    TEST("UTF-16, space", L" word", L"word", TRUE);
    TEST("UTF-16, line end", L"\r\nword", L"word", TRUE);
    TEST("UTF-16, quotation mark", L"\"word\"", L"\"word\"", TRUE);
    TEST("UTF-16, ampersand", L"&amp; word", L"& word", TRUE);
    TEST("UTF-16, U+00E9", L"\x00E9 word", L"\x00E9 word", TRUE);
    TEST("UTF-16, U+017E", L"\x017E word", L"\x017E word", TRUE);
    TEST("UTF-16, one letter", L"w", L"w", TRUE);
    TestSwapped("UTF-16 high byte first, word", L"word", L"word");
    TestSwapped("UTF-16 high byte first, tag", L"<b>word</b>", L"word");

    /* UTF-16 when more than half of the characters have a zero byte */
    TEST("2 Latin, 1 other", L"wo\x017E", L"wo\x017E", TRUE);
    TEST("3 Latin, 1 other", L"wor\x017E", L"wor\x017E", TRUE);
    TEST("4 Latin, 1 other", L"word\x017E", L"word\x017E", TRUE);
    TEST("Cyrillic word in a tag", L"<b>\x0441\x043B\x043E\x0432\x043E</b>", L"\x0441\x043B\x043E\x0432\x043E", TRUE);
    TEST("ideographs in a tag", L"<b>\x4E2D\x6587</b>", L"\x4E2D\x6587", TRUE);
    TEST("UTF-16 with one byte too many", "w\0o\0r\0d\0w", L"word", TRUE);

    /* Half of them or fewer */
    TEST("1 Latin, 1 other", L"w\x017E", L"w~\x0001", FALSE);
    TEST("1 other, 1 Latin", L"\x017Ew", L"~\x0001w", FALSE);
    TEST("1 Latin, 2 other", L"w\x017E\x017E", L"w~\x0001~\x0001", FALSE);
    TEST("1 other", L"\x017E", L"~\x0001", FALSE);
    TEST("4 other", L"\x017E\x017E\x017E\x017E", L"~\x0001~\x0001~\x0001~\x0001", FALSE);
    TEST("Cyrillic word", CYRILLIC, CYRILLIC_ANSI, FALSE);
    TEST("Cyrillic words with a space", CYRILLIC L" " CYRILLIC, CYRILLIC_ANSI L" " CYRILLIC_ANSI, FALSE);
    TEST("two ideographs", L"\x4E2D\x6587", L"-N\x2021" L"e", FALSE);
    /* The zero bytes in the tag hide it here */
    TestText("tag, long Cyrillic text", s_LongText, sizeof(s_LongText) - sizeof(WCHAR),
             CYRILLIC_ANSI CYRILLIC_ANSI CYRILLIC_ANSI CYRILLIC_ANSI, FALSE, is_reactos());

    /* One byte for a character */
    TEST("ANSI, short word", "word", L"word", FALSE);
    TEST("ANSI, one letter", "w", L"w", FALSE);
    TEST("ANSI, a zero at the second place", "w\0ord word word", L"word word word", FALSE);
    TEST("ANSI, a zero at the fourth place", "wor\0d word word", L"word word word", FALSE);
    TEST("UTF-16 letter, then ANSI", "w\0o\0rd word word word", L"word word word word", FALSE);
    TEST("empty stream", "", L"", FALSE);

    OleUninitialize();
}
