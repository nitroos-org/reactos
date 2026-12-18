/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Retrieve / store information about a snapin
 * COPYRIGHT:   Copyright 2017-2019 Mark Jansen (mark.jansen@reactos.org)
 *              Copyright 2026 Eric Kohl (eric.kohl@reactos.org)
 */

#include "precomp.h"

// https://web.archive.org/web/20010614160959/msdn.microsoft.com/library/psdk/mmc/mmc12apx02_8jc5.htm
// https://msdn.microsoft.com/en-us/library/aa814846(v=vs.85).aspx


// https://msdn.microsoft.com/en-us/library/aa815510(v=vs.85).aspx
// MMC initializes a snap-in by calling the Initialize method of the IComponentData object.
// During initialization, IComponentData should query the console for its IConsoleNamespace and IConsole interfaces using
// the console's IUnknown interface pointer that is passed into the call to Initialize.
// The snap-in should then cache the returned pointers and use them for calling IConsoleNamespace and IConsole interface methods.


/* A limit of the console file was hit: the whole file is refused, not just the node */
#define MMC_E_FILE_LIMIT HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE)

CSnapin::CSnapin(CSnapinCacheEntry *CacheEntry, UINT NodeId, PWSTR displayName)
    :m_CacheEntry(CacheEntry)
    ,m_pInstance(NULL)
    ,m_StaticHandle(0)
{
    m_NodeId = NodeId;
    if (displayName)
        m_DisplayName = displayName;
    else
        m_DisplayName = m_CacheEntry->Name();
}

CSnapin::~CSnapin()
{
    RemoveAllSubnodes();

    /* The scope tree has to be alive: the snap-in deletes its items while it is shut down */
    Deactivate();
}

const CAtlString& CSnapin::Name() const { return m_CacheEntry->Name(); }
const CAtlString& CSnapin::Provider() const { return m_CacheEntry->Provider(); }
const CAtlString& CSnapin::Description() const { return m_CacheEntry->Description(); }
const CAtlString& CSnapin::Version() const { return m_CacheEntry->Version(); }
const CAtlString& CSnapin::DisplayName() const { return m_DisplayName; }

void CSnapin::SetDisplayName(LPWSTR pszName)
{
    m_DisplayName = pszName;
}

UINT
CSnapin::GetNodeId()
{
    return m_NodeId;
}

CSnapinCacheEntry *CSnapin::CacheEntry()
{
    return m_CacheEntry;
}

void
CSnapin::RemoveAllSubnodes()
{
    CSnapin *SubNode;
    POSITION pos = m_SubNodes.GetHeadPosition();
    while (pos != NULL)
    {
        SubNode = (CSnapin*)m_SubNodes.GetNext(pos);
        if (SubNode)
            delete SubNode;
    }
    m_SubNodes.RemoveAll();
}

HRESULT
CSnapin::Activate(CScopeTree *pTree, CScopeNode *pParent)
{
    CScopeNode *pNode = NULL;
    HRESULT hr;

    if (pTree == NULL)
        return E_POINTER;

    if (m_StaticHandle != 0)
        return S_OK;

    /* The snap-in object. Anything that is not a registered snap-in stays a plain node. */
    CLSID Clsid;
    CSnapinInstance *pInstance = NULL;
    if (SUCCEEDED(CLSIDFromString((LPOLESTR)m_CacheEntry->GuidString().GetString(), &Clsid)))
    {
        hr = CSnapinInstance::Create(Clsid, pTree, &pInstance);
        if (FAILED(hr))
            DPRINT1("The snap-in %S was not created: 0x%lx\n", m_CacheEntry->GuidString().GetString(), hr);
    }

    hr = pTree->CreateStaticNode(pInstance, pParent, m_DisplayName.GetString(),
                                 m_CacheEntry->NormalImageIndex(), m_CacheEntry->OpenImageIndex(), &pNode);
    if (FAILED(hr))
    {
        delete pInstance;
        return hr;
    }

    pNode->Tag = this;
    m_StaticHandle = pNode->Handle;

    if (pInstance)
    {
        pInstance->SetStaticNode(m_StaticHandle);

        hr = pInstance->Initialize();
        if (SUCCEEDED(hr))
        {
            hr = pInstance->LoadState(m_State.Data(), m_State.Size());
            if (FAILED(hr))
                DPRINT1("Loading the data of the snap-in failed: 0x%x\n", hr);
            m_pInstance = pInstance;
        }
        else
        {
            DPRINT1("Initializing the snap-in failed: 0x%x\n", hr);
            delete pInstance;    /* shuts it down; the node stays, without an owner */
        }
    }

    /* The nodes below. A failing one does not stop the others. */
    POSITION pos = m_SubNodes.GetHeadPosition();
    while (pos != NULL)
    {
        CSnapin *SubNode = (CSnapin*)m_SubNodes.GetNext(pos);
        if (SubNode)
        {
            CScopeNode *pCurrent = pTree->Find(m_StaticHandle);
            if (pCurrent)
                SubNode->Activate(pTree, pCurrent);
        }
    }

    return S_OK;
}

void
CSnapin::Deactivate()
{
    POSITION pos = m_SubNodes.GetHeadPosition();
    while (pos != NULL)
    {
        CSnapin *SubNode = (CSnapin*)m_SubNodes.GetNext(pos);
        if (SubNode)
            SubNode->Deactivate();
    }

    if (m_pInstance)
    {
        /* keep what the snap-in would save, for a console that is saved after this */
        delete m_pInstance;
        m_pInstance = NULL;
    }

    m_StaticHandle = 0;
}

VOID
CSnapin::SaveNode(MscFile *mscFile, IXMLDOMElement *pParentNode)
{
    IXMLDOMElement *pNodeElement = NULL;
    IXMLDOMElement *pNodesElement = NULL;
    IXMLDOMElement *pStringElement = NULL;
    IXMLDOMElement *pBitmapsElement = NULL;
    IXMLDOMElement *pComponentDatasElement = NULL;
    IXMLDOMElement *pComponentDataElement = NULL;
    IXMLDOMElement *pComponentsElement = NULL;
    POSITION pos;
    CSnapin *SubNode;
    WCHAR szBuffer[32];
    HRESULT hr = S_OK;

    /* <Node ID="3" ImageIdx="0" CLSID="{C96401CC-0E17-11D3-885B-00C04F72C717}" Preload="true"> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"Node", pParentNode, &pNodeElement));
    _swprintf(szBuffer, L"%u", m_NodeId);
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ID", szBuffer, pNodeElement));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"ImageIdx", L"0", pNodeElement)); /* FIXME */
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"CLSID", CacheEntry()->GuidString().GetString(), pNodeElement));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"Preload", L"true", pNodeElement)); /* FIXME */

    /* <Nodes> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"Nodes", pNodeElement, &pNodesElement));
    pos = m_SubNodes.GetHeadPosition();
    while (pos != NULL)
    {
        SubNode = (CSnapin*)m_SubNodes.GetNext(pos);
        if (SubNode)
            SubNode->SaveNode(mscFile, pNodesElement);
    }
    SAFE_RELEASE(pNodesElement); /* </Nodes> */

    /* <String Name="Name" ID="2"/> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"String", pNodeElement, &pStringElement));
    CHK_HR(mscFile->CreateAndAddAttributeNode(L"Name", m_DisplayName.GetString(), pStringElement)); /* FIXME */
    SAFE_RELEASE(pStringElement); /* </String> */

    /* <Bitmaps> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"Bitmaps", pNodeElement, &pBitmapsElement));
/*
        <BinaryData Name="Small" BinaryRefIndex="3"/>
        <BinaryData Name="Large" BinaryRefIndex="4"/>
*/
    SAFE_RELEASE(pBitmapsElement); /* </Bitmaps> */

    /* <ComponentDatas> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"ComponentDatas", pNodeElement, &pComponentDatasElement));
    /* <ComponentData> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"ComponentData", pComponentDatasElement, &pComponentDataElement));
    /* The data of the snap-in, base64 in a Stream element (our own provisional layout) */
    {
        CByteBuf Bytes;
        CAtlStringW Encoded;
        BOOL bHaveBytes = FALSE;

        if (m_pInstance)
        {
            HRESULT hrState = m_pInstance->SaveState(Bytes);
            if (hrState == S_OK)
                bHaveBytes = TRUE;
            else if (FAILED(hrState) && m_State.Size() != 0)
                bHaveBytes = Bytes.Assign(m_State);    /* keep what was loaded rather than lose it */
        }
        else if (m_State.Size() != 0)
        {
            /* The snap-in could not be loaded: its data goes back into the file as it came */
            bHaveBytes = Bytes.Assign(m_State);
        }

        if (bHaveBytes)
        {
            IXMLDOMElement *pGuidElement = NULL;
            IXMLDOMElement *pStreamElement = NULL;

            CHK_HR(Base64Encode(Bytes.Data(), Bytes.Size(), Encoded));

            CHK_HR(mscFile->CreateAndAddElementNode(L"GUID", pComponentDataElement, &pGuidElement));
            hr = mscFile->CreateAndAddAttributeNode(L"Name", L"Snapin", pGuidElement);
            if (SUCCEEDED(hr))
                hr = mscFile->CreateAndAddTextNode(CacheEntry()->GuidString().GetString(), pGuidElement);
            SAFE_RELEASE(pGuidElement);
            CHK_HR(hr);

            CHK_HR(mscFile->CreateAndAddElementNode(L"Stream", pComponentDataElement, &pStreamElement));
            hr = mscFile->CreateAndAddTextNode(Encoded.GetString(), pStreamElement);
            SAFE_RELEASE(pStreamElement);
            CHK_HR(hr);
        }
    }

    SAFE_RELEASE(pComponentDataElement); /* </ComponentData> */
    SAFE_RELEASE(pComponentDatasElement); /* </ComponentDatas> */

    /* <Components /> */
    CHK_HR(mscFile->CreateAndAddElementNode(L"Components", pNodeElement, &pComponentsElement));
    SAFE_RELEASE(pComponentsElement); /* </Components> */

CleanUp:
    SAFE_RELEASE(pNodeElement); /* </Node> */
}

static BOOL
IsString(const VARIANT *pVariant)
{
    return V_VT(pVariant) == VT_BSTR && V_BSTR(pVariant) != NULL;
}

/* The data of the snap-in: ComponentDatas/ComponentData/Stream, base64 text */
static HRESULT
ParseSnapinState(MscFile *mscFile, IXMLDOMElement *pSnapinNode, CByteBuf &State)
{
    IXMLDOMElement *pDatasElement = NULL;
    IXMLDOMElement *pDataElement = NULL;
    IXMLDOMElement *pStreamElement = NULL;
    BSTR bstrText = NULL;
    HRESULT hr;

    State.Clear();

    hr = mscFile->GetElement(pSnapinNode, (LPWSTR)L"ComponentDatas", &pDatasElement);
    if (hr != S_OK)
        return S_OK;    /* no data: fine */

    hr = mscFile->GetElement(pDatasElement, (LPWSTR)L"ComponentData", &pDataElement);
    if (hr == S_OK)
        hr = mscFile->GetElement(pDataElement, (LPWSTR)L"Stream", &pStreamElement);

    if (hr == S_OK)
    {
        hr = pStreamElement->get_text(&bstrText);
        if (SUCCEEDED(hr) && bstrText != NULL)
        {
            /* Room for line breaks; the decoder enforces the limit on the decoded size */
            if (SysStringLen(bstrText) > 2 * (UINT)MMC_MAX_PERSIST_CHARS)
                hr = MMC_E_FILE_LIMIT;
            else
                hr = Base64Decode(bstrText, MMC_MAX_PERSIST_BYTES, State);

            if (FAILED(hr))
                State.Clear();
        }
        else
            hr = S_OK;
    }
    else
        hr = S_OK;

    SysFreeString(bstrText);

    if (pStreamElement)
        pStreamElement->Release();
    if (pDataElement)
        pDataElement->Release();
    if (pDatasElement)
        pDatasElement->Release();

    return hr;
}

HRESULT
CSnapin::ParseSnapin(CMainWnd *pMainWnd, MscFile *mscFile, IXMLDOMElement *pSnapinNode, CSnapin **ppSnapin, UINT Depth)
{
    VARIANT SnapinID, SnapinCLSID, SnapinDisplayName;
    IXMLDOMElement *pStringElement = NULL;
    IXMLDOMElement *pNodesElement = NULL;
    IXMLDOMNodeList *pChildList = NULL;
    PWSTR pwstr;
    CSnapinCacheEntry *pCacheEntry = NULL;
    CSnapin *pSnapin = NULL;
    UINT uSnapinId;
    HRESULT hr = S_OK;

    *ppSnapin = NULL;

    VariantInit(&SnapinID);
    VariantInit(&SnapinCLSID);
    VariantInit(&SnapinDisplayName);

    /* A console file is untrusted: nesting and the number of nodes are limited */
    if (Depth >= MMC_MAX_SCOPE_DEPTH || !pMainWnd->CountParsedNode())
        return MMC_E_FILE_LIMIT;

    /* Read the ID attribute */
    hr = mscFile->GetAttribute(pSnapinNode, (LPWSTR)L"ID", &SnapinID);
    if (hr != S_OK || !IsString(&SnapinID))
    {
        hr = E_INVALIDARG;
        goto done;
    }

    /* Read the CLSID attribute */
    hr = mscFile->GetAttribute(pSnapinNode, (LPWSTR)L"CLSID", &SnapinCLSID);
    if (hr != S_OK || !IsString(&SnapinCLSID))
    {
        hr = E_INVALIDARG;
        goto done;
    }

    /* FIXME: Read the ImageIdx attribute */
    /* FIXME: Read the Preload attribute */

    /* Open the String Element */
    hr = mscFile->GetElement(pSnapinNode, (LPWSTR)L"String", &pStringElement);
    if (hr != S_OK)
    {
        hr = E_INVALIDARG;
        goto done;
    }

    /* Read the Name attribute */
    hr = mscFile->GetAttribute(pStringElement, (LPWSTR)L"Name", &SnapinDisplayName);
    if (hr != S_OK || !IsString(&SnapinDisplayName))
    {
        hr = E_INVALIDARG;
        goto done;
    }

    /* FIXME: Use a string cache and the ID attribute instead of Name later */

    /* Only snap-ins that are registered as stand-alone snap-ins are in the cache. A console cannot name any other class. */
    pCacheEntry = pMainWnd->GetSnapinCacheEntryByGuid(V_BSTR(&SnapinCLSID));
    if (pCacheEntry == NULL)
    {
        hr = E_FAIL;
        goto done;
    }

    uSnapinId = (UINT)wcstoul(V_BSTR(&SnapinID), &pwstr, 10);
    pMainWnd->UpdateNextNodeId(uSnapinId);

    pSnapin = new CSnapin(pCacheEntry,
                          uSnapinId,
                          V_BSTR(&SnapinDisplayName));
    if (pSnapin == NULL)
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }

    /* Add the Snap-in to the temporary node map */
    pMainWnd->m_TempNodeMap->Add(uSnapinId, pSnapin);

    /* FIXME: Read the Bitmaps element */

    /* The data of the snap-in */
    hr = ParseSnapinState(mscFile, pSnapinNode, pSnapin->m_State);
    if (FAILED(hr))
        goto done;

    /* FIXME: Read the Component element */

    /* Get the Nodes element */
    hr = mscFile->GetElement(pSnapinNode, (LPWSTR)L"Nodes", &pNodesElement);
    if (hr != S_OK)
    {
        hr = S_OK;      /* a node without a Nodes element has no sub nodes */
        goto done;
    }

    hr = pNodesElement->get_childNodes(&pChildList);
    if (FAILED(hr))
        goto done;

    /* Parse Nodes Element and create Sub-Snapins */
    for (;;)
    {
        IXMLDOMNode *nextItem = NULL;
        DOMNodeType NodeType;
        BSTR NodeName = NULL;

        hr = pChildList->nextNode(&nextItem);
        if (hr != S_OK)
        {
            hr = S_OK;
            break;
        }

        if (nextItem->get_nodeType(&NodeType) == S_OK && NodeType == NODE_ELEMENT &&
            nextItem->get_baseName(&NodeName) == S_OK)
        {
            if (_wcsicmp(NodeName, L"Node") == 0)
            {
                CSnapin *pSubSnapin = NULL;
                HRESULT hrSub = ParseSnapin(pMainWnd, mscFile, (IXMLDOMElement *)nextItem, &pSubSnapin, Depth + 1);
                if (hrSub == MMC_E_FILE_LIMIT)
                {
                    hr = hrSub;
                }
                else if (hrSub == S_OK && pSubSnapin)
                {
                    pSnapin->m_SubNodes.AddTail(pSubSnapin);
                }
            }
            SysFreeString(NodeName);
        }

        nextItem->Release();

        if (hr == MMC_E_FILE_LIMIT)
            break;
    }

done:
    if (pChildList)
        pChildList->Release();

    if (pNodesElement)
        pNodesElement->Release();

    if (pStringElement)
        pStringElement->Release();

    VariantClear(&SnapinDisplayName);
    VariantClear(&SnapinCLSID);
    VariantClear(&SnapinID);

    if (FAILED(hr) && pSnapin)
    {
        /* Do not leave a dangling entry in the temporary map */
        pMainWnd->m_TempNodeMap->Remove(pSnapin->GetNodeId());
        delete pSnapin;
        pSnapin = NULL;
    }

    *ppSnapin = pSnapin;

    return hr;
}
