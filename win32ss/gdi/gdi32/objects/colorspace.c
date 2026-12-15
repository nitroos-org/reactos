#include <precomp.h>

#define NDEBUG
#include <debug.h>

/*
 * Windows 10: the buffer must hold the whole structure (LOGCOLORSPACEW or LOGCOLORSPACEA), otherwise
 * ERROR_INSUFFICIENT_BUFFER (also for no buffer at all). Anything that is not a colour space, and a buffer that
 * cannot be written, fail with ERROR_INVALID_PARAMETER.
 */
static
BOOL
IntGetLogColorSpace(
    HCOLORSPACE hColorSpace,
    LOGCOLORSPACEW *plcsw)
{
    if ((GDI_HANDLE_GET_TYPE(hColorSpace) != GDILoObjType_LO_ICMLCS_TYPE) ||
        (GetObjectW(hColorSpace, sizeof(*plcsw), plcsw) != sizeof(*plcsw)))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return TRUE;
}

/*
 * @implemented
 */
BOOL
WINAPI
GetLogColorSpaceA(
    HCOLORSPACE hColorSpace,
    LPLOGCOLORSPACEA lpBuffer,
    DWORD nSize)
{
    LOGCOLORSPACEW lcsw;
    LOGCOLORSPACEA lcsa;
    BOOL bOk = TRUE;

    if ((lpBuffer == NULL) || (nSize < sizeof(LOGCOLORSPACEA)))
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    if (!IntGetLogColorSpace(hColorSpace, &lcsw))
        return FALSE;

    /* Everything up to the file name is the same in both structures */
    RtlZeroMemory(&lcsa, sizeof(lcsa));
    RtlCopyMemory(&lcsa, &lcsw, FIELD_OFFSET(LOGCOLORSPACEA, lcsFilename));
    lcsa.lcsSize = sizeof(LOGCOLORSPACEA);
    if (!WideCharToMultiByte(CP_ACP, 0, lcsw.lcsFilename, -1, lcsa.lcsFilename, sizeof(lcsa.lcsFilename), NULL, NULL))
        lcsa.lcsFilename[0] = '\0';

    _SEH2_TRY
    {
        *lpBuffer = lcsa;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        bOk = FALSE;
    }
    _SEH2_END;

    if (!bOk)
        SetLastError(ERROR_INVALID_PARAMETER);

    return bOk;
}


/*
 * @implemented
 */
BOOL
WINAPI
GetLogColorSpaceW(
    HCOLORSPACE hColorSpace,
    LPLOGCOLORSPACEW lpBuffer,
    DWORD nSize)
{
    LOGCOLORSPACEW lcsw;
    BOOL bOk = TRUE;

    if ((lpBuffer == NULL) || (nSize < sizeof(LOGCOLORSPACEW)))
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    if (!IntGetLogColorSpace(hColorSpace, &lcsw))
        return FALSE;

    _SEH2_TRY
    {
        *lpBuffer = lcsw;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        bOk = FALSE;
    }
    _SEH2_END;

    if (!bOk)
        SetLastError(ERROR_INVALID_PARAMETER);

    return bOk;
}

/*
 * @unimplemented
 */
BOOL
WINAPI
CheckColorsInGamut(
    HDC	a0,
    LPVOID	a1,
    LPVOID	a2,
    DWORD	a3
)
{
    UNIMPLEMENTED;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}


/*
 * @implemented
 */
BOOL
WINAPI
GetDeviceGammaRamp( HDC hdc,
                    LPVOID lpGammaRamp)
{
    BOOL retValue = FALSE;
    if (lpGammaRamp == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
    }
    else
    {
        retValue = NtGdiGetDeviceGammaRamp(hdc,lpGammaRamp);
    }

    return retValue;
}

/*
 * @implemented
 */
BOOL
WINAPI
SetDeviceGammaRamp(HDC hdc,
                   LPVOID lpGammaRamp)
{
    BOOL retValue = FALSE;

    if (lpGammaRamp)
    {
        retValue = NtGdiSetDeviceGammaRamp(hdc, lpGammaRamp);
    }
    else
    {
        SetLastError(ERROR_INVALID_PARAMETER);
    }

    return  retValue;
}


/*
 * @unimplemented
 */
BOOL
WINAPI
ColorMatchToTarget(
    HDC	a0,
    HDC	a1,
    DWORD	a2
)
{
    UNIMPLEMENTED;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

/*
 * @unimplemented
 */
BOOL
WINAPI
SetColorAdjustment(
    HDC			hdc,
    CONST COLORADJUSTMENT	*a1
)
{
    UNIMPLEMENTED;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}
