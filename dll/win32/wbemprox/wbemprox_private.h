/*
 * Copyright 2009 Hans Leidekker for CodeWeavers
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

#pragma once

#include "wine/debug.h"
#include "wine/heap.h"
#include "wine/list.h"
#ifdef __REACTOS__
#include <winnls.h>
#endif

extern IClientSecurity client_security DECLSPEC_HIDDEN;
extern struct list *table_list DECLSPEC_HIDDEN;

enum param_direction
{
    PARAM_OUT   = -1,
    PARAM_INOUT = 0,
    PARAM_IN    = 1
};

#define CIM_TYPE_MASK    0x00000fff

#define COL_TYPE_MASK    0x0000ffff
#define COL_FLAG_DYNAMIC 0x00010000
#define COL_FLAG_KEY     0x00020000
#define COL_FLAG_METHOD  0x00040000
#define COL_FLAG_NULL    0x00080000  /* ReactOS: the property is part of the class and always NULL */

typedef HRESULT (class_method)(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **);

enum operator
{
    OP_EQ      = 1,
    OP_AND     = 2,
    OP_OR      = 3,
    OP_GT      = 4,
    OP_LT      = 5,
    OP_LE      = 6,
    OP_GE      = 7,
    OP_NE      = 8,
    OP_ISNULL  = 9,
    OP_NOTNULL = 10,
    OP_LIKE    = 11,
    OP_NOT     = 12
};

struct expr;
struct complex_expr
{
    enum operator op;
    struct expr *left;
    struct expr *right;
};

enum expr_type
{
    EXPR_COMPLEX = 1,
    EXPR_UNARY   = 2,
    EXPR_PROPVAL = 3,
    EXPR_SVAL    = 4,
    EXPR_IVAL    = 5,
    EXPR_BVAL    = 6
};

struct expr
{
    enum expr_type type;
    union
    {
        struct complex_expr expr;
        const struct property *propval;
        const WCHAR *sval;
        int ival;
    } u;
};

struct column
{
    const WCHAR *name;
    UINT type;
};

enum fill_status
{
    FILL_STATUS_FAILED = -1,
    FILL_STATUS_UNFILTERED,
    FILL_STATUS_FILTERED
};

#define TABLE_FLAG_DYNAMIC 0x00000001

struct table
{
    const WCHAR *name;
    UINT num_cols;
    const struct column *columns;
    UINT num_rows;
    UINT num_rows_allocated;
    BYTE *data;
    enum fill_status (*fill)(struct table *, const struct expr *cond);
    UINT flags;
    struct list entry;
    LONG refs;
};

struct property
{
    const WCHAR *name;
    const WCHAR *class;
    const struct property *next;
};

struct array
{
    UINT elem_size;
    UINT count;
    void *ptr;
};

struct field
{
    UINT type;
    union
    {
        LONGLONG ival;
        WCHAR *sval;
        struct array *aval;
    } u;
};

struct record
{
    UINT count;
    struct field *fields;
    struct table *table;
};

struct keyword
{
    const WCHAR *name;
    const WCHAR *value;
    const struct keyword *next;
};

enum view_type
{
    VIEW_TYPE_SELECT,
    VIEW_TYPE_ASSOCIATORS,
};

#ifdef __REACTOS__
/* the namespaces this provider serves */
enum wbm_namespace
{
    WBEMPROX_NAMESPACE_ROOT,
    WBEMPROX_NAMESPACE_CIMV2,
    WBEMPROX_NAMESPACE_DEFAULT,
    WBEMPROX_NAMESPACE_INTEROP,
    WBEMPROX_NAMESPACE_INTEROP_MS409,
    WBEMPROX_NAMESPACE_STANDARDCIMV2,
    WBEMPROX_NAMESPACE_LAST
};
#endif

struct view
{
    enum view_type type;
    const WCHAR *path;                      /* ASSOCIATORS OF query */
    const struct keyword *keywordlist;
    const struct property *proplist;        /* SELECT query */
    const struct expr *cond;
    UINT table_count;
    struct table **table;
    UINT result_count;
    UINT *result;
#ifdef __REACTOS__
    enum wbm_namespace ns;
    UINT *result_table;                     /* SELECT over a class and its subclasses: table of each result */
    BOOL references;                        /* REFERENCES OF query */
    IEnumWbemClassObject *objects;          /* class objects of a SchemaOnly or ClassDefsOnly query */
#endif
};

struct query
{
    LONG refs;
    struct view *view;
    struct list mem;
};

#ifdef __REACTOS__
/* a key property of an instance a method runs on must be a non-empty string */
static inline BOOL is_valid_key_string( const VARIANT *v )
{
    return V_VT( v ) == VT_BSTR && V_BSTR( v ) && V_BSTR( v )[0];
}
#endif

struct path
{
    WCHAR *class;
    UINT   class_len;
    WCHAR *filter;
    UINT   filter_len;
#ifdef __REACTOS__
    BOOL   singleton; /* "Class=@": the one instance of the class */
#endif
};

HRESULT parse_path( const WCHAR *, struct path ** ) DECLSPEC_HIDDEN;
void free_path( struct path * ) DECLSPEC_HIDDEN;
WCHAR *query_from_path( const struct path * ) DECLSPEC_HIDDEN;

struct query *create_query(void) DECLSPEC_HIDDEN;
void free_query( struct query * ) DECLSPEC_HIDDEN;
struct query *addref_query( struct query * ) DECLSPEC_HIDDEN;
void release_query( struct query *query ) DECLSPEC_HIDDEN;
HRESULT exec_query( const WCHAR *, IEnumWbemClassObject ** ) DECLSPEC_HIDDEN;
HRESULT parse_query( const WCHAR *, struct view **, struct list * ) DECLSPEC_HIDDEN;
HRESULT create_view( enum view_type, const WCHAR *, const struct keyword *, const WCHAR *, const struct property *,
                     const struct expr *, struct view ** ) DECLSPEC_HIDDEN;
void destroy_view( struct view * ) DECLSPEC_HIDDEN;
HRESULT execute_view( struct view * ) DECLSPEC_HIDDEN;
struct table *get_view_table( const struct view *, UINT ) DECLSPEC_HIDDEN;
void init_table_list( void ) DECLSPEC_HIDDEN;
#ifdef __REACTOS__
/* One recursive lock serialises everything that refills or reads the process-global tables
 * (exec_select_view clear/fill, row readers, method lookup): a refill frees the rows other
 * enumerators index into. */
void lock_tables( void ) DECLSPEC_HIDDEN;
void unlock_tables( void ) DECLSPEC_HIDDEN;
#endif
struct table *grab_table( const WCHAR * ) DECLSPEC_HIDDEN;
struct table *addref_table( struct table * ) DECLSPEC_HIDDEN;
void release_table( struct table * ) DECLSPEC_HIDDEN;
struct table *create_table( const WCHAR *, UINT, const struct column *, UINT, UINT, BYTE *,
                            enum fill_status (*)(struct table *, const struct expr *) ) DECLSPEC_HIDDEN;
BOOL add_table( struct table * ) DECLSPEC_HIDDEN;
void free_columns( struct column *, UINT ) DECLSPEC_HIDDEN;
void free_row_values( const struct table *, UINT ) DECLSPEC_HIDDEN;
void clear_table( struct table * ) DECLSPEC_HIDDEN;
void free_table( struct table * ) DECLSPEC_HIDDEN;
UINT get_type_size( CIMTYPE ) DECLSPEC_HIDDEN;
HRESULT eval_cond( const struct table *, UINT, const struct expr *, LONGLONG *, UINT * ) DECLSPEC_HIDDEN;
HRESULT get_column_index( const struct table *, const WCHAR *, UINT * ) DECLSPEC_HIDDEN;
HRESULT get_value( const struct table *, UINT, UINT, LONGLONG * ) DECLSPEC_HIDDEN;
BSTR get_value_bstr( const struct table *, UINT, UINT ) DECLSPEC_HIDDEN;
HRESULT set_value( const struct table *, UINT, UINT, LONGLONG, CIMTYPE ) DECLSPEC_HIDDEN;
BOOL is_method( const struct table *, UINT ) DECLSPEC_HIDDEN;
HRESULT get_method( const struct table *, const WCHAR *, class_method ** ) DECLSPEC_HIDDEN;
HRESULT get_propval( const struct view *, UINT, const WCHAR *, VARIANT *, CIMTYPE *, LONG * ) DECLSPEC_HIDDEN;
HRESULT put_propval( const struct view *, UINT, const WCHAR *, VARIANT *, CIMTYPE ) DECLSPEC_HIDDEN;
HRESULT to_longlong( VARIANT *, LONGLONG *, CIMTYPE * ) DECLSPEC_HIDDEN;
SAFEARRAY *to_safearray( const struct array *, CIMTYPE ) DECLSPEC_HIDDEN;
VARTYPE to_vartype( CIMTYPE ) DECLSPEC_HIDDEN;
void destroy_array( struct array *, CIMTYPE ) DECLSPEC_HIDDEN;
BOOL is_result_prop( const struct view *, const WCHAR * ) DECLSPEC_HIDDEN;
HRESULT get_properties( const struct view *, UINT, LONG, SAFEARRAY ** ) DECLSPEC_HIDDEN;
HRESULT get_object( const WCHAR *, IWbemClassObject ** ) DECLSPEC_HIDDEN;
BSTR get_method_name( const WCHAR *, UINT ) DECLSPEC_HIDDEN;
void set_variant( VARTYPE, LONGLONG, void *, VARIANT * ) DECLSPEC_HIDDEN;
HRESULT create_signature( const WCHAR *, const WCHAR *, enum param_direction,
                          IWbemClassObject ** ) DECLSPEC_HIDDEN;

#ifdef __REACTOS__
/* schema.c: class hierarchy, namespaces and property order of the Windows schema */
HRESULT exec_query_ns( enum wbm_namespace, const WCHAR *, IEnumWbemClassObject ** ) DECLSPEC_HIDDEN;
HRESULT exec_query_flags( enum wbm_namespace, const WCHAR *, LONG, IEnumWbemClassObject ** ) DECLSPEC_HIDDEN;
HRESULT EnumWbemClassObjectError_create( HRESULT, IEnumWbemClassObject ** ) DECLSPEC_HIDDEN;
BOOL is_disk_walk_table( const struct table * ) DECLSPEC_HIDDEN;
/* assoc.c: ASSOCIATORS OF and REFERENCES OF */
HRESULT exec_assoc_query( struct view * ) DECLSPEC_HIDDEN;
WCHAR *build_reference_path( const WCHAR *, const WCHAR *, const WCHAR * ) DECLSPEC_HIDDEN;
WCHAR *build_row_reference_path( const struct table *, UINT ) DECLSPEC_HIDDEN;
HRESULT get_object_ns( enum wbm_namespace, const WCHAR *, IWbemClassObject ** ) DECLSPEC_HIDDEN;
HRESULT create_class_enum( enum wbm_namespace, const WCHAR *, LONG, IEnumWbemClassObject ** ) DECLSPEC_HIDDEN;
HRESULT create_class_view_object( enum wbm_namespace, const WCHAR *, IWbemClassObject ** ) DECLSPEC_HIDDEN;
const WCHAR *get_enum_class_name( IEnumWbemClassObject *, UINT ) DECLSPEC_HIDDEN;
HRESULT EnumWbemClassObjectArray_create( IWbemClassObject **, UINT, IEnumWbemClassObject ** ) DECLSPEC_HIDDEN;
HRESULT resolve_view_namespace( struct view *, enum wbm_namespace ) DECLSPEC_HIDDEN;
BOOL parse_namespace( const WCHAR *, enum wbm_namespace * ) DECLSPEC_HIDDEN;
const WCHAR *get_namespace_path( enum wbm_namespace ) DECLSPEC_HIDDEN;
void init_schema_tables( struct list * ) DECLSPEC_HIDDEN;
const WCHAR *get_superclass( const WCHAR * ) DECLSPEC_HIDDEN;
const WCHAR *get_superclass_ns( const WCHAR *, enum wbm_namespace ) DECLSPEC_HIDDEN;
BOOL is_subclass( const WCHAR *, const WCHAR * ) DECLSPEC_HIDDEN;
BOOL is_subclass_ns( const WCHAR *, const WCHAR *, enum wbm_namespace ) DECLSPEC_HIDDEN;
BOOL is_table_visible( const WCHAR *, enum wbm_namespace ) DECLSPEC_HIDDEN;
BOOL is_namespace_table( const struct table * ) DECLSPEC_HIDDEN;
BOOL is_class_method( const WCHAR *, const WCHAR * ) DECLSPEC_HIDDEN;
void get_column_order( const struct table *, UINT * ) DECLSPEC_HIDDEN;
SAFEARRAY *get_derivation( const WCHAR *, enum wbm_namespace ) DECLSPEC_HIDDEN;
/* standardcimv2.c, with helpers of builtin.c */
void init_scv2_tables( struct list * ) DECLSPEC_HIDDEN;
BOOL match_row( const struct table *, UINT, const struct expr *, enum fill_status * ) DECLSPEC_HIDDEN;
BOOL resize_table( struct table *, UINT, UINT ) DECLSPEC_HIDDEN;
struct array *new_string_array( UINT, const WCHAR ** ) DECLSPEC_HIDDEN;
UINT get_synth_qualifiers( const WCHAR *, const WCHAR *, BOOL, const WCHAR **, VARIANT *, UINT ) DECLSPEC_HIDDEN;
UINT get_amended_qualifier_names( const WCHAR *, const WCHAR *, BOOL, const WCHAR **, UINT ) DECLSPEC_HIDDEN;
HRESULT get_amended_qualifier( const WCHAR *, const WCHAR *, const WCHAR *, BOOL, VARIANT *, LONG * ) DECLSPEC_HIDDEN;
void class_object_set_amended( IWbemClassObject * ) DECLSPEC_HIDDEN;
void qualifier_set_set_amended( IWbemQualifierSet *, BOOL ) DECLSPEC_HIDDEN;
BOOL get_param_info( const WCHAR *, const WCHAR *, int *, UINT * ) DECLSPEC_HIDDEN;
HRESULT WbemQualifierSet_create_method( const WCHAR *, const WCHAR *, LPVOID * ) DECLSPEC_HIDDEN;
#endif
HRESULT WbemLocator_create(LPVOID *) DECLSPEC_HIDDEN;
HRESULT WbemServices_create(const WCHAR *, LPVOID *) DECLSPEC_HIDDEN;
HRESULT create_class_object(const WCHAR *, IEnumWbemClassObject *, UINT,
                            struct record *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT EnumWbemClassObject_create(struct query *, LPVOID *) DECLSPEC_HIDDEN;
HRESULT WbemQualifierSet_create(const WCHAR *, const WCHAR *, LPVOID *) DECLSPEC_HIDDEN;

HRESULT process_get_owner(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
#ifdef __REACTOS__
HRESULT process_create(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT process_terminate(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT process_get_owner_sid(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT process_set_priority(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT process_attach_debugger(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT os_reboot(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT os_shutdown(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT os_win32shutdown(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT service_change(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT service_change_start_mode(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT service_delete(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
/* method helpers (process.c) */
HRESULT method_begin( const WCHAR *, const WCHAR *, IWbemClassObject **, IWbemClassObject ** ) DECLSPEC_HIDDEN;
HRESULT method_end( HRESULT, IWbemClassObject *, IWbemClassObject *, UINT, IWbemClassObject ** ) DECLSPEC_HIDDEN;
#endif
HRESULT reg_create_key(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT reg_enum_key(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT reg_enum_values(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT reg_get_stringvalue(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT service_pause_service(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT service_resume_service(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT service_start_service(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT service_stop_service(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT security_get_sd(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;
HRESULT security_set_sd(IWbemClassObject *, IWbemClassObject *, IWbemClassObject **) DECLSPEC_HIDDEN;

static inline WCHAR *heap_strdupW( const WCHAR *src )
{
    WCHAR *dst;
    if (!src) return NULL;
    if ((dst = heap_alloc( (lstrlenW( src ) + 1) * sizeof(WCHAR) ))) lstrcpyW( dst, src );
    return dst;
}

static inline WCHAR *heap_strdupAW( const char *src )
{
    int len;
    WCHAR *dst;
    if (!src) return NULL;
    len = MultiByteToWideChar( CP_ACP, 0, src, -1, NULL, 0 );
    if ((dst = heap_alloc( len * sizeof(*dst) ))) MultiByteToWideChar( CP_ACP, 0, src, -1, dst, len );
    return dst;
}

static const WCHAR class_processW[] = {'W','i','n','3','2','_','P','r','o','c','e','s','s',0};
static const WCHAR class_serviceW[] = {'W','i','n','3','2','_','S','e','r','v','i','c','e',0};
static const WCHAR class_stdregprovW[] = {'S','t','d','R','e','g','P','r','o','v',0};
static const WCHAR class_systemsecurityW[] = {'_','_','S','y','s','t','e','m','S','e','c','u','r','i','t','y',0};

static const WCHAR prop_nameW[] = {'N','a','m','e',0};

static const WCHAR method_createkeyW[] = {'C','r','e','a','t','e','K','e','y',0};
static const WCHAR method_enumkeyW[] = {'E','n','u','m','K','e','y',0};
static const WCHAR method_enumvaluesW[] = {'E','n','u','m','V','a','l','u','e','s',0};
static const WCHAR method_getownerW[] = {'G','e','t','O','w','n','e','r',0};
static const WCHAR method_getsdW[] = {'G','e','t','S','D',0};
static const WCHAR method_getstringvalueW[] = {'G','e','t','S','t','r','i','n','g','V','a','l','u','e',0};
static const WCHAR method_pauseserviceW[] = {'P','a','u','s','e','S','e','r','v','i','c','e',0};
static const WCHAR method_resumeserviceW[] = {'R','e','s','u','m','e','S','e','r','v','i','c','e',0};
static const WCHAR method_setsdW[] = {'S','e','t','S','D',0};
static const WCHAR method_startserviceW[] = {'S','t','a','r','t','S','e','r','v','i','c','e',0};
static const WCHAR method_stopserviceW[] = {'S','t','o','p','S','e','r','v','i','c','e',0};

static const WCHAR param_defkeyW[] = {'h','D','e','f','K','e','y',0};
static const WCHAR param_domainW[] = {'D','o','m','a','i','n',0};
static const WCHAR param_namesW[] = {'s','N','a','m','e','s',0};
static const WCHAR param_returnvalueW[] = {'R','e','t','u','r','n','V','a','l','u','e',0};
static const WCHAR param_sdW[] = {'S','D',0};
static const WCHAR param_subkeynameW[] = {'s','S','u','b','K','e','y','N','a','m','e',0};
static const WCHAR param_typesW[] = {'T','y','p','e','s',0};
static const WCHAR param_userW[] = {'U','s','e','r',0};
static const WCHAR param_valueW[] = {'s','V','a','l','u','e',0};
static const WCHAR param_valuenameW[] = {'s','V','a','l','u','e','N','a','m','e',0};
