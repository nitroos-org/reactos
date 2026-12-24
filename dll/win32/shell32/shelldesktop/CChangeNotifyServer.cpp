/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Shell change notification
 * COPYRIGHT:   Copyright 2020 Katayama Hirofumi MZ (katayama.hirofumi.mz@gmail.com)
 */
#include "shelldesktop.h"
#include "shlwapi_undoc.h"
#include "CDirectoryWatcher.h"
#include "ChangeNotifyBlocks.h"
#include <ntsecapi.h>   // for RtlGenRandom
#include <assert.h>      // for assert

WINE_DEFAULT_DEBUG_CHANNEL(shcn);

//////////////////////////////////////////////////////////////////////////////

// notification target item
struct CWatchItem
{
    UINT nRegID;        // The registration ID.
    DWORD dwCookieLo, dwCookieHi; // The cookie of the registration (see OnRegister).
    DWORD dwUserPID;    // The user PID; that is the process ID of the target window.
    LPREGENTRY pRegEntry;   // The registration entry.
    HWND hwndBroker;    // Client broker window (if any).
    CDirectoryWatcher *pDirWatch; // for filesystem notification
};

//////////////////////////////////////////////////////////////////////////////
// CChangeNotifyServer
//
// CChangeNotifyServer implements a window that handles all shell change notifications.
// It runs in the context of explorer and specifically in the thread of the shell desktop.
// Shell change notification api exported from shell32 forwards all their calls
// to this window where all processing takes place.

class CChangeNotifyServer :
    public CWindowImpl<CChangeNotifyServer, CWindow, CWorkerTraits>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IOleWindow
{
public:
    CChangeNotifyServer();
    virtual ~CChangeNotifyServer();
    HRESULT Initialize();

    // *** IOleWindow methods ***
    STDMETHOD(GetWindow)(HWND *lphwnd) override;
    STDMETHOD(ContextSensitiveHelp)(BOOL fEnterMode) override;

    // Message handlers
    LRESULT OnRegister(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnUnRegister(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnDeliverNotification(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnSuspendResume(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);
    LRESULT OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled);

    DECLARE_NOT_AGGREGATABLE(CChangeNotifyServer)

    DECLARE_PROTECT_FINAL_CONSTRUCT()
    BEGIN_COM_MAP(CChangeNotifyServer)
        COM_INTERFACE_ENTRY_IID(IID_IOleWindow, IOleWindow)
    END_COM_MAP()

    DECLARE_WND_CLASS_EX(L"WorkerW", 0, 0)

    BEGIN_MSG_MAP(CChangeNotifyServer)
        MESSAGE_HANDLER(CN_REGISTER, OnRegister)
        MESSAGE_HANDLER(CN_UNREGISTER, OnUnRegister)
        MESSAGE_HANDLER(CN_DELIVER_NOTIFICATION, OnDeliverNotification)
        MESSAGE_HANDLER(CN_SUSPEND_RESUME, OnSuspendResume)
        MESSAGE_HANDLER(WM_DESTROY, OnDestroy);
    END_MSG_MAP()

private:
    UINT m_nNextRegID;
    CSimpleArray<CWatchItem*> m_items;

    BOOL AddItem(CWatchItem *pItem);
    BOOL RemoveItemsByRegID(UINT nRegID, DWORD dwCookieLo, DWORD dwCookieHi);
    BOOL HasRegistration(UINT nRegID, DWORD dwUserPID, DWORD dwCookieLo, DWORD dwCookieHi);
    void DestroyItem(CWatchItem *pItem, HWND *phwndBroker);
    void DestroyAllItems();

    UINT GetNextRegID();
    BOOL DeliverNotification(HANDLE hTicket, DWORD dwOwnerPID);
    BOOL ShouldNotify(LPDELITICKET pTicket, LPREGENTRY pRegEntry);
};

CChangeNotifyServer::CChangeNotifyServer()
    : m_nNextRegID(INVALID_REG_ID)
{
}

CChangeNotifyServer::~CChangeNotifyServer()
{
}

BOOL CChangeNotifyServer::AddItem(CWatchItem *pItem)
{
    // find the empty room
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i] == NULL)
        {
            // found the room, populate it
            m_items[i] = pItem;
            return TRUE;
        }
    }

    // no empty room found
    m_items.Add(pItem);
    return TRUE;
}

void CChangeNotifyServer::DestroyItem(CWatchItem *pItem, HWND *phwndBroker)
{
    assert(pItem);

    // destroy broker if any and if first time
    HWND hwndBroker = pItem->hwndBroker;
    pItem->hwndBroker = NULL;
    if (hwndBroker && hwndBroker != *phwndBroker)
    {
        ::DestroyWindow(hwndBroker);
        *phwndBroker = hwndBroker;
    }

    // request termination of pDirWatch if any
    CDirectoryWatcher *pDirWatch = pItem->pDirWatch;
    pItem->pDirWatch = NULL;
    if (pDirWatch)
        pDirWatch->RequestTermination();

    // free
    SHFree(pItem->pRegEntry);
    delete pItem;
}

void CChangeNotifyServer::DestroyAllItems()
{
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i])
        {
            HWND hwndBroker = NULL;
            DestroyItem(m_items[i], &hwndBroker);
            m_items[i] = NULL;
        }
    }
    m_items.RemoveAll();
}

// Removes the entries of the registration nRegID, if the cookie is the one of the registration.
BOOL CChangeNotifyServer::RemoveItemsByRegID(UINT nRegID, DWORD dwCookieLo, DWORD dwCookieHi)
{
    BOOL bFound = FALSE;
    HWND hwndBroker = NULL;
    assert(nRegID != INVALID_REG_ID);
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i] && m_items[i]->nRegID == nRegID &&
            m_items[i]->dwCookieLo == dwCookieLo && m_items[i]->dwCookieHi == dwCookieHi)
        {
            bFound = TRUE;
            DestroyItem(m_items[i], &hwndBroker);
            m_items[i] = NULL;
        }
    }
    return bFound;
}

// Is there a registration of the process dwUserPID with this ID and this cookie?
BOOL CChangeNotifyServer::HasRegistration(UINT nRegID, DWORD dwUserPID, DWORD dwCookieLo, DWORD dwCookieHi)
{
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i] && m_items[i]->nRegID == nRegID && m_items[i]->dwUserPID == dwUserPID &&
            m_items[i]->dwCookieLo == dwCookieLo && m_items[i]->dwCookieHi == dwCookieHi)
            return TRUE;
    }
    return FALSE;
}

// Is the path on a disc whose content cannot change (a CD or DVD, or a mounted disc image, read-only)?
static BOOL
IsOnReadOnlyDisc(LPCWSTR pszPath)
{
    if (PathGetDriveNumberW(pszPath) < 0)
        return FALSE;

    WCHAR szRoot[4] = { pszPath[0], L':', L'\\', UNICODE_NULL };
    if (GetDriveTypeW(szRoot) != DRIVE_CDROM)
        return FALSE;

    DWORD dwFlags = 0;
    return GetVolumeInformationW(szRoot, NULL, 0, NULL, NULL, &dwFlags, NULL, 0) &&
           (dwFlags & FILE_READ_ONLY_VOLUME);
}

// Is the registration record (a copy of cb bytes) consistent: the size it states within the block, the item id list
// (if any) inside the record and ended there?
static BOOL
IsRegEntryValid(const REGENTRY *pRegEntry, DWORD cb)
{
    if (pRegEntry->dwMagic != REGENTRY_MAGIC)
        return FALSE;
    if (pRegEntry->cbSize < sizeof(REGENTRY) || pRegEntry->cbSize > cb)
        return FALSE;
    if (pRegEntry->ibPidl == 0)
        return TRUE;
    return pRegEntry->ibPidl >= sizeof(REGENTRY) &&
           IsIdListInside((const BYTE *)pRegEntry, pRegEntry->cbSize, pRegEntry->ibPidl);
}

// The broker window of a registration is destroyed when the registration ends. It is the worker window that the registering
// process made (the class of SHCreateDefaultWorkerWindow), in the process of the target window, and not the window of this server.
static BOOL
IsBrokerWindowUsable(HWND hwndBroker, DWORD dwUserPID, HWND hwndServer)
{
    DWORD dwBrokerPID = 0;
    WCHAR szClass[16];

    if (hwndBroker == hwndServer || !GetWindowThreadProcessId(hwndBroker, &dwBrokerPID) || dwBrokerPID != dwUserPID)
        return FALSE;
    return GetClassNameW(hwndBroker, szClass, _countof(szClass)) && lstrcmpW(szClass, L"WorkerA") == 0;
}

// create a CDirectoryWatcher from a REGENTRY
static CDirectoryWatcher *
CreateDirectoryWatcherFromRegEntry(LPREGENTRY pRegEntry)
{
    if (pRegEntry->ibPidl == 0)
        return NULL;

    // get the path
    WCHAR szPath[MAX_PATH];
    LPITEMIDLIST pidl = (LPITEMIDLIST)((LPBYTE)pRegEntry + pRegEntry->ibPidl);
    if (!SHGetPathFromIDListW(pidl, szPath) || !PathIsDirectoryW(szPath))
        return NULL;

    // Nothing on a read-only disc changes while it is in the drive (the media events say when it is replaced).
    // A watch would keep a handle open on the disc, and the disc could not be ejected with its folder open.
    if (IsOnReadOnlyDisc(szPath))
        return NULL;

    // create a CDirectoryWatcher
    CDirectoryWatcher *pDirectoryWatcher =
        CDirectoryWatcher::Create((HWND)LongToHandle(pRegEntry->lWnd), szPath, pRegEntry->fRecursive);
    if (pDirectoryWatcher == NULL)
        return NULL;

    return pDirectoryWatcher;
}

// Message CN_REGISTER: Register the registration entry.
//   wParam: The handle of registration entry.
//   lParam: The owner PID of registration entry.
//   return: TRUE if successful.
LRESULT CChangeNotifyServer::OnRegister(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    TRACE("OnRegister(%p, %u, %p, %p)\n", m_hWnd, uMsg, wParam, lParam);

    // The registering process puts the record in a shared block that it hands over to this process: its owner is us.
    // Another owner would make this process take the handle out of another process.
    HANDLE hRegEntry = (HANDLE)wParam;
    DWORD dwOwnerPID = (DWORD)lParam;
    if (dwOwnerPID != GetCurrentProcessId())
    {
        ERR("The owner of the registration entry is not this process\n");
        return FALSE;
    }

    // lock the shared record and take a private copy of it (the only read of it): everything below uses the copy
    LPREGENTRY pRegEntry = (LPREGENTRY)SHLockSharedEx(hRegEntry, dwOwnerPID, TRUE);
    if (pRegEntry == NULL)
    {
        ERR("pRegEntry is invalid\n");
        return FALSE;
    }

    DWORD cbCopy = 0;
    LPREGENTRY pNewEntry = (LPREGENTRY)CopySharedBlock(pRegEntry, sizeof(REGENTRY), &cbCopy);
    if (pNewEntry == NULL || !IsRegEntryValid(pNewEntry, cbCopy))
    {
        ERR("pRegEntry is invalid\n");
        if (pNewEntry)
            SHFree(pNewEntry);
        SHUnlockShared(pRegEntry);
        return FALSE;
    }

    // get the user PID; that is the process ID of the target window. The server's own window is not a target, and
    // neither is it a broker (the broker is destroyed when the registration ends).
    HWND hwndTarget = (HWND)LongToHandle(pNewEntry->lWnd);
    HWND hwndBroker = (HWND)LongToHandle(pNewEntry->lWndBroker);
    DWORD dwUserPID = 0;
    GetWindowThreadProcessId(hwndTarget, &dwUserPID);
    if (dwUserPID == 0 || hwndTarget == m_hWnd || (hwndBroker && !IsBrokerWindowUsable(hwndBroker, dwUserPID, m_hWnd)))
    {
        ERR("The target or the broker window of the registration entry is not usable\n");
        SHFree(pNewEntry);
        pRegEntry->nRegID = INVALID_REG_ID;
        SHUnlockShared(pRegEntry);
        return FALSE;
    }

    // A registration ID is given out by this server together with a cookie that only the registering process knows: a new
    // registration has neither, and a further entry of one registration (the client registers a folder and its subfolders as
    // several entries) carries both. An ID of another process, or with another cookie, is refused.
    BOOL bNewRegistration = (pNewEntry->nRegID == INVALID_REG_ID);
    if (bNewRegistration)
    {
        DWORD adwCookie[2] = { 0, 0 };
        if (pNewEntry->dwCookieLo || pNewEntry->dwCookieHi ||
            !RtlGenRandom(adwCookie, sizeof(adwCookie)) || (adwCookie[0] == 0 && adwCookie[1] == 0))
        {
            ERR("A new registration has no cookie or no cookie could be made\n");
            SHFree(pNewEntry);
            pRegEntry->nRegID = INVALID_REG_ID;
            SHUnlockShared(pRegEntry);
            return FALSE;
        }
        pNewEntry->dwCookieLo = adwCookie[0];
        pNewEntry->dwCookieHi = adwCookie[1];
        pNewEntry->nRegID = GetNextRegID();
    }
    else if (!HasRegistration(pNewEntry->nRegID, dwUserPID, pNewEntry->dwCookieLo, pNewEntry->dwCookieHi))
    {
        ERR("The registration ID or the cookie of the registration entry is not usable\n");
        SHFree(pNewEntry);
        pRegEntry->nRegID = INVALID_REG_ID;
        SHUnlockShared(pRegEntry);
        return FALSE;
    }

    TRACE("pRegEntry->nRegID: %u\n", pNewEntry->nRegID);

    // create a directory watch if necessary
    CDirectoryWatcher *pDirWatch = NULL;
    if (pNewEntry->ibPidl && (pNewEntry->fSources & SHCNRF_InterruptLevel))
    {
        pDirWatch = CreateDirectoryWatcherFromRegEntry(pNewEntry);
        if (pDirWatch && !pDirWatch->RequestAddWatcher())
        {
            ERR("RequestAddWatcher failed: %u\n", pNewEntry->nRegID);
            SHFree(pNewEntry);
            pRegEntry->nRegID = INVALID_REG_ID;
            SHUnlockShared(pRegEntry);
            delete pDirWatch;
            return FALSE;
        }
    }

    // hand the registration ID (and the cookie of a new registration) to the registering process and unlock the shared record
    pRegEntry->nRegID = pNewEntry->nRegID;
    if (bNewRegistration)
    {
        pRegEntry->dwCookieLo = pNewEntry->dwCookieLo;
        pRegEntry->dwCookieHi = pNewEntry->dwCookieHi;
    }
    SHUnlockShared(pRegEntry);

    // add an item
    CWatchItem *pItem = new CWatchItem { pNewEntry->nRegID, pNewEntry->dwCookieLo, pNewEntry->dwCookieHi, dwUserPID,
                                         pNewEntry, hwndBroker, pDirWatch };
    return AddItem(pItem);
}

// Message CN_UNREGISTER: Unregister registration entries.
//   wParam: The handle of a shared block (UNREGENTRY) of this process: the registration ID and its cookie.
//   lParam: The owner PID of the block, which must be this process.
//   return: TRUE if successful. Only the process that registered knows the cookie.
LRESULT CChangeNotifyServer::OnUnRegister(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    TRACE("OnUnRegister(%p, %u, %p, %p)\n", m_hWnd, uMsg, wParam, lParam);

    HANDLE hBlock = (HANDLE)wParam;
    DWORD dwOwnerPID = (DWORD)lParam;

    // the block is a handle of this process, as for CN_REGISTER; another owner would make this process take a handle out of
    // another process (and close it there)
    if (dwOwnerPID != GetCurrentProcessId())
    {
        ERR("The owner of the block is not this process\n");
        return FALSE;
    }

    BOOL ret = FALSE;
    LPVOID pShared = SHLockSharedEx(hBlock, dwOwnerPID, FALSE);
    if (pShared)
    {
        DWORD cb = 0;
        LPUNREGENTRY pUnreg = (LPUNREGENTRY)CopySharedBlock(pShared, sizeof(UNREGENTRY), &cb);
        SHUnlockShared(pShared);
        if (pUnreg)
        {
            if (pUnreg->dwMagic == UNREGENTRY_MAGIC && pUnreg->nRegID != INVALID_REG_ID &&
                (pUnreg->dwCookieLo || pUnreg->dwCookieHi))
            {
                ret = RemoveItemsByRegID(pUnreg->nRegID, pUnreg->dwCookieLo, pUnreg->dwCookieHi);
            }
            SHFree(pUnreg);
        }
    }
    SHFreeShared(hBlock, dwOwnerPID);
    return ret;
}

// Message CN_DELIVER_NOTIFICATION: Perform a delivery.
//   wParam: The handle of delivery ticket.
//   lParam: The owner PID of delivery ticket.
//   return: TRUE if necessary.
LRESULT CChangeNotifyServer::OnDeliverNotification(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    TRACE("OnDeliverNotification(%p, %u, %p, %p)\n", m_hWnd, uMsg, wParam, lParam);

    HANDLE hTicket = (HANDLE)wParam;
    DWORD dwOwnerPID = (DWORD)lParam;

    // The ticket is a handle of the process of the server (see DeliverNotification). Freeing it closes the handle value
    // in the process that the sender names: a ticket of another process is not freed from here
    if (dwOwnerPID != GetCurrentProcessId())
    {
        ERR("The ticket belongs to another process (%lu)\n", dwOwnerPID);
        return FALSE;
    }

    // do delivery
    BOOL ret = DeliverNotification(hTicket, dwOwnerPID);

    // free the ticket
    SHFreeShared(hTicket, dwOwnerPID);
    return ret;
}

// Message CN_SUSPEND_RESUME: Suspend or resume the change notification.
//   (specification is unknown)
LRESULT CChangeNotifyServer::OnSuspendResume(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    TRACE("OnSuspendResume\n");

    // FIXME
    return FALSE;
}

LRESULT CChangeNotifyServer::OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
{
    DestroyAllItems();
    CDirectoryWatcher::RequestAllWatchersTermination();
    return 0;
}

// get next valid registration ID
UINT CChangeNotifyServer::GetNextRegID()
{
    m_nNextRegID++;
    if (m_nNextRegID == INVALID_REG_ID)
        m_nNextRegID++;
    return m_nNextRegID;
}

// This function is called from CChangeNotifyServer::OnDeliverNotification.
// The function notifies to the registration entries that should be notified.
BOOL CChangeNotifyServer::DeliverNotification(HANDLE hTicket, DWORD dwOwnerPID)
{
    TRACE("DeliverNotification(%p, %p, 0x%lx)\n", m_hWnd, hTicket, dwOwnerPID);

    // The owner of the ticket is this process (see OnRegister)
    if (dwOwnerPID != GetCurrentProcessId())
    {
        ERR("The owner of the ticket is not this process\n");
        return FALSE;
    }

    // lock the delivery ticket and take a private copy of it (the only read of it); the checks and the matching below
    // use the copy, the targets get the ticket itself
    LPDELITICKET pShared = (LPDELITICKET)SHLockSharedEx(hTicket, dwOwnerPID, FALSE);
    if (pShared == NULL)
    {
        ERR("pTicket is invalid\n");
        return FALSE;
    }
    DWORD cbTicket = 0;
    LPDELITICKET pTicket = (LPDELITICKET)CopySharedBlock(pShared, sizeof(DELITICKET), &cbTicket);
    SHUnlockShared(pShared);
    if (pTicket == NULL || !IsTicketValid(pTicket, cbTicket))
    {
        ERR("pTicket is invalid\n");
        if (pTicket)
            SHFree(pTicket);
        return FALSE;
    }

    // for all items
    for (INT i = 0; i < m_items.GetSize(); ++i)
    {
        if (m_items[i] == NULL)
            continue;

        LPREGENTRY pRegEntry = m_items[i]->pRegEntry;
        if (pRegEntry == NULL || pRegEntry->dwMagic != REGENTRY_MAGIC)
        {
            ERR("pRegEntry is invalid\n");
            continue;
        }

        // should we notify for it?
        BOOL bNotify = ShouldNotify(pTicket, pRegEntry);
        if (bNotify)
        {
            // do notify
            HWND hwnd = (HWND)LongToHandle(pRegEntry->lWnd);
            TRACE("Notifying: %p, 0x%x, %p, %lu\n", hwnd, pRegEntry->uMsg, hTicket, dwOwnerPID);
            SendMessageW(hwnd, pRegEntry->uMsg, (WPARAM)hTicket, dwOwnerPID);
            TRACE("GetLastError(): %ld\n", ::GetLastError());
        }
    }

    SHFree(pTicket);
    return TRUE;
}

BOOL CChangeNotifyServer::ShouldNotify(LPDELITICKET pTicket, LPREGENTRY pRegEntry)
{
#define RETURN(x) do { \
    TRACE("ShouldNotify return %d\n", (x)); \
    return (x); \
} while (0)

    if (pTicket->wEventId & SHCNE_INTERRUPT)
    {
        if (!(pRegEntry->fSources & SHCNRF_InterruptLevel))
            RETURN(FALSE);
        if (!pRegEntry->ibPidl)
            RETURN(FALSE);
    }
    else
    {
        if (!(pRegEntry->fSources & SHCNRF_ShellLevel))
            RETURN(FALSE);
    }

    if (!(pTicket->wEventId & pRegEntry->fEvents))
        RETURN(FALSE);

    LPITEMIDLIST pidl = NULL, pidl1 = NULL, pidl2 = NULL;
    if (pRegEntry->ibPidl)
        pidl = (LPITEMIDLIST)((LPBYTE)pRegEntry + pRegEntry->ibPidl);
    if (pTicket->ibOffset1)
        pidl1 = (LPITEMIDLIST)((LPBYTE)pTicket + pTicket->ibOffset1);
    if (pTicket->ibOffset2)
        pidl2 = (LPITEMIDLIST)((LPBYTE)pTicket + pTicket->ibOffset2);

    if (pidl == NULL || (pTicket->wEventId & SHCNE_GLOBALEVENTS))
        RETURN(TRUE);

    // the item id list of the event is what is compared with the one of the registration
    if (pidl1 == NULL)
        RETURN(FALSE);

    if (pRegEntry->fRecursive)
    {
        if (ILIsParent(pidl, pidl1, FALSE) ||
            (pidl2 && ILIsParent(pidl, pidl2, FALSE)))
        {
            RETURN(TRUE);
        }
    }
    else
    {
        if (ILIsEqual(pidl, pidl1) ||
            ILIsParent(pidl, pidl1, TRUE) ||
            (pidl2 && ILIsParent(pidl, pidl2, TRUE)))
        {
            RETURN(TRUE);
        }
    }

    RETURN(FALSE);
#undef RETURN
}

HRESULT WINAPI CChangeNotifyServer::GetWindow(HWND* phwnd)
{
    if (!phwnd)
        return E_INVALIDARG;
    *phwnd = m_hWnd;
    return S_OK;
}

HRESULT WINAPI CChangeNotifyServer::ContextSensitiveHelp(BOOL fEnterMode)
{
    return E_NOTIMPL;
}

HRESULT CChangeNotifyServer::Initialize()
{
    // This is called by CChangeNotifyServer_CreateInstance right after instantiation.
    HWND hwnd = SHCreateDefaultWorkerWindow();
    if (!hwnd)
        return E_FAIL;
    SubclassWindow(hwnd);
    return S_OK;
}

HRESULT CChangeNotifyServer_CreateInstance(REFIID riid, void **ppv)
{
    return ShellObjectCreatorInit<CChangeNotifyServer>(riid, ppv);
}
