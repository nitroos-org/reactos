/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetRootElement after a window with child windows was destroyed in the process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>
#include <initguid.h>
#include <uiautomation.h>

START_TEST(UiaRootAfterDestroy)
{
    IUIAutomation *ui = NULL;
    IUIAutomationElement *root = NULL;
    HWND parent, kid;
    HRESULT hr;
    int i;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&ui);
    ok(hr == S_OK, "CoCreateInstance %#lx\n", hr);
    if (FAILED(hr))
        goto done;

    hr = IUIAutomation_GetRootElement(ui, &root);
    ok(hr == S_OK && root, "GetRootElement before: %#lx\n", hr);
    if (root) IUIAutomationElement_Release(root);
    root = NULL;

    SetLastError(NOERROR);
    SendMessageW(GetDesktopWindow(), WM_GETOBJECT, 0, UiaRootObjectId);
    trace("last error after WM_GETOBJECT to the desktop, no window destroyed yet: %lu\n", GetLastError());

    for (i = 0; i < 3; i++)
    {
        parent = CreateWindowA("STATIC", "p", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 200, NULL, NULL, NULL, NULL);
        kid = CreateWindowA("STATIC", "k", WS_CHILD | WS_VISIBLE, 0, 0, 50, 50, parent, NULL, NULL, NULL);
        ok(parent && kid, "windows\n");
        DestroyWindow(parent);

        hr = IUIAutomation_GetRootElement(ui, &root);
        ok(hr == S_OK && root, "GetRootElement after destroy %d: %#lx\n", i, hr);
        if (root) IUIAutomationElement_Release(root);
        root = NULL;
    }
    SetLastError(NOERROR);
    SendMessageW(GetDesktopWindow(), WM_GETOBJECT, 0, UiaRootObjectId);
    trace("last error after WM_GETOBJECT to the desktop, after the loop: %lu\n", GetLastError());
    IUIAutomation_Release(ui);
done:
    CoUninitialize();
}
