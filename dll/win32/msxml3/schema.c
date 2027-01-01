/*
 * Schema cache implementation
 *
 * Copyright 2007 Huw Davies
 * Copyright 2010 Adam Martinson for CodeWeavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#define COBJMACROS

#include <assert.h>
#include <stdarg.h>
#include <libxml/xmlerror.h>
#include <libxml/tree.h>
#include <libxml/xmlschemas.h>
#include <libxml/schemasInternals.h>
#include <libxml/hash.h>
#include <libxml/parser.h>
#include <libxml/parserInternals.h>
#include <libxml/xmlIO.h>
#include <libxml/xmlversion.h>
#include <libxml/uri.h>
#include <libxml/xpath.h>
#include <libxml/xmlsave.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "ole2.h"
#include "msxml6.h"
#include "objsafe.h"

#include "wine/debug.h"

#include "msxml_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(msxml);

/* We use a chained hashtable, which can hold any number of schemas
 * TODO: grow/shrink hashtable depending on load factor
 * TODO: implement read-only where appropriate
 */

/* This is just the number of buckets, should be prime */
#define DEFAULT_HASHTABLE_SIZE 17

xmlDocPtr XDR_to_XSD_doc(xmlDocPtr xdr_doc, xmlChar const* nsURI);

static const xmlChar XSD_schema[] = "schema";
static const xmlChar XSD_nsURI[] = "http://www.w3.org/2001/XMLSchema";
static const xmlChar XDR_schema[] = "Schema";
static const xmlChar XDR_nsURI[] = "urn:schemas-microsoft-com:xml-data";
static const xmlChar DT_nsURI[] = "urn:schemas-microsoft-com:datatypes";

static xmlChar *        datatypes_src;
static int              datatypes_len;
static HGLOBAL          datatypes_handle;
static HRSRC            datatypes_rsrc;
static xmlSchemaPtr     datatypes_schema;

static const WCHAR      emptyW[] = {0};

/* Supported types:
 * msxml3 - XDR only
 * msxml4 - XDR & XSD
 * msxml5 - XDR & XSD
 * mxsml6 - XSD only
 *
 * CacheType_NS is a special type used for read-only collection build with
 * IXMLDOMDocument2::namespaces()
 */
typedef enum  {
    CacheEntryType_Invalid,
    CacheEntryType_XDR,
    CacheEntryType_XSD,
    CacheEntryType_NS
} CacheEntryType;

typedef struct
{
    DispatchEx dispex;
    IXMLDOMSchemaCollection2 IXMLDOMSchemaCollection2_iface;
    IObjectWithSite IObjectWithSite_iface;
    IObjectSafety IObjectSafety_iface;
    LONG refcount;

    IUnknown *site;
    struct load_origin origin; /* the safety options, and the address of the page that the site is in */

    MSXML_VERSION version;
    xmlHashTablePtr cache;
    xmlChar **uris;
    int allocated;
    int count;

    VARIANT_BOOL validateOnLoad;
    int read_only;

    /* schemas that were added while validateOnLoad was off, not compiled yet */
    struct pending_schema *pending;
    int pending_count;
    BOOL pending_changed; /* something was added or removed since they were tried */
    BOOL pending_compile; /* they are being compiled, one may use another */

    /* Validating a document compiles what waits. Protects that, and the collection while it changes */
    CRITICAL_SECTION cs;
} schema_cache;

struct pending_schema
{
    xmlChar *uri;
    xmlDocPtr doc;
};

typedef struct
{
    CacheEntryType type;
    xmlSchemaPtr schema;
    xmlDocPtr doc;
    LONG ref;
    BOOL linked; /* it does not compile without other schemas of the collection */
} cache_entry;

/* Scheme of the locations given to imports that are resolved from the collection */
#define CACHE_URI_PREFIX "msxml-schema-cache:"

/* What the entity loader needs while a schema is compiled, per thread */
typedef struct
{
    schema_cache *cache;
    const xmlChar *target_ns; /* namespace of the schema that is compiled */
} import_context;

static DWORD import_context_tls = TLS_OUT_OF_INDEXES;

static const tid_t schema_cache_se_tids[] = {
    IXMLDOMSchemaCollection_tid,
    IXMLDOMSchemaCollection2_tid,
    NULL_tid
};

/* datatypes lookup stuff
 * generated with help from gperf */
#define DT_MIN_STR_LEN 2
#define DT_MAX_STR_LEN 11
#define DT_MIN_HASH_VALUE 2
#define DT_MAX_HASH_VALUE 115

static const BYTE hash_assoc_values[] =
{
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116,  10, 116, 116,  55,
     45, 116,   5, 116,   0, 116,   0, 116, 116, 116,
    116, 116, 116, 116, 116,   5,   0,   0,  20,   0,
      0,  10,   0,   0, 116,   0,   0,   0,  15,   5,
    116, 116,  10,   0,   0,   0, 116, 116,   0,   0,
     10, 116, 116, 116, 116, 116, 116,   5,   0,   0,
     20,   0,   0,  10,   0,   0, 116,   0,   0,   0,
     15,   5, 116, 116,  10,   0,   0,   0, 116, 116,
      0,   0,  10, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116, 116, 116, 116, 116,
    116, 116, 116, 116, 116, 116
};

static void LIBXML2_LOG_CALLBACK parser_error(void* ctx, char const* msg, ...)
{
    va_list ap;
    va_start(ap, msg);
    LIBXML2_CALLBACK_ERR(Schema_parse, msg, ap);
    va_end(ap);
}

static void LIBXML2_LOG_CALLBACK parser_warning(void* ctx, char const* msg, ...)
{
    va_list ap;
    va_start(ap, msg);
    LIBXML2_CALLBACK_WARN(Schema_parse, msg, ap);
    va_end(ap);
}

static void parser_serror(void* ctx, const xmlError* err)
{
    LIBXML2_CALLBACK_SERROR(Schema_parse, err);
}

static inline xmlSchemaPtr Schema_parse(xmlSchemaParserCtxtPtr spctx)
{
    TRACE("(%p)\n", spctx);

    xmlSchemaSetParserErrors(spctx, parser_error, parser_warning, NULL);
    xmlSchemaSetParserStructuredErrors(spctx, parser_serror, NULL);
    return xmlSchemaParse(spctx);
}

static void LIBXML2_LOG_CALLBACK validate_error(void* ctx, char const* msg, ...)
{
    va_list ap;
    va_start(ap, msg);
    LIBXML2_CALLBACK_ERR(Schema_validate_tree, msg, ap);
    va_end(ap);
}

static void LIBXML2_LOG_CALLBACK validate_warning(void* ctx, char const* msg, ...)
{
    va_list ap;
    va_start(ap, msg);
    LIBXML2_CALLBACK_WARN(Schema_validate_tree, msg, ap);
    va_end(ap);
}

static void validate_serror(void* ctx, const xmlError* err)
{
    LONG *errors = ctx;

    if (errors && err->level >= XML_ERR_ERROR)
        ++*errors;
    LIBXML2_CALLBACK_SERROR(Schema_validate_tree, err);
}

static HRESULT schema_cache_get_item(IUnknown *iface, LONG index, VARIANT *item)
{
    V_VT(item) = VT_BSTR;
    return IXMLDOMSchemaCollection2_get_namespaceURI((IXMLDOMSchemaCollection2*)iface, index, &V_BSTR(item));
}

static const struct enumvariant_funcs schemacache_enumvariant = {
    schema_cache_get_item,
    NULL
};

static inline HRESULT Schema_validate_tree(xmlSchemaPtr schema, xmlNodePtr tree, LONG *errors)
{
    xmlSchemaValidCtxtPtr svctx;
    int err;

    TRACE("(%p, %p)\n", schema, tree);
    svctx = xmlSchemaNewValidCtxt(schema);
    xmlSchemaSetValidErrors(svctx, validate_error, validate_warning, NULL);
    xmlSchemaSetValidStructuredErrors(svctx, validate_serror, errors);

    if (tree->type == XML_DOCUMENT_NODE)
        err = xmlSchemaValidateDoc(svctx, (xmlDocPtr)tree);
    else
        err = xmlSchemaValidateOneElement(svctx, tree);

    xmlSchemaFreeValidCtxt(svctx);
    return err? S_FALSE : S_OK;
}

static DWORD dt_hash(xmlChar const* str, int len /* calculated if -1 */)
{
    DWORD hval = (len == -1)? xmlStrlen(str) : len;

    switch (hval)
    {
        default:
            hval += hash_assoc_values[str[10]];
            /*FALLTHROUGH*/
        case 10:
            hval += hash_assoc_values[str[9]];
            /*FALLTHROUGH*/
        case 9:
            hval += hash_assoc_values[str[8]];
            /*FALLTHROUGH*/
        case 8:
            hval += hash_assoc_values[str[7]];
            /*FALLTHROUGH*/
        case 7:
            hval += hash_assoc_values[str[6]];
            /*FALLTHROUGH*/
        case 6:
            hval += hash_assoc_values[str[5]];
            /*FALLTHROUGH*/
        case 5:
            hval += hash_assoc_values[str[4]];
            /*FALLTHROUGH*/
        case 4:
            hval += hash_assoc_values[str[3]];
            /*FALLTHROUGH*/
        case 3:
            hval += hash_assoc_values[str[2]];
            /*FALLTHROUGH*/
        case 2:
            hval += hash_assoc_values[str[1]];
            /*FALLTHROUGH*/
        case 1:
            hval += hash_assoc_values[str[0]];
            break;
    }
    return hval;
}

static DWORD dt_hash_bstr(OLECHAR const* bstr, int len /* calculated if -1 */)
{
    DWORD hval = (len == -1)? lstrlenW(bstr) : len;

    switch (hval)
    {
        default:
            hval += (bstr[10] & 0xFF00)? 116 : hash_assoc_values[bstr[10]];
            /*FALLTHROUGH*/
        case 10:
            hval += (bstr[9] & 0xFF00)? 116 : hash_assoc_values[bstr[9]];
            /*FALLTHROUGH*/
        case 9:
            hval += (bstr[8] & 0xFF00)? 116 : hash_assoc_values[bstr[8]];
            /*FALLTHROUGH*/
        case 8:
            hval += (bstr[7] & 0xFF00)? 116 : hash_assoc_values[bstr[7]];
            /*FALLTHROUGH*/
        case 7:
            hval += (bstr[6] & 0xFF00)? 116 : hash_assoc_values[bstr[6]];
            /*FALLTHROUGH*/
        case 6:
            hval += (bstr[5] & 0xFF00)? 116 : hash_assoc_values[bstr[5]];
            /*FALLTHROUGH*/
        case 5:
            hval += (bstr[4] & 0xFF00)? 116 : hash_assoc_values[bstr[4]];
            /*FALLTHROUGH*/
        case 4:
            hval += (bstr[3] & 0xFF00)? 116 : hash_assoc_values[bstr[3]];
            /*FALLTHROUGH*/
        case 3:
            hval += (bstr[2] & 0xFF00)? 116 : hash_assoc_values[bstr[2]];
            /*FALLTHROUGH*/
        case 2:
            hval += (bstr[1] & 0xFF00)? 116 : hash_assoc_values[bstr[1]];
            /*FALLTHROUGH*/
        case 1:
            hval += (bstr[0] & 0xFF00)? 116 : hash_assoc_values[bstr[0]];
            break;
    }
    return hval;
}

#define DT_ENTRY(name) { name, L##name }
static const struct
{
    xmlChar x[16];
    WCHAR w[16];
}
DT_string_table[LAST_DT] =
{
    DT_ENTRY("bin.base64"),
    DT_ENTRY("bin.hex"),
    DT_ENTRY("boolean"),
    DT_ENTRY("char"),
    DT_ENTRY("date"),
    DT_ENTRY("date.tz"),
    DT_ENTRY("dateTime"),
    DT_ENTRY("dateTime.tz"),
    DT_ENTRY("entity"),
    DT_ENTRY("entities"),
    DT_ENTRY("enumeration"),
    DT_ENTRY("fixed.14.4"),
    DT_ENTRY("float"),
    DT_ENTRY("i1"),
    DT_ENTRY("i2"),
    DT_ENTRY("i4"),
    DT_ENTRY("i8"),
    DT_ENTRY("id"),
    DT_ENTRY("idref"),
    DT_ENTRY("idrefs"),
    DT_ENTRY("int"),
    DT_ENTRY("nmtoken"),
    DT_ENTRY("nmtokens"),
    DT_ENTRY("notation"),
    DT_ENTRY("number"),
    DT_ENTRY("r4"),
    DT_ENTRY("r8"),
    DT_ENTRY("string"),
    DT_ENTRY("time"),
    DT_ENTRY("time.tz"),
    DT_ENTRY("ui1"),
    DT_ENTRY("ui2"),
    DT_ENTRY("ui4"),
    DT_ENTRY("ui8"),
    DT_ENTRY("uri"),
    DT_ENTRY("uuid"),
};
#undef DT_ENTRY

static const XDR_DT DT_lookup_table[] =
{
    -1, -1,
    DT_I8,
    DT_UI8,
    DT_TIME,
    -1, -1,
    DT_I4,
    DT_UI4,
    -1, -1, -1,
    DT_R8,
    DT_URI,
    -1,
    DT_FLOAT,
    -1,
    DT_R4,
    DT_INT,
    DT_CHAR,
    -1,
    DT_ENTITY,
    DT_ID,
    DT_ENTITIES,
    DT_UUID,
    -1, -1,
    DT_TIME_TZ,
    -1,
    DT_DATE,
    -1,
    DT_NUMBER,
    DT_BIN_HEX,
    DT_DATETIME,
    -1,
    DT_IDREF,
    DT_IDREFS,
    DT_BOOLEAN,
    -1, -1, -1,
    DT_STRING,
    DT_NMTOKEN,
    DT_NMTOKENS,
    -1,
    DT_BIN_BASE64,
    -1,
    DT_I2,
    DT_UI2,
    -1, -1, -1,
    DT_DATE_TZ,
    DT_NOTATION,
    -1, -1,
    DT_DATETIME_TZ,
    DT_I1,
    DT_UI1,
    -1, -1,
    DT_ENUMERATION,
    -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1,
    DT_FIXED_14_4
};

XDR_DT str_to_dt(xmlChar const* str, int len /* calculated if -1 */)
{
    DWORD hash = dt_hash(str, len);
    XDR_DT dt = DT_INVALID;

    if (hash <= DT_MAX_HASH_VALUE)
        dt = DT_lookup_table[hash];

    if (dt != DT_INVALID && xmlStrcasecmp(str, DT_string_table[dt].x) == 0)
        return dt;

    return DT_INVALID;
}

XDR_DT bstr_to_dt(OLECHAR const* bstr, int len /* calculated if -1 */)
{
    DWORD hash = dt_hash_bstr(bstr, len);
    XDR_DT dt = DT_INVALID;

    if (hash <= DT_MAX_HASH_VALUE)
        dt = DT_lookup_table[hash];

    if (dt != DT_INVALID && wcsicmp(bstr, DT_string_table[dt].w) == 0)
        return dt;

    return DT_INVALID;
}

xmlChar const* dt_to_str(XDR_DT dt)
{
    if (dt == DT_INVALID)
        return NULL;

    return DT_string_table[dt].x;
}

OLECHAR const* dt_to_bstr(XDR_DT dt)
{
    if (dt == DT_INVALID)
        return NULL;

    return DT_string_table[dt].w;
}

const char* debugstr_dt(XDR_DT dt)
{
    return debugstr_a(dt != DT_INVALID ? (const char*)DT_string_table[dt].x : NULL);
}

HRESULT dt_validate(XDR_DT dt, const WCHAR *contentW)
{
    xmlDocPtr tmp_doc;
    xmlChar *content;
    xmlNodePtr node;
    xmlNsPtr ns;
    HRESULT hr;

    TRACE("(dt:%s, %s)\n", debugstr_dt(dt), debugstr_w(contentW));

    if (!datatypes_schema)
    {
        xmlSchemaParserCtxtPtr spctx;
        assert(datatypes_src != NULL);
        spctx = xmlSchemaNewMemParserCtxt((char const*)datatypes_src, datatypes_len);
        datatypes_schema = Schema_parse(spctx);
        xmlSchemaFreeParserCtxt(spctx);
    }

    switch (dt)
    {
        case DT_INVALID:
            return E_FAIL;
        case DT_BIN_BASE64:
        case DT_BIN_HEX:
        case DT_BOOLEAN:
        case DT_CHAR:
        case DT_DATE:
        case DT_DATE_TZ:
        case DT_DATETIME:
        case DT_DATETIME_TZ:
        case DT_FIXED_14_4:
        case DT_FLOAT:
        case DT_I1:
        case DT_I2:
        case DT_I4:
        case DT_I8:
        case DT_INT:
        case DT_NMTOKEN:
        case DT_NMTOKENS:
        case DT_NUMBER:
        case DT_R4:
        case DT_R8:
        case DT_STRING:
        case DT_TIME:
        case DT_TIME_TZ:
        case DT_UI1:
        case DT_UI2:
        case DT_UI4:
        case DT_UI8:
        case DT_URI:
        case DT_UUID:
            if (!datatypes_schema)
            {
                ERR("failed to load schema for urn:schemas-microsoft-com:datatypes, "
                    "you're probably using an old version of libxml2: " LIBXML_DOTTED_VERSION "\n");

                /* Hopefully they don't need much in the way of XDR datatypes support... */
                return S_OK;
            }

            if (contentW && *contentW)
            {
                content = xmlchar_from_wchar(contentW);

                tmp_doc = xmlNewDoc(NULL);
                node = xmlNewChild((xmlNodePtr)tmp_doc, NULL, dt_to_str(dt), content);
                ns = xmlNewNs(node, DT_nsURI, BAD_CAST "dt");
                xmlSetNs(node, ns);
                xmlDocSetRootElement(tmp_doc, node);

                hr = Schema_validate_tree(datatypes_schema, (xmlNodePtr)tmp_doc, NULL);
                xmlFreeDoc(tmp_doc);

                free(content);
            }
            else
            {   /* probably the node is being created manually and has no content yet */
                hr = S_OK;
            }
            return hr;
        default:
            FIXME("need to handle dt:%s\n", debugstr_dt(dt));
            return S_OK;
    }
}

static inline xmlChar const* get_node_nsURI(xmlNodePtr node)
{
    return (node->ns != NULL)? node->ns->href : NULL;
}

static inline cache_entry* get_entry(schema_cache* This, xmlChar const* nsURI)
{
    return (!nsURI)? xmlHashLookup(This->cache, BAD_CAST "") :
                     xmlHashLookup(This->cache, nsURI);
}

static xmlExternalEntityLoader _external_entity_loader;

static xmlParserInputPtr load_cached_schema(const char *name, xmlParserCtxtPtr ctxt);
static xmlParserInputPtr load_schema_for_page(const schema_cache *cache, const char *url, xmlParserCtxtPtr ctxt);

static xmlParserInputPtr external_entity_loader(const char *URL, const char *ID,
                                                xmlParserCtxtPtr ctxt)
{
    import_context *context;
    xmlParserInputPtr input;

    TRACE("(%s %s %p)\n", debugstr_a(URL), debugstr_a(ID), ctxt);

    assert(MSXML_hInstance != NULL);
    assert(datatypes_rsrc != NULL);
    assert(datatypes_handle != NULL);
    assert(datatypes_src != NULL);

    if (lstrcmpA(URL, "urn:schemas-microsoft-com:datatypes") == 0)
    {
        TRACE("loading built-in schema for %s\n", URL);
        input = xmlNewStringInputStream(ctxt, datatypes_src);
    }
    else if (URL && !strncmp(URL, CACHE_URI_PREFIX, sizeof(CACHE_URI_PREFIX) - 1))
    {
        input = load_cached_schema(URL + sizeof(CACHE_URI_PREFIX) - 1, ctxt);
    }
    else if (!(context = TlsGetValue(import_context_tls)) || !is_untrusted(context->cache->origin.safety_options))
    {
        input = _external_entity_loader(URL, ID, ctxt);
    }
    else
    {
        input = load_schema_for_page(context->cache, URL, ctxt);
    }

    return input;
}

void schemasInit(void)
{
    xmlChar* buf;

    import_context_tls = TlsAlloc();

    if (!(datatypes_rsrc = FindResourceA(MSXML_hInstance, "DATATYPES", "XML")))
    {
        FIXME("failed to find resource for %s\n", DT_nsURI);
        return;
    }

    if (!(datatypes_handle = LoadResource(MSXML_hInstance, datatypes_rsrc)))
    {
        FIXME("failed to load resource for %s\n", DT_nsURI);
        return;
    }
    buf = LockResource(datatypes_handle);
    datatypes_len = SizeofResource(MSXML_hInstance, datatypes_rsrc);

    /* Resource is loaded as raw data,
     * need a null-terminated string */
    while (buf[datatypes_len - 1] != '>') datatypes_len--;
    datatypes_src = malloc(datatypes_len + 1);
    memcpy(datatypes_src, buf, datatypes_len);
    datatypes_src[datatypes_len] = 0;

    if (xmlGetExternalEntityLoader() != external_entity_loader)
    {
        _external_entity_loader = xmlGetExternalEntityLoader();
        xmlSetExternalEntityLoader(external_entity_loader);
    }
}

void schemasCleanup(void)
{
    xmlSchemaFree(datatypes_schema);
    free(datatypes_src);
    xmlSetExternalEntityLoader(_external_entity_loader);
    if (import_context_tls != TLS_OUT_OF_INDEXES)
        TlsFree(import_context_tls);
}

static LONG cache_entry_add_ref(cache_entry* entry)
{
    LONG ref = InterlockedIncrement(&entry->ref);
    TRACE("%p, refcount %ld.\n", entry, ref);
    return ref;
}

static LONG cache_entry_release(cache_entry* entry)
{
    LONG ref = InterlockedDecrement(&entry->ref);
    TRACE("%p, refcount %ld.\n", entry, ref);

    if (ref == 0)
    {
        if (entry->type == CacheEntryType_XSD)
        {
            entry->schema->doc = NULL;
            xmlSchemaFree(entry->schema);
        }
        else if (entry->type == CacheEntryType_XDR)
        {
            entry->schema->doc = NULL;
            xmlSchemaFree(entry->schema);
        }

        free(entry);
    }
    return ref;
}

static const struct IXMLDOMSchemaCollection2Vtbl XMLDOMSchemaCollection2Vtbl;

static inline schema_cache* impl_from_IXMLDOMSchemaCollection2(IXMLDOMSchemaCollection2* iface)
{
    return CONTAINING_RECORD(iface, schema_cache, IXMLDOMSchemaCollection2_iface);
}

static inline schema_cache* impl_from_IXMLDOMSchemaCollection(IXMLDOMSchemaCollection* iface)
{
    return CONTAINING_RECORD(iface, schema_cache, IXMLDOMSchemaCollection2_iface);
}

static inline schema_cache* unsafe_impl_from_IXMLDOMSchemaCollection(IXMLDOMSchemaCollection *iface)
{
    return iface->lpVtbl == (void*)&XMLDOMSchemaCollection2Vtbl ? impl_from_IXMLDOMSchemaCollection(iface) : NULL;
}

static inline CacheEntryType cache_type_from_xmlDocPtr(xmlDocPtr schema)
{
    xmlNodePtr root = NULL;
    if (schema)
        root = xmlDocGetRootElement(schema);
    if (root && root->ns)
    {

        if (xmlStrEqual(root->name, XDR_schema) &&
            xmlStrEqual(root->ns->href, XDR_nsURI))
        {
            return CacheEntryType_XDR;
        }
        else if (xmlStrEqual(root->name, XSD_schema) &&
                 xmlStrEqual(root->ns->href, XSD_nsURI))
        {
            return CacheEntryType_XSD;
        }
    }
    return CacheEntryType_Invalid;
}

static BOOL link_datatypes(xmlDocPtr schema)
{
    xmlNodePtr root, next, child;
    xmlNsPtr ns;

    assert(xmlGetExternalEntityLoader() == external_entity_loader);
    root = xmlDocGetRootElement(schema);
    if (!root)
        return FALSE;

    for (ns = root->nsDef; ns != NULL; ns = ns->next)
    {
        if (xmlStrEqual(ns->href, DT_nsURI))
            break;
    }

    if (!ns)
        return FALSE;

    next = xmlFirstElementChild(root);
    child = xmlNewChild(root, NULL, BAD_CAST "import", NULL);
    if (next) child = xmlAddPrevSibling(next, child);
    xmlSetProp(child, BAD_CAST "namespace", DT_nsURI);
    xmlSetProp(child, BAD_CAST "schemaLocation", DT_nsURI);

    return TRUE;
}

/* msxml accepts the .NET-style escapes \uXXXX and \xXX in xs:pattern, inside and outside of character
 * classes, each one standing for the single character it names (also when that is a regex metacharacter).
 * libxml2's regexp compiler takes \u only outside of character classes and has no \x, so the schema copy
 * handed to libxml2 gets every pattern rewritten with the literal characters (metacharacters escaped).
 *
 * Code points libxml2 cannot hold literally are mapped as follows:
 *  - U+0000: NUL ends the C string, it becomes U+0001. Neither can occur in XML text, so no XML instance
 *    sees a difference.
 *  - U+D800-U+DFFF: msxml matches UTF-16 code units, libxml2 code points. A surrogate or surrogate range in
 *    a character class becomes U+10000-U+10FFFF (all and only the characters made of surrogates), the part
 *    outside of the surrogates is kept. Outside of a class a high + low surrogate pair of escapes becomes
 *    the one supplementary character, a lone surrogate becomes U+FFFF, which no XML text contains either.
 *    Not equivalent: a class of high surrogates followed by a class of low surrogates (msxml matches one
 *    supplementary character with it, libxml2 would need two).
 * Everything else, U+FFFE and U+FFFF included, is passed on as UTF-8. Other escapes are left alone, so
 * malformed ones (\u41, \U0041) are still rejected by libxml2 as msxml rejects them. */
typedef struct
{
    xmlChar *buf;
    int len, cap;
    BOOL oom;
} pat_buf;

static void pat_putc(pat_buf *b, unsigned char c)
{
    if (b->oom) return;
    if (b->len + 1 >= b->cap)
    {
        int cap = b->cap ? b->cap * 2 : 64;
        xmlChar *n = xmlRealloc(b->buf, cap);
        if (!n) { b->oom = TRUE; return; }
        b->buf = n;
        b->cap = cap;
    }
    b->buf[b->len++] = c;
}

static void pat_put_cp(pat_buf *b, unsigned int cp)
{
    static const char meta[] = "\\|.-^?*+{}()[]";
    const char *m;

    for (m = meta; *m; m++)
        if ((unsigned int)*m == cp) { pat_putc(b, '\\'); break; }

    if (cp < 0x80) pat_putc(b, cp);
    else if (cp < 0x800)
    {
        pat_putc(b, 0xc0 | (cp >> 6));
        pat_putc(b, 0x80 | (cp & 0x3f));
    }
    else if (cp < 0x10000)
    {
        pat_putc(b, 0xe0 | (cp >> 12));
        pat_putc(b, 0x80 | ((cp >> 6) & 0x3f));
        pat_putc(b, 0x80 | (cp & 0x3f));
    }
    else
    {
        pat_putc(b, 0xf0 | (cp >> 18));
        pat_putc(b, 0x80 | ((cp >> 12) & 0x3f));
        pat_putc(b, 0x80 | ((cp >> 6) & 0x3f));
        pat_putc(b, 0x80 | (cp & 0x3f));
    }
}

static int pat_hex(const xmlChar *s, int digits)
{
    int i, v = 0;

    for (i = 0; i < digits; i++)
    {
        if (s[i] >= '0' && s[i] <= '9') v = v * 16 + s[i] - '0';
        else if (s[i] >= 'a' && s[i] <= 'f') v = v * 16 + s[i] - 'a' + 10;
        else if (s[i] >= 'A' && s[i] <= 'F') v = v * 16 + s[i] - 'A' + 10;
        else return -1;
    }
    return v;
}

/* \uXXXX or \xXX at s: the code point and the length of the escape, else -1 */
static int pat_escape_cp(const xmlChar *s, int *len)
{
    if (s[0] != '\\') return -1;
    if (s[1] == 'u') { *len = 6; return pat_hex(s + 2, 4); }
    if (s[1] == 'x') { *len = 4; return pat_hex(s + 2, 2); }
    return -1;
}

/* one endpoint of a class range: an escape or a plain character; -1 for [ ] or another escape */
static int pat_class_endpoint(const xmlChar *s, int *len)
{
    int cp = pat_escape_cp(s, len);

    if (cp >= 0) return cp;
    if (*s == 0 || *s == '\\' || *s == '[' || *s == ']') return -1;
    *len = 4;
    cp = xmlGetUTF8Char(s, len);
    if (cp < 0) *len = 1;
    return cp;
}

static void pat_put_class_range(pat_buf *b, unsigned int lo, unsigned int hi)
{
    if (lo == 0) lo = 1;
    if (hi == 0) hi = 1;
    if (lo <= 0xdfff && hi >= 0xd800)
    {
        if (lo < 0xd800)
        {
            pat_put_cp(b, lo);
            if (lo != 0xd7ff) { pat_putc(b, '-'); pat_put_cp(b, 0xd7ff); }
        }
        pat_put_cp(b, 0x10000);
        pat_putc(b, '-');
        pat_put_cp(b, 0x10ffff);
        if (hi > 0xdfff)
        {
            pat_put_cp(b, 0xe000);
            if (hi != 0xe000) { pat_putc(b, '-'); pat_put_cp(b, hi); }
        }
        return;
    }
    pat_put_cp(b, lo);
    if (hi != lo) { pat_putc(b, '-'); pat_put_cp(b, hi); }
}

/* returns a new string (xmlFree), or NULL when the pattern has no \u or \x escape to rewrite */
static xmlChar *rewrite_msxml_pattern(const xmlChar *p)
{
    pat_buf b = { NULL, 0, 0, FALSE };
    const xmlChar *s = p;
    BOOL changed = FALSE;
    int depth = 0, cp, cp2, len, len2;

    while (*s)
    {
        if (depth == 0)
        {
            if ((cp = pat_escape_cp(s, &len)) >= 0)
            {
                changed = TRUE;
                s += len;
                if (cp >= 0xd800 && cp <= 0xdbff && (cp2 = pat_escape_cp(s, &len2)) >= 0xdc00 && cp2 <= 0xdfff)
                {
                    cp = 0x10000 + ((cp - 0xd800) << 10) + (cp2 - 0xdc00);
                    s += len2;
                }
                else if (cp >= 0xd800 && cp <= 0xdfff) cp = 0xffff;
                else if (cp == 0) cp = 1;
                pat_put_cp(&b, cp);
            }
            else if (*s == '\\' && s[1])
            {
                /* any other escape, \p{..} \- \( ... */
                pat_putc(&b, *s++);
                pat_putc(&b, *s++);
            }
            else if (*s == '[')
            {
                depth++;
                pat_putc(&b, *s++);
                if (*s == '^') pat_putc(&b, *s++);
            }
            else pat_putc(&b, *s++);
            continue;
        }

        /* inside a character class */
        if (*s == ']')
        {
            depth--;
            pat_putc(&b, *s++);
        }
        else if (s[0] == '-' && s[1] == '[')
        {
            /* subtraction, -[...] */
            depth++;
            pat_putc(&b, *s++);
            pat_putc(&b, *s++);
            if (*s == '^') pat_putc(&b, *s++);
        }
        else if ((cp = pat_class_endpoint(s, &len)) < 0)
        {
            /* \p{..} \d ..., a nested [ or a malformed byte: pass on, libxml2 judges it */
            BOOL prop = s[0] == '\\' && (s[1] == 'p' || s[1] == 'P') && s[2] == '{';

            if (*s == '\\' && s[1]) pat_putc(&b, *s++);
            pat_putc(&b, *s++);
            while (prop && *s)
            {
                pat_putc(&b, *s);
                if (*s++ == '}') break;
            }
        }
        else if (s[len] == '-' && s[len + 1] != ']' && s[len + 1] != '[' &&
                 (cp2 = pat_class_endpoint(s + len + 1, &len2)) >= 0)
        {
            changed |= s[0] == '\\' || s[len + 1] == '\\';
            pat_put_class_range(&b, cp, cp2);
            s += len + 1 + len2;
        }
        else
        {
            changed |= s[0] == '\\';
            pat_put_class_range(&b, cp, cp);
            s += len;
        }
    }

    if (!changed || b.oom)
    {
        xmlFree(b.buf);
        return NULL;
    }
    b.buf[b.len] = 0;
    return b.buf;
}

typedef struct
{
    xmlNodePtr node;
    xmlChar *orig;
} pattern_orig;

static BOOL is_xsd_pattern_node(xmlNodePtr node)
{
    return node->type == XML_ELEMENT_NODE && node->ns && node->ns->href &&
           !xmlStrcmp(node->ns->href, BAD_CAST "http://www.w3.org/2001/XMLSchema") &&
           !xmlStrcmp(node->name, BAD_CAST "pattern");
}

/* Rewrites the value of every xs:pattern in the schema document for libxml2; the original values are
 * returned in *orig, to put back once the schema is compiled. */
static void xsd_rewrite_patterns(xmlNodePtr node, pattern_orig **orig, int *count, int *cap)
{
    for (; node; node = node->next)
    {
        if (is_xsd_pattern_node(node))
        {
            xmlChar *val = xmlGetNoNsProp(node, BAD_CAST "value");
            xmlChar *new_val = val ? rewrite_msxml_pattern(val) : NULL;

            if (new_val)
            {
                if (*count == *cap)
                {
                    int new_cap = *cap ? *cap * 2 : 8;
                    pattern_orig *n = realloc(*orig, new_cap * sizeof(**orig));
                    if (!n) { xmlFree(new_val); xmlFree(val); continue; }
                    *orig = n;
                    *cap = new_cap;
                }
                (*orig)[*count].node = node;
                (*orig)[(*count)++].orig = val;
                xmlSetProp(node, BAD_CAST "value", new_val);
                xmlFree(new_val);
                continue;
            }
            xmlFree(val);
        }
        if (node->children) xsd_rewrite_patterns(node->children, orig, count, cap);
    }
}

/* The document of the schema that the collection has for a namespace ("" for none), or NULL. One that waits
 * is as it was added, and may need other ones */
static xmlDocPtr get_cached_schema_doc(schema_cache *cache, const xmlChar *ns, BOOL *waits, BOOL *linked)
{
    cache_entry *entry;
    xmlDocPtr doc = NULL;
    xmlChar *target_ns;
    BOOL match;
    int i;

    for (i = 0; cache->pending_compile && i < cache->pending_count; i++)
    {
        if (xmlStrEqual(cache->pending[i].uri, ns))
            doc = cache->pending[i].doc;
    }

    if (waits) *waits = doc != NULL;
    if (linked) *linked = TRUE;

    if (!doc && (entry = xmlHashLookup(cache->cache, ns)) && entry->schema)
    {
        doc = entry->schema->doc;
        if (linked) *linked = entry->linked;
    }
    if (!doc)
        return NULL;

    /* the namespace given to add() may be another one than the schema has */
    target_ns = xmlGetNoNsProp(xmlDocGetRootElement(doc), BAD_CAST "targetNamespace");
    match = xmlStrEqual(target_ns ? target_ns : BAD_CAST "", ns);
    xmlFree(target_ns);

    return match ? doc : NULL;
}

static xmlNodePtr find_import(xmlNodePtr root, const xmlChar *ns)
{
    xmlNodePtr node;

    for (node = xmlFirstElementChild(root); node; node = xmlNextElementSibling(node))
    {
        xmlChar *import_ns;
        BOOL match;

        if (!node->ns || !xmlStrEqual(node->ns->href, XSD_nsURI) || !xmlStrEqual(node->name, BAD_CAST "import"))
            continue;

        import_ns = xmlGetNoNsProp(node, BAD_CAST "namespace");
        match = xmlStrEqual(import_ns ? import_ns : BAD_CAST "", ns);
        xmlFree(import_ns);
        if (match)
            return node;
    }

    return NULL;
}

/* libxml2 compiles a schema alone and loads an imported one only from a schemaLocation. Imports without one
 * get a location that leads the entity loader to the schema in the collection. A namespace of the collection
 * that the schema declares a prefix for needs no import, so one is added for it. Returns whether there was
 * anything to link. */
static BOOL link_cached_imports(xmlDocPtr doc, const import_context *context)
{
    xmlNodePtr root = xmlDocGetRootElement(doc), first, node;
    BOOL linked = FALSE;
    xmlChar *own_ns;
    xmlNsPtr decl;

    if (!root)
        return FALSE;

    own_ns = xmlGetNoNsProp(root, BAD_CAST "targetNamespace");
    for (decl = root->nsDef; decl; decl = decl->next)
    {
        if (!decl->href || xmlStrEqual(decl->href, own_ns) || xmlStrEqual(decl->href, context->target_ns) ||
            find_import(root, decl->href) || !get_cached_schema_doc(context->cache, decl->href, NULL, NULL))
            continue;

        first = xmlFirstElementChild(root);
        if ((node = xmlNewChild(root, root->ns, BAD_CAST "import", NULL)))
        {
            if (first) xmlAddPrevSibling(first, node);
            xmlSetProp(node, BAD_CAST "namespace", decl->href);
        }
    }
    xmlFree(own_ns);

    for (node = xmlFirstElementChild(root); node; node = xmlNextElementSibling(node))
    {
        xmlChar *ns, *escaped, *location;

        if (!node->ns || !xmlStrEqual(node->ns->href, XSD_nsURI) || !xmlStrEqual(node->name, BAD_CAST "import") ||
            xmlHasProp(node, BAD_CAST "schemaLocation"))
            continue;

        if (!(ns = xmlGetNoNsProp(node, BAD_CAST "namespace")))
            ns = xmlStrdup(BAD_CAST "");

        /* a schema that imports the one being compiled finds it there already */
        if (ns && !xmlStrEqual(ns, context->target_ns) && get_cached_schema_doc(context->cache, ns, NULL, NULL))
        {
            escaped = xmlURIEscapeStr(ns, NULL);
            location = escaped ? xmlStrncatNew(BAD_CAST CACHE_URI_PREFIX, escaped, -1) : NULL;
            if (location && xmlSetProp(node, BAD_CAST "schemaLocation", location)) linked = TRUE;
            xmlFree(location);
            xmlFree(escaped);
        }
        xmlFree(ns);
    }

    return linked;
}

static void unlink_cached_imports(xmlDocPtr doc)
{
    xmlNodePtr node;

    for (node = xmlFirstElementChild(xmlDocGetRootElement(doc)); node; node = xmlNextElementSibling(node))
    {
        xmlChar *location = xmlGetNoNsProp(node, BAD_CAST "schemaLocation");

        if (location && !xmlStrncmp(location, BAD_CAST CACHE_URI_PREFIX, sizeof(CACHE_URI_PREFIX) - 1))
            xmlUnsetProp(node, BAD_CAST "schemaLocation");
        xmlFree(location);
    }
}

/* The copy of a waiting schema is parsed again, with entities. The schema itself is compiled without its external
 * ones */
static void remove_external_entities(xmlDocPtr doc)
{
    xmlNodePtr node = xmlDocGetRootElement(doc), next;
    xmlEntityPtr entity;

    if (!doc->intSubset)
        return;

    while (node)
    {
        if (node->type == XML_ELEMENT_NODE && node->children)
            next = node->children;
        else
        {
            for (next = node; next && !next->next; next = next->parent) ;
            if (next) next = next->next;
        }

        if (node->type == XML_ENTITY_REF_NODE && (entity = xmlGetDocEntity(doc, node->name))
                && entity->etype == XML_EXTERNAL_GENERAL_PARSED_ENTITY)
        {
            xmlUnlinkNode(node);
            xmlFreeNode(node);
        }
        node = next;
    }
}

static xmlParserInputPtr load_cached_schema(const char *name, xmlParserCtxtPtr ctxt)
{
    import_context *context = TlsGetValue(import_context_tls);
    xmlParserInputBufferPtr buffer = NULL;
    xmlParserInputPtr input = NULL;
    xmlDocPtr doc = NULL;
    xmlChar *text = NULL;
    BOOL waits, linked;
    char *ns;
    int size = 0;

    if (!context || !(ns = xmlURIUnescapeString(name, 0, NULL)))
        return NULL;

    TRACE("loading the schema for %s from the collection\n", debugstr_a(ns));

    if ((doc = get_cached_schema_doc(context->cache, BAD_CAST ns, &waits, &linked)))
        doc = xmlCopyDoc(doc, 1);
    xmlFree(ns);

    if (doc)
    {
        pattern_orig *orig = NULL;
        int i, orig_count = 0, orig_cap = 0;

        if (waits)
        {
            remove_external_entities(doc);
            link_datatypes(doc);
        }
        if (linked) link_cached_imports(doc, context);
        xsd_rewrite_patterns(doc->children, &orig, &orig_count, &orig_cap);
        for (i = 0; i < orig_count; i++) xmlFree(orig[i].orig);
        free(orig);

        xmlDocDumpMemoryEnc(doc, &text, &size, "UTF-8");
        xmlFreeDoc(doc);
    }

    if (text)
    {
        buffer = xmlParserInputBufferCreateMem((const char *)text, size, XML_CHAR_ENCODING_NONE);
        xmlFree(text);
    }
    if (buffer && !(input = xmlNewIOInputStream(ctxt, buffer, XML_CHAR_ENCODING_NONE)))
        xmlFreeParserInputBuffer(buffer);

    return input;
}

static HRESULT schema_for_page_on_data_available(void *obj, char *ptr, DWORD len)
{
    xmlParserInputBufferPtr *buffer = obj;

    *buffer = xmlParserInputBufferCreateMem(ptr, len, XML_CHAR_ENCODING_NONE);
    return *buffer ? S_OK : E_OUTOFMEMORY;
}

/* What a schema includes or imports, for a collection that a page uses */
static xmlParserInputPtr load_schema_for_page(const schema_cache *cache, const char *url, xmlParserCtxtPtr ctxt)
{
    xmlParserInputBufferPtr buffer = NULL;
    xmlParserInputPtr input = NULL;
    IMoniker *moniker;
    HRESULT hr;
    bsc_t *bsc;
    IUri *uri;
    BSTR urlW;

    if (!url || !(urlW = bstr_from_xmlChar((const xmlChar *)url)))
        return NULL;

    hr = create_uri_for_origin(&cache->origin, NULL, urlW, &uri);
    SysFreeString(urlW);
    if (SUCCEEDED(hr))
    {
        hr = CreateURLMonikerEx2(NULL, uri, &moniker, 0);
        IUri_Release(uri);
    }
    if (SUCCEEDED(hr))
    {
        hr = bind_url(moniker, &cache->origin, schema_for_page_on_data_available, &buffer, &bsc);
        IMoniker_Release(moniker);
    }
    if (SUCCEEDED(hr))
        hr = detach_bsc(bsc);

    if (FAILED(hr))
        WARN("Failed to load %s, hr %#lx.\n", debugstr_a(url), hr);
    else if (buffer && (input = xmlNewIOInputStream(ctxt, buffer, XML_CHAR_ENCODING_NONE)))
    {
        /* Its own includes are relative to it */
        input->filename = (char *)xmlStrdup((const xmlChar *)url);
        return input;
    }

    if (buffer)
        xmlFreeParserInputBuffer(buffer);
    return NULL;
}

/* An include that a page may not load is left out, the rest of the schema is used */
static void remove_refused_includes(xmlDocPtr doc, const schema_cache *cache)
{
    xmlNodePtr node, next;

    for (node = xmlFirstElementChild(xmlDocGetRootElement(doc)); node; node = next)
    {
        xmlChar *location, *url;
        HRESULT hr = E_FAIL;
        IUri *uri;
        BSTR urlW;

        next = xmlNextElementSibling(node);

        if (!node->ns || !xmlStrEqual(node->ns->href, XSD_nsURI) || !xmlStrEqual(node->name, BAD_CAST "include")
                || !(location = xmlGetNoNsProp(node, BAD_CAST "schemaLocation")))
            continue;

        if ((url = xmlBuildURI(location, doc->URL)) && (urlW = bstr_from_xmlChar(url)))
        {
            if (SUCCEEDED(hr = create_uri_for_origin(&cache->origin, NULL, urlW, &uri)))
                IUri_Release(uri);
            SysFreeString(urlW);
        }
        if (hr == E_ACCESSDENIED)
        {
            WARN("Refused to include %s.\n", debugstr_a((char *)url));
            xmlUnlinkNode(node);
            xmlFreeNode(node);
        }
        xmlFree(url);
        xmlFree(location);
    }
}

static cache_entry* compile_xsd_doc(schema_cache *cache, xmlDocPtr doc, xmlChar const* nsURI, BOOL linked)
{
    cache_entry* entry;
    xmlSchemaParserCtxtPtr spctx;
    xmlDocPtr new_doc = xmlCopyDoc(doc, 1);
    pattern_orig *orig = NULL;
    int i, orig_count = 0, orig_cap = 0;
    import_context context, *old_context;
    xmlChar *target_ns;

    target_ns = xmlGetNoNsProp(xmlDocGetRootElement(new_doc), BAD_CAST "targetNamespace");
    context.cache = cache;
    context.target_ns = target_ns ? target_ns : BAD_CAST "";

    if (is_untrusted(cache->origin.safety_options))
        remove_refused_includes(new_doc, cache);
    link_datatypes(new_doc);
    if (linked && !link_cached_imports(new_doc, &context))
    {
        xmlFree(target_ns);
        xmlFreeDoc(new_doc);
        return NULL;
    }
    xsd_rewrite_patterns(new_doc->children, &orig, &orig_count, &orig_cap);

    /* TODO: if the nsURI is different from the default xmlns or targetNamespace,
     *       do we need to do something special here? */
    entry = malloc(sizeof(*entry));
    entry->type = CacheEntryType_XSD;
    entry->ref = 0;
    entry->linked = linked;
    spctx = xmlSchemaNewDocParserCtxt(new_doc);

    old_context = TlsGetValue(import_context_tls);
    TlsSetValue(import_context_tls, &context);
    entry->schema = Schema_parse(spctx);
    TlsSetValue(import_context_tls, old_context);

    if (entry->schema)
    {
        /* the schema document is exposed to the caller, give it its own pattern values back */
        for (i = 0; i < orig_count; i++) xmlSetProp(orig[i].node, BAD_CAST "value", orig[i].orig);
        unlink_cached_imports(new_doc);
        entry->doc = entry->schema->doc;
    }
    else
    {
        FIXME("failed to parse doc\n");
        xmlFreeDoc(new_doc);
        free(entry);
        entry = NULL;
    }
    for (i = 0; i < orig_count; i++) xmlFree(orig[i].orig);
    free(orig);
    xmlFree(target_ns);
    xmlSchemaFreeParserCtxt(spctx);
    return entry;
}

static cache_entry* cache_entry_from_xsd_doc(schema_cache *cache, xmlDocPtr doc, xmlChar const* nsURI)
{
    cache_entry *entry;

    EnterCriticalSection(&cache->cs);
    /* Other schemas of the collection are only used, and read again, for one that needs them */
    entry = compile_xsd_doc(cache, doc, nsURI, FALSE);
    if (!entry && cache->version == MSXML6)
        entry = compile_xsd_doc(cache, doc, nsURI, TRUE);
    LeaveCriticalSection(&cache->cs);

    return entry;
}

static cache_entry* cache_entry_from_xdr_doc(schema_cache *cache, xmlDocPtr doc, xmlChar const* nsURI)
{
    import_context context = { cache, BAD_CAST "" }, *old_context;
    cache_entry* entry = malloc(sizeof(cache_entry));
    xmlSchemaParserCtxtPtr spctx;
    xmlDocPtr new_doc = xmlCopyDoc(doc, 1), xsd_doc = XDR_to_XSD_doc(doc, nsURI);

    link_datatypes(xsd_doc);

    entry->type = CacheEntryType_XDR;
    entry->ref = 0;
    entry->linked = FALSE;
    spctx = xmlSchemaNewDocParserCtxt(xsd_doc);

    old_context = TlsGetValue(import_context_tls);
    TlsSetValue(import_context_tls, &context);
    entry->schema = Schema_parse(spctx);
    TlsSetValue(import_context_tls, old_context);

    if (entry->schema)
    {
        entry->doc = new_doc;
    }
    else
    {
        FIXME("failed to parse doc\n");
        xmlFreeDoc(new_doc);
        xmlFreeDoc(xsd_doc);
        free(entry);
        entry = NULL;
    }
    xmlSchemaFreeParserCtxt(spctx);

    return entry;
}

static HRESULT cache_entry_on_data_available(void *obj, char *ptr, DWORD len)
{
    xmlDocPtr *doc = obj;

    if ((!(*doc = xmlParseMemory(ptr, len))))
    {
        WARN("Failed to parse a document.\n");
        return E_FAIL;
    }

    return S_OK;
}

static HRESULT cache_entry_from_url(schema_cache *cache, const WCHAR *url, xmlChar const* nsURI, cache_entry **ret)
{
    CacheEntryType type = CacheEntryType_Invalid;
    xmlDocPtr doc = NULL;
    cache_entry* entry;
    IMoniker *moniker;
    HRESULT hr;
    BSTR address;
    bsc_t *bsc;
    IUri *uri;

    *ret = NULL;

    if (SUCCEEDED(hr = create_uri_for_origin(&cache->origin, NULL, url, &uri)))
        hr = CreateURLMonikerEx2(NULL, uri, &moniker, 0);
    if (SUCCEEDED(hr))
    {
        hr = bind_url(moniker, &cache->origin, cache_entry_on_data_available, &doc, &bsc);
        IMoniker_Release(moniker);
    }
    if (FAILED(hr))
    {
        WARN("Failed to load a schema, hr %#lx.\n", hr);
        if (uri)
            IUri_Release(uri);
        return hr == E_ACCESSDENIED && is_untrusted(cache->origin.safety_options) ? hr : E_FAIL;
    }

    detach_bsc(bsc);

    /* The includes of a schema are relative to it */
    if (doc && !doc->URL && is_untrusted(cache->origin.safety_options)
            && IUri_GetAbsoluteUri(uri, &address) == S_OK)
    {
        doc->URL = xmlchar_from_wcharn(address, SysStringLen(address), TRUE);
        SysFreeString(address);
    }
    IUri_Release(uri);

    type = cache_type_from_xmlDocPtr(doc);
    if (type == CacheEntryType_XSD && cache->version == MSXML3)
        type = CacheEntryType_Invalid;

    switch (type)
    {
        case CacheEntryType_XSD:
            entry = cache_entry_from_xsd_doc(cache, doc, nsURI);
            break;
        case CacheEntryType_XDR:
            entry = cache_entry_from_xdr_doc(cache, doc, nsURI);
            break;
        default:
            entry = NULL;
            FIXME("invalid schema\n");
            break;
    }

    xmlFreeDoc(doc);

    *ret = entry;
    return entry ? S_OK : E_FAIL;
}

static void cache_free(void* data, const xmlChar* name /* ignored */)
{
    cache_entry_release((cache_entry*)data);
}

/* returns index or -1 if not found */
static int cache_free_uri(schema_cache *cache, const xmlChar *uri)
{
    int i;

    for (i = 0; i < cache->count; i++)
        if (xmlStrEqual(cache->uris[i], uri))
        {
            free(cache->uris[i]);
            return i;
        }

    return -1;
}

static void cache_remove_pending(schema_cache *cache, const xmlChar *uri)
{
    int i;

    cache->pending_changed = TRUE;

    for (i = 0; i < cache->pending_count; i++)
    {
        if (!xmlStrEqual(cache->pending[i].uri, uri))
            continue;

        free(cache->pending[i].uri);
        xmlFreeDoc(cache->pending[i].doc);
        memmove(&cache->pending[i], &cache->pending[i + 1], (--cache->pending_count - i) * sizeof(*cache->pending));
        return;
    }
}

/* takes over the document */
static HRESULT cache_add_pending(schema_cache *cache, const xmlChar *uri, xmlDocPtr doc)
{
    struct pending_schema *pending;
    HRESULT hr = S_OK;
    xmlChar *copy;

    EnterCriticalSection(&cache->cs);
    cache_remove_pending(cache, uri);

    pending = realloc(cache->pending, (cache->pending_count + 1) * sizeof(*pending));
    if (pending)
        cache->pending = pending;
    if (pending && (copy = strdupxmlChar(uri)))
    {
        pending[cache->pending_count].uri = copy;
        pending[cache->pending_count++].doc = doc;
    }
    else
    {
        xmlFreeDoc(doc);
        hr = E_OUTOFMEMORY;
    }
    LeaveCriticalSection(&cache->cs);

    return hr;
}

static void cache_add_entry(schema_cache *cache, const xmlChar *uri, cache_entry *entry)
{
    int i;

    EnterCriticalSection(&cache->cs);
    cache_remove_pending(cache, uri);

    /* meaning no entry found with this name */
    if (xmlHashRemoveEntry(cache->cache, uri, cache_free))
    {
        if (cache->count == cache->allocated)
        {
            cache->allocated *= 2;
            cache->uris = realloc(cache->uris, cache->allocated * sizeof(xmlChar*));
        }
        i = cache->count++;
    }
    else
        i = cache_free_uri(cache, uri);

    cache->uris[i] = strdupxmlChar(uri);
    xmlHashAddEntry(cache->cache, uri, entry);
    LeaveCriticalSection(&cache->cs);
}

static void cache_remove_entry(schema_cache *cache, const xmlChar *uri)
{
    EnterCriticalSection(&cache->cs);
    cache_remove_pending(cache, uri);

    /* adjust index if entry was really removed */
    if (xmlHashRemoveEntry(cache->cache, uri, cache_free) == 0)
    {
        int i = cache_free_uri(cache, uri);
        /* shift array */
        if (i != -1 && i != --cache->count)
            memmove(&cache->uris[i], &cache->uris[i+1], (cache->count-i)*sizeof(xmlChar*));
    }
    LeaveCriticalSection(&cache->cs);
}

/* Compiles the schemas that wait. One that does not compile goes on waiting, it may need another one that is
 * added later. */
static HRESULT cache_compile_pending(schema_cache *cache)
{
    BOOL compiled = TRUE;
    HRESULT hr;
    int i;

    EnterCriticalSection(&cache->cs);

    /* Each one that compiles may be what another one was missing */
    while (compiled && cache->pending_count && cache->pending_changed)
    {
        compiled = FALSE;
        for (i = 0; i < cache->pending_count;)
        {
            cache_entry *entry;
            xmlChar *uri;

            cache->pending_compile = TRUE;
            entry = cache_entry_from_xsd_doc(cache, cache->pending[i].doc, cache->pending[i].uri);
            cache->pending_compile = FALSE;

            if (!entry)
            {
                i++;
                continue;
            }

            if (!(uri = xmlStrdup(cache->pending[i].uri)))
            {
                cache_entry_add_ref(entry);
                cache_entry_release(entry);
                LeaveCriticalSection(&cache->cs);
                return E_OUTOFMEMORY;
            }

            /* this takes it out of the pending ones */
            cache_entry_add_ref(entry);
            cache_add_entry(cache, uri, entry);
            xmlFree(uri);
            compiled = TRUE;
        }
    }
    cache->pending_changed = FALSE;
    hr = cache->pending_count ? E_FAIL : S_OK;

    LeaveCriticalSection(&cache->cs);

    return hr;
}

static xmlDocPtr create_xmldoc_for_text(BSTR xml)
{
    xmlChar *str = xmlchar_from_wchar(xml);
    xmlDocPtr doc;

    /* The text is UTF-8 here whatever its XML declaration says: IXMLDOMDocument::xml keeps the declaration
       of the loaded text (e.g. encoding="utf-16"), which must not make libxml2 re-decode UTF-8 bytes. */
    doc = xmlReadMemory((const char *)str, xmlStrlen(str), NULL, "UTF-8", XML_PARSE_IGNORE_ENC);
    free(str);
    return doc;
}

/* This one adds all namespaces defined in document to a cache, without anything
   associated with uri obviously.
   Unfortunately namespace:: axis implementation in libxml2 differs from what we need,
   it uses additional node type to describe namespace definition attribute while
   in msxml it's expected to be a normal attribute - as a workaround document is
   queried at libxml2 level here. */
HRESULT cache_from_doc_ns(IXMLDOMSchemaCollection2 *iface, struct domnode *node)
{
    schema_cache* This = impl_from_IXMLDOMSchemaCollection2(iface);
    static const xmlChar query[] = "//*/namespace::*";
    xmlXPathObjectPtr nodeset;
    xmlXPathContextPtr ctxt;
    xmlNodePtr xmlnode;
    xmlDocPtr doc;

    This->read_only = 1;

    doc = create_xmldoc_from_domdoc(node, &xmlnode);
    ctxt = xmlXPathNewContext(doc);

    nodeset = xmlXPathEvalExpression(query, ctxt);
    xmlXPathFreeContext(ctxt);

    if (nodeset)
    {
        int pos = 0, len = xmlXPathNodeSetGetLength(nodeset->nodesetval);

        while (pos < len)
        {
            xmlNodePtr node = xmlXPathNodeSetItem(nodeset->nodesetval, pos);
            if (node->type == XML_NAMESPACE_DECL)
            {
                static const xmlChar defns[] = "http://www.w3.org/XML/1998/namespace";
                xmlNsPtr ns = (xmlNsPtr)node;
                cache_entry *entry;

                /* filter out default uri */
                if (xmlStrEqual(ns->href, defns))
                {
                    pos++;
                    continue;
                }

                entry = malloc(sizeof(cache_entry));
                entry->type = CacheEntryType_NS;
                entry->ref = 1;
                entry->linked = FALSE;
                entry->schema = NULL;
                entry->doc = NULL;

                cache_add_entry(This, ns->href, entry);
            }
            pos++;
        }

        xmlXPathFreeObject(nodeset);
    }

    xmlFreeDoc(doc);

    return S_OK;
}

static HRESULT WINAPI schema_cache_QueryInterface(IXMLDOMSchemaCollection2* iface,
                                                  REFIID riid, void** ppvObject)
{
    schema_cache* This = impl_from_IXMLDOMSchemaCollection2(iface);

    TRACE("(%p)->(%s %p)\n", This, debugstr_guid(riid), ppvObject);

    if ( IsEqualIID(riid, &IID_IUnknown) ||
         IsEqualIID(riid, &IID_IDispatch) ||
         IsEqualIID(riid, &IID_IXMLDOMSchemaCollection) ||
         IsEqualIID(riid, &IID_IXMLDOMSchemaCollection2) )
    {
        *ppvObject = iface;
    }
    else if(This->version == MSXML6 && IsEqualIID(riid, &CLSID_XMLSchemaCache60))
    {
        /*
         * Version 6 can be queried for an interface with IID equal to CLSID.
         * There is no public interface with that IID and returned pointer
         * is equal to returned IXMLDOMSchemaCollection2 iface. We assume
         * that it's just another way for querying IXMLDOMSchemaCollection2
         * interface. Office 2013 ClickToRun installer uses this.
         */
        WARN("riid CLSID_XMLSchemaCache60, returning IXMLDOMSchemaCollection2 interface.\n");
        *ppvObject = iface;
    }
    else if ((This->version == MSXML3 || This->version == MSXML6) && IsEqualIID(riid, &IID_IObjectWithSite))
    {
        *ppvObject = &This->IObjectWithSite_iface;
    }
    else if ((This->version == MSXML3 || This->version == MSXML6) && IsEqualIID(riid, &IID_IObjectSafety))
    {
        *ppvObject = &This->IObjectSafety_iface;
    }
    else if (dispex_query_interface(&This->dispex, riid, ppvObject))
    {
        return *ppvObject ? S_OK : E_NOINTERFACE;
    }
    else if(IsEqualGUID( riid, &IID_ISupportErrorInfo ))
    {
        return node_create_supporterrorinfo(schema_cache_se_tids, ppvObject);
    }
    else
    {
        FIXME("interface %s not implemented\n", debugstr_guid(riid));
        *ppvObject = NULL;
        return E_NOINTERFACE;
    }

    IXMLDOMSchemaCollection2_AddRef(iface);

    return S_OK;
}

static ULONG WINAPI schema_cache_AddRef(IXMLDOMSchemaCollection2 *iface)
{
    schema_cache *cache = impl_from_IXMLDOMSchemaCollection2(iface);
    LONG refcount = InterlockedIncrement(&cache->refcount);

    TRACE("%p, refcount %ld.\n", iface, refcount);

    return refcount;
}

static ULONG WINAPI schema_cache_Release(IXMLDOMSchemaCollection2* iface)
{
    schema_cache *cache = impl_from_IXMLDOMSchemaCollection2(iface);
    LONG refcount = InterlockedDecrement(&cache->refcount);

    TRACE("%p, refcount %ld.\n", iface, refcount);

    if (!refcount)
    {
        int i;

        for (i = 0; i < cache->count; i++)
            free(cache->uris[i]);
        free(cache->uris);
        while (cache->pending_count)
            cache_remove_pending(cache, cache->pending[0].uri);
        free(cache->pending);
        xmlHashFree(cache->cache, cache_free);
        if (cache->site)
            IUnknown_Release(cache->site);
        if (cache->origin.uri)
            IUri_Release(cache->origin.uri);
        DeleteCriticalSection(&cache->cs);
        free(cache);
    }

    return refcount;
}

static HRESULT WINAPI schema_cache_GetTypeInfoCount(IXMLDOMSchemaCollection2* iface,
                                                    UINT* pctinfo)
{
    schema_cache* This = impl_from_IXMLDOMSchemaCollection2(iface);
    return IDispatchEx_GetTypeInfoCount(&This->dispex.IDispatchEx_iface, pctinfo);
}

static HRESULT WINAPI schema_cache_GetTypeInfo(IXMLDOMSchemaCollection2* iface,
                                               UINT iTInfo, LCID lcid, ITypeInfo** ppTInfo)
{
    schema_cache* This = impl_from_IXMLDOMSchemaCollection2(iface);
    return IDispatchEx_GetTypeInfo(&This->dispex.IDispatchEx_iface,
        iTInfo, lcid, ppTInfo);
}

static HRESULT WINAPI schema_cache_GetIDsOfNames(IXMLDOMSchemaCollection2* iface,
                                                 REFIID riid, LPOLESTR* rgszNames,
                                                 UINT cNames, LCID lcid, DISPID* rgDispId)
{
    schema_cache* This = impl_from_IXMLDOMSchemaCollection2(iface);
    return IDispatchEx_GetIDsOfNames(&This->dispex.IDispatchEx_iface,
        riid, rgszNames, cNames, lcid, rgDispId);
}

static HRESULT WINAPI schema_cache_Invoke(IXMLDOMSchemaCollection2* iface,
                                          DISPID dispIdMember, REFIID riid, LCID lcid,
                                          WORD wFlags, DISPPARAMS* pDispParams,
                                          VARIANT* pVarResult, EXCEPINFO* pExcepInfo,
                                          UINT* puArgErr)
{
    schema_cache* This = impl_from_IXMLDOMSchemaCollection2(iface);
    return IDispatchEx_Invoke(&This->dispex.IDispatchEx_iface,
        dispIdMember, riid, lcid, wFlags, pDispParams, pVarResult, pExcepInfo, puArgErr);
}

static HRESULT WINAPI schema_cache_add(IXMLDOMSchemaCollection2* iface, BSTR uri, VARIANT var)
{
    schema_cache *cache = impl_from_IXMLDOMSchemaCollection2(iface);
    xmlChar* name;

    TRACE("%p, %s, %s.\n", iface, debugstr_w(uri), debugstr_variant(&var));

    if (cache->read_only) return E_FAIL;

    name = uri ? xmlchar_from_wchar(uri) : xmlchar_from_wchar(emptyW);

    switch (V_VT(&var))
    {
        case VT_NULL:
            {
                cache_remove_entry(cache, name);
            }
            break;

        case VT_BSTR:
            {
                cache_entry *entry;
                HRESULT hr;

                if (FAILED(hr = cache_entry_from_url(cache, V_BSTR(&var), name, &entry)))
                {
                    free(name);
                    return hr;
                }

                cache_entry_add_ref(entry);
                cache_add_entry(cache, name, entry);
            }
            break;

        case VT_DISPATCH:
        case VT_UNKNOWN:
            {
                xmlDocPtr doc = NULL;
                cache_entry* entry;
                CacheEntryType type;
                IXMLDOMNode* domnode = NULL;
                IXMLDOMDocument *domdoc;
                BSTR xml;

                IUnknown_QueryInterface(V_UNKNOWN(&var), &IID_IXMLDOMNode, (void**)&domnode);

                if (domnode)
                {
                    DOMNodeType type;

                    IXMLDOMNode_get_nodeType(domnode, &type);
                    if (type == NODE_ELEMENT || type == NODE_DOCUMENT)
                    {
                        IXMLDOMNode_get_xml(domnode, &xml);
                    }
                    else
                    {
                        IXMLDOMNode_get_ownerDocument(domnode, &domdoc);
                        IXMLDOMDocument_get_xml(domdoc, &xml);
                        IXMLDOMDocument_Release(domdoc);
                    }

                    IXMLDOMNode_Release(domnode);

                    doc = create_xmldoc_for_text(xml);
                    SysFreeString(xml);
                }

                if (!doc)
                {
                    free(name);
                    return E_INVALIDARG;
                }

                type = cache_type_from_xmlDocPtr(doc);
                if (type == CacheEntryType_XSD && cache->version == MSXML6 && !cache->validateOnLoad)
                {
                    HRESULT hr = cache_add_pending(cache, name, doc);
                    free(name);
                    return hr;
                }

                if (type == CacheEntryType_XSD)
                {
                    entry = cache_entry_from_xsd_doc(cache, doc, name);
                }
                else if (type == CacheEntryType_XDR)
                {
                    entry = cache_entry_from_xdr_doc(cache, doc, name);
                }
                else
                {
                    WARN("invalid schema!\n");
                    entry = NULL;
                }
                xmlFreeDoc(doc);

                if (entry)
                {
                    cache_entry_add_ref(entry);
                }
                else
                {
                    free(name);
                    return E_FAIL;
                }

                cache_add_entry(cache, name, entry);
            }
            break;

        default:
            FIXME("arg type is not supported, %s\n", debugstr_variant(&var));
            free(name);
            return E_INVALIDARG;
    }
    free(name);
    return S_OK;
}

static HRESULT WINAPI schema_cache_get(IXMLDOMSchemaCollection2* iface, BSTR uri,
                                       IXMLDOMNode** node)
{
    schema_cache *cache = impl_from_IXMLDOMSchemaCollection2(iface);
    cache_entry* entry;
    xmlChar* name;
    HRESULT hr;
    VARIANT v;

    TRACE("%p, %s, %p.\n", iface, debugstr_w(uri), node);

    if (cache->version == MSXML6)
    {
        if (node) *node = NULL;
        return E_NOTIMPL;
    }

    if (!node)
        return E_POINTER;

    *node = NULL;

    name = uri ? xmlchar_from_wchar(uri) : xmlchar_from_wchar(emptyW);
    entry = (cache_entry *) xmlHashLookup(cache->cache, name);
    free(name);

    /* TODO: this should be read-only */
    if (entry && entry->doc)
    {
        ISequentialStream *stream;
        IXMLDOMDocument *doc;
        xmlBufferPtr buffer;
        xmlSaveCtxtPtr save;
        VARIANT_BOOL b;

        buffer = xmlBufferCreate();
        save = xmlSaveToBuffer(buffer, "UTF-8", 0);
        xmlSaveDoc(save, entry->doc);

        dom_document_create(cache->version, (void **)&doc);
        dom_document_set_origin((IXMLDOMDocument3 *)doc, &cache->origin);
        if (SUCCEEDED(hr = stream_wrapper_create(xmlBufferContent(buffer), xmlBufferLength(buffer), &stream)))
        {
            V_VT(&v) = VT_UNKNOWN;
            V_UNKNOWN(&v) = (IUnknown *)stream;
            hr = IXMLDOMDocument_load(doc, v, &b);
            ISequentialStream_Release(stream);
        }

        xmlSaveClose(save);
        xmlBufferFree(buffer);

        hr = IXMLDOMDocument_QueryInterface(doc, &IID_IXMLDOMNode, (void **)node);
        IXMLDOMDocument_Release(doc);

        return hr;
    }

    return S_OK;
}

static HRESULT WINAPI schema_cache_remove(IXMLDOMSchemaCollection2 *iface, BSTR uri)
{
    schema_cache *cache = impl_from_IXMLDOMSchemaCollection2(iface);
    xmlChar *name;

    TRACE("%p, %s.\n", iface, debugstr_w(uri));

    if (cache->version == MSXML6) return E_NOTIMPL;

    name = uri ? xmlchar_from_wchar(uri) : xmlchar_from_wchar(emptyW);
    cache_remove_entry(cache, name);
    free(name);
    return S_OK;
}

static HRESULT WINAPI schema_cache_get_length(IXMLDOMSchemaCollection2 *iface, LONG *length)
{
    schema_cache *cache = impl_from_IXMLDOMSchemaCollection2(iface);

    TRACE("%p, %p.\n", iface, length);

    if (!length)
        return E_POINTER;

    *length = cache->count;
    return S_OK;
}

static HRESULT WINAPI schema_cache_get_namespaceURI(IXMLDOMSchemaCollection2* iface,
                                                    LONG index, BSTR* uri)
{
    schema_cache* This = impl_from_IXMLDOMSchemaCollection2(iface);

    TRACE("%p, %ld, %p.\n", iface, index, uri);

    /* As far outside as one that is too large */
    if (index < 0)
        index = MAXLONG;

    if (!uri)
        return E_POINTER;

    if (This->version == MSXML6)
        *uri = NULL;

    if (index >= This->count)
        return E_FAIL;

    *uri = bstr_from_xmlChar(This->uris[index]);
    return S_OK;
}

static HRESULT WINAPI schema_cache_get_namespaceURI_locked(IXMLDOMSchemaCollection2 *iface, LONG index, BSTR *uri)
{
    schema_cache *cache = impl_from_IXMLDOMSchemaCollection2(iface);
    HRESULT hr;

    EnterCriticalSection(&cache->cs);
    hr = schema_cache_get_namespaceURI(iface, index, uri);
    LeaveCriticalSection(&cache->cs);

    return hr;
}

static void cache_copy(void* data, void* dest, const xmlChar* name)
{
    schema_cache* This = (schema_cache*) dest;
    cache_entry* entry = (cache_entry*) data;

    if (xmlHashLookup(This->cache, name) == NULL)
    {
        cache_entry_add_ref(entry);
        cache_add_entry(This, name, entry);
    }
}

static HRESULT WINAPI schema_cache_addCollection(IXMLDOMSchemaCollection2 *iface,
        IXMLDOMSchemaCollection *collection)
{
    schema_cache* This = impl_from_IXMLDOMSchemaCollection2(iface);
    schema_cache *That, *first, *second;

    TRACE("%p, %p.\n", iface, collection);

    if (!collection)
        return E_POINTER;

    That = unsafe_impl_from_IXMLDOMSchemaCollection(collection);
    if (!That)
    {
        ERR("external collection implementation\n");
        return E_FAIL;
    }

    /* always in the same order, another thread may add them the other way round */
    first = This < That ? This : That;
    second = This < That ? That : This;
    EnterCriticalSection(&first->cs);
    EnterCriticalSection(&second->cs);

    cache_compile_pending(That);

    /* TODO: detect errors while copying & return E_FAIL */
    xmlHashScan(That->cache, cache_copy, This);

    LeaveCriticalSection(&second->cs);
    LeaveCriticalSection(&first->cs);

    return S_OK;
}

static HRESULT WINAPI schema_cache_get__newEnum(IXMLDOMSchemaCollection2 *iface, IUnknown **enumv)
{
    TRACE("%p, %p.\n", iface, enumv);

    cache_compile_pending(impl_from_IXMLDOMSchemaCollection2(iface));

    return create_enumvariant((IUnknown *)iface, TRUE, &schemacache_enumvariant, (IEnumVARIANT **)enumv);
}

static HRESULT WINAPI schema_cache_validate(IXMLDOMSchemaCollection2* iface)
{
    schema_cache *cache = impl_from_IXMLDOMSchemaCollection2(iface);

    if (cache->version == MSXML6)
    {
        HRESULT hr;

        TRACE("%p.\n", iface);

        /* a schema that does not compile now is not in the collection any more */
        EnterCriticalSection(&cache->cs);
        hr = cache_compile_pending(cache);
        while (hr == E_FAIL && cache->pending_count)
            cache_remove_pending(cache, cache->pending[0].uri);
        LeaveCriticalSection(&cache->cs);
        return hr;
    }

    FIXME("%p: stub\n", iface);

    return E_NOTIMPL;
}

static HRESULT WINAPI schema_cache_put_validateOnLoad(IXMLDOMSchemaCollection2* iface,
                                                      VARIANT_BOOL value)
{
    schema_cache* This = impl_from_IXMLDOMSchemaCollection2(iface);

    if (This->version == MSXML6)
    {
        TRACE("%p, %d.\n", iface, value);

        /* what waits goes on waiting */
        This->validateOnLoad = value;
        return S_OK;
    }

    FIXME("(%p)->(%d): stub\n", This, value);

    This->validateOnLoad = value;
    /* it's ok to disable it, cause we don't validate on load anyway */
    if (value == VARIANT_FALSE) return S_OK;

    return E_NOTIMPL;
}

static HRESULT WINAPI schema_cache_get_validateOnLoad(IXMLDOMSchemaCollection2 *iface, VARIANT_BOOL *value)
{
    schema_cache *cache = impl_from_IXMLDOMSchemaCollection2(iface);

    TRACE("%p, %p.\n", iface, value);

    if (!value) return E_POINTER;
    *value = cache->validateOnLoad;

    return S_OK;
}

static HRESULT WINAPI schema_cache_getSchema(IXMLDOMSchemaCollection2 *iface, BSTR namespaceURI, ISchema **schema)
{
    FIXME("%p, %s, %p: stub\n", iface, debugstr_w(namespaceURI), schema);

    if (schema)
        *schema = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI schema_cache_getDeclaration(IXMLDOMSchemaCollection2 *iface, IXMLDOMNode *node, ISchemaItem **item)
{
    FIXME("%p, %p, %p: stub\n", iface, node, item);

    if (item)
        *item = NULL;
    return E_NOTIMPL;
}

static const struct IXMLDOMSchemaCollection2Vtbl XMLDOMSchemaCollection2Vtbl =
{
    schema_cache_QueryInterface,
    schema_cache_AddRef,
    schema_cache_Release,
    schema_cache_GetTypeInfoCount,
    schema_cache_GetTypeInfo,
    schema_cache_GetIDsOfNames,
    schema_cache_Invoke,
    schema_cache_add,
    schema_cache_get,
    schema_cache_remove,
    schema_cache_get_length,
    schema_cache_get_namespaceURI_locked,
    schema_cache_addCollection,
    schema_cache_get__newEnum,
    schema_cache_validate,
    schema_cache_put_validateOnLoad,
    schema_cache_get_validateOnLoad,
    schema_cache_getSchema,
    schema_cache_getDeclaration
};

static xmlSchemaElementPtr lookup_schema_elemDecl(xmlSchemaPtr schema, const xmlChar *name, const xmlChar *uri)
{
    xmlSchemaElementPtr decl = NULL;
    xmlChar const* nsURI = uri;

    TRACE("%p, %s, %s.\n", schema, debugstr_a((const char *)name), debugstr_a((const char *)uri));

    if (xmlStrEqual(nsURI, schema->targetNamespace))
        decl = xmlHashLookup(schema->elemDecl, name);

    if (!decl && xmlHashSize(schema->schemasImports) > 1)
    {
        FIXME("declaration not found in main schema - need to check schema imports!\n");
        /*xmlSchemaImportPtr import;
        if (nsURI == NULL)
            import = xmlHashLookup(schema->schemasImports, XML_SCHEMAS_NO_NAMESPACE);
        else
            import = xmlHashLookup(schema->schemasImports, node->ns->href);

        if (import != NULL)
            decl = xmlHashLookup(import->schema->elemDecl, node->name);*/
    }

    return decl;
}

static inline xmlNodePtr lookup_schema_element(xmlSchemaPtr schema, const xmlChar *name, const xmlChar *uri)
{
    xmlSchemaElementPtr decl = lookup_schema_elemDecl(schema, name, uri);
    while (decl != NULL && decl->refDecl != NULL)
        decl = decl->refDecl;
    return (decl != NULL)? decl->node : NULL;
}

/* errors counts what is wrong in the tree */
HRESULT SchemaCache_validate_tree(IXMLDOMSchemaCollection2* iface, xmlNodePtr tree, LONG *errors)
{
    schema_cache* This = impl_from_IXMLDOMSchemaCollection2(iface);
    cache_entry *entry;
    HRESULT hr = E_FAIL;

    TRACE("(%p, %p)\n", This, tree);

    if (!tree)
        return E_POINTER;

    if (tree->type == XML_DOCUMENT_NODE)
        tree = xmlDocGetRootElement(tree->doc);

    EnterCriticalSection(&This->cs);
    cache_compile_pending(This);
    if ((entry = get_entry(This, get_node_nsURI(tree))))
        cache_entry_add_ref(entry);
    LeaveCriticalSection(&This->cs);

    /* TODO: if the ns is not in the cache, and it's a URL,
     *       do we try to load from that? */
    if (entry && entry->schema)
        hr = Schema_validate_tree(entry->schema, tree, errors);
    else
        WARN("no schema found for xmlns=%s\n", get_node_nsURI(tree));

    if (entry)
        cache_entry_release(entry);

    return hr;
}

XDR_DT SchemaCache_get_node_dt(IXMLDOMSchemaCollection2* iface, const WCHAR *nameW, const WCHAR *uriW)
{
    schema_cache *cache = impl_from_IXMLDOMSchemaCollection2(iface);
    xmlSchemaPtr schema = NULL;
    XDR_DT dt = DT_INVALID;
    xmlChar *uri, *name;
    cache_entry *entry;

    TRACE("%p, %s, %s.\n", cache, debugstr_w(nameW), debugstr_w(uriW));

    uri = uriW ? xmlchar_from_wchar(uriW) : NULL;
    name = xmlchar_from_wchar(nameW);

    EnterCriticalSection(&cache->cs);
    cache_compile_pending(cache);
    if ((entry = get_entry(cache, uri)))
    {
        cache_entry_add_ref(entry);
        schema = entry->schema;
    }
    LeaveCriticalSection(&cache->cs);

    if (uri && xmlStrEqual(uri, DT_nsURI))
    {
        dt = str_to_dt(name, -1);
    }
    else if (schema)
    {
        xmlChar* str;
        xmlNodePtr schema_node = lookup_schema_element(schema, name, uri);

        str = xmlGetNsProp(schema_node, BAD_CAST "dt", DT_nsURI);
        if (str)
        {
            dt = str_to_dt(str, -1);
            xmlFree(str);
        }
    }

    if (entry)
        cache_entry_release(entry);
    free(uri);
    free(name);

    return dt;
}

static inline schema_cache *impl_from_IObjectWithSite(IObjectWithSite *iface)
{
    return CONTAINING_RECORD(iface, schema_cache, IObjectWithSite_iface);
}

static HRESULT WINAPI schema_cache_site_QueryInterface(IObjectWithSite *iface, REFIID riid, void **obj)
{
    schema_cache *cache = impl_from_IObjectWithSite(iface);
    return IXMLDOMSchemaCollection2_QueryInterface(&cache->IXMLDOMSchemaCollection2_iface, riid, obj);
}

static ULONG WINAPI schema_cache_site_AddRef(IObjectWithSite *iface)
{
    schema_cache *cache = impl_from_IObjectWithSite(iface);
    return IXMLDOMSchemaCollection2_AddRef(&cache->IXMLDOMSchemaCollection2_iface);
}

static ULONG WINAPI schema_cache_site_Release(IObjectWithSite *iface)
{
    schema_cache *cache = impl_from_IObjectWithSite(iface);
    return IXMLDOMSchemaCollection2_Release(&cache->IXMLDOMSchemaCollection2_iface);
}

static HRESULT WINAPI schema_cache_site_SetSite(IObjectWithSite *iface, IUnknown *site)
{
    schema_cache *cache = impl_from_IObjectWithSite(iface);
    IUnknown *previous = cache->site;
    IUri *previous_uri = cache->origin.uri;

    TRACE("%p, %p.\n", iface, site);

    if (site)
        IUnknown_AddRef(site);
    cache->site = site;
    cache->origin.uri = site ? get_base_uri(site) : NULL;
    if (previous_uri)
        IUri_Release(previous_uri);
    if (previous)
        IUnknown_Release(previous);

    return S_OK;
}

static HRESULT WINAPI schema_cache_site_GetSite(IObjectWithSite *iface, REFIID riid, void **obj)
{
    schema_cache *cache = impl_from_IObjectWithSite(iface);

    TRACE("%p, %s, %p.\n", iface, debugstr_guid(riid), obj);

    if (!obj)
        return E_POINTER;

    *obj = NULL;
    if (!cache->site)
        return cache->version == MSXML6 ? E_FAIL : S_OK;

    return IUnknown_QueryInterface(cache->site, riid, obj);
}

static const IObjectWithSiteVtbl schema_cache_site_vtbl =
{
    schema_cache_site_QueryInterface,
    schema_cache_site_AddRef,
    schema_cache_site_Release,
    schema_cache_site_SetSite,
    schema_cache_site_GetSite
};

static inline schema_cache *impl_from_IObjectSafety(IObjectSafety *iface)
{
    return CONTAINING_RECORD(iface, schema_cache, IObjectSafety_iface);
}

static HRESULT WINAPI schema_cache_safety_QueryInterface(IObjectSafety *iface, REFIID riid, void **obj)
{
    schema_cache *cache = impl_from_IObjectSafety(iface);
    return IXMLDOMSchemaCollection2_QueryInterface(&cache->IXMLDOMSchemaCollection2_iface, riid, obj);
}

static ULONG WINAPI schema_cache_safety_AddRef(IObjectSafety *iface)
{
    schema_cache *cache = impl_from_IObjectSafety(iface);
    return IXMLDOMSchemaCollection2_AddRef(&cache->IXMLDOMSchemaCollection2_iface);
}

static ULONG WINAPI schema_cache_safety_Release(IObjectSafety *iface)
{
    schema_cache *cache = impl_from_IObjectSafety(iface);
    return IXMLDOMSchemaCollection2_Release(&cache->IXMLDOMSchemaCollection2_iface);
}

#define SAFETY_SUPPORTED_OPTIONS (INTERFACESAFE_FOR_UNTRUSTED_CALLER|INTERFACESAFE_FOR_UNTRUSTED_DATA|INTERFACE_USES_SECURITY_MANAGER)

static HRESULT WINAPI schema_cache_safety_GetInterfaceSafetyOptions(IObjectSafety *iface, REFIID riid,
        DWORD *supported, DWORD *enabled)
{
    schema_cache *cache = impl_from_IObjectSafety(iface);

    TRACE("%p, %s, %p, %p.\n", iface, debugstr_guid(riid), supported, enabled);

    if (!supported || !enabled)
        return E_POINTER;

    *supported = SAFETY_SUPPORTED_OPTIONS;
    *enabled = cache->origin.safety_options;

    return S_OK;
}

static HRESULT WINAPI schema_cache_safety_SetInterfaceSafetyOptions(IObjectSafety *iface, REFIID riid,
        DWORD mask, DWORD enabled)
{
    schema_cache *cache = impl_from_IObjectSafety(iface);

    TRACE("%p, %s, %lx, %lx.\n", iface, debugstr_guid(riid), mask, enabled);

    if (mask & ~SAFETY_SUPPORTED_OPTIONS)
        return E_FAIL;

    cache->origin.safety_options = (cache->origin.safety_options & ~mask) | (mask & enabled);

    return S_OK;
}

#undef SAFETY_SUPPORTED_OPTIONS

static const IObjectSafetyVtbl schema_cache_safety_vtbl =
{
    schema_cache_safety_QueryInterface,
    schema_cache_safety_AddRef,
    schema_cache_safety_Release,
    schema_cache_safety_GetInterfaceSafetyOptions,
    schema_cache_safety_SetInterfaceSafetyOptions
};

static const tid_t schemacache_iface_tids[] =
{
    IXMLDOMSchemaCollection2_tid,
    0
};

static dispex_static_data_t schemacache_dispex =
{
    NULL,
    IXMLDOMSchemaCollection2_tid,
    NULL,
    schemacache_iface_tids
};

HRESULT SchemaCache_create(MSXML_VERSION version, void **ret)
{
    schema_cache *object;

    TRACE("%d, %p.\n", version, ret);

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;

    object->IXMLDOMSchemaCollection2_iface.lpVtbl = &XMLDOMSchemaCollection2Vtbl;
    object->IObjectWithSite_iface.lpVtbl = &schema_cache_site_vtbl;
    object->IObjectSafety_iface.lpVtbl = &schema_cache_safety_vtbl;
    InitializeCriticalSection(&object->cs);
    object->cache = xmlHashCreate(DEFAULT_HASHTABLE_SIZE);
    object->allocated = 10;
    object->uris = malloc(object->allocated * sizeof(xmlChar*));
    object->refcount = 1;
    object->version = version;
    object->validateOnLoad = VARIANT_TRUE;
    init_dispex(&object->dispex, (IUnknown *)&object->IXMLDOMSchemaCollection2_iface, &schemacache_dispex);

    *ret = &object->IXMLDOMSchemaCollection2_iface;

    return S_OK;
}
