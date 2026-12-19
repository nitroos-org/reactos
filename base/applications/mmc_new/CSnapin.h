/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Retrieve / store information about a snapin
 * COPYRIGHT:   Copyright 2017-2019 Mark Jansen (mark.jansen@reactos.org)
 *              Copyright 2026 Eric Kohl (eric.kohl@reactos.org)
 */

#pragma once


// https://web.archive.org/web/20010614160959/msdn.microsoft.com/library/psdk/mmc/mmc12apx02_8jc5.htm
// https://msdn.microsoft.com/en-us/library/aa814846(v=vs.85).aspx


// https://msdn.microsoft.com/en-us/library/aa815510(v=vs.85).aspx
// MMC initializes a snap-in by calling the Initialize method of the IComponentData object.
// During initialization, IComponentData should query the console for its IConsoleNamespace and IConsole interfaces using
// the console's IUnknown interface pointer that is passed into the call to Initialize.
// The snap-in should then cache the returned pointers and use them for calling IConsoleNamespace and IConsole interface methods.


class CSnapin
{
private:
    UINT m_NodeId;
    CSnapinCacheEntry *m_CacheEntry;
    CAtlString m_DisplayName;

    /* The running snap-in behind this node (NULL: not a snap-in we can load, or not activated yet) and its static scope node */
    CSnapinInstance *m_pInstance;
    LONG_PTR m_StaticHandle;

    /* The persisted bytes of the snap-in as read from the console file; kept for a node whose snap-in cannot be loaded */
    CByteBuf m_State;

    void RemoveAllSubnodes();


public:
    CSnapin(CSnapinCacheEntry *CacheEntry, UINT NodeId, PWSTR displayName = NULL);
    ~CSnapin();

    const CAtlString& Name() const;
    const CAtlString& Provider() const;
    const CAtlString& Description() const;
    const CAtlString& Version() const;
    const CAtlString& DisplayName() const;

    void SetDisplayName(LPWSTR pszName);
    UINT GetNodeId();

    CAtlList<CSnapin*> m_SubNodes;

    CSnapinCacheEntry *CacheEntry();

    /*
     * Creates the static scope node for this console node and its sub nodes, and loads the snap-in behind each when it
     * is a registered snap-in. Does nothing for a node that is active already.
     */
    HRESULT Activate(CScopeTree *pTree, CScopeNode *pParent);
    /* Releases the snap-ins of this node and its sub nodes. The scope tree must still exist. */
    void Deactivate();
    LONG_PTR StaticHandle() const { return m_StaticHandle; }
    CSnapinInstance *Instance() const { return m_pInstance; }

    VOID SaveNode(MscFile *mscFile, IXMLDOMElement *pParentNode);

    static HRESULT ParseSnapin(CMainWnd *pMainWnd, MscFile *mscFile, IXMLDOMElement *pSnapinNode, CSnapin **ppSnapin, UINT Depth = 0);
};
