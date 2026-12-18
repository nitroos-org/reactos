/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     One loaded snap-in (an IComponentData) and everything the console keeps for it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

class CConsoleObj;

/* Told when a snap-in instance is shut down, before anything of it is released */
class IInstanceObserver
{
public:
    virtual ~IInstanceObserver() { }
    virtual void InstanceShutdown(CSnapinInstance *pInstance) = 0;
};

/*
 * Lifetime: the host owns the instance (plain new / delete). The console objects handed to the snap-in are separate COM
 * objects with their own reference counts; Shutdown() disconnects them, so a snap-in that keeps a pointer past its
 * Destroy gets E_UNEXPECTED and never reaches freed host state.
 */
class CSnapinInstance
{
public:
    /* The snap-in is registered as a stand-alone snap-in (HKLM\SOFTWARE\Microsoft\MMC\SnapIns\{clsid}\StandAlone) */
    static BOOL IsRegisteredSnapin(REFCLSID Clsid);

    /*
     * Creates the snap-in object (CLSCTX_INPROC_SERVER only), but only for a registered snap-in. A console file can
     * name any CLSID; one that is not a registered snap-in gives REGDB_E_CLASSNOTREG and nothing is loaded.
     */
    static HRESULT Create(REFCLSID Clsid, CScopeTree *pTree, CSnapinInstance **ppInstance);

    ~CSnapinInstance();

    const CLSID &Clsid() const { return m_Clsid; }
    CScopeTree *Tree() const { return m_pTree; }
    IScopeHost *Host() const { return m_pTree->Host(); }
    BOOL IsShutdown() const { return m_bShutdown; }

    /* Hands the console objects to IComponentData::Initialize. Call once, before LoadState and Expand. */
    HRESULT Initialize();

    /* Persistence. NULL/0 means "no saved data": the snap-in gets InitNew. */
    HRESULT LoadState(const BYTE *pbData, SIZE_T cbData);
    /* S_OK: Bytes holds the data. S_FALSE: the snap-in has nothing to persist (no persist interface). */
    HRESULT SaveState(CByteBuf &Bytes);

    /* A snap-in that creates components (one per view) hands them over for release in the right order */
    HRESULT AddComponent(IComponent *pComponent);

    /*
     * One IComponent per view: IComponentData::CreateComponent. The instance keeps a reference of its own and
     * destroys the component at Shutdown; the caller gets a reference too. RemoveComponent: Destroy(0) and release
     * the instance's reference (the caller releases its own).
     */
    HRESULT CreateComponent(IComponent **ppComponent);
    HRESULT RemoveComponent(IComponent *pComponent);

    /* View console objects are disconnected with the instance; observers are told first */
    void RegisterConsole(CConsoleObj *pConsole);
    void ForgetConsole(CConsoleObj *pConsole);
    void AddObserver(IInstanceObserver *pObserver);
    void RemoveObserver(IInstanceObserver *pObserver);

    /* The snap-in's IExtendContextMenu (of the IComponentData); E_NOINTERFACE when it has none. The caller releases. */
    HRESULT QueryExtendContextMenu(IExtendContextMenu **ppExtend);

    /* The static node the console created for this snap-in */
    void SetStaticNode(LONG_PTR Handle) { m_StaticHandle = Handle; }
    LONG_PTR StaticNode() const { return m_StaticHandle; }

    /* Scope notifications. The node is found again by handle after every call into the snap-in. */
    HRESULT QueryDataObject(LONG_PTR Handle, IDataObject **ppDataObject);
    HRESULT Expand(LONG_PTR Handle);
    HRESULT RemoveChildren(LONG_PTR Handle);

    /* IComponentData::Destroy, Release, console objects disconnected. Safe to call twice. */
    void Shutdown();

    /* Called by the scope tree for items with callback names or images */
    HRESULT QueryDisplayName(LONG_PTR Handle, CAtlStringW &Name);
    HRESULT QueryImage(LONG_PTR Handle, BOOL bOpen, int *pIndex);

    /* The scope image list: virtual indexes of the snap-in to indexes of the console's list */
    HRESULT SetImage(int VirtualIndex, HICON hIcon);
    HRESULT SetImageStrip(HBITMAP hSmall, int StartIndex, COLORREF Mask);
    int MapImage(int VirtualIndex) const;

private:
    CSnapinInstance(REFCLSID Clsid, CScopeTree *pTree);

    CLSID m_Clsid;
    CScopeTree *m_pTree;
    IComponentData *m_pComponentData;
    CConsoleObj *m_pConsole;
    CPtrVec<IComponent> m_Components;
    CPtrVec<CConsoleObj> m_ViewConsoles;
    CPtrVec<IInstanceObserver> m_Observers;
    LONG_PTR m_StaticHandle;
    BOOL m_bInitialized;
    BOOL m_bShutdown;

    /* Persisted bytes as read from the console file; kept when the snap-in says it is not dirty */
    CByteBuf m_Cached;
    BOOL m_bHaveCache;

    int m_ImageMap[MMC_MAX_IMAGE_INDEX + 1];    /* virtual index -> console index, -1 when the snap-in never set it */

    HRESULT Notify(IDataObject *pDataObject, MMC_NOTIFY_TYPE Event, LPARAM Arg, LPARAM Param);
};
