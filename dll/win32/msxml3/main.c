/*
 *    MSXML Class Factory
 *
 * Copyright 2002 Lionel Ulmer
 * Copyright 2005 Mike McCormack
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#define COBJMACROS

#include <stdarg.h>
#include <libxml/parser.h>
#include <libxml/xmlerror.h>
#include <libxml/xmlsave.h>
#include <libxslt/pattern.h>
#include <libxslt/transform.h>
#include <libxslt/imports.h>
#include <libxslt/xsltutils.h>
#include <libxslt/variables.h>
#include <libxslt/xsltInternals.h>
#include <libxslt/documents.h>
#include <libxslt/extensions.h>
#include <libxslt/extra.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "ole2.h"
#include "rpcproxy.h"
#include "msxml.h"
#include "msxml2.h"
#include "msxml6.h"

#include "wine/debug.h"

#include "msxml_private.h"

HINSTANCE MSXML_hInstance = NULL;

WINE_DEFAULT_DEBUG_CHANNEL(msxml);

void wineXmlCallbackLog(char const* caller, xmlErrorLevel lvl, char const* msg, va_list ap)
{
    enum __wine_debug_class dbcl;
    char buff[200];
    const int max_size = ARRAY_SIZE(buff);
    int len;

    switch (lvl)
    {
        case XML_ERR_NONE:
            dbcl = __WINE_DBCL_TRACE;
            break;
        case XML_ERR_WARNING:
            dbcl = __WINE_DBCL_WARN;
            break;
        default:
            dbcl = __WINE_DBCL_ERR;
            break;
    }

    len = vsnprintf(buff, max_size, msg, ap);
    if (len == -1 || len >= max_size) buff[max_size-1] = 0;

    wine_dbg_log(dbcl, &__wine_dbch_msxml, caller, "%s", buff);
}

void wineXmlCallbackError(char const* caller, const xmlError* err)
{
    enum __wine_debug_class dbcl;

    switch (err->level)
    {
    case XML_ERR_NONE:    dbcl = __WINE_DBCL_TRACE; break;
    case XML_ERR_WARNING: dbcl = __WINE_DBCL_WARN; break;
    default:              dbcl = __WINE_DBCL_ERR; break;
    }

    wine_dbg_log(dbcl, &__wine_dbch_msxml, caller, "error code %d", err->code);
    if (err->message)
        wine_dbg_log(dbcl, &__wine_dbch_msxml, caller, ": %s", err->message);
    else
        wine_dbg_log(dbcl, &__wine_dbch_msxml, caller, "\n");
}

/* Support for loading xml files from a Wine Windows drive */
static int wineXmlMatchCallback (char const * filename)
{
    int nRet = 0;

    TRACE("%s\n", filename);

    /*
     * We will deal with loading XML files from the file system
     *   We only care about files that linux cannot find.
     *    e.g. C:,D: etc
     */
    if(isalpha(filename[0]) && filename[1] == ':')
        nRet = 1;

    return nRet;
}

static void *wineXmlOpenCallback (char const * filename)
{
    BSTR sFilename = bstr_from_xmlChar( (const xmlChar*)filename);
    HANDLE hFile;

    TRACE("%s\n", debugstr_w(sFilename));

    hFile = CreateFileW(sFilename, GENERIC_READ,FILE_SHARE_READ, NULL,
                       OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL, NULL);
    if(hFile == INVALID_HANDLE_VALUE) hFile = 0;
    SysFreeString(sFilename);
    return hFile;
}

static int wineXmlReadCallback(void * context, char * buffer, int len)
{
    DWORD dwBytesRead;

    TRACE("%p %s %d\n", context, buffer, len);

    if ((context == NULL) || (buffer == NULL))
        return(-1);

    if(!ReadFile( context, buffer,len, &dwBytesRead, NULL))
    {
        ERR("Failed to read file\n");
        return -1;
    }

    TRACE("Read %ld bytes.\n", dwBytesRead);

    return dwBytesRead;
}

static int wineXmlFileCloseCallback (void * context)
{
    return CloseHandle(context) ? 0 : -1;
}

static void init_libxslt(void)
{
    xsltInit();
    xsltSetLoaderFunc(xslt_doc_default_loader);
    xsltRegisterExtModuleFunction(
        (const xmlChar *)"node-set",
        (const xmlChar *)"urn:schemas-microsoft-com:xslt",
        xsltFunctionNodeSet);
}

#define CONVERT_SIZE 512

/* 0 if the text does not fit. Nothing is written then. */
static int convert_wide(int cp, DWORD flags, const WCHAR *text, int count, char *out, int size, BOOL *missing)
{
    if (count * 3 > size && WideCharToMultiByte(cp, flags, text, count, NULL, 0, NULL, missing) > size)
        return 0;
    return WideCharToMultiByte(cp, flags, text, count, out, size, NULL, missing);
}

/* The converters follow the rules of libxml2: *inlen and *outlen are set to what was read and
   written whatever the result is, only whole characters are read, and what does not fit into the
   output is left for the next call. */
static int to_utf8(int cp, unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    int in_max = in ? *inlen : 0, out_max = *outlen;
    int count, step, chars, len, single_end = 0;
    WCHAR buffer[CONVERT_SIZE];
    CPINFO info;
    BOOL dbcs;

    *inlen = *outlen = 0;
    if (!GetCPInfo(cp, &info)) return XML_ENC_ERR_INTERNAL;
    dbcs = info.MaxCharSize > 1;

    while (*inlen < in_max)
    {
        /* one character at a time where a block did not fit */
        int max = *inlen < single_end ? 1 : min(in_max - *inlen, CONVERT_SIZE);

        for (count = dbcs ? 0 : max; count < max; count += step)
        {
            step = IsDBCSLeadByteEx(cp, in[*inlen + count]) ? 2 : 1;
            if (count && count + step > max) break;
            if (*inlen + count + step > in_max)
            {
                /* The second byte is not there yet. If there is nothing else, it does not come. */
                if (*inlen) return *outlen;
                step = 1;
                if (count) break;
            }
        }

        if (!(chars = MultiByteToWideChar(cp, 0, (const char *)in + *inlen, count, buffer, CONVERT_SIZE)))
            return XML_ENC_ERR_INTERNAL;

        if ((len = convert_wide(CP_UTF8, 0, buffer, chars, (char *)out + *outlen, out_max - *outlen, NULL)))
        {
            *inlen += count;
            *outlen += len;
        }
        else if (*inlen < single_end || count == 1)
            return XML_ENC_ERR_SPACE;
        else
            single_end = *inlen + count;
    }

    return *outlen;
}

/* Number of bytes of the whole characters at the start of the text, up to max */
static int utf8_whole_chars(const unsigned char *in, int inlen, int max)
{
    int count = 0, step;

    while (count < inlen)
    {
        step = in[count] < 0xc0 ? 1 : in[count] < 0xe0 ? 2 : in[count] < 0xf0 ? 3 : 4;
        if (step > inlen - count || (count && count + step > max)) break;
        count += step;
    }

    return count;
}

/* A character that is not in the code page ends the conversion, libxml2 writes a reference for it.
   A similar character is not good enough, it can be one that has a meaning in the markup.
   In plain text there are no references, it gets the conversion of the system. */
static int from_utf8(int cp, BOOL text, unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    int in_max = in ? *inlen : 0, out_max = *outlen;
    int count, chars, len, single_end = 0;
    WCHAR buffer[CONVERT_SIZE];

    *inlen = *outlen = 0;

    while (*inlen < in_max)
    {
        BOOL single = *inlen < single_end, missing = FALSE;

        if (!(count = utf8_whole_chars(in + *inlen, in_max - *inlen, single ? 1 : CONVERT_SIZE)))
            break;

        if (!(chars = MultiByteToWideChar(CP_UTF8, 0, (const char *)in + *inlen, count, buffer, CONVERT_SIZE)))
            return XML_ENC_ERR_INTERNAL;

        len = convert_wide(cp, text ? 0 : WC_NO_BEST_FIT_CHARS, buffer, chars, (char *)out + *outlen,
                out_max - *outlen, text ? NULL : &missing);
        if (len && !missing)
        {
            *inlen += count;
            *outlen += len;
        }
        else if (single)
            return missing ? XML_ENC_ERR_INPUT : XML_ENC_ERR_SPACE;
        else
            single_end = *inlen + count;
    }

    return *outlen;
}

static int gbk_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(936, out, outlen, in, inlen);
}

static int utf8_to_gbk(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(936, FALSE, out, outlen, in, inlen);
}

static int iso8859_1_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(28591, out, outlen, in, inlen);
}

static int utf8_to_iso8859_1(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(28591, FALSE, out, outlen, in, inlen);
}

static int win1250_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(1250, out, outlen, in, inlen);
}

static int utf8_to_win1250(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(1250, FALSE, out, outlen, in, inlen);
}

static int win1251_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(1251, out, outlen, in, inlen);
}

static int utf8_to_win1251(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(1251, FALSE, out, outlen, in, inlen);
}

static int win1252_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(1252, out, outlen, in, inlen);
}

static int utf8_to_win1252(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(1252, FALSE, out, outlen, in, inlen);
}

static int win1253_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(1253, out, outlen, in, inlen);
}

static int utf8_to_win1253(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(1253, FALSE, out, outlen, in, inlen);
}
static int win1254_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(1254, out, outlen, in, inlen);
}

static int utf8_to_win1254(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(1254, FALSE, out, outlen, in, inlen);
}

static int win1255_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(1255, out, outlen, in, inlen);
}

static int utf8_to_win1255(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(1255, FALSE, out, outlen, in, inlen);
}

static int win1256_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(1256, out, outlen, in, inlen);
}

static int utf8_to_win1256(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(1256, FALSE, out, outlen, in, inlen);
}

static int win1257_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(1257, out, outlen, in, inlen);
}

static int utf8_to_win1257(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(1257, FALSE, out, outlen, in, inlen);
}

static int win1258_to_utf8(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return to_utf8(1258, out, outlen, in, inlen);
}

static int utf8_to_win1258(unsigned char *out, int *outlen, const unsigned char *in, int *inlen)
{
    return from_utf8(1258, FALSE, out, outlen, in, inlen);
}

#define TEXT_CONVERTER(name, cp) \
static int utf8_to_##name##_text(unsigned char *out, int *outlen, const unsigned char *in, int *inlen) \
{ \
    return from_utf8(cp, TRUE, out, outlen, in, inlen); \
}

TEXT_CONVERTER(gbk, 936)
TEXT_CONVERTER(iso8859_1, 28591)
TEXT_CONVERTER(win1250, 1250)
TEXT_CONVERTER(win1251, 1251)
TEXT_CONVERTER(win1252, 1252)
TEXT_CONVERTER(win1253, 1253)
TEXT_CONVERTER(win1254, 1254)
TEXT_CONVERTER(win1255, 1255)
TEXT_CONVERTER(win1256, 1256)
TEXT_CONVERTER(win1257, 1257)
TEXT_CONVERTER(win1258, 1258)

static struct
{
    const char *encoding;
    xmlCharEncodingInputFunc input;
    xmlCharEncodingOutputFunc output;
    xmlCharEncodingOutputFunc text_output;
    xmlCharEncodingHandlerPtr handler;
    xmlCharEncodingHandlerPtr text_handler;
} char_encoders[] =
{
    { "gbk",          gbk_to_utf8,       utf8_to_gbk,       utf8_to_gbk_text },
    { "iso8859-1",    iso8859_1_to_utf8, utf8_to_iso8859_1, utf8_to_iso8859_1_text },
    { "windows-1250", win1250_to_utf8,   utf8_to_win1250,   utf8_to_win1250_text },
    { "windows-1251", win1251_to_utf8,   utf8_to_win1251,   utf8_to_win1251_text },
    { "windows-1252", win1252_to_utf8,   utf8_to_win1252,   utf8_to_win1252_text },
    { "windows-1253", win1253_to_utf8,   utf8_to_win1253,   utf8_to_win1253_text },
    { "windows-1254", win1254_to_utf8,   utf8_to_win1254,   utf8_to_win1254_text },
    { "windows-1255", win1255_to_utf8,   utf8_to_win1255,   utf8_to_win1255_text },
    { "windows-1256", win1256_to_utf8,   utf8_to_win1256,   utf8_to_win1256_text },
    { "windows-1257", win1257_to_utf8,   utf8_to_win1257,   utf8_to_win1257_text },
    { "windows-1258", win1258_to_utf8,   utf8_to_win1258,   utf8_to_win1258_text }
};

static void init_char_encoders(void)
{
    int i;

    for (i = 0; i < ARRAY_SIZE(char_encoders); i++)
    {
        TRACE("Adding %s encoding handler\n", char_encoders[i].encoding);
        char_encoders[i].handler = xmlNewCharEncodingHandler(char_encoders[i].encoding,
                char_encoders[i].input, char_encoders[i].output);
    }

    /* libxml2 frees these with the others and finds the first one of a name */
    for (i = 0; i < ARRAY_SIZE(char_encoders); i++)
        char_encoders[i].text_handler = xmlNewCharEncodingHandler(char_encoders[i].encoding,
                char_encoders[i].input, char_encoders[i].text_output);
}

xmlCharEncodingHandlerPtr get_output_encoder(const char *encoding, BOOL text)
{
    int i;

    for (i = 0; text && i < ARRAY_SIZE(char_encoders); i++)
    {
        if (char_encoders[i].text_handler && !xmlStrcasecmp((const xmlChar *)encoding, (const xmlChar *)char_encoders[i].encoding))
            return char_encoders[i].text_handler;
    }

    return xmlFindCharEncodingHandler(encoding);
}

const CLSID* DOMDocument_version(MSXML_VERSION v)
{
    switch (v)
    {
    default:
    case MSXML_DEFAULT: return &CLSID_DOMDocument;
    case MSXML3: return &CLSID_DOMDocument30;
    case MSXML4: return &CLSID_DOMDocument40;
    case MSXML6: return &CLSID_DOMDocument60;
    }
}

BOOL WINAPI DllMain(HINSTANCE hInstDLL, DWORD fdwReason, LPVOID reserved)
{
    MSXML_hInstance = hInstDLL;

    switch(fdwReason)
    {
    case DLL_PROCESS_ATTACH:
        xmlInitParser();

        /* Set the default indent character to a single tab,
           for this thread and as default for new threads */
        xmlTreeIndentString = "\t";
        xmlThrDefTreeIndentString("\t");

         /* Register callbacks for loading XML files */
        if(xmlRegisterInputCallbacks(wineXmlMatchCallback, wineXmlOpenCallback,
                            wineXmlReadCallback, wineXmlFileCloseCallback) == -1)
            WARN("Failed to register callbacks\n");

        init_char_encoders();

        schemasInit();
        init_libxslt();
        DisableThreadLibraryCalls(hInstDLL);
        break;
    case DLL_PROCESS_DETACH:
        if (reserved) break;
        xsltCleanupGlobals();
        /* Restore default Callbacks */
        xmlCleanupInputCallbacks();
        xmlRegisterDefaultInputCallbacks();

        xmlCleanupParser();
        schemasCleanup();
        release_typelib();
        break;
    }
    return TRUE;
}
