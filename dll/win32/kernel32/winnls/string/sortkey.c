/*
 * Unicode sort key generation
 *
 * Copyright 2003 Dmitry Timoshkov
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
#include "wine/unicode.h"

#ifdef __REACTOS__
#define get_char_typeW(x) iswctype((x) >> 8, (x) & 0xFF)
#endif
extern unsigned int wine_decompose( WCHAR ch, WCHAR *dst, unsigned int dstlen );
extern const unsigned int collation_table[];

/*
 * flags - normalization NORM_* flags
 *
 * FIXME: 'variable' flag not handled
 */
int wine_get_sortkey(int flags, const WCHAR *src, int srclen, char *dst, int dstlen)
{
    WCHAR dummy[4]; /* no decomposition is larger than 4 chars */
    int key_len[4];
    char *key_ptr[4];
    const WCHAR *src_save = src;
    int srclen_save = srclen;

    key_len[0] = key_len[1] = key_len[2] = key_len[3] = 0;
    for (; srclen; srclen--, src++)
    {
        unsigned int i, decomposed_len = 1;/*wine_decompose(*src, dummy, 4);*/
        dummy[0] = *src;
        if (decomposed_len)
        {
            for (i = 0; i < decomposed_len; i++)
            {
                WCHAR wch = dummy[i];
                unsigned int ce;

                /* tests show that win2k just ignores NORM_IGNORENONSPACE,
                 * and skips white space and punctuation characters for
                 * NORM_IGNORESYMBOLS.
                 */
                if ((flags & NORM_IGNORESYMBOLS) && (get_char_typeW(wch) & (C1_PUNCT | C1_SPACE)))
                    continue;

                if (flags & NORM_IGNORECASE) wch = tolowerW(wch);

                ce = collation_table[collation_table[wch >> 8] + (wch & 0xff)];
                if (ce != (unsigned int)-1)
                {
                    if (ce >> 16) key_len[0] += 2;
                    if ((ce >> 8) & 0xff) key_len[1]++;
                    if ((ce >> 4) & 0x0f) key_len[2]++;
                    if (ce & 1)
                    {
                        if (wch >> 8) key_len[3]++;
                        key_len[3]++;
                    }
                }
                else
                {
                    key_len[0] += 2;
                    if (wch >> 8) key_len[0]++;
                    if (wch & 0xff) key_len[0]++;
		}
            }
        }
    }

    if (!dstlen) /* compute length */
        /* 4 * '\1' + 1 * '\0' + key length */
        return key_len[0] + key_len[1] + key_len[2] + key_len[3] + 4 + 1;

    if (dstlen < key_len[0] + key_len[1] + key_len[2] + key_len[3] + 4 + 1)
        return 0; /* overflow */

    src = src_save;
    srclen = srclen_save;

    key_ptr[0] = dst;
    key_ptr[1] = key_ptr[0] + key_len[0] + 1;
    key_ptr[2] = key_ptr[1] + key_len[1] + 1;
    key_ptr[3] = key_ptr[2] + key_len[2] + 1;

    for (; srclen; srclen--, src++)
    {
        unsigned int i, decomposed_len = 1;/*wine_decompose(*src, dummy, 4);*/
        dummy[0] = *src;
        if (decomposed_len)
        {
            for (i = 0; i < decomposed_len; i++)
            {
                WCHAR wch = dummy[i];
                unsigned int ce;

                /* tests show that win2k just ignores NORM_IGNORENONSPACE,
                 * and skips white space and punctuation characters for
                 * NORM_IGNORESYMBOLS.
                 */
                if ((flags & NORM_IGNORESYMBOLS) && (get_char_typeW(wch) & (C1_PUNCT | C1_SPACE)))
                    continue;

                if (flags & NORM_IGNORECASE) wch = tolowerW(wch);

                ce = collation_table[collation_table[wch >> 8] + (wch & 0xff)];
                if (ce != (unsigned int)-1)
                {
                    WCHAR key;
                    if ((key = ce >> 16))
                    {
                        *key_ptr[0]++ = key >> 8;
                        *key_ptr[0]++ = key & 0xff;
                    }
                    /* make key 1 start from 2 */
                    if ((key = (ce >> 8) & 0xff)) *key_ptr[1]++ = key + 1;
                    /* make key 2 start from 2 */
                    if ((key = (ce >> 4) & 0x0f)) *key_ptr[2]++ = key + 1;
                    /* key 3 is always a character code */
                    if (ce & 1)
                    {
                        if (wch >> 8) *key_ptr[3]++ = wch >> 8;
                        if (wch & 0xff) *key_ptr[3]++ = wch & 0xff;
                    }
                }
                else
                {
                    *key_ptr[0]++ = 0xff;
                    *key_ptr[0]++ = 0xfe;
                    if (wch >> 8) *key_ptr[0]++ = wch >> 8;
                    if (wch & 0xff) *key_ptr[0]++ = wch & 0xff;
                }
            }
        }
    }

    *key_ptr[0] = '\1';
    *key_ptr[1] = '\1';
    *key_ptr[2] = '\1';
    *key_ptr[3]++ = '\1';
    *key_ptr[3] = 0;

    return key_ptr[3] - dst;
}

static inline int compare_unicode_weights(int flags, const WCHAR *str1, int len1,
                                          const WCHAR *str2, int len2)
{
    unsigned int ce1, ce2;
    int ret;

    /* 32-bit collation element table format:
     * unicode weight - high 16 bit, diacritic weight - high 8 bit of low 16 bit,
     * case weight - high 4 bit of low 8 bit.
     */
    while (len1 > 0 && len2 > 0)
    {
        if (flags & NORM_IGNORESYMBOLS)
        {
            int skip = 0;
            /* FIXME: not tested */
            if (get_char_typeW(*str1) & (C1_PUNCT | C1_SPACE))
            {
                str1++;
                len1--;
                skip = 1;
            }
            if (get_char_typeW(*str2) & (C1_PUNCT | C1_SPACE))
            {
                str2++;
                len2--;
                skip = 1;
            }
            if (skip) continue;
        }

       /* hyphen and apostrophe are treated differently depending on
        * whether SORT_STRINGSORT specified or not
        */
        if (!(flags & SORT_STRINGSORT))
        {
            if (*str1 == '-' || *str1 == '\'')
            {
                if (*str2 != '-' && *str2 != '\'')
                {
                    str1++;
                    len1--;
                    continue;
                }
            }
            else if (*str2 == '-' || *str2 == '\'')
            {
                str2++;
                len2--;
                continue;
            }
        }

        ce1 = collation_table[collation_table[*str1 >> 8] + (*str1 & 0xff)];
        ce2 = collation_table[collation_table[*str2 >> 8] + (*str2 & 0xff)];

        if (ce1 != (unsigned int)-1 && ce2 != (unsigned int)-1)
            ret = (ce1 >> 16) - (ce2 >> 16);
        else
            ret = *str1 - *str2;

        if (ret) return ret;

        str1++;
        str2++;
        len1--;
        len2--;
    }
    while (len1 && !*str1)
    {
        str1++;
        len1--;
    }
    while (len2 && !*str2)
    {
        str2++;
        len2--;
    }
    return len1 - len2;
}

static inline int compare_diacritic_weights(int flags, const WCHAR *str1, int len1,
                                            const WCHAR *str2, int len2)
{
    unsigned int ce1, ce2;
    int ret;

    /* 32-bit collation element table format:
     * unicode weight - high 16 bit, diacritic weight - high 8 bit of low 16 bit,
     * case weight - high 4 bit of low 8 bit.
     */
    while (len1 > 0 && len2 > 0)
    {
        if (flags & NORM_IGNORESYMBOLS)
        {
            int skip = 0;
            /* FIXME: not tested */
            if (get_char_typeW(*str1) & (C1_PUNCT | C1_SPACE))
            {
                str1++;
                len1--;
                skip = 1;
            }
            if (get_char_typeW(*str2) & (C1_PUNCT | C1_SPACE))
            {
                str2++;
                len2--;
                skip = 1;
            }
            if (skip) continue;
        }

        ce1 = collation_table[collation_table[*str1 >> 8] + (*str1 & 0xff)];
        ce2 = collation_table[collation_table[*str2 >> 8] + (*str2 & 0xff)];

        if (ce1 != (unsigned int)-1 && ce2 != (unsigned int)-1)
            ret = ((ce1 >> 8) & 0xff) - ((ce2 >> 8) & 0xff);
        else
            ret = *str1 - *str2;

        if (ret) return ret;

        str1++;
        str2++;
        len1--;
        len2--;
    }
    while (len1 && !*str1)
    {
        str1++;
        len1--;
    }
    while (len2 && !*str2)
    {
        str2++;
        len2--;
    }
    return len1 - len2;
}

#ifdef __REACTOS__
/* The zero of each run of ten decimal digits that has the weights of the ASCII digits in the collation table */
static const WCHAR digit_zeroes[] =
{
    0x0660, 0x06f0, 0x0966, 0x09e6, 0x0a66, 0x0ae6, 0x0b66, 0x0c66, 0x0ce6, 0x0d66, 0x0e50, 0x0ed0, 0x0f20, 0x1040,
    0x17e0, 0x1810, 0xff10
};

#define FULLWIDTH_ZERO 0xff10

/* The case weight of the ASCII digits (the table has weight 2 for the full width ones) */
#define ASCII_DIGIT_CASE_WEIGHT 1

/* The digits of other scripts weigh as the ASCII digit of their value. What tells them apart from it, and from each
 * other, is a last weight: 0 for ASCII digits and for every other character, the character for a digit of another
 * script. Measured on Windows 10: this weight is compared at the level of the diacritics, before the
 * case and width weights (Arabic-Indic digits are greater than full width ones, which are greater than ASCII ones) and
 * NORM_IGNORENONSPACE takes it away (the caller does not compare it then).
 *
 * The second kind, compared after the case weights: the full width digits, and the superscript, subscript and
 * circled digits. They weigh as the ASCII digit of their value in the table, and NORM_IGNORECASE does not make them
 * equal to it (the ones one, two and the circled one are greater than the ASCII digit with NORM_IGNORECASE; the other
 * characters of these families were not measured one by one, the whole family is treated alike). A full
 * width digit weighs as the ASCII one when the width is ignored (measured: also with LINGUISTIC_IGNORECASE). */
static inline int digit_variant(WCHAR ch)
{
    return ch == 0x00b2 || ch == 0x00b3 || ch == 0x00b9 || ch == 0x2070 || (ch >= 0x2074 && ch <= 0x2079) ||
           (ch >= 0x2080 && ch <= 0x2089) || (ch >= 0x2460 && ch <= 0x2468);
}

static inline int digit_script_weight(int flags, WCHAR ch, int width_level)
{
    unsigned int i;

    if (width_level && digit_variant(ch))
        return ch;

    if (ch < digit_zeroes[0])
        return 0;

    for (i = 0; i < sizeof(digit_zeroes) / sizeof(digit_zeroes[0]); i++)
    {
        if (ch >= digit_zeroes[i] && ch <= digit_zeroes[i] + 9)
        {
            int full_width = digit_zeroes[i] == FULLWIDTH_ZERO;

            if (full_width != width_level)
                return 0;
            if (full_width && (flags & (NORM_IGNOREWIDTH | 0x10 /* LINGUISTIC_IGNORECASE */)))
                return 0;
            return ch;
        }
    }
    return 0;
}

/* The weight difference of two characters at one position, at a level (the meaning of the level is the caller's) */
typedef int (*digit_pair_fn)(int flags, int level, WCHAR ch1, WCHAR ch2);

/* length_decides: when the strings are equal as far as the shorter goes, the difference of the lengths is the result
 * (the last step of a comparison, as in the other compare_*_weights functions). The steps that come before the case
 * weights must not say it: the case weights, which come after them, decide first (a string against the same string with
 * a hyphen put in, with NORM_IGNORENONSPACE and without NORM_IGNORECASE, changed its sign because of that) */
static inline int compare_digit_script_weights(digit_pair_fn pair, int flags, int level, BOOL length_decides,
                                               const WCHAR *str1, int len1, const WCHAR *str2, int len2)
{
    int ret;

    while (len1 > 0 && len2 > 0)
    {
        if (flags & NORM_IGNORESYMBOLS)
        {
            int skip = 0;
            if (get_char_typeW(*str1) & (C1_PUNCT | C1_SPACE))
            {
                str1++;
                len1--;
                skip = 1;
            }
            if (get_char_typeW(*str2) & (C1_PUNCT | C1_SPACE))
            {
                str2++;
                len2--;
                skip = 1;
            }
            if (skip) continue;
        }

        ret = pair(flags, level, *str1, *str2);
        if (ret) return ret;

        str1++;
        str2++;
        len1--;
        len2--;
    }
    while (len1 && !*str1)
    {
        str1++;
        len1--;
    }
    while (len2 && !*str2)
    {
        str2++;
        len2--;
    }
    return length_decides ? len1 - len2 : 0;
}
#endif /* __REACTOS__ */

/* A pair of characters that the case weights leave to a later level (NULL: none) */
typedef int (*case_skip_fn)(int flags, WCHAR ch1, WCHAR ch2);

static inline int compare_case_weights(case_skip_fn skip_pair, int flags, const WCHAR *str1, int len1,
                                       const WCHAR *str2, int len2)
{
    unsigned int ce1, ce2;
    int ret;

    /* 32-bit collation element table format:
     * unicode weight - high 16 bit, diacritic weight - high 8 bit of low 16 bit,
     * case weight - high 4 bit of low 8 bit.
     */
    while (len1 > 0 && len2 > 0)
    {
        if (flags & NORM_IGNORESYMBOLS)
        {
            int skip = 0;
            /* FIXME: not tested */
            if (get_char_typeW(*str1) & (C1_PUNCT | C1_SPACE))
            {
                str1++;
                len1--;
                skip = 1;
            }
            if (get_char_typeW(*str2) & (C1_PUNCT | C1_SPACE))
            {
                str2++;
                len2--;
                skip = 1;
            }
            if (skip) continue;
        }

        if (skip_pair && skip_pair(flags, *str1, *str2))
        {
            str1++;
            str2++;
            len1--;
            len2--;
            continue;
        }

        ce1 = collation_table[collation_table[*str1 >> 8] + (*str1 & 0xff)];
        ce2 = collation_table[collation_table[*str2 >> 8] + (*str2 & 0xff)];

        if (ce1 != (unsigned int)-1 && ce2 != (unsigned int)-1)
        {
            ret = ((ce1 >> 4) & 0x0f) - ((ce2 >> 4) & 0x0f);
#ifdef __REACTOS__
            /* The width of a full width digit does not count when the width is ignored */
            if (ret && (flags & NORM_IGNOREWIDTH))
            {
                int w1 = (ce1 >> 4) & 0x0f, w2 = (ce2 >> 4) & 0x0f;

                if (*str1 >= FULLWIDTH_ZERO && *str1 <= FULLWIDTH_ZERO + 9) w1 = ASCII_DIGIT_CASE_WEIGHT;
                if (*str2 >= FULLWIDTH_ZERO && *str2 <= FULLWIDTH_ZERO + 9) w2 = ASCII_DIGIT_CASE_WEIGHT;
                ret = w1 - w2;
            }
#endif
        }
        else
            ret = *str1 - *str2;

        if (ret) return ret;

        str1++;
        str2++;
        len1--;
        len2--;
    }
    while (len1 && !*str1)
    {
        str1++;
        len1--;
    }
    while (len2 && !*str2)
    {
        str2++;
        len2--;
    }
    return len1 - len2;
}

/*
 * The number of characters at the start of both strings that are the same. Strings that are equal up to
 * there need no table lookup for those characters: the three passes compare character n of one string with
 * character n of the other, a skipped character (symbol, hyphen or apostrophe) only moves the two strings
 * apart when the characters at the same position differ, and equal characters give no difference in any
 * pass. The result of the comparison is therefore the one of what follows the common start.
 */
static inline int count_equal_prefix(const WCHAR *str1, const WCHAR *str2, int len)
{
    int i = 0;
    const int step = (int)(sizeof(ULONG_PTR) / sizeof(WCHAR));

    /* Strings that differ at the first character are the common case of a search */
    if (len <= 0 || str1[0] != str2[0])
        return 0;

    while (len - i >= step)
    {
        ULONG_PTR a, b;

        memcpy(&a, str1 + i, sizeof(a));
        memcpy(&b, str2 + i, sizeof(b));
        if (a != b) break;
        i += step;
    }
    while (i < len && str1[i] == str2[i]) i++;
    return i;
}

/* SORT_DIGITSASNUMBERS: the level is the width level of digit_script_weight */
static int digits_mode_pair(int flags, int width_level, WCHAR ch1, WCHAR ch2)
{
    return digit_script_weight(flags, ch1, width_level) - digit_script_weight(flags, ch2, width_level);
}

/* ignore_digit_script: the script of a digit does not count (an option of the SORT_DIGITSASNUMBERS comparison, passed
 * as a parameter: no flag bit is free, the caller's flags are all public ones) */
static int compare_string(int flags, BOOL ignore_digit_script, const WCHAR *str1, int len1,
                          const WCHAR *str2, int len2)
{
    int ret;
    int same;

    same = count_equal_prefix(str1, str2, len1 < len2 ? len1 : len2);
    if (same)
    {
        str1 += same;
        str2 += same;
        len1 -= same;
        len2 -= same;
    }

    ret = compare_unicode_weights(flags, str1, len1, str2, len2);
    if (!ret)
    {
        if (!(flags & NORM_IGNORENONSPACE))
            ret = compare_diacritic_weights(flags, str1, len1, str2, len2);
#ifdef __REACTOS__
        /* Nothing in the table tells a digit of another script from the ASCII digit of its value (the level of the
           diacritics, see digit_script_weight) */
        if (!ret && !ignore_digit_script)
            ret = compare_digit_script_weights(digits_mode_pair, flags, FALSE, TRUE, str1, len1, str2, len2);
#endif
        if (!ret && !(flags & NORM_IGNORECASE))
            ret = compare_case_weights(NULL, flags, str1, len1, str2, len2);
#ifdef __REACTOS__
        /* nor a full width, superscript, subscript or circled digit from it */
        if (!ret)
            ret = compare_digit_script_weights(digits_mode_pair, flags, TRUE, TRUE, str1, len1, str2, len2);
#endif
    }
    return ret;
}

#ifdef __REACTOS__
/*
 * The comparison without SORT_DIGITSASNUMBERS of digits of other scripts and of the full width, superscript, subscript
 * and circled digits. Windows 10 was measured for these characters only:
 *   digit one:   1 (ASCII), U+00B9 (superscript), U+2081 (subscript), U+2460 (circled), U+FF11 (full width),
 *                U+0661, U+06F1, U+0967 (Arabic-Indic, Extended Arabic-Indic, Devanagari)
 *   digit two:   the same family (U+00B2, U+2082, U+2461, U+FF12, U+0662, U+06F2, U+0968)
 *   digit three: 3, U+FF13, U+0663, U+06F3, U+0969
 * and for these flags only (wine flags; LINGUISTIC_IGNORECASE comes with NORM_IGNORECASE):
 *   set A: none, NORM_IGNORECASE, LINGUISTIC_IGNORECASE (0x10), NORM_IGNORESYMBOLS, SORT_STRINGSORT, NORM_IGNOREWIDTH;
 *   set B: NORM_IGNORENONSPACE, LINGUISTIC_IGNOREDIACRITIC, and there only the script digits against the ASCII digit.
 * A pair of these characters (the same digit) in one of these flag sets gets the weights below, which are the measured
 * results. Every other pair (other characters of the families, other flags, a pair that was not measured) keeps the
 * weight it had before: the character of a full width or script digit, 0 for everything else (digit_script_weight).
 *
 * Levels, in the order of the comparison: the script of the digit ("a" + Arabic-Indic two is greater than "A2"
 * whatever the case flags say, so this comes before the case weights), the case weights, then the variant of the digit
 * (width, subscript, circled, superscript), then the old weight of the pairs that were not measured.
 */
enum { DIGIT_ASCII = 1, DIGIT_FULL, DIGIT_SUB, DIGIT_CIRC, DIGIT_SUP, DIGIT_SCRIPT };
enum { PLAIN_SCRIPT, PLAIN_VARIANT, PLAIN_OLD };

static const struct { WCHAR ch; unsigned char value; unsigned char kind; } measured_digits[] =
{
    { '1', 1, DIGIT_ASCII }, { 0x00b9, 1, DIGIT_SUP }, { 0x2081, 1, DIGIT_SUB }, { 0x2460, 1, DIGIT_CIRC },
    { 0xff11, 1, DIGIT_FULL }, { 0x0661, 1, DIGIT_SCRIPT }, { 0x06f1, 1, DIGIT_SCRIPT }, { 0x0967, 1, DIGIT_SCRIPT },
    { '2', 2, DIGIT_ASCII }, { 0x00b2, 2, DIGIT_SUP }, { 0x2082, 2, DIGIT_SUB }, { 0x2461, 2, DIGIT_CIRC },
    { 0xff12, 2, DIGIT_FULL }, { 0x0662, 2, DIGIT_SCRIPT }, { 0x06f2, 2, DIGIT_SCRIPT }, { 0x0968, 2, DIGIT_SCRIPT },
    { '3', 3, DIGIT_ASCII }, { 0xff13, 3, DIGIT_FULL }, { 0x0663, 3, DIGIT_SCRIPT }, { 0x06f3, 3, DIGIT_SCRIPT },
    { 0x0969, 3, DIGIT_SCRIPT }
};

static BOOL measured_digit(WCHAR ch, int *value, int *kind)
{
    unsigned int i;

    for (i = 0; i < sizeof(measured_digits) / sizeof(measured_digits[0]); i++)
    {
        if (measured_digits[i].ch == ch)
        {
            *value = measured_digits[i].value;
            *kind = measured_digits[i].kind;
            return TRUE;
        }
    }
    return FALSE;
}

/* 1: set A, 2: set B, 0: no measured flags */
static int measured_flag_set(int flags)
{
    int relevant = flags & (NORM_IGNORECASE | NORM_IGNORENONSPACE | NORM_IGNORESYMBOLS | 0x10 | 0x20 | SORT_STRINGSORT |
                            NORM_IGNOREKANATYPE | NORM_IGNOREWIDTH | NORM_LINGUISTIC_CASING | 0x10000000);

    switch (relevant)
    {
        case 0:
        case NORM_IGNORECASE:
        case NORM_IGNORECASE | 0x10:
        case NORM_IGNORESYMBOLS:
        case SORT_STRINGSORT:
        case NORM_IGNOREWIDTH:
            return 1;
        case NORM_IGNORENONSPACE:
        case NORM_IGNORENONSPACE | 0x20:
            return 2;
    }
    return 0;
}

/* The rank of a digit that is no script digit, at the level of the variants */
static int digit_variant_rank(int flags, int kind)
{
    if (flags & 0x10) /* LINGUISTIC_IGNORECASE: all of them equal to the ASCII digit */
        return 0;
    switch (kind)
    {
        case DIGIT_FULL: return (flags & NORM_IGNOREWIDTH) ? 0 : 1;
        case DIGIT_SUB:  return 2;
        case DIGIT_CIRC: return 3;
        case DIGIT_SUP:  return (flags & NORM_IGNORECASE) ? 3 : 4; /* NORM_IGNORECASE: equal to the circled one */
    }
    return 0;
}

/* The weight a digit had before the measurements: the character of a full width or script digit (a full width one
 * weighs nothing when the width is ignored, also with LINGUISTIC_IGNORECASE), 0 for every other character */
static int old_digit_weight(int flags, WCHAR ch)
{
    unsigned int i;

    if (ch < digit_zeroes[0])
        return 0;
    for (i = 0; i < sizeof(digit_zeroes) / sizeof(digit_zeroes[0]); i++)
    {
        if (ch >= digit_zeroes[i] && ch <= digit_zeroes[i] + 9)
        {
            if (digit_zeroes[i] == FULLWIDTH_ZERO && (flags & (NORM_IGNOREWIDTH | 0x10)))
                return 0;
            return ch;
        }
    }
    return 0;
}

static int plain_digit_pair(int flags, int level, WCHAR ch1, WCHAR ch2)
{
    int v1, v2, k1, k2, set;

    if (ch1 != ch2 && (set = measured_flag_set(flags)) != 0 &&
        measured_digit(ch1, &v1, &k1) && measured_digit(ch2, &v2, &k2) && v1 == v2)
    {
        /* a measured pair */
        BOOL script1 = (k1 == DIGIT_SCRIPT), script2 = (k2 == DIGIT_SCRIPT);

        if (set == 2)
        {
            /* the script digit is equal to the ASCII one; the other pairs were not measured */
            if ((script1 && k2 == DIGIT_ASCII) || (script2 && k1 == DIGIT_ASCII))
                return 0;
        }
        else
        {
            if (level == PLAIN_SCRIPT)
                return (script1 ? ch1 : 0) - (script2 ? ch2 : 0);
            if (level == PLAIN_VARIANT)
                return (script1 || script2) ? 0 : digit_variant_rank(flags, k1) - digit_variant_rank(flags, k2);
            return 0;
        }
    }

    /* the weight it had before: only at the last level */
    if (level != PLAIN_OLD)
        return 0;
    return old_digit_weight(flags, ch1) - old_digit_weight(flags, ch2);
}

/* The case weights of the table do not tell the variants of a measured digit apart the way Windows does (the subscript
 * is below the circled and the superscript one, with or without case): that is left to the level of the variants */
static int plain_case_skip(int flags, WCHAR ch1, WCHAR ch2)
{
    int v1, v2, k1, k2;

    return ch1 != ch2 && measured_flag_set(flags) == 1 && measured_digit(ch1, &v1, &k1) &&
           measured_digit(ch2, &v2, &k2) && v1 == v2 && k1 != DIGIT_SCRIPT && k2 != DIGIT_SCRIPT;
}

/* The passes after the primary weights found no difference (so both strings were read to the end) */
static int compare_plain_tail(int flags, int word1, int word2, const WCHAR *str1, int len1, const WCHAR *str2, int len2)
{
    /* the primary weights skip the hyphens and apostrophes: the string that has more of them is the greater */
    int ret = word1 - word2;

    if (!ret && !(flags & NORM_IGNORENONSPACE))
        ret = compare_diacritic_weights(flags, str1, len1, str2, len2);
    if (!ret)
        ret = compare_digit_script_weights(plain_digit_pair, flags, PLAIN_SCRIPT, FALSE, str1, len1, str2, len2);
    if (!ret && !(flags & NORM_IGNORECASE))
        ret = compare_case_weights(plain_case_skip, flags, str1, len1, str2, len2);
    if (!ret)
        ret = compare_digit_script_weights(plain_digit_pair, flags, PLAIN_VARIANT, FALSE, str1, len1, str2, len2);
    if (!ret)
        ret = compare_digit_script_weights(plain_digit_pair, flags, PLAIN_OLD, TRUE, str1, len1, str2, len2);
    return ret;
}

/* The comparison stops at the first difference of the primary weights and reads no further (the strings may be
 * followed by memory that cannot be read) */
static int skip_equal_prefix(const WCHAR **str1, int *len1, const WCHAR **str2, int *len2)
{
    int same = count_equal_prefix(*str1, *str2, *len1 < *len2 ? *len1 : *len2);

    *str1 += same;
    *str2 += same;
    *len1 -= same;
    *len2 -= same;
    return same;
}

static int compare_plain_core(int flags, const WCHAR *str1, int len1, const WCHAR *str2, int len2)
{
    int ret;

    skip_equal_prefix(&str1, &len1, &str2, &len2);
    ret = compare_unicode_weights(flags, str1, len1, str2, len2);
    if (!ret)
        ret = compare_plain_tail(flags, 0, 0, str1, len1, str2, len2);
    return ret;
}

/*
 * Measured on Windows 10 for the flag sets: none, NORM_IGNORENONSPACE (also as LINGUISTIC_IGNOREDIACRITIC, also with
 * NORM_IGNOREWIDTH) and NORM_IGNORENONSPACE | NORM_IGNORESYMBOLS (also as LINGUISTIC_IGNOREDIACRITIC | NORM_IGNORESYMBOLS),
 * with the same result for en-US and the invariant locale. Only these flag sets (as they reach this file) change; every
 * other flag set keeps the result it had before.
 * - The soft hyphen has no weight in any of the three sets.
 * - With NORM_IGNORENONSPACE the combining marks U+0300..U+036F have no weight.
 * - With NORM_IGNORESYMBOLS (and NORM_IGNORENONSPACE) the hyphen, the apostrophe, the full stop, the space, the
 *   underscore and the zero width space have no weight. The other symbols were not measured and are left as they were.
 * - Without NORM_IGNORESYMBOLS a string with more hyphens and apostrophes than another one of the same primary weights
 *   is the greater one, whether the diacritics are compared or not.
 * Returns the set (0, 2 or 6), -1 for a flag set that was not measured.
 */
static int measured_symbol_set(int flags)
{
    switch (flags)
    {
        case 0: return 0;
        case NORM_IGNORENONSPACE:
        case NORM_IGNORENONSPACE | 0x20:
        case NORM_IGNORENONSPACE | NORM_IGNOREWIDTH: return 2;
        case NORM_IGNORENONSPACE | NORM_IGNORESYMBOLS:
        case NORM_IGNORENONSPACE | NORM_IGNORESYMBOLS | 0x20: return 6;
    }
    return -1;
}

static int symbol_set_drops(int set, WCHAR ch)
{
    if (ch == 0x00ad)
        return 1;
    if (set != 0 && ch >= 0x0300 && ch <= 0x036f)
        return 1;
    if (set == 6)
        return ch == '-' || ch == '\'' || ch == '.' || ch == ' ' || ch == '_' || ch == 0x200b;
    return 0;
}

#define SYMBOL_BUFFER 256

static int copy_without_symbols(int set, const WCHAR *str, int len, WCHAR *buf, int *word)
{
    int i, n = 0;

    *word = 0;
    for (i = 0; i < len; i++)
    {
        if (symbol_set_drops(set, str[i])) continue;
        if (str[i] == '-' || str[i] == '\'') (*word)++;
        buf[n++] = str[i];
    }
    return n;
}

/* The primary weights as compare_unicode_weights gives them, without the characters the set has no weight for */
static int compare_unicode_weights_set(int set, int flags, const WCHAR *str1, int len1, const WCHAR *str2, int len2)
{
    unsigned int ce1, ce2;
    int ret;

    while (len1 > 0 && len2 > 0)
    {
        int skip = 0;

        if (symbol_set_drops(set, *str1)) { str1++; len1--; skip = 1; }
        if (symbol_set_drops(set, *str2)) { str2++; len2--; skip = 1; }
        if (skip) continue;

        if (flags & NORM_IGNORESYMBOLS)
        {
            /* FIXME: not tested */
            if (get_char_typeW(*str1) & (C1_PUNCT | C1_SPACE))
            {
                str1++;
                len1--;
                skip = 1;
            }
            if (get_char_typeW(*str2) & (C1_PUNCT | C1_SPACE))
            {
                str2++;
                len2--;
                skip = 1;
            }
            if (skip) continue;
        }

        /* hyphen and apostrophe: SORT_STRINGSORT is not in a measured flag set */
        if (*str1 == '-' || *str1 == '\'')
        {
            if (*str2 != '-' && *str2 != '\'')
            {
                str1++;
                len1--;
                continue;
            }
        }
        else if (*str2 == '-' || *str2 == '\'')
        {
            str2++;
            len2--;
            continue;
        }

        ce1 = collation_table[collation_table[*str1 >> 8] + (*str1 & 0xff)];
        ce2 = collation_table[collation_table[*str2 >> 8] + (*str2 & 0xff)];

        if (ce1 != (unsigned int)-1 && ce2 != (unsigned int)-1)
            ret = (ce1 >> 16) - (ce2 >> 16);
        else
            ret = *str1 - *str2;

        if (ret) return ret;

        str1++;
        str2++;
        len1--;
        len2--;
    }
    while (len1 && (!*str1 || symbol_set_drops(set, *str1)))
    {
        str1++;
        len1--;
    }
    while (len2 && (!*str2 || symbol_set_drops(set, *str2)))
    {
        str2++;
        len2--;
    }
    return len1 - len2;
}

static int compare_string_plain(int flags, const WCHAR *str1, int len1, const WCHAR *str2, int len2)
{
    WCHAR buf1[SYMBOL_BUFFER], buf2[SYMBOL_BUFFER], *heap1 = NULL, *heap2 = NULL;
    int set = measured_symbol_set(flags), word1, word2, ret;

    if (set < 0)
        return compare_plain_core(flags, str1, len1, str2, len2);

    skip_equal_prefix(&str1, &len1, &str2, &len2);
    ret = compare_unicode_weights_set(set, flags, str1, len1, str2, len2);
    if (ret)
        return ret;

    /* no difference: both strings were read to the end; the other passes compare them without those characters.
     * A string longer than the buffer gets a copy from the local heap; when there is none, the other passes get the
     * strings as they are */
    if (len1 > SYMBOL_BUFFER && !(heap1 = LocalAlloc(LMEM_FIXED, len1 * sizeof(WCHAR))))
        return compare_plain_tail(flags, 0, 0, str1, len1, str2, len2);
    if (len2 > SYMBOL_BUFFER && !(heap2 = LocalAlloc(LMEM_FIXED, len2 * sizeof(WCHAR))))
    {
        if (heap1) LocalFree(heap1);
        return compare_plain_tail(flags, 0, 0, str1, len1, str2, len2);
    }
    len1 = copy_without_symbols(set, str1, len1, heap1 ? heap1 : buf1, &word1);
    len2 = copy_without_symbols(set, str2, len2, heap2 ? heap2 : buf2, &word2);
    ret = compare_plain_tail(flags, word1, word2, heap1 ? heap1 : buf1, len1, heap2 ? heap2 : buf2, len2);
    if (heap1) LocalFree(heap1);
    if (heap2) LocalFree(heap2);
    return ret;
}
#endif /* __REACTOS__ */

int wine_compare_string(int flags, const WCHAR *str1, int len1,
                        const WCHAR *str2, int len2)
{
#ifdef __REACTOS__
    return compare_string_plain(flags, str1, len1, str2, len2);
#else
    return compare_string(flags, FALSE, str1, len1, str2, len2);
#endif
}

#ifdef __REACTOS__
/* The digits of the scripts that SORT_DIGITSASNUMBERS makes numbers. Measured on Windows 10: ASCII, Arabic-Indic,
 * Extended Arabic-Indic, Devanagari, Bengali, Gurmukhi, Thai, Lao, Tibetan, Myanmar, Khmer, Mongolian and full width
 * digits. The digits of the other scripts of digit_zeroes (Gujarati, Oriya, Kannada, Malayalam) were not measured:
 * they stay text, as before. The Telugu digits are numbers: the kernel32 winetest locale.c asserts it (a Telugu run
 * 964 is greater than 98 under SORT_DIGITSASNUMBERS); that is the test's statement, not a measurement of ours. */
static int digits_are_numbers(WCHAR zero)
{
    return zero != 0x0ae6 && zero != 0x0b66 && zero != 0x0ce6 && zero != 0x0d66;
}

/* The value of a decimal digit of a script that is numbers under SORT_DIGITSASNUMBERS, -1 for every other character. */
static int digit_value(WCHAR ch)
{
    unsigned int i;

    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch < digit_zeroes[0])
        return -1;
    for (i = 0; i < sizeof(digit_zeroes) / sizeof(digit_zeroes[0]); i++)
    {
        if (ch >= digit_zeroes[i] && ch <= digit_zeroes[i] + 9)
            return digits_are_numbers(digit_zeroes[i]) ? ch - digit_zeroes[i] : -1;
    }
    return -1;
}

/* The zero of the script of a digit (the digit with the value 0 of the same run of ten), -1 for a character that is no digit */
static int digit_zero(WCHAR ch)
{
    int value = digit_value(ch);

    return value < 0 ? -1 : (int)ch - value;
}

/* The length of the run of digits of one script at the start of the string (digits of another script start another run) */
static int digit_run(const WCHAR *str, int len)
{
    int n = 0, zero = len > 0 ? digit_zero(str[0]) : -1;

    while (n < len && zero >= 0 && digit_zero(str[n]) == zero) n++;
    return n;
}

/* The length of the run of non-digits at the start of the string */
static int non_digit_run(const WCHAR *str, int len)
{
    int n = 0;

    while (n < len && digit_value(str[n]) < 0) n++;
    return n;
}

/*
 * SORT_DIGITSASNUMBERS. The strings are compared in two passes.
 * First pass, primary weights only (case and accents ignored): the text between the runs of digits as without the
 * flag, a run of digits of one script by its value (leading zeros do not count, the run with more significant digits
 * is the greater, a run of another script is another run). The first difference decides. A run against a character
 * that is no digit is decided by the primary weights of what remains.
 * Second pass, when the first finds no difference: the run with more leading zeros is the lesser (measured on
 * Windows: "007" < "7", "01" < "1", "0" > "00"), then the plain comparison of the whole strings (case, accents,
 * the script of the digits).
 * This mode is not lazy: it scans the whole run of non-digits and the whole run of digits (within the counted
 * length) before it compares them, where the plain comparison stops at the first difference. Whether Windows is
 * lazy in this mode is not measured.
 */
int wine_compare_string_digits(int flags, const WCHAR *str1, int len1, const WCHAR *str2, int len2)
{
    const WCHAR *start1 = str1, *start2 = str2;
    int total1 = len1, total2 = len2;
    int primary = flags | NORM_IGNORECASE | NORM_IGNORENONSPACE;
    /* Measured on Windows 10: with NORM_IGNORENONSPACE the digits of the scripts Arabic-Indic, Extended
       Arabic-Indic and Devanagari are equal to the ASCII ones, with LINGUISTIC_IGNOREDIACRITIC (0x20, which reaches this
       function together with NORM_IGNORENONSPACE) they are still greater */
    BOOL whole_ignores_script = (flags & NORM_IGNORENONSPACE) != 0 && !(flags & 0x20 /* LINGUISTIC_IGNOREDIACRITIC */);
    int zero_diff = 0, ret;

    while (len1 > 0 && len2 > 0)
    {
        int d1 = digit_value(*str1) >= 0, d2 = digit_value(*str2) >= 0;

        if (d1 && d2)
        {
            int run1 = digit_run(str1, len1), run2 = digit_run(str2, len2);
            int z1 = 0, z2 = 0, i;

            while (z1 < run1 && digit_value(str1[z1]) == 0) z1++;
            while (z2 < run2 && digit_value(str2[z2]) == 0) z2++;
            if (run1 - z1 != run2 - z2)
                return run1 - z1 < run2 - z2 ? -1 : 1;
            for (i = 0; i < run1 - z1; i++)
            {
                int v1 = digit_value(str1[z1 + i]), v2 = digit_value(str2[z2 + i]);

                if (v1 != v2) return v1 < v2 ? -1 : 1;
            }
            if (!zero_diff && z1 != z2)
                zero_diff = z1 > z2 ? -1 : 1;
            str1 += run1; len1 -= run1;
            str2 += run2; len2 -= run2;
        }
        else if (!d1 && !d2)
        {
            int run1 = non_digit_run(str1, len1), run2 = non_digit_run(str2, len2);
            ret = compare_string(primary, TRUE, str1, run1, str2, run2);
            if (ret) return ret;
            str1 += run1; len1 -= run1;
            str2 += run2; len2 -= run2;
        }
        else
        {
            ret = compare_string(primary, TRUE, str1, len1, str2, len2);
            if (ret) return ret;
            break;
        }
    }
    if (len1 > 0 || len2 > 0)
    {
        ret = compare_string(primary, TRUE, str1, len1, str2, len2);
        if (ret) return ret;
    }

    if (zero_diff) return zero_diff;
    return compare_string(flags, whole_ignores_script, start1, total1, start2, total2);
}

/*
 * The sort key of SORT_DIGITSASNUMBERS (LCMapStringEx with LCMAP_SORTKEY and the flag). Everything here is taken from
 * the keys Windows 10 19045 gave, the keys of "0", "00", "1", "01", "9", "10",
 * "100", "007", "7", "a1", "1a", the Arabic-Indic digit one and twenty digits one:
 *  - a run of digits of one script becomes, in the primary section, 0x0d 0x02, the number of significant digits plus 2,
 *    the significant digits (leading zeros dropped) as nibbles (value plus 2) packed two to a byte, with a nibble 2 in
 *    front when the count is odd, and a terminator byte 0xfe minus the number of leading zeros ("0" counts as one);
 *  - a run of more than 19 significant digits is cut after 19 digits into more such groups (the cut of twenty digits
 *    one is 19 + 1; whether the cut counts from the left is not told by that cell, all its digits are equal);
 *  - the digits of the run stay a single group in the primary section; everything else (letters, the three other
 *    sections, the end bytes) is made as for the key without the flag.
 * Taken over without a second measurement: the Arabic-Indic digit one adds the byte 0x04 to the second section (the
 * measured key has it once for one digit); the same byte per digit for longer runs, and any byte for digits of other
 * scripts, were NOT measured. This implementation puts it per Arabic-Indic digit and nothing for the other scripts.
 */
#define KEY_PUT(sec, b) \
    do { if (key_ptr[sec]) *key_ptr[sec]++ = (char)(b); else key_len[sec]++; } while (0)

static void digits_key_char(int flags, WCHAR wch, char *key_ptr[4], int key_len[4])
{
    unsigned int ce;

    if ((flags & NORM_IGNORESYMBOLS) && (get_char_typeW(wch) & (C1_PUNCT | C1_SPACE)))
        return;

    if (flags & NORM_IGNORECASE) wch = tolowerW(wch);

    ce = collation_table[collation_table[wch >> 8] + (wch & 0xff)];
    if (ce != (unsigned int)-1)
    {
        WCHAR key;

        if ((key = ce >> 16))
        {
            KEY_PUT(0, key >> 8);
            KEY_PUT(0, key & 0xff);
        }
        if ((key = (ce >> 8) & 0xff)) KEY_PUT(1, key + 1);
        if ((key = (ce >> 4) & 0x0f)) KEY_PUT(2, key + 1);
        if (ce & 1)
        {
            if (wch >> 8) KEY_PUT(3, wch >> 8);
            if (wch & 0xff) KEY_PUT(3, wch & 0xff);
        }
    }
    else
    {
        KEY_PUT(0, 0xff);
        KEY_PUT(0, 0xfe);
        if (wch >> 8) KEY_PUT(0, wch >> 8);
        if (wch & 0xff) KEY_PUT(0, wch & 0xff);
    }
}

#define KEY_DIGITS_GROUP 19

static void digits_key_run(const WCHAR *run, int run_len, char *key_ptr[4], int key_len[4])
{
    int zeros = 0, left, i;
    int terminator;

    while (zeros < run_len && digit_value(run[zeros]) == 0) zeros++;
    left = run_len - zeros;
    terminator = 0xfe - (zeros < 0xfc ? zeros : 0xfc);

    /* the digits of the Arabic-Indic script carry a mark in the second section (measured for one digit) */
    if (run[0] >= 0x0660 && run[0] <= 0x0669)
    {
        for (i = 0; i < run_len; i++)
            KEY_PUT(1, 0x04);
    }

    do
    {
        int count = left < KEY_DIGITS_GROUP ? left : KEY_DIGITS_GROUP;
        int nibble = count & 1 ? 1 : 0, byte = nibble ? 2 : 0;

        KEY_PUT(0, 0x0d);
        KEY_PUT(0, 0x02);
        KEY_PUT(0, count + 2);
        for (i = 0; i < count; i++)
        {
            int value = digit_value(run[zeros + (run_len - zeros - left) + i]) + 2;

            if (nibble)
            {
                KEY_PUT(0, (byte << 4) | value);
                nibble = 0;
                byte = 0;
            }
            else
            {
                byte = value;
                nibble = 1;
            }
        }
        KEY_PUT(0, terminator);
        left -= count;
        terminator = 0xfe;
    }
    while (left > 0);
}

static void digits_key_pass(int flags, const WCHAR *src, int srclen, char *key_ptr[4], int key_len[4])
{
    while (srclen > 0)
    {
        if (digit_value(*src) >= 0)
        {
            int run = digit_run(src, srclen);

            digits_key_run(src, run, key_ptr, key_len);
            src += run;
            srclen -= run;
        }
        else
        {
            digits_key_char(flags, *src, key_ptr, key_len);
            src++;
            srclen--;
        }
    }
}

int wine_get_sortkey_digits(int flags, const WCHAR *src, int srclen, char *dst, int dstlen)
{
    char *key_ptr[4] = { NULL, NULL, NULL, NULL };
    int key_len[4] = { 0, 0, 0, 0 };

    digits_key_pass(flags, src, srclen, key_ptr, key_len);

    if (!dstlen) /* compute length */
        return key_len[0] + key_len[1] + key_len[2] + key_len[3] + 4 + 1;

    if (dstlen < key_len[0] + key_len[1] + key_len[2] + key_len[3] + 4 + 1)
        return 0; /* overflow */

    key_ptr[0] = dst;
    key_ptr[1] = key_ptr[0] + key_len[0] + 1;
    key_ptr[2] = key_ptr[1] + key_len[1] + 1;
    key_ptr[3] = key_ptr[2] + key_len[2] + 1;

    digits_key_pass(flags, src, srclen, key_ptr, key_len);

    *key_ptr[0] = '\1';
    *key_ptr[1] = '\1';
    *key_ptr[2] = '\1';
    *key_ptr[3]++ = '\1';
    *key_ptr[3] = 0;

    return key_ptr[3] - dst;
}

#endif /* __REACTOS__ */
