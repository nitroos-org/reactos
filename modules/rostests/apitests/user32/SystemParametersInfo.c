/*
 * PROJECT:         ReactOS API tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for SystemParametersInfo function family
 * PROGRAMMERS:     Giannis Adamopoulos
 */

#include "precomp.h"
#include <winreg.h>

static HWND hWnd1, hWnd2;

static BOOL g_bReadyForDisplayChange = FALSE;
static HANDLE g_hSemDisplayChange;

/* FIXME: test for HWND_TOP, etc...*/
static int get_iwnd(HWND hWnd)
{
    if(hWnd == hWnd1) return 1;
    else if(hWnd == hWnd2) return 2;
    else return 0;
}

LRESULT CALLBACK SysParamsTestProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    int iwnd = get_iwnd(hWnd);

    if(message > WM_USER || !iwnd || IsDWmMsg(message) || IseKeyMsg(message))
        return DefWindowProc(hWnd, message, wParam, lParam);

    switch(message)
    {
    case WM_GETICON :
    case WM_SETICON:
        break;
    case WM_WINDOWPOSCHANGING:
    case WM_WINDOWPOSCHANGED:
        {
            WINDOWPOS* pwp = (WINDOWPOS*)lParam;
            ok(wParam==0,"expected wParam=0\n");
            RECORD_MESSAGE(iwnd, message, SENT, get_iwnd(pwp->hwndInsertAfter), pwp->flags);
            break;
        }
    case WM_DISPLAYCHANGE:
        if (g_bReadyForDisplayChange)
        {
            g_bReadyForDisplayChange = FALSE;
            ReleaseSemaphore(g_hSemDisplayChange, 1, 0);
        }
        break;
    default:
        RECORD_MESSAGE(iwnd, message, SENT, 0,0);
    }
    return DefWindowProc(hWnd, message, wParam, lParam);
}

static void FlushMessages()
{
    MSG msg;

    while (PeekMessage( &msg, 0, 0, 0, PM_REMOVE ))
    {
        int iwnd = get_iwnd(msg.hwnd);
        if(!(msg.message > WM_USER || !iwnd || IsDWmMsg(msg.message) || IseKeyMsg(msg.message)))
            RECORD_MESSAGE(iwnd, msg.message, POST,0,0);
        DispatchMessageA( &msg );
    }
}

static MSG_ENTRY NcMetricsChange_chain[]={
    {2,WM_WINDOWPOSCHANGING, SENT, 0, SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW},
    {2,WM_GETMINMAXINFO},
    {2,WM_NCCALCSIZE},
    {2,WM_WINDOWPOSCHANGED, SENT, 0, SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW | SWP_NOCLIENTSIZE | SWP_NOCLIENTMOVE | SWP_NOSIZE},
    {1,WM_WINDOWPOSCHANGING, SENT, 0, SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW},
    {1,WM_GETMINMAXINFO},
    {1,WM_NCCALCSIZE},
    {1,WM_WINDOWPOSCHANGED, SENT, 0, SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW | SWP_NOCLIENTSIZE | SWP_NOCLIENTMOVE | SWP_NOSIZE},
    {0,0}};

static MSG_ENTRY NcMetricsChange1_chain[]={
    {2,WM_WINDOWPOSCHANGING, SENT, 0, SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW},
    {2,WM_GETMINMAXINFO},
    {2,WM_NCCALCSIZE},
    {2,WM_WINDOWPOSCHANGED, SENT, 0,  SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW | SWP_NOCLIENTSIZE | SWP_NOCLIENTMOVE | SWP_NOSIZE},
    {1,WM_WINDOWPOSCHANGING, SENT, 0, SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW},
    {1,WM_GETMINMAXINFO},
    {1,WM_NCCALCSIZE},
    {1,WM_WINDOWPOSCHANGED, SENT, 0,  SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW | SWP_NOCLIENTSIZE | SWP_NOCLIENTMOVE | SWP_NOSIZE},
    {2,WM_SETTINGCHANGE},
    {1,WM_SETTINGCHANGE},
    {0,0}};

static MSG_ENTRY CaptionHeight_chain[]={
    {2,WM_WINDOWPOSCHANGING, SENT, 0, SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW},
    {2,WM_GETMINMAXINFO},
    {2,WM_NCCALCSIZE},
    {2,WM_WINDOWPOSCHANGED, SENT, 0, SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW | SWP_NOCLIENTSIZE},
    {2,WM_MOVE},
    {1,WM_WINDOWPOSCHANGING, SENT, 0, SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW},
    {1,WM_GETMINMAXINFO},
    {1,WM_NCCALCSIZE},
    {1,WM_WINDOWPOSCHANGED, SENT, 0,  SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW | SWP_NOCLIENTSIZE},
    {1,WM_MOVE},
    {0,0}};

static void Test_NonClientMetrics()
{
    NONCLIENTMETRICS NonClientMetrics;

    /* WARNING: this test requires themes and dwm to be disabled */

    SetCursorPos(0,0);

    /* Retrieve th non client metrics */
    NonClientMetrics.cbSize = sizeof(NONCLIENTMETRICS);
    SystemParametersInfo(SPI_GETNONCLIENTMETRICS, sizeof(NONCLIENTMETRICS), &NonClientMetrics, 0);
    FlushMessages();
    COMPARE_CACHE(empty_chain);

    /* Set the non client metric without making any change */
    SystemParametersInfo(SPI_SETNONCLIENTMETRICS, sizeof(NONCLIENTMETRICS), &NonClientMetrics, 0);
    FlushMessages();
    COMPARE_CACHE(NcMetricsChange_chain);

    /* Set the same metrics again with the SPIF_SENDCHANGE param */
    SystemParametersInfo(SPI_SETNONCLIENTMETRICS, sizeof(NONCLIENTMETRICS), &NonClientMetrics, SPIF_SENDCHANGE|SPIF_UPDATEINIFILE );
    FlushMessages();
    COMPARE_CACHE(NcMetricsChange1_chain);

    /* Slightly change the caption height */
    NonClientMetrics.iCaptionHeight += 1;
    SystemParametersInfo(SPI_SETNONCLIENTMETRICS, sizeof(NONCLIENTMETRICS), &NonClientMetrics, 0);
    FlushMessages();
    COMPARE_CACHE(CaptionHeight_chain);

    /* Restore the original caption height */
    NonClientMetrics.iCaptionHeight -= 1;
    SystemParametersInfo(SPI_SETNONCLIENTMETRICS, sizeof(NONCLIENTMETRICS), &NonClientMetrics, 0);
    FlushMessages();
    COMPARE_CACHE(CaptionHeight_chain);
}

static void Test_MouseSpeed()
{
    ULONG ulMouseSpeed, temp;
    BOOL ret;

    ret = SystemParametersInfo(SPI_GETMOUSESPEED, 0, &ulMouseSpeed, 0);
    ok(ret, "SystemParametersInfo failed\n");
    ok(ulMouseSpeed >= 1 && ulMouseSpeed <=20, "Wrong mouse speed (%d)\n", (int)ulMouseSpeed);

    temp = 1;
    ret = SystemParametersInfo(SPI_SETMOUSESPEED, 0, UlongToPtr(temp), SPIF_SENDCHANGE | SPIF_UPDATEINIFILE);
    ok(ret, "SystemParametersInfo failed\n");
    ret = SystemParametersInfo(SPI_GETMOUSESPEED, 0, &temp, 0);
    ok(ret, "SystemParametersInfo failed\n");
    ok(temp == 1, "SPI_GETMOUSESPEED did not get value set by SPI_SETMOUSESPEED (%d instead of 1)\n", (int)temp);

    temp = 20;
    ret = SystemParametersInfo(SPI_SETMOUSESPEED, 0, UlongToPtr(temp), SPIF_SENDCHANGE | SPIF_UPDATEINIFILE);
    ok(ret, "SystemParametersInfo failed\n");
    ret = SystemParametersInfo(SPI_GETMOUSESPEED, 0, &temp, 0);
    ok(ret, "SystemParametersInfo failed\n");
    ok(temp == 20, "SPI_GETMOUSESPEED did not get value set by SPI_SETMOUSESPEED (%d instead of 20)\n", (int)temp);

    temp = 21;
    ret = SystemParametersInfo(SPI_SETMOUSESPEED, 0, UlongToPtr(temp), SPIF_SENDCHANGE | SPIF_UPDATEINIFILE);
    ok(!ret, "expected SystemParametersInfo to fail\n");
    ret = SystemParametersInfo(SPI_GETMOUSESPEED, 0, &temp, 0);
    ok(ret, "SystemParametersInfo failed\n");
    ok(temp == 20, "SPI_GETMOUSESPEED got unexpected value (%d instead of 20)\n", (int)temp);

    temp = 0;
    ret = SystemParametersInfo(SPI_SETMOUSESPEED, 0, UlongToPtr(temp), SPIF_SENDCHANGE | SPIF_UPDATEINIFILE);
    ok(!ret, "expected SystemParametersInfo to fail\n");
    ret = SystemParametersInfo(SPI_GETMOUSESPEED, 0, &temp, 0);
    ok(ret, "SystemParametersInfo failed\n");
    ok(temp == 20, "SPI_GETMOUSESPEED got unexpected value (%d instead of 20)\n", (int)temp);

    ret = SystemParametersInfo(SPI_SETMOUSESPEED, 0, UlongToPtr(ulMouseSpeed), SPIF_SENDCHANGE | SPIF_UPDATEINIFILE);
    ok(ret, "SystemParametersInfo failed\n");
}

static void Test_GradientCaptions(void)
{
    BOOL ret;
    LONG lResult;
    DWORD dwResult;
    BOOL bGradientCaptions, bModeFound;
    DEVMODEW OldDevMode, NewDevMode;
    INT iMode;

    ret = SystemParametersInfo(SPI_GETGRADIENTCAPTIONS, 0, &bGradientCaptions, 0);
    ok(ret, "SystemParametersInfo failed\n");
    if (bGradientCaptions == FALSE)
    {
        skip("GRADIENTCAPTIONS value has changed from its original state\n");
        return;
    }

    /* Try to find a graphics mode with 16 or 256 colors */
    iMode = 0;
    bModeFound = FALSE;
    while (EnumDisplaySettingsW(NULL, iMode, &NewDevMode))
    {
        if ((NewDevMode.dmBitsPerPel == 4) ||
            (NewDevMode.dmBitsPerPel == 8))
        {
            bModeFound = TRUE;
            break;
        }

        ++iMode;
    }
    if (!bModeFound)
    {
        skip("4bpp/8bpp graphics mode is not supported\n");
        return;
    }

    /* Save the current graphics mode */
    ret = EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &OldDevMode);
    ok(ret, "EnumDisplaySettingsW failed\n");

    g_hSemDisplayChange = CreateSemaphoreW(NULL, 0, 1, NULL);

    /* Switch to the new graphics mode */
    g_bReadyForDisplayChange = TRUE;
    lResult = ChangeDisplaySettingsExW(NULL, &NewDevMode, NULL, 0, NULL);
    if (lResult == DISP_CHANGE_SUCCESSFUL)
    {
        dwResult = WaitForSingleObject(g_hSemDisplayChange, 10000);
        ok(dwResult == WAIT_OBJECT_0, "Waiting for the WM_DISPLAYCHANGE message timed out\n");
    }
    g_bReadyForDisplayChange = FALSE;
    ok(lResult == DISP_CHANGE_SUCCESSFUL, "ChangeDisplaySettingsExW returned %ld\n", lResult);

    /* SPI_GETGRADIENTCAPTIONS will now always return FALSE */
    ret = SystemParametersInfo(SPI_GETGRADIENTCAPTIONS, 0, &bGradientCaptions, 0);
    ok(ret, "SystemParametersInfo failed\n");
    ok(bGradientCaptions == FALSE, "SPI_GETGRADIENTCAPTIONS got unexpected value (%d instead of 0)\n", bGradientCaptions);

    /* Enable gradient captions */
    bGradientCaptions = TRUE;
    SystemParametersInfo(SPI_SETGRADIENTCAPTIONS, 0, UlongToPtr(bGradientCaptions), 0);

    /* Still FALSE */
    ret = SystemParametersInfo(SPI_GETGRADIENTCAPTIONS, 0, &bGradientCaptions, 0);
    ok(ret, "SystemParametersInfo failed\n");
    ok(bGradientCaptions == FALSE, "SPI_GETGRADIENTCAPTIONS got unexpected value (%d instead of 0)\n", bGradientCaptions);

    /* Restore the previous graphics mode */
    g_bReadyForDisplayChange = TRUE;
    lResult = ChangeDisplaySettingsExW(NULL, &OldDevMode, NULL, 0, NULL);
    if (lResult == DISP_CHANGE_SUCCESSFUL)
    {
        dwResult = WaitForSingleObject(g_hSemDisplayChange, 10000);
        ok(dwResult == WAIT_OBJECT_0, "Waiting for the WM_DISPLAYCHANGE message timed out\n");
    }
    g_bReadyForDisplayChange = FALSE;
    ok(lResult == DISP_CHANGE_SUCCESSFUL, "ChangeDisplaySettingsExW returned %ld\n", lResult);

    /* The original value should be restored */
    ret = SystemParametersInfo(SPI_GETGRADIENTCAPTIONS, 0, &bGradientCaptions, 0);
    ok(ret, "SystemParametersInfo failed\n");
    ok(bGradientCaptions == TRUE, "SPI_GETGRADIENTCAPTIONS got unexpected value (%d instead of 1)\n", bGradientCaptions);

    CloseHandle(g_hSemDisplayChange);
}

static BOOL GetUserPrefMaskBytes(BYTE *pData, DWORD *pcbData)
{
    HKEY hKey;
    LONG lResult;
    DWORD dwType;

    lResult = RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_QUERY_VALUE, &hKey);
    if (lResult != ERROR_SUCCESS)
        return FALSE;
    lResult = RegQueryValueExW(hKey, L"UserPreferencesMask", NULL, &dwType, pData, pcbData);
    RegCloseKey(hKey);
    return (lResult == ERROR_SUCCESS && dwType == REG_BINARY);
}

static void SetUserPrefMaskBytes(const BYTE *pData, DWORD cbData)
{
    HKEY hKey;
    LONG lResult;

    lResult = RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_SET_VALUE, &hKey);
    ok(lResult == ERROR_SUCCESS, "RegOpenKeyExW failed: %ld\n", lResult);
    if (lResult != ERROR_SUCCESS)
        return;
    lResult = RegSetValueExW(hKey, L"UserPreferencesMask", 0, REG_BINARY, pData, cbData);
    ok(lResult == ERROR_SUCCESS, "RegSetValueExW failed: %ld\n", lResult);
    RegCloseKey(hKey);
}

static void Test_UserPrefBool(UINT uiGet, UINT uiSet, const char *pszName, UINT iByte, BYTE bBit)
{
    BOOL ret, bOrig, bValue, bRead;
    BYTE OrigMask[16], Mask[16];
    DWORD cbOrigMask = sizeof(OrigMask), cbMask;

    bOrig = 0xdeadbeef;
    ret = SystemParametersInfoW(uiGet, 0, &bOrig, 0);
    ok(ret, "%s: get failed\n", pszName);
    ok(bOrig == FALSE || bOrig == TRUE, "%s: got %d\n", pszName, bOrig);
    if (!ret || (bOrig != FALSE && bOrig != TRUE))
        return;
    if (!GetUserPrefMaskBytes(OrigMask, &cbOrigMask) || cbOrigMask <= iByte)
    {
        skip("%s: no usable UserPreferencesMask\n", pszName);
        return;
    }

    /* The new value is passed in pvParam */
    ret = SystemParametersInfoW(uiSet, 0, UlongToPtr(TRUE), 0);
    ok(ret, "%s: set TRUE failed\n", pszName);
    bValue = 0xdeadbeef;
    ret = SystemParametersInfoW(uiGet, 0, &bValue, 0);
    ok(ret, "%s: get failed\n", pszName);
    ok(bValue == TRUE, "%s: expected TRUE, got %d\n", pszName, bValue);

    ret = SystemParametersInfoW(uiSet, 0, UlongToPtr(FALSE), 0);
    ok(ret, "%s: set FALSE failed\n", pszName);
    bValue = 0xdeadbeef;
    ret = SystemParametersInfoW(uiGet, 0, &bValue, 0);
    ok(ret, "%s: get failed\n", pszName);
    ok(bValue == FALSE, "%s: expected FALSE, got %d\n", pszName, bValue);

    /* SPIF_UPDATEINIFILE stores the value as a bit of UserPreferencesMask */
    ret = SystemParametersInfoW(uiSet, 0, UlongToPtr(TRUE), SPIF_UPDATEINIFILE);
    ok(ret, "%s: set TRUE (ini) failed\n", pszName);
    ZeroMemory(Mask, sizeof(Mask));
    cbMask = sizeof(Mask);
    bRead = GetUserPrefMaskBytes(Mask, &cbMask);
    ok(bRead, "%s: UserPreferencesMask unreadable\n", pszName);
    if (bRead)
    {
        ok(cbMask > iByte && (Mask[iByte] & bBit) != 0,
           "%s: bit 0x%02x of byte %u not set (byte 0x%02x)\n", pszName, bBit, iByte, cbMask > iByte ? Mask[iByte] : 0);
    }

    ret = SystemParametersInfoW(uiSet, 0, UlongToPtr(FALSE), SPIF_UPDATEINIFILE);
    ok(ret, "%s: set FALSE (ini) failed\n", pszName);
    ZeroMemory(Mask, sizeof(Mask));
    cbMask = sizeof(Mask);
    bRead = GetUserPrefMaskBytes(Mask, &cbMask);
    ok(bRead, "%s: UserPreferencesMask unreadable\n", pszName);
    if (bRead)
    {
        ok(cbMask > iByte && (Mask[iByte] & bBit) == 0,
           "%s: bit 0x%02x of byte %u still set (byte 0x%02x)\n", pszName, bBit, iByte, cbMask > iByte ? Mask[iByte] : 0);
    }

    /* Restore */
    ret = SystemParametersInfoW(uiSet, 0, UlongToPtr(bOrig), 0);
    ok(ret, "%s: restore failed\n", pszName);
    SetUserPrefMaskBytes(OrigMask, cbOrigMask);
}

#ifndef SPI_GETWHEELSCROLLCHARS
#define SPI_GETWHEELSCROLLCHARS 0x006C
#define SPI_SETWHEELSCROLLCHARS 0x006D
#endif

/* Firefox only doubles the wheel speed when both the lines and the characters are the default of 3 */
static void Test_WheelScroll(void)
{
    UINT lines = 0xAAAA, chars = 0xAAAA, saved, expected = 3;
    BOOL ret;
    HKEY hKey;
    WCHAR szValue[16];
    DWORD cbValue = sizeof(szValue), dwType;

    ret = SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    ok(ret, "SPI_GETWHEELSCROLLLINES failed, error %lu\n", GetLastError());
    ok(lines != 0xAAAA, "SPI_GETWHEELSCROLLLINES did not write\n");

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, L"WheelScrollChars", NULL, &dwType, (LPBYTE)szValue, &cbValue) == ERROR_SUCCESS &&
            dwType == REG_SZ)
            expected = _wtoi(szValue);
        RegCloseKey(hKey);
    }

    SetLastError(0xdeadbeef);
    ret = SystemParametersInfoW(SPI_GETWHEELSCROLLCHARS, 0, &chars, 0);
    ok(ret, "SPI_GETWHEELSCROLLCHARS failed, error %lu\n", GetLastError());
    ok(chars == expected, "SPI_GETWHEELSCROLLCHARS: got %u, expected %u\n", chars, expected);
    if (!ret)
        return;

    saved = chars;
    ret = SystemParametersInfoW(SPI_SETWHEELSCROLLCHARS, 5, NULL, 0);
    ok(ret, "SPI_SETWHEELSCROLLCHARS failed, error %lu\n", GetLastError());
    chars = 0;
    ret = SystemParametersInfoW(SPI_GETWHEELSCROLLCHARS, 0, &chars, 0);
    ok(ret && chars == 5, "SPI_GETWHEELSCROLLCHARS after the set: %d, %u\n", ret, chars);
    ret = SystemParametersInfoW(SPI_SETWHEELSCROLLCHARS, saved, NULL, 0);
    ok(ret, "restoring SPI_SETWHEELSCROLLCHARS failed, error %lu\n", GetLastError());
}

/* SPI_GETFOREGROUNDLOCKTIMEOUT is the REG_DWORD Control Panel\Desktop\ForegroundLockTimeout, default 200000 */
static void Test_ForegroundLockTimeout(void)
{
    DWORD value = 0xAAAAAAAA, saved, expected = 200000, dwType, cbValue;
    DWORD regValue;
    BOOL ret;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        cbValue = sizeof(regValue);
        if (RegQueryValueExW(hKey, L"ForegroundLockTimeout", NULL, &dwType, (LPBYTE)&regValue, &cbValue) == ERROR_SUCCESS &&
            dwType == REG_DWORD)
            expected = regValue;
        RegCloseKey(hKey);
    }

    SetLastError(0xdeadbeef);
    ret = SystemParametersInfoW(SPI_GETFOREGROUNDLOCKTIMEOUT, 0, &value, 0);
    ok(ret, "SPI_GETFOREGROUNDLOCKTIMEOUT failed, error %lu\n", GetLastError());
    ok(value == expected, "SPI_GETFOREGROUNDLOCKTIMEOUT: got %lu, expected %lu\n", value, expected);
    if (!ret)
        return;

    /* The new value is passed in pvParam, not uiParam. Windows refuses this from a
     * non-interactive window station (ERROR_REQUIRES_INTERACTIVE_WINDOWSTATION). */
    saved = value;
    SetLastError(0xdeadbeef);
    ret = SystemParametersInfoW(SPI_SETFOREGROUNDLOCKTIMEOUT, 0, UlongToPtr(150000), 0);
    if (!ret)
    {
        skip("SPI_SETFOREGROUNDLOCKTIMEOUT failed, error %lu\n", GetLastError());
        return;
    }
    value = 0;
    ret = SystemParametersInfoW(SPI_GETFOREGROUNDLOCKTIMEOUT, 0, &value, 0);
    ok(ret && value == 150000, "SPI_GETFOREGROUNDLOCKTIMEOUT after the set: %d, %lu\n", ret, value);

    ret = SystemParametersInfoW(SPI_SETFOREGROUNDLOCKTIMEOUT, 0, UlongToPtr(saved), 0);
    ok(ret, "restoring SPI_SETFOREGROUNDLOCKTIMEOUT failed, error %lu\n", GetLastError());
}

static void Test_MouseSonarVanish(void)
{
    Test_UserPrefBool(SPI_GETMOUSESONAR, SPI_SETMOUSESONAR, "MOUSESONAR", 1, 0x40);
    Test_UserPrefBool(SPI_GETMOUSEVANISH, SPI_SETMOUSEVANISH, "MOUSEVANISH", 2, 0x01);
}

/* The windows for the tests of the layout, on a desktop of their own: the call lays out all windows of the caller's desktop */
enum { LAYOUT_SIZABLE, LAYOUT_DIALOG, LAYOUT_TOOL, LAYOUT_PLAIN, LAYOUT_CHILD, LAYOUT_SIZABLE_CHILD, LAYOUT_SIZABLE_PLAIN, LAYOUT_WINDOWS };

static const struct
{
    const char *Name;
    DWORD Style, ExStyle;
    int Parent;
} g_Layout[LAYOUT_WINDOWS] =
{
    { "sizable window", WS_OVERLAPPEDWINDOW, 0, -1 },
    { "dialog frame", WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, -1 },
    { "tool window", WS_POPUP | WS_CAPTION | WS_SYSMENU, WS_EX_TOOLWINDOW, -1 },
    { "window without a frame", WS_POPUP, 0, -1 },
    { "child with a caption", WS_CHILD | WS_CAPTION, 0, LAYOUT_SIZABLE },
    { "sizable child", WS_CHILD | WS_CAPTION | WS_THICKFRAME, 0, LAYOUT_SIZABLE },
    { "sizable window without a caption", WS_POPUP | WS_THICKFRAME, 0, -1 },
};

typedef struct _LAYOUT_STATE
{
    RECT Window; /* On the screen, for a child in the client area of the parent */
    RECT Client; /* On the screen */
} LAYOUT_STATE;

static void ReadLayout(HWND *Windows, LAYOUT_STATE *State)
{
    int i;

    for (i = 0; i < LAYOUT_WINDOWS; i++)
    {
        GetWindowRect(Windows[i], &State[i].Window);
        if (g_Layout[i].Parent >= 0)
            MapWindowPoints(NULL, Windows[g_Layout[i].Parent], (POINT*)&State[i].Window, 2);
        GetClientRect(Windows[i], &State[i].Client);
        MapWindowPoints(Windows[i], NULL, (POINT*)&State[i].Client, 2);
    }
}

#define ok_layout(i, Now, Before, Left, Top, Right, Bottom) \
    ok((Now)[i].Window.left == (Before)[i].Window.left + (Left) && (Now)[i].Window.top == (Before)[i].Window.top + (Top) && \
       (Now)[i].Window.right == (Before)[i].Window.right + (Right) && (Now)[i].Window.bottom == (Before)[i].Window.bottom + (Bottom), \
       "%s: %s, expected %s with %d,%d,%d,%d more\n", g_Layout[i].Name, wine_dbgstr_rect(&(Now)[i].Window), \
       wine_dbgstr_rect(&(Before)[i].Window), Left, Top, Right, Bottom)

#define ok_client_size(i, Now, Before) \
    ok((Now)[i].Client.right - (Now)[i].Client.left == (Before)[i].Client.right - (Before)[i].Client.left && \
       (Now)[i].Client.bottom - (Now)[i].Client.top == (Before)[i].Client.bottom - (Before)[i].Client.top, \
       "%s: client area %s, before %s\n", g_Layout[i].Name, wine_dbgstr_rect(&(Now)[i].Client), wine_dbgstr_rect(&(Before)[i].Client))

/* A minimized window: the messages of a layout it got since the last call of CheckMinimized */
static HWND g_hwndMinimized;
static WNDPROC g_pfnMinimized;
static int g_cChanging, g_cCalcSize, g_cChanged, g_cNcPaint;

static LRESULT CALLBACK MinimizedProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_WINDOWPOSCHANGING)
        g_cChanging++;
    else if (uMsg == WM_NCCALCSIZE)
        g_cCalcSize++;
    else if (uMsg == WM_WINDOWPOSCHANGED)
        g_cChanged++;
    else if (uMsg == WM_NCPAINT)
        g_cNcPaint++;
    return CallWindowProcW(g_pfnMinimized, hwnd, uMsg, wParam, lParam);
}

static void CheckMinimized(int line, BOOL bLaidOut)
{
    MSG msg;
    int i;

    /* The non-client paint need not be there before the messages are read */
    for (i = 0; i < 100 && PeekMessageW(&msg, g_hwndMinimized, 0, 0, PM_REMOVE); i++)
        DispatchMessageW(&msg);

    ok_(__FILE__, line)(IsIconic(g_hwndMinimized), "the window is not minimized\n");
    ok_(__FILE__, line)(!g_cChanging == !bLaidOut && !g_cCalcSize == !bLaidOut && !g_cChanged == !bLaidOut,
                        "minimized window: %d WM_WINDOWPOSCHANGING, %d WM_NCCALCSIZE, %d WM_WINDOWPOSCHANGED\n",
                        g_cChanging, g_cCalcSize, g_cChanged);
    ok_(__FILE__, line)(g_cNcPaint != 0, "minimized window: no WM_NCPAINT\n");
    g_cChanging = g_cCalcSize = g_cChanged = g_cNcPaint = 0;
}

static void Test_LayoutGrows(HWND *Windows, const NONCLIENTMETRICSW *Original)
{
    LAYOUT_STATE Start[LAYOUT_WINDOWS], Caption[LAYOUT_WINDOWS], Border[LAYOUT_WINDOWS], End[LAYOUT_WINDOWS];
    NONCLIENTMETRICSW Metrics = *Original;
    int i;

    ReadLayout(Windows, Start);
    g_cChanging = g_cCalcSize = g_cChanged = g_cNcPaint = 0;

    /* The client area keeps its size, the window grows by the caption: also one with a small caption, which stays as it is */
    Metrics.iCaptionHeight += 6;
    ok(SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0), "error %lu\n", GetLastError());
    CheckMinimized(__LINE__, TRUE);
    ReadLayout(Windows, Caption);
    for (i = 0; i < LAYOUT_WINDOWS; i++)
    {
        BOOL bCaption = (g_Layout[i].Style & WS_CAPTION) == WS_CAPTION;

        ok_layout(i, Caption, Start, 0, 0, 0, bCaption ? 6 : 0);
        if (i != LAYOUT_TOOL)
            ok_client_size(i, Caption, Start);
    }
    ok_int(Caption[LAYOUT_SIZABLE].Client.top, Start[LAYOUT_SIZABLE].Client.top + 6);
    ok_int(Caption[LAYOUT_DIALOG].Client.top, Start[LAYOUT_DIALOG].Client.top + 6);
    ok_int(Caption[LAYOUT_TOOL].Client.top, Start[LAYOUT_TOOL].Client.top);

    /* Nothing changes: a minimized window is left out */
    ok(SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0), "error %lu\n", GetLastError());
    CheckMinimized(__LINE__, FALSE);

    /* A sizable window grows around its client area */
    Metrics.iBorderWidth += 2;
    ok(SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0), "error %lu\n", GetLastError());
    /* A change of the border alone leaves a minimized window out */
    CheckMinimized(__LINE__, FALSE);
    ReadLayout(Windows, Border);
    ok_layout(LAYOUT_SIZABLE, Border, Caption, -2, -2, 2, 2);
    ok(EqualRect(&Border[LAYOUT_SIZABLE].Client, &Caption[LAYOUT_SIZABLE].Client), "client area %s, before %s\n",
       wine_dbgstr_rect(&Border[LAYOUT_SIZABLE].Client), wine_dbgstr_rect(&Caption[LAYOUT_SIZABLE].Client));
    ok_layout(LAYOUT_DIALOG, Border, Caption, 0, 0, 0, 0);
    ok_layout(LAYOUT_TOOL, Border, Caption, 0, 0, 0, 0);
    ok_layout(LAYOUT_PLAIN, Border, Caption, 0, 0, 0, 0);
    ok_layout(LAYOUT_CHILD, Border, Caption, 0, 0, 0, 0);

    /* These two were not measured on Windows. The children are wider than the smallest width of a sizable window */
    if (is_reactos())
    {
        ok_layout(LAYOUT_SIZABLE_CHILD, Border, Caption, 0, 0, 0, 0);
        ok_layout(LAYOUT_SIZABLE_PLAIN, Border, Caption, 0, 0, 0, 0);
    }

    Metrics = *Original;
    ok(SystemParametersInfoW(SPI_SETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0), "error %lu\n", GetLastError());
    CheckMinimized(__LINE__, TRUE);
    ReadLayout(Windows, End);
    for (i = 0; i < LAYOUT_WINDOWS; i++)
    {
        ok_layout(i, End, Start, 0, 0, 0, 0);
        ok_client_size(i, End, Start);
    }
}

static DWORD WINAPI LayoutThread(LPVOID Parameter)
{
    HDESK hInput = OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP), hDesktop;
    HWND Windows[LAYOUT_WINDOWS];
    NONCLIENTMETRICSW Metrics;
    int i;

    hDesktop = CreateDesktopW(L"SysParamsLayout", NULL, NULL, 0, GENERIC_ALL, NULL);
    ok(hInput != NULL && hDesktop != NULL, "error %lu\n", GetLastError());
    if (!hInput || !hDesktop || !SetThreadDesktop(hDesktop) || !SwitchDesktop(hDesktop))
    {
        skip("No desktop for the windows\n");
        goto Cleanup;
    }

    for (i = 0; i < LAYOUT_WINDOWS; i++)
    {
        BOOL bChild = g_Layout[i].Parent >= 0;

        Windows[i] = CreateWindowExW(g_Layout[i].ExStyle, L"STATIC", L"layout", g_Layout[i].Style | WS_VISIBLE,
                                     bChild ? 10 + 160 * (i - LAYOUT_CHILD) : 40 + 20 * i, bChild ? 10 : 50 + 20 * i,
                                     bChild ? 150 : 340, bChild ? 80 : 200,
                                     bChild ? Windows[g_Layout[i].Parent] : NULL, NULL, NULL, NULL);
        ok(Windows[i] != NULL, "%s: error %lu\n", g_Layout[i].Name, GetLastError());
    }

    g_hwndMinimized = CreateWindowExW(0, L"STATIC", L"minimized", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 60, 60, 340, 200,
                                      NULL, NULL, NULL, NULL);
    ok(g_hwndMinimized != NULL, "error %lu\n", GetLastError());
    ShowWindow(g_hwndMinimized, SW_SHOWMINNOACTIVE);
    g_pfnMinimized = (WNDPROC)SetWindowLongPtrW(g_hwndMinimized, GWLP_WNDPROC, (LONG_PTR)MinimizedProc);

    Metrics.cbSize = sizeof(Metrics);
    ok(SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0), "error %lu\n", GetLastError());
    Test_LayoutGrows(Windows, &Metrics);
    DestroyWindow(g_hwndMinimized);

    for (i = LAYOUT_WINDOWS - 1; i >= 0; i--)
        DestroyWindow(Windows[i]);

    SwitchDesktop(hInput);

Cleanup:
    /* The desktop goes with the thread */
    if (hDesktop) CloseDesktop(hDesktop);
    if (hInput) CloseDesktop(hInput);
    return 0;
}

static void Test_NonClientLayout(void)
{
    HANDLE hThread = CreateThread(NULL, 0, LayoutThread, NULL, 0, NULL);

    ok(hThread != NULL, "error %lu\n", GetLastError());
    ok(WaitForSingleObject(hThread, 60000) == WAIT_OBJECT_0, "The thread did not end\n");
    CloseHandle(hThread);
}

START_TEST(SystemParametersInfo)
{
    RegisterSimpleClass(SysParamsTestProc, L"sysparamstest");
    hWnd1 = CreateWindowW(L"sysparamstest", L"sysparamstest", WS_OVERLAPPEDWINDOW,
                        20, 20, 300, 300, NULL, NULL, 0, NULL);

    hWnd2 = CreateWindowW(L"sysparamstest", L"sysparamstest", WS_OVERLAPPEDWINDOW,
                         200, 200, 300, 300, NULL, NULL, 0, NULL);

    Test_NonClientMetrics();
    Test_NonClientLayout();
    Test_MouseSpeed();
    Test_GradientCaptions();
    Test_MouseSonarVanish();
    Test_WheelScroll();
    Test_ForegroundLockTimeout();

    DestroyWindow(hWnd1);
    DestroyWindow(hWnd2);
    UnregisterClassW(L"sysparamstest", 0);
}
