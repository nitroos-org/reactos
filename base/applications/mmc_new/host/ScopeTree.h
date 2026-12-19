/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The scope tree of a console: the items of all snap-ins and the handles given out for them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

class CSnapinInstance;
class CScopeTree;

/* One item of the scope tree. Only the tree allocates and frees these; nothing outside keeps a pointer across a call into a snap-in. */
class CScopeNode
{
public:
    LONG_PTR Handle;            /* the HSCOPEITEM that snap-ins see */
    CSnapinInstance *Owner;     /* the snap-in that owns the item; NULL for a static node whose snap-in could not be loaded */
    CScopeNode *Parent;
    CScopeNode *FirstChild;
    CScopeNode *LastChild;
    CScopeNode *Prev;
    CScopeNode *Next;
    ULONG Depth;                /* 0 for the root */

    BOOL IsStatic;              /* inserted by the console, not by a snap-in; its cookie is 0 */
    CAtlStringW Name;           /* valid unless NameIsCallback */
    BOOL NameIsCallback;        /* the name comes from IComponentData::GetDisplayInfo */
    int Image;                  /* virtual index of the snap-in's image list, MMC_IMAGECALLBACK, or a host image index for a static node */
    int OpenImage;
    BOOL ImagesAreHostIndexes;  /* static node: Image and OpenImage are indexes of the console's own image list */
    int cChildren;              /* as given by the snap-in: non-zero shows an expansion button */
    MMC_COOKIE Cookie;
    BOOL ExpandedOnce;          /* MMCN_EXPAND has been sent (or is being sent) */
    void *Tag;                  /* for the program that embeds the tree (the console file node of a static node); never shown to a snap-in */

    CScopeNode()
        : Handle(0), Owner(NULL), Parent(NULL), FirstChild(NULL), LastChild(NULL), Prev(NULL), Next(NULL), Depth(0)
        , IsStatic(FALSE), NameIsCallback(FALSE), Image(0), OpenImage(0), ImagesAreHostIndexes(FALSE)
        , cChildren(0), Cookie(0), ExpandedOnce(FALSE), Tag(NULL)
    {
    }
};

/*
 * What the console program does for the scope tree. The tree calls these after it has changed its own state; the
 * implementation (the program, or a test) shows it. The functions must not call into a snap-in re-entrantly in a way
 * that deletes the node they were called for.
 */
class IScopeHost
{
public:
    virtual ~IScopeHost() { }

    /* The node is linked into the tree */
    virtual void NodeInserted(CScopeNode *pNode) { }
    /* Name, images or child count changed */
    virtual void NodeChanged(CScopeNode *pNode) { }
    /* The node is about to be freed; its children have been announced already */
    virtual void NodeDeleting(CScopeNode *pNode) { }
    /* A snap-in asks for the node to be expanded or collapsed visibly */
    virtual void NodeExpandRequest(CScopeNode *pNode, BOOL bExpand) { }
    /* A snap-in asks for the node to be selected */
    virtual void NodeSelectRequest(CScopeNode *pNode) { }

    /* A snap-in gave the console an icon for its scope tree. The icon is copied, not owned. Returns the image index or -1. */
    virtual int AddScopeIcon(HICON hIcon) { return -1; }
    /* A snap-in asks for its views to be updated */
    virtual HRESULT UpdateAllViews(IDataObject *pDataObject, LPARAM Data, LONG_PTR Hint) { return S_OK; }
    /* A snap-in asks for a new window on one of its nodes */
    virtual HRESULT NewWindow(CScopeNode *pNode, ULONG Options) { return E_NOTIMPL; }

    virtual HWND GetMainWindow() { return NULL; }
    virtual int ShowMessage(PCWSTR pszText, PCWSTR pszTitle, UINT uStyle) { return 0; }
    virtual void SetStatusText(PCWSTR pszText) { }
};

class CScopeTree
{
public:
    CScopeTree(IScopeHost *pHost);
    ~CScopeTree();

    IScopeHost *Host() const { return m_pHost; }
    void SetHost(IScopeHost *pHost) { m_pHost = pHost; }

    /* Lookup by handle. NULL for a handle that was never given out, is stale, or is garbage. */
    CScopeNode *Find(LONG_PTR Handle) const { return (CScopeNode *)m_Handles.Lookup(Handle); }
    ULONG Count() const { return m_Handles.Count(); }
    CScopeNode *Root() const { return m_pRoot; }

    /*
     * Console side: add a static node (cookie 0) below pParent (NULL for the root of the console).
     * Owner may be NULL (snap-in not loaded). Image and OpenImage are indexes of the console's image list.
     */
    HRESULT CreateStaticNode(CSnapinInstance *pOwner, CScopeNode *pParent, PCWSTR pszName,
                             int Image, int OpenImage, CScopeNode **ppNode);

    /* Snap-in side. Caller is the snap-in that makes the call; it may only touch its own nodes. */
    HRESULT InsertItem(CSnapinInstance *pCaller, SCOPEDATAITEM *pItem);
    HRESULT SetItem(CSnapinInstance *pCaller, const SCOPEDATAITEM *pItem);
    HRESULT GetItem(CSnapinInstance *pCaller, SCOPEDATAITEM *pItem);
    HRESULT DeleteItem(CSnapinInstance *pCaller, HSCOPEITEM hItem, BOOL bDeleteThis);
    HRESULT GetChildItem(CSnapinInstance *pCaller, HSCOPEITEM hItem, HSCOPEITEM *phChild, MMC_COOKIE *pCookie);
    HRESULT GetNextItem(CSnapinInstance *pCaller, HSCOPEITEM hItem, HSCOPEITEM *phNext, MMC_COOKIE *pCookie);
    HRESULT GetParentItem(CSnapinInstance *pCaller, HSCOPEITEM hItem, HSCOPEITEM *phParent, MMC_COOKIE *pCookie);

    /* Console side: the user renamed a static node */
    HRESULT RenameStaticNode(CScopeNode *pNode, PCWSTR pszName);

    /* Console side: delete a node (and with it everything below), announcing each node to the host */
    void DeleteNode(CScopeNode *pNode);
    /* Console side: delete the children of a node but keep the node */
    void DeleteChildren(CScopeNode *pNode);
    /* The snap-in is going away: delete every node it owns, children first. Static nodes it owned stay, without owner. */
    void DetachOwner(CSnapinInstance *pOwner);

    /* Display name and image of a node, asking the snap-in when the node says so. Falls back to an empty name / image 0. */
    void GetDisplayName(CScopeNode *pNode, CAtlStringW &Name);
    int GetImageIndex(CScopeNode *pNode, BOOL bOpen);

private:
    IScopeHost *m_pHost;
    CHandleTable m_Handles;
    CScopeNode *m_pRoot;

    CScopeNode *OwnedNode(CSnapinInstance *pCaller, LONG_PTR Handle) const;
    void Unlink(CScopeNode *pNode);
    void FreeNode(CScopeNode *pNode);
    void DeleteSubtree(CScopeNode *pNode, BOOL bDeleteSelf);
};
