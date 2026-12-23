/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     IEnumFORMATETC, IDataObject implementation
 * COPYRIGHT:   Copyright 1998, 1999 <juergen.schmied@metronet.de>
 *              Copyright 2019 Mark Jansen (mark.jansen@reactos.org)
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

/***********************************************************************
*   IEnumFORMATETC implementation
*/

class IEnumFORMATETCImpl :
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IEnumFORMATETC
{
private:
    UINT                        posFmt;
    UINT                        countFmt;
    LPFORMATETC                    pFmt;
public:
    IEnumFORMATETCImpl();
    ~IEnumFORMATETCImpl();
    HRESULT WINAPI Initialize(UINT cfmt, const FORMATETC afmt[]);

    // *****************
    STDMETHOD(Next)(ULONG celt, FORMATETC *rgelt, ULONG *pceltFethed) override;
    STDMETHOD(Skip)(ULONG celt) override;
    STDMETHOD(Reset)() override;
    STDMETHOD(Clone)(LPENUMFORMATETC* ppenum) override;

BEGIN_COM_MAP(IEnumFORMATETCImpl)
    COM_INTERFACE_ENTRY_IID(IID_IEnumFORMATETC, IEnumFORMATETC)
END_COM_MAP()
};

IEnumFORMATETCImpl::IEnumFORMATETCImpl()
{
    posFmt = 0;
    countFmt = 0;
    pFmt = NULL;
}

IEnumFORMATETCImpl::~IEnumFORMATETCImpl()
{
}

HRESULT WINAPI IEnumFORMATETCImpl::Initialize(UINT cfmt, const FORMATETC afmt[])
{
    DWORD size;

    size = cfmt * sizeof(FORMATETC);
    countFmt = cfmt;
    pFmt = (LPFORMATETC)SHAlloc(size);
    if (pFmt == NULL)
        return E_OUTOFMEMORY;

    memcpy(pFmt, afmt, size);
    return S_OK;
}

HRESULT WINAPI IEnumFORMATETCImpl::Next(ULONG celt, FORMATETC *rgelt, ULONG *pceltFethed)
{
    UINT i;

    TRACE("(%p)->(%u,%p)\n", this, celt, rgelt);

    if (!pFmt)
        return S_FALSE;
    if (!rgelt)
        return E_INVALIDARG;
    if (pceltFethed)
        *pceltFethed = 0;

    for (i = 0; posFmt < countFmt && celt > i; i++)
    {
        *rgelt++ = pFmt[posFmt++];
    }

    if (pceltFethed)
        *pceltFethed = i;

    return ((i == celt) ? S_OK : S_FALSE);
}

HRESULT WINAPI IEnumFORMATETCImpl::Skip(ULONG celt)
{
    TRACE("(%p)->(num=%u)\n", this, celt);

    if (posFmt + celt >= countFmt)
        return S_FALSE;
    posFmt += celt;
    return S_OK;
}

HRESULT WINAPI IEnumFORMATETCImpl::Reset()
{
    TRACE("(%p)->()\n", this);

    posFmt = 0;
    return S_OK;
}

HRESULT WINAPI IEnumFORMATETCImpl::Clone(LPENUMFORMATETC* ppenum)
{
    HRESULT hResult;

    TRACE("(%p)->(ppenum=%p)\n", this, ppenum);

    if (!ppenum) return E_INVALIDARG;
    hResult = IEnumFORMATETC_Constructor(countFmt, pFmt, ppenum);
    if (FAILED_UNEXPECTEDLY(hResult))
        return hResult;
    return (*ppenum)->Skip(posFmt);
}

HRESULT IEnumFORMATETC_Constructor(UINT cfmt, const FORMATETC afmt[], IEnumFORMATETC **ppFormat)
{
    return ShellObjectCreatorInit<IEnumFORMATETCImpl>(cfmt, afmt, IID_PPV_ARG(IEnumFORMATETC, ppFormat));
}


/***********************************************************************
*   FileContents of a single file
*/

/* Opens a regular file and returns what identifies it. Reparse points and files without a file index
 * are refused: the object could not tell later whether it still reads the selected file. */
static HANDLE OpenIdentifiedFile(PCWSTR pszPath, DWORD dwAccess, BY_HANDLE_FILE_INFORMATION &Info)
{
    HANDLE hFile = CreateFileW(pszPath, dwAccess, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return INVALID_HANDLE_VALUE;

    if (!GetFileInformationByHandle(hFile, &Info) ||
        (Info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        (!Info.nFileIndexHigh && !Info.nFileIndexLow))
    {
        CloseHandle(hFile);
        return INVALID_HANDLE_VALUE;
    }
    return hFile;
}

static bool IsSameFile(const BY_HANDLE_FILE_INFORMATION &a, const BY_HANDLE_FILE_INFORMATION &b)
{
    return a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
           a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
}

/* A read-only stream on an already open file, so that no path is looked up again */
class CFileHandleStream :
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IStream
{
private:
    HANDLE m_hFile;
    WCHAR m_szName[MAX_PATH];

public:
    CFileHandleStream() : m_hFile(INVALID_HANDLE_VALUE)
    {
        m_szName[0] = UNICODE_NULL;
    }

    ~CFileHandleStream()
    {
        if (m_hFile != INVALID_HANDLE_VALUE)
            CloseHandle(m_hFile);
    }

    /* The stream takes the handle over and clears the caller's, so that a failure before this leaves it there */
    HRESULT WINAPI Initialize(HANDLE *phFile, PCWSTR pszName)
    {
        m_hFile = *phFile;
        *phFile = INVALID_HANDLE_VALUE;
        return StringCchCopyW(m_szName, _countof(m_szName), pszName);
    }

    // *** ISequentialStream methods ***
    STDMETHOD(Read)(void *pv, ULONG cb, ULONG *pcbRead) override
    {
        DWORD cbRead = 0;
        BOOL bRet = ReadFile(m_hFile, pv, cb, &cbRead, NULL);
        if (pcbRead)
            *pcbRead = cbRead;
        return bRet ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }

    STDMETHOD(Write)(const void *pv, ULONG cb, ULONG *pcbWritten) override
    {
        return STG_E_ACCESSDENIED;
    }

    // *** IStream methods ***
    STDMETHOD(Seek)(LARGE_INTEGER dlibMove, DWORD dwOrigin, ULARGE_INTEGER *plibNewPosition) override
    {
        LARGE_INTEGER Position;
        if (dwOrigin > STREAM_SEEK_END)
            return STG_E_INVALIDFUNCTION;
        if (!SetFilePointerEx(m_hFile, dlibMove, &Position, dwOrigin))
            return HRESULT_FROM_WIN32(GetLastError());
        if (plibNewPosition)
            plibNewPosition->QuadPart = Position.QuadPart;
        return S_OK;
    }

    STDMETHOD(SetSize)(ULARGE_INTEGER libNewSize) override
    {
        return STG_E_ACCESSDENIED;
    }

    STDMETHOD(CopyTo)(IStream *pstm, ULARGE_INTEGER cb, ULARGE_INTEGER *pcbRead,
                      ULARGE_INTEGER *pcbWritten) override
    {
        BYTE Buffer[4096];
        ULONGLONG cbRead = 0, cbWritten = 0;
        HRESULT hr = S_OK;

        if (!pstm)
            return STG_E_INVALIDPOINTER;

        while (cbRead < cb.QuadPart)
        {
            ULONG cbChunk = (ULONG)min(cb.QuadPart - cbRead, (ULONGLONG)sizeof(Buffer));
            ULONG cbGot, cbPut = 0;
            hr = Read(Buffer, cbChunk, &cbGot);
            if (FAILED(hr) || !cbGot)
                break;
            cbRead += cbGot;
            hr = pstm->Write(Buffer, cbGot, &cbPut);
            cbWritten += cbPut;
            if (FAILED(hr) || cbPut != cbGot)
                break;
        }

        if (pcbRead)
            pcbRead->QuadPart = cbRead;
        if (pcbWritten)
            pcbWritten->QuadPart = cbWritten;
        return hr;
    }

    STDMETHOD(Commit)(DWORD grfCommitFlags) override
    {
        return S_OK;
    }

    STDMETHOD(Revert)() override
    {
        return E_NOTIMPL;
    }

    STDMETHOD(LockRegion)(ULARGE_INTEGER libOffset, ULARGE_INTEGER cb, DWORD dwLockType) override
    {
        return E_NOTIMPL;
    }

    STDMETHOD(UnlockRegion)(ULARGE_INTEGER libOffset, ULARGE_INTEGER cb, DWORD dwLockType) override
    {
        return E_NOTIMPL;
    }

    STDMETHOD(Stat)(STATSTG *pstatstg, DWORD grfStatFlag) override
    {
        BY_HANDLE_FILE_INFORMATION Info;

        if (!pstatstg)
            return STG_E_INVALIDPOINTER;
        ZeroMemory(pstatstg, sizeof(*pstatstg));
        if (!GetFileInformationByHandle(m_hFile, &Info))
            return HRESULT_FROM_WIN32(GetLastError());

        pstatstg->type = STGTY_STREAM;
        pstatstg->cbSize.HighPart = Info.nFileSizeHigh;
        pstatstg->cbSize.LowPart = Info.nFileSizeLow;
        pstatstg->mtime = Info.ftLastWriteTime;
        pstatstg->ctime = Info.ftCreationTime;
        pstatstg->atime = Info.ftLastAccessTime;
        pstatstg->grfMode = STGM_READ | STGM_SHARE_DENY_NONE;
        if (grfStatFlag & STATFLAG_NONAME)
            return S_OK;
        return SHStrDupW(m_szName, &pstatstg->pwcsName);
    }

    STDMETHOD(Clone)(IStream **ppstm) override
    {
        return E_NOTIMPL;
    }

BEGIN_COM_MAP(CFileHandleStream)
    COM_INTERFACE_ENTRY_IID(IID_ISequentialStream, ISequentialStream)
    COM_INTERFACE_ENTRY_IID(IID_IStream, IStream)
END_COM_MAP()
};


/***********************************************************************
*   IDataObject implementation
*   For now (2019-10-12) it's compatible with 2k3's data object
*   See shell32_apitest!CIDLData for changes between versions
*/

class CIDLDataObj :
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IDataObject,
    public IAsyncOperation
{
private:
    CSimpleArray<FORMATETC> m_Formats;
    CSimpleArray<STGMEDIUM> m_Storage;
    UINT m_cfShellIDList;
    BOOL m_doasync;
    bool m_FailGetHDrop;
    CLIPFORMAT m_cfFileContents;
    WCHAR m_szFile[MAX_PATH]; /* The file behind FileContents, if it is offered */
    BY_HANDLE_FILE_INFORMATION m_FileInfo; /* Its identity when this object was made */

    HRESULT AddFileContents();
    HRESULT AddFileDescriptor();
    HRESULT GetFileContents(STGMEDIUM *pmedium);
    bool IsFileContents(int n) const
    {
        return m_cfFileContents && m_Formats[n].cfFormat == m_cfFileContents && m_Storage[n].tymed == TYMED_NULL;
    }
public:
    CIDLDataObj();
    ~CIDLDataObj();
    HRESULT WINAPI Initialize(HWND hwndOwner, PCIDLIST_ABSOLUTE pMyPidl, PCUIDLIST_RELATIVE_ARRAY apidlx, UINT cidlx, BOOL bAddAdditionalFormats);

    // *** IDataObject methods ***
    STDMETHOD(GetData)(LPFORMATETC pformatetcIn, STGMEDIUM *pmedium) override;
    STDMETHOD(GetDataHere)(LPFORMATETC pformatetc, STGMEDIUM *pmedium) override;
    STDMETHOD(QueryGetData)(LPFORMATETC pformatetc) override;
    STDMETHOD(GetCanonicalFormatEtc)(LPFORMATETC pformatectIn, LPFORMATETC pformatetcOut) override;
    STDMETHOD(SetData)(LPFORMATETC pformatetc, STGMEDIUM *pmedium, BOOL fRelease) override;
    STDMETHOD(EnumFormatEtc)(DWORD dwDirection, IEnumFORMATETC **ppenumFormatEtc) override;
    STDMETHOD(DAdvise)(FORMATETC *pformatetc, DWORD advf, IAdviseSink *pAdvSink, DWORD *pdwConnection) override;
    STDMETHOD(DUnadvise)(DWORD dwConnection) override;
    STDMETHOD(EnumDAdvise)(IEnumSTATDATA **ppenumAdvise) override;

    // *** IAsyncOperation methods ***
    STDMETHOD(SetAsyncMode)(BOOL fDoOpAsync) override;
    STDMETHOD(GetAsyncMode)(BOOL *pfIsOpAsync) override;
    STDMETHOD(StartOperation)(IBindCtx *pbcReserved) override;
    STDMETHOD(InOperation)(BOOL *pfInAsyncOp) override;
    STDMETHOD(EndOperation)(HRESULT hResult, IBindCtx *pbcReserved, DWORD dwEffects) override;

BEGIN_COM_MAP(CIDLDataObj)
    COM_INTERFACE_ENTRY_IID(IID_IDataObject, IDataObject)
    COM_INTERFACE_ENTRY_IID(IID_IAsyncOperation,  IAsyncOperation)
END_COM_MAP()
};

CIDLDataObj::CIDLDataObj()
{
    m_cfShellIDList = 0;
    m_doasync = FALSE;
    m_FailGetHDrop = false;
    m_cfFileContents = 0;
    m_szFile[0] = UNICODE_NULL;
}

CIDLDataObj::~CIDLDataObj()
{
    TRACE(" destroying IDataObject(%p)\n", this);

    for (int n = 0; n < m_Storage.GetSize(); ++n)
    {
        ReleaseStgMedium(&m_Storage[n]);
    }
    m_Formats.RemoveAll();
    m_Storage.RemoveAll();
}

HRESULT WINAPI CIDLDataObj::Initialize(HWND hwndOwner, PCIDLIST_ABSOLUTE pMyPidl, PCUIDLIST_RELATIVE_ARRAY apidlx, UINT cidlx, BOOL bAddAdditionalFormats)
{
    HGLOBAL hida = RenderSHELLIDLIST((LPITEMIDLIST)pMyPidl, (LPITEMIDLIST*)apidlx, cidlx);
    if (!hida)
    {
        ERR("Failed to render " CFSTR_SHELLIDLISTA "\n");
        return E_OUTOFMEMORY;
    }

    m_cfShellIDList = RegisterClipboardFormatW(CFSTR_SHELLIDLIST);

    FORMATETC Format = { (CLIPFORMAT)m_cfShellIDList, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM medium = {0};
    medium.tymed = TYMED_HGLOBAL;
    medium.hGlobal = hida;
    HRESULT hr = SetData(&Format, &medium, TRUE);
    /* Win8+ always offers HDROP and the filename formats, also for non-extended objects:
     * shell32_apitest!CIDLData (TestDefaultFormat via CIDLData_CreateFromIDArray) expects 4 formats. */
    if (SHELL_GetNTVersion() >= _WIN32_WINNT_WIN8)
        bAddAdditionalFormats = TRUE;
    if (!FAILED_UNEXPECTEDLY(hr) && bAddAdditionalFormats)
    {
        /* The Windows default shell IDataObject::GetData fails with DV_E_CLIPFORMAT if the desktop is present.
         * Windows does return HDROP in EnumFormatEtc and does not fail until GetData is called.
         * Failing GetData causes 7-Zip 23.01 to not add its menu to the desktop folder. */
        for (UINT i = 0; i < cidlx; ++i)
        {
            if (ILIsEmpty(apidlx[i]) && ILIsEmpty(pMyPidl))
                m_FailGetHDrop = true;
        }

        Format.cfFormat = CF_HDROP;
        medium.hGlobal = RenderHDROP((LPITEMIDLIST)pMyPidl, (LPITEMIDLIST*)apidlx, cidlx);
        hr = SetData(&Format, &medium, TRUE);
        if (FAILED_UNEXPECTEDLY(hr))
            return hr;

        Format.cfFormat = RegisterClipboardFormatA(CFSTR_FILENAMEA);
        medium.hGlobal = RenderFILENAMEA((LPITEMIDLIST)pMyPidl, (LPITEMIDLIST*)apidlx, cidlx);
        hr = SetData(&Format, &medium, TRUE);
        if (FAILED_UNEXPECTEDLY(hr))
            return hr;

        /* One file is also offered by content: Office 2010 inserts a dropped picture from these
         * two formats, not from HDROP or the file name. */
        if (cidlx == 1)
        {
            CComHeapPtr<ITEMIDLIST> pidl(ILCombine(pMyPidl, apidlx[0]));
            if (pidl && SHGetPathFromIDListW(pidl, m_szFile))
            {
                HANDLE hFile = OpenIdentifiedFile(m_szFile, FILE_READ_ATTRIBUTES, m_FileInfo);
                if (hFile != INVALID_HANDLE_VALUE)
                {
                    CloseHandle(hFile);
                    hr = AddFileContents();
                    if (FAILED_UNEXPECTEDLY(hr))
                        return hr;
                }
            }
        }

        Format.cfFormat = RegisterClipboardFormatW(CFSTR_FILENAMEW);
        medium.hGlobal = RenderFILENAMEW((LPITEMIDLIST)pMyPidl, (LPITEMIDLIST*)apidlx, cidlx);
        hr = SetData(&Format, &medium, TRUE);
        if (FAILED_UNEXPECTEDLY(hr))
            return hr;

        if (m_cfFileContents)
        {
            hr = AddFileDescriptor();
            if (FAILED_UNEXPECTEDLY(hr))
                return hr;
        }
    }

    return hr;
}

/* The stream is opened by GetData; the entry here stores no medium */
HRESULT CIDLDataObj::AddFileContents()
{
    m_cfFileContents = (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_FILECONTENTS);

    FORMATETC Format = { m_cfFileContents, NULL, DVASPECT_CONTENT, -1, TYMED_ISTREAM };
    STGMEDIUM medium = { TYMED_NULL };
    return SetData(&Format, &medium, TRUE);
}

/* The holder of this object may be another process: it gets the file that was selected, even if the
 * path meanwhile leads to another one, or nothing. */
HRESULT CIDLDataObj::GetFileContents(STGMEDIUM *pmedium)
{
    BY_HANDLE_FILE_INFORMATION Info;
    HANDLE hFile = OpenIdentifiedFile(m_szFile, GENERIC_READ, Info);
    if (hFile == INVALID_HANDLE_VALUE || !IsSameFile(Info, m_FileInfo))
    {
        if (hFile != INVALID_HANDLE_VALUE)
            CloseHandle(hFile);
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    CComPtr<IStream> pStream;
    HRESULT hr = ShellObjectCreatorInit<CFileHandleStream>(&hFile, (PCWSTR)PathFindFileNameW(m_szFile),
                                                           IID_PPV_ARG(IStream, &pStream));
    if (FAILED_UNEXPECTEDLY(hr))
    {
        if (hFile != INVALID_HANDLE_VALUE)
            CloseHandle(hFile);
        return hr;
    }

    pmedium->tymed = TYMED_ISTREAM;
    pmedium->pstm = pStream.Detach();
    return S_OK;
}

HRESULT CIDLDataObj::AddFileDescriptor()
{
    HGLOBAL hGlobal = GlobalAlloc(GHND, sizeof(FILEGROUPDESCRIPTORW));
    if (!hGlobal)
        return E_OUTOFMEMORY;

    FILEGROUPDESCRIPTORW *pGroup = (FILEGROUPDESCRIPTORW*)GlobalLock(hGlobal);
    pGroup->cItems = 1;
    FILEDESCRIPTORW &fd = pGroup->fgd[0];
    fd.dwFlags = FD_UNICODE | FD_ATTRIBUTES | FD_CREATETIME | FD_WRITESTIME | FD_FILESIZE;
    fd.dwFileAttributes = m_FileInfo.dwFileAttributes;
    fd.ftCreationTime = m_FileInfo.ftCreationTime;
    fd.ftLastWriteTime = m_FileInfo.ftLastWriteTime;
    fd.nFileSizeHigh = m_FileInfo.nFileSizeHigh;
    fd.nFileSizeLow = m_FileInfo.nFileSizeLow;
    StringCchCopyW(fd.cFileName, _countof(fd.cFileName), PathFindFileNameW(m_szFile));
    GlobalUnlock(hGlobal);

    FORMATETC Format = { (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW), NULL,
                         DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM medium = { TYMED_HGLOBAL };
    medium.hGlobal = hGlobal;
    return SetData(&Format, &medium, TRUE);
}


HRESULT WINAPI CIDLDataObj::GetData(LPFORMATETC pformatetcIn, STGMEDIUM *pmedium)
{
    if (TRACE_ON(shell))
    {
        char szTemp[256] = {0};
        GetClipboardFormatNameA (pformatetcIn->cfFormat, szTemp, 256);
        TRACE("(%p)->(%p %p format=%s)\n", this, pformatetcIn, pmedium, szTemp);
    }
    const BOOL bVista = SHELL_GetNTVersion() >= _WIN32_WINNT_VISTA;
    pmedium->hGlobal = NULL;
    pmedium->pUnkForRelease = NULL;
    for (int n = 0; n < m_Formats.GetSize(); ++n)
    {
        const FORMATETC& fmt = m_Formats[n];
        if (IsFileContents(n) && fmt.cfFormat == pformatetcIn->cfFormat &&
            fmt.dwAspect == pformatetcIn->dwAspect && (fmt.tymed & pformatetcIn->tymed))
        {
            if (pformatetcIn->lindex != 0)
                return DV_E_LINDEX;

            return GetFileContents(pmedium);
        }

        if (fmt.cfFormat == pformatetcIn->cfFormat &&
            fmt.dwAspect == pformatetcIn->dwAspect &&
            fmt.tymed == pformatetcIn->tymed)
        {
            if (m_FailGetHDrop && fmt.cfFormat == CF_HDROP)
                return DV_E_CLIPFORMAT;

            if (pformatetcIn->tymed != TYMED_HGLOBAL)
            {
                UNIMPLEMENTED;
                return bVista ? DV_E_FORMATETC : E_INVALIDARG;
            }
            else if (bVista)
            {
                /* NT6+: the caller gets its own copy of the data */
                HGLOBAL hSrc = m_Storage[n].hGlobal;
                if (!hSrc)
                    return DV_E_FORMATETC; /* nothing stored for this format (not an OOM) */
                SIZE_T cb = GlobalSize(hSrc);
                HGLOBAL hCopy = GlobalAlloc(GMEM_MOVEABLE, cb);
                if (!hCopy)
                    return E_OUTOFMEMORY;
                if (cb) /* a zero-size entry is legitimately empty: hand out an empty copy */
                {
                    PVOID pSrc = GlobalLock(hSrc), pDst = GlobalLock(hCopy);
                    if (pSrc && pDst)
                        CopyMemory(pDst, pSrc, cb);
                    if (pSrc)
                        GlobalUnlock(hSrc);
                    if (pDst)
                        GlobalUnlock(hCopy);
                    if (!pSrc || !pDst)
                    {
                        GlobalFree(hCopy);
                        return E_OUTOFMEMORY;
                    }
                }
                pmedium->tymed = TYMED_HGLOBAL;
                pmedium->hGlobal = hCopy;
                pmedium->pUnkForRelease = NULL;
                return S_OK;
            }
            else
            {
                *pmedium = m_Storage[n];
                return QueryInterface(IID_PPV_ARG(IUnknown, &pmedium->pUnkForRelease));
            }
        }
    }

    return bVista ? DV_E_FORMATETC : E_INVALIDARG;
}

HRESULT WINAPI CIDLDataObj::GetDataHere(LPFORMATETC pformatetc, STGMEDIUM *pmedium)
{
    FIXME("(%p)->()\n", this);
    return E_NOTIMPL;
}

HRESULT WINAPI CIDLDataObj::QueryGetData(LPFORMATETC pformatetc)
{
    TRACE("(%p)->(fmt=0x%08x tym=0x%08x)\n", this, pformatetc->cfFormat, pformatetc->tymed);

    for (int n = 0; n < m_Formats.GetSize(); ++n)
    {
        const FORMATETC& fmt = m_Formats[n];
        if (fmt.cfFormat == pformatetc->cfFormat &&
            fmt.dwAspect == pformatetc->dwAspect &&
            (fmt.tymed == pformatetc->tymed || (IsFileContents(n) && (fmt.tymed & pformatetc->tymed))))
        {
            /* Windows also answers S_OK for lindex -1, which GetData refuses */
            if (IsFileContents(n) && pformatetc->lindex != -1 && pformatetc->lindex != 0)
                return DV_E_LINDEX;
            return S_OK;
        }
    }

    return S_FALSE;
}

HRESULT WINAPI CIDLDataObj::GetCanonicalFormatEtc(LPFORMATETC pformatectIn, LPFORMATETC pformatetcOut)
{
    //FIXME("(%p)->()\n", this);
    if (SHELL_GetNTVersion() >= _WIN32_WINNT_VISTA && pformatectIn && pformatetcOut)
    {
        /* NT6+: the input format is copied to the output (without a target device) */
        *pformatetcOut = *pformatectIn;
        pformatetcOut->ptd = NULL;
    }
    return DATA_S_SAMEFORMATETC;
}

HRESULT WINAPI CIDLDataObj::SetData(LPFORMATETC pformatetc, STGMEDIUM *pmedium, BOOL fRelease)
{
    if (!fRelease)
        return (SHELL_GetNTVersion() >= _WIN32_WINNT_WIN8) ? E_NOTIMPL : E_INVALIDARG;

    for (int n = 0; n < m_Formats.GetSize(); ++n)
    {
        const FORMATETC& fmt = m_Formats[n];
        if (fmt.cfFormat == pformatetc->cfFormat &&
            fmt.dwAspect == pformatetc->dwAspect &&
            fmt.tymed == pformatetc->tymed)
        {
            ReleaseStgMedium(&m_Storage[n]);
            m_Storage[n] = *pmedium;
            return S_OK;
        }
    }

    m_Formats.Add(*pformatetc);
    m_Storage.Add(*pmedium);

    return S_OK;
}

HRESULT WINAPI CIDLDataObj::EnumFormatEtc(DWORD dwDirection, IEnumFORMATETC **ppenumFormatEtc)
{
    TRACE("(%p)->()\n", this);
    *ppenumFormatEtc = NULL;

    /* only get data */
    if (DATADIR_GET == dwDirection)
    {
        return IEnumFORMATETC_Constructor(m_Formats.GetSize(), m_Formats.GetData(), ppenumFormatEtc);
    }

    return E_NOTIMPL;
}

HRESULT WINAPI CIDLDataObj::DAdvise(FORMATETC *pformatetc, DWORD advf, IAdviseSink *pAdvSink, DWORD *pdwConnection)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

HRESULT WINAPI CIDLDataObj::DUnadvise(DWORD dwConnection)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

HRESULT WINAPI CIDLDataObj::EnumDAdvise(IEnumSTATDATA **ppenumAdvise)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

HRESULT WINAPI CIDLDataObj::GetAsyncMode(BOOL *pfIsOpAsync)
{
    TRACE("(%p)->()\n", this);
    *pfIsOpAsync = m_doasync;
    return S_OK;
}
HRESULT WINAPI CIDLDataObj::InOperation(BOOL *pfInAsyncOp)
{
    FIXME("(%p)->()\n", this);
    return E_NOTIMPL;
}
HRESULT WINAPI CIDLDataObj::SetAsyncMode(BOOL fDoOpAsync)
{
    TRACE("(%p)->()\n", this);
    m_doasync = fDoOpAsync;
    return S_OK;
}

HRESULT WINAPI CIDLDataObj::StartOperation(IBindCtx *pbcReserved)
{
    TRACE("(%p)->()\n", this);
    return E_NOTIMPL;
}
HRESULT WINAPI CIDLDataObj::EndOperation(HRESULT hResult, IBindCtx *pbcReserved, DWORD dwEffects)
{
    TRACE("(%p)->()\n", this);
    return E_NOTIMPL;
}



/**************************************************************************
 *  IDataObject_Constructor
 */
HRESULT IDataObject_Constructor(HWND hwndOwner, PCIDLIST_ABSOLUTE pMyPidl, PCUIDLIST_RELATIVE_ARRAY apidl, UINT cidl, BOOL bExtendedObject, IDataObject **dataObject)
{
    if (!dataObject)
        return E_INVALIDARG;
    return ShellObjectCreatorInit<CIDLDataObj>(hwndOwner, pMyPidl, apidl, cidl, bExtendedObject, IID_PPV_ARG(IDataObject, dataObject));
}

/*************************************************************************
 * SHCreateDataObject            [SHELL32.@]
 *
 */

HRESULT WINAPI SHCreateDataObject(PCIDLIST_ABSOLUTE pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl, IDataObject *pdtInner, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, IID_IDataObject))
    {
        if (pdtInner)
            UNIMPLEMENTED;
        return IDataObject_Constructor(NULL, pidlFolder, apidl, cidl, TRUE, (IDataObject **)ppv);
    }
    return E_FAIL;
}

/*************************************************************************
 * SHCreateFileDataObject       [SHELL32.740]
 *
 */

HRESULT WINAPI SHCreateFileDataObject(PCIDLIST_ABSOLUTE pidlFolder, UINT cidl, PCUITEMID_CHILD_ARRAY apidl, IDataObject* pDataInner, IDataObject** ppDataObj)
{
    if (pDataInner)
        UNIMPLEMENTED;
    return IDataObject_Constructor(NULL, pidlFolder, apidl, cidl, TRUE, ppDataObj);
}
