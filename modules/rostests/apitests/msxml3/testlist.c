/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_AppendChild(void);
extern void func_AttributeEntities(void);
extern void func_AttributeTypedValue(void);
extern void func_BoundsCheck(void);
extern void func_DOMDocument(void);
extern void func_DOMSelection(void);
extern void func_ExternalEntity(void);
extern void func_LoadDocumentObject(void);
extern void func_NamespaceManager(void);
extern void func_NodeInterface(void);
extern void func_NodeOfCaller(void);
extern void func_PersistMoniker(void);
extern void func_ProcessorParameter(void);
extern void func_SaxAttributes(void);
extern void func_SaxEntities(void);
extern void func_SchemaCache(void);
extern void func_UntrustedLoad(void);
extern void func_XPathFunc(void);
extern void func_XmlCatalog(void);
extern void func_XsltPolicy(void);
extern void func_XsltProcessor(void);

const struct test winetest_testlist[] =
{
    { "AppendChild", func_AppendChild },
    { "AttributeEntities", func_AttributeEntities },
    { "AttributeTypedValue", func_AttributeTypedValue },
    { "BoundsCheck", func_BoundsCheck },
    { "DOMDocument", func_DOMDocument },
    { "DOMSelection", func_DOMSelection },
    { "ExternalEntity", func_ExternalEntity },
    { "LoadDocumentObject", func_LoadDocumentObject },
    { "NamespaceManager", func_NamespaceManager },
    { "NodeInterface", func_NodeInterface },
    { "NodeOfCaller", func_NodeOfCaller },
    { "PersistMoniker", func_PersistMoniker },
    { "ProcessorParameter", func_ProcessorParameter },
    { "SaxAttributes", func_SaxAttributes },
    { "SaxEntities", func_SaxEntities },
    { "SchemaCache", func_SchemaCache },
    { "UntrustedLoad", func_UntrustedLoad },
    { "XPathFunc", func_XPathFunc },
    { "XmlCatalog", func_XmlCatalog },
    { "XsltPolicy", func_XsltPolicy },
    { "XsltProcessor", func_XsltProcessor },
    { 0, 0 }
};
