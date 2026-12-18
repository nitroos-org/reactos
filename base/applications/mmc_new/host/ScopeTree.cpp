/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The scope tree of a console: the items of all snap-ins and the handles given out for them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "hostpch.h"

#define SDI_POSITION_MASK   (SDI_PREVIOUS | SDI_NEXT | SDI_FIRST)
#define SDI_ATTRIBUTE_MASK  (SDI_STR | SDI_IMAGE | SDI_OPENIMAGE | SDI_STATE | SDI_PARAM | SDI_CHILDREN)

static BOOL
IsCallbackString(LPCWSTR psz)
{
    return (ULONG_PTR)psz == (ULONG_PTR)MMC_TEXTCALLBACK;
}

static BOOL
IsValidImageIndex(int Index)
{
    return Index == MMC_IMAGECALLBACK || (Index >= 0 && Index <= MMC_MAX_IMAGE_INDEX);
}

/* Copies a name given by a snap-in. The string belongs to the snap-in; the copy is bounded. */
static HRESULT
CopyName(LPCWSTR pszSource, CAtlStringW &Name)
{
    int Length = 0;

    while (Length < MMC_MAX_NAME_CHARS && pszSource[Length] != 0)
        Length++;

    PWSTR pBuffer = Name.GetBuffer(Length);
    if (pBuffer == NULL)
        return E_OUTOFMEMORY;

    memcpy(pBuffer, pszSource, Length * sizeof(WCHAR));
    Name.ReleaseBuffer(Length);
    return S_OK;
}


CScopeTree::CScopeTree(IScopeHost *pHost)
    : m_pHost(pHost)
    , m_pRoot(NULL)
{
}

CScopeTree::~CScopeTree()
{
    /* Whatever is left is freed without telling anyone: the host is going away with the tree */
    m_pHost = NULL;
    if (m_pRoot)
        DeleteSubtree(m_pRoot, TRUE);
}

CScopeNode *
CScopeTree::OwnedNode(CSnapinInstance *pCaller, LONG_PTR Handle) const
{
    CScopeNode *pNode = Find(Handle);

    if (pNode == NULL || pCaller == NULL || pNode->Owner != pCaller)
        return NULL;

    return pNode;
}

void
CScopeTree::Unlink(CScopeNode *pNode)
{
    if (pNode->Prev)
        pNode->Prev->Next = pNode->Next;
    else if (pNode->Parent)
        pNode->Parent->FirstChild = pNode->Next;

    if (pNode->Next)
        pNode->Next->Prev = pNode->Prev;
    else if (pNode->Parent)
        pNode->Parent->LastChild = pNode->Prev;

    if (pNode == m_pRoot)
        m_pRoot = NULL;

    pNode->Parent = pNode->Prev = pNode->Next = NULL;
}

void
CScopeTree::FreeNode(CScopeNode *pNode)
{
    m_Handles.Free(pNode->Handle);
    pNode->Handle = 0;
    delete pNode;
}

/* Deletes the children of pNode (and pNode when asked), depth first, announcing every node before it goes */
void
CScopeTree::DeleteSubtree(CScopeNode *pNode, BOOL bDeleteSelf)
{
    CScopeNode *pChild;

    while ((pChild = pNode->FirstChild) != NULL)
        DeleteSubtree(pChild, TRUE);

    if (bDeleteSelf)
    {
        if (m_pHost)
            m_pHost->NodeDeleting(pNode);

        Unlink(pNode);
        FreeNode(pNode);
    }
}

void
CScopeTree::DeleteNode(CScopeNode *pNode)
{
    if (pNode)
        DeleteSubtree(pNode, TRUE);
}

void
CScopeTree::DeleteChildren(CScopeNode *pNode)
{
    if (pNode)
        DeleteSubtree(pNode, FALSE);
}

/* A snap-in may only delete what it inserted itself: children owned by others (static nodes, extensions) stay. */
static void
DeleteOwnedChildren(CScopeTree *pTree, CScopeNode *pNode, CSnapinInstance *pOwner)
{
    CScopeNode *pChild = pNode->FirstChild;

    while (pChild)
    {
        CScopeNode *pNext = pChild->Next;

        if (pChild->Owner == pOwner && !pChild->IsStatic)
            pTree->DeleteNode(pChild);
        else
            DeleteOwnedChildren(pTree, pChild, pOwner);

        pChild = pNext;
    }
}

void
CScopeTree::DetachOwner(CSnapinInstance *pOwner)
{
    if (m_pRoot == NULL || pOwner == NULL)
        return;

    DeleteOwnedChildren(this, m_pRoot, pOwner);

    /* Static nodes of the owner stay but the snap-in behind them is gone */
    CScopeNode *pNode = m_pRoot;
    while (pNode)
    {
        if (pNode->Owner == pOwner)
            pNode->Owner = NULL;

        if (pNode->FirstChild)
            pNode = pNode->FirstChild;
        else
        {
            while (pNode && pNode->Next == NULL)
                pNode = pNode->Parent;
            if (pNode)
                pNode = pNode->Next;
        }
    }
}

HRESULT
CScopeTree::CreateStaticNode(CSnapinInstance *pOwner, CScopeNode *pParent, PCWSTR pszName,
                             int Image, int OpenImage, CScopeNode **ppNode)
{
    if (ppNode == NULL || pszName == NULL)
        return E_POINTER;

    *ppNode = NULL;

    if (pParent == NULL && m_pRoot != NULL)
        return E_UNEXPECTED;

    if (pParent != NULL && Find(pParent->Handle) != pParent)
        return E_INVALIDARG;

    ULONG Depth = pParent ? pParent->Depth + 1 : 0;
    if (Depth >= MMC_MAX_SCOPE_DEPTH)
        return E_INVALIDARG;

    if (m_Handles.Count() >= MMC_MAX_SCOPE_ITEMS)
        return E_OUTOFMEMORY;

    CScopeNode *pNode = new CScopeNode();
    if (pNode == NULL)
        return E_OUTOFMEMORY;

    HRESULT hr = CopyName(pszName, pNode->Name);
    if (FAILED(hr))
    {
        delete pNode;
        return hr;
    }

    pNode->Owner = pOwner;
    pNode->IsStatic = TRUE;
    pNode->Image = Image;
    pNode->OpenImage = OpenImage;
    pNode->ImagesAreHostIndexes = TRUE;
    pNode->cChildren = (pOwner != NULL) ? 1 : 0;    /* a snap-in may insert items when it is expanded */
    pNode->Cookie = 0;
    pNode->Depth = Depth;

    pNode->Handle = m_Handles.Allocate(pNode);
    if (pNode->Handle == 0)
    {
        delete pNode;
        return E_OUTOFMEMORY;
    }

    pNode->Parent = pParent;
    if (pParent)
    {
        pNode->Prev = pParent->LastChild;
        if (pParent->LastChild)
            pParent->LastChild->Next = pNode;
        else
            pParent->FirstChild = pNode;
        pParent->LastChild = pNode;
    }
    else
    {
        m_pRoot = pNode;
    }

    *ppNode = pNode;

    if (m_pHost)
        m_pHost->NodeInserted(pNode);

    return S_OK;
}

HRESULT
CScopeTree::RenameStaticNode(CScopeNode *pNode, PCWSTR pszName)
{
    if (pNode == NULL || pszName == NULL)
        return E_POINTER;

    if (Find(pNode->Handle) != pNode || !pNode->IsStatic)
        return E_INVALIDARG;

    CAtlStringW NewName;
    HRESULT hr = CopyName(pszName, NewName);
    if (FAILED(hr))
        return hr;

    pNode->Name = NewName;
    pNode->NameIsCallback = FALSE;

    if (m_pHost)
        m_pHost->NodeChanged(pNode);

    return S_OK;
}

HRESULT
CScopeTree::InsertItem(CSnapinInstance *pCaller, SCOPEDATAITEM *pItem)
{
    if (pItem == NULL)
        return E_POINTER;

    DWORD Mask = pItem->mask;
    if (Mask & ~(SDI_POSITION_MASK | SDI_ATTRIBUTE_MASK))
        return E_INVALIDARG;

    DWORD Position = Mask & SDI_POSITION_MASK;
    if (Position & (Position - 1))
        return E_INVALIDARG;    /* more than one of previous, next, first */

    CScopeNode *pRelative = OwnedNode(pCaller, pItem->relativeID);
    if (pRelative == NULL)
        return E_INVALIDARG;

    CScopeNode *pParent;
    CScopeNode *pBefore = NULL;     /* insert before this sibling; NULL appends */
    if (Position == 0)
    {
        pParent = pRelative;
    }
    else if (Position == SDI_FIRST)
    {
        pParent = pRelative;
        pBefore = pRelative->FirstChild;
    }
    else
    {
        pParent = pRelative->Parent;
        if (pParent == NULL || pParent->Owner != pCaller)
            return E_INVALIDARG;

        pBefore = (Position == SDI_NEXT) ? pRelative : pRelative->Next;
    }

    /* Validate everything before anything changes */
    if (pParent->Depth + 1 >= MMC_MAX_SCOPE_DEPTH)
        return E_INVALIDARG;

    int Image = 0, OpenImage = 0;
    if (Mask & SDI_IMAGE)
    {
        Image = pItem->nImage;
        if (!IsValidImageIndex(Image))
            return E_INVALIDARG;
    }

    OpenImage = Image;
    if (Mask & SDI_OPENIMAGE)
    {
        OpenImage = pItem->nOpenImage;
        if (!IsValidImageIndex(OpenImage))
            return E_INVALIDARG;
    }

    if (m_Handles.Count() >= MMC_MAX_SCOPE_ITEMS)
        return E_OUTOFMEMORY;

    CScopeNode *pNode = new CScopeNode();
    if (pNode == NULL)
        return E_OUTOFMEMORY;

    if ((Mask & SDI_STR) && pItem->displayname != NULL && !IsCallbackString(pItem->displayname))
    {
        HRESULT hr = CopyName(pItem->displayname, pNode->Name);
        if (FAILED(hr))
        {
            delete pNode;
            return hr;
        }
    }
    else
    {
        pNode->NameIsCallback = TRUE;
    }

    pNode->Owner = pCaller;
    pNode->Image = Image;
    pNode->OpenImage = OpenImage;
    /* An item that does not say otherwise may have children: only an explicit zero removes the expansion button */
    pNode->cChildren = (Mask & SDI_CHILDREN) ? (pItem->cChildren != 0) : 1;
    pNode->Cookie = (Mask & SDI_PARAM) ? (MMC_COOKIE)pItem->lParam : 0;
    pNode->Depth = pParent->Depth + 1;

    pNode->Handle = m_Handles.Allocate(pNode);
    if (pNode->Handle == 0)
    {
        delete pNode;
        return E_OUTOFMEMORY;
    }

    pNode->Parent = pParent;
    if (pBefore)
    {
        pNode->Next = pBefore;
        pNode->Prev = pBefore->Prev;
        if (pBefore->Prev)
            pBefore->Prev->Next = pNode;
        else
            pParent->FirstChild = pNode;
        pBefore->Prev = pNode;
    }
    else
    {
        pNode->Prev = pParent->LastChild;
        if (pParent->LastChild)
            pParent->LastChild->Next = pNode;
        else
            pParent->FirstChild = pNode;
        pParent->LastChild = pNode;
    }

    pItem->ID = (HSCOPEITEM)pNode->Handle;

    if (m_pHost)
        m_pHost->NodeInserted(pNode);

    return S_OK;
}

HRESULT
CScopeTree::SetItem(CSnapinInstance *pCaller, const SCOPEDATAITEM *pItem)
{
    if (pItem == NULL)
        return E_POINTER;

    DWORD Mask = pItem->mask;
    if (Mask & ~SDI_ATTRIBUTE_MASK)
        return E_INVALIDARG;    /* the position flags are for InsertItem only */

    CScopeNode *pNode = OwnedNode(pCaller, pItem->ID);
    if (pNode == NULL)
        return E_INVALIDARG;

    if ((Mask & SDI_IMAGE) && !IsValidImageIndex(pItem->nImage))
        return E_INVALIDARG;
    if ((Mask & SDI_OPENIMAGE) && !IsValidImageIndex(pItem->nOpenImage))
        return E_INVALIDARG;

    if (Mask & SDI_STR)
    {
        if (pItem->displayname != NULL && !IsCallbackString(pItem->displayname))
        {
            CAtlStringW NewName;
            HRESULT hr = CopyName(pItem->displayname, NewName);
            if (FAILED(hr))
                return hr;

            pNode->Name = NewName;
            pNode->NameIsCallback = FALSE;
        }
        else
        {
            pNode->NameIsCallback = TRUE;
        }
    }

    if (Mask & SDI_IMAGE)
    {
        pNode->Image = pItem->nImage;
        if (!(Mask & SDI_OPENIMAGE))
            pNode->OpenImage = pItem->nImage;
        pNode->ImagesAreHostIndexes = FALSE;
    }
    if (Mask & SDI_OPENIMAGE)
    {
        pNode->OpenImage = pItem->nOpenImage;
        pNode->ImagesAreHostIndexes = FALSE;
    }
    if (Mask & SDI_PARAM)
    {
        /* The cookie of a static node is 0 by definition; the console keeps it */
        if (!pNode->IsStatic)
            pNode->Cookie = (MMC_COOKIE)pItem->lParam;
    }
    if (Mask & SDI_CHILDREN)
        pNode->cChildren = (pItem->cChildren != 0);

    /* nState is ignored, as documented */

    if (m_pHost)
        m_pHost->NodeChanged(pNode);

    return S_OK;
}

HRESULT
CScopeTree::GetItem(CSnapinInstance *pCaller, SCOPEDATAITEM *pItem)
{
    if (pItem == NULL)
        return E_POINTER;

    DWORD Mask = pItem->mask;
    if (Mask & ~SDI_ATTRIBUTE_MASK)
        return E_INVALIDARG;

    CScopeNode *pNode = OwnedNode(pCaller, pItem->ID);
    if (pNode == NULL)
        return E_INVALIDARG;

    /* The name is not retrievable, as documented: displayname stays as it is */
    if (Mask & SDI_IMAGE)
        pItem->nImage = pNode->ImagesAreHostIndexes ? 0 : pNode->Image;
    if (Mask & SDI_OPENIMAGE)
        pItem->nOpenImage = pNode->ImagesAreHostIndexes ? 0 : pNode->OpenImage;
    if (Mask & SDI_STATE)
        pItem->nState = pNode->ExpandedOnce ? MMC_SCOPE_ITEM_STATE_EXPANDEDONCE : 0;
    if (Mask & SDI_PARAM)
        pItem->lParam = (LPARAM)pNode->Cookie;
    if (Mask & SDI_CHILDREN)
        pItem->cChildren = pNode->cChildren;

    return S_OK;
}

HRESULT
CScopeTree::DeleteItem(CSnapinInstance *pCaller, HSCOPEITEM hItem, BOOL bDeleteThis)
{
    CScopeNode *pNode = OwnedNode(pCaller, hItem);
    if (pNode == NULL)
        return E_INVALIDARG;

    /* The console owns the static node */
    if (bDeleteThis && pNode->IsStatic)
        return E_INVALIDARG;

    DeleteOwnedChildren(this, pNode, pCaller);

    if (bDeleteThis)
        DeleteNode(pNode);

    return S_OK;
}

HRESULT
CScopeTree::GetChildItem(CSnapinInstance *pCaller, HSCOPEITEM hItem, HSCOPEITEM *phChild, MMC_COOKIE *pCookie)
{
    if (phChild == NULL || pCookie == NULL)
        return E_POINTER;

    *phChild = 0;
    *pCookie = 0;

    CScopeNode *pNode = OwnedNode(pCaller, hItem);
    if (pNode == NULL)
        return E_INVALIDARG;

    CScopeNode *pChild = pNode->FirstChild;
    if (pChild)
    {
        *phChild = (HSCOPEITEM)pChild->Handle;
        /* The cookie of another snap-in's item is private to that snap-in */
        *pCookie = (pChild->Owner == pCaller) ? pChild->Cookie : 0;
    }

    return S_OK;
}

HRESULT
CScopeTree::GetNextItem(CSnapinInstance *pCaller, HSCOPEITEM hItem, HSCOPEITEM *phNext, MMC_COOKIE *pCookie)
{
    if (phNext == NULL || pCookie == NULL)
        return E_POINTER;

    *phNext = 0;
    *pCookie = 0;

    CScopeNode *pNode = OwnedNode(pCaller, hItem);
    if (pNode == NULL)
        return E_INVALIDARG;

    CScopeNode *pNext = pNode->Next;
    if (pNext)
    {
        *phNext = (HSCOPEITEM)pNext->Handle;
        *pCookie = (pNext->Owner == pCaller) ? pNext->Cookie : 0;
    }

    return S_OK;
}

HRESULT
CScopeTree::GetParentItem(CSnapinInstance *pCaller, HSCOPEITEM hItem, HSCOPEITEM *phParent, MMC_COOKIE *pCookie)
{
    if (phParent == NULL || pCookie == NULL)
        return E_POINTER;

    *phParent = 0;
    *pCookie = 0;

    CScopeNode *pNode = OwnedNode(pCaller, hItem);
    if (pNode == NULL)
        return E_INVALIDARG;

    CScopeNode *pParent = pNode->Parent;
    if (pParent)
    {
        *phParent = (HSCOPEITEM)pParent->Handle;
        *pCookie = (pParent->Owner == pCaller) ? pParent->Cookie : 0;
    }

    return S_OK;
}

void
CScopeTree::GetDisplayName(CScopeNode *pNode, CAtlStringW &Name)
{
    Name.Empty();

    if (pNode == NULL)
        return;

    if (!pNode->NameIsCallback)
    {
        Name = pNode->Name;
        return;
    }

    if (pNode->Owner)
        pNode->Owner->QueryDisplayName(pNode->Handle, Name);
}

int
CScopeTree::GetImageIndex(CScopeNode *pNode, BOOL bOpen)
{
    if (pNode == NULL)
        return 0;

    int Index = bOpen ? pNode->OpenImage : pNode->Image;

    if (pNode->ImagesAreHostIndexes)
        return Index;

    if (pNode->Owner == NULL)
        return 0;

    if (Index == MMC_IMAGECALLBACK)
    {
        if (FAILED(pNode->Owner->QueryImage(pNode->Handle, bOpen, &Index)))
            return 0;
    }

    return pNode->Owner->MapImage(Index);
}
