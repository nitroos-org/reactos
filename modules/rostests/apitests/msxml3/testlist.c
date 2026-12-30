/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_AttributeEntities(void);
extern void func_DOMDocument(void);
extern void func_PersistMoniker(void);
extern void func_SchemaCache(void);
extern void func_UntrustedLoad(void);
extern void func_XPathFunc(void);
extern void func_XsltPolicy(void);
extern void func_XsltProcessor(void);

const struct test winetest_testlist[] =
{
    { "AttributeEntities", func_AttributeEntities },
    { "DOMDocument", func_DOMDocument },
    { "PersistMoniker", func_PersistMoniker },
    { "SchemaCache", func_SchemaCache },
    { "UntrustedLoad", func_UntrustedLoad },
    { "XPathFunc", func_XPathFunc },
    { "XsltPolicy", func_XsltPolicy },
    { "XsltProcessor", func_XsltProcessor },
    { 0, 0 }
};
