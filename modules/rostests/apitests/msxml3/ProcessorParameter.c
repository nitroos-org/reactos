/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The types of a value that an application gives to a parameter of an XSLT processor
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <stdio.h>
#include <windef.h>
#include <winbase.h>
#include <ole2.h>
#include <oleauto.h>
#include <msxml2.h>

static const CLSID s_FreeThreaded30 = { 0xF5078F33, 0xC551, 0x11D3, { 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21 } };
static const CLSID s_FreeThreaded60 = { 0x88D96A06, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } };
static const CLSID s_Template30 = { 0xF5078F36, 0xC551, 0x11D3, { 0x89, 0xB9, 0x00, 0x00, 0xF8, 0x1F, 0xE2, 0x21 } };
static const CLSID s_Template60 = { 0x88D96A08, 0xF192, 0x11D4, { 0xA6, 0x5F, 0x00, 0x40, 0x96, 0x32, 0x51, 0xE5 } };

static IXMLDOMDocument2 *NewDocument(const CLSID *Class, PCWSTR Xml)
{
    IXMLDOMDocument2 *Doc = NULL;
    VARIANT_BOOL Loaded = VARIANT_FALSE;
    BSTR Text;
    HRESULT hr;

    hr = CoCreateInstance(Class, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument2, (void **)&Doc);
    ok_hex(hr, S_OK);
    if (hr != S_OK)
        return NULL;
    Text = SysAllocString(Xml);
    IXMLDOMDocument2_loadXML(Doc, Text, &Loaded);
    SysFreeString(Text);
    ok(Loaded == VARIANT_TRUE, "The document is not loaded\n");
    return Doc;
}

static HRESULT AddParameter(IXSLProcessor *Processor, PCWSTR Name, VARIANT Value)
{
    BSTR Text = SysAllocString(Name);
    HRESULT hr = IXSLProcessor_addParameter(Processor, Text, Value, NULL);

    SysFreeString(Text);
    return hr;
}

/* Whatever comes of a value of another type: the parameters that have a text are not touched, and nothing is lost */
static void Test_Types(const CLSID *Document, const CLSID *TemplateClass)
{
    static const VARTYPE Types[] = { VT_I4, VT_R8, VT_BOOL, VT_DATE, VT_CY };
    IXMLDOMDocument2 *Sheet, *Input;
    IXSLProcessor *Processor = NULL;
    IXSLTemplate *Template = NULL;
    VARIANT_BOOL Done = VARIANT_FALSE;
    VARIANT Value;
    WCHAR Name[10];
    HRESULT hr;
    UINT i;

    Sheet = NewDocument(Document, L"<xsl:stylesheet version='1.0' xmlns:xsl='http://www.w3.org/1999/XSL/Transform'>"
                                  L"<xsl:output method='text'/><xsl:param name='p' select=\"'default'\"/>"
                                  L"<xsl:template match='/'><xsl:value-of select='$p'/></xsl:template></xsl:stylesheet>");
    Input = NewDocument(Document, L"<r/>");
    hr = CoCreateInstance(TemplateClass, NULL, CLSCTX_INPROC_SERVER, &IID_IXSLTemplate, (void **)&Template);
    ok_hex(hr, S_OK);
    if (!Sheet || !Input || !Template)
        return;
    hr = IXSLTemplate_putref_stylesheet(Template, (IXMLDOMNode *)Sheet);
    ok_hex(hr, S_OK);
    hr = IXSLTemplate_createProcessor(Template, &Processor);
    ok_hex(hr, S_OK);
    if (hr != S_OK)
        return;
    V_VT(&Value) = VT_DISPATCH;
    V_DISPATCH(&Value) = (IDispatch *)Input;
    hr = IXSLProcessor_put_input(Processor, Value);
    ok_hex(hr, S_OK);

    V_VT(&Value) = VT_BSTR;
    V_BSTR(&Value) = SysAllocString(L"given");
    hr = AddParameter(Processor, L"p", Value);
    ok_hex(hr, S_OK);
    VariantClear(&Value);

    for (i = 0; i < 100; i++)
    {
        swprintf(Name, _countof(Name), L"n%u", i);
        ZeroMemory(&Value, sizeof(Value));
        V_VT(&Value) = Types[i % _countof(Types)];
        AddParameter(Processor, Name, Value);
    }

    hr = IXSLProcessor_transform(Processor, &Done);
    ok_hex(hr, S_OK);
    VariantInit(&Value);
    hr = IXSLProcessor_get_output(Processor, &Value);
    ok(hr == S_OK && V_VT(&Value) == VT_BSTR, "output 0x%lx, type %u\n", hr, V_VT(&Value));
    if (V_VT(&Value) == VT_BSTR)
        ok(!lstrcmpW(V_BSTR(&Value), L"given"), "output %S\n", V_BSTR(&Value));
    VariantClear(&Value);

    IXSLProcessor_Release(Processor);
    IXSLTemplate_Release(Template);
    IXMLDOMDocument2_Release(Input);
    IXMLDOMDocument2_Release(Sheet);
}

START_TEST(ProcessorParameter)
{
    CoInitialize(NULL);
    Test_Types(&s_FreeThreaded30, &s_Template30);
    Test_Types(&s_FreeThreaded60, &s_Template60);
    CoUninitialize();
}
