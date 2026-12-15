/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         Test for RtlGetFullPathName_UEx (status return, length in bytes)
 */

#include "precomp.h"

#if (NTDDI_VERSION < NTDDI_WIN7)
NTSYSAPI NTSTATUS NTAPI RtlGetFullPathName_UEx(PWSTR, ULONG, PWSTR, PWSTR *, ULONG *);
#endif

static
void
CompareWithU(PWSTR Name, ULONG Size)
{
    WCHAR BufferEx[300], BufferU[300];
    PWSTR PartEx = (PWSTR)1, PartU = (PWSTR)1;
    ULONG Required = 0xDEADBEEF, ReturnU;
    NTSTATUS Status;

    RtlFillMemory(BufferEx, sizeof(BufferEx), 0xAA);
    RtlFillMemory(BufferU, sizeof(BufferU), 0xAA);
    Status = RtlGetFullPathName_UEx(Name, Size, BufferEx, &PartEx, &Required);
    ReturnU = RtlGetFullPathName_U(Name, Size, BufferU, &PartU);
    ok_hex(Status, STATUS_SUCCESS);
    ok_dec(Required, ReturnU);
    ok(RtlCompareMemory(BufferEx, BufferU, sizeof(BufferEx)) == sizeof(BufferEx),
       "Buffers differ for \"%S\" size %lu\n", Name, Size);
    if (Size >= ReturnU + sizeof(WCHAR) && ReturnU)
    {
        ok((PartEx == NULL) == (PartU == NULL), "File part %p, expected %p for \"%S\"\n", PartEx, PartU, Name);
        if (PartEx && PartU)
            ok(PartEx - BufferEx == PartU - BufferU, "File part offset %ld, expected %ld for \"%S\"\n",
               (LONG)(PartEx - BufferEx), (LONG)(PartU - BufferU), Name);
    }
}

START_TEST(RtlGetFullPathName_UEx)
{
    static PWSTR Names[] =
    {
        L"C:\\a\\..\\b", L"C:\\a\\.\\b\\", L"\\\\srv\\share\\x", L"\\\\.\\C:", L"\\\\?\\C:\\x\\..\\y",
        L"\\\\.\\COM1", L"NUL", L"C:\\", L"c:\\dir\\file.txt", L"\\\\.\\pipe\\n", L"CON", L"C:\\a:b",
    };
    WCHAR Buffer[MAX_PATH];
    PWSTR Part;
    ULONG Required;
    NTSTATUS Status;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Names); i++)
    {
        CompareWithU(Names[i], 520);
        CompareWithU(Names[i], 0);
        CompareWithU(Names[i], 8);
    }

    /* Exact results */
    Required = 0xDEADBEEF;
    Part = NULL;
    Status = RtlGetFullPathName_UEx(L"C:\\a\\..\\b", sizeof(Buffer), Buffer, &Part, &Required);
    ok_hex(Status, STATUS_SUCCESS);
    ok_dec(Required, 8);
    ok(!wcscmp(Buffer, L"C:\\b"), "Buffer is \"%S\"\n", Buffer);
    ok(Part == Buffer + 3, "Part is %p, buffer %p\n", Part, Buffer);

    /* Optional parameters */
    Status = RtlGetFullPathName_UEx(L"C:\\a\\..\\b", sizeof(Buffer), Buffer, NULL, NULL);
    ok_hex(Status, STATUS_SUCCESS);
    Required = 0xDEADBEEF;
    Status = RtlGetFullPathName_UEx(L"C:\\a\\..\\b", sizeof(Buffer), Buffer, NULL, &Required);
    ok_hex(Status, STATUS_SUCCESS);
    ok_dec(Required, 8);

    /* Empty name: failure status, length 0 */
    Required = 0xDEADBEEF;
    Part = (PWSTR)1;
    Status = RtlGetFullPathName_UEx(L"", sizeof(Buffer), Buffer, &Part, &Required);
    ok_hex(Status, STATUS_OBJECT_NAME_INVALID);
    ok_dec(Required, 0);
    Status = RtlGetFullPathName_UEx(L"", 0, NULL, NULL, NULL);
    ok_hex(Status, STATUS_OBJECT_NAME_INVALID);

    /* Too small buffer: still success, the required length is returned */
    Required = 0;
    Status = RtlGetFullPathName_UEx(L"C:\\a\\..\\b", 0, NULL, NULL, &Required);
    ok_hex(Status, STATUS_SUCCESS);
    ok_dec(Required, 20);
}
