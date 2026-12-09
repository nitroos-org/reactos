/*
 * PROJECT:     NitroOS host tools
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test input of pdbtypes: the kinds of types the kernel headers use
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <stddef.h>

typedef unsigned short WCHAR;
typedef unsigned long ULONG;
typedef unsigned char UCHAR;

typedef enum _TEST_COLOR
{
    TestRed = 1,
    TestGreen = 0x7fffffff,
    TestNegative = -5
} TEST_COLOR;

typedef struct _TEST_LIST
{
    struct _TEST_LIST *Flink;
    struct _TEST_LIST *Blink;
} TEST_LIST, *PTEST_LIST;

struct _TEST_FORWARD_ONLY;

typedef int (*PTEST_CALLBACK)(void *Context, const char *Name, ...);

typedef struct _TEST_OBJECT
{
    TEST_LIST Links;                     /* by value */
    union
    {
        ULONG Flags;
        struct
        {
            ULONG Active : 1;
            ULONG Kind : 3;
            ULONG Spare : 28;
        };
    };                                   /* anonymous: flattened */
    WCHAR Name[16];
    volatile long Count;
    const UCHAR *Data;
    struct _TEST_OBJECT *Self;
    struct _TEST_FORWARD_ONLY *Opaque;
    PTEST_CALLBACK Callback;
    TEST_COLOR Color;
    ULONG Matrix[2][3];
    unsigned long long Big;
    UCHAR Tail[1];
} TEST_OBJECT, *PTEST_OBJECT;

typedef struct
{
    int Unnamed;
} TEST_TYPEDEF_ONLY;

/* a public declaration that is only the head of a larger private structure (--layout-of _TEST_HEAD=_TEST_FULL) */
typedef struct _TEST_HEAD
{
    struct _TEST_HEAD *Self;
    ULONG Number;
} TEST_HEAD, *PTEST_HEAD;

typedef struct _TEST_FULL
{
    struct _TEST_HEAD *Self;
    ULONG Number;
    ULONG Reserved[5];
    TEST_OBJECT Block;
} TEST_FULL;

TEST_OBJECT TestGlobalObject;
TEST_TYPEDEF_ONLY TestGlobalTypedef;
PTEST_LIST TestGlobalListHead;

/* offsets the test checks against the type records (written to a section the test script reads) */
const ULONG TestOffsets[] =
{
    offsetof(TEST_OBJECT, Flags), offsetof(TEST_OBJECT, Name), offsetof(TEST_OBJECT, Count),
    offsetof(TEST_OBJECT, Data), offsetof(TEST_OBJECT, Callback), offsetof(TEST_OBJECT, Color),
    offsetof(TEST_OBJECT, Matrix), offsetof(TEST_OBJECT, Big), offsetof(TEST_OBJECT, Tail),
    sizeof(TEST_OBJECT)
};

int TestEntry(void)
{
    return (int)TestGlobalObject.Count + TestGlobalTypedef.Unnamed + (TestGlobalListHead != NULL);
}
