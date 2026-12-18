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
 * other, is this last weight: 0 for ASCII digits and for every other character, the character for a digit of another
 * script. A full width digit weighs as the ASCII one when the width is ignored (measured on Windows 10: also with
 * LINGUISTIC_IGNORECASE) */
static inline int digit_script_weight(int flags, WCHAR ch)
{
    unsigned int i;

    if (ch < digit_zeroes[0])
        return 0;

    for (i = 0; i < sizeof(digit_zeroes) / sizeof(digit_zeroes[0]); i++)
    {
        if (ch >= digit_zeroes[i] && ch <= digit_zeroes[i] + 9)
        {
            if (digit_zeroes[i] == FULLWIDTH_ZERO && (flags & (NORM_IGNOREWIDTH | 0x10 /* LINGUISTIC_IGNORECASE */)))
                return 0;
            return ch;
        }
    }
    return 0;
}

static inline int compare_digit_script_weights(int flags, const WCHAR *str1, int len1,
                                               const WCHAR *str2, int len2)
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

        ret = digit_script_weight(flags, *str1) - digit_script_weight(flags, *str2);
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
#endif /* __REACTOS__ */

static inline int compare_case_weights(int flags, const WCHAR *str1, int len1,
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
        if (!ret && !(flags & NORM_IGNORECASE))
            ret = compare_case_weights(flags, str1, len1, str2, len2);
#ifdef __REACTOS__
        /* Nothing in the table tells a digit of another script from the ASCII digit of its value */
        if (!ret && !ignore_digit_script)
            ret = compare_digit_script_weights(flags, str1, len1, str2, len2);
#endif
    }
    return ret;
}

int wine_compare_string(int flags, const WCHAR *str1, int len1,
                        const WCHAR *str2, int len2)
{
    return compare_string(flags, FALSE, str1, len1, str2, len2);
}

#ifdef __REACTOS__
/* The value of a decimal digit of any script in digit_zeroes (and of the ASCII digits), -1 for every other character */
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
            return ch - digit_zeroes[i];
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
 */
int wine_compare_string_digits(int flags, const WCHAR *str1, int len1, const WCHAR *str2, int len2)
{
    const WCHAR *start1 = str1, *start2 = str2;
    int total1 = len1, total2 = len2;
    int primary = flags | NORM_IGNORECASE | NORM_IGNORENONSPACE;
    BOOL whole_ignores_script = (flags & NORM_IGNORENONSPACE) != 0; /* measured: Arabic-Indic and ASCII 123 are equal then */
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
#endif /* __REACTOS__ */
