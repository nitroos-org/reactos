/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The Internet folder: items that are URLs (any scheme)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#ifndef _SHFLDR_INTERNET_H_
#define _SHFLDR_INTERNET_H_

// Longest URL (in characters, as measured on Windows 10) that is accepted
#define INTERNETURL_MAX_CCH 32761

// Parses a URL string the way the desktop folder does for any scheme and makes an item of this folder (a child
// item list: one item). Fails with E_INVALIDARG when the text is not a URL, the scheme is one that another folder
// owns (file, shell, ftp...) or the URL is too long.
HRESULT SHELL32_ParseInternetUrl(LPCWSTR pszText, PITEMID_CHILD *ppidlChild);

// The URL of an item of this folder. Reads are bounded by the size of the item. FALSE for any other item.
BOOL SHELL32_GetInternetUrlFromChild(LPCITEMIDLIST pidlChild, LPWSTR pszUrl, UINT cchUrl);

// The URL of an absolute item list that is [Internet folder][URL item] and nothing else. FALSE otherwise.
BOOL SHELL32_GetInternetUrlFromPidl(LPCITEMIDLIST pidl, LPWSTR pszUrl, UINT cchUrl);

class CInternetFolder :
    public CComCoClass<CInternetFolder, &CLSID_Internet>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IShellFolder,
    public IPersistFolder
{
    private:
        LPITEMIDLIST m_pidlRoot;  /* absolute pidl */
    public:
        CInternetFolder();
        ~CInternetFolder();

        // IShellFolder
        STDMETHOD(ParseDisplayName)(HWND hwndOwner, LPBC pbc, LPOLESTR lpszDisplayName, DWORD *pchEaten, PIDLIST_RELATIVE *ppidl, DWORD *pdwAttributes) override;
        STDMETHOD(EnumObjects)(HWND hwndOwner, DWORD dwFlags, LPENUMIDLIST *ppEnumIDList) override;
        STDMETHOD(BindToObject)(PCUIDLIST_RELATIVE pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut) override;
        STDMETHOD(BindToStorage)(PCUIDLIST_RELATIVE pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut) override;
        STDMETHOD(CompareIDs)(LPARAM lParam, PCUIDLIST_RELATIVE pidl1, PCUIDLIST_RELATIVE pidl2) override;
        STDMETHOD(CreateViewObject)(HWND hwndOwner, REFIID riid, LPVOID *ppvOut) override;
        STDMETHOD(GetAttributesOf)(UINT cidl, PCUITEMID_CHILD_ARRAY apidl, DWORD *rgfInOut) override;
        STDMETHOD(GetUIObjectOf)(HWND hwndOwner, UINT cidl, PCUITEMID_CHILD_ARRAY apidl, REFIID riid, UINT *prgfInOut, LPVOID *ppvOut) override;
        STDMETHOD(GetDisplayNameOf)(PCUITEMID_CHILD pidl, DWORD dwFlags, LPSTRRET strRet) override;
        STDMETHOD(SetNameOf)(HWND hwndOwner, PCUITEMID_CHILD pidl, LPCOLESTR lpName, DWORD dwFlags, PITEMID_CHILD *pPidlOut) override;

        // for ShellObjectCreatorInit
        HRESULT Initialize() { return S_OK; }

        // IPersist
        STDMETHOD(GetClassID)(CLSID *lpClassId) override;

        // IPersistFolder
        STDMETHOD(Initialize)(PCIDLIST_ABSOLUTE pidl) override;

        DECLARE_NOT_AGGREGATABLE(CInternetFolder)

        DECLARE_PROTECT_FINAL_CONSTRUCT()

        BEGIN_COM_MAP(CInternetFolder)
        COM_INTERFACE_ENTRY_IID(IID_IShellFolder, IShellFolder)
        COM_INTERFACE_ENTRY_IID(IID_IPersistFolder, IPersistFolder)
        COM_INTERFACE_ENTRY_IID(IID_IPersist, IPersist)
        END_COM_MAP()
};

#endif /* _SHFLDR_INTERNET_H_ */
