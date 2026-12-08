/*
 * PROJECT:   ReactOS api tests
 * LICENSE:   GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:   Test the worker thread of the auto-completion object against the end of its window
 * COPYRIGHT: Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#define _UNICODE
#define UNICODE
#include <apitest.h>
#include <shlobj.h>
#include <atlbase.h>
#include <shlwapi.h>
#include <shellutils.h>

static HANDLE s_hEntered, s_hGo, s_hLeft;
static LONG s_cRefsAtNextEnd;

// An enumerator whose first Next waits until the test lets it go
class CSlowEnumString : public IEnumString
{
public:
    CSlowEnumString() : m_cRefs(1), m_nIndex(0), m_bWaited(FALSE)
    {
    }

    STDMETHODIMP QueryInterface(REFIID iid, VOID **ppv) override
    {
        if (iid == IID_IUnknown || iid == IID_IEnumString)
        {
            AddRef();
            *ppv = static_cast<IEnumString *>(this);
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override
    {
        return InterlockedIncrement(&m_cRefs);
    }
    STDMETHODIMP_(ULONG) Release() override
    {
        LONG cRefs = InterlockedDecrement(&m_cRefs);
        if (cRefs == 0)
            delete this;
        return cRefs;
    }
    LONG GetRefs()
    {
        return InterlockedCompareExchange(&m_cRefs, 0, 0);
    }

    STDMETHODIMP Next(ULONG celt, LPWSTR *rgelt, ULONG *pceltFetched) override
    {
        if (!rgelt || !pceltFetched)
            return E_INVALIDARG;
        *rgelt = NULL;
        *pceltFetched = 0;

        if (!m_bWaited)
        {
            m_bWaited = TRUE;
            SetEvent(s_hEntered);
            WaitForSingleObject(s_hGo, 10000);
            InterlockedExchange(&s_cRefsAtNextEnd, GetRefs());
            SetEvent(s_hLeft);
        }

        if (m_nIndex >= 3)
            return S_FALSE;
        ++m_nIndex;
        HRESULT hr = SHStrDupW(L"abc", rgelt);
        if (FAILED(hr))
            return hr;
        *pceltFetched = 1;
        return S_OK;
    }
    STDMETHODIMP Skip(ULONG celt) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP Reset() override
    {
        m_nIndex = 0;
        return S_OK;
    }
    STDMETHODIMP Clone(IEnumString **ppenum) override
    {
        return E_NOTIMPL;
    }

protected:
    virtual ~CSlowEnumString()
    {
    }

    LONG m_cRefs;
    UINT m_nIndex;
    BOOL m_bWaited;
};

static void PumpMessages(DWORD dwMilliseconds)
{
    DWORD dwStart = GetTickCount();
    MSG msg;
    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    } while (GetTickCount() - dwStart < dwMilliseconds);
}

// The edit control (and with it the drop-down window) goes away while the worker
// thread is inside IEnumString::Next: the object must stay alive, with its
// enumerator, until the thread is done with it.
static void TestDestroyWhileListing(void)
{
    HWND hwndEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", NULL, WS_POPUPWINDOW | WS_BORDER,
                                    0, 0, 200, 30, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwndEdit != NULL, "hwndEdit was NULL\n");
    if (!hwndEdit)
        return;
    ShowWindow(hwndEdit, SW_SHOWNORMAL);
    PumpMessages(50);

    CSlowEnumString *pEnum = new CSlowEnumString();

    IAutoComplete2 *pAC = NULL;
    HRESULT hr = CoCreateInstance(CLSID_AutoComplete, NULL, CLSCTX_INPROC_SERVER,
                                  IID_IAutoComplete2, (VOID **)&pAC);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
    {
        pEnum->Release();
        DestroyWindow(hwndEdit);
        return;
    }
    ok_hr(pAC->SetOptions(ACO_AUTOSUGGEST), S_OK);
    ok_hr(pAC->Init(hwndEdit, static_cast<IEnumString *>(pEnum), NULL, NULL), S_OK);

    SetFocus(hwndEdit);
    PostMessageW(hwndEdit, WM_CHAR, L'a', 0);
    PumpMessages(50);

    DWORD dwWait = WaitForSingleObject(s_hEntered, 5000);
    ok(dwWait == WAIT_OBJECT_0, "The worker thread did not call Next (%lu)\n", dwWait);
    if (dwWait != WAIT_OBJECT_0)
    {
        SetEvent(s_hGo);
        pAC->Release();
        DestroyWindow(hwndEdit);
        PumpMessages(200);
        pEnum->Release();
        return;
    }

    // the worker thread waits in Next: drop every other reference to the object
    pAC->Release();
    DestroyWindow(hwndEdit);
    PumpMessages(300);

    // the object and its reference to the enumerator must still be there
    SetEvent(s_hGo);
    dwWait = WaitForSingleObject(s_hLeft, 5000);
    ok(dwWait == WAIT_OBJECT_0, "Next did not return (%lu)\n", dwWait);
    ok(s_cRefsAtNextEnd >= 2, "The enumerator was released while Next ran (references %ld)\n", s_cRefsAtNextEnd);

    // once the thread is done, the object goes and releases the enumerator
    LONG cRefs = 0;
    for (INT i = 0; i < 100; ++i)
    {
        PumpMessages(50);
        cRefs = pEnum->GetRefs();
        if (cRefs == 1)
            break;
    }
    ok_long(cRefs, 1);
    pEnum->Release();
}

START_TEST(AutoCompleteThread)
{
    CCoInit init;
    ok_hr(init.hr, S_OK);
    if (FAILED(init.hr))
    {
        skip("CoInitialize failed\n");
        return;
    }

    s_hEntered = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_hGo = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_hLeft = CreateEventW(NULL, TRUE, FALSE, NULL);

    TestDestroyWhileListing();

    CloseHandle(s_hEntered);
    CloseHandle(s_hGo);
    CloseHandle(s_hLeft);
}
