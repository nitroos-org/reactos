/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A process without Win32 state, device names and caption texts in the range of the kernel or not usable, colour arrays in the range of the kernel
 *
 * One child process per row (see usermemoryrow.h). The checks are "the call fails, or succeeds with consistent
 * data, and the system stays up". Nothing here asserts how Windows answers.
 */

#include "../win32nt.h"
#include "../../include/usermemoryrow.h"
#define CHECK UM_CHECK
#define ROW_PASS UM_ROW_PASS


#ifdef _WIN64
#define BAD_KERNEL_PTR ((PVOID)(ULONG_PTR)0xFFFF800000001000ULL)
/* the page of the system that every process can read, in the range of the kernel */
#define KERNEL_MAPPED_PTR ((PVOID)(ULONG_PTR)0xFFFFF78000000000ULL)
#else
#define BAD_KERNEL_PTR ((PVOID)(ULONG_PTR)0x80001000)
#define KERNEL_MAPPED_PTR ((PVOID)(ULONG_PTR)0xFFDF0000)
#endif

static PVOID MapNoAccess(void)
{
    return VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
}

/* A process without Win32 state (it has not run yet): it has nothing to connect */
static int RowProcessConnectNoWin32(void)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR Cmd[MAX_PATH + 16];
    USERCONNECT uc;
    NTSTATUS Status;

    GetSystemDirectoryW(Cmd, MAX_PATH);
    wcscat(Cmd, L"\\cmd.exe");
    CHECK(CreateProcessW(NULL, Cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi));

    memset(&uc, 0, sizeof(uc));
    uc.ulVersion = MAKELONG(0, 5);
    Status = NtUserProcessConnect(pi.hProcess, &uc, sizeof(uc));
    TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CHECK(!NT_SUCCESS(Status));
    return ROW_PASS;
}

/* A device name the call cannot read fails the call, a name that is readable is used */
static int RowDisplayDeviceName(void)
{
    UNICODE_STRING us;
    DISPLAY_DEVICEW dd;
    WCHAR Name[] = L"\\\\.\\DISPLAY1";
    PVOID Bad[3];
    int i;

    memset(&dd, 0, sizeof(dd));
    dd.cb = sizeof(dd);
    Bad[0] = BAD_KERNEL_PTR;
    Bad[1] = KERNEL_MAPPED_PTR;
    Bad[2] = MapNoAccess();
    CHECK(Bad[2] != NULL);
    for (i = 0; i < 3; i++)
    {
        us.Buffer = Bad[i];
        us.Length = 24;
        us.MaximumLength = 24;
        CHECK(!NtUserEnumDisplayDevices(&us, 0, &dd, 0));
    }
    CHECK(!NtUserEnumDisplayDevices(BAD_KERNEL_PTR, 0, &dd, 0));
    CHECK(!NtUserEnumDisplayDevices(KERNEL_MAPPED_PTR, 0, &dd, 0));

    us.Buffer = Name;
    us.Length = sizeof(Name) - sizeof(WCHAR);
    us.MaximumLength = sizeof(Name);
    dd.cb = sizeof(dd);
    NtUserEnumDisplayDevices(&us, 0, &dd, 0);
    return ROW_PASS;
}

/* A caption text in the range of the kernel, and the arrays of the colours */
static int RowCaptionAndColors(void)
{
    UNICODE_STRING us;
    RECT rc = { 0, 0, 100, 20 };
    INT Index = COLOR_BTNFACE;
    COLORREF Color = GetSysColor(COLOR_BTNFACE);
    HDC hDC = GetDC(NULL);

    CHECK(hDC != NULL);
    us.Buffer = BAD_KERNEL_PTR;
    us.Length = 20;
    us.MaximumLength = 20;
    CHECK(!NtUserDrawCaptionTemp(NULL, hDC, &rc, NULL, NULL, &us, DC_TEXT | DC_ACTIVE));
    us.Buffer = KERNEL_MAPPED_PTR;
    CHECK(!NtUserDrawCaptionTemp(NULL, hDC, &rc, NULL, NULL, &us, DC_TEXT | DC_ACTIVE));
    CHECK(!NtUserDrawCaptionTemp(NULL, hDC, &rc, NULL, NULL, BAD_KERNEL_PTR, DC_TEXT | DC_ACTIVE));

    CHECK(!NtUserSetSysColors(1, BAD_KERNEL_PTR, &Color, 0));
    CHECK(!NtUserSetSysColors(1, KERNEL_MAPPED_PTR, &Color, 0));
    CHECK(!NtUserSetSysColors(1, &Index, BAD_KERNEL_PTR, 0));
    CHECK(!NtUserSetSysColors(1, &Index, KERNEL_MAPPED_PTR, 0));
    CHECK(GetSysColor(COLOR_BTNFACE) == Color);
    ReleaseDC(NULL, hDC);
    return ROW_PASS;
}

static const USERMEMORY_ROW g_Rows[] =
{
    { "processconnect_no_win32", RowProcessConnectNoWin32 },
    { "display_device_name", RowDisplayDeviceName },
    { "caption_and_colors", RowCaptionAndColors },
};

USERMEMORY_MAIN(NtUserUserMemoryMisc)
