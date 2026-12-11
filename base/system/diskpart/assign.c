/*
 * PROJECT:         ReactOS DiskPart
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            base/system/diskpart/assign.c
 * PURPOSE:         Manages all the partitions of the OS in an interactive way.
 * PROGRAMMERS:     Lee Schroeder
 */

#include "diskpart.h"

#define NDEBUG
#include <debug.h>

EXIT_CODE
assign_main(
    _In_ INT argc,
    _In_ LPWSTR *argv)
{
    PWSTR pszSuffix = NULL;
    WCHAR DriveLetter = UNICODE_NULL;
    INT i, nExclusive = 0;
    BOOL bResult, bMount = FALSE;
    WCHAR szMountPath[MAX_PATH];
    BOOLEAN bNoErr = ArgsHaveNoErr(argc, argv);

    DPRINT1("assign_main()\n");

    /* the level of a failure in a script (Windows Server 2022): 0x80070057 for no volume (noerr hides it) and for invalid arguments (not hidden) */
    if (GetFocusVolume() == NULL)
    {
        ConResPuts(StdOut, IDS_SELECT_NO_VOLUME);
        return FAIL_LEVEL(bNoErr, TRUE, EXIT_CMD_FAILED);
    }

    for (i = 1; i < argc; i++)
    {
        if (HasPrefix(argv[i], L"letter=", &pszSuffix))
        {
            if (wcslen(pszSuffix) == 1)
            {
                DriveLetter = towupper(*pszSuffix);
                nExclusive++;
            }
            else
            {
                ConResPuts(StdErr, IDS_ERROR_INVALID_ARGS);
                return EXIT_CMD_FAILED;
            }
        }
        else if (HasPrefix(argv[i], L"mount=", &pszSuffix))
        {
            /* mount=<path>: a folder (an empty one on an NTFS volume) that the volume is mounted at, as well as its letter */
            if (!NormalizeMountPath(pszSuffix, szMountPath, ARRAYSIZE(szMountPath)))
            {
                ConResPuts(StdErr, IDS_ERROR_INVALID_ARGS);
                return EXIT_CMD_FAILED;
            }
            bMount = TRUE;
            nExclusive++;
        }
        else if (_wcsicmp(argv[i], L"noerr") == 0)
        {
            /* noerr: hides the failures that Windows hides (see FAIL_LEVEL) */
        }
        else
        {
            ConResPuts(StdErr, IDS_ERROR_INVALID_ARGS);
            return EXIT_CMD_FAILED;
        }
    }

    if (CurrentVolume->IsBoot || CurrentVolume->IsSystem)
    {
        ConResPuts(StdOut, IDS_ASSIGN_SYSTEM_VOLUME);
        return EXIT_SUCCESS;
    }

    if (nExclusive > 1)
    {
        ConResPuts(StdErr, IDS_ERROR_INVALID_ARGS);
        return EXIT_CMD_FAILED;
    }

    DPRINT1("VolumeName: %S\n", CurrentVolume->VolumeName);
    DPRINT1("DeviceName: %S\n", CurrentVolume->DeviceName);
    DPRINT1("DriveLetter: %C\n", CurrentVolume->DriveLetter);

    if (bMount)
    {
        /* the folder must exist and be empty (the mount point function checks it); an error is not measured on
           Windows: the failing level here is the invalid-argument one (VERIFY ON ORACLE) */
        if (!SetVolumeMountPointW(szMountPath, CurrentVolume->VolumeName))
        {
            ConResPuts(StdOut, IDS_ASSIGN_FAIL);
            return FAIL_LEVEL(bNoErr, TRUE, EXIT_CMD_FAILED);
        }
        ConResPuts(StdOut, IDS_ASSIGN_SUCCESS);
        return EXIT_SUCCESS;
    }

    if (DriveLetter != UNICODE_NULL)
    {
        DPRINT1("DriveLetter: %C\n", DriveLetter);

        if ((DriveLetter < L'C') || (DriveLetter > L'Z'))
        {
            /* letter=1: "The arguments specified for this command are not valid" on Windows, level 0x80070057 */
            ConResPuts(StdOut, IDS_ASSIGN_INVALID_LETTER);
            return EXIT_CMD_FAILED;
        }

        if (DriveLetter == CurrentVolume->DriveLetter)
        {
            ConResPuts(StdOut, IDS_ASSIGN_ALREADY_ASSIGNED);
            return EXIT_SUCCESS;
        }
    }

    if (CurrentVolume->DriveLetter != UNICODE_NULL)
    {
        /* Remove the current drive letter */
        bResult = DeleteDriveLetter(CurrentVolume->DriveLetter);
        if (bResult == FALSE)
        {
            ConResPuts(StdOut, IDS_ASSIGN_FAIL);
            return EXIT_SUCCESS;
        }

        CurrentVolume->DriveLetter = UNICODE_NULL;
    }

    if (DriveLetter != UNICODE_NULL)
    {
        /* Assign the new drive letter */
        bResult = AssignDriveLetter(CurrentVolume->DeviceName,
                                    DriveLetter);
        if (bResult == FALSE)
        {
            WCHAR szRoot[4] = { DriveLetter, L':', L'\\', UNICODE_NULL };

            /*
             * A letter that another volume holds: the Virtual Disk Service error "drive letter not free"
             * (level 0x8004255C in a script, as measured on Windows; the volume has lost its old letter above).
             * A letter without another reason to fail keeps the generic message.
             */
            if (GetDriveTypeW(szRoot) != DRIVE_NO_ROOT_DIR)
            {
                ConResPuts(StdOut, IDS_ASSIGN_LETTER_NOT_FREE);
                return FAIL_LEVEL(bNoErr, TRUE, EXIT_CMD_LETTER_NOT_FREE);
            }

            ConResPuts(StdOut, IDS_ASSIGN_FAIL);
            return EXIT_SUCCESS;
        }

        CurrentVolume->DriveLetter = DriveLetter;
    }
    else
    {
        bResult = AssignNextDriveLetter(CurrentVolume->DeviceName,
                                        &CurrentVolume->DriveLetter);
        if (bResult == FALSE)
        {
            ConResPuts(StdOut, IDS_ASSIGN_FAIL);
            return EXIT_SUCCESS;
        }

        if (CurrentVolume->DriveLetter == UNICODE_NULL)
        {
            ConResPuts(StdOut, IDS_ASSIGN_NO_MORE_LETTER);
            return EXIT_SUCCESS;
        }
    }

    ConResPuts(StdOut, IDS_ASSIGN_SUCCESS);

    return EXIT_SUCCESS;
}
