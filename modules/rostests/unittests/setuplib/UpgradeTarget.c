/*
 * PROJECT:     ReactOS Setup Library - Unit-tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for CheckUpgradeTarget: which installation Setup may update or repair
 */

#include "precomp.h"

#include <reactos/buildno.h>
#include <winuser.h>
#include <utils/osdetect.h>

#define AMD64 IMAGE_FILE_MACHINE_AMD64
#define I386  IMAGE_FILE_MACHINE_I386

static void
Test(int Line,
     USHORT KernelMachine, PCWSTR KernelVendor,
     USHORT NtDllMachine, PCWSTR NtDllVendor,
     PCSTR Installed, PCSTR Medium,
     UPGRADE_TARGET Expected)
{
    NTOS_IMAGE_FACTS Kernel = { KernelMachine, KernelVendor };
    NTOS_IMAGE_FACTS NtDll = { NtDllMachine, NtDllVendor };
    UPGRADE_TARGET Verdict = CheckUpgradeTarget(&Kernel, &NtDll, Installed, AMD64, Medium);

    ok(Verdict == Expected, "Line %d: verdict %d, expected %d\n", Line, Verdict, Expected);
}

#define OURS L"ReactOS Project"
#define WINE L"ReactOS Project/Wine Team"
#define OTHER L"Some Other Corporation"

/* The NITRO_RELEASE resource of a file of the running system, empty when it has none */
static void
ReadRelease(PCWSTR Name, char* Release, DWORD Size)
{
    WCHAR Path[MAX_PATH];
    HMODULE Module;
    HRSRC Resource;
    DWORD Length;

    Release[0] = ANSI_NULL;
    GetSystemDirectoryW(Path, MAX_PATH);
    wcscat(Path, L"\\");
    wcscat(Path, Name);
    Module = LoadLibraryExW(Path, NULL, LOAD_LIBRARY_AS_DATAFILE);
    ok(Module != NULL, "%S cannot be opened: %lu\n", Name, GetLastError());
    if (!Module)
        return;

    Resource = FindResourceW(Module, L"NITRO_RELEASE", (LPCWSTR)RT_RCDATA);
    if (Resource)
    {
        Length = min(SizeofResource(Module, Resource), Size - 1);
        memcpy(Release, LockResource(LoadResource(Module, Resource)), Length);
        Release[Length] = ANSI_NULL;
    }
    FreeLibrary(Module);
}

/* The release is in a file that an update replaces, and not in a file that stays as it is within a series */
static void
TestReleaseResource(void)
{
    char Release[32];
    BOOL Wow64 = FALSE;

    ReadRelease(L"winver.exe", Release, sizeof(Release));
    ok(!strcmp(Release, NITRO_VERSION_STR), "winver.exe says '%s', this build is '%s'\n", Release, NITRO_VERSION_STR);

    /* The system directory of a 32-bit program on a 64-bit system holds no kernel */
    IsWow64Process(GetCurrentProcess(), &Wow64);
    if (Wow64)
    {
        skip("No ntoskrnl.exe in the system directory of a WoW64 process\n");
        return;
    }

    ReadRelease(L"ntoskrnl.exe", Release, sizeof(Release));
    ok(!Release[0], "ntoskrnl.exe carries the release '%s'\n", Release);
}

START_TEST(UpgradeTarget)
{
    TestReleaseResource();

    /* Ours: the releases made so far carry no release resource */
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "", "2027.01-1", UpgradeTargetAllowed);
    Test(__LINE__, AMD64, OURS, AMD64, WINE, "", "dev", UpgradeTargetAllowed);
    /* A file cut short by a failed copy does not take the installation off the list */
    Test(__LINE__, 0, L"", AMD64, OURS, "", "2027.01-1", UpgradeTargetAllowed);
    Test(__LINE__, AMD64, OURS, 0, NULL, "", "2027.01-1", UpgradeTargetAllowed);

    /* Another system */
    Test(__LINE__, AMD64, OTHER, AMD64, OTHER, "", "2027.01-1", UpgradeTargetForeign);
    Test(__LINE__, AMD64, OURS, AMD64, OTHER, "", "2027.01-1", UpgradeTargetForeign);
    Test(__LINE__, AMD64, OTHER, AMD64, OURS, "", "2027.01-1", UpgradeTargetForeign);
    Test(__LINE__, AMD64, NULL, AMD64, NULL, "", "2027.01-1", UpgradeTargetForeign);
    Test(__LINE__, I386, OTHER, I386, OTHER, "", "2027.01-1", UpgradeTargetForeign);

    /* Another architecture */
    Test(__LINE__, I386, OURS, I386, OURS, "", "2027.01-1", UpgradeTargetOtherArchitecture);
    Test(__LINE__, AMD64, OURS, I386, OURS, "", "2027.01-1", UpgradeTargetOtherArchitecture);
    Test(__LINE__, I386, L"", AMD64, OURS, "", "2027.01-1", UpgradeTargetOtherArchitecture);

    /* Releases */
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "2027.01-1", "2027.01-1", UpgradeTargetAllowed);
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "2027.01-1", "2027.01-2", UpgradeTargetAllowed);
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "2027.01-2", "2027.01-1", UpgradeTargetNewer);
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "2027.01-10", "2027.01-9", UpgradeTargetNewer);
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "2027.02-1", "2027.01-3", UpgradeTargetNewer);
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "2028.01-1", "2027.12-3", UpgradeTargetNewer);
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "2026.12-9", "2027.01-1", UpgradeTargetAllowed);
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "2027.01.2", "2027.01-1", UpgradeTargetNewer);
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "2027.01", "2027.01-1", UpgradeTargetAllowed);
    /* A development build is not ordered */
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "dev", "2027.01-1", UpgradeTargetAllowed);
    Test(__LINE__, AMD64, OURS, AMD64, OURS, "2027.01-1", "dev", UpgradeTargetAllowed);
}
