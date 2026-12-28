/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS system libraries
 * PURPOSE:         Vista functions
 * PROGRAMMERS:     Thomas Weidenmueller (w3seek@reactos.com)
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include <k32.h>

#define NDEBUG
#include <debug.h>


/* PUBLIC FUNCTIONS ***********************************************************/

#if (_WIN32_WINNT >= _WIN32_WINNT_VISTA)

/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
GetConsoleHistoryInfo(PCONSOLE_HISTORY_INFO lpConsoleHistoryInfo)
{
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_GETSETHISTORYINFO HistoryInfoRequest = &ApiMessage.Data.HistoryInfoRequest;

    if (lpConsoleHistoryInfo->cbSize != sizeof(CONSOLE_HISTORY_INFO))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        NULL,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepGetHistory),
                        sizeof(*HistoryInfoRequest));
    if (!NT_SUCCESS(ApiMessage.Status))
    {
        BaseSetLastNTError(ApiMessage.Status);
        return FALSE;
    }

    lpConsoleHistoryInfo->HistoryBufferSize      = HistoryInfoRequest->HistoryBufferSize;
    lpConsoleHistoryInfo->NumberOfHistoryBuffers = HistoryInfoRequest->NumberOfHistoryBuffers;
    lpConsoleHistoryInfo->dwFlags                = HistoryInfoRequest->dwFlags;

    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
SetConsoleHistoryInfo(IN PCONSOLE_HISTORY_INFO lpConsoleHistoryInfo)
{
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_GETSETHISTORYINFO HistoryInfoRequest = &ApiMessage.Data.HistoryInfoRequest;

    if (lpConsoleHistoryInfo->cbSize != sizeof(CONSOLE_HISTORY_INFO))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    HistoryInfoRequest->HistoryBufferSize      = lpConsoleHistoryInfo->HistoryBufferSize;
    HistoryInfoRequest->NumberOfHistoryBuffers = lpConsoleHistoryInfo->NumberOfHistoryBuffers;
    HistoryInfoRequest->dwFlags                = lpConsoleHistoryInfo->dwFlags;

    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        NULL,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepSetHistory),
                        sizeof(*HistoryInfoRequest));
    if (!NT_SUCCESS(ApiMessage.Status))
    {
        BaseSetLastNTError(ApiMessage.Status);
        return FALSE;
    }

    return TRUE;
}


/*
 * @unimplemented
 */
DWORD
WINAPI
DECLSPEC_HOTPATCH
GetConsoleOriginalTitleW(OUT LPWSTR lpConsoleTitle,
                         IN DWORD nSize)
{
    DPRINT1("GetConsoleOriginalTitleW(0x%p, 0x%x) UNIMPLEMENTED!\n", lpConsoleTitle, nSize);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return 0;
}


/*
 * @unimplemented
 */
DWORD
WINAPI
DECLSPEC_HOTPATCH
GetConsoleOriginalTitleA(OUT LPSTR lpConsoleTitle,
                         IN DWORD nSize)
{
    DPRINT1("GetConsoleOriginalTitleA(0x%p, 0x%x) UNIMPLEMENTED!\n", lpConsoleTitle, nSize);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return 0;
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
GetConsoleScreenBufferInfoEx(IN HANDLE hConsoleOutput,
                             OUT PCONSOLE_SCREEN_BUFFER_INFOEX lpConsoleScreenBufferInfoEx)
{
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_SCREENBUFFERINFOEX InfoRequest = &ApiMessage.Data.ScreenBufferInfoExRequest;

    if (lpConsoleScreenBufferInfoEx == NULL ||
        lpConsoleScreenBufferInfoEx->cbSize != sizeof(*lpConsoleScreenBufferInfoEx))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    RtlZeroMemory(InfoRequest, sizeof(*InfoRequest));
    InfoRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    InfoRequest->OutputHandle  = hConsoleOutput;

    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                      NULL,
                      CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepGetScreenBufferInfoEx),
                      sizeof(*InfoRequest));
    if (!NT_SUCCESS(ApiMessage.Status))
    {
        BaseSetLastNTError(ApiMessage.Status);
        return FALSE;
    }

    lpConsoleScreenBufferInfoEx->dwSize               = InfoRequest->ScreenBufferSize;
    lpConsoleScreenBufferInfoEx->dwCursorPosition     = InfoRequest->CursorPosition;
    lpConsoleScreenBufferInfoEx->wAttributes          = InfoRequest->Attributes;
    lpConsoleScreenBufferInfoEx->srWindow             = InfoRequest->WindowRect;
    lpConsoleScreenBufferInfoEx->dwMaximumWindowSize  = InfoRequest->MaximumViewSize;
    lpConsoleScreenBufferInfoEx->wPopupAttributes     = InfoRequest->PopupAttributes;
    lpConsoleScreenBufferInfoEx->bFullscreenSupported = FALSE;
    RtlCopyMemory(lpConsoleScreenBufferInfoEx->ColorTable, InfoRequest->ColorTable,
                  sizeof(lpConsoleScreenBufferInfoEx->ColorTable));
    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
SetConsoleScreenBufferInfoEx(IN HANDLE hConsoleOutput,
                             IN PCONSOLE_SCREEN_BUFFER_INFOEX lpConsoleScreenBufferInfoEx)
{
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_SCREENBUFFERINFOEX InfoRequest = &ApiMessage.Data.ScreenBufferInfoExRequest;

    if (lpConsoleScreenBufferInfoEx == NULL ||
        lpConsoleScreenBufferInfoEx->cbSize != sizeof(*lpConsoleScreenBufferInfoEx))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    InfoRequest->ConsoleHandle    = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    InfoRequest->OutputHandle     = hConsoleOutput;
    InfoRequest->ScreenBufferSize = lpConsoleScreenBufferInfoEx->dwSize;
    InfoRequest->CursorPosition   = lpConsoleScreenBufferInfoEx->dwCursorPosition;
    InfoRequest->WindowRect       = lpConsoleScreenBufferInfoEx->srWindow;
    InfoRequest->MaximumViewSize  = lpConsoleScreenBufferInfoEx->dwMaximumWindowSize;
    InfoRequest->Attributes       = lpConsoleScreenBufferInfoEx->wAttributes;
    InfoRequest->PopupAttributes  = lpConsoleScreenBufferInfoEx->wPopupAttributes;
    RtlCopyMemory(InfoRequest->ColorTable, lpConsoleScreenBufferInfoEx->ColorTable,
                  sizeof(InfoRequest->ColorTable));

    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                      NULL,
                      CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepSetScreenBufferInfoEx),
                      sizeof(*InfoRequest));
    if (!NT_SUCCESS(ApiMessage.Status))
    {
        BaseSetLastNTError(ApiMessage.Status);
        return FALSE;
    }
    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
GetCurrentConsoleFontEx(IN HANDLE hConsoleOutput,
                        IN BOOL bMaximumWindow,
                        OUT PCONSOLE_FONT_INFOEX lpConsoleCurrentFontEx)
{
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_GETCURRENTFONT GetCurrentFontRequest = &ApiMessage.Data.GetCurrentFontRequest;

    if (lpConsoleCurrentFontEx->cbSize != sizeof(CONSOLE_FONT_INFOEX))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    GetCurrentFontRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    GetCurrentFontRequest->OutputHandle  = hConsoleOutput;
    GetCurrentFontRequest->MaximumWindow = bMaximumWindow;

    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        NULL,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepGetCurrentFont),
                        sizeof(*GetCurrentFontRequest));
    if (!NT_SUCCESS(ApiMessage.Status))
    {
        BaseSetLastNTError(ApiMessage.Status);
        return FALSE;
    }

    lpConsoleCurrentFontEx->nFont      = GetCurrentFontRequest->FontIndex;
    lpConsoleCurrentFontEx->dwFontSize = GetCurrentFontRequest->FontSize;
    lpConsoleCurrentFontEx->FontFamily = GetCurrentFontRequest->FontFamily;
    lpConsoleCurrentFontEx->FontWeight = GetCurrentFontRequest->FontWeight;
    RtlCopyMemory(lpConsoleCurrentFontEx->FaceName,
                  GetCurrentFontRequest->FaceName,
                  sizeof(lpConsoleCurrentFontEx->FaceName));
    lpConsoleCurrentFontEx->FaceName[LF_FACESIZE - 1] = UNICODE_NULL;

    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
SetCurrentConsoleFontEx(IN HANDLE hConsoleOutput,
                        IN BOOL bMaximumWindow,
                        IN PCONSOLE_FONT_INFOEX lpConsoleCurrentFontEx)
{
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_SETFONT SetFontRequest = &ApiMessage.Data.SetFontRequest;

    if (lpConsoleCurrentFontEx->cbSize != sizeof(CONSOLE_FONT_INFOEX))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    SetFontRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    SetFontRequest->OutputHandle  = hConsoleOutput;
    SetFontRequest->FontIndex     = lpConsoleCurrentFontEx->nFont;
    SetFontRequest->FontSize      = lpConsoleCurrentFontEx->dwFontSize;
    SetFontRequest->FontFamily    = lpConsoleCurrentFontEx->FontFamily;
    SetFontRequest->FontWeight    = lpConsoleCurrentFontEx->FontWeight;
    RtlCopyMemory(SetFontRequest->FaceName,
                  lpConsoleCurrentFontEx->FaceName,
                  sizeof(SetFontRequest->FaceName));

    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        NULL,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepSetFont),
                        sizeof(*SetFontRequest));
    if (!NT_SUCCESS(ApiMessage.Status))
    {
        BaseSetLastNTError(ApiMessage.Status);
        return FALSE;
    }

    return TRUE;
}

#endif // (_WIN32_WINNT >= _WIN32_WINNT_VISTA)

/* EOF */
