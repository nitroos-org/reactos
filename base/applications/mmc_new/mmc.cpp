/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Entrypoint of the application
 * COPYRIGHT:   Copyright 2006-2007 Thomas Weidenmueller
 *              Copyright 2017-2020 Mark Jansen (mark.jansen@reactos.org)
 */

#include "precomp.h"


class CMMCModule : public CAtlExeModuleT<CMMCModule>
{
public:
    CMainWnd m_MainWnd;
    HACCEL m_hAccel;

    HRESULT PreMessageLoop(int nShowCmd)
    {
        HRESULT hr = RegisterClassObjects(CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE);
        if (FAILED_UNEXPECTEDLY(hr))
            return hr;

        m_hAccel = LoadAcceleratorsW(_AtlBaseModule.GetModuleInstance(), MAKEINTRESOURCEW(IDA_MMC));
        if (!m_hAccel)
        {
            DPRINT1("ERROR: Failed to load accelerators\n");
            return E_FAIL;
        }

        WNDPROC ret = NULL;
        if (!CConsoleWnd::GetWndClassInfo().Register(&ret))
        {
            DPRINT1("ERROR: Failed to register CConsoleWnd class\n");
            return E_FAIL;
        }

        if (!CActionWnd::GetWndClassInfo().Register(&ret))
        {
            DPRINT1("ERROR: Failed to register CActionWnd class\n");
            return E_FAIL;
        }

        /* mmc [file] [/a] */
        MMC_START_PARAMS Start = { NULL, FALSE };
        int argc = 0;
        PWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv)
        {
            for (int i = 1; i < argc; i++)
            {
                if (_wcsicmp(argv[i], L"/a") == 0)
                    Start.bAuthorMode = TRUE;
                else if (argv[i][0] != L'/' && Start.pszFileName == NULL)
                    Start.pszFileName = argv[i];
            }
        }

        BOOL bCreated = m_MainWnd.Create(NULL, NULL, L"",
                                         WS_OVERLAPPEDWINDOW | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, WS_EX_WINDOWEDGE,
                                         0U, (LPVOID)&Start) != NULL;
        if (argv)
            LocalFree(argv);

        if (!bCreated)
        {
            DPRINT1("ERROR: Failed to create m_MainWnd\n");
            return E_FAIL;
        }

        m_MainWnd.ShowWindow(nShowCmd);
        return S_OK;
    }


    void RunMessageLoop()
    {
        MSG msg;
        BOOL bRet;
        while ((bRet = GetMessageW(&msg, NULL, 0, 0)) != 0)
        {
            if (bRet == -1)
            {
                DPRINT1("ERROR: GetMessage\n");
                break;
            }
            if (!TranslateMDISysAccel(m_MainWnd.m_MDIClient, &msg) &&
                !TranslateAcceleratorW(m_MainWnd, m_hAccel, &msg))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

    // We want apartment threading.
    // The default UninitializeCom works fine, so we do not need to implement that
    static HRESULT InitializeCom()
    {
        return ::CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    }
};

static CMMCModule g_AtlModule;

int WINAPI
wWinMain(HINSTANCE /*hInstance*/,
          HINSTANCE /*hPrevInstance*/,
          LPWSTR /*lpCmdLine*/,
          int nCmdShow)
{
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES | ICC_COOL_CLASSES };

    if (!InitCommonControlsEx(&icc))
    {
        DPRINT1("ERROR: InitCommonControlsEx\n");
    }

    return g_AtlModule.WinMain(nCmdShow);
}
