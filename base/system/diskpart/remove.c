/*
 * PROJECT:         ReactOS DiskPart
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            base/system/diskpart/remove.c
 * PURPOSE:         Manages all the partitions of the OS in an interactive way.
 * PROGRAMMERS:     Lee Schroeder
 */

#include "diskpart.h"

#define NDEBUG
#include <debug.h>

/* Removes one access path of the volume: a drive letter ("X:\") or a mounted folder */
static BOOL
RemoveAccessPath(
    _In_ PCWSTR pszPath)
{
    if (IsDriveRootPath(pszPath))
    {
        if (!DeleteDriveLetter(towupper(pszPath[0])))
            return FALSE;
        if (CurrentVolume->DriveLetter == towupper(pszPath[0]))
            CurrentVolume->DriveLetter = UNICODE_NULL;
        return TRUE;
    }
    return DeleteVolumeMountPointW(pszPath);
}

/* Whether the volume still has a letter or a mounted folder */
static BOOL
VolumeHasPath(VOID)
{
    PWSTR pszPaths = GetVolumeAccessPaths(CurrentVolume->VolumeName);
    BOOL bHas = (pszPaths != NULL && pszPaths[0] != UNICODE_NULL);

    if (pszPaths != NULL)
        HeapFree(GetProcessHeap(), 0, pszPaths);
    return bHas;
}

EXIT_CODE
remove_main(
    _In_ INT argc,
    _In_ PWSTR *argv)
{
    PWSTR pszSuffix = NULL;
    WCHAR DriveLetter = UNICODE_NULL;
    WCHAR szMountPath[MAX_PATH];
    PWSTR pszPaths, pszPath;
    INT i, nExclusive = 0;
    BOOL bResult = TRUE, bRemoved = TRUE, bFound;
    BOOL bMount = FALSE, bAll = FALSE, bDismount = FALSE;
    DWORD dwError;
    BOOLEAN bNoErr = ArgsHaveNoErr(argc, argv);

    DPRINT("remove_main()\n");

    /* the level of a failure in a script (Windows Server 2022): 0x80070057 for no volume (noerr hides it) and for invalid
       arguments (not hidden), 0x80042416 for a letter or folder the volume does not have */
    if (GetFocusVolume() == NULL)
    {
        ConResPuts(StdOut, IDS_SELECT_NO_VOLUME);
        return FAIL_LEVEL(bNoErr, TRUE, EXIT_CMD_FAILED);
    }

    /* a volume with no letter and no mounted folder has nothing to remove, except that DISMOUNT may still take it offline */
    for (i = 1; i < argc; i++)
    {
        if (_wcsicmp(argv[i], L"dismount") == 0)
            bDismount = TRUE;
    }

    if (!bDismount && CurrentVolume->DriveLetter == UNICODE_NULL && !VolumeHasPath())
    {
        ConResPuts(StdOut, IDS_REMOVE_NO_LETTER);
        return EXIT_SUCCESS;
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
            if (!NormalizeMountPath(pszSuffix, szMountPath, ARRAYSIZE(szMountPath)))
            {
                ConResPuts(StdErr, IDS_ERROR_INVALID_ARGS);
                return EXIT_CMD_FAILED;
            }
            bMount = TRUE;
            nExclusive++;
        }
        else if (_wcsicmp(argv[i], L"all") == 0)
        {
            /* all: every drive letter and mounted folder of the volume */
            bAll = TRUE;
            nExclusive++;
        }
        else if (_wcsicmp(argv[i], L"dismount") == 0)
        {
            /* dismount: after the removal, the file system is dismounted and the volume goes offline (below) */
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

    DPRINT("VolumeName: %S\n", CurrentVolume->VolumeName);
    DPRINT("DeviceName: %S\n", CurrentVolume->DeviceName);
    DPRINT("DriveLetter: %C\n", CurrentVolume->DriveLetter);

    if (bMount)
    {
        /* only a folder that the volume is mounted at is removed: another one is "path not found" (Windows Server 2022:
           0x80042416, "The path is not found.") */
        bFound = FALSE;
        pszPaths = GetVolumeAccessPaths(CurrentVolume->VolumeName);
        if (pszPaths != NULL)
        {
            for (pszPath = pszPaths; *pszPath != UNICODE_NULL; pszPath += wcslen(pszPath) + 1)
            {
                if (_wcsicmp(pszPath, szMountPath) == 0)
                {
                    bFound = TRUE;
                    break;
                }
            }
            HeapFree(GetProcessHeap(), 0, pszPaths);
        }
        if (!bFound)
        {
            ConResPuts(StdOut, IDS_REMOVE_PATH_NOT_FOUND);
            return FAIL_LEVEL(bNoErr, TRUE, EXIT_CMD_NOT_FOUND);
        }
        bResult = DeleteVolumeMountPointW(szMountPath);
    }
    else if (bAll)
    {
        /* the drive letter and every mounted folder */
        bRemoved = FALSE;
        pszPaths = GetVolumeAccessPaths(CurrentVolume->VolumeName);
        if (pszPaths != NULL)
        {
            for (pszPath = pszPaths; *pszPath != UNICODE_NULL; pszPath += wcslen(pszPath) + 1)
            {
                bRemoved = TRUE;
                if (!RemoveAccessPath(pszPath))
                    bResult = FALSE;
            }
            HeapFree(GetProcessHeap(), 0, pszPaths);
        }
        if (!bRemoved && CurrentVolume->DriveLetter != UNICODE_NULL)
        {
            bRemoved = TRUE;
            bResult = DeleteDriveLetter(CurrentVolume->DriveLetter);
            if (bResult)
                CurrentVolume->DriveLetter = UNICODE_NULL;
        }
    }
    else if (DriveLetter != UNICODE_NULL)
    {
        DPRINT1("DriveLetter: %C\n", DriveLetter);

        if ((DriveLetter < L'C') || (DriveLetter > L'Z'))
        {
            ConResPuts(StdOut, IDS_ASSIGN_INVALID_LETTER);
            return EXIT_CMD_FAILED;
        }

        if (DriveLetter != CurrentVolume->DriveLetter)
        {
            ConResPuts(StdOut, IDS_REMOVE_WRONG_LETTER);
            return FAIL_LEVEL(bNoErr, TRUE, EXIT_CMD_NOT_FOUND);
        }

        bResult = DeleteDriveLetter(DriveLetter);
        if (bResult)
            CurrentVolume->DriveLetter = UNICODE_NULL;
    }
    else if (CurrentVolume->DriveLetter != UNICODE_NULL)
    {
        bResult = DeleteDriveLetter(CurrentVolume->DriveLetter);
        if (bResult)
            CurrentVolume->DriveLetter = UNICODE_NULL;
    }
    else
    {
        /* no letter: the first mounted folder ("the first drive letter or mounted folder path it encounters") */
        bRemoved = FALSE;
        pszPaths = GetVolumeAccessPaths(CurrentVolume->VolumeName);
        if (pszPaths != NULL)
        {
            if (pszPaths[0] != UNICODE_NULL)
            {
                bRemoved = TRUE;
                bResult = RemoveAccessPath(pszPaths);
            }
            HeapFree(GetProcessHeap(), 0, pszPaths);
        }
    }

    if (!bResult)
    {
        ConResPuts(StdOut, IDS_REMOVE_FAIL);
        return EXIT_SUCCESS;
    }

    if (bRemoved)
        ConResPuts(StdOut, IDS_REMOVE_SUCCESS);
    else if (!bDismount)
    {
        ConResPuts(StdOut, IDS_REMOVE_NO_LETTER);
        return EXIT_SUCCESS;
    }

    if (bDismount)
    {
        /* DISMOUNT fails while a letter or a mounted folder is left (the help text of Windows says so) */
        if (VolumeHasPath())
        {
            ConResPuts(StdOut, IDS_OFFLINE_HAS_PATH);
            return FAIL_LEVEL(bNoErr, TRUE, EXIT_CMD_HAS_PATH);
        }

        dwError = DismountAndOfflineVolume(CurrentVolume->VolumeName);
        if (dwError != ERROR_SUCCESS)
        {
            ConResPrintf(StdOut, IDS_ONLINE_OFFLINE_FAILED, dwError);
            return FAIL_LEVEL(bNoErr, TRUE, EXIT_CMD_FAILED);
        }
        ConResPuts(StdOut, IDS_REMOVE_DISMOUNT_SUCCESS);
    }

    return EXIT_SUCCESS;
}
