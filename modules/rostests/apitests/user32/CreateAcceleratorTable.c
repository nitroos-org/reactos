/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CreateAcceleratorTableW with an array of entries that is not aligned to 4 bytes
 */

#include "precomp.h"

/*
 * Measured on Windows Server 2022: an array at an address 2 mod 4 is refused with error 998 by a 64-bit program and
 * accepted by a 32-bit program (native or under WoW64).
 */
#ifdef _WIN64
# define MISALIGNED_OK FALSE
#else
# define MISALIGNED_OK TRUE
#endif

static
void
TestOffset(PBYTE Base, ULONG Offset, BOOL ExpectValid)
{
    ACCEL In[2], Out[2];
    HACCEL hAccel;
    int Copied;
    LPACCEL Array = (LPACCEL)(Base + Offset);

    In[0].fVirt = FVIRTKEY | FCONTROL;
    In[0].key = 'A';
    In[0].cmd = 11;
    In[1].fVirt = FVIRTKEY | FSHIFT;
    In[1].key = VK_F5;
    In[1].cmd = 22;
    memcpy(Base + Offset, In, sizeof(In));

    SetLastError(0xdeadbeef);
    hAccel = CreateAcceleratorTableW(Array, 2);
    if (ExpectValid)
    {
        ok(hAccel != NULL, "offset %lu: CreateAcceleratorTableW failed, error %lu\n", Offset, GetLastError());
        if (hAccel)
        {
            RtlZeroMemory(Out, sizeof(Out));
            Copied = CopyAcceleratorTableW(hAccel, Out, 2);
            ok(Copied == 2, "offset %lu: CopyAcceleratorTableW returned %d\n", Offset, Copied);
            ok(Out[0].fVirt == In[0].fVirt && Out[0].key == In[0].key && Out[0].cmd == In[0].cmd,
               "offset %lu: first entry %x %x %x\n", Offset, Out[0].fVirt, Out[0].key, Out[0].cmd);
            ok(Out[1].fVirt == In[1].fVirt && Out[1].key == In[1].key && Out[1].cmd == In[1].cmd,
               "offset %lu: second entry %x %x %x\n", Offset, Out[1].fVirt, Out[1].key, Out[1].cmd);
            DestroyAcceleratorTable(hAccel);
        }
    }
    else
    {
        ok(hAccel == NULL, "offset %lu: CreateAcceleratorTableW succeeded\n", Offset);
        ok(GetLastError() == ERROR_NOACCESS, "offset %lu: error %lu\n", Offset, GetLastError());
        if (hAccel)
            DestroyAcceleratorTable(hAccel);
    }
}

START_TEST(CreateAcceleratorTable)
{
    PBYTE Page, Base;
    ACCEL Entry = { FVIRTKEY, 'B', 33 };
    HACCEL hAccel;
    DWORD OldProtect;
    SIZE_T PageSize = 0x1000;

    Page = VirtualAlloc(NULL, 2 * PageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!Page)
    {
        skip("VirtualAlloc failed\n");
        return;
    }

    /* aligned to 4 bytes: always accepted */
    TestOffset(Page, 0, TRUE);
    TestOffset(Page, 4, TRUE);
    /* 2 mod 4: 32-bit programs only */
    TestOffset(Page, 2, MISALIGNED_OK);
    TestOffset(Page, 6, MISALIGNED_OK);

    /* the whole array is still probed: the last entry lies in a page that cannot be read */
    ok(VirtualProtect(Page + PageSize, PageSize, PAGE_NOACCESS, &OldProtect), "VirtualProtect failed\n");
    Base = Page + PageSize - 6 - 2;
    memcpy(Base, &Entry, sizeof(Entry));
    SetLastError(0xdeadbeef);
    hAccel = CreateAcceleratorTableW((LPACCEL)Base, 2);
    ok(hAccel == NULL, "array that ends in an inaccessible page: handle %p\n", hAccel);
    trace("array that ends in an inaccessible page: error %lu\n", GetLastError());
    if (hAccel)
        DestroyAcceleratorTable(hAccel);

    /* one entry at 2 mod 4 that ends exactly at the end of the readable page: only the length is probed */
    Base = Page + PageSize - sizeof(ACCEL);
    ok(((ULONG_PTR)Base & 3) == 2, "test setup: %p\n", Base);
    memcpy(Base, &Entry, sizeof(Entry));
    SetLastError(0xdeadbeef);
    hAccel = CreateAcceleratorTableW((LPACCEL)Base, 1);
    if (MISALIGNED_OK)
        ok(hAccel != NULL, "array ending at the page end: error %lu\n", GetLastError());
    else
        ok(hAccel == NULL && GetLastError() == ERROR_NOACCESS, "array ending at the page end: %p, error %lu\n", hAccel, GetLastError());
    if (hAccel)
        DestroyAcceleratorTable(hAccel);

    VirtualFree(Page, 0, MEM_RELEASE);
}
