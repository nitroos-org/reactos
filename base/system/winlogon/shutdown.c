/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Winlogon
 * FILE:            base/system/winlogon/shutdown.c
 * PURPOSE:         System shutdown dialog
 * PROGRAMMERS:     Edward Bronsten <tanki.alpha5056@gmail.com>
 *                  Eric Kohl
 *                  Hermes Belusca-Maito
 */

/* INCLUDES ******************************************************************/

#include "winlogon.h"

#include <rpc.h>
#include <winreg_s.h>

/* DEFINES *******************************************************************/

#define SHUTDOWN_TIMER_ID 2000
#define SECONDS_PER_DAY 86400
#define SECONDS_PER_DECADE 315360000

/* STRUCTS *******************************************************************/

typedef struct _SYS_SHUTDOWN_PARAMS
{
    PWSTR pszMessage;
    ULONG dwTimeout;

    HDESK hShutdownDesk;
    WCHAR DesktopName[512];
    WINDOWPLACEMENT wpPos;

    BOOLEAN bShuttingDown;
    LONG lRequest;          /* The number of the request, never 0 once there was one */
    LONG lHandedOver;       /* The number of the request that the SAS window is to do, or 0 */
    LONG lLogoffScreen;     /* The screen with the programs that hold up a logoff is there */
    LONG lCarriedOut;       /* It is too late to abort it */
    BOOLEAN bRebootAfterShutdown;
    BOOLEAN bForceAppsClosed;
    DWORD dwReason;
} SYS_SHUTDOWN_PARAMS, *PSYS_SHUTDOWN_PARAMS;

/* GLOBALS *******************************************************************/

SYS_SHUTDOWN_PARAMS g_ShutdownParams;

/* FUNCTIONS *****************************************************************/

/*
 * Hands the shutdown to the thread of the SAS window, as win32k does with the request
 * of a program: the user is asked there when a program refuses. SystemShutdownEnded
 * follows when the system is not shut down.
 */
static
BOOL
DoSystemShutdown(
    IN PSYS_SHUTDOWN_PARAMS pShutdownParams)
{
    BOOL Success;
    LONG lRequest = *(volatile LONG*)&pShutdownParams->lRequest;

    /* If shutdown has been cancelled, bail out now */
    if (!pShutdownParams->bShuttingDown)
    {
        InterlockedExchange(&pShutdownParams->lCarriedOut, FALSE);
        return TRUE;
    }

    InterlockedExchange(&pShutdownParams->lHandedOver, lRequest);
    Success = PostMessageW(WLSession->SASWindow, WLX_WM_SYSTEM_SHUTDOWN, 0, 0);
    if (!Success)
    {
        InterlockedExchange(&pShutdownParams->lHandedOver, 0);
        InterlockedExchange(&pShutdownParams->lCarriedOut, FALSE);

        /* Something went wrong, cancel shutdown */
        pShutdownParams->bShuttingDown = FALSE;
    }

    return Success;
}

static
VOID
OnTimer(
    IN HWND hwndDlg,
    IN PSYS_SHUTDOWN_PARAMS pShutdownParams)
{
    HDESK hInputDesktop;
    BOOL bSuccess;
    DWORD dwSize;
    INT iSeconds, iMinutes, iHours, iDays;
    WCHAR szFormatBuffer[32];
    WCHAR szBuffer[32];
    WCHAR DesktopName[512];

    if (!pShutdownParams->bShuttingDown)
    {
        /* Shutdown has been cancelled, close the dialog and bail out */
        EndDialog(hwndDlg, IDABORT);
        return;
    }

    /*
     * Check whether the input desktop has changed. If so, close the dialog,
     * and let the shutdown thread recreate it on the new desktop.
     */

    // TODO: Investigate: It would be great if we could also compare with
    // our internally maintained desktop handles, before calling that heavy
    // comparison.
    // (Note that we cannot compare handles with arbitrary input desktop,
    // since OpenInputDesktop() creates new handle instances everytime.)

    hInputDesktop = OpenInputDesktop(0, FALSE, GENERIC_ALL);
    if (!hInputDesktop)
    {
        /* No input desktop but we have a dialog: kill it */
        ERR("OpenInputDesktop() failed, error 0x%lx\n", GetLastError());
        EndDialog(hwndDlg, 0);
        return;
    }
    bSuccess = GetUserObjectInformationW(hInputDesktop,
                                         UOI_NAME,
                                         DesktopName,
                                         sizeof(DesktopName),
                                         &dwSize);
    if (!bSuccess)
    {
        ERR("GetUserObjectInformationW(0x%p) failed, error 0x%lx\n",
            hInputDesktop, GetLastError());
    }
    CloseDesktop(hInputDesktop);

    if (bSuccess && (wcscmp(DesktopName, pShutdownParams->DesktopName) != 0))
    {
        TRACE("Input desktop has changed: '%S' --> '%S'\n",
              pShutdownParams->DesktopName, DesktopName);

        /* Save the original dialog position to be restored later */
        pShutdownParams->wpPos.length = sizeof(pShutdownParams->wpPos);
        GetWindowPlacement(hwndDlg, &pShutdownParams->wpPos);

        /* Close the dialog */
        EndDialog(hwndDlg, IDCANCEL);
        return;
    }

    /* Update the shutdown timeout */
    if (pShutdownParams->dwTimeout < SECONDS_PER_DAY)
    {
        iSeconds = (INT)pShutdownParams->dwTimeout;
        iHours = iSeconds / 3600;
        iSeconds -= iHours * 3600;
        iMinutes = iSeconds / 60;
        iSeconds -= iMinutes * 60;

        LoadStringW(hAppInstance, IDS_TIMEOUTSHORTFORMAT, szFormatBuffer, ARRAYSIZE(szFormatBuffer));
        _swprintf(szBuffer, szFormatBuffer, iHours, iMinutes, iSeconds);
    }
    else
    {
        iDays = (INT)(pShutdownParams->dwTimeout / SECONDS_PER_DAY);

        LoadStringW(hAppInstance, IDS_TIMEOUTLONGFORMAT, szFormatBuffer, ARRAYSIZE(szFormatBuffer));
        _swprintf(szBuffer, szFormatBuffer, iDays);
    }

    SetDlgItemTextW(hwndDlg, IDC_SYSSHUTDOWNTIMELEFT, szBuffer);

    if (pShutdownParams->dwTimeout == 0)
    {
        /* Close the dialog and let the shutdown thread perform the system shutdown */
        EndDialog(hwndDlg, 0);
        return;
    }

    pShutdownParams->dwTimeout--;
}

static
INT_PTR
CALLBACK
ShutdownDialogProc(
    IN HWND hwndDlg,
    IN UINT uMsg,
    IN WPARAM wParam,
    IN LPARAM lParam)
{
    PSYS_SHUTDOWN_PARAMS pShutdownParams;

    pShutdownParams = (PSYS_SHUTDOWN_PARAMS)GetWindowLongPtrW(hwndDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            pShutdownParams = (PSYS_SHUTDOWN_PARAMS)lParam;
            SetWindowLongPtrW(hwndDlg, DWLP_USER, (LONG_PTR)pShutdownParams);

            /* Display the shutdown message */
            if (pShutdownParams->pszMessage)
            {
                SetDlgItemTextW(hwndDlg,
                                IDC_SYSSHUTDOWNMESSAGE,
                                pShutdownParams->pszMessage);
            }

            /* Remove the Close menu item */
            DeleteMenu(GetSystemMenu(hwndDlg, FALSE), SC_CLOSE, MF_BYCOMMAND);

            /* Position the window (initial position, or restore from old) */
            if (pShutdownParams->wpPos.length == sizeof(pShutdownParams->wpPos))
                SetWindowPlacement(hwndDlg, &pShutdownParams->wpPos);

            SetWindowPos(hwndDlg, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE);

            /* Initialize the timer */
            PostMessageW(hwndDlg, WM_TIMER, 0, 0);
            SetTimer(hwndDlg, SHUTDOWN_TIMER_ID, 1000, NULL);
            break;
        }

        /* NOTE: Do not handle WM_CLOSE */
        case WM_DESTROY:
            KillTimer(hwndDlg, SHUTDOWN_TIMER_ID);
            break;

        case WM_TIMER:
            OnTimer(hwndDlg, pShutdownParams);
            break;

        default:
            return FALSE;
    }

    return TRUE;
}

static
DWORD
WINAPI
InitiateSystemShutdownThread(
    IN LPVOID lpParameter)
{
    PSYS_SHUTDOWN_PARAMS pShutdownParams;
    HDESK hInputDesktop;
    DWORD dwSize;
    INT_PTR res;

    pShutdownParams = (PSYS_SHUTDOWN_PARAMS)lpParameter;

    /* Default to initial dialog position */
    pShutdownParams->wpPos.length = 0;

    /* Continuously display the shutdown dialog on the current input desktop */
    while (TRUE)
    {
        /* Retrieve the current input desktop */
        hInputDesktop = OpenInputDesktop(0, FALSE, GENERIC_ALL);
        if (!hInputDesktop)
        {
            /* No input desktop on the current WinSta0, just shut down */
            ERR("OpenInputDesktop() failed, error 0x%lx\n", GetLastError());
            break;
        }

        /* Remember it for checking desktop changes later */
        pShutdownParams->hShutdownDesk = hInputDesktop;
        if (!GetUserObjectInformationW(pShutdownParams->hShutdownDesk,
                                       UOI_NAME,
                                       pShutdownParams->DesktopName,
                                       sizeof(pShutdownParams->DesktopName),
                                       &dwSize))
        {
            ERR("GetUserObjectInformationW(0x%p) failed, error 0x%lx\n",
                pShutdownParams->hShutdownDesk, GetLastError());
        }

        /* Assign the desktop to the current thread */
        SetThreadDesktop(hInputDesktop);

        /* Display the shutdown dialog on the current input desktop */
        res = DialogBoxParamW(hAppInstance,
                              MAKEINTRESOURCEW(IDD_SYSSHUTDOWN),
                              NULL,
                              ShutdownDialogProc,
                              (LPARAM)pShutdownParams);

        /* Close the desktop */
        CloseDesktop(hInputDesktop);

        /*
         * Check why the dialog has been closed.
         *
         * - If it failed to be created (returned -1), don't care about
         *   re-creating it, and proceed directly to shutdown.
         *
         * - If it closed unexpectedly (returned != 1), check whether a
         *   shutdown is in progress. If the shutdown has been cancelled,
         *   just bail out; if a shutdown is in progress and the timeout
         *   is 0, bail out and proceed to shutdown.
         *
         * - If the dialog has closed because the input desktop changed,
         *   loop again and recreate it on the new desktop.
         */
        if ((res == -1) || (res != IDCANCEL) ||
            !(pShutdownParams->bShuttingDown && (pShutdownParams->dwTimeout > 0)))
        {
            break;
        }
    }

    /* Reset dialog information */
    pShutdownParams->hShutdownDesk = NULL;
    ZeroMemory(&pShutdownParams->DesktopName, sizeof(pShutdownParams->DesktopName));
    ZeroMemory(&pShutdownParams->wpPos, sizeof(pShutdownParams->wpPos));

    if (pShutdownParams->pszMessage)
    {
        HeapFree(GetProcessHeap(), 0, pShutdownParams->pszMessage);
        pShutdownParams->pszMessage = NULL;
    }

    if (pShutdownParams->bShuttingDown)
    {
        /* Perform the system shutdown */
        if (DoSystemShutdown(pShutdownParams))
            return ERROR_SUCCESS;
        else
            return GetLastError();
    }

    pShutdownParams->bShuttingDown = FALSE;
    return ERROR_SUCCESS;
}


BOOL
IsSystemShutdownPending(VOID)
{
    return *(volatile BOOLEAN*)&g_ShutdownParams.bShuttingDown != FALSE;
}

/*
 * For the SAS window: the EWX_* flags of the shutdown that was handed to it. FALSE when there is none.
 * What was asked for is only kept here: any program can send a message, and set flags in a request of its own.
 * The message of a request that was aborted can still come when the next one waits for its time.
 */
BOOL
TakeSystemShutdown(
    _Out_ PUINT Flags)
{
    LONG lHandedOver = InterlockedExchange(&g_ShutdownParams.lHandedOver, 0);

    *Flags = 0;
    if (lHandedOver == 0 || lHandedOver != g_ShutdownParams.lRequest || !g_ShutdownParams.bShuttingDown)
    {
        /* A message that belongs to no shutdown says nothing about the one that is pending */
        if (!IsSystemShutdownPending())
            InterlockedExchange(&g_ShutdownParams.lCarriedOut, FALSE);
        return FALSE;
    }

    *Flags = EWX_SHUTDOWN |
             (g_ShutdownParams.bRebootAfterShutdown ? EWX_REBOOT : 0) |
             (g_ShutdownParams.bForceAppsClosed ? EWX_FORCE : 0);
    return TRUE;
}

/* From the SAS window: a forced shutdown without a countdown does not wait for this screen, and cannot be aborted */
VOID
LogoffScreenShown(
    _In_ BOOL bShown)
{
    InterlockedExchange(&g_ShutdownParams.lLogoffScreen, bShown);
}

/*
 * For the SAS window: whether a forced shutdown was handed to it that is due. If so, AbortSystemShutdown fails
 * from now on. When it was aborted just before, TakeSystemShutdown finds that out.
 */
BOOL
CarryOutSystemShutdown(VOID)
{
    LONG lHandedOver = *(volatile LONG*)&g_ShutdownParams.lHandedOver;

    if (lHandedOver == 0 ||
        lHandedOver != g_ShutdownParams.lRequest ||
        !IsSystemShutdownPending() ||
        g_ShutdownParams.dwTimeout != 0 ||
        !g_ShutdownParams.bForceAppsClosed)
    {
        return FALSE;
    }

    InterlockedExchange(&g_ShutdownParams.lCarriedOut, TRUE);
    if (!*(volatile LONG*)&g_ShutdownParams.lHandedOver)
    {
        /* Its message could not be posted: nothing comes that would take this back */
        InterlockedExchange(&g_ShutdownParams.lCarriedOut, FALSE);
        return FALSE;
    }

    return TRUE;
}

/* For the SAS window: whether the shutdown that it is to do took the place of a logoff */
BOOL
HasShutdownEndedLogoff(VOID)
{
    return *(volatile LONG*)&g_ShutdownParams.lCarriedOut != FALSE;
}

/* A program refused, and the user did not want to go on without it: the next request can come */
VOID
SystemShutdownEnded(VOID)
{
    InterlockedExchange(&g_ShutdownParams.lCarriedOut, FALSE);
    g_ShutdownParams.bShuttingDown = FALSE;
}

DWORD
TerminateSystemShutdown(VOID)
{
    LONG lRequest = *(volatile LONG*)&g_ShutdownParams.lRequest;

    if (*(volatile LONG*)&g_ShutdownParams.lCarriedOut)
        return ERROR_SHUTDOWN_IN_PROGRESS;

    if (_InterlockedCompareExchange8((volatile char*)&g_ShutdownParams.bShuttingDown, FALSE, TRUE) == FALSE)
        return ERROR_NO_SHUTDOWN_IN_PROGRESS;

    /* Take it back from the SAS window, but not one that was asked for since */
    InterlockedCompareExchange(&g_ShutdownParams.lHandedOver, 0, lRequest);

    return ERROR_SUCCESS;
}

static
DWORD
WINAPI
ImmediateShutdownThread(
    IN LPVOID lpParameter)
{
    return DoSystemShutdown((PSYS_SHUTDOWN_PARAMS)lpParameter) ? ERROR_SUCCESS : GetLastError();
}

DWORD
StartSystemShutdown(
    IN PUNICODE_STRING pMessage,
    IN ULONG dwTimeout,
    IN BOOLEAN bForceAppsClosed,
    IN BOOLEAN bRebootAfterShutdown,
    IN ULONG dwReason)
{
    HANDLE hThread;

    /* Fail if the timeout is 10 years or more */
    if (dwTimeout >= SECONDS_PER_DECADE)
        return ERROR_INVALID_PARAMETER;

    /* The time of the one that is pending has not come: it can still be aborted */
    if (IsSystemShutdownPending() && *(volatile ULONG*)&g_ShutdownParams.dwTimeout != 0)
        return ERROR_SHUTDOWN_IS_SCHEDULED;

    if (_InterlockedCompareExchange8((volatile char*)&g_ShutdownParams.bShuttingDown, TRUE, FALSE) == TRUE)
        return ERROR_SHUTDOWN_IN_PROGRESS;

    if ((dwTimeout != 0) && pMessage && pMessage->Length && pMessage->Buffer)
    {
        g_ShutdownParams.pszMessage = HeapAlloc(GetProcessHeap(),
                                                HEAP_ZERO_MEMORY,
                                                pMessage->Length + sizeof(UNICODE_NULL));
        if (g_ShutdownParams.pszMessage == NULL)
        {
            g_ShutdownParams.bShuttingDown = FALSE;
            return GetLastError();
        }

        wcsncpy(g_ShutdownParams.pszMessage,
                pMessage->Buffer,
                pMessage->Length / sizeof(WCHAR));
    }
    else
    {
        g_ShutdownParams.pszMessage = NULL;
    }

    if (InterlockedIncrement(&g_ShutdownParams.lRequest) == 0)
        InterlockedIncrement(&g_ShutdownParams.lRequest);
    g_ShutdownParams.dwTimeout = dwTimeout;
    g_ShutdownParams.bForceAppsClosed = bForceAppsClosed;
    g_ShutdownParams.bRebootAfterShutdown = bRebootAfterShutdown;
    g_ShutdownParams.dwReason = dwReason;

    InterlockedExchange(&g_ShutdownParams.lCarriedOut,
                        dwTimeout == 0 && bForceAppsClosed && *(volatile LONG*)&g_ShutdownParams.lLogoffScreen);

    /*
     * If dwTimeout is zero perform an immediate system shutdown, otherwise display the
     * countdown shutdown dialog. The caller does not wait for either: the programs are
     * asked first, one of them may refuse, and that is not an error of the request.
     */
    hThread = CreateThread(NULL, 0,
                           (g_ShutdownParams.dwTimeout == 0) ? ImmediateShutdownThread
                                                             : InitiateSystemShutdownThread,
                           &g_ShutdownParams, 0, NULL);
    if (hThread)
    {
        CloseHandle(hThread);
        return ERROR_SUCCESS;
    }

    if (g_ShutdownParams.pszMessage)
    {
        HeapFree(GetProcessHeap(), 0, g_ShutdownParams.pszMessage);
        g_ShutdownParams.pszMessage = NULL;
    }

    InterlockedExchange(&g_ShutdownParams.lCarriedOut, FALSE);
    g_ShutdownParams.bShuttingDown = FALSE;
    return GetLastError();
}

/* EOF */
