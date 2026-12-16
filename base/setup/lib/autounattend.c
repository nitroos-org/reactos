/*
 * PROJECT:     ReactOS Setup Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A subset of Windows' autounattend.xml, translated into the text of an unattend.inf
 *
 * The element and attribute names are those of Microsoft's public "Unattended Windows Setup Reference"
 * (the components Microsoft-Windows-Setup, Microsoft-Windows-Shell-Setup, Microsoft-Windows-International-Core,
 * Microsoft-Windows-International-Core-WinPE, Microsoft-Windows-TCPIP and Microsoft-Windows-DNS-Client);
 * the language tags are mapped to the language ids of the public LCID table.
 *
 * The file is read by a small strict XML reader (the text-mode stage has no XML library), bounded in size,
 * depth, number of elements and length of names and values; no DTD, no external entity, no entity but the
 * five predefined ones and numeric character references.  A file that is not well formed, or that exceeds
 * a bound, is refused as a whole with a message: nothing of it is applied.  A well formed file is mapped
 * onto the answer text the unattended engine already reads; every element the mapping does not use is
 * named in the setup log (one line each), a value that cannot be used is logged and the engine's default
 * stays.  A password is never written to the log.
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"
#include "setuplib.h"

#define NDEBUG
#include <debug.h>

/* BOUNDS *******************************************************************/

#define AU_MAX_FILE         (1024 * 1024)
#define AU_MAX_NODES        4096
#define AU_MAX_DEPTH        32
#define AU_MAX_ATTRS        12
#define AU_MAX_NAME         128
#define AU_MAX_ATTR_VALUE   1024
#define AU_MAX_TEXT         4096
#define AU_MAX_OUTPUT       (256 * 1024)
#define AU_MAX_KV           64
#define AU_MAX_COMMANDS     64
#define AU_MAX_IGNORED_LOG  250
#define AU_VALUE_SIZE       300

/* DOCUMENT *****************************************************************/

typedef struct _AU_ATTR
{
    PCHAR Raw;      /* the name as written (with its prefix) */
    PCHAR Name;     /* local name */
    PCHAR Value;
} AU_ATTR;

typedef struct _AU_NODE
{
    PCHAR Name;     /* local name (the namespace prefix is dropped) */
    PCHAR Text;     /* text content, trimmed, NUL-terminated ("" if none) */
    LONG Parent;
    LONG FirstChild;
    LONG LastChild;
    LONG NextSibling;
    USHORT Depth;
    USHORT NAttrs;
    BOOLEAN Used;
    AU_ATTR Attr[AU_MAX_ATTRS];
} AU_NODE;

typedef struct _AU_DOC
{
    AU_NODE *Node;
    ULONG NodeCount;
    PCHAR Pool;
    ULONG PoolUsed;
    ULONG PoolSize;
    PCHAR Src;          /* validated UTF-8 text */
    ULONG SrcSize;
    PSTR Error;
    ULONG ErrorChars;
    BOOLEAN Failed;
    BOOLEAN Utf16;
} AU_DOC;

static VOID
AuFail(AU_DOC *Doc, ULONG Offset, PCSTR Text)
{
    if (Doc->Failed)
        return;
    Doc->Failed = TRUE;
    RtlStringCchPrintfA(Doc->Error, Doc->ErrorChars, "%s (byte %lu)", Text, Offset);
}

static PCHAR
AuPoolAlloc(AU_DOC *Doc, ULONG Size)
{
    PCHAR P;

    if (Size > Doc->PoolSize - Doc->PoolUsed)
        return NULL;
    P = Doc->Pool + Doc->PoolUsed;
    Doc->PoolUsed += Size;
    return P;
}

static BOOLEAN
AuIsNameStart(UCHAR c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == ':';
}

static BOOLEAN
AuIsNameChar(UCHAR c)
{
    return AuIsNameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

static BOOLEAN
AuIsSpace(UCHAR c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* INPUT: encoding ***********************************************************/

/*
 * Turns the file into validated UTF-8.  UTF-8 (with or without a byte order mark) and UTF-16 with a byte order
 * mark are accepted; any other encoding is refused.  Control characters other than tab, line feed and carriage
 * return, and the non-characters U+FFFE and U+FFFF, are refused.
 */
static PCHAR
AuToUtf8(AU_DOC *Doc, const UCHAR *In, ULONG Size, PULONG OutSize)
{
    PCHAR Out;
    ULONG i = 0, o = 0;
    BOOLEAN Utf16 = FALSE, Big = FALSE;

    if (Size >= 3 && In[0] == 0xEF && In[1] == 0xBB && In[2] == 0xBF)
        i = 3;
    else if (Size >= 2 && In[0] == 0xFF && In[1] == 0xFE)
        Utf16 = TRUE, i = 2;
    else if (Size >= 2 && In[0] == 0xFE && In[1] == 0xFF)
        Utf16 = TRUE, Big = TRUE, i = 2;
    else if (Size >= 4 && ((In[0] == '<' && In[1] == 0) || (In[0] == 0 && In[1] == '<')))
    {
        AuFail(Doc, 0, "UTF-16 text without a byte order mark (use UTF-8)");
        return NULL;
    }

    Out = RtlAllocateHeap(RtlGetProcessHeap(), 0, (SIZE_T)Size * 2 + 8);
    if (!Out)
    {
        AuFail(Doc, 0, "out of memory");
        return NULL;
    }

    while (i < Size)
    {
        ULONG Ch, Start = i;

        if (Utf16)
        {
            ULONG u, u2;

            if (i + 2 > Size)
            {
                AuFail(Doc, Start, "truncated UTF-16 text");
                goto Fail;
            }
            u = Big ? (In[i] << 8) | In[i + 1] : In[i] | (In[i + 1] << 8);
            i += 2;
            if (u >= 0xD800 && u <= 0xDBFF)
            {
                if (i + 2 > Size)
                {
                    AuFail(Doc, Start, "truncated UTF-16 surrogate pair");
                    goto Fail;
                }
                u2 = Big ? (In[i] << 8) | In[i + 1] : In[i] | (In[i + 1] << 8);
                i += 2;
                if (u2 < 0xDC00 || u2 > 0xDFFF)
                {
                    AuFail(Doc, Start, "invalid UTF-16 surrogate pair");
                    goto Fail;
                }
                Ch = 0x10000 + ((u - 0xD800) << 10) + (u2 - 0xDC00);
            }
            else if (u >= 0xDC00 && u <= 0xDFFF)
            {
                AuFail(Doc, Start, "invalid UTF-16 surrogate");
                goto Fail;
            }
            else
                Ch = u;
        }
        else
        {
            UCHAR c = In[i];
            ULONG Extra, Min;

            if (c < 0x80)
                Ch = c, Extra = 0, Min = 0;
            else if (c >= 0xC2 && c <= 0xDF)
                Ch = c & 0x1F, Extra = 1, Min = 0x80;
            else if (c >= 0xE0 && c <= 0xEF)
                Ch = c & 0x0F, Extra = 2, Min = 0x800;
            else if (c >= 0xF0 && c <= 0xF4)
                Ch = c & 0x07, Extra = 3, Min = 0x10000;
            else
            {
                AuFail(Doc, Start, "invalid UTF-8 (another encoding?)");
                goto Fail;
            }
            if (i + 1 + Extra > Size)
            {
                AuFail(Doc, Start, "invalid UTF-8 (truncated character)");
                goto Fail;
            }
            for (ULONG k = 1; k <= Extra; ++k)
            {
                if ((In[i + k] & 0xC0) != 0x80)
                {
                    AuFail(Doc, Start, "invalid UTF-8 (another encoding?)");
                    goto Fail;
                }
                Ch = (Ch << 6) | (In[i + k] & 0x3F);
            }
            if (Ch < Min || Ch > 0x10FFFF || (Ch >= 0xD800 && Ch <= 0xDFFF))
            {
                AuFail(Doc, Start, "invalid UTF-8 (overlong or invalid character)");
                goto Fail;
            }
            i += 1 + Extra;
        }

        if ((Ch < 0x20 && Ch != 9 && Ch != 10 && Ch != 13) || Ch == 0xFFFE || Ch == 0xFFFF)
        {
            AuFail(Doc, Start, "a control character in the text");
            goto Fail;
        }

        if (Ch < 0x80)
            Out[o++] = (CHAR)Ch;
        else if (Ch < 0x800)
        {
            Out[o++] = (CHAR)(0xC0 | (Ch >> 6));
            Out[o++] = (CHAR)(0x80 | (Ch & 0x3F));
        }
        else if (Ch < 0x10000)
        {
            Out[o++] = (CHAR)(0xE0 | (Ch >> 12));
            Out[o++] = (CHAR)(0x80 | ((Ch >> 6) & 0x3F));
            Out[o++] = (CHAR)(0x80 | (Ch & 0x3F));
        }
        else
        {
            Out[o++] = (CHAR)(0xF0 | (Ch >> 18));
            Out[o++] = (CHAR)(0x80 | ((Ch >> 12) & 0x3F));
            Out[o++] = (CHAR)(0x80 | ((Ch >> 6) & 0x3F));
            Out[o++] = (CHAR)(0x80 | (Ch & 0x3F));
        }
    }
    Out[o] = 0;
    *OutSize = o;
    return Out;

Fail:
    RtlSecureZeroMemory(Out, (SIZE_T)Size * 2 + 8);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Out);
    return NULL;
}

/* PARSER ********************************************************************/

/* Decodes the five predefined entities and numeric character references of Src[0..Len) into Dst; returns the length or -1 */
static LONG
AuDecode(AU_DOC *Doc, PCHAR Dst, const CHAR *Src, ULONG Len, ULONG Offset, ULONG Max)
{
    ULONG i = 0, o = 0;

    while (i < Len)
    {
        CHAR c = Src[i];

        if (c != '&')
        {
            if (o >= Max)
            {
                AuFail(Doc, Offset + i, "a value longer than the bound (4096/1024)");
                return -1;
            }
            Dst[o++] = c;
            ++i;
            continue;
        }
        {
            ULONG j = i + 1, Code = 0;
            BOOLEAN Ok = FALSE;

            if (j < Len && Src[j] == '#')
            {
                BOOLEAN Hex = FALSE;
                ULONG Digits = 0;

                ++j;
                if (j < Len && Src[j] == 'x')
                    Hex = TRUE, ++j;
                while (j < Len && Src[j] != ';' && Digits < 8)
                {
                    CHAR d = Src[j];
                    ULONG v;

                    if (d >= '0' && d <= '9') v = d - '0';
                    else if (Hex && d >= 'a' && d <= 'f') v = d - 'a' + 10;
                    else if (Hex && d >= 'A' && d <= 'F') v = d - 'A' + 10;
                    else break;
                    Code = Code * (Hex ? 16 : 10) + v;
                    ++j, ++Digits;
                }
                if (Digits && j < Len && Src[j] == ';' &&
                    (Code == 9 || Code == 10 || Code == 13 || (Code >= 0x20 && Code <= 0xD7FF) ||
                     (Code >= 0xE000 && Code <= 0xFFFD) || (Code >= 0x10000 && Code <= 0x10FFFF)))
                    Ok = TRUE;
                if (!Ok)
                {
                    AuFail(Doc, Offset + i, "an invalid character reference");
                    return -1;
                }
                ++j;
            }
            else
            {
                static const struct { PCSTR Name; CHAR Ch; } Ents[] =
                    { {"lt;", '<'}, {"gt;", '>'}, {"amp;", '&'}, {"quot;", '"'}, {"apos;", '\''} };

                for (ULONG k = 0; k < RTL_NUMBER_OF(Ents); ++k)
                {
                    ULONG n = (ULONG)strlen(Ents[k].Name);
                    if (j + n <= Len && !strncmp(Src + j, Ents[k].Name, n))
                    {
                        Code = (UCHAR)Ents[k].Ch;
                        j += n;
                        Ok = TRUE;
                        break;
                    }
                }
                if (!Ok)
                {
                    AuFail(Doc, Offset + i, "an entity other than &lt; &gt; &amp; &quot; &apos;");
                    return -1;
                }
            }
            /* store Code as UTF-8 */
            if (o + 4 > Max)
            {
                AuFail(Doc, Offset + i, "a value longer than the bound (4096/1024)");
                return -1;
            }
            if (Code < 0x80)
                Dst[o++] = (CHAR)Code;
            else if (Code < 0x800)
            {
                Dst[o++] = (CHAR)(0xC0 | (Code >> 6));
                Dst[o++] = (CHAR)(0x80 | (Code & 0x3F));
            }
            else if (Code < 0x10000)
            {
                Dst[o++] = (CHAR)(0xE0 | (Code >> 12));
                Dst[o++] = (CHAR)(0x80 | ((Code >> 6) & 0x3F));
                Dst[o++] = (CHAR)(0x80 | (Code & 0x3F));
            }
            else
            {
                Dst[o++] = (CHAR)(0xF0 | (Code >> 18));
                Dst[o++] = (CHAR)(0x80 | ((Code >> 12) & 0x3F));
                Dst[o++] = (CHAR)(0x80 | ((Code >> 6) & 0x3F));
                Dst[o++] = (CHAR)(0x80 | (Code & 0x3F));
            }
            i = j;
        }
    }
    return (LONG)o;
}

/* the local part of a qualified name */
static PCHAR
AuLocalName(PCHAR Name)
{
    PCHAR Colon = strrchr(Name, ':');
    return Colon ? Colon + 1 : Name;
}

static LONG
AuNewNode(AU_DOC *Doc, LONG Parent, USHORT Depth, ULONG Offset)
{
    AU_NODE *N;

    if (Doc->NodeCount >= AU_MAX_NODES)
    {
        AuFail(Doc, Offset, "more than 4096 elements");
        return -1;
    }
    N = &Doc->Node[Doc->NodeCount];
    RtlZeroMemory(N, sizeof(*N));
    N->Parent = Parent;
    N->FirstChild = N->LastChild = N->NextSibling = -1;
    N->Depth = Depth;
    N->Text = "";
    if (Parent >= 0)
    {
        AU_NODE *P = &Doc->Node[Parent];
        if (P->LastChild >= 0)
            Doc->Node[P->LastChild].NextSibling = (LONG)Doc->NodeCount;
        else
            P->FirstChild = (LONG)Doc->NodeCount;
        P->LastChild = (LONG)Doc->NodeCount;
    }
    return (LONG)Doc->NodeCount++;
}


/* Skips whitespace, comments and processing instructions; refuses a DTD. Returns FALSE (and an error) on a malformed one. */
static BOOLEAN
AuSkipMisc(AU_DOC *Doc, ULONG *Pos, BOOLEAN AllowDecl)
{
    const CHAR *S = Doc->Src;
    ULONG End = Doc->SrcSize, p = *Pos;

    for (;;)
    {
        while (p < End && AuIsSpace((UCHAR)S[p]))
            ++p;
        if (p + 3 < End && !strncmp(S + p, "<!--", 4))
        {
            ULONG q = p + 4;
            while (q + 2 < End && strncmp(S + q, "-->", 3))
                ++q;
            if (q + 2 >= End)
            {
                AuFail(Doc, p, "an unterminated comment");
                return FALSE;
            }
            p = q + 3;
            continue;
        }
        if (p + 1 < End && S[p] == '<' && S[p + 1] == '?')
        {
            ULONG q = p + 2;
            BOOLEAN IsDecl = (p + 5 < End && !strncmp(S + p, "<?xml", 5) && (AuIsSpace((UCHAR)S[p + 5]) || S[p + 5] == '?'));

            while (q + 1 < End && !(S[q] == '?' && S[q + 1] == '>'))
                ++q;
            if (q + 1 >= End)
            {
                AuFail(Doc, p, "an unterminated processing instruction");
                return FALSE;
            }
            if (IsDecl)
            {
                ULONG k;

                if (!AllowDecl || p != 0)
                {
                    AuFail(Doc, p, "an XML declaration that is not at the start of the file");
                    return FALSE;
                }
                /* encoding="..." */
                for (k = p; k + 8 < q; ++k)
                {
                    if (!_strnicmp(S + k, "encoding", 8))
                    {
                        ULONG a = k + 8, b;

                        while (a < q && (AuIsSpace((UCHAR)S[a]) || S[a] == '='))
                            ++a;
                        if (a < q && (S[a] == '"' || S[a] == '\''))
                        {
                            CHAR Quote = S[a++];
                            b = a;
                            while (b < q && S[b] != Quote)
                                ++b;
                            if (b - a == 5 && !_strnicmp(S + a, "utf-8", 5)) { if (Doc->Utf16) { AuFail(Doc, a, "declared UTF-8 but the file is UTF-16"); return FALSE; } }
                            else if (b - a == 4 && !_strnicmp(S + a, "utf8", 4)) { if (Doc->Utf16) { AuFail(Doc, a, "declared UTF-8 but the file is UTF-16"); return FALSE; } }
                            else if (b - a == 8 && !_strnicmp(S + a, "us-ascii", 8)) { }
                            else if (b - a == 6 && !_strnicmp(S + a, "utf-16", 6)) { if (!Doc->Utf16) { AuFail(Doc, a, "declared UTF-16 but there is no byte order mark"); return FALSE; } }
                            else
                            {
                                AuFail(Doc, a, "encoding other than UTF-8 or UTF-16");
                                return FALSE;
                            }
                        }
                        break;
                    }
                }
            }
            p = q + 2;
            continue;
        }
        if (p + 1 < End && S[p] == '<' && S[p + 1] == '!')
        {
            AuFail(Doc, p, "a DTD or declaration (not supported)");
            return FALSE;
        }
        break;
    }
    *Pos = p;
    return TRUE;
}

static BOOLEAN
AuParseDocument(AU_DOC *Doc)
{
    const CHAR *S = Doc->Src;
    ULONG End = Doc->SrcSize, p = 0, Level = 0;
    LONG Cur = -1;
    PCHAR TextBuf;
    ULONG TextLen[AU_MAX_DEPTH + 1];
    CHAR QName[AU_MAX_DEPTH + 1][AU_MAX_NAME + 1];
    BOOLEAN Ok = FALSE;

    TextBuf = RtlAllocateHeap(RtlGetProcessHeap(), 0, (SIZE_T)(AU_MAX_DEPTH + 1) * (AU_MAX_TEXT + 8));
    if (!TextBuf)
    {
        AuFail(Doc, 0, "out of memory");
        return FALSE;
    }
#define AU_TB(l) (TextBuf + (SIZE_T)(l) * (AU_MAX_TEXT + 8))

    if (!AuSkipMisc(Doc, &p, TRUE))
        goto Done;
    if (p >= End || S[p] != '<' || !(p + 1 < End && AuIsNameStart((UCHAR)S[p + 1])))
    {
        AuFail(Doc, p, "the file has no root element");
        goto Done;
    }

    for (;;)
    {
        if (p >= End)
        {
            AuFail(Doc, p, "the file ends inside an element");
            goto Done;
        }

        if (S[p] != '<')
        {
            ULONG q = p, Len, k;
            BOOLEAN Blank = TRUE;

            while (q < End && S[q] != '<')
                ++q;
            Len = q - p;
            for (k = p; k < q; ++k)
                if (!AuIsSpace((UCHAR)S[k])) { Blank = FALSE; break; }
            if (!Blank)
            {
                LONG n = AuDecode(Doc, AU_TB(Level - 1) + TextLen[Level - 1], S + p, Len, p, AU_MAX_TEXT - TextLen[Level - 1]);
                if (n < 0)
                    goto Done;
                TextLen[Level - 1] += (ULONG)n;
            }
            p = q;
            continue;
        }

        if (p + 3 < End && !strncmp(S + p, "<!--", 4))
        {
            ULONG q = p + 4;
            while (q + 2 < End && strncmp(S + q, "-->", 3))
                ++q;
            if (q + 2 >= End)
            {
                AuFail(Doc, p, "an unterminated comment");
                goto Done;
            }
            p = q + 3;
            continue;
        }
        if (p + 8 < End && !strncmp(S + p, "<![CDATA[", 9))
        {
            ULONG q = p + 9, Len;

            while (q + 2 < End && strncmp(S + q, "]]>", 3))
                ++q;
            if (q + 2 >= End)
            {
                AuFail(Doc, p, "an unterminated CDATA section");
                goto Done;
            }
            Len = q - (p + 9);
            if (TextLen[Level - 1] + Len > AU_MAX_TEXT)
            {
                AuFail(Doc, p, "text longer than 4096 bytes");
                goto Done;
            }
            RtlCopyMemory(AU_TB(Level - 1) + TextLen[Level - 1], S + p + 9, Len);
            TextLen[Level - 1] += Len;
            p = q + 3;
            continue;
        }
        if (p + 1 < End && S[p + 1] == '?')
        {
            ULONG q = p + 2;
            while (q + 1 < End && !(S[q] == '?' && S[q + 1] == '>'))
                ++q;
            if (q + 1 >= End)
            {
                AuFail(Doc, p, "an unterminated processing instruction");
                goto Done;
            }
            p = q + 2;
            continue;
        }
        if (p + 1 < End && S[p + 1] == '!')
        {
            AuFail(Doc, p, "a DTD or declaration (not supported)");
            goto Done;
        }

        if (p + 1 < End && S[p + 1] == '/')
        {
            ULONG q = p + 2, n = 0, L, a;
            PCHAR T, Copy;

            while (q < End && AuIsNameChar((UCHAR)S[q]) && n <= AU_MAX_NAME)
                ++q, ++n;
            if (n == 0 || n != strlen(QName[Level - 1]) || strncmp(S + p + 2, QName[Level - 1], n))
            {
                AuFail(Doc, p, "an end tag that does not match its start tag");
                goto Done;
            }
            while (q < End && AuIsSpace((UCHAR)S[q]))
                ++q;
            if (q >= End || S[q] != '>')
            {
                AuFail(Doc, q, "a malformed end tag");
                goto Done;
            }
            p = q + 1;
            /* the text of the element: trimmed, copied into the pool */
            T = AU_TB(Level - 1);
            L = TextLen[Level - 1];
            while (L && AuIsSpace((UCHAR)T[L - 1])) --L;
            a = 0;
            while (a < L && AuIsSpace((UCHAR)T[a])) ++a;
            Copy = AuPoolAlloc(Doc, L - a + 1);
            if (!Copy)
            {
                AuFail(Doc, p, "out of memory");
                goto Done;
            }
            RtlCopyMemory(Copy, T + a, L - a);
            Copy[L - a] = 0;
            Doc->Node[Cur].Text = Copy;
            Cur = Doc->Node[Cur].Parent;
            if (--Level == 0)
                break;
            continue;
        }

        /* a start tag */
        {
            ULONG q = p + 1, n = 0, NameStart = p + 1;
            LONG NewNode;
            AU_NODE *N;
            PCHAR Copy;
            BOOLEAN SelfClose = FALSE;

            if (Level >= AU_MAX_DEPTH)
            {
                AuFail(Doc, p, "elements nested deeper than 32 levels");
                goto Done;
            }
            if (q >= End || !AuIsNameStart((UCHAR)S[q]))
            {
                AuFail(Doc, p, "a malformed start tag");
                goto Done;
            }
            while (q < End && AuIsNameChar((UCHAR)S[q]))
            {
                if (++n > AU_MAX_NAME)
                {
                    AuFail(Doc, p, "an element name longer than 128 characters");
                    goto Done;
                }
                ++q;
            }
            RtlCopyMemory(QName[Level], S + NameStart, n);
            QName[Level][n] = 0;
            NewNode = AuNewNode(Doc, Cur, (USHORT)Level, p);
            if (NewNode < 0)
                goto Done;
            N = &Doc->Node[NewNode];
            Copy = AuPoolAlloc(Doc, n + 1);
            if (!Copy)
            {
                AuFail(Doc, p, "out of memory");
                goto Done;
            }
            RtlCopyMemory(Copy, QName[Level], n + 1);
            N->Name = AuLocalName(Copy);

            for (;;)
            {
                ULONG an = 0, AStart, VStart;
                CHAR Quote;
                LONG vl;
                PCHAR AName, AValue;

                while (q < End && AuIsSpace((UCHAR)S[q]))
                    ++q;
                if (q >= End)
                {
                    AuFail(Doc, p, "the file ends inside a start tag");
                    goto Done;
                }
                if (S[q] == '>')
                {
                    ++q;
                    break;
                }
                if (S[q] == '/' && q + 1 < End && S[q + 1] == '>')
                {
                    SelfClose = TRUE;
                    q += 2;
                    break;
                }
                if (!AuIsNameStart((UCHAR)S[q]))
                {
                    AuFail(Doc, q, "a malformed attribute");
                    goto Done;
                }
                AStart = q;
                while (q < End && AuIsNameChar((UCHAR)S[q]))
                {
                    if (++an > AU_MAX_NAME)
                    {
                        AuFail(Doc, q, "an attribute name longer than 128 characters");
                        goto Done;
                    }
                    ++q;
                }
                while (q < End && AuIsSpace((UCHAR)S[q]))
                    ++q;
                if (q >= End || S[q] != '=')
                {
                    AuFail(Doc, q, "an attribute without a value");
                    goto Done;
                }
                ++q;
                while (q < End && AuIsSpace((UCHAR)S[q]))
                    ++q;
                if (q >= End || (S[q] != '"' && S[q] != '\''))
                {
                    AuFail(Doc, q, "an attribute value that is not quoted");
                    goto Done;
                }
                Quote = S[q++];
                VStart = q;
                while (q < End && S[q] != Quote && S[q] != '<')
                {
                    if (q - VStart > AU_MAX_ATTR_VALUE * 6)
                    {
                        AuFail(Doc, VStart, "an attribute value over 1024 bytes");
                        goto Done;
                    }
                    ++q;
                }
                if (q >= End || S[q] != Quote)
                {
                    AuFail(Doc, VStart, "an unterminated attribute value");
                    goto Done;
                }
                AName = AuPoolAlloc(Doc, an + 1);
                AValue = AuPoolAlloc(Doc, (q - VStart) + 5);
                if (!AName || !AValue)
                {
                    AuFail(Doc, p, "out of memory");
                    goto Done;
                }
                RtlCopyMemory(AName, S + AStart, an);
                AName[an] = 0;
                vl = AuDecode(Doc, AValue, S + VStart, q - VStart, VStart, AU_MAX_ATTR_VALUE);
                if (vl < 0)
                    goto Done;
                AValue[vl] = 0;
                ++q;
                for (USHORT k = 0; k < N->NAttrs; ++k)
                {
                    if (!strcmp(N->Attr[k].Raw, AName))
                    {
                        AuFail(Doc, AStart, "an attribute given twice");
                        goto Done;
                    }
                }
                if (N->NAttrs < AU_MAX_ATTRS)
                {
                    N->Attr[N->NAttrs].Raw = AName;
                    N->Attr[N->NAttrs].Name = AuLocalName(AName);
                    N->Attr[N->NAttrs].Value = AValue;
                    ++N->NAttrs;
                }
            }
            p = q;
            Cur = NewNode;
            ++Level;
            TextLen[Level - 1] = 0;
            if (SelfClose)
            {
                Doc->Node[Cur].Text = "";
                Cur = Doc->Node[Cur].Parent;
                if (--Level == 0)
                    break;
            }
        }
    }

    /* after the root element: only whitespace, comments, processing instructions */
    if (!AuSkipMisc(Doc, &p, FALSE))
        goto Done;
    if (p < End)
    {
        AuFail(Doc, p, "content after the root element");
        goto Done;
    }
    Ok = !Doc->Failed;

Done:
    RtlSecureZeroMemory(TextBuf, (SIZE_T)(AU_MAX_DEPTH + 1) * (AU_MAX_TEXT + 8));
    RtlFreeHeap(RtlGetProcessHeap(), 0, TextBuf);
    RtlSecureZeroMemory(QName, sizeof(QName));
    return Ok;
#undef AU_TB
}

/* MAPPER ********************************************************************/

typedef struct _AU_KV
{
    CHAR Section[16];
    CHAR Key[32];
    CHAR Value[AU_VALUE_SIZE];
    BOOLEAN Bare;       /* written without quotes (numbers, yes/no, words) */
} AU_KV;

typedef struct _AU_CTX
{
    AU_DOC *Doc;
    PCSTR Arch;
    PAU_LOG_ROUTINE Log;
    AU_KV Kv[AU_MAX_KV];
    ULONG KvCount;
    /* collected for the resolution at the end */
    CHAR LangUI[40], LangSetupUI[40], LangUser[40], LangSystem[40], LangInput[80];
    LONG LangUINode, LangSetupUINode, LangUserNode, LangSystemNode, LangInputNode;
    LONG DiskNode[8];
    ULONG DiskCount;
    LONG InstallToNode;                 /* element */
    LONG InstallToAvailableNode;
    CHAR OwnerUserData[60], OrgUserData[60];
    LONG OwnerUserDataNode, OrgUserDataNode;
    /* accounts */
    CHAR AccName[AU_VALUE_SIZE], AccFull[AU_VALUE_SIZE], AccGroup[24], AccPassword[AU_VALUE_SIZE];
    BOOLEAN HaveAccount, AccountOk;
    LONG AccNode;
    BOOLEAN AutoLogonEnabled;
    CHAR AutoLogonUser[AU_VALUE_SIZE], AutoLogonPassword[AU_VALUE_SIZE], AutoLogonCount[12];
    LONG AutoLogonNode;
    /* first logon commands */
    struct { ULONG Order; ULONG Seq; PCSTR Text; } Cmd[AU_MAX_COMMANDS];
    ULONG CmdCount;
    /* network */
    BOOLEAN NetSeen, NetDhcpFalse;
    CHAR NetAddr[40], NetGateway[24], NetDns[AU_VALUE_SIZE];
    ULONG IgnoredLogged, IgnoredTotal;
    BOOLEAN DiskChosen;
} AU_CTX;

static VOID
AuLogf(AU_CTX *C, PCSTR Format, ...)
{
    CHAR Text[300];
    va_list Args;

    va_start(Args, Format);
    RtlStringCbVPrintfA(Text, sizeof(Text), Format, Args);
    va_end(Args);
    C->Log(Text);
}

/* "settings[oobeSystem]/component[Microsoft-Windows-Shell-Setup]/ComputerName" */
static VOID
AuPath(AU_DOC *Doc, LONG Index, PSTR Out, ULONG Chars)
{
    LONG Chain[AU_MAX_DEPTH + 2];
    ULONG n = 0, i;

    Out[0] = 0;
    while (Index >= 0 && n < RTL_NUMBER_OF(Chain))
    {
        Chain[n++] = Index;
        Index = Doc->Node[Index].Parent;
    }
    for (i = n; i-- > 0;)
    {
        AU_NODE *N = &Doc->Node[Chain[i]];

        if (N->Parent < 0 && n > 1)
            continue;   /* the root element <unattend> is not repeated in every path */
        PCSTR Sel = NULL;
        CHAR Seg[120];

        if (!strcmp(N->Name, "component"))
            Sel = "name";
        else if (!strcmp(N->Name, "settings"))
            Sel = "pass";
        if (Sel)
        {
            USHORT k;
            for (k = 0; k < N->NAttrs; ++k)
                if (!strcmp(N->Attr[k].Name, Sel))
                {
                    RtlStringCchPrintfA(Seg, sizeof(Seg), "%s[%.60s]", N->Name, N->Attr[k].Value);
                    break;
                }
            if (k == N->NAttrs)
                RtlStringCchPrintfA(Seg, sizeof(Seg), "%s", N->Name);
        }
        else
            RtlStringCchPrintfA(Seg, sizeof(Seg), "%s", N->Name);
        if (Out[0])
            RtlStringCchCatA(Out, Chars, "/");
        RtlStringCchCatA(Out, Chars, Seg);
    }
}

static AU_NODE *
AuKid(AU_DOC *Doc, AU_NODE *Parent, PCSTR Name)
{
    LONG i;

    if (!Parent)
        return NULL;
    for (i = Parent->FirstChild; i >= 0; i = Doc->Node[i].NextSibling)
        if (!strcmp(Doc->Node[i].Name, Name))
            return &Doc->Node[i];
    return NULL;
}

static LONG
AuIndex(AU_DOC *Doc, AU_NODE *N)
{
    return N ? (LONG)(N - Doc->Node) : -1;
}

static PCSTR
AuAttr(AU_NODE *N, PCSTR Name)
{
    USHORT k;

    for (k = 0; k < N->NAttrs; ++k)
        if (!strcmp(N->Attr[k].Name, Name))
            return N->Attr[k].Value;
    return NULL;
}

/* the text of a child element (marks it used), or NULL */
static PCSTR
AuKidText(AU_CTX *C, AU_NODE *Parent, PCSTR Name, AU_NODE **Found)
{
    AU_NODE *K = AuKid(C->Doc, Parent, Name);

    if (Found)
        *Found = K;
    if (!K)
        return NULL;
    K->Used = TRUE;
    return K->Text;
}

static BOOLEAN
AuIsTrue(PCSTR Text)
{
    return !_stricmp(Text, "true") || !strcmp(Text, "1");
}

static BOOLEAN
AuIsFalse(PCSTR Text)
{
    return !_stricmp(Text, "false") || !strcmp(Text, "0");
}

static BOOLEAN
AuIsNumber(PCSTR Text, ULONG Max, PULONG Value)
{
    ULONG v = 0, n = 0;

    while (Text[n] >= '0' && Text[n] <= '9')
    {
        v = v * 10 + (Text[n] - '0');
        if (v > Max || ++n > 9)
            return FALSE;
    }
    if (n == 0 || Text[n])
        return FALSE;
    if (Value)
        *Value = v;
    return TRUE;
}

/*
 * Stores one answer key.  A value that is not plain ASCII text, is too long or holds a double quote is not used
 * (logged, without its text when it is a password).  The first value of a key wins; a different later one is logged.
 */
static BOOLEAN
AuPut(AU_CTX *C, PCSTR Section, PCSTR Key, PCSTR Value, BOOLEAN Bare, BOOLEAN Secret, LONG NodeIndex)
{
    CHAR Path[200];
    ULONG i, n;

    AuPath(C->Doc, NodeIndex, Path, sizeof(Path));
    n = (ULONG)strlen(Value);
    if (n >= AU_VALUE_SIZE)
    {
        AuLogf(C, "autounattend.xml: %s: value too long (limit %u): not used", Path, AU_VALUE_SIZE - 1);
        return FALSE;
    }
    for (i = 0; i < n; ++i)
    {
        UCHAR c = (UCHAR)Value[i];
        if (c < 0x20 || c > 0x7E || (!Bare && c == '"'))
        {
            AuLogf(C, "autounattend.xml: %s: %s: not used (only plain ASCII text without a double quote is passed on)",
                   Path, Secret ? "the password has a character that cannot be passed on" : "the value has a character that cannot be passed on");
            return FALSE;
        }
    }
    for (i = 0; i < C->KvCount; ++i)
    {
        if (!_stricmp(C->Kv[i].Section, Section) && !_stricmp(C->Kv[i].Key, Key))
        {
            if (strcmp(C->Kv[i].Value, Value))
                AuLogf(C, "autounattend.xml: %s: a second value for %s/%s: ignored, the first one stays", Path, Section, Key);
            return FALSE;
        }
    }
    if (C->KvCount >= AU_MAX_KV)
        return FALSE;
    RtlStringCchCopyA(C->Kv[C->KvCount].Section, sizeof(C->Kv[0].Section), Section);
    RtlStringCchCopyA(C->Kv[C->KvCount].Key, sizeof(C->Kv[0].Key), Key);
    RtlStringCchCopyA(C->Kv[C->KvCount].Value, sizeof(C->Kv[0].Value), Value);
    C->Kv[C->KvCount].Bare = Bare;
    ++C->KvCount;
    if (Secret)
        AuLogf(C, "autounattend.xml: %s given", Path);
    return TRUE;
}

/* A leaf element that maps onto one key */
static VOID
AuLeaf(AU_CTX *C, AU_NODE *Parent, PCSTR Elem, PCSTR Section, PCSTR Key, BOOLEAN Bare)
{
    AU_NODE *K;
    PCSTR T = AuKidText(C, Parent, Elem, &K);

    if (K && T[0])
        AuPut(C, Section, Key, T, Bare, FALSE, AuIndex(C->Doc, K));
}

/* A leaf element that holds a whole number in [Min, Max]; anything else is logged and not used */
static VOID
AuLeafNumber(AU_CTX *C, AU_NODE *Parent, PCSTR Elem, PCSTR Section, PCSTR Key, ULONG Min, ULONG Max)
{
    AU_NODE *K;
    PCSTR T = AuKidText(C, Parent, Elem, &K);
    ULONG v;
    CHAR Path[200];

    if (!K || !T[0])
        return;
    if (AuIsNumber(T, Max, &v) && v >= Min)
        AuPut(C, Section, Key, T, TRUE, FALSE, AuIndex(C->Doc, K));
    else
    {
        AuPath(C->Doc, AuIndex(C->Doc, K), Path, sizeof(Path));
        AuLogf(C, "autounattend.xml: %s: \"%.20s\" is not a number from %lu to %lu: ignored", Path, T, Min, Max);
    }
}

/* a.b.c.d with four decimal numbers 0..255 (no leading zeros beyond one digit, no blanks) */
static BOOLEAN
AuIsIpv4(PCSTR T)
{
    ULONG part = 0, v = 0, digits = 0;
    PCSTR p;

    for (p = T; ; ++p)
    {
        if (*p >= '0' && *p <= '9')
        {
            if (digits && v == 0)
                return FALSE;   /* leading zero */
            v = v * 10 + (*p - '0');
            if (++digits > 3 || v > 255)
                return FALSE;
        }
        else if (*p == '.' || *p == 0)
        {
            if (!digits)
                return FALSE;
            ++part;
            v = digits = 0;
            if (!*p)
                break;
        }
        else
            return FALSE;
    }
    return part == 4;
}

/* Base64 (RFC 4648, with padding), strict. Returns the byte count or -1. */
static LONG
AuBase64(PCSTR In, PUCHAR Out, ULONG OutMax)
{
    ULONG acc = 0, bits = 0, o = 0, pad = 0, i;

    for (i = 0; In[i]; ++i)
    {
        UCHAR c = (UCHAR)In[i];
        ULONG v;

        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else if (c == '=') { ++pad; continue; }
        else if (AuIsSpace(c)) continue;
        else return -1;
        if (pad)
            return -1;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            if (o >= OutMax)
                return -1;
            Out[o++] = (UCHAR)(acc >> bits);
            acc &= (1u << bits) - 1;
        }
    }
    return pad > 2 ? -1 : (LONG)o;
}

/* The Base64 form of a password (UTF-16 text of the password followed by Suffix) into Out; Raw is the caller's scratch (wiped by it) */
static BOOLEAN
AuDecodePassword(AU_CTX *C, PCSTR V, PUCHAR Raw, ULONG RawMax, PCSTR Suffix, PCSTR Path, PSTR Out, ULONG OutChars)
{
    LONG n = AuBase64(V, Raw, RawMax);
    ULONG i, SufLen = (ULONG)strlen(Suffix), Chars;

    if (n < 0 || (n & 1) || (ULONG)n / 2 < SufLen)
    {
        AuLogf(C, "autounattend.xml: %s: the encoded password cannot be decoded: not used", Path);
        return FALSE;
    }
    Chars = (ULONG)n / 2;
    for (i = 0; i < Chars; ++i)
        if (Raw[2 * i + 1] != 0 || Raw[2 * i] < 0x20 || Raw[2 * i] > 0x7E)
        {
            AuLogf(C, "autounattend.xml: %s: the encoded password has a character that cannot be passed on: not used", Path);
            return FALSE;
        }
    for (i = 0; i < SufLen; ++i)
        if (Raw[2 * (Chars - SufLen + i)] != (UCHAR)Suffix[i])
        {
            AuLogf(C, "autounattend.xml: %s: the encoded password does not end with its marker: not used", Path);
            return FALSE;
        }
    Chars -= SufLen;
    if (Chars >= OutChars)
        return FALSE;
    for (i = 0; i < Chars; ++i)
        Out[i] = (CHAR)Raw[2 * i];
    Out[Chars] = 0;
    return TRUE;
}

/*
 * The text of a <Value> of a password: <Value> and <PlainText> are children of @Pw.  PlainText false: the Base64 of the
 * UTF-16 text of the password followed by @Suffix (the encoding the public reference describes for answer files).
 */
static BOOLEAN
AuPassword(AU_CTX *C, AU_NODE *Pw, PCSTR Suffix, PSTR Out, ULONG OutChars)
{
    AU_NODE *VNode, *PNode;
    PCSTR V = AuKidText(C, Pw, "Value", &VNode);
    PCSTR P = AuKidText(C, Pw, "PlainText", &PNode);
    CHAR Path[200];

    Out[0] = 0;
    if (!VNode)
        return FALSE;
    AuPath(C->Doc, AuIndex(C->Doc, VNode), Path, sizeof(Path));
    if (PNode && AuIsFalse(P))
    {
        UCHAR Raw[2 * AU_VALUE_SIZE];
        BOOLEAN Ok = AuDecodePassword(C, V, Raw, sizeof(Raw), Suffix, Path, Out, OutChars);

        RtlSecureZeroMemory(Raw, sizeof(Raw));
        return Ok;
    }
    if (PNode && !AuIsTrue(P))
    {
        AuLogf(C, "autounattend.xml: %s: PlainText is neither true nor false: not used", Path);
        return FALSE;
    }
    if (strlen(V) >= OutChars)
        return FALSE;
    RtlStringCchCopyA(Out, OutChars, V);
    return TRUE;
}

/* LANGUAGE ******************************************************************/

static const struct { PCSTR Tag; PCSTR Id; } AuLanguages[] =
{
    {"en-US","0409"},{"en-GB","0809"},{"en-AU","0c09"},{"en-CA","1009"},{"en-IN","4009"},{"en-NZ","1409"},{"en-IE","1809"},{"en-ZA","1c09"},
    {"de-DE","0407"},{"de-AT","0c07"},{"de-CH","0807"},{"fr-FR","040c"},{"fr-CA","0c0c"},{"fr-BE","080c"},{"fr-CH","100c"},
    {"es-ES","0c0a"},{"es-MX","080a"},{"es-AR","2c0a"},{"es-CO","240a"},{"es-CL","340a"},{"it-IT","0410"},{"it-CH","0810"},
    {"pt-BR","0416"},{"pt-PT","0816"},{"nl-NL","0413"},{"nl-BE","0813"},{"sv-SE","041d"},{"sv-FI","081d"},{"nb-NO","0414"},{"nn-NO","0814"},
    {"da-DK","0406"},{"fi-FI","040b"},{"is-IS","040f"},{"pl-PL","0415"},{"cs-CZ","0405"},{"sk-SK","041b"},{"hu-HU","040e"},
    {"ro-RO","0418"},{"bg-BG","0402"},{"ru-RU","0419"},{"uk-UA","0422"},{"be-BY","0423"},{"el-GR","0408"},{"tr-TR","041f"},
    {"he-IL","040d"},{"ar-SA","0401"},{"ar-EG","0c01"},{"fa-IR","0429"},{"ja-JP","0411"},{"ko-KR","0412"},
    {"zh-CN","0804"},{"zh-TW","0404"},{"zh-HK","0c04"},{"zh-SG","1004"},{"th-TH","041e"},{"vi-VN","042a"},{"id-ID","0421"},{"ms-MY","043e"},
    {"hr-HR","041a"},{"sr-Latn-RS","241a"},{"sr-Cyrl-RS","281a"},{"sl-SI","0424"},{"lt-LT","0427"},{"lv-LV","0426"},{"et-EE","0425"},
    {"ca-ES","0403"},{"eu-ES","042d"},{"gl-ES","0456"},{"hi-IN","0439"},{"mk-MK","042f"},{"sq-AL","041c"},{"af-ZA","0436"},{"ga-IE","083c"},
    /* a bare language: the usual region */
    {"en","0409"},{"de","0407"},{"fr","040c"},{"es","0c0a"},{"it","0410"},{"pt","0416"},{"nl","0413"},{"sv","041d"},{"da","0406"},
    {"fi","040b"},{"pl","0415"},{"cs","0405"},{"hu","040e"},{"ru","0419"},{"uk","0422"},{"el","0408"},{"tr","041f"},{"he","040d"},
    {"ar","0401"},{"ja","0411"},{"ko","0412"},{"zh","0804"},
};

/* The language id (4 hex digits) of a BCP 47 tag, or NULL */
static PCSTR
AuLanguageId(PCSTR Tag)
{
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(AuLanguages); ++i)
        if (!_stricmp(Tag, AuLanguages[i].Tag))
            return AuLanguages[i].Id;
    return NULL;
}

static BOOLEAN
AuIsHex(PCSTR T, ULONG N)
{
    ULONG i;

    for (i = 0; i < N; ++i)
        if (!((T[i] >= '0' && T[i] <= '9') || (T[i] >= 'a' && T[i] <= 'f') || (T[i] >= 'A' && T[i] <= 'F')))
            return FALSE;
    return T[N] == 0;
}

/* COMPONENTS ****************************************************************/

static VOID
AuSetCandidate(AU_CTX *C, AU_NODE *N, PSTR Dest, ULONG DestChars, PLONG DestNode)
{
    if (Dest[0] || !N->Text[0])
        return;
    if (strlen(N->Text) >= DestChars)
        return;
    RtlStringCchCopyA(Dest, DestChars, N->Text);
    *DestNode = AuIndex(C->Doc, N);
}

static VOID
AuMapIntl(AU_CTX *C, AU_NODE *Comp)
{
    AU_NODE *K;

    if ((K = AuKid(C->Doc, Comp, "UILanguage")) != NULL)
        K->Used = TRUE, AuSetCandidate(C, K, C->LangUI, sizeof(C->LangUI), &C->LangUINode);
    if ((K = AuKid(C->Doc, Comp, "UserLocale")) != NULL)
        K->Used = TRUE, AuSetCandidate(C, K, C->LangUser, sizeof(C->LangUser), &C->LangUserNode);
    if ((K = AuKid(C->Doc, Comp, "SystemLocale")) != NULL)
        K->Used = TRUE, AuSetCandidate(C, K, C->LangSystem, sizeof(C->LangSystem), &C->LangSystemNode);
    if ((K = AuKid(C->Doc, Comp, "InputLocale")) != NULL)
        K->Used = TRUE, AuSetCandidate(C, K, C->LangInput, sizeof(C->LangInput), &C->LangInputNode);
    if ((K = AuKid(C->Doc, Comp, "SetupUILanguage")) != NULL)
    {
        AU_NODE *U;

        K->Used = TRUE;
        U = AuKid(C->Doc, K, "UILanguage");
        if (U)
            U->Used = TRUE, AuSetCandidate(C, U, C->LangSetupUI, sizeof(C->LangSetupUI), &C->LangSetupUINode);
    }
}

static VOID
AuMapShell(AU_CTX *C, AU_NODE *Comp)
{
    AU_DOC *Doc = C->Doc;
    AU_NODE *K;

    AuLeaf(C, Comp, "ComputerName", "Unattend", "ComputerName", FALSE);
    AuLeaf(C, Comp, "RegisteredOwner", "Unattend", "FullName", FALSE);
    AuLeaf(C, Comp, "RegisteredOrganization", "Unattend", "OrgName", FALSE);
    AuLeaf(C, Comp, "TimeZone", "Unattend", "TimeZone", FALSE);

    if ((K = AuKid(Doc, Comp, "UserAccounts")) != NULL)
    {
        AU_NODE *Adm, *Local, *Acc;
        CHAR Pw[AU_VALUE_SIZE];

        K->Used = TRUE;
        if ((Adm = AuKid(Doc, K, "AdministratorPassword")) != NULL)
        {
            Adm->Used = TRUE;
            if (AuPassword(C, Adm, "AdministratorPassword", Pw, sizeof(Pw)) && Pw[0])
                AuPut(C, "Unattend", "AdminPassword", Pw, FALSE, TRUE, AuIndex(Doc, Adm));
            RtlSecureZeroMemory(Pw, sizeof(Pw));
        }
        if ((Local = AuKid(Doc, K, "LocalAccounts")) != NULL)
        {
            Local->Used = TRUE;
            if ((Acc = AuKid(Doc, Local, "LocalAccount")) != NULL && !C->HaveAccount)
            {
                AU_NODE *Pwd;
                PCSTR T;

                Acc->Used = TRUE;
                C->HaveAccount = TRUE;
                C->AccNode = AuIndex(Doc, Acc);
                T = AuKidText(C, Acc, "Name", NULL);
                if (T && T[0] && strlen(T) < sizeof(C->AccName))
                    RtlStringCchCopyA(C->AccName, sizeof(C->AccName), T);
                T = AuKidText(C, Acc, "DisplayName", NULL);
                if (T && strlen(T) < sizeof(C->AccFull))
                    RtlStringCchCopyA(C->AccFull, sizeof(C->AccFull), T);
                T = AuKidText(C, Acc, "Group", NULL);
                if (T && strlen(T) < sizeof(C->AccGroup))
                    RtlStringCchCopyA(C->AccGroup, sizeof(C->AccGroup), T);
                if ((Pwd = AuKid(Doc, Acc, "Password")) != NULL)
                {
                    Pwd->Used = TRUE;
                    if (AuPassword(C, Pwd, "Password", Pw, sizeof(Pw)) && Pw[0])
                    {
                        RtlStringCchCopyA(C->AccPassword, sizeof(C->AccPassword), Pw);
                        AuLogf(C, "autounattend.xml: password of the account given");
                    }
                    RtlSecureZeroMemory(Pw, sizeof(Pw));
                }
            }
        }
    }

    if ((K = AuKid(Doc, Comp, "AutoLogon")) != NULL && !C->AutoLogonNode)
    {
        PCSTR T;
        AU_NODE *Pwd;
        CHAR Pw[AU_VALUE_SIZE];

        K->Used = TRUE;
        C->AutoLogonNode = AuIndex(Doc, K) + 1;
        T = AuKidText(C, K, "Enabled", NULL);
        C->AutoLogonEnabled = T && AuIsTrue(T);
        T = AuKidText(C, K, "Username", NULL);
        if (T && strlen(T) < sizeof(C->AutoLogonUser))
            RtlStringCchCopyA(C->AutoLogonUser, sizeof(C->AutoLogonUser), T);
        T = AuKidText(C, K, "LogonCount", NULL);
        if (T && strlen(T) < sizeof(C->AutoLogonCount))
            RtlStringCchCopyA(C->AutoLogonCount, sizeof(C->AutoLogonCount), T);
        if ((Pwd = AuKid(Doc, K, "Password")) != NULL)
        {
            Pwd->Used = TRUE;
            if (AuPassword(C, Pwd, "Password", Pw, sizeof(Pw)) && Pw[0])
                RtlStringCchCopyA(C->AutoLogonPassword, sizeof(C->AutoLogonPassword), Pw);
            RtlSecureZeroMemory(Pw, sizeof(Pw));
        }
    }

    if ((K = AuKid(Doc, Comp, "FirstLogonCommands")) != NULL)
    {
        LONG i;

        K->Used = TRUE;
        for (i = K->FirstChild; i >= 0; i = Doc->Node[i].NextSibling)
        {
            AU_NODE *Cmd = &Doc->Node[i], *Line;
            ULONG Order = 0;
            PCSTR O;

            if (strcmp(Cmd->Name, "SynchronousCommand"))
                continue;
            Cmd->Used = TRUE;
            O = AuKidText(C, Cmd, "Order", NULL);
            if (!O || !AuIsNumber(O, 99999, &Order))
                Order = 0xFFFFFFFF;
            Line = AuKid(Doc, Cmd, "CommandLine");
            if (!Line || !Line->Text[0])
                continue;
            Line->Used = TRUE;
            if (C->CmdCount >= AU_MAX_COMMANDS)
                continue;
            C->Cmd[C->CmdCount].Order = Order;
            C->Cmd[C->CmdCount].Seq = C->CmdCount;
            C->Cmd[C->CmdCount].Text = Line->Text;
            ++C->CmdCount;
        }
    }

    if ((K = AuKid(Doc, Comp, "Display")) != NULL)
    {
        K->Used = TRUE;
        AuLeafNumber(C, K, "ColorDepth", "Display", "BitsPerPel", 1, 64);
        AuLeafNumber(C, K, "HorizontalResolution", "Display", "XResolution", 200, 16384);
        AuLeafNumber(C, K, "VerticalResolution", "Display", "YResolution", 200, 16384);
        AuLeafNumber(C, K, "RefreshRate", "Display", "VRefresh", 0, 1000);
    }
}

static VOID
AuMapSetup(AU_CTX *C, AU_NODE *Comp)
{
    AU_DOC *Doc = C->Doc;
    AU_NODE *K, *Sub;

    if ((K = AuKid(Doc, Comp, "UserData")) != NULL)
    {
        K->Used = TRUE;
        if ((Sub = AuKid(Doc, K, "FullName")) != NULL)
            Sub->Used = TRUE, AuSetCandidate(C, Sub, C->OwnerUserData, sizeof(C->OwnerUserData), &C->OwnerUserDataNode);
        if ((Sub = AuKid(Doc, K, "Organization")) != NULL)
            Sub->Used = TRUE, AuSetCandidate(C, Sub, C->OrgUserData, sizeof(C->OrgUserData), &C->OrgUserDataNode);
    }
    if ((K = AuKid(Doc, Comp, "DiskConfiguration")) != NULL)
    {
        LONG i;

        K->Used = TRUE;
        for (i = K->FirstChild; i >= 0; i = Doc->Node[i].NextSibling)
            if (!strcmp(Doc->Node[i].Name, "Disk") && C->DiskCount < RTL_NUMBER_OF(C->DiskNode))
                C->DiskNode[C->DiskCount++] = i;
    }
    if ((K = AuKid(Doc, Comp, "ImageInstall")) != NULL)
    {
        AU_NODE *Os = AuKid(Doc, K, "OSImage");

        K->Used = TRUE;
        if (Os)
        {
            Os->Used = TRUE;
            if ((Sub = AuKid(Doc, Os, "InstallTo")) != NULL)
                Sub->Used = TRUE, C->InstallToNode = AuIndex(Doc, Sub) + 1;
            if ((Sub = AuKid(Doc, Os, "InstallToAvailablePartition")) != NULL)
                Sub->Used = TRUE, C->InstallToAvailableNode = AuIndex(Doc, Sub) + 1;
        }
    }
}

static VOID
AuMapTcpip(AU_CTX *C, AU_NODE *Comp)
{
    AU_DOC *Doc = C->Doc;
    AU_NODE *Ifs = AuKid(Doc, Comp, "Interfaces"), *If, *K;

    if (!Ifs)
        return;
    Ifs->Used = TRUE;
    If = AuKid(Doc, Ifs, "Interface");
    if (!If || C->NetSeen)
        return;
    C->NetSeen = TRUE;
    If->Used = TRUE;
    if ((K = AuKid(Doc, If, "Ipv4Settings")) != NULL)
    {
        PCSTR T = NULL;
        AU_NODE *D;

        K->Used = TRUE;
        T = AuKidText(C, K, "DhcpEnabled", &D);
        if (D && T && AuIsFalse(T))
            C->NetDhcpFalse = TRUE;
    }
    if ((K = AuKid(Doc, If, "UnicastIpAddresses")) != NULL)
    {
        AU_NODE *Ip = AuKid(Doc, K, "IpAddress");

        K->Used = TRUE;
        if (Ip)
        {
            Ip->Used = TRUE;
            if (strlen(Ip->Text) < sizeof(C->NetAddr))
                RtlStringCchCopyA(C->NetAddr, sizeof(C->NetAddr), Ip->Text);
        }
    }
    if ((K = AuKid(Doc, If, "Routes")) != NULL)
    {
        AU_NODE *R = AuKid(Doc, K, "Route");

        K->Used = TRUE;
        if (R)
        {
            PCSTR Prefix = AuKidText(C, R, "Prefix", NULL);
            PCSTR Next = AuKidText(C, R, "NextHopAddress", NULL);

            R->Used = TRUE;
            if (Prefix && !strcmp(Prefix, "0.0.0.0/0") && Next && strlen(Next) < sizeof(C->NetGateway))
                RtlStringCchCopyA(C->NetGateway, sizeof(C->NetGateway), Next);
        }
    }
}

static VOID
AuMapDns(AU_CTX *C, AU_NODE *Comp)
{
    AU_DOC *Doc = C->Doc;
    AU_NODE *Ifs = AuKid(Doc, Comp, "Interfaces"), *If, *Order;
    LONG i;

    if (!Ifs)
        return;
    Ifs->Used = TRUE;
    If = AuKid(Doc, Ifs, "Interface");
    if (!If || C->NetDns[0])
        return;
    If->Used = TRUE;
    Order = AuKid(Doc, If, "DNSServerSearchOrder");
    if (!Order)
        return;
    Order->Used = TRUE;
    for (i = Order->FirstChild; i >= 0; i = Doc->Node[i].NextSibling)
    {
        AU_NODE *Ip = &Doc->Node[i];

        if (strcmp(Ip->Name, "IpAddress"))
            continue;
        Ip->Used = TRUE;
        if (strlen(C->NetDns) + strlen(Ip->Text) + 3 < sizeof(C->NetDns))
        {
            if (C->NetDns[0])
                RtlStringCchCatA(C->NetDns, sizeof(C->NetDns), ", ");
            RtlStringCchCatA(C->NetDns, sizeof(C->NetDns), Ip->Text);
        }
    }
}

/* RESOLUTION ****************************************************************/

static VOID
AuResolveLanguage(AU_CTX *C)
{
    struct { PCSTR Text; LONG Node; } Order[4];
    ULONG i;
    PCSTR Id = NULL;
    CHAR FromLayout[5];

    FromLayout[0] = 0;
    Order[0].Text = C->LangUI;       Order[0].Node = C->LangUINode;
    Order[1].Text = C->LangSetupUI;  Order[1].Node = C->LangSetupUINode;
    Order[2].Text = C->LangUser;     Order[2].Node = C->LangUserNode;
    Order[3].Text = C->LangSystem;   Order[3].Node = C->LangSystemNode;
    for (i = 0; i < 4 && !Id; ++i)
    {
        CHAR Path[200];

        if (!Order[i].Text[0])
            continue;
        Id = AuLanguageId(Order[i].Text);
        if (!Id)
        {
            AuPath(C->Doc, Order[i].Node, Path, sizeof(Path));
            AuLogf(C, "autounattend.xml: %s: the language tag \"%.40s\" is not in the table of languages: not used", Path, Order[i].Text);
        }
    }

    if (C->LangInput[0])
    {
        CHAR First[80], Path[200];
        ULONG n = 0;
        PSTR Colon;

        AuPath(C->Doc, C->LangInputNode, Path, sizeof(Path));
        while (C->LangInput[n] && C->LangInput[n] != ';' && n < sizeof(First) - 1)
            First[n] = C->LangInput[n], ++n;
        First[n] = 0;
        Colon = strchr(First, ':');
        if (Colon)
        {
            *Colon = 0;
            if (strlen(First) == 4 && AuIsHex(First, 4) && strlen(Colon + 1) == 8 && AuIsHex(Colon + 1, 8))
            {
                AuPut(C, "Unattend", "KeyboardLayout", Colon + 1, TRUE, FALSE, C->LangInputNode);
                RtlCopyMemory(FromLayout, First, 5);
            }
            else
                AuLogf(C, "autounattend.xml: %s: the input locale is not of the form 0407:00000407: not used", Path);
        }
        else
        {
            PCSTR LId = AuLanguageId(First);

            if (!LId)
                AuLogf(C, "autounattend.xml: %s: the input locale \"%.40s\" is not a known language tag: not used", Path, First);
            else if (!Id)
                Id = LId;
        }
    }
    if (!Id && FromLayout[0])
        Id = FromLayout;
    if (Id)
        AuPut(C, "Unattend", "LocaleID", Id, TRUE, FALSE, 0);
}

/*
 * The file must name where to install: an InstallTo with both a disk and a partition, or a layout that setup can build on
 * a disk the file says may be wiped (WillWipeDisk true). When it names neither, nothing from it may lead to a partition
 * being made or a format: the answer text says so (NoDestination) and setup stops with a message instead of choosing.
 */
static VOID
AuFinishDisk(AU_CTX *C, BOOLEAN HaveTarget, BOOLEAN Chosen)
{
    C->DiskChosen = HaveTarget || Chosen;
    if (!C->DiskChosen)
        AuPut(C, "Unattend", "NoDestination", "yes", TRUE, FALSE, 0);
}

static VOID
AuResolveDisk(AU_CTX *C)
{
    AU_DOC *Doc = C->Doc;
    ULONG DiskId = 0, PartId = 1, Size = 0;
    BOOLEAN HaveInstallTo = FALSE, PartGiven = FALSE, DiskGiven = FALSE, HaveTarget, Wipe = FALSE, Layout = TRUE, Chosen = FALSE;
    AU_NODE *Disk = NULL;
    ULONG d;

    if (C->InstallToNode)
    {
        AU_NODE *T = &Doc->Node[C->InstallToNode - 1];
        PCSTR S;
        AU_NODE *N;

        HaveInstallTo = TRUE;
        S = AuKidText(C, T, "DiskID", &N);
        if (N && S[0])
        {
            if (AuIsNumber(S, 255, &DiskId))
            {
                AuPut(C, "Unattend", "DestinationDiskNumber", S, TRUE, FALSE, AuIndex(Doc, N));
                DiskGiven = TRUE;
            }
            else
                AuLogf(C, "autounattend.xml: DiskID \"%.20s\" is not a disk number: not used", S);
        }
        S = AuKidText(C, T, "PartitionID", &N);
        if (N && S[0])
        {
            if (AuIsNumber(S, 255, &PartId) && PartId >= 1)
            {
                AuPut(C, "Unattend", "DestinationPartitionNumber", S, TRUE, FALSE, AuIndex(Doc, N));
                PartGiven = TRUE;
            }
            else
                AuLogf(C, "autounattend.xml: PartitionID \"%.20s\" is not a partition number: not used", S);
        }
    }
    /* InstallToAvailablePartition would let setup pick a partition of the disk by itself: never mapped (it is marked
     * as seen, and the log line below says that it is not used) */
    if (C->InstallToAvailableNode)
        AuLogf(C, "autounattend.xml: InstallToAvailablePartition is not used: setup does not choose a partition by itself");
    HaveTarget = HaveInstallTo && DiskGiven && PartGiven;

    /* the Disk element of the disk that is installed to (the first one when InstallTo names none) */
    for (d = 0; d < C->DiskCount; ++d)
    {
        AU_NODE *D = &Doc->Node[C->DiskNode[d]];
        PCSTR Id = AuKidText(C, D, "DiskID", NULL);
        ULONG v = 0;

        if (!Id)
            v = 0;
        else if (!AuIsNumber(Id, 255, &v))
            continue;
        if (v == DiskId && !Disk)
            Disk = D;
        else if (!HaveInstallTo && !Disk)
            Disk = D;
    }
    if (!Disk)
    {
        AuFinishDisk(C, HaveTarget, FALSE);
        return;
    }

    {
        AU_NODE *Create = AuKid(Doc, Disk, "CreatePartitions");
        AU_NODE *Modify = AuKid(Doc, Disk, "ModifyPartitions");
        ULONG Creates = 0;
        AU_NODE *Part = NULL;
        AU_NODE *WipeNode = NULL;
        PCSTR WipeText;
        BOOLEAN DiskIdPresent;
        ULONG DiskIdV = 0;
        LONG i;

        Disk->Used = TRUE;
        {
            PCSTR IdText = AuKidText(C, Disk, "DiskID", NULL);
            DiskIdPresent = IdText && AuIsNumber(IdText, 255, &DiskIdV);
        }
        if (Create)
        {
            for (i = Create->FirstChild; i >= 0; i = Doc->Node[i].NextSibling)
            {
                if (strcmp(Doc->Node[i].Name, "CreatePartition"))
                    continue;
                ++Creates;
                if (!Part)
                    Part = &Doc->Node[i];
            }
        }
        if (Creates > 1)
        {
            AuLogf(C, "autounattend.xml: DiskConfiguration: %u partitions are created, setup builds one: the layout is not used", Creates);
            Layout = FALSE;
        }
        else if (Creates == 1)
        {
            PCSTR Type = AuKidText(C, Part, "Type", NULL);

            if (Type && _stricmp(Type, "Primary"))
            {
                AuLogf(C, "autounattend.xml: DiskConfiguration: a partition of type \"%.20s\" (only Primary is built): the layout is not used", Type);
                Layout = FALSE;
            }
        }
        WipeText = AuKidText(C, Disk, "WillWipeDisk", &WipeNode);
        Wipe = WipeNode && AuIsTrue(WipeText);
        if (!Layout)
        {
            AuFinishDisk(C, HaveTarget, FALSE);
            return;
        }
        if (Part && !Wipe)
        {
            /* A partition is created only on a disk the file says may be wiped (WillWipeDisk true) */
            AuLogf(C, "autounattend.xml: DiskConfiguration: a partition is to be created but WillWipeDisk is not true: not partitioning");
            Part = NULL;
            Create = NULL;
        }
        if (Part && !DiskIdPresent)
        {
            AuLogf(C, "autounattend.xml: DiskConfiguration: the disk has no DiskID: not partitioning");
            Part = NULL;
            Create = NULL;
        }
        if (Part)
        {
            PCSTR SizeText, Ext;
            AU_NODE *SizeNode, *ExtNode;

            Chosen = TRUE;
            Create->Used = TRUE;
            Part->Used = TRUE;
            SizeText = AuKidText(C, Part, "Size", &SizeNode);
            Ext = AuKidText(C, Part, "Extend", &ExtNode);
            (void)AuKidText(C, Part, "Order", NULL);
            AuPut(C, "Unattend", "AutoPartition", "1", TRUE, FALSE, AuIndex(Doc, Part));
            if (!(ExtNode && AuIsTrue(Ext)) && SizeNode && AuIsNumber(SizeText, 2000000, &Size) && Size)
                AuPut(C, "Unattend", "PartitionSizeMB", SizeText, TRUE, FALSE, AuIndex(Doc, SizeNode));
            else if (SizeNode && !AuIsNumber(SizeText, 2000000, &Size))
                AuLogf(C, "autounattend.xml: partition Size \"%.20s\" is not a number of MB: not used", SizeText);
            if (!DiskGiven)
            {
                CHAR Num[12];
                RtlStringCchPrintfA(Num, sizeof(Num), "%lu", DiskIdV);
                AuPut(C, "Unattend", "DestinationDiskNumber", Num, TRUE, FALSE, AuIndex(Doc, Part));
            }
            /* A partition that is to be CREATED: the engine must not find an existing partition by the number (partition 1
             * of a disk that has one would be used, and formatted): 0 names none, so the free space of the disk is used. */
            if (!PartGiven)
                AuPut(C, "Unattend", "DestinationPartitionNumber", "0", TRUE, FALSE, AuIndex(Doc, Part));
        }
        if (Modify && (Chosen || HaveTarget))
        {
            for (i = Modify->FirstChild; i >= 0; i = Doc->Node[i].NextSibling)
            {
                AU_NODE *M = &Doc->Node[i];
                PCSTR Pid, Fmt;
                AU_NODE *FmtNode;
                ULONG v;

                if (strcmp(M->Name, "ModifyPartition"))
                    continue;
                (void)AuKidText(C, M, "Order", NULL);
                Pid = AuKidText(C, M, "PartitionID", NULL);
                if (!Pid || !AuIsNumber(Pid, 255, &v) || v != PartId)
                    continue;
                Modify->Used = TRUE;
                M->Used = TRUE;
                Fmt = AuKidText(C, M, "Format", &FmtNode);
                if (FmtNode)
                {
                    if (!_stricmp(Fmt, "NTFS"))
                        AuPut(C, "Unattend", "FsType", "NTFS", TRUE, FALSE, AuIndex(Doc, FmtNode));
                    else if (!_stricmp(Fmt, "FAT32") || !_stricmp(Fmt, "FAT"))
                        AuPut(C, "Unattend", "FsType", "FAT", TRUE, FALSE, AuIndex(Doc, FmtNode));
                    else
                        AuLogf(C, "autounattend.xml: Format \"%.20s\" is not NTFS or FAT32: the default file system stays", Fmt);
                    AuPut(C, "Unattend", "FormatPartition", "1", TRUE, FALSE, AuIndex(Doc, FmtNode));
                }
            }
        }
        else if (Part)
            AuPut(C, "Unattend", "FormatPartition", "1", TRUE, FALSE, AuIndex(Doc, Part));
        AuFinishDisk(C, HaveTarget, Chosen);
    }
}

static int
AuCmdCompare(const void *A, const void *B)
{
    const struct { ULONG Order; ULONG Seq; PCSTR Text; } *a = A, *b = B;

    if (a->Order != b->Order)
        return a->Order < b->Order ? -1 : 1;
    return a->Seq < b->Seq ? -1 : a->Seq > b->Seq ? 1 : 0;
}

/* OUTPUT ********************************************************************/

typedef struct _AU_OUT
{
    PCHAR Buf;
    ULONG Len, Cap;
    BOOLEAN Failed;
} AU_OUT;

static VOID
AuOut(AU_OUT *O, PCSTR Text)
{
    ULONG n = (ULONG)strlen(Text);

    if (O->Failed)
        return;
    if (O->Len + n + 1 > O->Cap)
    {
        PCHAR New;
        ULONG Cap = O->Cap ? O->Cap * 2 : 4096;

        while (Cap < O->Len + n + 1)
            Cap *= 2;
        if (Cap > AU_MAX_OUTPUT)
        {
            O->Failed = TRUE;
            return;
        }
        New = RtlAllocateHeap(RtlGetProcessHeap(), 0, Cap);
        if (!New)
        {
            O->Failed = TRUE;
            return;
        }
        if (O->Buf)
        {
            RtlCopyMemory(New, O->Buf, O->Len);
            /* the text may hold passwords: the old buffer is wiped before it is freed */
            RtlSecureZeroMemory(O->Buf, O->Len);
            RtlFreeHeap(RtlGetProcessHeap(), 0, O->Buf);
        }
        O->Buf = New;
        O->Cap = Cap;
    }
    RtlCopyMemory(O->Buf + O->Len, Text, n);
    O->Len += n;
    O->Buf[O->Len] = 0;
}

static VOID
AuEmitSection(AU_CTX *C, AU_OUT *O, PCSTR Section)
{
    ULONG i;
    BOOLEAN Any = FALSE;

    for (i = 0; i < C->KvCount; ++i)
    {
        AU_KV *Kv = &C->Kv[i];

        if (_stricmp(Kv->Section, Section))
            continue;
        if (!Any)
        {
            AuOut(O, "["), AuOut(O, Section), AuOut(O, "]\r\n");
            if (!_stricmp(Section, "Unattend"))
                AuOut(O, "Signature = \"$ReactOS$\"\r\nUnattendSetupEnabled = yes\r\n");
            Any = TRUE;
        }
        AuOut(O, Kv->Key);
        AuOut(O, " = ");
        if (!Kv->Bare)
            AuOut(O, "\"");
        AuOut(O, Kv->Value);
        if (!Kv->Bare)
            AuOut(O, "\"");
        AuOut(O, "\r\n");
    }
}

/* every element nobody used is named in the log */
static VOID
AuLogIgnored(AU_CTX *C)
{
    AU_DOC *Doc = C->Doc;
    ULONG i;

    for (i = 0; i < Doc->NodeCount; ++i)
    {
        CHAR Path[260];

        if (Doc->Node[i].Used)
            continue;
        ++C->IgnoredTotal;
        if (C->IgnoredLogged >= AU_MAX_IGNORED_LOG)
            continue;
        AuPath(Doc, (LONG)i, Path, sizeof(Path));
        AuLogf(C, "autounattend.xml: ignored %.230s", Path);
        ++C->IgnoredLogged;
    }
    if (C->IgnoredTotal > C->IgnoredLogged)
        AuLogf(C, "autounattend.xml: ... and %lu more ignored elements", C->IgnoredTotal - C->IgnoredLogged);
}

static VOID
NTAPI
AuDefaultLog(PCSTR Text)
{
    SetupLogLine(Text);
}

/* PUBLIC ********************************************************************/

NTSTATUS
NTAPI
AutounattendTranslate(
    _In_reads_bytes_(Size) const VOID *Buffer,
    _In_ ULONG Size,
    _In_ PCSTR Architecture,
    _In_opt_ PAU_LOG_ROUTINE LogRoutine,
    _Outptr_ PSTR *InfText,
    _Out_ PULONG InfLength,
    _Out_writes_z_(ErrorChars) PSTR Error,
    _In_ ULONG ErrorChars,
    _Out_opt_ PBOOLEAN NoDestination)
{
    AU_DOC Doc;
    AU_CTX *C = NULL;
    AU_OUT Out;
    ULONG Utf8Size = 0, i;
    PCHAR Utf8 = NULL;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    AU_NODE *Root;
    LONG s;
    HANDLE Heap = RtlGetProcessHeap();

    *InfText = NULL;
    *InfLength = 0;
    if (NoDestination)
        *NoDestination = FALSE;
    if (ErrorChars)
        Error[0] = 0;
    RtlZeroMemory(&Doc, sizeof(Doc));
    RtlZeroMemory(&Out, sizeof(Out));
    Doc.Error = Error;
    Doc.ErrorChars = ErrorChars;

    if (Size == 0)
    {
        AuFail(&Doc, 0, "the file is empty");
        return STATUS_INVALID_PARAMETER;
    }
    if (Size > AU_MAX_FILE)
    {
        AuFail(&Doc, 0, "the file is larger than 1 MB");
        return STATUS_INVALID_PARAMETER;
    }
    if (Size >= 2 && ((((const UCHAR *)Buffer)[0] == 0xFF && ((const UCHAR *)Buffer)[1] == 0xFE) ||
                      (((const UCHAR *)Buffer)[0] == 0xFE && ((const UCHAR *)Buffer)[1] == 0xFF)))
        Doc.Utf16 = TRUE;
    Utf8 = AuToUtf8(&Doc, Buffer, Size, &Utf8Size);
    if (!Utf8)
        return STATUS_INVALID_PARAMETER;

    Doc.Src = Utf8;
    Doc.SrcSize = Utf8Size;
    Doc.Node = RtlAllocateHeap(Heap, 0, sizeof(AU_NODE) * AU_MAX_NODES);
    Doc.PoolSize = Utf8Size * 2 + 65536;
    Doc.Pool = RtlAllocateHeap(Heap, 0, Doc.PoolSize);
    C = RtlAllocateHeap(Heap, HEAP_ZERO_MEMORY, sizeof(*C));
    if (!Doc.Node || !Doc.Pool || !C)
    {
        AuFail(&Doc, 0, "out of memory");
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    if (!AuParseDocument(&Doc))
        goto Done;

    Root = &Doc.Node[0];
    if (Doc.NodeCount == 0 || strcmp(Root->Name, "unattend"))
    {
        AuFail(&Doc, 0, "the root element is not <unattend>");
        goto Done;
    }
    Root->Used = TRUE;

    C->Doc = &Doc;
    C->Arch = Architecture;
    C->Log = LogRoutine ? LogRoutine : AuDefaultLog;

    for (s = Root->FirstChild; s >= 0; s = Doc.Node[s].NextSibling)
    {
        AU_NODE *Settings = &Doc.Node[s];
        LONG c;

        if (strcmp(Settings->Name, "settings"))
            continue;
        Settings->Used = TRUE;
        for (c = Settings->FirstChild; c >= 0; c = Doc.Node[c].NextSibling)
        {
            AU_NODE *Comp = &Doc.Node[c];
            PCSTR Name, Arch;

            if (strcmp(Comp->Name, "component"))
                continue;
            Name = AuAttr(Comp, "name");
            Arch = AuAttr(Comp, "processorArchitecture");
            if (!Name)
                continue;
            if (Arch && Arch[0] && _stricmp(Arch, Architecture) && strcmp(Arch, "*"))
            {
                LONG k;
                CHAR Path[200];

                /* a component of the other architecture: one line for it, its elements are not listed */
                AuPath(&Doc, c, Path, sizeof(Path));
                AuLogf(C, "autounattend.xml: ignored %s (processorArchitecture %.20s, this setup is %s)", Path, Arch, Architecture);
                Comp->Used = TRUE;
                /* mark the whole subtree: nodes are stored in document order, so it is the run of deeper nodes after it */
                for (k = c + 1; k < (LONG)Doc.NodeCount && Doc.Node[k].Depth > Comp->Depth; ++k)
                    Doc.Node[k].Used = TRUE;
                continue;
            }
            if (!strcmp(Name, "Microsoft-Windows-Shell-Setup"))
                Comp->Used = TRUE, AuMapShell(C, Comp);
            else if (!strcmp(Name, "Microsoft-Windows-International-Core") ||
                     !strcmp(Name, "Microsoft-Windows-International-Core-WinPE"))
                Comp->Used = TRUE, AuMapIntl(C, Comp);
            else if (!strcmp(Name, "Microsoft-Windows-Setup"))
                Comp->Used = TRUE, AuMapSetup(C, Comp);
            else if (!strcmp(Name, "Microsoft-Windows-TCPIP"))
                Comp->Used = TRUE, AuMapTcpip(C, Comp);
            else if (!strcmp(Name, "Microsoft-Windows-DNS-Client"))
                Comp->Used = TRUE, AuMapDns(C, Comp);
        }
    }

    /* resolution of what was collected */
    AuResolveLanguage(C);
    if (C->OwnerUserData[0])
        AuPut(C, "Unattend", "FullName", C->OwnerUserData, FALSE, FALSE, C->OwnerUserDataNode);
    if (C->OrgUserData[0])
        AuPut(C, "Unattend", "OrgName", C->OrgUserData, FALSE, FALSE, C->OrgUserDataNode);
    AuResolveDisk(C);

    if (C->HaveAccount)
    {
        CHAR Path[200];

        AuPath(&Doc, C->AccNode, Path, sizeof(Path));
        if (!C->AccName[0])
            AuLogf(C, "autounattend.xml: %s: the account has no Name: not created", Path);
        else if (C->AccGroup[0] && _stricmp(C->AccGroup, "Users") && _stricmp(C->AccGroup, "Administrators"))
            AuLogf(C, "autounattend.xml: %s: the group \"%.30s\" is not Users or Administrators: account not created", Path, C->AccGroup);
        else if (AuPut(C, "UserAccount", "Name", C->AccName, FALSE, FALSE, C->AccNode))
        {
            if (C->AccFull[0])
                AuPut(C, "UserAccount", "FullName", C->AccFull, FALSE, FALSE, C->AccNode);
            AuPut(C, "UserAccount", "Group", C->AccGroup[0] ? C->AccGroup : "Users", TRUE, FALSE, C->AccNode);
            if (C->AccPassword[0])
                AuPut(C, "UserAccount", "Password", C->AccPassword, FALSE, FALSE, C->AccNode);
            C->AccountOk = TRUE;
        }
    }
    if (C->AutoLogonNode)
    {
        CHAR Path[200];

        AuPath(&Doc, C->AutoLogonNode - 1, Path, sizeof(Path));
        if (C->AutoLogonEnabled)
        {
            if (C->AccountOk && !_stricmp(C->AutoLogonUser, C->AccName))
            {
                AuPut(C, "UserAccount", "AutoLogon", "yes", TRUE, FALSE, C->AutoLogonNode - 1);
                if (C->AutoLogonCount[0])
                {
                    if (AuIsNumber(C->AutoLogonCount, 999999, NULL))
                        AuPut(C, "UserAccount", "AutoLogonCount", C->AutoLogonCount, TRUE, FALSE, C->AutoLogonNode - 1);
                    else
                        AuLogf(C, "autounattend.xml: %s: LogonCount is not a number: the engine's count stays", Path);
                }
                if (!C->AccPassword[0] && C->AutoLogonPassword[0])
                    AuPut(C, "UserAccount", "Password", C->AutoLogonPassword, FALSE, TRUE, C->AutoLogonNode - 1);
            }
            else
                AuLogf(C, "autounattend.xml: %s: automatic logon of \"%.30s\" is not mapped (only the one local account that is created can be logged on)",
                       Path, C->AutoLogonUser);
        }
    }

    /* network */
    if (C->NetAddr[0] || C->NetDhcpFalse)
    {
        CHAR Addr[40];
        PSTR Slash;

        if (C->NetAddr[0])
        {
            RtlStringCchCopyA(Addr, sizeof(Addr), C->NetAddr);
            Slash = strchr(Addr, '/');
            if (Slash)
                *Slash++ = 0;
            if (!AuIsIpv4(Addr))
                AuLogf(C, "autounattend.xml: the IpAddress \"%.40s\" is not an IPv4 address (a.b.c.d/nn): ignored, DHCP stays", C->NetAddr);
            else if (AuPut(C, "Network", "IPAddress", Addr, TRUE, FALSE, 0))
            {
                ULONG Prefix;

                AuPut(C, "Network", "Mode", "static", TRUE, FALSE, 0);
                if (Slash && AuIsNumber(Slash, 32, &Prefix))
                    AuPut(C, "Network", "PrefixLength", Slash, TRUE, FALSE, 0);
                else if (Slash)
                    AuLogf(C, "autounattend.xml: the prefix length \"%.10s\" of the address is not 0 to 32: not used", Slash);
                if (C->NetGateway[0] && !AuIsIpv4(C->NetGateway))
                    AuLogf(C, "autounattend.xml: the gateway \"%.40s\" is not an IPv4 address: ignored", C->NetGateway);
                else if (C->NetGateway[0])
                    AuPut(C, "Network", "Gateway", C->NetGateway, TRUE, FALSE, 0);
                if (C->NetDns[0])
                {
                    /* every server of the list must be an address */
                    CHAR List[AU_VALUE_SIZE], *Tok, *Ctx;
                    CHAR Good[AU_VALUE_SIZE];

                    RtlStringCchCopyA(List, sizeof(List), C->NetDns);
                    Good[0] = 0;
                    for (Tok = List; Tok && *Tok;)
                    {
                        Ctx = strstr(Tok, ", ");
                        if (Ctx)
                            *Ctx = 0;
                        if (AuIsIpv4(Tok))
                        {
                            if (Good[0])
                                RtlStringCchCatA(Good, sizeof(Good), ", ");
                            RtlStringCchCatA(Good, sizeof(Good), Tok);
                        }
                        else
                            AuLogf(C, "autounattend.xml: the DNS server \"%.40s\" is not an IPv4 address: ignored", Tok);
                        Tok = Ctx ? Ctx + 2 : NULL;
                    }
                    if (Good[0])
                        AuPut(C, "Network", "DNS", Good, FALSE, FALSE, 0);
                }
            }
        }
        else
            AuLogf(C, "autounattend.xml: DhcpEnabled is false but no IpAddress is given: DHCP stays");
    }

    AuLogIgnored(C);

    /* the answer text */
    AuEmitSection(C, &Out, "Unattend");
    if (!Out.Buf || !strstr(Out.Buf, "[Unattend]"))
    {
        AuOut(&Out, "[Unattend]\r\nSignature = \"$ReactOS$\"\r\nUnattendSetupEnabled = yes\r\n");
    }
    AuEmitSection(C, &Out, "UserAccount");
    AuEmitSection(C, &Out, "Network");
    AuEmitSection(C, &Out, "Display");
    if (C->CmdCount)
    {
        ULONG n = 0;

        qsort(C->Cmd, C->CmdCount, sizeof(C->Cmd[0]), AuCmdCompare);
        for (i = 0; i < C->CmdCount; ++i)
        {
            PCSTR T = C->Cmd[i].Text;
            ULONG k, Quotes = 0;
            BOOLEAN Bad = FALSE;

            for (k = 0; T[k]; ++k)
            {
                UCHAR ch = (UCHAR)T[k];
                if (ch < 0x20 || ch > 0x7E)
                    Bad = TRUE;
                if (ch == '"')
                    ++Quotes;
            }
            if (Bad || (Quotes & 1) || k > 4000 || T[0] == '[' || T[0] == ';')
            {
                AuLogf(C, "autounattend.xml: first-logon command %lu cannot be passed on (non-ASCII or control characters, an odd number of double quotes, a leading [ or ;, or more than 4000 characters): not used", C->Cmd[i].Order);
                continue;
            }
            if (!n++)
                AuOut(&Out, "[FirstLogon]\r\n");
            AuOut(&Out, T);
            AuOut(&Out, "\r\n");
        }
    }
    if (Out.Failed || !Out.Buf)
    {
        AuFail(&Doc, 0, "the translated answer text is too large");
        Status = STATUS_NO_MEMORY;
        goto Done;
    }
    *InfText = Out.Buf;
    *InfLength = Out.Len;
    Out.Buf = NULL;
    if (NoDestination)
        *NoDestination = !C->DiskChosen;
    Status = STATUS_SUCCESS;

Done:
    if (Out.Buf)
    {
        RtlSecureZeroMemory(Out.Buf, Out.Len);
        RtlFreeHeap(Heap, 0, Out.Buf);
    }
    /* the file may hold passwords: every copy is wiped before it is freed (the context, the pool of strings, the
     * UTF-8 text); the returned answer text is the caller's */
    if (C)
    {
        RtlSecureZeroMemory(C, sizeof(*C));
        RtlFreeHeap(Heap, 0, C);
    }
    if (Doc.Pool)
    {
        RtlSecureZeroMemory(Doc.Pool, Doc.PoolSize);
        RtlFreeHeap(Heap, 0, Doc.Pool);
    }
    if (Doc.Node)
        RtlFreeHeap(Heap, 0, Doc.Node);
    if (Utf8)
    {
        RtlSecureZeroMemory(Utf8, Utf8Size);
        RtlFreeHeap(Heap, 0, Utf8);
    }
    if (Status == STATUS_INVALID_PARAMETER && ErrorChars && !Error[0])
        RtlStringCchCopyA(Error, ErrorChars, "the file cannot be used");
    return Status;
}

VOID
NTAPI
AutounattendFree(
    _In_ PSTR InfText)
{
    if (InfText)
        RtlFreeHeap(RtlGetProcessHeap(), 0, InfText);
}
