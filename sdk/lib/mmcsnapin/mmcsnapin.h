/*
 * PROJECT:     ReactOS MMC snap-in support library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The pieces every snap-in repeats: registration of the documented registry keys,
 *              a data object with the documented clipboard formats, an ISnapinAbout, a class
 *              factory table and an adapter from a menu table to IContextMenuCallback
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Written from the public MMC reference documentation. The host (mmc.exe) does not use this library.
 */

#pragma once

#include <windows.h>
#include <ole2.h>
#include <mmc.h>

/* ------------------------------------------------------------------------------------------------
 * Module object count (for DllCanUnloadNow)
 *
 * Every object of this library counts itself; a snap-in that adds its own objects calls
 * MmcModuleAddRef/MmcModuleRelease from their constructor and destructor, and class factories
 * count their locks.
 * --------------------------------------------------------------------------------------------- */

void MmcModuleAddRef(void);
void MmcModuleRelease(void);
LONG MmcModuleCount(void);
HRESULT MmcCanUnloadNow(void);   /* S_OK when MmcModuleCount() is 0, else S_FALSE */

/* ------------------------------------------------------------------------------------------------
 * Class factory table
 * --------------------------------------------------------------------------------------------- */

typedef HRESULT (*MMCCREATEINSTANCE)(IUnknown *pUnkOuter, REFIID riid, void **ppv);

typedef struct _MMCCLASSENTRY
{
    const CLSID      *pClsid;
    MMCCREATEINSTANCE pfnCreate;
} MMCCLASSENTRY;

/* Body of DllGetClassObject: CLASS_E_CLASSNOTAVAILABLE for a CLSID that is not in the table,
 * E_NOINTERFACE for an interface other than IUnknown and IClassFactory. */
HRESULT MmcGetClassObject(const MMCCLASSENTRY *pTable, UINT cEntries, REFCLSID rclsid, REFIID riid, void **ppv);

/* ------------------------------------------------------------------------------------------------
 * Registration of the documented registry layout
 *
 *   HKLM\Software\Microsoft\MMC\SnapIns\{clsid}
 *       NameString, NameStringIndirect, About (CLSID string), Provider, Version   (REG_SZ)
 *       StandAlone                          (empty subkey, when bStandAlone)
 *       NodeTypes\{node type guid}          (default value: the node type name)
 *   HKLM\Software\Microsoft\MMC\NodeTypes\{node type guid}   (default value: the node type name)
 *
 * hRoot is the key that holds "Software\Microsoft\MMC": HKEY_LOCAL_MACHINE for the real registry,
 * a scratch key in tests. The functions write and remove exactly the keys above and nothing else.
 *
 * Registration validates its arguments first (E_INVALIDARG, nothing touched). Without the right to
 * create the keys it returns E_ACCESSDENIED (HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED)). If any write
 * fails, every key this call created is deleted and every value it replaced is restored, then the
 * failing error is returned as an HRESULT: a failed registration leaves the registry as it found it.
 * Registering twice with the same data succeeds.
 *
 * Unregistration removes the keys and values listed above. It leaves SnapIns\{clsid} in place (and
 * returns S_FALSE) if foreign subkeys remain under it, and removes a global NodeTypes\{guid} only when
 * it has no subkeys and no other snap-in still names that node type. Unregistering a snap-in that is
 * not registered returns S_OK.
 * --------------------------------------------------------------------------------------------- */

typedef struct _MMCSNAPIN_NODETYPE
{
    const GUID *pGuid;
    LPCWSTR     pszName;        /* default value of the NodeTypes keys, required */
} MMCSNAPIN_NODETYPE;

/* Called before every registry write of a registration. A failure code makes that write count as
 * failed (a hook for tests and for progress reporting). */
typedef HRESULT (*MMCREGSTEPPROC)(void *pvContext, UINT uStep, LPCWSTR pszWhat);

typedef struct _MMCSNAPIN_REGINFO
{
    DWORD                     cbSize;                 /* sizeof(MMCSNAPIN_REGINFO) */
    const CLSID              *pClsid;                 /* required */
    LPCWSTR                   pszNameString;          /* NameString; this or the next one is required */
    LPCWSTR                   pszNameStringIndirect;  /* optional */
    const CLSID              *pAboutClsid;            /* optional: the ISnapinAbout class */
    LPCWSTR                   pszProvider;            /* optional */
    LPCWSTR                   pszVersion;             /* optional */
    BOOL                      bStandAlone;
    UINT                      cNodeTypes;
    const MMCSNAPIN_NODETYPE *pNodeTypes;
    MMCREGSTEPPROC            pfnStep;                /* optional */
    void                     *pvStepContext;
} MMCSNAPIN_REGINFO;

HRESULT MmcRegisterSnapin(HKEY hRoot, const MMCSNAPIN_REGINFO *pInfo);
HRESULT MmcUnregisterSnapin(HKEY hRoot, const MMCSNAPIN_REGINFO *pInfo);

/* COM class registration with the same guarantees: hRoot\Software\Classes\CLSID\{clsid}
 * (default value pszDescription) and its InprocServer32 key (default value pszDllPath,
 * ThreadingModel pszThreadingModel, "Apartment" when NULL). */
HRESULT MmcRegisterComClass(HKEY hRoot, REFCLSID rclsid, LPCWSTR pszDescription,
                            LPCWSTR pszDllPath, LPCWSTR pszThreadingModel);
HRESULT MmcUnregisterComClass(HKEY hRoot, REFCLSID rclsid);

/* ------------------------------------------------------------------------------------------------
 * Data object
 *
 * Answers the registered clipboard formats CCF_NODETYPE (the node type GUID), CCF_SZNODETYPE
 * (the same as a string), CCF_DISPLAY_NAME (a wide string) and CCF_SNAPIN_CLASSID (the snap-in CLSID),
 * through GetDataHere and GetData with TYMED_HGLOBAL. Further formats can be added with AddFormat.
 * --------------------------------------------------------------------------------------------- */

typedef struct _MMCDATAOBJECT_INFO
{
    MMC_COOKIE         cookie;
    DATA_OBJECT_TYPES  type;           /* CCT_SCOPE, CCT_RESULT, CCT_SNAPIN_MANAGER */
    GUID               nodeType;
    CLSID              snapinClsid;
    LPCWSTR            pszDisplayName; /* optional; without it CCF_DISPLAY_NAME is not offered */
} MMCDATAOBJECT_INFO;

/* The registered clipboard format of one of the CCF_* names (RegisterClipboardFormatW). */
UINT MmcClipFormat(LPCWSTR pszName);

class CMmcDataObject : public IDataObject
{
public:
    /* The new object has a reference count of 1. */
    static HRESULT Create(const MMCDATAOBJECT_INFO *pInfo, CMmcDataObject **ppObject);

    /* The object behind an IDataObject that this class created (no AddRef), else NULL.
     * Only objects of the same module can be recognised. */
    static CMmcDataObject *FromDataObject(IDataObject *pDataObject);

    MMC_COOKIE Cookie() const { return m_Info.cookie; }
    DATA_OBJECT_TYPES Type() const { return m_Info.type; }
    const GUID &NodeType() const { return m_Info.nodeType; }
    const CLSID &SnapinClsid() const { return m_Info.snapinClsid; }
    LPCWSTR DisplayName() const { return m_pszDisplayName; }
    HRESULT SetDisplayName(LPCWSTR pszName);

    /* A further format: a copy of cbData bytes under a registered clipboard format. */
    HRESULT AddFormat(UINT cf, const void *pvData, ULONG cbData);

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    /* IDataObject */
    STDMETHODIMP GetData(FORMATETC *pformatetcIn, STGMEDIUM *pmedium);
    STDMETHODIMP GetDataHere(FORMATETC *pformatetc, STGMEDIUM *pmedium);
    STDMETHODIMP QueryGetData(FORMATETC *pformatetc);
    STDMETHODIMP GetCanonicalFormatEtc(FORMATETC *pformatectIn, FORMATETC *pformatetcOut);
    STDMETHODIMP SetData(FORMATETC *pformatetc, STGMEDIUM *pmedium, BOOL fRelease);
    STDMETHODIMP EnumFormatEtc(DWORD dwDirection, IEnumFORMATETC **ppenumFormatEtc);
    STDMETHODIMP DAdvise(FORMATETC *pformatetc, DWORD advf, IAdviseSink *pAdvSink, DWORD *pdwConnection);
    STDMETHODIMP DUnadvise(DWORD dwConnection);
    STDMETHODIMP EnumDAdvise(IEnumSTATDATA **ppenumAdvise);

private:
    CMmcDataObject();
    virtual ~CMmcDataObject();

    struct EXTRAFORMAT
    {
        UINT   cf;
        BYTE  *pData;
        ULONG  cbData;
    };

    /* The bytes of a format: *ppData is either pointing into the object or into pbTemp. */
    BOOL GetFormatBytes(UINT cf, const void **ppData, ULONG *pcb, BYTE *pbTemp, ULONG cbTemp) const;
    HRESULT CheckFormat(const FORMATETC *pfe, UINT *pcf) const;
    UINT Formats(UINT *pcf, UINT cMax) const;

    LONG               m_cRef;
    MMCDATAOBJECT_INFO m_Info;
    LPWSTR             m_pszDisplayName;
    EXTRAFORMAT       *m_pExtra;
    UINT               m_cExtra;

    friend class CMmcFormatEnum;
};

/* True for the special data objects that a host passes instead of a real one (IS_SPECIAL_DATAOBJECT). */
BOOL MmcIsSpecialDataObject(IDataObject *pDataObject);

/* Read a CCF_* format of any snap-in's data object (GetDataHere into an HGLOBAL of the right size). */
HRESULT MmcGetDataObjectGuid(IDataObject *pDataObject, LPCWSTR pszFormatName, GUID *pGuid);
HRESULT MmcGetDataObjectString(IDataObject *pDataObject, LPCWSTR pszFormatName, WCHAR *pszBuffer, UINT cchBuffer);

/* ------------------------------------------------------------------------------------------------
 * ISnapinAbout
 *
 * Strings are returned allocated with CoTaskMemAlloc; bitmaps and the icon are new handles on every
 * call, for the caller to free.
 * --------------------------------------------------------------------------------------------- */

typedef struct _MMCABOUT_INFO
{
    LPCWSTR   pszDescription;
    LPCWSTR   pszProvider;
    LPCWSTR   pszVersion;
    HINSTANCE hInstance;        /* module of the resources below, may be NULL when none is set */
    UINT      idIcon;           /* RT_GROUP_ICON resource, 0 = none */
    UINT      idFolderSmall;    /* RT_BITMAP resources, 0 = none */
    UINT      idFolderSmallOpen;
    UINT      idFolderLarge;
    COLORREF  crMask;
} MMCABOUT_INFO;

class CMmcSnapinAbout : public ISnapinAbout
{
public:
    static HRESULT Create(const MMCABOUT_INFO *pInfo, REFIID riid, void **ppv);

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();

    /* ISnapinAbout */
    STDMETHODIMP GetSnapinDescription(LPOLESTR *lpDescription);
    STDMETHODIMP GetProvider(LPOLESTR *lpName);
    STDMETHODIMP GetSnapinVersion(LPOLESTR *lpVersion);
    STDMETHODIMP GetSnapinImage(HICON *hAppIcon);
    STDMETHODIMP GetStaticFolderImage(HBITMAP *hSmallImage, HBITMAP *hSmallImageOpen,
                                      HBITMAP *hLargeImage, COLORREF *cMask);

private:
    CMmcSnapinAbout();
    virtual ~CMmcSnapinAbout();

    LONG          m_cRef;
    MMCABOUT_INFO m_Info;
    LPWSTR        m_pszStrings;     /* the three strings, copied */
    LPCWSTR       m_pszDescription;
    LPCWSTR       m_pszProvider;
    LPCWSTR       m_pszVersion;
};

/* ------------------------------------------------------------------------------------------------
 * Menu table adapter
 * --------------------------------------------------------------------------------------------- */

typedef struct _MMCMENUENTRY
{
    UINT    idName;                     /* string resource of the item text; 0 = use pszName */
    LPCWSTR pszName;
    UINT    idStatus;                   /* status bar text, same rule */
    LPCWSTR pszStatus;
    LONG    lCommandID;
    LONG    lInsertionPointID;          /* CCM_INSERTIONPOINTID_*, or the command id of a submenu entry */
    LONG    fFlags;                     /* MF_GRAYED, MF_CHECKED, ... */
    LONG    fSpecialFlags;              /* CCM_SPECIAL_* */
    LPCWSTR pszLanguageIndependentName; /* optional, used through IContextMenuCallback2 */
} MMCMENUENTRY;

/*
 * Adds the entries of pTable that the host allows (*plInsertionAllowed, CCM_INSERTIONALLOWED_*) to
 * pCallback. An entry whose insertion point is not allowed is skipped, and so are the entries that
 * belong to a skipped submenu. IContextMenuCallback2 is used when the host offers it. Returns the first
 * failure of AddItem (the entries after it are not added) or S_OK; *pcAdded receives the number added.
 * plInsertionAllowed may be NULL (everything allowed).
 */
HRESULT MmcAddMenuEntries(HINSTANCE hInstance, IContextMenuCallback *pCallback, const MMCMENUENTRY *pTable,
                          UINT cEntries, const long *plInsertionAllowed, UINT *pcAdded);

/* The entry with lCommandID in pTable, or NULL. */
const MMCMENUENTRY *MmcFindMenuEntry(const MMCMENUENTRY *pTable, UINT cEntries, LONG lCommandID);
