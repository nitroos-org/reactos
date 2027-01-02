/*
 *  ReactOS kernel
 *  Copyright (C) 2002, 2003, 2004 ReactOS Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS text-mode setup
 * FILE:            base/setup/usetup/usetup.c
 * PURPOSE:         Text-mode setup
 * PROGRAMMERS:     Casper S. Hornstrup (chorns@users.sourceforge.net)
 *                  Hervé Poussineau (hpoussin@reactos.org)
 */

#include <usetup.h>
#include <reactos/buildno.h>
#include <math.h>
#include <ntstrsafe.h>

#include <../lib/components.h>
#include "cmdcons.h"
#include "devinst.h"
#include "fmtchk.h"

#define NDEBUG
#include <debug.h>


/* GLOBALS & LOCALS *********************************************************/

HANDLE ProcessHeap;

static USETUP_DATA USetupData;
static BOOLEAN IsUnattendedSetup;

/* The partition where to perform the installation */
static PPARTENTRY InstallPartition = NULL;
// static PVOLENTRY InstallVolume = NULL;
#define InstallVolume (InstallPartition->Volume)
/*
 * The system partition we will actually use. It can be different from
 * PartitionList->SystemPartition in case we don't support it, or we install
 * on a removable disk.
 * We may indeed not support the original system partition in case we do not
 * have write support on it. Please note that this situation is partly a HACK
 * and MUST NEVER happen on architectures where real system partitions are
 * mandatory (because then they are formatted in FAT FS and we support write
 * operation on them).
 */
static PPARTENTRY SystemPartition = NULL;
// static PVOLENTRY SystemVolume = NULL;
#define SystemVolume (SystemPartition->Volume)


/* OTHER Stuff *****/

PCWSTR SelectedLanguageId;
static WCHAR DefaultLanguage[20];   // Copy of string inside LanguageList
static WCHAR DefaultKBLayout[20];   // Copy of string inside KeyboardList

static BOOLEAN RepairUpdateFlag = FALSE;

/* Set when an unattended setup cannot continue: QuitPage shows it, then waits
 * a bounded time instead of blocking on a popup, and reboots */
static PCSTR UnattendedFailureText[5] = {NULL};

/* Record a fatal problem of an unattended setup: the message stays on the screen
 * (QuitPage) and goes to the debug log. All arguments have static storage. */
static VOID
UnattendedFatal(
    _In_ PCSTR Reason,
    _In_opt_ PCSTR Hint1,
    _In_opt_ PCSTR Hint2)
{
    UnattendedFailureText[0] = "Unattended setup cannot continue:";
    UnattendedFailureText[1] = Reason;
    UnattendedFailureText[2] = Hint1;
    UnattendedFailureText[3] = Hint2;
    UnattendedFailureText[4] = NULL;
    SetupLogFormat("FATAL: %s. %s %s", Reason, Hint1 ? Hint1 : "", Hint2 ? Hint2 : "");
}

/* Global partition list on the system */
static PPARTLIST PartitionList = NULL;

/* A partition table may have been written in this run. The list then must not be read again: the disk driver
 * would report table positions, which are no longer the numbers of the partition devices */
static BOOLEAN DisksWritten = FALSE;

/* Currently selected partition entry in the list */
static PPARTENTRY CurrentPartition = NULL;
static enum {
    PartTypeData,    // On MBR-disks, primary or logical partition
    PartTypeExtended // MBR-disk container
} PartCreateType = PartTypeData;

/* Flag set in VOLENTRY::New when a partition/volume is created automatically */
#define VOLUME_NEW_AUTOCREATE   0x80

/* List of supported file systems for the partition to be formatted */
static PFILE_SYSTEM_LIST FileSystemList = NULL;

/*****************************************************/

static PNTOS_INSTALLATION CurrentInstallation = NULL;
static PGENERIC_LIST NtOsInstallsList = NULL;

#ifdef __REACTOS__ /* HACK */

/* FONT SUBSTITUTION WORKAROUND *************************************************/

/* For font file check */
FONTSUBSTSETTINGS s_SubstSettings = { FALSE };

static void
DoWatchDestFileName(LPCWSTR FileName)
{
    if (FileName[0] == 'm' || FileName[0] == 'M')
    {
        if (_wcsicmp(FileName, L"mingliu.ttc") == 0)
        {
            DPRINT("mingliu.ttc found\n");
            s_SubstSettings.bFoundFontMINGLIU = TRUE;
        }
        else if (_wcsicmp(FileName, L"msgothic.ttc") == 0)
        {
            DPRINT("msgothic.ttc found\n");
            s_SubstSettings.bFoundFontMSGOTHIC = TRUE;
        }
        else if (_wcsicmp(FileName, L"msmincho.ttc") == 0)
        {
            DPRINT("msmincho.ttc found\n");
            s_SubstSettings.bFoundFontMSMINCHO = TRUE;
        }
        else if (_wcsicmp(FileName, L"mssong.ttf") == 0)
        {
            DPRINT("mssong.ttf found\n");
            s_SubstSettings.bFoundFontMSSONG = TRUE;
        }
    }
    else
    {
        if (_wcsicmp(FileName, L"simsun.ttc") == 0)
        {
            DPRINT("simsun.ttc found\n");
            s_SubstSettings.bFoundFontSIMSUN = TRUE;
        }
        else if (_wcsicmp(FileName, L"gulim.ttc") == 0)
        {
            DPRINT("gulim.ttc found\n");
            s_SubstSettings.bFoundFontGULIM = TRUE;
        }
        else if (_wcsicmp(FileName, L"batang.ttc") == 0)
        {
            DPRINT("batang.ttc found\n");
            s_SubstSettings.bFoundFontBATANG = TRUE;
        }
    }
}
#endif  /* HACK */

/* FUNCTIONS ****************************************************************/

static VOID
PrintString(IN PCSTR fmt,...)
{
    CHAR buffer[512];
    va_list ap;
    UNICODE_STRING UnicodeString;
    ANSI_STRING AnsiString;

    va_start(ap, fmt);
    vsprintf(buffer, fmt, ap);
    va_end(ap);

    RtlInitAnsiString(&AnsiString, buffer);
    RtlAnsiStringToUnicodeString(&UnicodeString, &AnsiString, TRUE);
    NtDisplayString(&UnicodeString);
    RtlFreeUnicodeString(&UnicodeString);
}


static VOID
DrawBox(IN SHORT xLeft,
        IN SHORT yTop,
        IN SHORT Width,
        IN SHORT Height)
{
    COORD coPos;
    DWORD Written;

    /* Draw upper left corner */
    coPos.X = xLeft;
    coPos.Y = yTop;
    FillConsoleOutputCharacterA(StdOutput,
                                CharUpperLeftCorner, // '+',
                                1,
                                coPos,
                                &Written);

    /* Draw upper edge */
    coPos.X = xLeft + 1;
    coPos.Y = yTop;
    FillConsoleOutputCharacterA(StdOutput,
                                CharHorizontalLine, // '-',
                                Width - 2,
                                coPos,
                                &Written);

    /* Draw upper right corner */
    coPos.X = xLeft + Width - 1;
    coPos.Y = yTop;
    FillConsoleOutputCharacterA(StdOutput,
                                CharUpperRightCorner, // '+',
                                1,
                                coPos,
                                &Written);

    /* Draw right edge, inner space and left edge */
    for (coPos.Y = yTop + 1; coPos.Y < yTop + Height - 1; coPos.Y++)
    {
        coPos.X = xLeft;
        FillConsoleOutputCharacterA(StdOutput,
                                    CharVerticalLine, // '|',
                                    1,
                                    coPos,
                                    &Written);

        coPos.X = xLeft + 1;
        FillConsoleOutputCharacterA(StdOutput,
                                    ' ',
                                    Width - 2,
                                    coPos,
                                    &Written);

        coPos.X = xLeft + Width - 1;
        FillConsoleOutputCharacterA(StdOutput,
                                    CharVerticalLine, // '|',
                                    1,
                                    coPos,
                                    &Written);
    }

    /* Draw lower left corner */
    coPos.X = xLeft;
    coPos.Y = yTop + Height - 1;
    FillConsoleOutputCharacterA(StdOutput,
                                CharLowerLeftCorner, // '+',
                                1,
                                coPos,
                                &Written);

    /* Draw lower edge */
    coPos.X = xLeft + 1;
    coPos.Y = yTop + Height - 1;
    FillConsoleOutputCharacterA(StdOutput,
                                CharHorizontalLine, // '-',
                                Width - 2,
                                coPos,
                                &Written);

    /* Draw lower right corner */
    coPos.X = xLeft + Width - 1;
    coPos.Y = yTop + Height - 1;
    FillConsoleOutputCharacterA(StdOutput,
                                CharLowerRightCorner, // '+',
                                1,
                                coPos,
                                &Written);
}


VOID
PopupError(PCCH Text,
           PCCH Status,
           PINPUT_RECORD Ir,
           ULONG WaitEvent)
{
    SHORT yTop;
    SHORT xLeft;
    COORD coPos;
    DWORD Written;
    ULONG Length;
    ULONG MaxLength;
    ULONG Lines;
    PCHAR p;
    PCCH pnext;
    BOOLEAN LastLine;
    SHORT Width;
    SHORT Height;

    /* An unattended setup stops at a popup until a key is pressed: say why in the log */
    if (IsUnattendedSetup && WaitEvent != POPUP_WAIT_NONE)
    {
        CHAR Line[256];
        ULONG i;

        for (i = 0; i < sizeof(Line) - 1 && Text[i]; ++i)
            Line[i] = (Text[i] == '\n') ? ' ' : Text[i];
        Line[i] = ANSI_NULL;
        SetupLogFormat("popup (waits for a key): %s", Line);
    }

    /* Count text lines and longest line */
    MaxLength = 0;
    Lines = 0;
    pnext = Text;

    while (TRUE)
    {
        p = strchr(pnext, '\n');

        if (p == NULL)
        {
            Length = strlen(pnext);
            LastLine = TRUE;
        }
        else
        {
            Length = (ULONG)(p - pnext);
            LastLine = FALSE;
        }

        Lines++;

        if (Length > MaxLength)
            MaxLength = Length;

        if (LastLine)
            break;

        pnext = p + 1;
    }

    /* Check length of status line */
    if (Status != NULL)
    {
        Length = strlen(Status);

        if (Length > MaxLength)
            MaxLength = Length;
    }

    Width = MaxLength + 4;
    Height = Lines + 2;

    if (Status != NULL)
        Height += 2;

    yTop = (yScreen - Height) / 2;
    xLeft = (xScreen - Width) / 2;


    /* Set screen attributes */
    coPos.X = xLeft;
    for (coPos.Y = yTop; coPos.Y < yTop + Height; coPos.Y++)
    {
        FillConsoleOutputAttribute(StdOutput,
                                   FOREGROUND_RED | BACKGROUND_WHITE,
                                   Width,
                                   coPos,
                                   &Written);
    }

    DrawBox(xLeft, yTop, Width, Height);

    /* Print message text */
    coPos.Y = yTop + 1;
    pnext = Text;
    while (TRUE)
    {
        p = strchr(pnext, '\n');

        if (p == NULL)
        {
            Length = strlen(pnext);
            LastLine = TRUE;
        }
        else
        {
            Length = (ULONG)(p - pnext);
            LastLine = FALSE;
        }

        if (Length != 0)
        {
            coPos.X = xLeft + 2;
            WriteConsoleOutputCharacterA(StdOutput,
                                         pnext,
                                         Length,
                                         coPos,
                                         &Written);
        }

        if (LastLine)
            break;

        coPos.Y++;
        pnext = p + 1;
    }

    /* Print separator line and status text */
    if (Status != NULL)
    {
        coPos.Y = yTop + Height - 3;
        coPos.X = xLeft;
        FillConsoleOutputCharacterA(StdOutput,
                                    CharVertLineAndRightHorizLine, // '+',
                                    1,
                                    coPos,
                                    &Written);

        coPos.X = xLeft + 1;
        FillConsoleOutputCharacterA(StdOutput,
                                    CharHorizontalLine, // '-',
                                    Width - 2,
                                    coPos,
                                    &Written);

        coPos.X = xLeft + Width - 1;
        FillConsoleOutputCharacterA(StdOutput,
                                    CharLeftHorizLineAndVertLine, // '+',
                                    1,
                                    coPos,
                                    &Written);

        coPos.Y++;
        coPos.X = xLeft + 2;
        WriteConsoleOutputCharacterA(StdOutput,
                                     Status,
                                     min(strlen(Status), (SIZE_T)Width - 4),
                                     coPos,
                                     &Written);
    }

    if (WaitEvent == POPUP_WAIT_NONE)
        return;

    if (IsUnattendedSetup)
    {
        /* Nobody may be there: show the message for 20 seconds, then go on as if ENTER
         * was pressed (the choice every one of these popups offers). A key skips the wait. */
        LARGE_INTEGER Delay;
        ULONG Tries;

        Delay.QuadPart = -2500000LL; /* 250 ms */
        for (Tries = 0; Tries < 80; ++Tries)
        {
            if (CONSOLE_ConInKeyPeek(Ir))
                return;
            NtDelayExecution(FALSE, &Delay);
        }
        return;
    }

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if (WaitEvent == POPUP_WAIT_ANY_KEY ||
            Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D)
        {
            return;
        }
    }
}


/*
 * Confirm quit setup
 * RETURNS
 *   TRUE: Quit setup.
 *   FALSE: Don't quit setup.
 */
static BOOL
ConfirmQuit(PINPUT_RECORD Ir)
{
    BOOL Result = FALSE;
    MUIDisplayError(ERROR_NOT_INSTALLED, NULL, POPUP_WAIT_NONE);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            Result = TRUE;
            break;
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D)  /* ENTER */
        {
            Result = FALSE;
            break;
        }
    }

    return Result;
}


static VOID
UpdateKBLayout(VOID)
{
    PGENERIC_LIST_ENTRY ListEntry;
    KLID newLayout;

    newLayout = MUIDefaultKeyboardLayout(SelectedLanguageId);

    if (!USetupData.LayoutList)
    {
        USetupData.LayoutList = CreateKeyboardLayoutList(USetupData.SetupInf, SelectedLanguageId, DefaultKBLayout);
        if (!USetupData.LayoutList)
        {
            /* FIXME: Handle error! */
            return;
        }
    }

    /* Search for default layout (if provided) */
    if (newLayout != 0)
    {
        for (ListEntry = GetFirstListEntry(USetupData.LayoutList); ListEntry;
             ListEntry = GetNextListEntry(ListEntry))
        {
            PCWSTR pszLayoutId = ((PGENENTRY)GetListEntryData(ListEntry))->Id;
            KLID LayoutId = (KLID)(pszLayoutId ? wcstoul(pszLayoutId, NULL, 16) : 0);
            if (newLayout == LayoutId)
            {
                SetCurrentListEntry(USetupData.LayoutList, ListEntry);
                break;
            }
        }
    }
}


static NTSTATUS
NTAPI
GetSettingDescription(
    IN PGENERIC_LIST_ENTRY Entry,
    OUT PSTR Buffer,
    IN SIZE_T cchBufferSize)
{
    return RtlStringCchPrintfA(Buffer, cchBufferSize, "%S",
                               ((PGENENTRY)GetListEntryData(Entry))->Value);
}

static NTSTATUS
NTAPI
GetNTOSInstallationName(
    IN PGENERIC_LIST_ENTRY Entry,
    OUT PSTR Buffer,
    IN SIZE_T cchBufferSize)
{
    PNTOS_INSTALLATION NtOsInstall = (PNTOS_INSTALLATION)GetListEntryData(Entry);
    PVOLINFO VolInfo = (NtOsInstall->Volume ? &NtOsInstall->Volume->Info : NULL);

    if (VolInfo && VolInfo->DriveLetter)
    {
        /* We have retrieved a partition that is mounted */
        return RtlStringCchPrintfA(Buffer, cchBufferSize,
                                   "%C:%S  \"%S\"",
                                   VolInfo->DriveLetter,
                                   NtOsInstall->PathComponent,
                                   NtOsInstall->InstallationName);
    }
    else
    {
        /* We failed somewhere, just show the NT path */
        return RtlStringCchPrintfA(Buffer, cchBufferSize,
                                   "%wZ  \"%S\"",
                                   &NtOsInstall->SystemNtPath,
                                   NtOsInstall->InstallationName);
    }
}


// PSETUP_ERROR_ROUTINE
static VOID
__cdecl
USetupErrorRoutine(
    IN PUSETUP_DATA pSetupData,
    ...)
{
    INPUT_RECORD Ir;
    va_list arg_ptr;

    va_start(arg_ptr, pSetupData);

    if (pSetupData->LastErrorNumber >= ERROR_SUCCESS &&
        pSetupData->LastErrorNumber <  ERROR_LAST_ERROR_CODE)
    {
        // Note: the "POPUP_WAIT_ENTER" actually depends on the LastErrorNumber...
        MUIDisplayErrorV(pSetupData->LastErrorNumber, &Ir, POPUP_WAIT_ENTER, arg_ptr);
    }

    va_end(arg_ptr);
}

/*
 * Start page
 *
 * Next pages:
 *  LanguagePage (at once, default)
 *  InstallIntroPage (at once, if unattended)
 *  QuitPage
 *
 * SIDEEFFECTS
 *  Init Sdi
 *  Init USetupData.SourcePath
 *  Init USetupData.SourceRootPath
 *  Init USetupData.SourceRootDir
 *  Init USetupData.SetupInf
 *  Init USetupData.RequiredPartitionDiskSpace
 *  Init IsUnattendedSetup
 *  If unattended, init *List and sets the Codepage
 *  If unattended, init SelectedLanguageId
 *  If unattended, init USetupData.LanguageId
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
SetupStartPage(PINPUT_RECORD Ir);

/*
 * An answer file found on another volume (a second CD, a stick, a disk) than the installation medium starts an
 * installation that erases a disk without a question. Show that, with the drive, for ten seconds: ESC refuses the
 * file (the installation goes on interactively), ENTER or any other key or the end of the time starts it.
 * Returns TRUE to go on unattended.
 */
static BOOLEAN
ConfirmDetachedAnswerFile(PINPUT_RECORD Ir)
{
    CHAR Line[100];
    LARGE_INTEGER Delay;
    ULONG Tries;

    CONSOLE_ClearScreen();
    CONSOLE_SetTextXY(6, 6, BRAND_PRODUCT_NAME " Setup");
    RtlStringCbPrintfA(Line, sizeof(Line), "An answer file (unattend.inf or autounattend.xml) was found on drive %c:.",
                       (CHAR)USetupData.UnattendDetachedDrive);
    CONSOLE_SetTextXY(6, 9, Line);
    CONSOLE_SetTextXY(6, 10, "Setup will install without asking and will erase a disk.");
    if (AutounattendTimeoutContinues())
        CONSOLE_SetTextXY(6, 12, "ENTER = continue now (it continues by itself in 10 seconds)");
    else
        CONSOLE_SetTextXY(6, 12, "ENTER = continue now (without a key it installs interactively: the file names no disk)");
    CONSOLE_SetTextXY(6, 13, "ESC   = do not use the file: install interactively");
    CONSOLE_SetStatusText("   ESC = Install interactively   ENTER = Continue");
    CONSOLE_Flush();

    Delay.QuadPart = -2500000LL; /* 250 ms */
    for (Tries = 0; Tries < 40; ++Tries)
    {
        if (CONSOLE_ConInKeyPeek(Ir))
        {
            if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE || Ir->Event.KeyEvent.uChar.AsciiChar == 0x1B)
                return FALSE;
            return TRUE;
        }
        NtDelayExecution(FALSE, &Delay);
    }
    /* Nobody pressed a key: see AutounattendTimeoutContinues (setuplib), the one condition for an autounattend.xml */
    return AutounattendTimeoutContinues();
}

static PAGE_NUMBER
SetupStartPage(PINPUT_RECORD Ir)
{
    ULONG Error;
    PGENERIC_LIST_ENTRY ListEntry;
    PCWSTR LocaleId;

    MUIDisplayPage(SETUP_INIT_PAGE);

    /* Initialize Setup */
    Error = InitializeSetup(&USetupData, USetupErrorRoutine,
                            &SpFileExports, &SpInfExports);
    if (Error != ERROR_SUCCESS)
    {
        MUIDisplayError(Error, Ir, POPUP_WAIT_ENTER);
        return QUIT_PAGE;
    }

    /* Initialize the user-mode PnP manager */
    if (!EnableUserModePnpManager())
        DPRINT1("The user-mode PnP manager could not initialize, expect unavailable devices!\n");

    /* Wait for any immediate pending installations to finish */
    if (WaitNoPendingInstallEvents(NULL) != STATUS_WAIT_0)
        DPRINT1("WaitNoPendingInstallEvents() failed to wait!\n");

    IsUnattendedSetup = CheckUnattendedSetup(&USetupData);
    if (GetAutounattendError())
    {
        if (USetupData.UnattendDetachedDrive)
        {
            /* The file is on a volume that only was attached: show why it cannot be used and install interactively */
            CHAR Line[100];

            CONSOLE_ClearScreen();
            CONSOLE_SetTextXY(6, 6, BRAND_PRODUCT_NAME " Setup");
            RtlStringCbPrintfA(Line, sizeof(Line), "The autounattend.xml on drive %c: cannot be used:",
                               (CHAR)USetupData.UnattendDetachedDrive);
            CONSOLE_SetTextXY(6, 9, Line);
            CONSOLE_SetTextXY(6, 10, GetAutounattendError());
            CONSOLE_SetTextXY(6, 12, "Nothing of it is used. Setup goes on interactively.");
            CONSOLE_SetStatusText("   ENTER = Install interactively");
            CONSOLE_Flush();
            while (TRUE)
            {
                CONSOLE_ConInKey(Ir);
                if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
                    break;
            }
            DisableUnattendedSetup();
            IsUnattendedSetup = FALSE;
            MUIDisplayPage(SETUP_INIT_PAGE);
        }
        else
        {
            /* An autounattend.xml of the installation medium that is not well formed (or exceeds a bound): none of it
             * is applied and nobody answers the questions it was meant to answer, so stop here with the reason. */
            IsUnattendedSetup = TRUE;
            UnattendedFatal("autounattend.xml cannot be used", GetAutounattendError(),
                            "Fix or remove the file (or add a valid unattend.inf).");
            return QUIT_PAGE;
        }
    }
    if (IsUnattendedSetup && USetupData.UnattendDetachedDrive)
    {
        /* The answer file is on a disk, CD or stick that was only attached: give the person at the
         * keyboard, if there is one, ten seconds to say no */
        if (!ConfirmDetachedAnswerFile(Ir))
        {
            DisableUnattendedSetup();
            IsUnattendedSetup = FALSE;
        }
        MUIDisplayPage(SETUP_INIT_PAGE);
    }
    if (IsUnattendedSetup)
    {
        // TODO: Read options from inf
        /* Load the hardware, language and keyboard layout lists */

        USetupData.ComputerList = CreateComputerTypeList(USetupData.SetupInf);
        USetupData.DisplayList = CreateDisplayDriverList(USetupData.SetupInf);
        USetupData.KeyboardList = CreateKeyboardDriverList(USetupData.SetupInf);

        USetupData.LanguageList = CreateLanguageList(USetupData.SetupInf, DefaultLanguage);

        /* new part. A LocaleID the language list does not know (or none) is logged
         * and the default language of the list is used instead. */
        SelectedLanguageId = DefaultLanguage;
        if (USetupData.LocaleID[0])
        {
            BOOLEAN Known = FALSE;

            for (ListEntry = GetFirstListEntry(USetupData.LanguageList); ListEntry;
                 ListEntry = GetNextListEntry(ListEntry))
            {
                if (!_wcsicmp(USetupData.LocaleID, ((PGENENTRY)GetListEntryData(ListEntry))->Id))
                {
                    Known = TRUE;
                    break;
                }
            }
            if (Known)
                wcscpy(DefaultLanguage, USetupData.LocaleID);
            else
                SetupLogFormat("LocaleID %S is not a language this setup offers: using %S", USetupData.LocaleID, DefaultLanguage);
        }
        USetupData.LanguageId = (LANGID)(wcstol(SelectedLanguageId, NULL, 16) & 0xFFFF);

        USetupData.LayoutList = CreateKeyboardLayoutList(USetupData.SetupInf, SelectedLanguageId, DefaultKBLayout);

        /* first we hack LanguageList */
        for (ListEntry = GetFirstListEntry(USetupData.LanguageList); ListEntry;
             ListEntry = GetNextListEntry(ListEntry))
        {
            LocaleId = ((PGENENTRY)GetListEntryData(ListEntry))->Id;
            if (!_wcsicmp(SelectedLanguageId, LocaleId))
            {
                DPRINT("found %S in LanguageList\n", LocaleId);
                SetCurrentListEntry(USetupData.LanguageList, ListEntry);
                break;
            }
        }

        /* now LayoutList: the layout the file names (KeyboardLayout), else the one of the language */
        for (ListEntry = GetFirstListEntry(USetupData.LayoutList); ListEntry;
             ListEntry = GetNextListEntry(ListEntry))
        {
            LocaleId = ((PGENENTRY)GetListEntryData(ListEntry))->Id;
            if (USetupData.KeyboardLayout[0] ? !_wcsicmp(USetupData.KeyboardLayout, LocaleId)
                                             : !_wcsicmp(SelectedLanguageId, LocaleId))
            {
                DPRINT("found %S in LayoutList\n", LocaleId);
                SetCurrentListEntry(USetupData.LayoutList, ListEntry);
                if (USetupData.KeyboardLayout[0])
                    SetupLogFormat("keyboard layout %S selected", LocaleId);
                break;
            }
        }
        if (USetupData.KeyboardLayout[0] && !ListEntry)
            SetupLogFormat("KeyboardLayout %S is not a layout this setup offers: using the default of the language",
                           USetupData.KeyboardLayout);

        SetConsoleCodePage();

        return INSTALL_INTRO_PAGE;
    }

    return LANGUAGE_PAGE;
}


/*
 * Displays the LanguagePage.
 *
 * Next pages: WelcomePage, QuitPage
 *
 * SIDEEFFECTS
 *  Init SelectedLanguageId
 *  Init USetupData.LanguageId
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
LanguagePage(PINPUT_RECORD Ir)
{
    GENERIC_LIST_UI ListUi;
    PCWSTR NewLanguageId;
    BOOL RefreshPage = FALSE;

    /* Initialize the computer settings list */
    if (USetupData.LanguageList == NULL)
    {
        USetupData.LanguageList = CreateLanguageList(USetupData.SetupInf, DefaultLanguage);
        if (USetupData.LanguageList == NULL)
        {
           PopupError("Setup failed to initialize available translations", NULL, NULL, POPUP_WAIT_NONE);
           return WELCOME_PAGE;
        }
    }

    SelectedLanguageId = DefaultLanguage;
    USetupData.LanguageId = 0;

    /* Load the font */
    SetConsoleCodePage();
    UpdateKBLayout();

    /*
     * If there is no language or just a single one in the list,
     * skip the language selection process altogether.
     */
    if (GetNumberOfListEntries(USetupData.LanguageList) <= 1)
    {
        USetupData.LanguageId = (LANGID)(wcstol(SelectedLanguageId, NULL, 16) & 0xFFFF);
        return WELCOME_PAGE;
    }

    InitGenericListUi(&ListUi, USetupData.LanguageList, GetSettingDescription);
    DrawGenericList(&ListUi,
                    2, 18,
                    xScreen - 3,
                    yScreen - 3);

    ScrollToPositionGenericList(&ListUi, GetDefaultLanguageIndex());

    MUIDisplayPage(LANGUAGE_PAGE);
    MUIDisplayBrandNotice();

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_DOWN))  /* DOWN */
        {
            ScrollDownGenericList(&ListUi);
            RefreshPage = TRUE;
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_UP))  /* UP */
        {
            ScrollUpGenericList(&ListUi);
            RefreshPage = TRUE;
        }
        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_NEXT))  /* PAGE DOWN */
        {
            ScrollPageDownGenericList(&ListUi);
            RefreshPage = TRUE;
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_PRIOR))  /* PAGE UP */
        {
            ScrollPageUpGenericList(&ListUi);
            RefreshPage = TRUE;
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            RedrawGenericList(&ListUi);
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D)  /* ENTER */
        {
            ASSERT(GetNumberOfListEntries(USetupData.LanguageList) >= 1);

            SelectedLanguageId =
                ((PGENENTRY)GetListEntryData(GetCurrentListEntry(USetupData.LanguageList)))->Id;

            USetupData.LanguageId = (LANGID)(wcstol(SelectedLanguageId, NULL, 16) & 0xFFFF);

            if (wcscmp(SelectedLanguageId, DefaultLanguage))
            {
                UpdateKBLayout();
            }

            /* Load the font */
            SetConsoleCodePage();

            return WELCOME_PAGE;
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar > 0x60) && (Ir->Event.KeyEvent.uChar.AsciiChar < 0x7b))
        {
            /* a-z */
            GenericListKeyPress(&ListUi, Ir->Event.KeyEvent.uChar.AsciiChar);
            RefreshPage = TRUE;
        }

        if (RefreshPage)
        {
            ASSERT(GetNumberOfListEntries(USetupData.LanguageList) >= 1);

            NewLanguageId =
                ((PGENENTRY)GetListEntryData(GetCurrentListEntry(USetupData.LanguageList)))->Id;

            if (wcscmp(SelectedLanguageId, NewLanguageId))
            {
                /* Clear the language page */
                MUIClearPage(LANGUAGE_PAGE);

                SelectedLanguageId = NewLanguageId;

                /* Load the font */
                SetConsoleCodePage();

                /* Redraw the list */
                DrawGenericList(&ListUi,
                                2, 18,
                                xScreen - 3,
                                yScreen - 3);

                /* Redraw language selection page in native language */
                MUIDisplayPage(LANGUAGE_PAGE);
            }

            RefreshPage = FALSE;
        }
    }

    return WELCOME_PAGE;
}


/*
 * Displays the WelcomePage.
 *
 * Next pages:
 *  InstallIntroPage (default)
 *  RepairIntroPage
 *  RecoveryPage
 *  LicensePage
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
WelcomePage(PINPUT_RECORD Ir)
{
    MUIDisplayPage(WELCOME_PAGE);
    MUIDisplayBrandNotice();

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            break;
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
        {
            return INSTALL_INTRO_PAGE;
        }
        else if (toupper(Ir->Event.KeyEvent.uChar.AsciiChar) == 'R') /* R */
        {
            return RECOVERY_PAGE; // REPAIR_INTRO_PAGE;
        }
        else if (toupper(Ir->Event.KeyEvent.uChar.AsciiChar) == 'L') /* L */
        {
            return LICENSE_PAGE;
        }
    }

    return WELCOME_PAGE;
}


/*
 * Displays the License page.
 *
 * Next page:
 *  WelcomePage (default)
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
LicensePage(PINPUT_RECORD Ir)
{
    MUIDisplayPage(LICENSE_PAGE);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D)  /* ENTER */
        {
            return WELCOME_PAGE;
        }
    }

    return LICENSE_PAGE;
}


/*
 * Displays the RepairIntroPage.
 *
 * Next pages:
 *  RebootPage (default)
 *  InstallIntroPage
 *  RecoveryPage
 *  IntroPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
RepairIntroPage(PINPUT_RECORD Ir)
{
    MUIDisplayPage(REPAIR_INTRO_PAGE);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D)  /* ENTER */
        {
            return REBOOT_PAGE;
        }
        else if (toupper(Ir->Event.KeyEvent.uChar.AsciiChar) == 'U')  /* U */
        {
            RepairUpdateFlag = TRUE;
            return INSTALL_INTRO_PAGE;
        }
        else if (toupper(Ir->Event.KeyEvent.uChar.AsciiChar) == 'R')  /* R */
        {
            return RECOVERY_PAGE;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE)  /* ESC */
        {
            return WELCOME_PAGE;
        }
    }

    return REPAIR_INTRO_PAGE;
}

/*
 * Tells that no harddisk was found, and which kinds of storage controllers
 * this Setup has a driver for. The names are the keys of the boot-start
 * storage driver sections of txtsetup.sif ([SCSI.Load] and [BusExtenders.Load]),
 * so the list follows the drivers of the build. "disk" is the disk class
 * driver and not a controller driver.
 */
static VOID
DisplayNoHardDiskError(PINPUT_RECORD Ir)
{
    static const PCWSTR Sections[] = {L"SCSI.Load", L"BusExtenders.Load"};
    CHAR Names[256] = ", ";
    CHAR Name[32], Search[40];
    INFCONTEXT Context;
    PCWSTR Key;
    ULONG i, j;
    SIZE_T Length;

    if (USetupData.SetupInf != INVALID_HANDLE_VALUE)
    {
        for (i = 0; i < RTL_NUMBER_OF(Sections); ++i)
        {
            if (!SpInfFindFirstLine(USetupData.SetupInf, Sections[i], NULL, &Context))
                continue;
            do
            {
                if (!INF_GetDataField(&Context, 0, &Key) || !Key)
                    continue;
                for (j = 0; j < sizeof(Name) - 1 && Key[j]; ++j)
                    Name[j] = (CHAR)Key[j];
                Name[j] = ANSI_NULL;
                INF_FreeData(Key);

                RtlStringCbPrintfA(Search, sizeof(Search), ", %s, ", Name);
                if (_stricmp(Name, "disk") != 0 && strstr(Names, Search) == NULL)
                {
                    RtlStringCbCatA(Names, sizeof(Names), Name);
                    RtlStringCbCatA(Names, sizeof(Names), ", ");
                }
            } while (SpInfFindNextLine(&Context, &Context));
        }
    }

    /* Strip the leading and trailing separators */
    Length = strlen(Names);
    if (Length > 2)
    {
        Names[Length - 2] = ANSI_NULL;
        MUIDisplayError(ERROR_NO_HDD, Ir, POPUP_WAIT_ENTER, Names + 2);
    }
    else
    {
        MUIDisplayError(ERROR_NO_HDD, Ir, POPUP_WAIT_ENTER, "none");
    }
}

/*
 * Displays the UpgradeRepairPage.
 *
 * Next pages:
 *  RebootPage (default)
 *  InstallIntroPage
 *  RecoveryPage
 *  WelcomePage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
UpgradeRepairPage(PINPUT_RECORD Ir)
{
    GENERIC_LIST_UI ListUi;

/*** HACK!! ***/
    if (PartitionList == NULL)
    {
        PartitionList = CreatePartitionList();
        if (PartitionList == NULL)
        {
            /* FIXME: show an error dialog */
            MUIDisplayError(ERROR_DRIVE_INFORMATION, Ir, POPUP_WAIT_ENTER);
            return QUIT_PAGE;
        }
        else if (IsListEmpty(&PartitionList->DiskListHead))
        {
            DisplayNoHardDiskError(Ir);
            return QUIT_PAGE;
        }
    }
/**************/

    NtOsInstallsList = CreateNTOSInstallationsList(PartitionList);
    if (!NtOsInstallsList)
        DPRINT1("Failed to get a list of NTOS installations; continue installation...\n");

    /*
     * If there is no available installation (or just a single one??) that can
     * be updated in the list, just continue with the regular installation.
     */
    if (!NtOsInstallsList || GetNumberOfListEntries(NtOsInstallsList) == 0)
    {
        RepairUpdateFlag = FALSE;

        // return INSTALL_INTRO_PAGE;
        return DEVICE_SETTINGS_PAGE;
        // return SCSI_CONTROLLER_PAGE;
    }

    MUIDisplayPage(UPGRADE_REPAIR_PAGE);

    InitGenericListUi(&ListUi, NtOsInstallsList, GetNTOSInstallationName);
    DrawGenericList(&ListUi,
                    2, 23,
                    xScreen - 3,
                    yScreen - 3);

    // return HandleGenericList(&ListUi, DEVICE_SETTINGS_PAGE, Ir);
    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x00)
        {
            switch (Ir->Event.KeyEvent.wVirtualKeyCode)
            {
            case VK_DOWN:   /* DOWN */
                ScrollDownGenericList(&ListUi);
                break;
            case VK_UP:     /* UP */
                ScrollUpGenericList(&ListUi);
                break;
            case VK_NEXT:   /* PAGE DOWN */
                ScrollPageDownGenericList(&ListUi);
                break;
            case VK_PRIOR:  /* PAGE UP */
                ScrollPageUpGenericList(&ListUi);
                break;
            case VK_F3:     /* F3 */
            {
                if (ConfirmQuit(Ir))
                    return QUIT_PAGE;
                RedrawGenericList(&ListUi);
                break;
            }
#if 1
/* TODO: Temporarily kept until correct keyboard layout is in place.
 * (Actual AsciiChar of ESCAPE should be 0x1B instead of 0.)
 * Addendum to commit 8b94515b.
 */
            case VK_ESCAPE: /* ESC */
            {
                RestoreGenericListUiState(&ListUi);
                // return nextPage;    // prevPage;

                // return INSTALL_INTRO_PAGE;
                return DEVICE_SETTINGS_PAGE;
                // return SCSI_CONTROLLER_PAGE;
            }

#endif
            }
        }
#if 0
/* TODO: Restore this once correct keyboard layout is in place. */
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE) /* ESC */
        {
            RestoreGenericListUiState(&ListUi);
            // return nextPage;    // prevPage;

            // return INSTALL_INTRO_PAGE;
            return DEVICE_SETTINGS_PAGE;
            // return SCSI_CONTROLLER_PAGE;
        }
#endif
        else
        {
            // switch (toupper(Ir->Event.KeyEvent.uChar.AsciiChar))
            // if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
            if (toupper(Ir->Event.KeyEvent.uChar.AsciiChar) == 'U')  /* U */
            {
                /* Retrieve the current installation */
                ASSERT(GetNumberOfListEntries(NtOsInstallsList) >= 1);

                CurrentInstallation =
                    (PNTOS_INSTALLATION)GetListEntryData(GetCurrentListEntry(NtOsInstallsList));

                DPRINT1("Selected installation for repair: \"%S\" ; DiskNumber = %d , PartitionNumber = %d\n",
                        CurrentInstallation->InstallationName, CurrentInstallation->DiskNumber, CurrentInstallation->PartitionNumber);

                RepairUpdateFlag = TRUE;

                // return nextPage;
                /***/return INSTALL_INTRO_PAGE;/***/
            }
            else if ((Ir->Event.KeyEvent.uChar.AsciiChar > 0x60) &&
                     (Ir->Event.KeyEvent.uChar.AsciiChar < 0x7b))   /* a-z */
            {
                GenericListKeyPress(&ListUi, Ir->Event.KeyEvent.uChar.AsciiChar);
            }
        }
    }

    return UPGRADE_REPAIR_PAGE;
}


/*
 * Displays the InstallIntroPage.
 *
 * Next pages:
 *  DeviceSettingsPage  (At once if repair or update is selected)
 *  SelectPartitionPage (At once if unattended setup)
 *  DeviceSettingsPage  (default)
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
InstallIntroPage(PINPUT_RECORD Ir)
{
    if (RepairUpdateFlag)
    {
#if 1 /* Old code that looks good */

        // return SELECT_PARTITION_PAGE;
        return DEVICE_SETTINGS_PAGE;

#else /* Possible new code? */

        return DEVICE_SETTINGS_PAGE;
        // return SCSI_CONTROLLER_PAGE;

#endif
    }

    if (IsUnattendedSetup)
        return SELECT_PARTITION_PAGE;

    MUIDisplayPage(INSTALL_INTRO_PAGE);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3)) /* F3 */
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            break;
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
        {
            return UPGRADE_REPAIR_PAGE;
        }
    }

    return INSTALL_INTRO_PAGE;
}


#if 0
static PAGE_NUMBER
ScsiControllerPage(PINPUT_RECORD Ir)
{
    // MUIDisplayPage(SCSI_CONTROLLER_PAGE);

    CONSOLE_SetTextXY(6, 8, "Setup detected the following mass storage devices:");

    /* FIXME: print loaded mass storage driver descriptions */
#if 0
    CONSOLE_SetTextXY(8, 10, "TEST device");
#endif

    CONSOLE_SetStatusText("   ENTER = Continue   F3 = Quit");

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3)) /* F3 */
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            break;
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
        {
            return DEVICE_SETTINGS_PAGE;
        }
    }

    return SCSI_CONTROLLER_PAGE;
}

static PAGE_NUMBER
OemDriverPage(PINPUT_RECORD Ir)
{
    // MUIDisplayPage(OEM_DRIVER_PAGE);

    CONSOLE_SetTextXY(6, 8, "This is the OEM driver page!");

    /* FIXME: Implement!! */

    CONSOLE_SetStatusText("   ENTER = Continue   F3 = Quit");

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3)) /* F3 */
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            break;
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
        {
            return DEVICE_SETTINGS_PAGE;
        }
    }

    return OEM_DRIVER_PAGE;
}
#endif


/*
 * Displays the DeviceSettingsPage.
 *
 * Next pages:
 *  SelectPartitionPage (At once if repair or update is selected)
 *  ComputerSettingsPage
 *  DisplaySettingsPage
 *  KeyboardSettingsPage
 *  LayoutsettingsPage
 *  SelectPartitionPage
 *  QuitPage
 *
 * SIDEEFFECTS
 *  Init USetupData.ComputerList
 *  Init USetupData.DisplayList
 *  Init USetupData.KeyboardList
 *  Init USetupData.LayoutList
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
DeviceSettingsPage(PINPUT_RECORD Ir)
{
    static ULONG Line = 16;

    /* Initialize the computer settings list */
    if (USetupData.ComputerList == NULL)
    {
        USetupData.ComputerList = CreateComputerTypeList(USetupData.SetupInf);
        if (USetupData.ComputerList == NULL)
        {
            MUIDisplayError(ERROR_LOAD_COMPUTER, Ir, POPUP_WAIT_ENTER);
            return QUIT_PAGE;
        }
    }

    /* Initialize the display settings list */
    if (USetupData.DisplayList == NULL)
    {
        USetupData.DisplayList = CreateDisplayDriverList(USetupData.SetupInf);
        if (USetupData.DisplayList == NULL)
        {
            MUIDisplayError(ERROR_LOAD_DISPLAY, Ir, POPUP_WAIT_ENTER);
            return QUIT_PAGE;
        }
    }

    /* Initialize the keyboard settings list */
    if (USetupData.KeyboardList == NULL)
    {
        USetupData.KeyboardList = CreateKeyboardDriverList(USetupData.SetupInf);
        if (USetupData.KeyboardList == NULL)
        {
            MUIDisplayError(ERROR_LOAD_KEYBOARD, Ir, POPUP_WAIT_ENTER);
            return QUIT_PAGE;
        }
    }

    /* Initialize the keyboard layout list */
    if (!USetupData.LayoutList)
    {
        USetupData.LayoutList = CreateKeyboardLayoutList(USetupData.SetupInf, SelectedLanguageId, DefaultKBLayout);
        if (!USetupData.LayoutList)
        {
            /* FIXME: report error */
            MUIDisplayError(ERROR_LOAD_KBLAYOUT, Ir, POPUP_WAIT_ENTER);
            return QUIT_PAGE;
        }
    }

    if (RepairUpdateFlag)
        return SELECT_PARTITION_PAGE;

    // if (IsUnattendedSetup)
        // return SELECT_PARTITION_PAGE;

    MUIDisplayPage(DEVICE_SETTINGS_PAGE);

    DrawGenericListCurrentItem(USetupData.ComputerList, GetSettingDescription, 25, 11);
    DrawGenericListCurrentItem(USetupData.DisplayList , GetSettingDescription, 25, 12);
    DrawGenericListCurrentItem(USetupData.KeyboardList, GetSettingDescription, 25, 13);
    DrawGenericListCurrentItem(USetupData.LayoutList  , GetSettingDescription, 25, 14);

    CONSOLE_InvertTextXY(24, Line, 48, 1);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_DOWN))  /* DOWN */
        {
            CONSOLE_NormalTextXY(24, Line, 48, 1);

            if (Line == 14)
                Line = 16;
            else if (Line == 16)
                Line = 11;
            else
                Line++;

            CONSOLE_InvertTextXY(24, Line, 48, 1);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_UP))  /* UP */
        {
            CONSOLE_NormalTextXY(24, Line, 48, 1);

            if (Line == 11)
                Line = 16;
            else if (Line == 16)
                Line = 14;
            else
                Line--;

            CONSOLE_InvertTextXY(24, Line, 48, 1);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            break;
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
        {
            if (Line == 11)
                return COMPUTER_SETTINGS_PAGE;
            else if (Line == 12)
                return DISPLAY_SETTINGS_PAGE;
            else if (Line == 13)
                return KEYBOARD_SETTINGS_PAGE;
            else if (Line == 14)
                return LAYOUT_SETTINGS_PAGE;
            else if (Line == 16)
                return SELECT_PARTITION_PAGE;
        }
    }

    return DEVICE_SETTINGS_PAGE;
}


/*
 * Handles generic selection lists.
 *
 * PARAMS
 * GenericList: The list to handle.
 * nextPage: The page it needs to jump to after this page.
 * Ir: The PINPUT_RECORD
 */
static PAGE_NUMBER
HandleGenericList(PGENERIC_LIST_UI ListUi,
                  PAGE_NUMBER nextPage,
                  PINPUT_RECORD Ir)
{
    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_DOWN))  /* DOWN */
        {
            ScrollDownGenericList(ListUi);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_UP))  /* UP */
        {
            ScrollUpGenericList(ListUi);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_NEXT))  /* PAGE DOWN */
        {
            ScrollPageDownGenericList(ListUi);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_PRIOR))  /* PAGE UP */
        {
            ScrollPageUpGenericList(ListUi);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            RedrawGenericList(ListUi);
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE)  /* ESC */
        {
            RestoreGenericListUiState(ListUi);
            return nextPage;    // Use some "prevPage;" instead?
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
        {
            return nextPage;
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar > 0x60) && (Ir->Event.KeyEvent.uChar.AsciiChar < 0x7b))
        {
            /* a-z */
            GenericListKeyPress(ListUi, Ir->Event.KeyEvent.uChar.AsciiChar);
        }
    }
}


/*
 * Displays the ComputerSettingsPage.
 *
 * Next pages:
 *  DeviceSettingsPage
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
ComputerSettingsPage(PINPUT_RECORD Ir)
{
    GENERIC_LIST_UI ListUi;
    MUIDisplayPage(COMPUTER_SETTINGS_PAGE);

    InitGenericListUi(&ListUi, USetupData.ComputerList, GetSettingDescription);
    DrawGenericList(&ListUi,
                    2, 18,
                    xScreen - 3,
                    yScreen - 3);

    return HandleGenericList(&ListUi, DEVICE_SETTINGS_PAGE, Ir);
}


/*
 * Displays the DisplaySettingsPage.
 *
 * Next pages:
 *  DeviceSettingsPage
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
DisplaySettingsPage(PINPUT_RECORD Ir)
{
    GENERIC_LIST_UI ListUi;
    MUIDisplayPage(DISPLAY_SETTINGS_PAGE);

    InitGenericListUi(&ListUi, USetupData.DisplayList, GetSettingDescription);
    DrawGenericList(&ListUi,
                    2, 18,
                    xScreen - 3,
                    yScreen - 3);

    return HandleGenericList(&ListUi, DEVICE_SETTINGS_PAGE, Ir);
}


/*
 * Displays the KeyboardSettingsPage.
 *
 * Next pages:
 *  DeviceSettingsPage
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
KeyboardSettingsPage(PINPUT_RECORD Ir)
{
    GENERIC_LIST_UI ListUi;
    MUIDisplayPage(KEYBOARD_SETTINGS_PAGE);

    InitGenericListUi(&ListUi, USetupData.KeyboardList, GetSettingDescription);
    DrawGenericList(&ListUi,
                    2, 18,
                    xScreen - 3,
                    yScreen - 3);

    return HandleGenericList(&ListUi, DEVICE_SETTINGS_PAGE, Ir);
}


/*
 * Displays the LayoutSettingsPage.
 *
 * Next pages:
 *  DeviceSettingsPage
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
LayoutSettingsPage(PINPUT_RECORD Ir)
{
    GENERIC_LIST_UI ListUi;
    MUIDisplayPage(LAYOUT_SETTINGS_PAGE);

    InitGenericListUi(&ListUi, USetupData.LayoutList, GetSettingDescription);
    DrawGenericList(&ListUi,
                    2, 18,
                    xScreen - 3,
                    yScreen - 3);

    return HandleGenericList(&ListUi, DEVICE_SETTINGS_PAGE, Ir);
}


static BOOLEAN
IsMediumLargeEnough(
    _In_ ULONGLONG SizeInBytes)
{
    /* Retrieve the maximum size in MB (rounded up) */
    ULONGLONG SizeInMB = RoundingDivide(SizeInBytes, MB);

    /* Check the medium size */
    if (SizeInMB < USetupData.RequiredPartitionDiskSpace)
    {
        DPRINT1("Partition/Volume is too small (size: %I64u MB), required space is %lu MB\n",
                SizeInMB, USetupData.RequiredPartitionDiskSpace);
        return FALSE;
    }
    return TRUE;
}


/*
 * Displays the SelectPartitionPage.
 *
 * Next pages:
 *  SelectFileSystemPage (At once if unattended)
 *  SelectFileSystemPage (Default if free space is selected)
 *  CreatePartitionPage
 *  ConfirmDeleteSystemPartitionPage (if the selected partition is the system partition, aka with the boot flag set)
 *  DeletePartitionPage
 *  QuitPage
 *
 * SIDEEFFECTS
 *  Set InstallShortcut (only if not unattended + free space is selected)
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
SelectPartitionPage(PINPUT_RECORD Ir)
{
    PARTLIST_UI ListUi;
    ULONG Error;
    ULONGLONG MaxTargetSize;

    if (PartitionList == NULL)
    {
        PartitionList = CreatePartitionList();
        if (PartitionList == NULL)
        {
            if (IsUnattendedSetup)
            {
                UnattendedFatal("the list of disks could not be read", NULL, NULL);
                return QUIT_PAGE;
            }
            MUIDisplayError(ERROR_DRIVE_INFORMATION, Ir, POPUP_WAIT_ENTER);
            return QUIT_PAGE;
        }
        else if (IsListEmpty(&PartitionList->DiskListHead))
        {
            if (IsUnattendedSetup)
            {
                UnattendedFatal("no hard disk was found",
                                "Attach the disk the system is to be installed on.", NULL);
                return QUIT_PAGE;
            }
            DisplayNoHardDiskError(Ir);
            return QUIT_PAGE;
        }

        /*
         * An unattended setup does not go through the upgrade and repair page, which looks for the existing
         * installations (and, on a UEFI computer, works out which partition their boot entries name) before
         * anything on a disk is changed: do that search here, the list of installations is not needed.
         */
        if (IsUnattendedSetup && NtOsInstallsList == NULL)
        {
            PGENERIC_LIST Installations = CreateNTOSInstallationsList(PartitionList);

            if (Installations)
                DestroyGenericList(Installations, TRUE);
        }
    }

    if (RepairUpdateFlag)
    {
        ASSERT(CurrentInstallation);

        /* Determine the selected installation disk & partition.
         * It must exist and be valid, since this is the partition
         * where the existing installation already resides. */
        InstallPartition = SelectPartition(PartitionList,
                                           CurrentInstallation->DiskNumber,
                                           CurrentInstallation->PartitionNumber);
        if (!InstallPartition)
        {
            DPRINT1("RepairUpdateFlag == TRUE, SelectPartition() returned FALSE, assert!\n");
            ASSERT(FALSE);
        }
        ASSERT(InstallPartition->IsPartitioned);
        ASSERT(InstallPartition->Volume);

        return START_PARTITION_OPERATIONS_PAGE;
    }

    MUIDisplayPage(SELECT_PARTITION_PAGE);

    /* The first time, start with free space for the installation; without any, nothing is selected */
    if (!CurrentPartition)
        CurrentPartition = FindPreferredFreeSpace(PartitionList, USetupData.RequiredPartitionDiskSpace,
                                                  USetupData.SourcePath.Buffer);

    InitPartitionListUi(&ListUi, PartitionList,
                        CurrentPartition,
                        2, 21,
                        xScreen - 3,
                        yScreen - 3);
    DrawPartitionList(&ListUi);

    if (IsUnattendedSetup && AutounattendNoDestination())
    {
        /* The file names no disk and partition to install to, and no layout it may build: nothing is partitioned or
         * formatted because of it, and setup does not choose a disk by itself. */
        UnattendedFatal("autounattend.xml names no disk and partition to install to",
                        "Give InstallTo (DiskID and PartitionID), or a layout of one primary",
                        "partition on a disk with WillWipeDisk true; or install interactively.");
        return QUIT_PAGE;
    }

    if (IsUnattendedSetup) do
    {
        LONG AutoDisk;

        /* If DestinationDiskNumber or DestinationPartitionNumber are invalid
         * (see below), don't select the partition and show the list instead */
        if (USetupData.DestinationDiskNumber == -1 ||
            USetupData.DestinationPartitionNumber == -1)
        {
            break;
        }

        /* The disk AutoPartition looks at when the partition named in the file does not exist */
        AutoDisk = USetupData.DestinationDiskNumber;

        /* Determine the selected installation disk & partition */
        CurrentPartition = SelectPartitionByTableNumber(PartitionList,
                                                        USetupData.DestinationDiskNumber,
                                                        USetupData.DestinationPartitionNumber);

        /* Now reset DestinationDiskNumber and DestinationPartitionNumber
         * to *invalid* values, so that if the corresponding partition is
         * determined to be invalid by the code below or in CreateInstallPartition,
         * we don't reselect it when SelectPartitionPage() is called again */
        USetupData.DestinationDiskNumber = -1;
        USetupData.DestinationPartitionNumber = -1;

        // FIXME: Here and in the AutoPartition case below, the CurrentPartition
        // may actually be unsuitable (MBR-extended, non-simple volume...).
        // More checks need to be made here!
        //
        // NOTE: We don't check for CurrentPartition->Volume in case
        // the partition doesn't contain a recognized volume/none exists.
        // We also don't check whether IsPartitioned is TRUE, because if
        // the partition is still empty space, we'll try to partition it.
        if (CurrentPartition && !IsContainerPartition(CurrentPartition->PartitionType))
            goto CreateInstallPartition;

        if (USetupData.AutoPartition)
        {
            /* The first entry of the first disk */
            CurrentPartition = GetNextPartition(PartitionList, NULL);
            if (CurrentPartition && PartitionList->DiskListHead.Flink != &CurrentPartition->DiskEntry->ListEntry)
                CurrentPartition = NULL;
            // TODO: Do more checks, and loop until we find a valid partition.
            if (CurrentPartition && !IsContainerPartition(CurrentPartition->PartitionType) &&
                !CurrentPartition->IsPartitioned &&
                CurrentPartition->DiskEntry->DiskNumber == (ULONG)AutoDisk &&
                CurrentPartition->DiskEntry->MediaType == FixedMedia)
            {
                SetupLogFormat("AutoPartition: using the free space at the start of the disk list (disk %lu)",
                               CurrentPartition->DiskEntry->DiskNumber);
                goto CreateInstallPartition;
            }
            /* The first entry is a partition that exists (and holds somebody's data), or it is on another
             * disk than the file names: AutoPartition only creates a partition in free space of the disk the
             * file names, it never picks a partition or a disk the file did not name. It goes on to the first
             * free space of that disk (a disk that holds another system's partitions has its free space
             * after them). */
            {
                PPARTENTRY Free;

                SetupLogFormat("AutoPartition: the partition named in the file does not exist and the first entry of the"
                               " disk list is %s: not used", CurrentPartition ? "a partition in use or on another disk" : "none");
                for (Free = GetNextPartition(PartitionList, NULL); Free; Free = GetNextPartition(PartitionList, Free))
                {
                    if (Free->IsPartitioned || Free->LogicalPartition ||
                        Free->DiskEntry->DiskNumber != (ULONG)AutoDisk ||
                        Free->DiskEntry->MediaType != FixedMedia)
                        continue;
                    if (PartitionCreateChecks(Free, MB, 0) != NOT_AN_ERROR)
                        continue;
                    SetupLogFormat("AutoPartition: using the free space of disk %lu (%lu MB)", Free->DiskEntry->DiskNumber,
                                   (ULONG)(GetPartEntrySizeInBytes(Free) / MB));
                    CurrentPartition = Free;
                    goto CreateInstallPartition;
                }
                SetupLogFormat("AutoPartition: no free space on disk %ld that can hold a partition", AutoDisk);
            }
        }

        /* Nothing to install to and nobody to ask: stop with a message
         * instead of showing the partition list and waiting for a key */
        if (CurrentPartition && IsContainerPartition(CurrentPartition->PartitionType))
            UnattendedFatal("the selected partition is an extended partition",
                            "Choose a primary or logical partition (DestinationPartitionNumber)", NULL);
        else if (AutounattendIsXml())
            UnattendedFatal("the disk or partition named in autounattend.xml does not exist, is not a fixed disk, or has no room",
                            "Check DiskID and PartitionID of InstallTo, or name a disk with free space",
                            "(WillWipeDisk true, one Primary partition in CreatePartitions).");
        else
            UnattendedFatal("the disk or partition named in unattend.inf does not exist, is not a fixed disk, or has no room",
                            "Check DestinationDiskNumber and DestinationPartitionNumber, or",
                            "use a disk with free space and AutoPartition = 1.");
        return QUIT_PAGE;
    } while (0);

    while (TRUE)
    {
        ULONG uID;

        CurrentPartition = ListUi.CurrentPartition;

        /* Update status text */
        if (!CurrentPartition)
        {
            // FIXME: If we get a NULL current partition, this means that
            // the current disk is of unrecognized type. So we should display
            // instead a status string to initialize the disk with one of
            // the recognized partitioning schemes (MBR, later: GPT, etc.)
            // For the time being we don't have that, so use instead another
            // known string.
            uID = STRING_INSTALLCREATEPARTITION;
        }
        else
        {
            if (CurrentPartition->IsPartitioned)
            {
                uID = STRING_INSTALLDELETEPARTITION;
                if (!CurrentPartition->LogicalPartition &&
                    IsContainerPartition(CurrentPartition->PartitionType))
                {
                    uID = STRING_DELETEPARTITION;
                }
            }
            else
            {
                uID = STRING_INSTALLCREATEPARTITION;
                if (CurrentPartition->LogicalPartition)
                    uID = STRING_INSTALLCREATELOGICAL;
            }
        }
        CONSOLE_SetStatusText(MUIGetString(uID));

        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (ConfirmQuit(Ir))
            {
                DestroyPartitionList(PartitionList);
                PartitionList = NULL;
                return QUIT_PAGE;
            }
            return SELECT_PARTITION_PAGE;
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_DOWN))  /* DOWN */
        {
            ScrollUpDownPartitionList(&ListUi, TRUE);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_UP))  /* UP */
        {
            ScrollUpDownPartitionList(&ListUi, FALSE);
        }
        else if (!CurrentPartition)
        {
            /* The other keys act on the selected entry, and nothing is selected yet */
            continue;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_RETURN)  /* ENTER */
        {
            ASSERT(CurrentPartition);

            /* Don't select an extended partition for OS installation */
            if (IsContainerPartition(CurrentPartition->PartitionType))
                continue;

            /*
             * Check whether the user wants to install ReactOS on a disk that
             * is not recognized by the computer's firmware and if so, display
             * a warning since such disks may not be bootable.
             */
            if (CurrentPartition->DiskEntry->MediaType == FixedMedia &&
                !CurrentPartition->DiskEntry->BiosFound)
            {
                PopupError("The disk you have selected for installing " BRAND_PRODUCT_NAME "\n"
                           "is not visible by the firmware of your computer,\n"
                           "and so may not be bootable.\n"
                           "Press ENTER to continue anyway.",
                           MUIGetString(STRING_CONTINUE),
                           Ir, POPUP_WAIT_ENTER);
                // return SELECT_PARTITION_PAGE;
            }

            goto CreateInstallPartition;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == 'C')  /* C */
        {
            ASSERT(CurrentPartition);

            /* The size comes on the next page */
            Error = PartitionCreateChecks(CurrentPartition, MB, 0);
            if (Error != NOT_AN_ERROR)
            {
                MUIDisplayError(Error, Ir, POPUP_WAIT_ANY_KEY);
                return SELECT_PARTITION_PAGE;
            }

            PartCreateType = PartTypeData;
            return CREATE_PARTITION_PAGE;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == 'E')  /* E */
        {
            ASSERT(CurrentPartition);

            /* Don't create an extended partition within a logical partition */
            if (CurrentPartition->LogicalPartition)
                continue;

            Error = PartitionCreateChecks(CurrentPartition, MB, PARTITION_EXTENDED);
            if (Error != NOT_AN_ERROR)
            {
                MUIDisplayError(Error, Ir, POPUP_WAIT_ANY_KEY);
                return SELECT_PARTITION_PAGE;
            }

            PartCreateType = PartTypeExtended;
            return CREATE_PARTITION_PAGE;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == 'D')  /* D */
        {
            ASSERT(CurrentPartition);

            /* Ignore deletion in case this is not a partitioned entry */
            if (!CurrentPartition->IsPartitioned)
                continue;

// TODO: Do something similar before trying to format the partition?
            if (CurrentPartition->Volume && !CurrentPartition->Volume->New &&
                (CurrentPartition->Volume->FormatState != Unformatted))
            {
                UNICODE_STRING CurrentPartitionU;
                WCHAR PathBuffer[RTL_NUMBER_OF_FIELD(VOLINFO, DeviceName) + 1];

                ASSERT(CurrentPartition->PartitionNumber != 0);

                RtlStringCchPrintfW(PathBuffer, _countof(PathBuffer),
                                    L"%s\\", CurrentPartition->Volume->Info.DeviceName);
                RtlInitUnicodeString(&CurrentPartitionU, PathBuffer);

                /*
                 * Check whether the user attempts to delete the partition on which
                 * the installation source is present. If so, fail with an error.
                 */
                // &USetupData.SourceRootPath
                if (RtlPrefixUnicodeString(&CurrentPartitionU, &USetupData.SourcePath, TRUE))
                {
                    MUIDisplayError(ERROR_SOURCE_PATH, Ir, POPUP_WAIT_ENTER);
                    return SELECT_PARTITION_PAGE;
                }
            }

            if (CurrentPartition == PartitionList->SystemPartition ||
                IsPartitionActive(CurrentPartition))
            {
                return CONFIRM_DELETE_SYSTEM_PARTITION_PAGE;
            }

            return DELETE_PARTITION_PAGE;
        }
    }

CreateInstallPartition:
    ASSERT(CurrentPartition);
    ASSERT(!IsContainerPartition(CurrentPartition->PartitionType));

    /* UEFI firmware boots from GPT disks only; an MBR disk that still holds partitions cannot be used */
    if (IsMbrDiskUnusableForUefi(CurrentPartition->DiskEntry))
    {
        if (IsUnattendedSetup)
        {
            UnattendedFatal("the disk is MBR-partitioned and holds partitions",
                            "This UEFI computer cannot start from it: delete its partitions, or",
                            "name a disk that is blank or GPT-partitioned.");
            return QUIT_PAGE;
        }
        PopupError("The disk you have selected uses the MBR partition style,\n"
                   "which this UEFI computer cannot start " BRAND_PRODUCT_NAME " from.\n"
                   "Delete all its partitions to let Setup convert it to GPT,\n"
                   "or select another disk.\n"
                   "Press ENTER to continue.",
                   MUIGetString(STRING_CONTINUE),
                   Ir, POPUP_WAIT_ENTER);
        return SELECT_PARTITION_PAGE;
    }

    /* UEFI: never onto the boot files of the computer, nor onto a disk that Setup cannot finish on */
    switch (GetUefiInstallRefusal(CurrentPartition))
    {
        case UEFI_INSTALL_SPECIAL_PARTITION:
            if (IsUnattendedSetup)
            {
                UnattendedFatal("the partition is the EFI system, reserved or recovery one",
                                "Partitions are counted in table order: the EFI system one is 1.",
                                "Name the system partition, or use AutoPartition on a blank disk.");
                return QUIT_PAGE;
            }
            PopupError("The selected partition is the EFI system partition, the reserved\n"
                       "or the recovery partition of this computer. It holds the files that\n"
                       "start the operating systems and cannot be used for the installation.\n"
                       "Select another partition or unpartitioned space.\n"
                       "Press ENTER to continue.",
                       MUIGetString(STRING_CONTINUE),
                       Ir, POPUP_WAIT_ENTER);
            return SELECT_PARTITION_PAGE;

        case UEFI_INSTALL_SECTOR_SIZE:
            if (IsUnattendedSetup)
            {
                UnattendedFatal("the disk has sectors of neither 512 bytes nor 4 KiB",
                                "NitroOS installs onto disks with 512-byte or 4 KiB sectors only.", NULL);
                return QUIT_PAGE;
            }
            PopupError("The selected disk has sectors of neither 512 bytes nor 4 KiB.\n"
                       "NitroOS installs onto disks with 512-byte or 4 KiB sectors\n"
                       "only; nothing has been written to it. Select another disk.\n"
                       "Press ENTER to continue.",
                       MUIGetString(STRING_CONTINUE),
                       Ir, POPUP_WAIT_ENTER);
            return SELECT_PARTITION_PAGE;

        case UEFI_INSTALL_NO_VOLUME:
            if (IsUnattendedSetup)
            {
                UnattendedFatal("the partition belongs to another system (no volume)",
                                "Partitions are counted in table order: name a partition of this",
                                "system, or use AutoPartition on a disk with free space.");
                return QUIT_PAGE;
            }
            PopupError("The selected partition belongs to another system: Setup cannot\n"
                       "format it or copy files to it, so nothing has been written.\n"
                       "Select another partition or unpartitioned space.\n"
                       "Press ENTER to continue.",
                       MUIGetString(STRING_CONTINUE),
                       Ir, POPUP_WAIT_ENTER);
            return SELECT_PARTITION_PAGE;

        default:
            break;
    }

    /* Create the partition if the selected region is empty */
    if (!CurrentPartition->IsPartitioned)
    {
        ULONGLONG NewSize = 0ULL;

        /* Unattended: PartitionSizeMB limits the new partition (0 = the whole empty space) */
        if (IsUnattendedSetup && USetupData.PartitionSizeMB)
        {
            NewSize = (ULONGLONG)USetupData.PartitionSizeMB * MB;
            if (NewSize >= GetPartEntrySizeInBytes(CurrentPartition))
            {
                SetupLogFormat("PartitionSizeMB %lu is not smaller than the free space: using all of it",
                               USetupData.PartitionSizeMB);
                NewSize = 0ULL;
            }
        }

        Error = PartitionCreateChecks(CurrentPartition, NewSize, 0);
        if (Error != NOT_AN_ERROR)
        {
            if (IsUnattendedSetup)
            {
                UnattendedFatal("the partition cannot be created in the free space",
                                "Check PartitionSizeMB and the disk (an MBR disk holds four partitions,",
                                "in its first 2 TB with 512-byte sectors).");
                return QUIT_PAGE;
            }
            MUIDisplayError(Error, Ir, POPUP_WAIT_ANY_KEY);
            return SELECT_PARTITION_PAGE;
        }

        /* Automatically create the partition on the whole empty space (or the
         * size the answer file asks for); it will be formatted later with default parameters */
        CreatePartition(PartitionList,
                        CurrentPartition,
                        NewSize,
                        0);
        ASSERT(CurrentPartition->IsPartitioned);
        if (CurrentPartition->Volume)
            CurrentPartition->Volume->New |= VOLUME_NEW_AUTOCREATE;
        if (IsUnattendedSetup)
            SetupLogFormat("created a partition of %lu MB", (ULONG)(GetPartEntrySizeInBytes(CurrentPartition) / MB));
    }

    /* Verify the target medium size */
    MaxTargetSize = GetPartEntrySizeInBytes(CurrentPartition);
    if (!IsMediumLargeEnough(MaxTargetSize))
    {
        if (IsUnattendedSetup)
        {
            UnattendedFatal("the partition is too small for the installation",
                            "Use a larger disk or a larger PartitionSizeMB.", NULL);
            return QUIT_PAGE;
        }
        MUIDisplayError(ERROR_INSUFFICIENT_PARTITION_SIZE, Ir, POPUP_WAIT_ANY_KEY,
                        USetupData.RequiredPartitionDiskSpace);
        return SELECT_PARTITION_PAGE; /* Let the user select another partition */
    }

    InstallPartition = CurrentPartition;
    return START_PARTITION_OPERATIONS_PAGE;
}


#define PARTITION_SIZE_INPUT_FIELD_LENGTH 9
/* Restriction for MaxSize */
#define PARTITION_MAXSIZE (pow(10, (PARTITION_SIZE_INPUT_FIELD_LENGTH - 1)) - 1)

static VOID
ShowPartitionSizeInputBox(SHORT Left,
                          SHORT Top,
                          SHORT Right,
                          SHORT Bottom,
                          ULONG MaxSize,
                          PWSTR InputBuffer,
                          PBOOLEAN Quit,
                          PBOOLEAN Cancel)
{
    INPUT_RECORD Ir;
    COORD coPos;
    DWORD Written;
    CHAR Buffer[128];
    INT Length, Pos;
    WCHAR ch;
    SHORT iLeft;
    SHORT iTop;

    if (Quit != NULL)
        *Quit = FALSE;

    if (Cancel != NULL)
        *Cancel = FALSE;

    DrawBox(Left, Top, Right - Left + 1, Bottom - Top + 1);

    /* Print message */
    coPos.X = Left + 2;
    coPos.Y = Top + 2;
    strcpy(Buffer, MUIGetString(STRING_PARTITIONSIZE));
    iLeft = coPos.X + (USHORT)strlen(Buffer) + 1;
    iTop = coPos.Y;

    WriteConsoleOutputCharacterA(StdOutput,
                                 Buffer,
                                 strlen(Buffer),
                                 coPos,
                                 &Written);

    sprintf(Buffer, MUIGetString(STRING_MAXSIZE), MaxSize);
    coPos.X = iLeft + PARTITION_SIZE_INPUT_FIELD_LENGTH + 1;
    coPos.Y = iTop;
    WriteConsoleOutputCharacterA(StdOutput,
                                 Buffer,
                                 strlen(Buffer),
                                 coPos,
                                 &Written);

    _swprintf(InputBuffer, L"%lu", MaxSize);
    Length = wcslen(InputBuffer);
    Pos = Length;
    CONSOLE_SetInputTextXY(iLeft,
                           iTop,
                           PARTITION_SIZE_INPUT_FIELD_LENGTH,
                           InputBuffer);
    CONSOLE_SetCursorXY(iLeft + Length, iTop);
    CONSOLE_SetCursorType(TRUE, TRUE);

    while (TRUE)
    {
        CONSOLE_ConInKey(&Ir);

        if ((Ir.Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir.Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (Quit != NULL)
                *Quit = TRUE;

            InputBuffer[0] = UNICODE_NULL;
            break;
        }
        else if (Ir.Event.KeyEvent.wVirtualKeyCode == VK_RETURN)    /* ENTER */
        {
            break;
        }
        else if (Ir.Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE)    /* ESC */
        {
            if (Cancel != NULL)
                *Cancel = TRUE;

            InputBuffer[0] = UNICODE_NULL;
            break;
        }
        else if ((Ir.Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir.Event.KeyEvent.wVirtualKeyCode == VK_HOME))  /* HOME */
        {
            Pos = 0;
            CONSOLE_SetCursorXY(iLeft + Pos, iTop);
        }
        else if ((Ir.Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir.Event.KeyEvent.wVirtualKeyCode == VK_END))  /* END */
        {
            Pos = Length;
            CONSOLE_SetCursorXY(iLeft + Pos, iTop);
        }
        else if ((Ir.Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir.Event.KeyEvent.wVirtualKeyCode == VK_LEFT))  /* LEFT */
        {
            if (Pos > 0)
            {
                Pos--;
                CONSOLE_SetCursorXY(iLeft + Pos, iTop);
            }
        }
        else if ((Ir.Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir.Event.KeyEvent.wVirtualKeyCode == VK_RIGHT))  /* RIGHT */
        {
            if (Pos < Length)
            {
                Pos++;
                CONSOLE_SetCursorXY(iLeft + Pos, iTop);
            }
        }
        else if ((Ir.Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir.Event.KeyEvent.wVirtualKeyCode == VK_DELETE))  /* DEL */
        {
            if (Pos < Length)
            {
                memmove(&InputBuffer[Pos],
                        &InputBuffer[Pos + 1],
                        (Length - Pos - 1) * sizeof(WCHAR));
                InputBuffer[Length - 1] = UNICODE_NULL;

                Length--;
                CONSOLE_SetInputTextXY(iLeft,
                                       iTop,
                                       PARTITION_SIZE_INPUT_FIELD_LENGTH,
                                       InputBuffer);
                CONSOLE_SetCursorXY(iLeft + Pos, iTop);
            }
        }
        else if (Ir.Event.KeyEvent.wVirtualKeyCode == VK_BACK)  /* BACKSPACE */
        {
            if (Pos > 0)
            {
                if (Pos < Length)
                    memmove(&InputBuffer[Pos - 1],
                            &InputBuffer[Pos],
                            (Length - Pos) * sizeof(WCHAR));
                InputBuffer[Length - 1] = UNICODE_NULL;

                Pos--;
                Length--;
                CONSOLE_SetInputTextXY(iLeft,
                                       iTop,
                                       PARTITION_SIZE_INPUT_FIELD_LENGTH,
                                       InputBuffer);
                CONSOLE_SetCursorXY(iLeft + Pos, iTop);
            }
        }
        else if (Ir.Event.KeyEvent.uChar.AsciiChar != 0x00)
        {
            if (Length < PARTITION_SIZE_INPUT_FIELD_LENGTH - 1)
            {
                ch = (WCHAR)Ir.Event.KeyEvent.uChar.AsciiChar;

                if ((ch >= L'0') && (ch <= L'9'))
                {
                    if (Pos < Length)
                        memmove(&InputBuffer[Pos + 1],
                                &InputBuffer[Pos],
                                (Length - Pos) * sizeof(WCHAR));
                    InputBuffer[Length + 1] = UNICODE_NULL;
                    InputBuffer[Pos] = ch;

                    Pos++;
                    Length++;
                    CONSOLE_SetInputTextXY(iLeft,
                                           iTop,
                                           PARTITION_SIZE_INPUT_FIELD_LENGTH,
                                           InputBuffer);
                    CONSOLE_SetCursorXY(iLeft + Pos, iTop);
                }
            }
        }
    }

    CONSOLE_SetCursorType(TRUE, FALSE);
}


/*
 * Displays the CreatePartitionPage.
 *
 * Next pages:
 *  SelectPartitionPage
 *  SelectFileSystemPage (default)
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
CreatePartitionPage(PINPUT_RECORD Ir)
{
    PPARTENTRY PartEntry;
    PDISKENTRY DiskEntry;
    ULONG uID;
    ULONG MaxSize;
    ULONGLONG MaxPartSize, PartSize;
    BOOLEAN Quit, Cancel;
    WCHAR InputBuffer[50];
    CHAR LineBuffer[100];

    if (PartitionList == NULL || CurrentPartition == NULL)
    {
        /* FIXME: show an error dialog */
        return QUIT_PAGE;
    }

    if (PartCreateType == PartTypeData)
    {
        uID = STRING_CHOOSE_NEW_PARTITION;
        if (CurrentPartition->LogicalPartition)
            uID = STRING_CHOOSE_NEW_LOGICAL_PARTITION;
    }
    else // if (PartCreateType == PartTypeExtended)
    {
        uID = STRING_CHOOSE_NEW_EXTENDED_PARTITION;
    }

    CONSOLE_SetTextXY(6, 8, MUIGetString(uID));

    PartEntry = CurrentPartition;
    DiskEntry = CurrentPartition->DiskEntry;

    DiskDescription(DiskEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_PrintTextXY(6, 10, MUIGetString(STRING_HDDISK1),
                        LineBuffer);

    CONSOLE_SetTextXY(6, 12, MUIGetString(STRING_HDPARTSIZE));

    CONSOLE_SetStatusText(MUIGetString(STRING_CREATEPARTITION));

    MaxPartSize = GetPartEntrySizeInBytes(PartEntry);

    /* UEFI: the EFI system and the reserved partitions are created first, out of this space */
    {
        ULONGLONG Overhead = GetEfiPartitionsOverhead(PartEntry);
        if (Overhead && MaxPartSize > Overhead + MB)
            MaxPartSize -= Overhead;
    }

    while (TRUE)
    {
        /* Retrieve the maximum size in MB (rounded up)
         * and cap it with what the user can enter */
        MaxSize = (ULONG)RoundingDivide(MaxPartSize, MB);
        MaxSize = min(MaxSize, PARTITION_MAXSIZE);

        ShowPartitionSizeInputBox(12, 14, xScreen - 12, 17,
                                  MaxSize, InputBuffer, &Quit, &Cancel);
        if (Quit)
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            break;
        }
        else if (Cancel)
        {
            return SELECT_PARTITION_PAGE;
        }

        PartSize = _wcstoui64(InputBuffer, NULL, 10);

        /* Retry if too small or too large */
        if ((PartSize < 1) || (PartSize > MaxSize))
            continue;

        /*
         * If the input size, given in MB, specifies the maximum partition
         * size, it may slightly under- or over-estimate the latter due to
         * rounding error. In this case, use all of the unpartitioned space.
         * Otherwise, directly convert the size to bytes.
         */
        if (PartSize == MaxSize)
            PartSize = MaxPartSize;
        else // if (PartSize < MaxSize)
            PartSize *= MB;
        DPRINT("Partition size: %I64u bytes\n", PartSize);

        ASSERT(PartSize <= MaxPartSize);

        if (PartitionCreateChecks(CurrentPartition, PartSize,
                                  (PartCreateType == PartTypeData) ? 0 : PARTITION_EXTENDED) == ERROR_BEYOND_MBR_LIMIT)
        {
            MUIDisplayError(ERROR_BEYOND_MBR_LIMIT, Ir, POPUP_WAIT_ENTER);
            return SELECT_PARTITION_PAGE;
        }

        CreatePartition(PartitionList,
                        CurrentPartition,
                        PartSize,
                        (PartCreateType == PartTypeData)
                            ? 0
                     // (PartCreateType == PartTypeExtended)
                            : PARTITION_EXTENDED);

        return SELECT_PARTITION_PAGE;
    }

    return CREATE_PARTITION_PAGE;
}


/*
 * Displays the ConfirmDeleteSystemPartitionPage.
 *
 * Next pages:
 *  DeletePartitionPage (default)
 *  SelectPartitionPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
ConfirmDeleteSystemPartitionPage(PINPUT_RECORD Ir)
{
    MUIDisplayPage(CONFIRM_DELETE_SYSTEM_PARTITION_PAGE);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            break;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_RETURN) /* ENTER */
        {
            return DELETE_PARTITION_PAGE;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE)  /* ESC */
        {
            return SELECT_PARTITION_PAGE;
        }
    }

    return CONFIRM_DELETE_SYSTEM_PARTITION_PAGE;
}


/*
 * Displays the DeletePartitionPage.
 *
 * Next pages:
 *  SelectPartitionPage (default)
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
DeletePartitionPage(PINPUT_RECORD Ir)
{
    PPARTENTRY PartEntry;
    PDISKENTRY DiskEntry;
    CHAR LineBuffer[100];

    if (PartitionList == NULL || CurrentPartition == NULL)
    {
        /* FIXME: show an error dialog */
        return QUIT_PAGE;
    }

    PartEntry = CurrentPartition;
    DiskEntry = CurrentPartition->DiskEntry;

    MUIDisplayPage(DELETE_PARTITION_PAGE);

    PartitionDescription(PartEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_SetTextXY(6, 10, LineBuffer);

    DiskDescription(DiskEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_PrintTextXY(6, 12, MUIGetString(STRING_HDDISK2),
                        LineBuffer);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            break;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE)  /* ESC */
        {
            return SELECT_PARTITION_PAGE;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == 'L') /* L */
        {
            DeletePartition(PartitionList,
                            CurrentPartition,
                            &CurrentPartition);
            return SELECT_PARTITION_PAGE;
        }
    }

    return DELETE_PARTITION_PAGE;
}


/*
 * Displays the SelectFileSystemPage.
 *
 * Next pages:
 *  CheckFileSystemPage (At once if RepairUpdate is selected)
 *  CheckFileSystemPage (At once if Unattended and not USetupData.FormatPartition)
 *  FormatPartitionPage (Default, at once if Unattended and USetupData.FormatPartition)
 *  SelectPartitionPage (If the user aborts)
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
// PFSVOL_CALLBACK
static FSVOL_OP
CALLBACK
FsVolCallback(
    _In_opt_ PVOID Context,
    _In_ FSVOLNOTIFY FormatStatus,
    _In_ ULONG_PTR Param1,
    _In_ ULONG_PTR Param2);

typedef struct _FSVOL_CONTEXT
{
    PINPUT_RECORD Ir;
    PAGE_NUMBER NextPageOnAbort;
} FSVOL_CONTEXT, *PFSVOL_CONTEXT;

static PAGE_NUMBER
StartPartitionOperationsPage(PINPUT_RECORD Ir)
{
    FSVOL_CONTEXT FsVolContext = {Ir, QUIT_PAGE};
    BOOLEAN Success;
    PPARTENTRY OldSystemPartition;

    if (PartitionList == NULL || InstallPartition == NULL)
    {
        /* FIXME: show an error dialog */
        return QUIT_PAGE;
    }

    /* The partition that is the active system partition of its disk now (InitSystemPartition changes it) */
    OldSystemPartition = PartitionList->SystemPartition;

    /* Find or set the active system partition before starting formatting */
    SystemPartition = NULL;
    if (RepairUpdateFlag && !PartitionList->IsUefi && InstallPartition->DiskEntry->MediaType == FixedMedia &&
        (SystemPartition = GetUpdateSystemPartition(CurrentInstallation, InstallPartition)) != NULL)
    {
        /*
         * An update or repair keeps the boot loader where the installation has it: the partition whose boot store
         * (freeldr.ini) lists the installation (its own, or the system partition of disk 0 for the default
         * second-disk installation). Looking for a system partition on the BIOS boot disk instead creates one on an
         * empty first disk (the old system on the second one), and the format of it is skipped for a repair:
         * an active partition without a file system, which fails the check and stops the firmware at that disk.
         * When the store is on a partition that cannot take a boot sector (logical, another file system) the
         * choice of a new installation is used.
         */
        Success = TRUE;
    }
    else
    {
        SystemPartition = NULL;
    }
    if (!SystemPartition)
    Success = InitSystemPartition(PartitionList,
                                  InstallPartition,
                                  &SystemPartition,
                                  FsVolCallback,
                                  &FsVolContext);
    if (!Success)
        return FsVolContext.NextPageOnAbort;
    //
    // FIXME?? If cannot use any system partition, install FreeLdr on floppy / removable media??
    //

    /* An unattended setup writes only to the disk the answer file names, with one exception: the boot files go to
     * a partition that already holds a file system, on whatever disk the firmware starts from. Nothing is on disk
     * yet (the changes are in memory until FsVolCommitOpsQueue): stop when the system partition would have to
     * be created or formatted on a disk the file does not name, or an existing partition of the named disk
     * that is not the installation partition would be formatted. */
    if (IsUnattendedSetup && SystemPartition && SystemPartition != InstallPartition)
    {
        BOOLEAN OtherDisk = (SystemPartition->DiskEntry != InstallPartition->DiskEntry);
        BOOLEAN WouldWrite = SystemPartition->New || !SystemVolume || SystemVolume->FormatState != Formatted;

        if (WouldWrite && (OtherDisk || !SystemPartition->New))
        {
            static CHAR StopText[180];

            if (OtherDisk)
                RtlStringCchPrintfA(StopText, ARRAYSIZE(StopText),
                                    "the boot files need a new or formatted partition on disk %lu, which the answer file does not name",
                                    SystemPartition->DiskEntry->DiskNumber);
            else
                RtlStringCchPrintfA(StopText, ARRAYSIZE(StopText),
                                    "the boot files would need partition %lu of disk %lu to be formatted, and it is not the one the answer file names",
                                    SystemPartition->OnDiskPartitionNumber, SystemPartition->DiskEntry->DiskNumber);
            UnattendedFatal(StopText,
                            "Name that disk in the answer file, prepare a formatted partition on it, or",
                            "install interactively.");
            return QUIT_PAGE;
        }
        /* On another disk the boot files go only to the partition that is already active there: setting or
         * moving the active partition (and the boot code with it) is a change of a disk the file does not name */
        if (OtherDisk && SystemPartition != OldSystemPartition)
        {
            static CHAR ActiveText[160];

            RtlStringCchPrintfA(ActiveText, ARRAYSIZE(ActiveText),
                                "the boot files would set or move the active partition of disk %lu, which the answer file does not name",
                                SystemPartition->DiskEntry->DiskNumber);
            UnattendedFatal(ActiveText,
                            "Name that disk in the answer file, make its active partition one the setup supports, or",
                            "install interactively.");
            return QUIT_PAGE;
        }
        if (OtherDisk)
            SetupLogFormat("Boot files go to disk %lu partition %lu, which the answer file does not name: the BIOS starts from that disk",
                           SystemPartition->DiskEntry->DiskNumber, SystemPartition->OnDiskPartitionNumber);
    }

    /* An EFI system partition that was on the disk before this run and has no file system that can be read may
     * still hold another system: it is never formatted here. Nothing is on disk yet */
    if (PartitionList->IsUefi && SystemPartition && SystemPartition != InstallPartition &&
        SystemVolume && !SystemVolume->New && SystemVolume->FormatState != Formatted)
    {
        static CHAR RefusalText[512];
        PCSTR Advice;

        DPRINT1("Not formatting the EFI system partition %lu of disk %lu: it has no readable file system\n",
                SystemPartition->OnDiskPartitionNumber, SystemPartition->DiskEntry->DiskNumber);

        /* An update or repair has no partition list to send the user to */
        if (RepairUpdateFlag)
        {
            Advice = "Setup cannot update or repair the installation like this.";
        }
        else if (DisksWritten)
        {
            Advice = "Setup has already written to a disk and cannot go on. Start Setup\n"
                     "again. If nothing on that partition is needed, delete it in the\n"
                     "partition list then.";
        }
        else
        {
            Advice = "If nothing on it is needed, delete that partition in the partition\n"
                     "list and select where to install again.";
        }
        RtlStringCchPrintfA(RefusalText, ARRAYSIZE(RefusalText),
                            "The EFI system partition (partition %lu of disk %lu, %I64u MB) has no\n"
                            "file system that Setup can read. Setup does not format it%s\n"
                            "\n"
                            "%s",
                            SystemPartition->OnDiskPartitionNumber,
                            SystemPartition->DiskEntry->DiskNumber,
                            GetPartEntrySizeInBytes(SystemPartition) / MB,
                            DisksWritten ? "." : ", and\nnothing was written to the disks.",
                            Advice);
        PopupError(RefusalText, MUIGetString(STRING_CONTINUE), Ir, POPUP_WAIT_ENTER);

        if (RepairUpdateFlag || DisksWritten)
            return QUIT_PAGE;

        /* Nothing is on disk yet. Read the disks again: what was prepared for this choice (the installation
         * partition, and with it anything on a disk that may not be chosen again) is dropped. The list of
         * installations points into the old partition list and goes with it */
        if (NtOsInstallsList)
        {
            DestroyGenericList(NtOsInstallsList, TRUE);
            NtOsInstallsList = NULL;
        }
        DestroyPartitionList(PartitionList);
        PartitionList = NULL;
        CurrentPartition = NULL;
        InstallPartition = NULL;
        SystemPartition = NULL;
        return SELECT_PARTITION_PAGE;
    }

    /* Formatting and copying need a volume for both the system and the installation partition: when one has
     * none (another system's partition) stop with the message of a missing system partition, not a crash */
    if (!SystemVolume || !InstallVolume)
    {
        DPRINT1("No volume: system partition %p, installation partition %p\n", SystemVolume, InstallVolume);
        FsVolCallback(&FsVolContext, FSVOLNOTIFY_PARTITIONERROR, ERROR_SYSTEM_PARTITION_NOT_FOUND, 0);
        return FsVolContext.NextPageOnAbort;
    }

    /* Set the AUTOCREATE flag if the system partition was automatically created */
    if (SystemPartition->New && SystemVolume)
        SystemVolume->New |= VOLUME_NEW_AUTOCREATE;

    CONSOLE_ClearScreen();
    CONSOLE_Flush();

    /* Apply all pending operations on partitions: formatting and checking.
     * This writes the partition tables first, and the user can still go back */
    DisksWritten = TRUE;
    Success = FsVolCommitOpsQueue(PartitionList,
                                  SystemVolume,
                                  InstallVolume,
                                  FsVolCallback,
                                  &FsVolContext);
    if (!Success)
        return FsVolContext.NextPageOnAbort;
    return BOOTLOADER_SELECT_PAGE;
}

static BOOLEAN
ChangeSystemPartitionPage(
    IN PINPUT_RECORD Ir,
    IN PPARTENTRY SystemPartition)
{
    PPARTENTRY PartEntry;
    PDISKENTRY DiskEntry;
    CHAR LineBuffer[100];

    // CONSOLE_ClearScreen();
    // CONSOLE_Flush();
    MUIDisplayPage(CHANGE_SYSTEM_PARTITION);

    PartEntry = PartitionList->SystemPartition;
    DiskEntry = PartEntry->DiskEntry;

    PartitionDescription(PartEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_SetTextXY(8, 10, LineBuffer);

    DiskDescription(DiskEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_PrintTextXY(8, 14, MUIGetString(STRING_HDDISK1),
                        LineBuffer);


    PartEntry = SystemPartition;
    DiskEntry = PartEntry->DiskEntry;

    PartitionDescription(PartEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_SetTextXY(8, 23, LineBuffer);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_RETURN) /* ENTER */
            break;
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE)  /* ESC */
            return FALSE;
    }

    return TRUE;
}

static VOID
ResetFileSystemList(VOID)
{
    if (!FileSystemList)
        return;

    DestroyFileSystemList(FileSystemList);
    FileSystemList = NULL;
}

static FSVOL_OP
SelectFileSystemPage(
    _In_ PFSVOL_CONTEXT FsVolContext,
    _In_ PVOLENTRY Volume)
{
    PINPUT_RECORD Ir = FsVolContext->Ir;
    PPARTENTRY PartEntry = Volume->PartEntry;
    PDISKENTRY DiskEntry = PartEntry->DiskEntry;
    PCWSTR DefaultFs;
    BOOLEAN ForceFormat;
    CHAR LineBuffer[100];

    DPRINT("SelectFileSystemPage()\n");

    ForceFormat = (Volume->New || Volume->FormatState == Unformatted);

Restart:
    /* Reset the file system list for each volume that is to be formatted */
    ResetFileSystemList();

    CONSOLE_ClearScreen();
    CONSOLE_Flush();
    MUIDisplayPage(SELECT_FILE_SYSTEM_PAGE);

    if (Volume->New & VOLUME_NEW_AUTOCREATE)
    {
        Volume->New &= ~VOLUME_NEW_AUTOCREATE;

        CONSOLE_SetTextXY(6, 8, MUIGetString(STRING_NEWPARTITION));
    }
    else if (Volume->New)
    {
        ULONG uID;

        if (Volume == SystemVolume)
            uID = STRING_NONFORMATTEDSYSTEMPART;
        else if (Volume == InstallVolume)
            uID = STRING_NONFORMATTEDPART;
        else
            uID = STRING_NONFORMATTEDOTHERPART;

        CONSOLE_SetTextXY(6, 8, MUIGetString(uID));
    }
    else
    {
        CONSOLE_SetTextXY(6, 8, MUIGetString(STRING_INSTALLONPART));
    }

    PartitionDescription(PartEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_SetTextXY(6, 10, LineBuffer);

    DiskDescription(DiskEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_PrintTextXY(6, 12, MUIGetString(STRING_HDDISK2),
                        LineBuffer);

    /* Show "This Partition will be formatted next" only if it is unformatted */
    if (ForceFormat)
        CONSOLE_SetTextXY(6, 14, MUIGetString(STRING_PARTFORMAT));

    ASSERT(!FileSystemList);

    if (IsUnattendedSetup && Volume != InstallVolume)
    {
        /* A separate system partition (the boot files) gets FAT, whatever FsType says */
        DefaultFs = L"FAT";
    }
    else if (IsUnattendedSetup)
    {
        /* In unattended mode, preselect the file system of the installation volume */
        switch (USetupData.FsType)
        {
            /* 1 is for BtrFS */
            case 1:
                DefaultFs = L"BTRFS";
                break;

            /* 2 is for NTFS */
            case 2:
                DefaultFs = L"NTFS";
                break;

            /* 0 is for FAT; if we don't understand input, default to FAT */
            default:
                DefaultFs = L"FAT";
                break;
        }
    }
    else
    {
        /*
         * By default the volume ReactOS is installed on gets NTFS; any other
         * volume (a separate system partition with the boot files) gets FAT.
         * Every registered file system stays selectable.
         */
        DefaultFs = (Volume == InstallVolume) ? L"NTFS" : L"FAT";
    }

    /* Create the file system list */
    // TODO: Display only the FSes compatible with the selected volume!
    FileSystemList = CreateFileSystemList(6, 26, ForceFormat, DefaultFs);
    if (!FileSystemList)
    {
        /* FIXME: show an error dialog */
        FsVolContext->NextPageOnAbort = QUIT_PAGE;
        return FSVOL_ABORT;
    }

    if (IsUnattendedSetup)
    {
        /* In unattended setup, directly format the partition if requested.
         * Otherwise, skip the partition if it doesn't require formatting.
         * A volume that has to be formatted (a new partition, an unformatted
         * one) is formatted whatever FormatPartition says: there is nobody to ask. */
        if (USetupData.FormatPartition || ForceFormat)
        {
            /* QuickFormat = 0: choose the full-format entry of the same file system */
            if (!USetupData.QuickFormat && FileSystemList->Selected && FileSystemList->Selected->FileSystem)
            {
                PLIST_ENTRY Entry;
                for (Entry = FileSystemList->ListHead.Flink; Entry != &FileSystemList->ListHead; Entry = Entry->Flink)
                {
                    PFILE_SYSTEM_ITEM Item = CONTAINING_RECORD(Entry, FILE_SYSTEM_ITEM, ListEntry);
                    if (Item->FileSystem && !Item->QuickFormat &&
                        !_wcsicmp(Item->FileSystem, FileSystemList->Selected->FileSystem))
                    {
                        FileSystemList->Selected = Item;
                        break;
                    }
                }
            }
            if (!USetupData.FormatPartition)
                SetupLogLine("FormatPartition = 0 ignored: the partition is new or unformatted and has to be formatted");
            SetupLogFormat("formatting %S (%s)", FileSystemList->Selected->FileSystem ? FileSystemList->Selected->FileSystem : L"?",
                           FileSystemList->Selected->QuickFormat ? "quick" : "full");
            return FSVOL_DOIT;
        }
        else
        {
            /* Skip formatting this volume, but file system checks will be performed */
            return FSVOL_SKIP;
        }
    }

    DrawFileSystemList(FileSystemList);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (ConfirmQuit(Ir))
            {
                FsVolContext->NextPageOnAbort = QUIT_PAGE;
                return FSVOL_ABORT;
            }
            break;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE)  /* ESC */
        {
            FsVolContext->NextPageOnAbort = SELECT_PARTITION_PAGE;
            return FSVOL_ABORT;
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_DOWN))  /* DOWN */
        {
            ScrollDownFileSystemList(FileSystemList);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_UP))  /* UP */
        {
            ScrollUpFileSystemList(FileSystemList);
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_RETURN) /* ENTER */
        {
            if (!FileSystemList->Selected->FileSystem)
            {
                /* The 'Keep existing filesystem' entry was chosen,
                 * the volume must be already formatted */
                ASSERT(!ForceFormat);

                /* Skip formatting this volume. We will also ignore
                 * file system checks on it, unless it is either the
                 * system or the installation volume. */
                if ((Volume != SystemVolume) && (Volume != InstallVolume))
                    Volume->NeedsCheck = FALSE;

                return FSVOL_SKIP;
            }
            else
            {
                /* Format this volume */
                return FSVOL_DOIT;
            }
        }
    }

    goto Restart;
}

static FSVOL_OP
FormatPartitionPage(
    _In_ PFSVOL_CONTEXT FsVolContext,
    _In_ PVOLENTRY Volume)
{
    PINPUT_RECORD Ir = FsVolContext->Ir;
    PPARTENTRY PartEntry = Volume->PartEntry;
    PDISKENTRY DiskEntry = PartEntry->DiskEntry;
    CHAR LineBuffer[100];

Restart:
    CONSOLE_ClearScreen();
    CONSOLE_Flush();
    MUIDisplayPage(FORMAT_PARTITION_PAGE);

    PartitionDescription(PartEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_SetTextXY(6, 10, LineBuffer);

    DiskDescription(DiskEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_PrintTextXY(6, 12, MUIGetString(STRING_HDDISK2),
                        LineBuffer);

    while (TRUE)
    {
        if (!IsUnattendedSetup)
            CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (ConfirmQuit(Ir))
            {
                FsVolContext->NextPageOnAbort = QUIT_PAGE;
                return FSVOL_ABORT;
            }
            goto Restart;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE)  /* ESC */
        {
            FsVolContext->NextPageOnAbort = SELECT_PARTITION_PAGE;
            return FSVOL_ABORT;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_RETURN || IsUnattendedSetup) /* ENTER */
        {
            /*
             * Remove the "Press ENTER to continue" message prompt when the ENTER
             * key is pressed as the user wants to begin the partition formatting.
             */
            MUIClearStyledText(FORMAT_PARTITION_PAGE, TEXT_ID_FORMAT_PROMPT, TEXT_TYPE_REGULAR);
            CONSOLE_SetStatusText(MUIGetString(STRING_PLEASEWAIT));

            return FSVOL_DOIT;
        }
    }
}

static VOID
CheckFileSystemPage(
    _In_ PVOLENTRY Volume)
{
    PPARTENTRY PartEntry = Volume->PartEntry;
    PDISKENTRY DiskEntry = PartEntry->DiskEntry;
    CHAR LineBuffer[100];

    CONSOLE_ClearScreen();
    CONSOLE_Flush();
    MUIDisplayPage(CHECK_FILE_SYSTEM_PAGE);

    PartitionDescription(PartEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_SetTextXY(6, 10, LineBuffer);

    DiskDescription(DiskEntry, LineBuffer, ARRAYSIZE(LineBuffer));
    CONSOLE_PrintTextXY(6, 12, MUIGetString(STRING_HDDISK2),
                        LineBuffer);
}

// PFSVOL_CALLBACK
static FSVOL_OP
CALLBACK
FsVolCallback(
    _In_opt_ PVOID Context,
    _In_ FSVOLNOTIFY FormatStatus,
    _In_ ULONG_PTR Param1,
    _In_ ULONG_PTR Param2)
{
    PFSVOL_CONTEXT FsVolContext = (PFSVOL_CONTEXT)Context;
    PINPUT_RECORD Ir = FsVolContext->Ir;

    switch (FormatStatus)
    {
    // FIXME: Deprecate!
    case ChangeSystemPartition:
    {
        PPARTENTRY SystemPartition = (PPARTENTRY)Param1;

        FsVolContext->NextPageOnAbort = SELECT_PARTITION_PAGE;
        if (IsUnattendedSetup)
        {
            /* Nobody is there to press a key: the decision is logged, and what it leads to is checked (and may
             * stop the setup) in StartPartitionOperationsPage before anything is written */
            FsVolContext->NextPageOnAbort = QUIT_PAGE;

            /* Using it would move the active partition of a disk that the answer file does not name */
            if (InstallPartition && SystemPartition->DiskEntry != InstallPartition->DiskEntry)
            {
                static CHAR StopText[160];

                RtlStringCchPrintfA(StopText, ARRAYSIZE(StopText),
                                    "the boot files would move the active partition of disk %lu, which the answer file does not name",
                                    SystemPartition->DiskEntry->DiskNumber);
                UnattendedFatal(StopText,
                                "Name that disk in the answer file, make its active partition one the setup supports, or",
                                "install interactively.");
                return FSVOL_ABORT;
            }
            SetupLogFormat("The system partition is partition %lu of disk %lu, not the active one found: using it",
                           SystemPartition->OnDiskPartitionNumber, SystemPartition->DiskEntry->DiskNumber);
            return FSVOL_DOIT;
        }
        if (ChangeSystemPartitionPage(Ir, SystemPartition))
            return FSVOL_DOIT;
        return FSVOL_ABORT;
    }

    case FSVOLNOTIFY_PARTITIONERROR:
    {
        switch (Param1)
        {
        case STATUS_PARTITION_FAILURE:
        {
            MUIDisplayError(ERROR_WRITE_PTABLE, Ir, POPUP_WAIT_ENTER);
            FsVolContext->NextPageOnAbort = QUIT_PAGE;
            break;
        }

        case ERROR_SYSTEM_PARTITION_NOT_FOUND:
        {
            /* FIXME: improve the error dialog */
            //
            // Error dialog should say that we cannot find a suitable
            // system partition and create one on the system. At this point,
            // it may be nice to ask the user whether he wants to continue,
            // or use an external drive as the system drive/partition
            // (e.g. floppy, USB drive, etc...)
            //
            if (InstallPartition && InstallPartition->DiskEntry && PartitionList && !PartitionList->IsUefi &&
                InstallPartition->DiskEntry->MediaType == FixedMedia && !InstallPartition->DiskEntry->BiosFound)
            {
                /* The disk is there for the system, but the firmware does not know it: a BIOS has no way to start
                   from it (VirtualBox's BIOS has no NVMe or USB driver, for example). */
                if (IsUnattendedSetup)
                {
                    /* Nobody is there to choose another disk: the partition list would only wait for a key.
                       End like the other fatal errors of an unattended setup (QuitPage shows this and stops). */
                    UnattendedFatal("the disk is not visible to the firmware (BIOS): it could not start from it",
                                    "Some BIOSes cannot start from an NVMe or USB disk: choose a disk on",
                                    "another controller (SATA or IDE), or use the EFI (UEFI) firmware.");
                    FsVolContext->NextPageOnAbort = QUIT_PAGE;
                    break;
                }

                PopupError("The disk chosen for " BRAND_PRODUCT_NAME " is not visible to the firmware (BIOS) of\n"
                           "this computer, so the computer could not start from it. Some virtual\n"
                           "machines have a BIOS that cannot start from an NVMe or USB disk: choose\n"
                           "a disk on another controller (SATA or IDE), or use the EFI (UEFI)\n"
                           "firmware of the machine.\n"
                           "Press ENTER to return to the partition selection list.",
                           MUIGetString(STRING_CONTINUE),
                           Ir, POPUP_WAIT_ENTER);

                FsVolContext->NextPageOnAbort = SELECT_PARTITION_PAGE;
                break;
            }
            if (IsUnattendedSetup)
            {
                UnattendedFatal("no supported system partition was found or could be created",
                                "The installation needs a partition the firmware can start from.", NULL);
                FsVolContext->NextPageOnAbort = QUIT_PAGE;
                break;
            }
            PopupError("The " BRAND_PRODUCT_NAME " Setup could not find a supported system partition\n"
                       "on your system or could not create a new one. Without such a partition\n"
                       "the Setup program cannot install " BRAND_PRODUCT_NAME ".\n"
                       "Press ENTER to return to the partition selection list.",
                       MUIGetString(STRING_CONTINUE),
                       Ir, POPUP_WAIT_ENTER);

            FsVolContext->NextPageOnAbort = SELECT_PARTITION_PAGE;
            break;
        }

        default:
            break;
        }
        return FSVOL_ABORT;
    }

    case FSVOLNOTIFY_STARTQUEUE:
    case FSVOLNOTIFY_ENDQUEUE:
        // NOTE: If needed, clear screen and flush input.
        return FSVOL_DOIT;

    case FSVOLNOTIFY_STARTSUBQUEUE:
    {
        if ((FSVOL_OP)Param1 == FSVOL_FORMAT)
        {
            /* In case we just repair an existing installation,
             * just go to the file system check step */
            if (RepairUpdateFlag)
                return FSVOL_SKIP; /** HACK!! **/
        }
        return FSVOL_DOIT;
    }

    case FSVOLNOTIFY_ENDSUBQUEUE:
        return 0;

    case FSVOLNOTIFY_FORMATERROR:
    {
        PFORMAT_VOLUME_INFO FmtInfo = (PFORMAT_VOLUME_INFO)Param1;
        CHAR Buffer[MAX_PATH];

        // FIXME: See also FSVOLNOTIFY_PARTITIONERROR
        if (FmtInfo->ErrorStatus == STATUS_SETUP_PARTITION_MISMATCH)
        {
            PopupError("Setup did not format a partition: the drive it was about to format is not\n"
                       "the partition that was selected. That partition was not formatted.\n"
                       "Restart the computer and run Setup again.",
                       "ENTER = Quit Setup",
                       Ir, POPUP_WAIT_ENTER);
            FsVolContext->NextPageOnAbort = QUIT_PAGE;
            return FSVOL_ABORT;
        }
        else
        if (FmtInfo->ErrorStatus == STATUS_PARTITION_FAILURE)
        {
            MUIDisplayError(ERROR_WRITE_PTABLE, Ir, POPUP_WAIT_ENTER);
            FsVolContext->NextPageOnAbort = QUIT_PAGE;
            return FSVOL_ABORT;
        }
        else
        if (FmtInfo->ErrorStatus == STATUS_UNRECOGNIZED_VOLUME)
        {
            /* FIXME: show an error dialog */
            // MUIDisplayError(ERROR_FORMATTING_PARTITION, Ir, POPUP_WAIT_ANY_KEY,
            //                 FmtInfo->Volume->Info.DeviceName);
            FsVolContext->NextPageOnAbort = QUIT_PAGE;
            return FSVOL_ABORT;
        }
        else
        if (FmtInfo->ErrorStatus == STATUS_NOT_SUPPORTED)
        {
            RtlStringCbPrintfA(Buffer,
                               sizeof(Buffer),
                               "Setup is currently unable to format a partition in %S.\n"
                               "\n"
                               "  \x07  Press ENTER to continue Setup.\n"
                               "  \x07  Press F3 to quit Setup.",
                               FmtInfo->FileSystemName);

            PopupError(Buffer,
                       MUIGetString(STRING_QUITCONTINUE),
                       NULL, POPUP_WAIT_NONE);

            while (TRUE)
            {
                CONSOLE_ConInKey(Ir);

                if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x00 &&
                    Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3)  /* F3 */
                {
                    if (ConfirmQuit(Ir))
                    {
                        FsVolContext->NextPageOnAbort = QUIT_PAGE;
                        return FSVOL_ABORT;
                    }
                    return FSVOL_RETRY;
                }
                else if (Ir->Event.KeyEvent.uChar.AsciiChar == VK_RETURN) /* ENTER */
                {
                    return FSVOL_RETRY;
                }
            }
        }
        else if (!NT_SUCCESS(FmtInfo->ErrorStatus))
        {
            DPRINT1("FormatPartition() failed: Status 0x%08lx\n", FmtInfo->ErrorStatus);
            MUIDisplayError(ERROR_FORMATTING_PARTITION, Ir, POPUP_WAIT_ANY_KEY,
                            FmtInfo->Volume->Info.DeviceName);
            FsVolContext->NextPageOnAbort = QUIT_PAGE;
            return FSVOL_ABORT;
        }
        return FSVOL_RETRY;
    }

    case FSVOLNOTIFY_CHECKERROR:
    {
        PCHECK_VOLUME_INFO ChkInfo = (PCHECK_VOLUME_INFO)Param1;
        CHAR Buffer[MAX_PATH];

        if (ChkInfo->ErrorStatus == STATUS_NOT_SUPPORTED)
        {
            RtlStringCbPrintfA(Buffer,
                               sizeof(Buffer),
                               "Setup is currently unable to check a partition formatted in %S.\n"
                               "\n"
                               "  \x07  Press ENTER to continue Setup.\n"
                               "  \x07  Press F3 to quit Setup.",
                               ChkInfo->Volume->Info.FileSystem);

            PopupError(Buffer,
                       MUIGetString(STRING_QUITCONTINUE),
                       NULL, POPUP_WAIT_NONE);

            while (TRUE)
            {
                CONSOLE_ConInKey(Ir);

                if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x00 &&
                    Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3)  /* F3 */
                {
                    if (ConfirmQuit(Ir))
                    {
                        FsVolContext->NextPageOnAbort = QUIT_PAGE;
                        return FSVOL_ABORT;
                    }
                    return FSVOL_SKIP;
                }
                else if (Ir->Event.KeyEvent.uChar.AsciiChar == VK_RETURN) /* ENTER */
                {
                    return FSVOL_SKIP;
                }
            }
        }
        else if (!NT_SUCCESS(ChkInfo->ErrorStatus))
        {
            DPRINT1("ChkdskPartition() failed: Status 0x%08lx\n", ChkInfo->ErrorStatus);

            /* An installation is not updated on a volume that failed its check */
            if (RepairUpdateFlag)
            {
                RtlStringCbPrintfA(Buffer,
                                   sizeof(Buffer),
                                   "The file system check of the volume %S\n"
                                   "failed (status 0x%08lx).\n\n"
                                   "The installation was not updated.",
                                   ChkInfo->Volume->Info.DeviceName,
                                   ChkInfo->ErrorStatus);
                PopupError(Buffer,
                           MUIGetString(STRING_REBOOTCOMPUTER),
                           Ir, POPUP_WAIT_ENTER);
                FsVolContext->NextPageOnAbort = QUIT_PAGE;
                return FSVOL_ABORT;
            }

            RtlStringCbPrintfA(Buffer,
                               sizeof(Buffer),
                               "ChkDsk detected some disk errors.\n(Status 0x%08lx).\n",
                               ChkInfo->ErrorStatus);

            PopupError(Buffer,
                       MUIGetString(STRING_CONTINUE),
                       Ir, POPUP_WAIT_ENTER);
            return FSVOL_SKIP;
        }
        return FSVOL_SKIP;
    }

    case FSVOLNOTIFY_STARTFORMAT:
    {
        PFORMAT_VOLUME_INFO FmtInfo = (PFORMAT_VOLUME_INFO)Param1;
        FSVOL_OP Result;

        ASSERT((FSVOL_OP)Param2 == FSVOL_FORMAT);

        /* Select the file system */
        Result = SelectFileSystemPage(FsVolContext, FmtInfo->Volume);
        if (Result != FSVOL_DOIT)
            return Result;

        /* Display the formatting page */
        Result = FormatPartitionPage(FsVolContext, FmtInfo->Volume);
        if (Result != FSVOL_DOIT)
            return Result;

        StartFormat(FmtInfo, FileSystemList->Selected);
        return FSVOL_DOIT;
    }

    case FSVOLNOTIFY_ENDFORMAT:
    {
        PFORMAT_VOLUME_INFO FmtInfo = (PFORMAT_VOLUME_INFO)Param1;
        EndFormat(FmtInfo->ErrorStatus);

        /* Reset the file system list */
        ResetFileSystemList();
        return 0;
    }

    case FSVOLNOTIFY_STARTCHECK:
    {
        PCHECK_VOLUME_INFO ChkInfo = (PCHECK_VOLUME_INFO)Param1;

        ASSERT((FSVOL_OP)Param2 == FSVOL_CHECK);

        CheckFileSystemPage(ChkInfo->Volume);
        StartCheck(ChkInfo);
        return FSVOL_DOIT;
    }

    case FSVOLNOTIFY_ENDCHECK:
    {
        PCHECK_VOLUME_INFO ChkInfo = (PCHECK_VOLUME_INFO)Param1;
        EndCheck(ChkInfo->ErrorStatus);
        return 0;
    }
    }

    return 0;
}


/*
 * Displays the InstallDirectoryPage.
 *
 * Next pages:
 *  PrepareCopyPage
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
InstallDirectoryPage(PINPUT_RECORD Ir)
{
    NTSTATUS Status;
    ULONG Length, Pos;
    WCHAR c;
    WCHAR InstallDir[MAX_PATH];

    if (PartitionList == NULL || InstallPartition == NULL)
    {
        /* FIXME: show an error dialog */
        return QUIT_PAGE;
    }

    // if (IsUnattendedSetup)
    if (RepairUpdateFlag)
        wcscpy(InstallDir, CurrentInstallation->PathComponent); // SystemNtPath
    else if (USetupData.InstallationDirectory[0])
        wcscpy(InstallDir, USetupData.InstallationDirectory);
    else
        wcscpy(InstallDir, L"\\ReactOS");

    /*
     * Check the validity of the predefined 'InstallDir'. If we are either
     * in unattended setup or in update/repair mode, and the installation path
     * is valid, just perform the installation. Otherwise (either in the case
     * of an invalid path, or we are in regular setup), display the UI and allow
     * the user to specify a new installation path.
     */
    if (RepairUpdateFlag || IsUnattendedSetup)
    {
        /* Check for the validity of the installation directory and pop up
         * an error if it is not the case. Then the user can fix it. */
        if (IsValidInstallDirectory(InstallDir))
            goto InitInstallDir;

        MUIDisplayError(ERROR_DIRECTORY_NAME, Ir, POPUP_WAIT_ENTER);
    }

    Length = wcslen(InstallDir);
    Pos = Length;

    MUIDisplayPage(INSTALL_DIRECTORY_PAGE);
    CONSOLE_SetInputTextXY(8, 11, 51, InstallDir);
    CONSOLE_SetCursorXY(8 + Pos, 11);
    CONSOLE_SetCursorType(TRUE, TRUE);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            CONSOLE_SetCursorType(TRUE, FALSE);

            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            return INSTALL_DIRECTORY_PAGE;
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_DELETE))  /* DEL */
        {
            if (Pos < Length)
            {
                memmove(&InstallDir[Pos],
                        &InstallDir[Pos + 1],
                        (Length - Pos - 1) * sizeof(WCHAR));
                InstallDir[Length - 1] = UNICODE_NULL;

                Length--;
                CONSOLE_SetInputTextXY(8, 11, 51, InstallDir);
                CONSOLE_SetCursorXY(8 + Pos, 11);
            }
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_HOME))  /* HOME */
        {
            Pos = 0;
            CONSOLE_SetCursorXY(8 + Pos, 11);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_END))  /* END */
        {
            Pos = Length;
            CONSOLE_SetCursorXY(8 + Pos, 11);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_LEFT))  /* LEFT */
        {
            if (Pos > 0)
            {
                Pos--;
                CONSOLE_SetCursorXY(8 + Pos, 11);
            }
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_RIGHT))  /* RIGHT */
        {
            if (Pos < Length)
            {
                Pos++;
                CONSOLE_SetCursorXY(8 + Pos, 11);
            }
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE)  /* ESC */
        {
            /* Erase the whole line */
            *InstallDir = UNICODE_NULL;
            Pos = Length = 0;
            CONSOLE_SetInputTextXY(8, 11, 51, InstallDir);
            CONSOLE_SetCursorXY(8 + Pos, 11);
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
        {
            CONSOLE_SetCursorType(TRUE, FALSE);

            /* Check for the validity of the installation directory and pop up
             * an error if it is not the case. Then the user can fix it. */
            if (IsValidInstallDirectory(InstallDir))
                goto InitInstallDir;

            MUIDisplayError(ERROR_DIRECTORY_NAME, Ir, POPUP_WAIT_ENTER);
            return INSTALL_DIRECTORY_PAGE;
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x08) /* BACKSPACE */
        {
            if (Pos > 0)
            {
                if (Pos < Length)
                    memmove(&InstallDir[Pos - 1],
                            &InstallDir[Pos],
                            (Length - Pos) * sizeof(WCHAR));
                InstallDir[Length - 1] = UNICODE_NULL;

                Pos--;
                Length--;
                CONSOLE_SetInputTextXY(8, 11, 51, InstallDir);
                CONSOLE_SetCursorXY(8 + Pos, 11);
            }
        }
        else if (isprint(Ir->Event.KeyEvent.uChar.AsciiChar))
        {
            if (Length < 50)
            {
                /* Only accept valid characters for the installation path */
                c = (WCHAR)Ir->Event.KeyEvent.uChar.AsciiChar;
                if (IS_VALID_INSTALL_PATH_CHAR(c))
                {
                    if (Pos < Length)
                        memmove(&InstallDir[Pos + 1],
                                &InstallDir[Pos],
                                (Length - Pos) * sizeof(WCHAR));
                    InstallDir[Length + 1] = UNICODE_NULL;
                    InstallDir[Pos] = c;

                    Pos++;
                    Length++;
                    CONSOLE_SetInputTextXY(8, 11, 51, InstallDir);
                    CONSOLE_SetCursorXY(8 + Pos, 11);
                }
            }
        }
    }

InitInstallDir:
    Status = InitDestinationPaths(&USetupData, InstallDir, InstallVolume);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("InitDestinationPaths() failed: Status 0x%lx\n", Status);
        MUIDisplayError(ERROR_NO_BUILD_PATH, Ir, POPUP_WAIT_ENTER);
        return QUIT_PAGE;
    }

    /*
     * An update or repair of a system that was installed with components left out: keep them out. What the
     * installation recorded (Panther\components.txt) is applied to the files of this medium, so that the
     * update does not put back what the person had chosen not to install, and the record stays true.
     * A system without a record gets everything, as always.
     */
    if (RepairUpdateFlag && !USetupData.Components)
    {
        USetupData.Components = ComponentsLoadRecorded(USetupData.SourcePath.Buffer, USetupData.LanguageId,
                                                       USetupData.DestinationPath.Buffer);
    }

    /*
     * Check whether the user attempts to install ReactOS within the
     * installation source directory, or in a subdirectory thereof.
     * If so, fail with an error.
     */
    if (RtlPrefixUnicodeString(&USetupData.SourcePath, &USetupData.DestinationPath, TRUE))
    {
        MUIDisplayError(ERROR_SOURCE_DIR, Ir, POPUP_WAIT_ENTER);
        return INSTALL_DIRECTORY_PAGE;
    }

    /*
     * A new installation never goes into an existing directory: it can be another
     * system, e.g. a Windows in \Windows on this partition, or sit inside the
     * tree of one. Nothing is overwritten. Interactively the user chooses another
     * directory; an unattended setup has nobody to ask and fails.
     */
    if (!RepairUpdateFlag && IsInstallDirectoryInUse(&USetupData))
    {
        if (IsUnattendedSetup)
        {
            DPRINT1("Unattended setup failed: the installation directory '%wZ' exists or is inside a system directory\n",
                    &USetupData.DestinationPath);
            UnattendedFailureText[0] = "Unattended setup failed: the installation directory";
            UnattendedFailureText[1] = "already exists on the selected partition, or lies inside";
            UnattendedFailureText[2] = "another Windows or ReactOS directory. Setup will not";
            UnattendedFailureText[3] = "overwrite it. Format the partition, or set another";
            UnattendedFailureText[4] = "InstallationDirectory in unattend.inf.";
            return QUIT_PAGE;
        }

        PopupError("The installation directory already exists on the\n"
                   "selected partition, or lies inside another Windows or\n"
                   "ReactOS directory. Setup will not overwrite it.\n"
                   "Press ENTER and choose another directory.",
                   MUIGetString(STRING_CONTINUE),
                   Ir, POPUP_WAIT_ENTER);
        return INSTALL_DIRECTORY_PAGE;
    }

    return COMPONENTS_PAGE;
}


/*
 * The page "Choose what to install" (text in English only, as the other pages added after the translations
 * were taken: the names and descriptions come from components.inf on the medium).
 *
 * The profile (Standard, Minimal, Core) and, behind C = Customise, the list of components with a check
 * mark each, the size it takes (the sum of its files in the cabinet), its description and what stops working
 * without it. Turning a component on or off turns on what it needs / off what needs it, with a line saying
 * so (the same code as the [Components] section of the answer file: setuplib components.c). ENTER with
 * nothing changed installs exactly what an installation without this page installs.
 *
 * Next pages:
 *  PrepareCopyPage (at once, also when the page is not shown)
 *  QuitPage
 */
#define COMP_X          4
#define COMP_WIDTH      74
#define COMP_LIST_TOP   7

/* Rows of the list on the screen: all components when they fit, else as many as the screen leaves above the
 * lines that describe the selected one (7 rows) and the status bar; set by CompList */
static ULONG CompListRows = 10;

static VOID
CompNarrow(PCWSTR Text, PCHAR Out, ULONG Size)
{
    ULONG i;

    for (i = 0; i + 1 < Size && Text[i]; ++i)
        Out[i] = (Text[i] < 0x80) ? (CHAR)Text[i] : '?';
    Out[i] = '\0';
}

/* One line of Width characters: Text padded with blanks (a longer text is cut), so that it overwrites what was there */
static VOID
CompRow(SHORT Y, PCSTR Text, BOOLEAN Highlight)
{
    CHAR Line[COMP_WIDTH + 1];
    ULONG Length = (ULONG)strlen(Text);

    memset(Line, ' ', COMP_WIDTH);
    memcpy(Line, Text, min(Length, COMP_WIDTH));
    Line[COMP_WIDTH] = '\0';
    CONSOLE_SetTextXY(COMP_X, Y, Line);
    if (Highlight)
        CONSOLE_InvertTextXY(COMP_X, Y, COMP_WIDTH, 1);
    else
        CONSOLE_NormalTextXY(COMP_X, Y, COMP_WIDTH, 1);
}

/* Word-wrapped text into Lines rows from Y (a leading Prefix on the first row); the rest is blanked */
static VOID
CompWrap(SHORT Y, ULONG Lines, PCSTR Prefix, PCWSTR Text)
{
    CHAR Narrow[400];
    CHAR Row[COMP_WIDTH + 1];
    PCSTR p = Narrow;
    ULONG Used, Line = 0, Indent = (ULONG)strlen(Prefix), Limit = COMP_WIDTH - 2;
    BOOLEAN Fresh = TRUE;       /* no word in this row yet */

    CompNarrow(Text, Narrow, sizeof(Narrow));
    if (Narrow[0])
        RtlStringCbCopyA(Row, sizeof(Row), Prefix);
    else
        Row[0] = '\0';
    Used = (ULONG)strlen(Row);

    while (*p && Line < Lines)
    {
        ULONG WordLen = 0, Take;
        PCSTR w;

        while (*p == ' ')
            ++p;
        for (w = p; *w && *w != ' '; ++w)
            ++WordLen;
        if (!WordLen)
            break;

        if (!Fresh && Used + 1 + WordLen > Limit)
        {
            /* next row, indented like the first word of the first row */
            CompRow(Y + (SHORT)Line, Row, FALSE);
            ++Line;
            if (Line >= Lines)
                return;
            memset(Row, ' ', Indent);
            Row[Indent] = '\0';
            Used = Indent;
            Fresh = TRUE;
        }
        if (!Fresh)
            Row[Used++] = ' ';
        Take = min(WordLen, Limit - Used);
        memcpy(Row + Used, p, Take);
        Used += Take;
        Row[Used] = '\0';
        Fresh = FALSE;
        p = w;
    }
    if (!Fresh && Line < Lines)
    {
        CompRow(Y + (SHORT)Line, Row, FALSE);
        ++Line;
    }
    for (; Line < Lines; ++Line)
        CompRow(Y + (SHORT)Line, "", FALSE);
}

static VOID
CompFormatSize(ULONGLONG Bytes, PCHAR Out, ULONG Size)
{
    ULONGLONG Tenths = (Bytes * 10 + (1024 * 1024) / 2) / (1024 * 1024);

    if (Bytes && Tenths < 100)
        RtlStringCbPrintfA(Out, Size, "%lu.%lu MB", (ULONG)(Tenths / 10), (ULONG)(Tenths % 10));
    else
        RtlStringCbPrintfA(Out, Size, "%lu MB", (ULONG)((Bytes + (1024 * 1024) / 2) / (1024 * 1024)));
}

/* "name, name and name" of the components in Mask */
static VOID
CompNames(PCOMPONENTS_STATE S, ULONG Mask, PCHAR Out, ULONG Size)
{
    WCHAR Name[120];
    CHAR Narrow[120];
    ULONG i;

    Out[0] = '\0';
    for (i = 0; i < S->Count; ++i)
    {
        if (!(Mask & (1UL << i)))
            continue;
        ComponentsGetName(S, i, Name, ARRAYSIZE(Name));
        CompNarrow(Name[0] ? Name : S->Desc[i].Id, Narrow, sizeof(Narrow));
        if (Out[0])
            RtlStringCbCatA(Out, Size, ", ");
        RtlStringCbCatA(Out, Size, Narrow);
    }
}

static VOID
CompTitle(PCSTR Heading)
{
    CONSOLE_ClearScreen();
    CONSOLE_SetUnderlinedTextXY(4, 3, " " BRAND_PRODUCT_NAME " " BRAND_VERSION_STR " Setup ");
    CONSOLE_SetTextXY(COMP_X, 5, Heading);
}

static VOID
CompDrawProfiles(PCOMPONENTS_STATE S, ULONG Cursor, BOOLEAN Custom, ULONG Selected)
{
    ULONG p;
    WCHAR Wide[400];
    CHAR Line[100], Size[32];

    CompTitle("Choose what to install");
    CONSOLE_SetTextXY(COMP_X, 6, "Select the installation type with the UP and DOWN keys.");

    for (p = 0; p < COMPONENT_PROFILE_COUNT; ++p)
    {
        CHAR Name[40];

        ComponentsGetProfileText(S, p, 1, Wide, ARRAYSIZE(Wide));
        CompNarrow(Wide[0] ? Wide : ComponentProfileName(p), Name, sizeof(Name));
        Size[0] = '\0';
        if (S->SizesKnown)
        {
            CHAR Value[24];

            CompFormatSize(ComponentsBytesLeftOut(S, (Custom && p == Cursor) ? Selected : ComponentsProfileSelection(S, p)),
                           Value, sizeof(Value));
            RtlStringCbPrintfA(Size, sizeof(Size), "saves %s", Value);
        }
        RtlStringCbPrintfA(Line, sizeof(Line), " (%c) %-14s %s%s", (p == Cursor) ? '*' : ' ', Name, Size,
                           (Custom && p == Cursor) ? "  (customised)" : "");
        CompRow((SHORT)(8 + 3 * p), Line, p == Cursor);
        ComponentsGetProfileText(S, p, 2, Wide, ARRAYSIZE(Wide));
        CompWrap((SHORT)(9 + 3 * p), 2, "     ", Wide);
    }

    CONSOLE_SetTextXY(COMP_X, 19, "Press ENTER to install with this choice.");
    CONSOLE_SetTextXY(COMP_X, 20, "Press C to choose the components one by one (Customise).");
    CONSOLE_SetStatusText("   ENTER = Continue   C = Customise   F3 = Quit");
}

static VOID
CompListHead(ULONG Count)
{
    CompTitle("Components");
    CONSOLE_SetTextXY(COMP_X, 6, "UP/DOWN = select   SPACE = install or leave out");
    if (Count > CompListRows)
        CONSOLE_SetTextXY(COMP_X + 14, 5, "(the list continues: DOWN shows the rest)");
    CONSOLE_SetStatusText("   SPACE = On/Off   ENTER = Continue   ESC = Back   F3 = Quit");
}

static VOID
CompDrawList(PCOMPONENTS_STATE S, const ULONG *Visible, ULONG VisibleCount, ULONG Top, ULONG Cursor,
             ULONG Selected, PCSTR Message)
{
    ULONG Row;
    WCHAR Wide[400];
    CHAR Line[100], Size[32], Name[60];
    ULONG Off = ComponentsApplicableMask(S->Count, S->Desc) & ~Selected, OffCount = 0, i;

    for (Row = 0; Row < CompListRows; ++Row)
    {
        ULONG n = Top + Row;

        if (n >= VisibleCount)
        {
            CompRow((SHORT)(COMP_LIST_TOP + Row), "", FALSE);
            continue;
        }
        i = Visible[n];
        ComponentsGetName(S, i, Wide, ARRAYSIZE(Wide));
        CompNarrow(Wide[0] ? Wide : S->Desc[i].Id, Name, sizeof(Name));
        Size[0] = '\0';
        if (S->SizesKnown)
            CompFormatSize(ComponentsInstalledBytes(S, i), Size, sizeof(Size));
        RtlStringCbPrintfA(Line, sizeof(Line), " [%c] %-40s %12s", (Selected & (1UL << i)) ? 'x' : ' ', Name, Size);
        CompRow((SHORT)(COMP_LIST_TOP + Row), Line, n == Cursor);
    }

    for (i = 0; i < S->Count; ++i)
        if (Off & (1UL << i))
            ++OffCount;
    if (S->SizesKnown)
    {
        CHAR Value[24];

        CompFormatSize(ComponentsBytesLeftOut(S, Selected), Value, sizeof(Value));
        RtlStringCbPrintfA(Line, sizeof(Line), "Left out: %lu of %lu components, about %s less on the disk",
                           OffCount, VisibleCount, Value);
    }
    else
    {
        RtlStringCbPrintfA(Line, sizeof(Line), "Left out: %lu of %lu components", OffCount, VisibleCount);
    }
    CompRow((SHORT)(COMP_LIST_TOP + CompListRows), Line, FALSE);
    CompRow((SHORT)(COMP_LIST_TOP + CompListRows + 1), Message, FALSE);

    i = Visible[Cursor];
    ComponentsGetText(S, i, L"Description", Wide, ARRAYSIZE(Wide));
    CompWrap((SHORT)(COMP_LIST_TOP + CompListRows + 2), 2, "", Wide);
    ComponentsGetText(S, i, L"Compat", Wide, ARRAYSIZE(Wide));
    CompWrap((SHORT)(COMP_LIST_TOP + CompListRows + 4), 3, "Without it: ", Wide);
}

static VOID
CompList(PINPUT_RECORD Ir, PCOMPONENTS_STATE S, PULONG pSelected, PBOOLEAN pQuit, PBOOLEAN pBack)
{
    ULONG Visible[COMPONENT_MAX], VisibleCount = 0, i, Cursor = 0, Top = 0;
    ULONG Selected = *pSelected;
    CHAR Message[COMP_WIDTH + 1] = "";
    CHAR Names[200];
    BOOLEAN Redraw = TRUE;

    for (i = 0; i < S->Count; ++i)
        if (S->Desc[i].Applicable)
            Visible[VisibleCount++] = i;
    if (!VisibleCount)
        return;

    CompListRows = (yScreen > 20) ? (ULONG)(yScreen - 15) : 5;
    if (CompListRows > VisibleCount)
        CompListRows = VisibleCount;

    *pQuit = FALSE;
    *pBack = FALSE;
    CompListHead(VisibleCount);

    for (;;)
    {
        if (Redraw)
        {
            CompDrawList(S, Visible, VisibleCount, Top, Cursor, Selected, Message);
            Redraw = FALSE;
        }
        CONSOLE_ConInKey(Ir);
        Message[0] = '\0';

        if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3)
        {
            if (ConfirmQuit(Ir))
            {
                *pQuit = TRUE;
                break;
            }
            CompListHead(VisibleCount);
            Redraw = TRUE;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_ESCAPE)
        {
            *pBack = TRUE;
            break;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_RETURN || Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D)
        {
            break;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_DOWN)
        {
            if (Cursor + 1 < VisibleCount)
                ++Cursor;
            if (Cursor >= Top + CompListRows)
                Top = Cursor - CompListRows + 1;
            Redraw = TRUE;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_UP)
        {
            if (Cursor > 0)
                --Cursor;
            if (Cursor < Top)
                Top = Cursor;
            Redraw = TRUE;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_HOME)
        {
            Cursor = Top = 0;
            Redraw = TRUE;
        }
        else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_END)
        {
            Cursor = VisibleCount - 1;
            Top = (Cursor >= CompListRows) ? Cursor - CompListRows + 1 : 0;
            Redraw = TRUE;
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == ' ' || Ir->Event.KeyEvent.wVirtualKeyCode == VK_SPACE)
        {
            ULONG Index = Visible[Cursor], New, AlsoOn, AlsoOff, Result;
            BOOLEAN On = !(Selected & (1UL << Index));

            Result = ComponentsToggle(S->Count, S->Desc, Selected, Index, On, &New, &AlsoOn, &AlsoOff);
            if (Result == COMPONENT_TOGGLE_OK)
            {
                Selected = New;
                if (AlsoOn)
                {
                    CompNames(S, AlsoOn, Names, sizeof(Names));
                    RtlStringCbPrintfA(Message, sizeof(Message), "Also turned on, this one needs it: %s", Names);
                }
                else if (AlsoOff)
                {
                    CompNames(S, AlsoOff, Names, sizeof(Names));
                    RtlStringCbPrintfA(Message, sizeof(Message), "Also left out, it needs this one: %s", Names);
                }
            }
            else
            {
                RtlStringCbCopyA(Message, sizeof(Message), "This cannot be turned on: it needs something this edition does not have.");
            }
            Redraw = TRUE;
        }
    }
    *pSelected = Selected;
}

static PAGE_NUMBER
ComponentsPage(PINPUT_RECORD Ir)
{
    PCOMPONENTS_STATE S;
    ULONG Cursor = COMPONENT_PROFILE_STANDARD, Selected, All;
    BOOLEAN Custom = FALSE, Back;

    /* Nobody to ask: an unattended installation, an update (it keeps what the installation has), an answer file
     * that has its own [Components], a medium without components.inf */
    if (IsUnattendedSetup || RepairUpdateFlag || USetupData.Components)
        return PREPARE_COPY_PAGE;

    S = ComponentsLoad(USetupData.SourcePath.Buffer, USetupData.LanguageId);
    if (!S)
        return PREPARE_COPY_PAGE;

    USetupData.Components = S;
    CONSOLE_ClearScreen();
    CONSOLE_SetTextXY(COMP_X, 5, "Reading the component sizes...");
    CONSOLE_Flush();
    ComponentsMeasure(&USetupData);
    USetupData.Components = NULL;   /* until the choice is made: nothing is left out */

    All = ComponentsApplicableMask(S->Count, S->Desc);
    Selected = ComponentsProfileSelection(S, Cursor);

    for (;;)
    {
        CompDrawProfiles(S, Cursor, Custom, Selected);
        for (;;)
        {
            CONSOLE_ConInKey(Ir);

            if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3)
            {
                if (ConfirmQuit(Ir))
                {
                    ComponentsFree(S);
                    return QUIT_PAGE;
                }
                break;      /* draw again */
            }
            else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_RETURN || Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D)
            {
                goto Choose;
            }
            else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_DOWN || Ir->Event.KeyEvent.wVirtualKeyCode == VK_UP)
            {
                if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_DOWN && Cursor + 1 < COMPONENT_PROFILE_COUNT)
                    ++Cursor;
                else if (Ir->Event.KeyEvent.wVirtualKeyCode == VK_UP && Cursor > 0)
                    --Cursor;
                else
                    continue;
                Custom = FALSE;
                Selected = ComponentsProfileSelection(S, Cursor);
                break;
            }
            else if (Ir->Event.KeyEvent.uChar.AsciiChar == 'c' || Ir->Event.KeyEvent.uChar.AsciiChar == 'C')
            {
                BOOLEAN WasQuit = FALSE;
                ULONG Before = Selected;

                Back = FALSE;
                CompList(Ir, S, &Selected, &WasQuit, &Back);
                if (WasQuit)
                {
                    ComponentsFree(S);
                    return QUIT_PAGE;
                }
                if (Selected != Before)
                    Custom = TRUE;
                if (!Back)
                    goto Choose;        /* ENTER in the list continues the installation */
                break;
            }
        }
    }

Choose:
    /* A customised choice with everything on and a profile that leaves things out is the standard installation */
    if (Custom && Selected == All && Cursor == COMPONENT_PROFILE_MINIMAL)
        Cursor = COMPONENT_PROFILE_STANDARD;
    if (ComponentsSetChoice(S, Cursor, Selected))
    {
        SetupLogLine("components: chosen on the setup page");
        USetupData.Components = S;
    }
    else
    {
        ComponentsFree(S);
    }
    return PREPARE_COPY_PAGE;
}


/* An update that does not start because of one file: names it */
static VOID
PopupFileError(
    _In_ PCSTR What,
    _In_ NTSTATUS Status,
    _In_ PCWSTR Path,
    _In_ PINPUT_RECORD Ir)
{
    CHAR Message[MAX_PATH + 160];
    PCSTR Cut = "";

    /* The popup has the width of the screen: show the end of a long path */
    if (wcslen(Path) > 70)
    {
        Path += wcslen(Path) - 67;
        Cut = "...";
    }
    RtlStringCbPrintfA(Message, sizeof(Message),
                       "%s (error 0x%08lx):\n%s%S\n\nThe installation was not updated.",
                       What, Status, Cut, Path);
    PopupError(Message, MUIGetString(STRING_REBOOTCOMPUTER), Ir, POPUP_WAIT_ENTER);
}

/*
 * Displays the PrepareCopyPage.
 *
 * Next pages:
 *  FileCopyPage(At once)
 *  QuitPage
 *
 * SIDEEFFECTS
 * Calls PrepareFileCopy
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
PrepareCopyPage(PINPUT_RECORD Ir)
{
    // ERROR_NUMBER ErrorNumber;
    BOOLEAN Success;

    MUIDisplayPage(PREPARE_COPY_PAGE);

    /* At an update the installed registry is checked before any file is replaced */
    if (RepairUpdateFlag)
    {
        ERROR_NUMBER Error = PrepareRegistryUpdate(&USetupData);

        if (Error == ERROR_UPDATE_HIVE_ROOM)
        {
            PopupError("Not enough free space to keep a copy of the registry.\n"
                       "No system file and nothing in the registry was changed.\n"
                       "Free some space (System32\\config\\upg.old may be removed)\n"
                       "and run the update again.",
                       "ENTER = Reboot computer", Ir, POPUP_WAIT_ENTER);
        }
        else if (Error >= ERROR_UPDATE_HIVE_DAMAGED && Error <= ERROR_UPDATE_HIVE_DAMAGED_LAST)
        {
            static const PCSTR HiveNames[] = { "SYSTEM", "SOFTWARE", "DEFAULT", "SAM", "SECURITY" };
            CHAR Text[200];

            sprintf(Text, "The registry hive %s is missing or damaged.\n"
                          "No system file and nothing in the registry was changed.\n"
                          "If the system starts: start it, shut it down and try again.",
                    HiveNames[Error - ERROR_UPDATE_HIVE_DAMAGED]);
            PopupError(Text, "ENTER = Reboot computer", Ir, POPUP_WAIT_ENTER);
        }
        else if (Error >= ERROR_UPDATE_HIVE_ACCESS && Error <= ERROR_UPDATE_HIVE_ACCESS_LAST)
        {
            static const PCSTR HiveNames[] = { "SYSTEM", "SOFTWARE", "DEFAULT" };
            CHAR Text[300];

            sprintf(Text, "The files of the registry hive %s cannot be opened for writing.\n"
                          "No system file and nothing in the registry was changed.\n"
                          "Check the permissions and attributes in System32\\config.",
                    HiveNames[Error - ERROR_UPDATE_HIVE_ACCESS]);
            PopupError(Text, "ENTER = Reboot computer", Ir, POPUP_WAIT_ENTER);
        }
        else if (Error >= ERROR_UPDATE_HIVE_FOREIGN && Error <= ERROR_UPDATE_HIVE_FOREIGN_LAST)
        {
            static const PCSTR Names[] = { "upg", "upg.new", "upg.ready", "upg.old", "upg.del", "upg.now", "upg.begun" };
            CHAR Text[300];

            sprintf(Text, "System32\\config\\%s of this installation holds something that\n"
                          "Setup did not put there.\n"
                          "No system file and nothing in the registry was changed.\n"
                          "Move or remove it, then run the update again.",
                    Names[Error - ERROR_UPDATE_HIVE_FOREIGN]);
            PopupError(Text, "ENTER = Reboot computer", Ir, POPUP_WAIT_ENTER);
        }
        else if (Error == ERROR_UPDATE_HIVE_PATH)
        {
            PopupError("The path of this installation is too long to keep a copy\n"
                       "of its registry.\n"
                       "No system file and nothing in the registry was changed.",
                       "ENTER = Reboot computer", Ir, POPUP_WAIT_ENTER);
        }
        else if (Error == ERROR_UPDATE_HIVE_UNFINISHED)
        {
            PopupError("The registry hives SAM and SECURITY are missing: the installation\n"
                       "was never finished, or they were lost.\n"
                       "Save your personal files before you install anew.\n"
                       "No system file and nothing in the registry was changed.",
                       "ENTER = Reboot computer", Ir, POPUP_WAIT_ENTER);
        }
        else if (Error == ERROR_UPDATE_HIVE_UNCLEAN)
        {
            PopupError("The installed system was not shut down cleanly.\n"
                       "Start it once, shut it down, then run the update again.\n"
                       "No system file and nothing in the registry was changed.",
                       "ENTER = Reboot computer", Ir, POPUP_WAIT_ENTER);
        }
        else if (Error != ERROR_SUCCESS)
        {
            MUIDisplayError(Error, Ir, POPUP_WAIT_ENTER);
        }

        if (Error != ERROR_SUCCESS)
            return QUIT_PAGE;
    }

    USetupData.UpdateFiles = RepairUpdateFlag;

    /* ErrorNumber = */ Success = PrepareFileCopy(&USetupData, NULL);
    if (/*ErrorNumber != ERROR_SUCCESS*/ !Success)
    {
        // MUIDisplayError(ErrorNumber, Ir, POPUP_WAIT_ENTER);
        return QUIT_PAGE;
    }

    /* A medium that lacks a file would leave the update half done: stop before the first write */
    if (RepairUpdateFlag)
    {
        WCHAR Path[MAX_PATH];
        NTSTATUS Status;

        if (SetupQueueFindMissing((HSPFILEQ)USetupData.SetupFileQueue, Path, &Status))
        {
            PopupFileError("Setup cannot read this file of the medium", Status, Path, Ir);
            return QUIT_PAGE;
        }
    }

    /* An update stops at the first file it cannot replace: find such a file while the old system is whole */
    if (RepairUpdateFlag)
    {
        WCHAR Path[MAX_PATH];
        NTSTATUS Status;

        if (SetupQueueFindBlocked((HSPFILEQ)USetupData.SetupFileQueue, Path, &Status))
        {
            PopupFileError("Setup cannot replace this file", Status, Path, Ir);
            return QUIT_PAGE;
        }
    }

    /* An update that would run out of room half way leaves neither system: check first */
    if (RepairUpdateFlag)
    {
        ULONGLONG Needed, Free;

        if (!SetupQueueHasRoom((HSPFILEQ)USetupData.SetupFileQueue,
                               USetupData.DestinationPath.Buffer,
                               &Needed, &Free))
        {
            CHAR Message[256];

            if (!Needed)
            {
                PopupError("Setup cannot tell how much room the update needs.\n\n"
                           "The installation was not updated.",
                           MUIGetString(STRING_REBOOTCOMPUTER), Ir, POPUP_WAIT_ENTER);
                return QUIT_PAGE;
            }

            RtlStringCbPrintfA(Message, sizeof(Message),
                               "There is not enough free space to update this installation:\n"
                               "%I64u MB are needed, %I64u MB are free.\n\n"
                               "No file of the installation was changed.",
                               (Needed + 0xFFFFF) >> 20, Free >> 20);
            PopupError(Message, MUIGetString(STRING_REBOOTCOMPUTER), Ir, POPUP_WAIT_ENTER);
            return QUIT_PAGE;
        }
    }

    /* The last step before the copy: the update service of the old system has nothing more to finish or undo */
    if (RepairUpdateFlag)
    {
        WCHAR Path[MAX_PATH];
        NTSTATUS Status;

        if (!ClearUpdateDirectory(&USetupData, Path, &Status))
        {
            CHAR Message[MAX_PATH + 300];
            SIZE_T Length = wcslen(Path);

            /* The popup has the width of the screen: show the end of a long path */
            RtlStringCbPrintfA(Message, sizeof(Message),
                               "Setup cannot remove or replace this file or directory of the update\n"
                               "service (error 0x%08lx):\n%s%S\n\n"
                               "No system file was changed.\n"
                               "Start the installed system, check its disk and delete this as an\n"
                               "administrator, then run the update again.",
                               Status, Length > 70 ? "..." : "", Length > 70 ? Path + Length - 67 : Path);
            PopupError(Message, MUIGetString(STRING_REBOOTCOMPUTER), Ir, POPUP_WAIT_ENTER);
            return QUIT_PAGE;
        }
    }

    return FILE_COPY_PAGE;
}

typedef struct _COPYCONTEXT
{
    ULONG TotalOperations;
    ULONG CompletedOperations;
    PPROGRESSBAR ProgressBar;
    PPROGRESSBAR MemoryBars[4];
    UINT FailedStatus;              /* Of the copy that stopped an update */
    WCHAR FailedFile[MAX_PATH];
} COPYCONTEXT, *PCOPYCONTEXT;

static VOID
SetupUpdateMemoryInfo(IN PCOPYCONTEXT CopyContext,
                      IN BOOLEAN First)
{
    SYSTEM_PERFORMANCE_INFORMATION PerfInfo;

    /* Get the memory information from the system */
    NtQuerySystemInformation(SystemPerformanceInformation,
                             &PerfInfo,
                             sizeof(PerfInfo),
                             NULL);

    /* Check if this is initial setup */
    if (First)
    {
        /* Set maximum limits to be total RAM pages */
        ProgressSetStepCount(CopyContext->MemoryBars[0], PerfInfo.CommitLimit);
        ProgressSetStepCount(CopyContext->MemoryBars[1], PerfInfo.CommitLimit);
        ProgressSetStepCount(CopyContext->MemoryBars[2], PerfInfo.CommitLimit);
    }

    /* Set current values */
    ProgressSetStep(CopyContext->MemoryBars[0], PerfInfo.PagedPoolPages + PerfInfo.NonPagedPoolPages);
    ProgressSetStep(CopyContext->MemoryBars[1], PerfInfo.ResidentSystemCachePage);
    ProgressSetStep(CopyContext->MemoryBars[2], PerfInfo.AvailablePages);
}

static UINT
CALLBACK
FileCopyCallback(PVOID Context,
                 UINT Notification,
                 UINT_PTR Param1,
                 UINT_PTR Param2)
{
    PCOPYCONTEXT CopyContext = (PCOPYCONTEXT)Context;
    PFILEPATHS_W FilePathInfo;
    PCWSTR SrcFileName, DstFileName;

    switch (Notification)
    {
        case SPFILENOTIFY_STARTSUBQUEUE:
        {
            CopyContext->TotalOperations = (ULONG)Param2;
            CopyContext->CompletedOperations = 0;
            ProgressSetStepCount(CopyContext->ProgressBar,
                                 CopyContext->TotalOperations);
            SetupUpdateMemoryInfo(CopyContext, TRUE);
            break;
        }

        case SPFILENOTIFY_STARTDELETE:
        case SPFILENOTIFY_STARTRENAME:
        case SPFILENOTIFY_STARTCOPY:
        {
            FilePathInfo = (PFILEPATHS_W)Param1;

            if (Notification == SPFILENOTIFY_STARTDELETE)
            {
                /* Display delete message */
                ASSERT(Param2 == FILEOP_DELETE);

                DstFileName = wcsrchr(FilePathInfo->Target, L'\\');
                if (DstFileName) ++DstFileName;
                else DstFileName = FilePathInfo->Target;

                CONSOLE_SetStatusText(MUIGetString(STRING_DELETING),
                                      DstFileName);
            }
            else if (Notification == SPFILENOTIFY_STARTRENAME)
            {
                /* Display move/rename message */
                ASSERT(Param2 == FILEOP_RENAME);

                SrcFileName = wcsrchr(FilePathInfo->Source, L'\\');
                if (SrcFileName) ++SrcFileName;
                else SrcFileName = FilePathInfo->Source;

                DstFileName = wcsrchr(FilePathInfo->Target, L'\\');
                if (DstFileName) ++DstFileName;
                else DstFileName = FilePathInfo->Target;

                if (!_wcsicmp(SrcFileName, DstFileName))
                    Param2 = STRING_MOVING;
                else
                    Param2 = STRING_RENAMING;

                CONSOLE_SetStatusText(MUIGetString(Param2),
                                      SrcFileName, DstFileName);
            }
            else if (Notification == SPFILENOTIFY_STARTCOPY)
            {
                static PCSTR s_pszCopying = NULL; /* Cached for speed */

                /* Display copy message */
                ASSERT(Param2 == FILEOP_COPY);

                /* NOTE: When extracting from CABs the Source is the CAB name */
                DstFileName = wcsrchr(FilePathInfo->Target, L'\\');
                if (DstFileName) ++DstFileName;
                else DstFileName = FilePathInfo->Target;

                if (!s_pszCopying)
                    s_pszCopying = MUIGetString(STRING_COPYING);
                CONSOLE_SetStatusText(s_pszCopying, DstFileName);
#ifdef __REACTOS__ /* HACK */
                DoWatchDestFileName(DstFileName);
#endif
            }

            SetupUpdateMemoryInfo(CopyContext, FALSE);
            break;
        }

        case SPFILENOTIFY_COPYERROR:
        {
            FilePathInfo = (PFILEPATHS_W)Param1;

            /* An update does not go on without one of its files */
            if (RepairUpdateFlag)
            {
                DPRINT1("Copy of '%S' failed (error 0x%08lx), stopping the update\n",
                        FilePathInfo->Target, FilePathInfo->Win32Error);
                CopyContext->FailedStatus = FilePathInfo->Win32Error;
                RtlStringCchCopyW(CopyContext->FailedFile,
                                  ARRAYSIZE(CopyContext->FailedFile),
                                  FilePathInfo->Target);
                return FILEOP_ABORT;
            }

            DPRINT1("An error happened while trying to copy file '%S' (error 0x%08lx), skipping it...\n",
                    FilePathInfo->Target, FilePathInfo->Win32Error);
            return FILEOP_SKIP;
        }

        case SPFILENOTIFY_ENDDELETE:
        case SPFILENOTIFY_ENDRENAME:
        case SPFILENOTIFY_ENDCOPY:
        {
            CopyContext->CompletedOperations++;

            /* SYSREG checkpoint */
            if (CopyContext->TotalOperations >> 1 == CopyContext->CompletedOperations)
                DPRINT1("CHECKPOINT:HALF_COPIED\n");

            ProgressNextStep(CopyContext->ProgressBar);
            SetupUpdateMemoryInfo(CopyContext, FALSE);
            break;
        }
    }

    return FILEOP_DOIT;
}


/*
 * Displays the FileCopyPage.
 *
 * Next pages:
 *  RegistryPage(At once)
 *
 * SIDEEFFECTS
 *  Calls DoFileCopy
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
FileCopyPage(PINPUT_RECORD Ir)
{
    COPYCONTEXT CopyContext;
    UINT MemBarWidth;
    BOOLEAN Success;

    MUIDisplayPage(FILE_COPY_PAGE);

    /* Create context for the copy process */
    CopyContext.TotalOperations = 0;
    CopyContext.CompletedOperations = 0;
    CopyContext.FailedStatus = 0;
    CopyContext.FailedFile[0] = UNICODE_NULL;

    /* Create the progress bar as well */
    CopyContext.ProgressBar = CreateProgressBar(13,
                                                26,
                                                xScreen - 13,
                                                yScreen - 20,
                                                10,
                                                24,
                                                TRUE,
                                                MUIGetString(STRING_SETUPCOPYINGFILES));

    // fit memory bars to screen width, distribute them uniform
    MemBarWidth = (xScreen - 26) / 5;
    MemBarWidth -= MemBarWidth % 2;  // make even
    /* ATTENTION: The following progress bars are debug stuff, which should not be translated!! */
    /* Create the paged pool progress bar */
    CopyContext.MemoryBars[0] = CreateProgressBar(13,
                                                  40,
                                                  13 + MemBarWidth,
                                                  43,
                                                  13,
                                                  44,
                                                  FALSE,
                                                  "Kernel Pool");

    /* Create the non paged pool progress bar */
    CopyContext.MemoryBars[1] = CreateProgressBar((xScreen / 2)- (MemBarWidth / 2),
                                                  40,
                                                  (xScreen / 2) + (MemBarWidth / 2),
                                                  43,
                                                  (xScreen / 2)- (MemBarWidth / 2),
                                                  44,
                                                  FALSE,
                                                  "Kernel Cache");

    /* Create the global memory progress bar */
    CopyContext.MemoryBars[2] = CreateProgressBar(xScreen - 13 - MemBarWidth,
                                                  40,
                                                  xScreen - 13,
                                                  43,
                                                  xScreen - 13 - MemBarWidth,
                                                  44,
                                                  FALSE,
                                                  "Free Memory");

    /* Do the file copying */
    Success = DoFileCopy(&USetupData, FileCopyCallback, &CopyContext);

    /* If we get here, we're done, so cleanup the progress bar */
    DestroyProgressBar(CopyContext.ProgressBar);
    DestroyProgressBar(CopyContext.MemoryBars[0]);
    DestroyProgressBar(CopyContext.MemoryBars[1]);
    DestroyProgressBar(CopyContext.MemoryBars[2]);

    if (!Success && RepairUpdateFlag)
    {
        CHAR Message[MAX_PATH + 160];
        PCWSTR File = CopyContext.FailedFile;
        PCSTR Cut = "";

        /* The popup has the width of the screen: show the end of a long path */
        if (wcslen(File) > 70)
        {
            File += wcslen(File) - 67;
            Cut = "...";
        }
        RtlStringCbPrintfA(Message, sizeof(Message),
                           "Setup could not copy this file (error 0x%08lx):\n%s%S\n\n"
                           "The update is not complete.",
                           CopyContext.FailedStatus, Cut, File);
        PopupError(Message, MUIGetString(STRING_REBOOTCOMPUTER), Ir, POPUP_WAIT_ENTER);
        return QUIT_PAGE;
    }

    /* Create the $winnt$.inf file */
    InstallSetupInfFile(&USetupData);

    /* Go display the next page */
    return REGISTRY_PAGE;
}


static VOID
__cdecl
RegistryStatus(IN REGISTRY_STATUS RegStatus, ...)
{
    /* WARNING: Please keep this lookup table in sync with the resources! */
    static const UINT StringIDs[] =
    {
        STRING_DONE,                    /* Success */
        STRING_REGHIVEUPDATE,           /* RegHiveUpdate */
        STRING_IMPORTFILE,              /* ImportRegHive */
        STRING_DISPLAYSETTINGSUPDATE,   /* DisplaySettingsUpdate */
        STRING_LOCALESETTINGSUPDATE,    /* LocaleSettingsUpdate */
        STRING_ADDKBLAYOUTS,            /* KeybLayouts */
        STRING_KEYBOARDSETTINGSUPDATE,  /* KeybSettingsUpdate */
        STRING_CODEPAGEINFOUPDATE,      /* CodePageInfoUpdate */
    };

    va_list args;

    if (RegStatus < ARRAYSIZE(StringIDs))
    {
        va_start(args, RegStatus);
        CONSOLE_SetStatusTextV(MUIGetString(StringIDs[RegStatus]), args);
        va_end(args);
    }
    else
    {
        CONSOLE_SetStatusText("Unknown status %d", RegStatus);
    }
}

/*
 * Displays the RegistryPage.
 *
 * Next pages:
 *  BootLoaderSelectPage
 *  QuitPage
 *
 * SIDEEFFECTS
 *  Calls UpdateRegistry
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
RegistryPage(PINPUT_RECORD Ir)
{
    ULONG Error;

    MUIDisplayPage(REGISTRY_PAGE);

    Error = UpdateRegistry(&USetupData,
                           RepairUpdateFlag,
                           PartitionList,
                           InstallVolume->Info.DriveLetter,
                           SelectedLanguageId,
                           RegistryStatus,
                           &s_SubstSettings);
    if (Error == ERROR_UPDATE_HIVE_ENTRIES)
    {
        CHAR Text[400];
        PCWSTR First = USetupData.RegistryFirstFailure;

        /* A line wider than the screen makes the whole box invisible */
        sprintf(Text, "%lu registry entries of this release could not be written,\n"
                      "the first:\n"
                      "%.70S\n"
                      "%.70S\n"
                      "The system files are new, the registry is partly updated.\n"
                      "The copies of the registry from before are in\n"
                      "System32\\config\\upg (and in upg.now, if that is there).",
                USetupData.RegistryFailures, First, wcslen(First) > 70 ? First + 70 : L"");
        PopupError(Text, "ENTER = Reboot computer", Ir, POPUP_WAIT_ENTER);
        return QUIT_PAGE;
    }
    else if (Error != ERROR_SUCCESS && RepairUpdateFlag)
    {
        CHAR Text[400];

        /* whatever failed, the file copy is behind us */
        sprintf(Text, "The registry could not be updated (error %lu).\n"
                      "The system files are new.\n"
                      "The registry is old or partly updated.\n"
                      "The copies of the registry from before are in\n"
                      "System32\\config\\upg (and in upg.now, if that is there).",
                Error);
        PopupError(Text, "ENTER = Reboot computer", Ir, POPUP_WAIT_ENTER);
        return QUIT_PAGE;
    }
    else if (Error != ERROR_SUCCESS)
    {
        MUIDisplayError(Error, Ir, POPUP_WAIT_ENTER);
        return QUIT_PAGE;
    }
    else
    {
        CONSOLE_SetStatusText(MUIGetString(STRING_DONE));
        return BOOTLOADER_INSTALL_PAGE;
    }
}


/*
 * Displays the BootLoaderSelectPage.
 *
 * Next pages:
 *  SuccessPage
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
BootLoaderSelectPage(PINPUT_RECORD Ir)
{
    USHORT Line = 12;

    CONSOLE_SetStatusText(MUIGetString(STRING_PLEASEWAIT));

    /* We must have a supported system partition by now */
    ASSERT(SystemPartition && SystemPartition->IsPartitioned && SystemPartition->PartitionNumber != 0);

    /*
     * If we repair an existing installation and we made it up to here,
     * this means a valid bootloader and boot entry have been found.
     * Thus, there is no need to re-install it: skip its installation.
     */
    if (RepairUpdateFlag)
    {
        USetupData.BootLoaderLocation = 0;
        goto Quit;
    }

    /* UEFI: the loader is a file on the EFI system partition, there is nothing to choose */
    if (USetupData.ArchType == ARCH_Efi)
    {
        USetupData.BootLoaderLocation = 3;
        goto Quit;
    }

    /* For unattended setup, skip MBR installation or install on removable disk if needed */
    if (IsUnattendedSetup)
    {
        if ((USetupData.BootLoaderLocation == 0) ||
            (USetupData.BootLoaderLocation == 1))
        {
            goto Quit;
        }
    }

#if 0 // Deprecated code, whose global logic may need to be moved elsewhere...
    /*
     * We may install an MBR or VBR, but before that, check whether
     * we need to actually install the VBR on removable disk if the
     * system partition is not recognized.
     */
    if ((SystemPartition->DiskEntry->DiskStyle != PARTITION_STYLE_MBR) ||
        !IsRecognizedPartition(SystemPartition->PartitionType))
    {
        USetupData.BootLoaderLocation = 1;
        goto Quit;
    }
#endif

    /* Is it an unattended install on hdd? */
    if (IsUnattendedSetup)
    {
        if ((USetupData.BootLoaderLocation == 2) ||
            (USetupData.BootLoaderLocation == 3))
        {
            goto Quit;
        }
    }

    MUIDisplayPage(BOOTLOADER_SELECT_PAGE);
    CONSOLE_InvertTextXY(8, Line, 60, 1);

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_DOWN))  /* DOWN */
        {
            CONSOLE_NormalTextXY(8, Line, 60, 1);

            Line++;
            if (Line < 12)
                Line = 15;

            if (Line > 15)
                Line = 12;

            CONSOLE_InvertTextXY(8, Line, 60, 1);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_UP))  /* UP */
        {
            CONSOLE_NormalTextXY(8, Line, 60, 1);

            Line--;
            if (Line < 12)
                Line = 15;

            if (Line > 15)
                Line = 12;

            CONSOLE_InvertTextXY(8, Line, 60, 1);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_HOME))  /* HOME */
        {
            CONSOLE_NormalTextXY(8, Line, 60, 1);

            Line = 12;

            CONSOLE_InvertTextXY(8, Line, 60, 1);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_END))  /* END */
        {
            CONSOLE_NormalTextXY(8, Line, 60, 1);

            Line = 15;

            CONSOLE_InvertTextXY(8, Line, 60, 1);
        }
        else if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
                 (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))  /* F3 */
        {
            if (ConfirmQuit(Ir))
                return QUIT_PAGE;
            break;
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D)    /* ENTER */
        {
            if (Line == 12)
            {
                /* Install on both MBR and VBR */
                USetupData.BootLoaderLocation = 2;
                break;
            }
            else if (Line == 13)
            {
                /* Install on VBR only */
                USetupData.BootLoaderLocation = 3;
                break;
            }
            else if (Line == 14)
            {
                /* Install on removable disk */
                USetupData.BootLoaderLocation = 1;
                break;
            }
            else if (Line == 15)
            {
                /* Skip installation */
                USetupData.BootLoaderLocation = 0;
                break;
            }

            return BOOTLOADER_SELECT_PAGE;
        }
    }

Quit:
    /* Continue the installation; the bootloader is installed at the end */
    return INSTALL_DIRECTORY_PAGE;
}


/*
 * Installs the bootloader on removable disk.
 */
static BOOLEAN
BootLoaderRemovableDiskPage(PINPUT_RECORD Ir)
{
    NTSTATUS Status;

Retry:
    CONSOLE_ClearScreen();
    CONSOLE_Flush();
    MUIDisplayPage(BOOTLOADER_REMOVABLE_DISK_PAGE);
//  CONSOLE_SetStatusText(MUIGetString(STRING_PLEASEWAIT));

    while (TRUE)
    {
        CONSOLE_ConInKey(Ir);

        if ((Ir->Event.KeyEvent.uChar.AsciiChar == 0x00) &&
            (Ir->Event.KeyEvent.wVirtualKeyCode == VK_F3))   /* F3 */
        {
            if (ConfirmQuit(Ir))
                return FALSE;
            break;
        }
        else if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
        {
            // FIXME: So far USETUP only supports the 1st floppy.
            static const UNICODE_STRING FloppyDrive = RTL_CONSTANT_STRING(L"\\Device\\Floppy0\\");
            Status = InstallBootcodeToRemovable(USetupData.ArchType,
                                                &FloppyDrive,
                                                &USetupData.SourceRootPath,
                                                &USetupData.DestinationArcPath);
            if (Status == STATUS_SUCCESS)
                return TRUE; /* Successful installation */

            if (Status == STATUS_DEVICE_NOT_READY)
            {
                MUIDisplayError(ERROR_NO_FLOPPY, Ir, POPUP_WAIT_ENTER);
            }
            else if (!NT_SUCCESS(Status))
            {
                /* Any other NTSTATUS failure code */
                CHAR Buffer[MAX_PATH];

                DPRINT1("InstallBootcodeToRemovable() failed: Status 0x%lx\n", Status);
                RtlStringCbPrintfA(Buffer, sizeof(Buffer),
                                   "Setup could not install the bootloader.\n"
                                   "(Status 0x%08lx).\n"
                                   "Press ENTER to continue anyway.",
                                   Status);
                PopupError(Buffer,
                           MUIGetString(STRING_CONTINUE),
                           Ir, POPUP_WAIT_ENTER);
            }
            goto Retry;
        }
    }
    goto Retry;
}

/*
 * Installs the bootloader on hard-disk.
 */
static BOOLEAN
BootLoaderHardDiskPage(PINPUT_RECORD Ir)
{
    NTSTATUS Status;

    /* Copy FreeLoader to the disk and save the boot entries */
    Status = InstallBootManagerAndBootEntries(
                USetupData.ArchType,
                &USetupData.SystemRootPath,
                &USetupData.SourceRootPath,
                &USetupData.DestinationArcPath,
                (USetupData.BootLoaderLocation == 2)
                   ? 1 /* Install MBR and VBR */
                   : 0 /* Install VBR only */,
                &USetupData.DestinationIdentity);
    if (Status == STATUS_SUCCESS && PartitionList->ForeignBootPartition)
    {
        /* Keep the other system bootable from the FreeLoader menu */
        PPARTENTRY Foreign = PartitionList->ForeignBootPartition;
        NTSTATUS EntryStatus = AddPartitionBootEntry(&USetupData.SystemRootPath,
                                                     Foreign->DiskEntry->DiskNumber,
                                                     Foreign->OnDiskPartitionNumber,
                                                     L"Windows", L"\"Microsoft Windows\"");
        if (!NT_SUCCESS(EntryStatus))
            DPRINT1("AddPartitionBootEntry() failed: Status 0x%lx\n", EntryStatus);
    }
    if (Status == STATUS_SUCCESS && USetupData.ArchType == ARCH_Efi && WasEfiFallbackLoaderKept())
    {
        /* Another system's loader is at \EFI\BOOT\BOOTX64.EFI: ours is only in its own directory */
        SetupLogFormat("The boot loader of another system was found at \\EFI\\BOOT and kept; "
                       BRAND_PRODUCT_NAME " was installed to \\EFI\\NITROOS: leave the installation disc in the drive "
                       "for the restart (the disc starts the installed system, which then adds its firmware boot entry); "
                       "if the other system starts, start from the disc once and press no key, or add that file to the "
                       "firmware boot menu");
        if (!IsUnattendedSetup)
        {
            PopupError("The EFI system partition holds the boot loader of another\n"
                       "operating system in \\EFI\\BOOT, which was left as it is.\n"
                       BRAND_PRODUCT_NAME " was installed to \\EFI\\NITROOS.\n"
                       "Leave the installation disc in the drive for the restart:\n"
                       "the disc starts the installed system, which then adds itself\n"
                       "to the boot menu of the firmware. If the other system starts\n"
                       "instead, start the computer from the disc once and press no\n"
                       "key, or add \\EFI\\NITROOS\\BOOTX64.EFI as a boot option in\n"
                       "the firmware menu of your computer.\n"
                       "Press ENTER to continue.",
                       MUIGetString(STRING_CONTINUE),
                       Ir, POPUP_WAIT_ENTER);
        }
    }
    if (Status == STATUS_SUCCESS)
        return TRUE; /* Successful installation */

    if (Status == ERROR_WRITE_BOOT)
    {
        /* Error when writing the VBR */
        MUIDisplayError(ERROR_WRITE_BOOT, Ir, POPUP_WAIT_ENTER,
                        SystemVolume->Info.FileSystem);
    }
    else if (Status == ERROR_INSTALL_BOOTCODE)
    {
        /* Error when writing the MBR */
        MUIDisplayError(ERROR_INSTALL_BOOTCODE, Ir, POPUP_WAIT_ENTER, L"MBR");
    }
    else if (Status == STATUS_NOT_SUPPORTED)
    {
        PopupError("Setup does not currently support installing\n"
                   "the bootloader on the computer you are using.\n"
                   "Press ENTER to continue anyway.",
                   MUIGetString(STRING_CONTINUE),
                   Ir, POPUP_WAIT_ENTER);
    }
    else if (!NT_SUCCESS(Status))
    {
        /* Any other NTSTATUS failure code */
        CHAR Buffer[MAX_PATH];

        DPRINT1("InstallBootManagerAndBootEntries() failed: Status 0x%lx\n", Status);
        RtlStringCbPrintfA(Buffer, sizeof(Buffer),
                           "Setup could not install the bootloader.\n"
                           "(Status 0x%08lx).\n"
                           "Press ENTER to continue anyway.",
                           Status);
        PopupError(Buffer,
                   MUIGetString(STRING_CONTINUE),
                   Ir, POPUP_WAIT_ENTER);
    }
    return FALSE;
}

/*
 * Actually installs the bootloader at the end of the installation.
 * The bootloader installation place has already been chosen before,
 * see BootLoaderSelectPage().
 *
 * Next pages:
 *  SuccessPage (At once)
 *  QuitPage
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
BootLoaderInstallPage(PINPUT_RECORD Ir)
{
    WCHAR PathBuffer[RTL_NUMBER_OF_FIELD(PARTENTRY, DeviceName) + 1];

    RtlFreeUnicodeString(&USetupData.SystemRootPath);
    RtlStringCchPrintfW(PathBuffer, _countof(PathBuffer),
                        L"%s\\", SystemPartition->DeviceName);
    RtlCreateUnicodeString(&USetupData.SystemRootPath, PathBuffer);
    DPRINT1("SystemRootPath: %wZ\n", &USetupData.SystemRootPath);

    if (USetupData.BootLoaderLocation != 0)
        MUIDisplayPage(BOOTLOADER_INSTALL_PAGE);

    switch (USetupData.BootLoaderLocation)
    {
        /* Install on removable disk */
        case 1:
            return BootLoaderRemovableDiskPage(Ir) ? SUCCESS_PAGE : QUIT_PAGE;

        /* Install on hard-disk */
        case 2: // System partition / MBR and VBR (on BIOS-based PC)
        case 3: // VBR only (on BIOS-based PC)
            return BootLoaderHardDiskPage(Ir) ? SUCCESS_PAGE : QUIT_PAGE;

        /* Skip installation */
        case 0:
        default:
            return SUCCESS_PAGE;
    }
}


/**
 * @name ProgressTimeOutStringHandler
 *
 * Handles the generation (displaying) of the timeout
 * countdown to the screen dynamically.
 *
 * @param   Bar
 *     A pointer to a progress bar.
 *
 * @param   AlwaysUpdate
 *     Constantly update the progress bar (boolean type).
 *
 * @param   Buffer
 *     A pointer to a string buffer.
 *
 * @param   cchBufferSize
 *     The buffer's size in number of characters.
 *
 * @return
 *     TRUE or FALSE on function termination.
 *
 */
static
BOOLEAN NTAPI
ProgressTimeOutStringHandler(
    IN PPROGRESSBAR Bar,
    IN BOOLEAN AlwaysUpdate,
    OUT PSTR Buffer,
    IN SIZE_T cchBufferSize)
{
    ULONG OldProgress = Bar->Progress;

    if (Bar->StepCount == 0)
    {
        Bar->Progress = 0;
    }
    else
    {
        Bar->Progress = Bar->StepCount - Bar->CurrentStep;
    }

    /* Build the progress string if it has changed */
    if (Bar->ProgressFormatText &&
        (AlwaysUpdate || (Bar->Progress != OldProgress)))
    {
        RtlStringCchPrintfA(Buffer, cchBufferSize,
                            Bar->ProgressFormatText, Bar->Progress / max(1, Bar->Width) + 1);

        return TRUE;
    }

    return FALSE;
}

/**
 * @name ProgressCountdown
 *
 * Displays and draws a red-coloured progress bar with a countdown.
 * When the timeout is reached, the flush page is displayed for reboot.
 *
 * @param   Ir
 *     A pointer to an input keyboard record.
 *
 * @param   TimeOut
 *     Initial countdown value in seconds.
 *
 * @return
 *     Nothing.
 *
 */
static VOID
ProgressCountdown(
    IN PINPUT_RECORD Ir,
    IN LONG TimeOut)
{
    NTSTATUS Status;
    ULONG StartTime, BarWidth, TimerDiv;
    LONG TimeElapsed;
    LONG TimerValue, OldTimerValue;
    LARGE_INTEGER Timeout;
    PPROGRESSBAR ProgressBar;
    BOOLEAN RefreshProgress = TRUE;

    /* Bail out if the timeout is already zero */
    if (TimeOut <= 0)
        return;

    /* Create the timeout progress bar and set it up */
    ProgressBar = CreateProgressBarEx(13,
                                      26,
                                      xScreen - 13,
                                      yScreen - 20,
                                      10,
                                      24,
                                      TRUE,
                                      FOREGROUND_RED | BACKGROUND_BLUE,
                                      0,
                                      NULL,
                                      MUIGetString(STRING_REBOOTPROGRESSBAR),
                                      ProgressTimeOutStringHandler);

    BarWidth = max(1, ProgressBar->Width);
    TimerValue = TimeOut * BarWidth;
    ProgressSetStepCount(ProgressBar, TimerValue);

    StartTime = NtGetTickCount();
    CONSOLE_Flush();

    TimerDiv = 1000 / BarWidth;
    TimerDiv = max(1, TimerDiv);
    OldTimerValue = TimerValue;
    while (TRUE)
    {
        /* Decrease the timer */

        /*
         * Compute how much time the previous operations took.
         * This allows us in particular to take account for any time
         * elapsed if something slowed down.
         */
        TimeElapsed = NtGetTickCount() - StartTime;
        if (TimeElapsed >= TimerDiv)
        {
            /* Increase StartTime by steps of 1 / ProgressBar->Width seconds */
            TimeElapsed /= TimerDiv;
            StartTime += (TimerDiv * TimeElapsed);

            if (TimeElapsed <= TimerValue)
                TimerValue -= TimeElapsed;
            else
                TimerValue = 0;

            RefreshProgress = TRUE;
        }

        if (RefreshProgress)
        {
            ProgressSetStep(ProgressBar, OldTimerValue - TimerValue);
            RefreshProgress = FALSE;
        }

        /* Stop when the timer reaches zero */
        if (TimerValue <= 0)
            break;

        /* Check for user key presses */

        /*
         * If the timer is used, use a passive wait of maximum 1 second
         * while monitoring for incoming console input events, so that
         * we are still able to display the timing count.
         */

        /* Wait a maximum of 1 second for input events */
        TimeElapsed = NtGetTickCount() - StartTime;
        if (TimeElapsed < TimerDiv)
        {
            /* Convert the time to NT format */
            Timeout.QuadPart = (TimerDiv - TimeElapsed) * -10000LL;
            Status = NtWaitForSingleObject(StdInput, FALSE, &Timeout);
        }
        else
        {
            Status = STATUS_TIMEOUT;
        }

        /* Check whether the input event has been signaled, or a timeout happened */
        if (Status == STATUS_TIMEOUT)
        {
            continue;
        }
        if (Status != STATUS_WAIT_0)
        {
            /* An error happened, bail out */
            DPRINT1("NtWaitForSingleObject() failed, Status 0x%08lx\n", Status);
            break;
        }

        /* Check for an ENTER key press */
        while (CONSOLE_ConInKeyPeek(Ir))
        {
            if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
            {
                /* Found it, stop waiting */
                goto Exit;
            }
        }
    }

Exit:
    /* Destroy the progress bar and quit */
    DestroyProgressBar(ProgressBar);
}


/*
 * Displays the QuitPage.
 *
 * Next pages:
 *  FlushPage (At once)
 *
 * SIDEEFFECTS
 *  Destroy the Lists
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
QuitPage(PINPUT_RECORD Ir)
{
    MUIDisplayPage(QUIT_PAGE);

    /* Destroy the NTOS installations list */
    if (NtOsInstallsList != NULL)
    {
        DestroyGenericList(NtOsInstallsList, TRUE);
        NtOsInstallsList = NULL;
    }

    /* Destroy the partition list */
    if (PartitionList != NULL)
    {
        DestroyPartitionList(PartitionList);
        PartitionList = NULL;
    }

    CONSOLE_SetStatusText(MUIGetString(STRING_REBOOTCOMPUTER2));

    if (IsUnattendedSetup && UnattendedFailureText[0])
    {
        ULONG i;

        /* Show why an unattended setup failed and stop there: nothing was
         * installed, a reboot would only start the same setup again.
         * ENTER restarts the computer. */
        CONSOLE_ClearScreen();
        CONSOLE_SetTextXY(6, 6, BRAND_PRODUCT_NAME " Setup");
        for (i = 0; i < RTL_NUMBER_OF(UnattendedFailureText); ++i)
        {
            if (UnattendedFailureText[i])
                CONSOLE_SetTextXY(6, 9 + i, UnattendedFailureText[i]);
        }
        CONSOLE_SetTextXY(6, 16, "Nothing was installed. Fix the answer file and start again.");
        CONSOLE_SetStatusText("   ENTER = Restart computer");
        while (TRUE)
        {
            CONSOLE_ConInKey(Ir);
            if (Ir->Event.KeyEvent.uChar.AsciiChar == 0x0D) /* ENTER */
                break;
        }
        return FLUSH_PAGE;
    }

    if (IsUnattendedSetup)
        return FLUSH_PAGE;

    /* Wait for maximum 15 seconds or an ENTER key before quitting */
    ProgressCountdown(Ir, 15);
    return FLUSH_PAGE;
}


/*
 * Displays the SuccessPage.
 *
 * Next pages:
 *  FlushPage (At once)
 *
 * SIDEEFFECTS
 *  Destroy the Lists
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
SuccessPage(PINPUT_RECORD Ir)
{
    MUIDisplayPage(SUCCESS_PAGE);

    if (USetupData.ArchType == ARCH_Efi)
    {
        /* The disc sets BootNext to itself and starts the installed system by itself: removing it is not
         * needed, and with another system first in the firmware boot order it is the way to finish the
         * installation. Replaces the two lines about the floppy disk and CD-ROMs (English only). */
        CONSOLE_ClearTextXY(10, 8, 66);
        CONSOLE_ClearTextXY(10, 9, 66);
        CONSOLE_SetTextXY(10, 8, "You can leave the installation disc in the drive:");
        CONSOLE_SetTextXY(10, 9, "it starts the installed system by itself.");
    }

    if (IsUnattendedSetup)
        return FLUSH_PAGE;

    /* Wait for maximum 15 seconds or an ENTER key before quitting */
    ProgressCountdown(Ir, 15);
    return FLUSH_PAGE;
}


/*
 * Displays the FlushPage.
 *
 * Next pages:
 *  RebootPage (At once)
 *
 * RETURNS
 *   Number of the next page.
 */
static PAGE_NUMBER
FlushPage(PINPUT_RECORD Ir)
{
    MUIDisplayPage(FLUSH_PAGE);
    return REBOOT_PAGE;
}


/*
 * The start routine and page management
 */
NTSTATUS
RunUSetup(VOID)
{
    NTSTATUS Status;
    INPUT_RECORD Ir;
    PAGE_NUMBER Page;
    BOOLEAN Old;

    InfSetHeap(ProcessHeap);

    /* Tell the Cm this is a setup boot, and it has to behave accordingly */
    Status = NtInitializeRegistry(CM_BOOT_FLAG_SETUP);
    if (!NT_SUCCESS(Status))
        DPRINT1("NtInitializeRegistry() failed (Status 0x%08lx)\n", Status);

    /* Initialize the user-mode PnP manager */
    Status = InitializeUserModePnpManager(&USetupData.SetupInf);
    if (!NT_SUCCESS(Status))
    {
        // PrintString(??);
        DPRINT1("The user-mode PnP manager could not initialize (Status 0x%08lx), expect unavailable devices!\n", Status);
    }

    if (!CONSOLE_Init())
    {
        PrintString(MUIGetString(STRING_CONSOLEFAIL1));
        PrintString(MUIGetString(STRING_CONSOLEFAIL2));
        PrintString(MUIGetString(STRING_CONSOLEFAIL3));

        /* We failed to initialize the video, just quit the installer */
        return STATUS_APP_INIT_FAILURE;
    }

    /* Hide the cursor and clear the screen and keyboard buffer */
    CONSOLE_SetCursorType(TRUE, FALSE);
    CONSOLE_ClearScreen();
    CONSOLE_Flush();

    /* Global Initialization page */
    Page = SetupStartPage(&Ir);

    while (Page != REBOOT_PAGE && Page != RECOVERY_PAGE)
    {
        CONSOLE_ClearScreen();
        CONSOLE_Flush();

        // CONSOLE_SetUnderlinedTextXY(4, 3, " ReactOS " KERNEL_VERSION_STR " Setup ");

        switch (Page)
        {
            /* Language page */
            case LANGUAGE_PAGE:
                Page = LanguagePage(&Ir);
                break;

            /* Welcome page */
            case WELCOME_PAGE:
                Page = WelcomePage(&Ir);
                break;

            /* License page */
            case LICENSE_PAGE:
                Page = LicensePage(&Ir);
                break;

            /* Install pages */
            case INSTALL_INTRO_PAGE:
                Page = InstallIntroPage(&Ir);
                break;

#if 0
            case SCSI_CONTROLLER_PAGE:
                Page = ScsiControllerPage(&Ir);
                break;

            case OEM_DRIVER_PAGE:
                Page = OemDriverPage(&Ir);
                break;
#endif

            case DEVICE_SETTINGS_PAGE:
                Page = DeviceSettingsPage(&Ir);
                break;

            case COMPUTER_SETTINGS_PAGE:
                Page = ComputerSettingsPage(&Ir);
                break;

            case DISPLAY_SETTINGS_PAGE:
                Page = DisplaySettingsPage(&Ir);
                break;

            case KEYBOARD_SETTINGS_PAGE:
                Page = KeyboardSettingsPage(&Ir);
                break;

            case LAYOUT_SETTINGS_PAGE:
                Page = LayoutSettingsPage(&Ir);
                break;

            /* Partitioning pages */
            case SELECT_PARTITION_PAGE:
                Page = SelectPartitionPage(&Ir);
                break;

            case CREATE_PARTITION_PAGE:
                Page = CreatePartitionPage(&Ir);
                break;

            case CONFIRM_DELETE_SYSTEM_PARTITION_PAGE:
                Page = ConfirmDeleteSystemPartitionPage(&Ir);
                break;

            case DELETE_PARTITION_PAGE:
                Page = DeletePartitionPage(&Ir);
                break;

            /* File system partition operations pages */
            case START_PARTITION_OPERATIONS_PAGE:
                Page = StartPartitionOperationsPage(&Ir);
                break;

            /* Bootloader selection page */
            case BOOTLOADER_SELECT_PAGE:
                Page = BootLoaderSelectPage(&Ir);
                break;

            /* Installation pages */
            case INSTALL_DIRECTORY_PAGE:
                Page = InstallDirectoryPage(&Ir);
                break;

            case COMPONENTS_PAGE:
                Page = ComponentsPage(&Ir);
                break;

            case PREPARE_COPY_PAGE:
                Page = PrepareCopyPage(&Ir);
                break;

            case FILE_COPY_PAGE:
                Page = FileCopyPage(&Ir);
                break;

            case REGISTRY_PAGE:
                Page = RegistryPage(&Ir);
                break;

            /* Bootloader installation page */
            case BOOTLOADER_INSTALL_PAGE:
            // case BOOTLOADER_REMOVABLE_DISK_PAGE:
                Page = BootLoaderInstallPage(&Ir);
                break;

            /* Repair pages */
            case REPAIR_INTRO_PAGE:
                Page = RepairIntroPage(&Ir);
                break;

            case UPGRADE_REPAIR_PAGE:
                Page = UpgradeRepairPage(&Ir);
                break;

            case SUCCESS_PAGE:
                Page = SuccessPage(&Ir);
                break;

            case FLUSH_PAGE:
                Page = FlushPage(&Ir);
                break;

            case QUIT_PAGE:
                Page = QuitPage(&Ir);
                break;

            /* Virtual pages */
            case SETUP_INIT_PAGE:
            case SELECT_FILE_SYSTEM_PAGE:
            case FORMAT_PARTITION_PAGE:
            // case CHECK_FILE_SYSTEM_PAGE:
            case REBOOT_PAGE:
            case RECOVERY_PAGE:
                break;

            default:
                break;
        }
    }

    /* Terminate the user-mode PnP manager */
    TerminateUserModePnpManager();

    /* Setup has finished */
    FinishSetup(&USetupData);

    if (Page == RECOVERY_PAGE)
        RecoveryConsole();

    FreeConsole();

    /* Reboot */
    RtlAdjustPrivilege(SE_SHUTDOWN_PRIVILEGE, TRUE, FALSE, &Old);
    NtShutdownSystem(ShutdownReboot);
    RtlAdjustPrivilege(SE_SHUTDOWN_PRIVILEGE, Old, FALSE, &Old);

    return STATUS_SUCCESS;
}


VOID NTAPI
NtProcessStartup(PPEB Peb)
{
    NTSTATUS Status;
    LARGE_INTEGER Time;

    RtlNormalizeProcessParams(Peb->ProcessParameters);

    ProcessHeap = Peb->ProcessHeap;

    NtQuerySystemTime(&Time);

    Status = RunUSetup();

    if (NT_SUCCESS(Status))
    {
        /*
         * Avoid a bugcheck if RunUSetup() finishes too quickly by implementing
         * a protective waiting.
         * This wait is needed because, since we are started as SMSS.EXE,
         * the NT kernel explicitly waits 5 seconds for the initial process
         * SMSS.EXE to initialize (as a protective measure), and otherwise
         * bugchecks with the code SESSION5_INITIALIZATION_FAILED.
         */
        Time.QuadPart += 50000000;
        NtDelayExecution(FALSE, &Time);
    }
    else
    {
        /* The installer failed to start: raise a hard error (crash the system/BSOD) */
        Status = NtRaiseHardError(STATUS_SYSTEM_PROCESS_TERMINATED,
                                  0, 0, NULL, 0, NULL);
    }

    NtTerminateProcess(NtCurrentProcess(), Status);
}

/* EOF */
