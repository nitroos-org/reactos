/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     fsutil.exe output is byte-identical to Windows 10 22H2: stdout and exit code of the
 *              usage, group listing and error paths. The expected text is in cases.h, generated from
 *              a capture taken on real Windows 10 22H2 (harness evidence fsutil-golden).
 *              Only machine-independent cases: no existing drive is named.
 */

#include <apitest.h>
#include <stdio.h>
#include <string.h>

#include "cases.h"

#include "run.h"

START_TEST(output)
{
    size_t i;

    if (GetDriveTypeA("Q:\\") != DRIVE_NO_ROOT_DIR)
    {
        skip("Q: exists, the cases name it as a missing drive\n");
        return;
    }

    for (i = 0; i < sizeof(Cases) / sizeof(Cases[0]); i++)
    {
        char Expected[8192];
        char *Output = NULL;
        DWORD ExitCode = 0xDEAD;

        ExpectedToCrLf(Cases[i].Output, Expected);
        if (!RunFsutil(Cases[i].Args, &Output, &ExitCode))
        {
            skip("fsutil.exe cannot be started\n");
            return;
        }
        ok(strcmp(Output, Expected) == 0, "fsutil %s: output differs:\n[%s]\nexpected:\n[%s]\n",
           Cases[i].Args, Output, Expected);
        ok(ExitCode == (DWORD)Cases[i].ExitCode, "fsutil %s: exit code %lu, expected %d\n",
           Cases[i].Args, ExitCode, Cases[i].ExitCode);
        HeapFree(GetProcessHeap(), 0, Output);
    }
}
