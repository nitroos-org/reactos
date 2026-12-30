/*
 * PROJECT:     ReactOS Setup Library - Unit-tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for CheckUpgradeTarget: which installation Setup may update or repair
 */

#include "precomp.h"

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

START_TEST(UpgradeTarget)
{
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
