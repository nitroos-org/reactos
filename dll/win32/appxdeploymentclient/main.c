/*
 * PROJECT:     ReactOS AppXDeploymentClient
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The Windows.Management.Deployment.PackageManager WinRT class, for a system without packages
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The Office Deployment Tool (setup.exe of Microsoft 365 Apps) activates PackageManager and calls
 * FindPackages(name, publisher) to look for a Store copy of Office before it installs. Without the
 * class the C++/WinRT activation throws and setup ends with 0xC0000409 before it writes a log.
 *
 * No packages are installed on this system, so every query returns what Windows 10 returns for a
 * package that is not installed (measured on Windows 10 22H2): an empty collection, or S_OK and a
 * NULL package for a full-name lookup. Deployment operations are not implemented.
 */

#include <stdarg.h>
#include <stdio.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "sddl.h"
#include "objbase.h"
#include "initguid.h"
#include "inspectable.h"
#include "activation.h"
#include "winstring.h"
#include "wine/debug.h"
#include "appxsvc_c.h"
#include "deploy.h"
#include "reactos/appxclient.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

/* appservice.c: Windows.ApplicationModel.AppService.AppServiceConnection */
HRESULT appservice_get_activation_factory(const WCHAR *name, IActivationFactory **out);

static const WCHAR class_name[] = L"Windows.Management.Deployment.PackageManager";
/* What Windows answers for the collection that a FindPackages* call returns */
static const WCHAR packages_class_name[] = L"Windows.Foundation.Collections.IVector`1<Windows.ApplicationModel.Package>";
static const WCHAR users_class_name[] = L"Windows.Foundation.Collections.IVector`1<Windows.Management.Deployment.PackageUserInformation>";

DEFINE_GUID(IID_IPackageManager, 0x9a7d4b65, 0x5e8f, 0x4fc7, 0xa2, 0xe5, 0x7f, 0x69, 0x25, 0xcb, 0x8b, 0x53);
DEFINE_GUID(IID_IPackageManager2, 0xf7aad08d, 0x0840, 0x46f2, 0xb5, 0xd8, 0xca, 0xd4, 0x76, 0x93, 0xa0, 0x95);
DEFINE_GUID(IID_IAsyncInfo_, 0x00000036, 0x0000, 0x0000, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46);
/* pinterface IID of IAsyncOperationWithProgress<DeploymentResult, DeploymentProgress>: computed (SHA-1 rule of WinRT parameterized types, checked against the known IID of IAsyncOperation<AppServiceConnectionStatus>), VERIFY ON ORACLE */
DEFINE_GUID(IID_IAsyncOperationWithProgress_Deployment, 0x5a97aab7, 0xb6ea, 0x55ac, 0xa5, 0xdc, 0xd5, 0xb1, 0x64, 0xd9, 0x4e, 0x94);
DEFINE_GUID(IID_IDeploymentResult, 0x2563b9ae, 0xb77d, 0x4c1f, 0x8a, 0x7b, 0x20, 0xe6, 0xad, 0x51, 0x5e, 0xf3);
DEFINE_GUID(IID_IPackageManager3, 0xdaad9948, 0x36f1, 0x41a7, 0x91, 0x88, 0xbc, 0x26, 0x3e, 0x0d, 0xcb, 0x72);
DEFINE_GUID(IID_IPackageManager4, 0x3c719963, 0xbab6, 0x46bf, 0x8f, 0xf7, 0xda, 0x47, 0x19, 0x23, 0x0a, 0xe6);
DEFINE_GUID(IID_IPackageManager5, 0x711f3117, 0x1afd, 0x4313, 0x97, 0x8c, 0x9b, 0xb6, 0xe1, 0xb8, 0x64, 0xa7);
DEFINE_GUID(IID_IPackageManager6, 0x0847e909, 0x53cd, 0x4e4f, 0x83, 0x2e, 0x57, 0xd1, 0x80, 0xf6, 0xe4, 0x47);
DEFINE_GUID(IID_IPackageManager7, 0xf28654f4, 0x2ba7, 0x4b80, 0x88, 0xd6, 0xbe, 0x15, 0xf9, 0xa2, 0x3f, 0xba);
DEFINE_GUID(IID_IPackageManager8, 0xb8575330, 0x1298, 0x4ee2, 0x80, 0xee, 0x7f, 0x65, 0x9c, 0x5d, 0x27, 0x82);
DEFINE_GUID(IID_IPackageManager9, 0x1aa79035, 0xcc71, 0x4b2e, 0x80, 0xa6, 0xc7, 0x04, 0x1d, 0x85, 0x79, 0xa7);
/* Parameterized interface IIDs (the WinRT pinterface hash of the instantiation) */
DEFINE_GUID(IID_IIterable_Package, 0x69ad6aa7, 0x0c49, 0x5f27, 0xa5, 0xeb, 0xef, 0x4d, 0x59, 0x46, 0x7b, 0x6d);
DEFINE_GUID(IID_IIterator_Package, 0x0217f069, 0x025c, 0x5ee6, 0xa8, 0x7f, 0xe7, 0x82, 0xe3, 0xb6, 0x23, 0xae);
DEFINE_GUID(IID_IIterable_PackageUserInformation, 0x341348b9, 0x52c8, 0x5b57, 0x9e, 0x91, 0xf1, 0x9f, 0x2a, 0x05, 0xb1, 0x88);
DEFINE_GUID(IID_IIterator_PackageUserInformation, 0x75660566, 0xae43, 0x5858, 0xad, 0xa6, 0xd5, 0x7d, 0xda, 0xe9, 0x02, 0x77);

/* Every object here is an IInspectable with a different tail of methods; one header serves them all */
typedef struct object object;
typedef struct
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(object *This, REFIID iid, void **out);
    ULONG (STDMETHODCALLTYPE *AddRef)(object *This);
    ULONG (STDMETHODCALLTYPE *Release)(object *This);
    HRESULT (STDMETHODCALLTYPE *GetIids)(object *This, ULONG *count, IID **iids);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(object *This, HSTRING *name);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(object *This, TrustLevel *level);
} object_vtbl;

struct object
{
    const object_vtbl *vtbl;
};

/* ---- empty collections: IIterable<T> and its IIterator<T> ---- */

typedef struct
{
    object iface;
    LONG ref;
    const GUID *iid;           /* IIterable<T> or IIterator<T> */
    const WCHAR *name;
    BOOL users;                /* T is PackageUserInformation, else Package */
    APPXSVC_PACKAGE *items;    /* the packages (a Package collection; the iterator has its own copy) */
    UINT32 count, pos;
} collection;

static HRESULT collection_create(BOOL users, BOOL iterator, void **out);
static HRESULT packages_collection(APPXSVC_PACKAGE *items, UINT32 count, void **out);
static HRESULT package_create(const APPXSVC_PACKAGE *info, void **out);

static collection *impl_from_object(object *iface)
{
    return CONTAINING_RECORD(iface, collection, iface);
}

static HRESULT STDMETHODCALLTYPE collection_QueryInterface(object *iface, REFIID iid, void **out)
{
    collection *This = impl_from_object(iface);

    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, This->iid))
    {
        *out = iface;
        InterlockedIncrement(&This->ref);
        return S_OK;
    }
    TRACE("%s not supported\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE collection_AddRef(object *iface)
{
    return InterlockedIncrement(&impl_from_object(iface)->ref);
}

static ULONG STDMETHODCALLTYPE collection_Release(object *iface)
{
    collection *This = impl_from_object(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        HeapFree(GetProcessHeap(), 0, This->items);
        HeapFree(GetProcessHeap(), 0, This);
    }
    return ref;
}

static HRESULT STDMETHODCALLTYPE collection_GetIids(object *iface, ULONG *count, IID **iids)
{
    IID *list;

    if (!count || !iids)
        return E_POINTER;
    list = CoTaskMemAlloc(sizeof(IID));
    if (!list)
        return E_OUTOFMEMORY;
    list[0] = *impl_from_object(iface)->iid;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE collection_GetRuntimeClassName(object *iface, HSTRING *name)
{
    const WCHAR *str = impl_from_object(iface)->name;

    if (!name)
        return E_POINTER;
    return WindowsCreateString(str, lstrlenW(str), name);
}

static HRESULT STDMETHODCALLTYPE collection_GetTrustLevel(object *iface, TrustLevel *level)
{
    if (!level)
        return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

/* IIterable<T>::First */
static HRESULT STDMETHODCALLTYPE iterable_First(object *iface, void **iterator)
{
    if (!iterator)
        return E_POINTER;
    collection *This = impl_from_object(iface);
    collection *it;
    HRESULT hr = collection_create(This->users, TRUE, iterator);

    if (FAILED(hr) || !This->count)
        return hr;
    it = impl_from_object(*iterator);
    it->items = HeapAlloc(GetProcessHeap(), 0, This->count * sizeof(*it->items));
    if (!it->items)
    {
        collection_Release(*iterator);
        *iterator = NULL;
        return E_OUTOFMEMORY;
    }
    memcpy(it->items, This->items, This->count * sizeof(*it->items));
    it->count = This->count;
    return S_OK;
}

/* IIterator<T>: an iterator of an empty collection is past its end from the start */
static HRESULT STDMETHODCALLTYPE iterator_get_Current(object *iface, void **current)
{
    collection *This = impl_from_object(iface);

    if (!current)
        return E_POINTER;
    *current = NULL;
    if (This->users || This->pos >= This->count)
        return E_BOUNDS;
    return package_create(&This->items[This->pos], current);
}

static HRESULT STDMETHODCALLTYPE iterator_get_HasCurrent(object *iface, BOOLEAN *has)
{
    collection *This = impl_from_object(iface);

    if (!has)
        return E_POINTER;
    *has = !This->users && This->pos < This->count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_MoveNext(object *iface, BOOLEAN *has)
{
    collection *This = impl_from_object(iface);

    if (!has)
        return E_POINTER;
    if (This->pos < This->count)
        This->pos++;
    *has = !This->users && This->pos < This->count;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE iterator_GetMany(object *iface, UINT32 capacity, void **items, UINT32 *count)
{
    collection *This = impl_from_object(iface);
    UINT32 n = 0;

    if (!count)
        return E_POINTER;
    while (!This->users && n < capacity && This->pos < This->count)
    {
        HRESULT hr = package_create(&This->items[This->pos], &items[n]);
        if (FAILED(hr))
            break;
        n++;
        This->pos++;
    }
    *count = n;
    return S_OK;
}

static const struct
{
    object_vtbl base;
    void *methods[1];
} iterable_vtbl =
{
    {
        collection_QueryInterface,
        collection_AddRef,
        collection_Release,
        collection_GetIids,
        collection_GetRuntimeClassName,
        collection_GetTrustLevel,
    },
    { (void *)iterable_First },
};

static const struct
{
    object_vtbl base;
    void *methods[4];
} iterator_vtbl =
{
    {
        collection_QueryInterface,
        collection_AddRef,
        collection_Release,
        collection_GetIids,
        collection_GetRuntimeClassName,
        collection_GetTrustLevel,
    },
    { (void *)iterator_get_Current, (void *)iterator_get_HasCurrent, (void *)iterator_MoveNext, (void *)iterator_GetMany },
};

static HRESULT collection_create(BOOL users, BOOL iterator, void **out)
{
    collection *This = HeapAlloc(GetProcessHeap(), 0, sizeof(*This));

    *out = NULL;
    if (!This)
        return E_OUTOFMEMORY;
    This->iface.vtbl = iterator ? &iterator_vtbl.base : &iterable_vtbl.base;
    This->ref = 1;
    This->users = users;
    if (users)
        This->iid = iterator ? &IID_IIterator_PackageUserInformation : &IID_IIterable_PackageUserInformation;
    else
        This->iid = iterator ? &IID_IIterator_Package : &IID_IIterable_Package;
    This->name = users ? users_class_name : packages_class_name;
    This->items = NULL;
    This->count = This->pos = 0;
    *out = &This->iface;
    return S_OK;
}

/* an iterable of the packages ITEMS (a heap array, owned from here on) */
static HRESULT packages_collection(APPXSVC_PACKAGE *items, UINT32 count, void **out)
{
    HRESULT hr = collection_create(FALSE, FALSE, out);

    if (FAILED(hr))
    {
        HeapFree(GetProcessHeap(), 0, items);
        return hr;
    }
    impl_from_object(*out)->items = items;
    impl_from_object(*out)->count = count;
    return S_OK;
}

/* ---- Windows.ApplicationModel.Package (IPackage) and PackageId (IPackageId) ---- */

DEFINE_GUID(IID_IPackage_, 0x163c792f, 0xbd75, 0x413c, 0xbf, 0x23, 0xb1, 0xfe, 0x7b, 0x95, 0xd8, 0x25);
DEFINE_GUID(IID_IPackageId_, 0x1adb665e, 0x37c7, 0x4790, 0x99, 0x80, 0xdd, 0x7a, 0xe7, 0x4e, 0x8b, 0xb2);

typedef struct { UINT16 Major, Minor, Build, Revision; } package_version;

typedef struct
{
    object iface;
    LONG ref;
    BOOL id;                   /* a PackageId, else a Package */
    APPXSVC_PACKAGE info;
} package_object;

static HRESULT STDMETHODCALLTYPE package_QueryInterface(object *iface, REFIID iid, void **out)
{
    package_object *This = CONTAINING_RECORD(iface, package_object, iface);

    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) || IsEqualGUID(iid, &IID_IAgileObject) ||
        IsEqualGUID(iid, This->id ? &IID_IPackageId_ : &IID_IPackage_))
    {
        *out = iface;
        InterlockedIncrement(&This->ref);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE package_AddRef(object *iface)
{
    return InterlockedIncrement(&CONTAINING_RECORD(iface, package_object, iface)->ref);
}

static ULONG STDMETHODCALLTYPE package_Release(object *iface)
{
    package_object *This = CONTAINING_RECORD(iface, package_object, iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
        HeapFree(GetProcessHeap(), 0, This);
    return ref;
}

static HRESULT STDMETHODCALLTYPE package_GetIids(object *iface, ULONG *count, IID **iids)
{
    package_object *This = CONTAINING_RECORD(iface, package_object, iface);
    IID *list;

    if (!count || !iids)
        return E_POINTER;
    list = CoTaskMemAlloc(sizeof(IID));
    if (!list)
        return E_OUTOFMEMORY;
    list[0] = This->id ? IID_IPackageId_ : IID_IPackage_;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE package_GetRuntimeClassName(object *iface, HSTRING *name)
{
    static const WCHAR package_name[] = L"Windows.ApplicationModel.Package";
    static const WCHAR id_name[] = L"Windows.ApplicationModel.PackageId";
    package_object *This = CONTAINING_RECORD(iface, package_object, iface);

    if (!name)
        return E_POINTER;
    return This->id ? WindowsCreateString(id_name, ARRAYSIZE(id_name) - 1, name) : WindowsCreateString(package_name, ARRAYSIZE(package_name) - 1, name);
}

static HRESULT STDMETHODCALLTYPE package_GetTrustLevel(object *iface, TrustLevel *level)
{
    if (!level)
        return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT package_object_create(const APPXSVC_PACKAGE *info, BOOL id, const void *vtbl, void **out)
{
    package_object *This = HeapAlloc(GetProcessHeap(), 0, sizeof(*This));

    *out = NULL;
    if (!This)
        return E_OUTOFMEMORY;
    This->iface.vtbl = vtbl;
    This->ref = 1;
    This->id = id;
    This->info = *info;
    *out = &This->iface;
    return S_OK;
}

static HRESULT id_create(const APPXSVC_PACKAGE *info, void **out);

static HRESULT STDMETHODCALLTYPE package_get_Id(object *iface, void **id)
{
    if (!id)
        return E_POINTER;
    return id_create(&CONTAINING_RECORD(iface, package_object, iface)->info, id);
}

static HRESULT STDMETHODCALLTYPE package_get_InstalledLocation(object *iface, void **folder)
{
    FIXME("InstalledLocation: not implemented\n");
    if (folder)
        *folder = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE package_get_IsFramework(object *iface, BOOLEAN *value)
{
    if (!value)
        return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE package_get_Dependencies(object *iface, void **dependencies)
{
    FIXME("Dependencies: not implemented\n");
    if (dependencies)
        *dependencies = NULL;
    return E_NOTIMPL;
}

static const struct { object_vtbl base; void *methods[4]; } package_vtbl =
{
    { package_QueryInterface, package_AddRef, package_Release, package_GetIids, package_GetRuntimeClassName, package_GetTrustLevel },
    { (void *)package_get_Id, (void *)package_get_InstalledLocation, (void *)package_get_IsFramework, (void *)package_get_Dependencies },
};

static HRESULT package_create(const APPXSVC_PACKAGE *info, void **out)
{
    return package_object_create(info, FALSE, &package_vtbl.base, out);
}

static HRESULT id_string(object *iface, int which, HSTRING *value)
{
    const APPXSVC_PACKAGE *info = &CONTAINING_RECORD(iface, package_object, iface)->info;
    const WCHAR *text = which == 0 ? info->Name : which == 1 ? info->ResourceId : which == 2 ? info->Publisher : which == 3 ? info->PublisherId :
                        which == 4 ? info->FullName : info->Family;

    if (!value)
        return E_POINTER;
    return WindowsCreateString(text, lstrlenW(text), value);
}

static HRESULT STDMETHODCALLTYPE id_get_Name(object *iface, HSTRING *v) { return id_string(iface, 0, v); }
static HRESULT STDMETHODCALLTYPE id_get_ResourceId(object *iface, HSTRING *v) { return id_string(iface, 1, v); }
static HRESULT STDMETHODCALLTYPE id_get_Publisher(object *iface, HSTRING *v) { return id_string(iface, 2, v); }
static HRESULT STDMETHODCALLTYPE id_get_PublisherId(object *iface, HSTRING *v) { return id_string(iface, 3, v); }
static HRESULT STDMETHODCALLTYPE id_get_FullName(object *iface, HSTRING *v) { return id_string(iface, 4, v); }
static HRESULT STDMETHODCALLTYPE id_get_FamilyName(object *iface, HSTRING *v) { return id_string(iface, 5, v); }

static HRESULT STDMETHODCALLTYPE id_get_Version(object *iface, package_version *version)
{
    const APPXSVC_PACKAGE *info = &CONTAINING_RECORD(iface, package_object, iface)->info;

    if (!version)
        return E_POINTER;
    version->Major = (UINT16)(info->VersionHigh >> 16);
    version->Minor = (UINT16)info->VersionHigh;
    version->Build = (UINT16)(info->VersionLow >> 16);
    version->Revision = (UINT16)info->VersionLow;
    return S_OK;
}

/* Windows.System.ProcessorArchitecture: X86 0, X64 9, Neutral 11 */
static HRESULT STDMETHODCALLTYPE id_get_Architecture(object *iface, int *arch)
{
    const APPXSVC_PACKAGE *info = &CONTAINING_RECORD(iface, package_object, iface)->info;

    if (!arch)
        return E_POINTER;
    *arch = info->Architecture == 1 ? 0 : info->Architecture == 2 ? 9 : 11;
    return S_OK;
}

static const struct { object_vtbl base; void *methods[8]; } package_id_vtbl =
{
    { package_QueryInterface, package_AddRef, package_Release, package_GetIids, package_GetRuntimeClassName, package_GetTrustLevel },
    { (void *)id_get_Name, (void *)id_get_Version, (void *)id_get_Architecture, (void *)id_get_ResourceId, (void *)id_get_Publisher,
      (void *)id_get_PublisherId, (void *)id_get_FullName, (void *)id_get_FamilyName },
};

static HRESULT id_create(const APPXSVC_PACKAGE *info, void **out)
{
    return package_object_create(info, TRUE, &package_id_vtbl.base, out);
}

/* ---- the queries over the service (the service decides what the caller sees) ---- */

static HRESULT query_hr(DWORD error)
{
    return error == ERROR_ACCESS_DENIED ? E_ACCESSDENIED : HRESULT_FROM_WIN32(error);
}

static HRESULT find_one(DWORD kind, const WCHAR *text, void **package)
{
    APPXSVC_PACKAGE *items;
    DWORD count, error;
    HRESULT hr = S_OK;

    if (!package)
        return E_POINTER;
    *package = NULL;
    error = deploy_find(kind, text, &items, &count);
    if (error)
        return query_hr(error);
    if (count)
        hr = package_create(&items[0], package);
    HeapFree(GetProcessHeap(), 0, items);
    return hr;
}

/* the FILTER_* arguments keep only the matching packages of the list (NULL: all) */
static HRESULT find_packages(DWORD kind, HSTRING value, const WCHAR *filter_family, const WCHAR *filter_name, const WCHAR *filter_publisher, void **packages)
{
    APPXSVC_PACKAGE *items;
    DWORD count, error, i, kept = 0;
    const WCHAR *text = value ? WindowsGetStringRawBuffer(value, NULL) : NULL;

    if (!packages)
        return E_POINTER;
    *packages = NULL;
    error = deploy_find(kind, text, &items, &count);
    if (error)
        return query_hr(error);
    for (i = 0; i < count; i++)
    {
        if ((filter_family && lstrcmpiW(items[i].Family, filter_family)) || (filter_name && lstrcmpiW(items[i].Name, filter_name)) ||
            (filter_publisher && lstrcmpW(items[i].Publisher, filter_publisher)))
            continue;
        items[kept++] = items[i];
    }
    if (!kept)
    {
        HeapFree(GetProcessHeap(), 0, items);
        return collection_create(FALSE, FALSE, packages);
    }
    return packages_collection(items, kept, packages);
}


/* ---- PackageManager: IPackageManager and IPackageManager2 ---- */

typedef struct
{
    object iface[7];          /* IPackageManager3 .. IPackageManager9 */
} extra_interfaces;

typedef struct
{
    object IPackageManager_iface;
    object IPackageManager2_iface;
    extra_interfaces extra;
    LONG ref;
} package_manager;

static package_manager *manager_from_pm(object *iface)
{
    return CONTAINING_RECORD(iface, package_manager, IPackageManager_iface);
}

static package_manager *manager_from_pm2(object *iface)
{
    return CONTAINING_RECORD(iface, package_manager, IPackageManager2_iface);
}

static HRESULT manager_query_interface(package_manager *This, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IPackageManager))
        *out = &This->IPackageManager_iface;
    else if (IsEqualGUID(iid, &IID_IPackageManager2))
        *out = &This->IPackageManager2_iface;
    else if (IsEqualGUID(iid, &IID_IPackageManager3))
        *out = &This->extra.iface[0];
    else if (IsEqualGUID(iid, &IID_IPackageManager4))
        *out = &This->extra.iface[1];
    else if (IsEqualGUID(iid, &IID_IPackageManager5))
        *out = &This->extra.iface[2];
    else if (IsEqualGUID(iid, &IID_IPackageManager6))
        *out = &This->extra.iface[3];
    else if (IsEqualGUID(iid, &IID_IPackageManager7))
        *out = &This->extra.iface[4];
    else if (IsEqualGUID(iid, &IID_IPackageManager8))
        *out = &This->extra.iface[5];
    else if (IsEqualGUID(iid, &IID_IPackageManager9))
        *out = &This->extra.iface[6];
    else
    {
        FIXME("%s not implemented\n", debugstr_guid(iid));
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&This->ref);
    return S_OK;
}

static ULONG manager_release(package_manager *This)
{
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
        HeapFree(GetProcessHeap(), 0, This);
    return ref;
}

static HRESULT manager_get_iids(ULONG *count, IID **iids)
{
    IID *list;

    if (!count || !iids)
        return E_POINTER;
    list = CoTaskMemAlloc(9 * sizeof(IID));
    if (!list)
        return E_OUTOFMEMORY;
    list[0] = IID_IPackageManager;
    list[1] = IID_IPackageManager2;
    list[2] = IID_IPackageManager3;
    list[3] = IID_IPackageManager4;
    list[4] = IID_IPackageManager5;
    list[5] = IID_IPackageManager6;
    list[6] = IID_IPackageManager7;
    list[7] = IID_IPackageManager8;
    list[8] = IID_IPackageManager9;
    *count = 9;
    *iids = list;
    return S_OK;
}

static HRESULT manager_get_class_name(HSTRING *name)
{
    if (!name)
        return E_POINTER;
    return WindowsCreateString(class_name, ARRAYSIZE(class_name) - 1, name);
}

/* Windows reports PartialTrust for this class */
static HRESULT manager_get_trust_level(TrustLevel *level)
{
    if (!level)
        return E_POINTER;
    *level = PartialTrust;
    return S_OK;
}

static BOOL is_empty(HSTRING str)
{
    return WindowsGetStringLen(str) == 0;
}

static HRESULT uri_operation(DWORD kind, void *uri, UINT32 options, void **operation);
static HRESULT string_operation(DWORD kind, HSTRING name, UINT32 options, void **operation);

static HRESULT not_implemented(const char *method, void **operation)
{
    FIXME("%s: deployment is not implemented\n", method);
    if (operation)
        *operation = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm_QueryInterface(object *iface, REFIID iid, void **out)
{
    return manager_query_interface(manager_from_pm(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE pm_AddRef(object *iface)
{
    return InterlockedIncrement(&manager_from_pm(iface)->ref);
}

static ULONG STDMETHODCALLTYPE pm_Release(object *iface)
{
    return manager_release(manager_from_pm(iface));
}

static HRESULT STDMETHODCALLTYPE pm_GetIids(object *iface, ULONG *count, IID **iids)
{
    return manager_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE pm_GetRuntimeClassName(object *iface, HSTRING *name)
{
    return manager_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE pm_GetTrustLevel(object *iface, TrustLevel *level)
{
    return manager_get_trust_level(level);
}

static HRESULT STDMETHODCALLTYPE pm_AddPackageAsync(object *iface, void *uri, void *dependencies, UINT32 options, void **operation)
{
    return uri_operation(APPXSVC_OP_ADD, uri, options, operation);
}

static HRESULT STDMETHODCALLTYPE pm_UpdatePackageAsync(object *iface, void *uri, void *dependencies, UINT32 options, void **operation)
{
    return not_implemented("UpdatePackageAsync", operation);
}

static HRESULT STDMETHODCALLTYPE pm_RemovePackageAsync(object *iface, HSTRING name, void **operation)
{
    return string_operation(APPXSVC_OP_REMOVE, name, 0, operation);
}

static HRESULT STDMETHODCALLTYPE pm_StagePackageAsync(object *iface, void *uri, void *dependencies, void **operation)
{
    return uri_operation(APPXSVC_OP_STAGE, uri, 0, operation);
}

static HRESULT STDMETHODCALLTYPE pm_RegisterPackageAsync(object *iface, void *uri, void *dependencies, UINT32 options, void **operation)
{
    return not_implemented("RegisterPackageAsync", operation);
}

static HRESULT STDMETHODCALLTYPE pm_FindPackages(object *iface, void **packages)
{
    TRACE("(%p)\n", packages);
    return find_packages(APPXSVC_FIND_ALL, NULL, NULL, NULL, NULL, packages);
}

/* An empty security identifier means the current user */
static HRESULT STDMETHODCALLTYPE pm_FindPackagesByUserSecurityId(object *iface, HSTRING sid, void **packages)
{
    TRACE("(%s, %p)\n", debugstr_hstring(sid), packages);
    return find_packages(APPXSVC_FIND_USER, sid, NULL, NULL, NULL, packages);
}

static HRESULT STDMETHODCALLTYPE pm_FindPackagesByNamePublisher(object *iface, HSTRING name, HSTRING publisher, void **packages)
{
    TRACE("(%s, %s, %p)\n", debugstr_hstring(name), debugstr_hstring(publisher), packages);
    if (!packages)
        return E_POINTER;
    if (is_empty(name) || is_empty(publisher))
        return E_INVALIDARG;
    /* without a user this is the all-users query, as on Windows: the service answers an elevated administrator and refuses a standard user
     * with access denied (review of the package queries; the name and publisher filter is VERIFY ON ORACLE) */
    return find_packages(APPXSVC_FIND_ALL, NULL, NULL, WindowsGetStringRawBuffer(name, NULL), WindowsGetStringRawBuffer(publisher, NULL), packages);
}

static HRESULT STDMETHODCALLTYPE pm_FindPackagesByUserSecurityIdNamePublisher(object *iface, HSTRING sid, HSTRING name, HSTRING publisher, void **packages)
{
    TRACE("(%s, %s, %s, %p)\n", debugstr_hstring(sid), debugstr_hstring(name), debugstr_hstring(publisher), packages);
    if (!packages)
        return E_POINTER;
    if (is_empty(name) || is_empty(publisher))
        return E_INVALIDARG;
    return find_packages(APPXSVC_FIND_USER, sid, NULL, WindowsGetStringRawBuffer(name, NULL), WindowsGetStringRawBuffer(publisher, NULL), packages);
}

static HRESULT STDMETHODCALLTYPE pm_FindUsers(object *iface, HSTRING name, void **users)
{
    TRACE("(%s, %p)\n", debugstr_hstring(name), users);
    if (!users)
        return E_POINTER;
    if (is_empty(name))
        return E_INVALIDARG;
    return collection_create(TRUE, FALSE, users);
}

static HRESULT STDMETHODCALLTYPE pm_SetPackageState(object *iface, HSTRING name, UINT32 state)
{
    return not_implemented("SetPackageState", NULL);
}

static HRESULT STDMETHODCALLTYPE pm_FindPackageByPackageFullName(object *iface, HSTRING name, void **package)
{
    TRACE("(%s, %p)\n", debugstr_hstring(name), package);
    if (!package)
        return E_POINTER;
    if (is_empty(name))
        return E_INVALIDARG;
    return find_one(APPXSVC_FIND_FULL_NAME, WindowsGetStringRawBuffer(name, NULL), package);
}

static HRESULT STDMETHODCALLTYPE pm_CleanupPackageForUserAsync(object *iface, HSTRING name, HSTRING sid, void **operation)
{
    return not_implemented("CleanupPackageForUserAsync", operation);
}

static HRESULT STDMETHODCALLTYPE pm_FindPackagesByPackageFamilyName(object *iface, HSTRING family, void **packages)
{
    TRACE("(%s, %p)\n", debugstr_hstring(family), packages);
    if (!packages)
        return E_POINTER;
    if (is_empty(family))
        return E_INVALIDARG;
    return find_packages(APPXSVC_FIND_FAMILY, family, NULL, NULL, NULL, packages);
}

static HRESULT STDMETHODCALLTYPE pm_FindPackagesByUserSecurityIdPackageFamilyName(object *iface, HSTRING sid, HSTRING family, void **packages)
{
    TRACE("(%s, %s, %p)\n", debugstr_hstring(sid), debugstr_hstring(family), packages);
    if (!packages)
        return E_POINTER;
    if (is_empty(family))
        return E_INVALIDARG;
    return find_packages(APPXSVC_FIND_USER, sid, WindowsGetStringRawBuffer(family, NULL), NULL, NULL, packages);
}

static HRESULT STDMETHODCALLTYPE pm_FindPackageByUserSecurityIdPackageFullName(object *iface, HSTRING sid, HSTRING name, void **package)
{
    TRACE("(%s, %s, %p)\n", debugstr_hstring(sid), debugstr_hstring(name), package);
    if (!package)
        return E_POINTER;
    if (is_empty(name))
        return E_INVALIDARG;
    {
        APPXSVC_PACKAGE *items;
        DWORD count, error, i;
        HRESULT hr = S_OK;

        *package = NULL;
        error = deploy_find(APPXSVC_FIND_USER, WindowsGetStringRawBuffer(sid, NULL), &items, &count);
        if (error)
            return query_hr(error);
        for (i = 0; i < count; i++)
            if (!lstrcmpiW(items[i].FullName, WindowsGetStringRawBuffer(name, NULL)))
            {
                hr = package_create(&items[i], package);
                break;
            }
        HeapFree(GetProcessHeap(), 0, items);
        return hr;
    }
}

static const struct
{
    object_vtbl base;
    void *methods[16];
} pm_vtbl =
{
    {
        pm_QueryInterface,
        pm_AddRef,
        pm_Release,
        pm_GetIids,
        pm_GetRuntimeClassName,
        pm_GetTrustLevel,
    },
    {
        (void *)pm_AddPackageAsync,
        (void *)pm_UpdatePackageAsync,
        (void *)pm_RemovePackageAsync,
        (void *)pm_StagePackageAsync,
        (void *)pm_RegisterPackageAsync,
        (void *)pm_FindPackages,
        (void *)pm_FindPackagesByUserSecurityId,
        (void *)pm_FindPackagesByNamePublisher,
        (void *)pm_FindPackagesByUserSecurityIdNamePublisher,
        (void *)pm_FindUsers,
        (void *)pm_SetPackageState,
        (void *)pm_FindPackageByPackageFullName,
        (void *)pm_CleanupPackageForUserAsync,
        (void *)pm_FindPackagesByPackageFamilyName,
        (void *)pm_FindPackagesByUserSecurityIdPackageFamilyName,
        (void *)pm_FindPackageByUserSecurityIdPackageFullName,
    },
};

/* IPackageManager2 */
static HRESULT STDMETHODCALLTYPE pm2_QueryInterface(object *iface, REFIID iid, void **out)
{
    return manager_query_interface(manager_from_pm2(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE pm2_AddRef(object *iface)
{
    return InterlockedIncrement(&manager_from_pm2(iface)->ref);
}

static ULONG STDMETHODCALLTYPE pm2_Release(object *iface)
{
    return manager_release(manager_from_pm2(iface));
}

static HRESULT STDMETHODCALLTYPE pm2_GetIids(object *iface, ULONG *count, IID **iids)
{
    return manager_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE pm2_GetRuntimeClassName(object *iface, HSTRING *name)
{
    return manager_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE pm2_GetTrustLevel(object *iface, TrustLevel *level)
{
    return manager_get_trust_level(level);
}

static HRESULT STDMETHODCALLTYPE pm2_RemovePackageWithOptionsAsync(object *iface, HSTRING name, UINT32 options, void **operation)
{
    /* RemovalOptions::RemoveForAllUsers (0x80000) */
    return string_operation(options & 0x80000 ? APPXSVC_OP_REMOVE_ALL_USERS : APPXSVC_OP_REMOVE, name, options, operation);
}

static HRESULT STDMETHODCALLTYPE pm2_StagePackageWithOptionsAsync(object *iface, void *uri, void *dependencies, UINT32 options, void **operation)
{
    return not_implemented("StagePackageWithOptionsAsync", operation);
}

static HRESULT STDMETHODCALLTYPE pm2_RegisterPackageByFullNameAsync(object *iface, HSTRING name, void *dependencies, UINT32 options, void **operation)
{
    return not_implemented("RegisterPackageByFullNameAsync", operation);
}

static HRESULT STDMETHODCALLTYPE pm2_FindPackagesWithPackageTypes(object *iface, UINT32 types, void **packages)
{
    TRACE("(%#x, %p)\n", types, packages);
    return find_packages(APPXSVC_FIND_ALL, NULL, NULL, NULL, NULL, packages);
}

static HRESULT STDMETHODCALLTYPE pm2_FindPackagesByUserSecurityIdWithPackageTypes(object *iface, HSTRING sid, UINT32 types, void **packages)
{
    TRACE("(%s, %#x, %p)\n", debugstr_hstring(sid), types, packages);
    return find_packages(APPXSVC_FIND_USER, sid, NULL, NULL, NULL, packages);
}

static HRESULT STDMETHODCALLTYPE pm2_FindPackagesByNamePublisherWithPackageTypes(object *iface, HSTRING name, HSTRING publisher, UINT32 types, void **packages)
{
    return pm_FindPackagesByNamePublisher(iface, name, publisher, packages);
}

static HRESULT STDMETHODCALLTYPE pm2_FindPackagesByUserSecurityIdNamePublisherWithPackageTypes(object *iface, HSTRING sid, HSTRING name, HSTRING publisher, UINT32 types, void **packages)
{
    return pm_FindPackagesByUserSecurityIdNamePublisher(iface, sid, name, publisher, packages);
}

static HRESULT STDMETHODCALLTYPE pm2_FindPackagesByPackageFamilyNameWithPackageTypes(object *iface, HSTRING family, UINT32 types, void **packages)
{
    return pm_FindPackagesByPackageFamilyName(iface, family, packages);
}

static HRESULT STDMETHODCALLTYPE pm2_FindPackagesByUserSecurityIdPackageFamilyNameWithPackageTypes(object *iface, HSTRING sid, HSTRING family, UINT32 types, void **packages)
{
    return pm_FindPackagesByUserSecurityIdPackageFamilyName(iface, sid, family, packages);
}

static HRESULT STDMETHODCALLTYPE pm2_StageUserDataAsync(object *iface, HSTRING name, void **operation)
{
    return not_implemented("StageUserDataAsync", operation);
}

static const struct
{
    object_vtbl base;
    void *methods[10];
} pm2_vtbl =
{
    {
        pm2_QueryInterface,
        pm2_AddRef,
        pm2_Release,
        pm2_GetIids,
        pm2_GetRuntimeClassName,
        pm2_GetTrustLevel,
    },
    {
        (void *)pm2_RemovePackageWithOptionsAsync,
        (void *)pm2_StagePackageWithOptionsAsync,
        (void *)pm2_RegisterPackageByFullNameAsync,
        (void *)pm2_FindPackagesWithPackageTypes,
        (void *)pm2_FindPackagesByUserSecurityIdWithPackageTypes,
        (void *)pm2_FindPackagesByNamePublisherWithPackageTypes,
        (void *)pm2_FindPackagesByUserSecurityIdNamePublisherWithPackageTypes,
        (void *)pm2_FindPackagesByPackageFamilyNameWithPackageTypes,
        (void *)pm2_FindPackagesByUserSecurityIdPackageFamilyNameWithPackageTypes,
        (void *)pm2_StageUserDataAsync,
    },
};


/* ---- IPackageManager3 .. IPackageManager9: the interfaces of Windows 10 22H2 (vtables and argument counts
 * from Windows.Management.winmd of that system). Queries are not answered with data, deployment is not
 * implemented. The Click-To-Run service queries these interfaces without checking the result, so a missing
 * interface is a NULL call. ---- */


/* ---- an asynchronous operation that has completed with an error: IAsyncOperationWithProgress<DeploymentResult,
 * DeploymentProgress> and IAsyncInfo. Its Completed handler is called when it is set, as for any completed
 * operation. ---- */

#define ASYNC_STATUS_ERROR 3
/* ERROR_INSTALL_PACKAGE_NOT_FOUND */
// TODO(oracle): exact HRESULT for an unknown family (not measured on Windows)
#define DEPLOY_ERROR_UNKNOWN_PACKAGE HRESULT_FROM_WIN32(15601)

typedef struct
{
    const void *const *vtbl;
} handler_object;

typedef HRESULT (STDMETHODCALLTYPE *handler_invoke)(handler_object *This, object *operation, int status);

#define ASYNC_STATUS_STARTED   0
#define ASYNC_STATUS_COMPLETED 1
#define ASYNC_STATUS_CANCELED  2

typedef struct { int state; UINT32 percentage; } deployment_progress;
typedef HRESULT (STDMETHODCALLTYPE *progress_invoke)(handler_object *This, object *operation, deployment_progress progress);

/* Every operation is a thread that queues the work at the service (identification-level binding) and polls it. The Completed
 * handler is called once, on that thread, or at once when it is set after the end. */
typedef struct
{
    object operation_iface;   /* IAsyncOperationWithProgress<DeploymentResult, DeploymentProgress> */
    object info_iface;        /* IAsyncInfo */
    LONG ref;
    CRITICAL_SECTION cs;
    handler_object *completed, *progress;
    int status;               /* AsyncStatus */
    HRESULT error_code;       /* IAsyncInfo::ErrorCode */
    HRESULT extended;         /* DeploymentResult::ExtendedErrorCode */
    BOOL stub;                /* an operation that was never queued: GetResults fails with the error */
    BOOL delivered;           /* the Completed handler has been called */
    BOOL cancel_requested, have_id;
    UINT32 percent;
    GUID id, activity;
    DWORD kind, options;
    WCHAR *target;
} async_operation;

static async_operation *async_from_op(object *iface)
{
    return CONTAINING_RECORD(iface, async_operation, operation_iface);
}

static async_operation *async_from_info(object *iface)
{
    return CONTAINING_RECORD(iface, async_operation, info_iface);
}

static HRESULT async_query_interface(async_operation *This, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) || IsEqualGUID(iid, &IID_IAgileObject) ||
        IsEqualGUID(iid, &IID_IAsyncOperationWithProgress_Deployment))
        *out = &This->operation_iface;
    else if (IsEqualGUID(iid, &IID_IAsyncInfo_))
        *out = &This->info_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&This->ref);
    return S_OK;
}

static ULONG async_release(async_operation *This)
{
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        if (This->completed)
            ((ULONG (STDMETHODCALLTYPE *)(handler_object *))This->completed->vtbl[2])(This->completed);
        if (This->progress)
            ((ULONG (STDMETHODCALLTYPE *)(handler_object *))This->progress->vtbl[2])(This->progress);
        DeleteCriticalSection(&This->cs);
        HeapFree(GetProcessHeap(), 0, This->target);
        HeapFree(GetProcessHeap(), 0, This);
    }
    return ref;
}

static HRESULT STDMETHODCALLTYPE aop_QueryInterface(object *iface, REFIID iid, void **out)
{
    return async_query_interface(async_from_op(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE aop_AddRef(object *iface)
{
    return InterlockedIncrement(&async_from_op(iface)->ref);
}

static ULONG STDMETHODCALLTYPE aop_Release(object *iface)
{
    return async_release(async_from_op(iface));
}

static HRESULT STDMETHODCALLTYPE async_GetIids(object *iface, ULONG *count, IID **iids)
{
    IID *list;

    if (!count || !iids)
        return E_POINTER;
    list = CoTaskMemAlloc(sizeof(IID));
    if (!list)
        return E_OUTOFMEMORY;
    list[0] = IID_IAsyncInfo_;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE async_GetRuntimeClassName(object *iface, HSTRING *name)
{
    static const WCHAR str[] = L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Management.Deployment.DeploymentResult,Windows.Management.Deployment.DeploymentProgress>";

    if (!name)
        return E_POINTER;
    return WindowsCreateString(str, ARRAYSIZE(str) - 1, name);
}

static HRESULT STDMETHODCALLTYPE async_GetTrustLevel(object *iface, TrustLevel *level)
{
    if (!level)
        return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

/* the progress handler is kept by the operation and called by the polling thread when the percentage moves */
static HRESULT STDMETHODCALLTYPE aop_put_Progress(object *iface, handler_object *handler)
{
    async_operation *This = async_from_op(iface);
    handler_object *old;

    if (handler)
        ((ULONG (STDMETHODCALLTYPE *)(handler_object *))handler->vtbl[1])(handler);
    EnterCriticalSection(&This->cs);
    old = This->progress;
    This->progress = handler;
    LeaveCriticalSection(&This->cs);
    if (old)
        ((ULONG (STDMETHODCALLTYPE *)(handler_object *))old->vtbl[2])(old);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aop_get_Progress(object *iface, handler_object **handler)
{
    async_operation *This = async_from_op(iface);

    if (!handler)
        return E_POINTER;
    EnterCriticalSection(&This->cs);
    *handler = This->progress;
    if (*handler)
        ((ULONG (STDMETHODCALLTYPE *)(handler_object *))(*handler)->vtbl[1])(*handler);
    LeaveCriticalSection(&This->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aop_put_Completed(object *iface, handler_object *handler)
{
    async_operation *This = async_from_op(iface);
    BOOL call = FALSE;
    int status;

    EnterCriticalSection(&This->cs);
    if (This->completed)
    {
        LeaveCriticalSection(&This->cs);
        return ((HRESULT)0x80000018L);
    }
    if (!handler)
    {
        LeaveCriticalSection(&This->cs);
        return S_OK;
    }
    ((ULONG (STDMETHODCALLTYPE *)(handler_object *))handler->vtbl[1])(handler);
    This->completed = handler;
    status = This->status;
    if (status != ASYNC_STATUS_STARTED && !This->delivered)
    {
        This->delivered = TRUE;
        call = TRUE;
    }
    LeaveCriticalSection(&This->cs);
    /* the operation is done: the handler runs now, as for any operation that ended before it was set */
    if (call)
        ((handler_invoke)handler->vtbl[3])(handler, iface, status);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aop_get_Completed(object *iface, handler_object **handler)
{
    async_operation *This = async_from_op(iface);

    if (!handler)
        return E_POINTER;
    EnterCriticalSection(&This->cs);
    *handler = This->completed;
    if (*handler)
        ((ULONG (STDMETHODCALLTYPE *)(handler_object *))(*handler)->vtbl[1])(*handler);
    LeaveCriticalSection(&This->cs);
    return S_OK;
}

/* ---- DeploymentResult: IDeploymentResult (ErrorText, ActivityId, ExtendedErrorCode) ---- */

typedef struct
{
    object iface;
    LONG ref;
    GUID activity;
    HRESULT extended;
    WCHAR text[64];
} deployment_result;

static HRESULT STDMETHODCALLTYPE result_QueryInterface(object *iface, REFIID iid, void **out)
{
    deployment_result *This = CONTAINING_RECORD(iface, deployment_result, iface);

    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) || IsEqualGUID(iid, &IID_IAgileObject) ||
        IsEqualGUID(iid, &IID_IDeploymentResult))
    {
        *out = iface;
        InterlockedIncrement(&This->ref);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE result_AddRef(object *iface)
{
    return InterlockedIncrement(&CONTAINING_RECORD(iface, deployment_result, iface)->ref);
}

static ULONG STDMETHODCALLTYPE result_Release(object *iface)
{
    deployment_result *This = CONTAINING_RECORD(iface, deployment_result, iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
        HeapFree(GetProcessHeap(), 0, This);
    return ref;
}

static HRESULT STDMETHODCALLTYPE result_GetIids(object *iface, ULONG *count, IID **iids)
{
    IID *list;

    if (!count || !iids)
        return E_POINTER;
    list = CoTaskMemAlloc(sizeof(IID));
    if (!list)
        return E_OUTOFMEMORY;
    list[0] = IID_IDeploymentResult;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE result_GetRuntimeClassName(object *iface, HSTRING *name)
{
    static const WCHAR str[] = L"Windows.Management.Deployment.DeploymentResult";

    if (!name)
        return E_POINTER;
    return WindowsCreateString(str, ARRAYSIZE(str) - 1, name);
}

static HRESULT STDMETHODCALLTYPE result_get_ErrorText(object *iface, HSTRING *text)
{
    deployment_result *This = CONTAINING_RECORD(iface, deployment_result, iface);

    if (!text)
        return E_POINTER;
    return WindowsCreateString(This->text, lstrlenW(This->text), text);
}

static HRESULT STDMETHODCALLTYPE result_get_ActivityId(object *iface, GUID *id)
{
    if (!id)
        return E_POINTER;
    *id = CONTAINING_RECORD(iface, deployment_result, iface)->activity;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE result_get_ExtendedErrorCode(object *iface, HRESULT *code)
{
    if (!code)
        return E_POINTER;
    *code = CONTAINING_RECORD(iface, deployment_result, iface)->extended;
    return S_OK;
}

static const struct
{
    object_vtbl base;
    void *methods[3];
} result_vtbl =
{
    { result_QueryInterface, result_AddRef, result_Release, result_GetIids, result_GetRuntimeClassName, async_GetTrustLevel },
    { (void *)result_get_ErrorText, (void *)result_get_ActivityId, (void *)result_get_ExtendedErrorCode },
};

static HRESULT STDMETHODCALLTYPE aop_GetResults(object *iface, void **result)
{
    async_operation *This = async_from_op(iface);
    deployment_result *object_;
    HRESULT extended;
    int status;
    GUID activity;
    BOOL stub;

    if (!result)
        return E_POINTER;
    *result = NULL;
    EnterCriticalSection(&This->cs);
    status = This->status;
    extended = This->extended;
    activity = This->activity;
    stub = This->stub;
    LeaveCriticalSection(&This->cs);
    if (stub)
        return DEPLOY_ERROR_UNKNOWN_PACKAGE;
    if (status == ASYNC_STATUS_STARTED)
        return ((HRESULT)0x8000000EL);          /* E_ILLEGAL_METHOD_CALL: not finished */
    object_ = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*object_));
    if (!object_)
        return E_OUTOFMEMORY;
    object_->iface.vtbl = &result_vtbl.base;
    object_->ref = 1;
    object_->activity = activity;
    object_->extended = extended;
    /* our own words: the code, nothing else */
    if (FAILED(extended))
        _snwprintf(object_->text, ARRAYSIZE(object_->text), L"Deployment failed with HRESULT 0x%08X", (UINT)extended);
    *result = &object_->iface;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ainfo_QueryInterface(object *iface, REFIID iid, void **out)
{
    return async_query_interface(async_from_info(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE ainfo_AddRef(object *iface)
{
    return InterlockedIncrement(&async_from_info(iface)->ref);
}

static ULONG STDMETHODCALLTYPE ainfo_Release(object *iface)
{
    return async_release(async_from_info(iface));
}

static HRESULT STDMETHODCALLTYPE ainfo_get_Id(object *iface, UINT32 *id)
{
    if (!id)
        return E_POINTER;
    *id = async_from_info(iface)->id.Data1 | 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ainfo_get_Status(object *iface, int *status)
{
    async_operation *This = async_from_info(iface);

    if (!status)
        return E_POINTER;
    EnterCriticalSection(&This->cs);
    *status = This->status;
    LeaveCriticalSection(&This->cs);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ainfo_get_ErrorCode(object *iface, HRESULT *code)
{
    async_operation *This = async_from_info(iface);

    if (!code)
        return E_POINTER;
    EnterCriticalSection(&This->cs);
    *code = This->error_code;
    LeaveCriticalSection(&This->cs);
    return S_OK;
}

/* asks the service to end the operation; it becomes Canceled once the service has cleaned up (the polling thread sees it) */
static HRESULT STDMETHODCALLTYPE ainfo_Cancel(object *iface)
{
    async_operation *This = async_from_info(iface);
    BOOL send;
    GUID id;

    EnterCriticalSection(&This->cs);
    This->cancel_requested = TRUE;
    send = This->have_id && This->status == ASYNC_STATUS_STARTED;
    id = This->id;
    LeaveCriticalSection(&This->cs);
    if (send)
        deploy_cancel(&id);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ainfo_Close(object *iface)
{
    return S_OK;
}

static const struct
{
    object_vtbl base;
    void *methods[5];
} aop_vtbl =
{
    { aop_QueryInterface, aop_AddRef, aop_Release, async_GetIids, async_GetRuntimeClassName, async_GetTrustLevel },
    { (void *)aop_put_Progress, (void *)aop_get_Progress, (void *)aop_put_Completed, (void *)aop_get_Completed, (void *)aop_GetResults },
};

static const struct
{
    object_vtbl base;
    void *methods[5];
} ainfo_vtbl =
{
    { ainfo_QueryInterface, ainfo_AddRef, ainfo_Release, async_GetIids, async_GetRuntimeClassName, async_GetTrustLevel },
    { (void *)ainfo_get_Id, (void *)ainfo_get_Status, (void *)ainfo_get_ErrorCode, (void *)ainfo_Cancel, (void *)ainfo_Close },
};

static async_operation *async_create(void)
{
    async_operation *This = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*This));

    if (!This)
        return NULL;
    This->operation_iface.vtbl = &aop_vtbl.base;
    This->info_iface.vtbl = &ainfo_vtbl.base;
    This->ref = 1;
    InitializeCriticalSection(&This->cs);
    UuidCreate(&This->activity);
    return This;
}

/* the operation has ended: records the outcome and calls the Completed handler once */
static void async_finish(async_operation *This, int status, HRESULT error_code, HRESULT extended)
{
    handler_object *handler = NULL;

    EnterCriticalSection(&This->cs);
    This->status = status;
    This->error_code = error_code;
    This->extended = extended;
    if (This->completed && !This->delivered)
    {
        This->delivered = TRUE;
        handler = This->completed;
        ((ULONG (STDMETHODCALLTYPE *)(handler_object *))handler->vtbl[1])(handler);
    }
    LeaveCriticalSection(&This->cs);
    if (handler)
    {
        ((handler_invoke)handler->vtbl[3])(handler, &This->operation_iface, status);
        ((ULONG (STDMETHODCALLTYPE *)(handler_object *))handler->vtbl[2])(handler);
    }
}

static void async_progress(async_operation *This, int state, UINT32 percent)
{
    handler_object *handler = NULL;
    deployment_progress progress;

    EnterCriticalSection(&This->cs);
    if (This->progress)
    {
        handler = This->progress;
        ((ULONG (STDMETHODCALLTYPE *)(handler_object *))handler->vtbl[1])(handler);
    }
    This->percent = percent;
    LeaveCriticalSection(&This->cs);
    if (handler)
    {
        progress.state = state;                 /* Queued (0), Processing (1) */
        progress.percentage = percent;
        ((progress_invoke)handler->vtbl[3])(handler, &This->operation_iface, progress);
        ((ULONG (STDMETHODCALLTYPE *)(handler_object *))handler->vtbl[2])(handler);
    }
}

/* the service's answer, as the operation's end (the codes are ours until measured: VERIFY ON ORACLE) */
static void async_end_from_service(async_operation *This, const APPXSVC_STATUS *status)
{
    if (status->State == APPXSVC_STATE_COMPLETED)
        async_finish(This, ASYNC_STATUS_COMPLETED, S_OK, S_OK);
    else if (status->State == APPXSVC_STATE_CANCELED)
        /* Canceled: ErrorCode 0, the extended code says which cancel (ERROR_INSTALL_CANCEL, 0x80073CF8) */
        async_finish(This, ASYNC_STATUS_CANCELED, S_OK,
                     status->ExtendedCode ? (HRESULT)status->ExtendedCode : HRESULT_FROM_WIN32(ERROR_INSTALL_CANCEL));
    else
    {
        /* the operation's ErrorCode is the specific HRESULT (the extended one when the service gave one), as the acceptance rows read it */
        HRESULT code = status->ExtendedCode ? (HRESULT)status->ExtendedCode : HRESULT_FROM_WIN32(status->ErrorCode);
        async_finish(This, ASYNC_STATUS_ERROR, code, code);
    }
}

/* Nothing is reported before the package's signature is accepted (the service's 20 %); then Queued, then Processing with the
 * service's percentage (what Windows shows: no progress at all for an unsigned package) */
static void report_progress(async_operation *This, int *last_state, DWORD percent)
{
    if (percent < 20)
        return;
    if (*last_state < 0)
    {
        *last_state = 0;
        async_progress(This, 0, 0);
    }
    if (*last_state == 0 || percent != This->percent)
    {
        *last_state = 1;
        async_progress(This, 1, percent);
    }
}

static DWORD WINAPI async_thread(void *context)
{
    async_operation *This = context;
    APPXSVC_STATUS status;
    DWORD error, extended, tries = 0;
    int last_state = -1;
    BOOL cancel_sent = FALSE;

    error = deploy_begin(This->kind, This->options, This->target, &This->id, &extended);
    if (error)
    {
        HRESULT code = error == ERROR_ACCESS_DENIED ? E_ACCESSDENIED : HRESULT_FROM_WIN32(error);
        /* measured P12: provisioning by a standard user is access denied; the removal for all users and deprovisioning are the generic
         * refusal 0x80073D19 */
        if (error == ERROR_ACCESS_DENIED && (This->kind == APPXSVC_OP_DEPROVISION || This->kind == APPXSVC_OP_REMOVE_ALL_USERS))
            code = extended = 0x80073D19;
        async_finish(This, ASYNC_STATUS_ERROR, code, extended ? (HRESULT)extended : code);
        async_release(This);
        return 0;
    }
    EnterCriticalSection(&This->cs);
    This->have_id = TRUE;
    cancel_sent = This->cancel_requested;
    LeaveCriticalSection(&This->cs);
    if (cancel_sent)
        deploy_cancel(&This->id);
    for (;;)
    {
        memset(&status, 0, sizeof(status));
        error = deploy_wait(&This->id, 500, &status);
        if (error)
        {
            /* the service went away or the call failed: a few tries, then the operation ends with that error */
            if (++tries < 5)
            {
                Sleep(200);
                continue;
            }
            /* the machine side may have completed: the user's own side is still owed (a best effort; the logon sync finishes it otherwise) */
            if (This->kind == APPXSVC_OP_ADD || This->kind == APPXSVC_OP_REGISTER || This->kind == APPXSVC_OP_PROVISION ||
                This->kind == APPXSVC_OP_REMOVE || This->kind == APPXSVC_OP_REMOVE_ALL_USERS)
                deploy_user_part();
            async_finish(This, ASYNC_STATUS_ERROR, HRESULT_FROM_WIN32(error), HRESULT_FROM_WIN32(error));
            break;
        }
        tries = 0;
        if (status.State == APPXSVC_STATE_QUEUED || status.State == APPXSVC_STATE_PROCESSING)
        {
            report_progress(This, &last_state, status.Percent);
            continue;
        }
        /* an operation that failed after the signature was checked made its progress too */
        if (status.State == APPXSVC_STATE_ERROR)
            report_progress(This, &last_state, status.Percent);
        if (status.State == APPXSVC_STATE_COMPLETED)
        {
            /* The user's own side of an Add, Register, Provision or Remove is done here, in the caller's process, BEFORE the operation
             * completes (decision E): the service made the machine records and marked this user's key pending; a failure here is the
             * operation's failure, and a client that dies leaves the key pending for the next logon's sync. */
            if (This->kind == APPXSVC_OP_ADD || This->kind == APPXSVC_OP_REGISTER || This->kind == APPXSVC_OP_PROVISION ||
                This->kind == APPXSVC_OP_REMOVE || This->kind == APPXSVC_OP_REMOVE_ALL_USERS)
            {
                DWORD user_error = deploy_user_part();
                if (user_error)
                {
                    HRESULT code = HRESULT_FROM_WIN32(user_error);
                    async_finish(This, ASYNC_STATUS_ERROR, code, code);
                    break;
                }
            }
            report_progress(This, &last_state, 100);
        }
        async_end_from_service(This, &status);
        break;
    }
    async_release(This);
    return 0;
}

/* The operation of KIND on TARGET (wide copy made here), running on its own thread */
static HRESULT start_operation(DWORD kind, DWORD options, const WCHAR *target, void **operation)
{
    async_operation *This;
    HANDLE thread;

    if (!operation)
        return E_POINTER;
    *operation = NULL;
    This = async_create();
    if (!This)
        return E_OUTOFMEMORY;
    This->kind = kind;
    This->options = options;
    This->target = HeapAlloc(GetProcessHeap(), 0, (lstrlenW(target) + 1) * sizeof(WCHAR));
    if (!This->target)
    {
        async_release(This);
        return E_OUTOFMEMORY;
    }
    lstrcpyW(This->target, target);
    InterlockedIncrement(&This->ref);               /* the thread's */
    thread = CreateThread(NULL, 0, async_thread, This, 0, NULL);
    if (!thread)
    {
        InterlockedDecrement(&This->ref);
        async_release(This);
        return HRESULT_FROM_WIN32(GetLastError());
    }
    CloseHandle(thread);
    *operation = &This->operation_iface;
    return S_OK;
}

static HRESULT string_operation(DWORD kind, HSTRING name, UINT32 options, void **operation)
{
    const WCHAR *text;
    UINT32 length;

    if (!operation)
        return E_POINTER;
    *operation = NULL;
    text = WindowsGetStringRawBuffer(name, &length);
    if (!text || !length)
        return E_INVALIDARG;
    return start_operation(kind, options, text, operation);
}

static int hex_value(WCHAR c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* file:///C:/dir/p.msix -> C:\dir\p.msix, file://server/share/p.msix -> \\server\share\p.msix; percent escapes are UTF-8 */
static BOOL path_from_file_uri(const WCHAR *uri, WCHAR **path_out)
{
    static const WCHAR scheme[] = L"file:";
    char *bytes;
    WCHAR *path;
    int length = lstrlenW(uri), i, n = 0, wide;
    BOOL unc = FALSE;

    if (length < 8 || _wcsnicmp(uri, scheme, 5)) return FALSE;
    uri += 5;
    if (uri[0] != '/' || uri[1] != '/') return FALSE;
    uri += 2;
    if (uri[0] == '/') uri++;               /* file:///C:/... */
    else unc = TRUE;                        /* file://server/... */
    bytes = HeapAlloc(GetProcessHeap(), 0, lstrlenW(uri) * 3 + 4);
    if (!bytes) return FALSE;
    for (i = 0; uri[i] && uri[i] != '?' && uri[i] != '#'; i++)
    {
        if (uri[i] == '%' && hex_value(uri[i + 1]) >= 0 && hex_value(uri[i + 2]) >= 0)
        {
            char c = (char)(hex_value(uri[i + 1]) * 16 + hex_value(uri[i + 2]));
            if (!c) { HeapFree(GetProcessHeap(), 0, bytes); return FALSE; }       /* %00 would cut the path */
            bytes[n++] = c;
            i += 2;
        }
        else if (uri[i] > 0x7f)
        {
            /* the whole run of non-ASCII units at once: a surrogate pair must stay a pair */
            int run = 0, k;
            while (uri[i + run] > 0x7f) run++;
            k = WideCharToMultiByte(CP_UTF8, 0, uri + i, run, bytes + n, run * 3, NULL, NULL);
            if (k <= 0) { HeapFree(GetProcessHeap(), 0, bytes); return FALSE; }
            n += k;
            i += run - 1;
        }
        else bytes[n++] = uri[i] == '/' ? '\\' : (char)uri[i];
    }
    path = HeapAlloc(GetProcessHeap(), 0, (n + 3) * sizeof(WCHAR));
    if (!path) { HeapFree(GetProcessHeap(), 0, bytes); return FALSE; }
    if (unc) { path[0] = '\\'; path[1] = '\\'; }
    wide = MultiByteToWideChar(CP_UTF8, 0, bytes, n, path + (unc ? 2 : 0), n);
    path[wide + (unc ? 2 : 0)] = 0;
    HeapFree(GetProcessHeap(), 0, bytes);
    *path_out = path;
    return wide > 0;
}

DEFINE_GUID(IID_IUriRuntimeClass_, 0x9e365e57, 0x48b2, 0x4160, 0x95, 0x6f, 0xc7, 0x38, 0x51, 0x20, 0xbb, 0xfc);

/* A Windows.Foundation.Uri to a package file: only file: Uris are supported here */
static HRESULT uri_operation(DWORD kind, void *uri, UINT32 options, void **operation)
{
    object *runtime;
    HSTRING absolute = NULL;
    WCHAR *path = NULL;
    const WCHAR *text;
    UINT32 length;
    HRESULT hr;

    if (!operation)
        return E_POINTER;
    *operation = NULL;
    if (!uri)
        return E_INVALIDARG;
    hr = ((object *)uri)->vtbl->QueryInterface((object *)uri, &IID_IUriRuntimeClass_, (void **)&runtime);
    if (FAILED(hr))
        return hr;
    /* IUriRuntimeClass::get_AbsoluteUri is the first method after IInspectable */
    hr = ((HRESULT (STDMETHODCALLTYPE *)(object *, HSTRING *))((void **)runtime->vtbl)[6])(runtime, &absolute);
    runtime->vtbl->Release(runtime);
    if (FAILED(hr))
        return hr;
    text = WindowsGetStringRawBuffer(absolute, &length);
    if (!text || !path_from_file_uri(text, &path))
    {
        WindowsDeleteString(absolute);
        return E_INVALIDARG;
    }
    WindowsDeleteString(absolute);
    hr = start_operation(kind, options, path, operation);
    HeapFree(GetProcessHeap(), 0, path);
    return hr;
}

/* The answer of a deployment operation that is not available: the call succeeds, the operation has completed with an error */
static HRESULT failed_operation(const char *method, void **operation)
{
    async_operation *This;

    FIXME("%s: deployment is not implemented\n", method);
    if (!operation)
        return E_POINTER;
    *operation = NULL;
    This = async_create();
    if (!This)
        return E_OUTOFMEMORY;
    This->stub = TRUE;
    This->status = ASYNC_STATUS_ERROR;
    This->error_code = This->extended = DEPLOY_ERROR_UNKNOWN_PACKAGE;
    *operation = &This->operation_iface;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE pm3_AddPackageVolumeAsync(object *iface, void *a1, void *a2)
{
    FIXME("AddPackageVolumeAsync: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm3_AddPackageAsync(object *iface, void *a1, void *a2, void *a3, void *a4, void *a5)
{
    return failed_operation("AddPackageAsync", (void **)a5);
}

static HRESULT STDMETHODCALLTYPE pm3_ClearPackageStatus(object *iface, void *a1, void *a2)
{
    FIXME("ClearPackageStatus: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm3_RegisterPackageAsync(object *iface, void *a1, void *a2, void *a3, void *a4, void *a5)
{
    return failed_operation("RegisterPackageAsync", (void **)a5);
}

static HRESULT STDMETHODCALLTYPE pm3_FindPackageVolume(object *iface, void *a1, void *a2)
{
    FIXME("FindPackageVolume: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm3_FindPackageVolumes(object *iface, void *a1)
{
    FIXME("FindPackageVolumes: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm3_GetDefaultPackageVolume(object *iface, void *a1)
{
    FIXME("GetDefaultPackageVolume: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm3_MovePackageToVolumeAsync(object *iface, void *a1, void *a2, void *a3, void *a4)
{
    return failed_operation("MovePackageToVolumeAsync", (void **)a4);
}

static HRESULT STDMETHODCALLTYPE pm3_RemovePackageVolumeAsync(object *iface, void *a1, void *a2)
{
    return failed_operation("RemovePackageVolumeAsync", (void **)a2);
}

static HRESULT STDMETHODCALLTYPE pm3_SetDefaultPackageVolume(object *iface, void *a1)
{
    FIXME("SetDefaultPackageVolume: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm3_SetPackageStatus(object *iface, void *a1, void *a2)
{
    FIXME("SetPackageStatus: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm3_SetPackageVolumeOfflineAsync(object *iface, void *a1, void *a2)
{
    return failed_operation("SetPackageVolumeOfflineAsync", (void **)a2);
}

static HRESULT STDMETHODCALLTYPE pm3_SetPackageVolumeOnlineAsync(object *iface, void *a1, void *a2)
{
    return failed_operation("SetPackageVolumeOnlineAsync", (void **)a2);
}

static HRESULT STDMETHODCALLTYPE pm3_StagePackageAsync(object *iface, void *a1, void *a2, void *a3, void *a4, void *a5)
{
    return failed_operation("StagePackageAsync", (void **)a5);
}

static HRESULT STDMETHODCALLTYPE pm3_StageUserDataAsync(object *iface, void *a1, void *a2, void *a3)
{
    return failed_operation("StageUserDataAsync", (void **)a3);
}

static HRESULT STDMETHODCALLTYPE pm4_GetPackageVolumesAsync(object *iface, void *a1)
{
    FIXME("GetPackageVolumesAsync: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm5_AddPackageAsync(object *iface, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6, void *a7)
{
    return failed_operation("AddPackageAsync", (void **)a7);
}

static HRESULT STDMETHODCALLTYPE pm5_StagePackageAsync(object *iface, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6, void *a7)
{
    return failed_operation("StagePackageAsync", (void **)a7);
}

static HRESULT STDMETHODCALLTYPE pm5_RegisterPackageByFamilyNameAsync(object *iface, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6)
{
    return failed_operation("RegisterPackageByFamilyNameAsync", (void **)a6);
}

static HRESULT STDMETHODCALLTYPE pm5_get_DebugSettings(object *iface, void *a1)
{
    FIXME("get_DebugSettings: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm6_ProvisionPackageForAllUsersAsync(object *iface, void *a1, void *a2)
{
    return string_operation(APPXSVC_OP_PROVISION, (HSTRING)a1, 0, (void **)a2);
}

static HRESULT STDMETHODCALLTYPE pm6_AddPackageByAppInstallerFileAsync(object *iface, void *a1, void *a2, void *a3, void *a4)
{
    return failed_operation("AddPackageByAppInstallerFileAsync", (void **)a4);
}

static HRESULT STDMETHODCALLTYPE pm6_RequestAddPackageByAppInstallerFileAsync(object *iface, void *a1, void *a2, void *a3, void *a4)
{
    return failed_operation("RequestAddPackageByAppInstallerFileAsync", (void **)a4);
}

static HRESULT STDMETHODCALLTYPE pm6_AddPackageAsync(object *iface, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6, void *a7, void *a8)
{
    return failed_operation("AddPackageAsync", (void **)a8);
}

static HRESULT STDMETHODCALLTYPE pm6_StagePackageAsync(object *iface, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6, void *a7, void *a8)
{
    return failed_operation("StagePackageAsync", (void **)a8);
}

static HRESULT STDMETHODCALLTYPE pm6_RequestAddPackageAsync(object *iface, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6, void *a7)
{
    return failed_operation("RequestAddPackageAsync", (void **)a7);
}

static HRESULT STDMETHODCALLTYPE pm7_RequestAddPackageAsync(object *iface, void *a1, void *a2, void *a3, void *a4, void *a5, void *a6, void *a7, void *a8)
{
    return failed_operation("RequestAddPackageAsync", (void **)a8);
}

static HRESULT STDMETHODCALLTYPE pm8_DeprovisionPackageForAllUsersAsync(object *iface, void *a1, void *a2)
{
    return string_operation(APPXSVC_OP_DEPROVISION, (HSTRING)a1, 0, (void **)a2);
}

static HRESULT STDMETHODCALLTYPE pm9_FindProvisionedPackages(object *iface, void *a1)
{
    FIXME("FindProvisionedPackages: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm9_AddPackageByUriAsync(object *iface, void *a1, void *a2, void *a3)
{
    return failed_operation("AddPackageByUriAsync", (void **)a3);
}

static HRESULT STDMETHODCALLTYPE pm9_StagePackageByUriAsync(object *iface, void *a1, void *a2, void *a3)
{
    return failed_operation("StagePackageByUriAsync", (void **)a3);
}

static HRESULT STDMETHODCALLTYPE pm9_RegisterPackageByUriAsync(object *iface, void *a1, void *a2, void *a3)
{
    return failed_operation("RegisterPackageByUriAsync", (void **)a3);
}

static HRESULT STDMETHODCALLTYPE pm9_RegisterPackagesByFullNameAsync(object *iface, void *a1, void *a2, void *a3)
{
    return failed_operation("RegisterPackagesByFullNameAsync", (void **)a3);
}

static HRESULT STDMETHODCALLTYPE pm9_SetPackageStubPreference(object *iface, void *a1, void *a2)
{
    FIXME("SetPackageStubPreference: not implemented\n");
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE pm9_GetPackageStubPreference(object *iface, void *a1, void *a2)
{
    FIXME("GetPackageStubPreference: not implemented\n");
    return E_NOTIMPL;
}

static package_manager *manager_from_pm3(object *iface)
{
    return CONTAINING_RECORD(iface, package_manager, extra.iface[0]);
}

static HRESULT STDMETHODCALLTYPE pm3_QueryInterface(object *iface, REFIID iid, void **out)
{
    return manager_query_interface(manager_from_pm3(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE pm3_AddRef(object *iface)
{
    return InterlockedIncrement(&manager_from_pm3(iface)->ref);
}

static ULONG STDMETHODCALLTYPE pm3_Release(object *iface)
{
    return manager_release(manager_from_pm3(iface));
}

static HRESULT STDMETHODCALLTYPE pm3_GetIids(object *iface, ULONG *count, IID **iids)
{
    return manager_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE pm3_GetRuntimeClassName(object *iface, HSTRING *name)
{
    return manager_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE pm3_GetTrustLevel(object *iface, TrustLevel *level)
{
    return manager_get_trust_level(level);
}

static const struct
{
    object_vtbl base;
    void *methods[15];
} pm3_vtbl =
{
    { pm3_QueryInterface, pm3_AddRef, pm3_Release, pm3_GetIids, pm3_GetRuntimeClassName, pm3_GetTrustLevel },
    {
        (void *)pm3_AddPackageVolumeAsync,
        (void *)pm3_AddPackageAsync,
        (void *)pm3_ClearPackageStatus,
        (void *)pm3_RegisterPackageAsync,
        (void *)pm3_FindPackageVolume,
        (void *)pm3_FindPackageVolumes,
        (void *)pm3_GetDefaultPackageVolume,
        (void *)pm3_MovePackageToVolumeAsync,
        (void *)pm3_RemovePackageVolumeAsync,
        (void *)pm3_SetDefaultPackageVolume,
        (void *)pm3_SetPackageStatus,
        (void *)pm3_SetPackageVolumeOfflineAsync,
        (void *)pm3_SetPackageVolumeOnlineAsync,
        (void *)pm3_StagePackageAsync,
        (void *)pm3_StageUserDataAsync,
    },
};

static package_manager *manager_from_pm4(object *iface)
{
    return CONTAINING_RECORD(iface, package_manager, extra.iface[1]);
}

static HRESULT STDMETHODCALLTYPE pm4_QueryInterface(object *iface, REFIID iid, void **out)
{
    return manager_query_interface(manager_from_pm4(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE pm4_AddRef(object *iface)
{
    return InterlockedIncrement(&manager_from_pm4(iface)->ref);
}

static ULONG STDMETHODCALLTYPE pm4_Release(object *iface)
{
    return manager_release(manager_from_pm4(iface));
}

static HRESULT STDMETHODCALLTYPE pm4_GetIids(object *iface, ULONG *count, IID **iids)
{
    return manager_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE pm4_GetRuntimeClassName(object *iface, HSTRING *name)
{
    return manager_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE pm4_GetTrustLevel(object *iface, TrustLevel *level)
{
    return manager_get_trust_level(level);
}

static const struct
{
    object_vtbl base;
    void *methods[1];
} pm4_vtbl =
{
    { pm4_QueryInterface, pm4_AddRef, pm4_Release, pm4_GetIids, pm4_GetRuntimeClassName, pm4_GetTrustLevel },
    {
        (void *)pm4_GetPackageVolumesAsync,
    },
};

static package_manager *manager_from_pm5(object *iface)
{
    return CONTAINING_RECORD(iface, package_manager, extra.iface[2]);
}

static HRESULT STDMETHODCALLTYPE pm5_QueryInterface(object *iface, REFIID iid, void **out)
{
    return manager_query_interface(manager_from_pm5(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE pm5_AddRef(object *iface)
{
    return InterlockedIncrement(&manager_from_pm5(iface)->ref);
}

static ULONG STDMETHODCALLTYPE pm5_Release(object *iface)
{
    return manager_release(manager_from_pm5(iface));
}

static HRESULT STDMETHODCALLTYPE pm5_GetIids(object *iface, ULONG *count, IID **iids)
{
    return manager_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE pm5_GetRuntimeClassName(object *iface, HSTRING *name)
{
    return manager_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE pm5_GetTrustLevel(object *iface, TrustLevel *level)
{
    return manager_get_trust_level(level);
}

static const struct
{
    object_vtbl base;
    void *methods[4];
} pm5_vtbl =
{
    { pm5_QueryInterface, pm5_AddRef, pm5_Release, pm5_GetIids, pm5_GetRuntimeClassName, pm5_GetTrustLevel },
    {
        (void *)pm5_AddPackageAsync,
        (void *)pm5_StagePackageAsync,
        (void *)pm5_RegisterPackageByFamilyNameAsync,
        (void *)pm5_get_DebugSettings,
    },
};

static package_manager *manager_from_pm6(object *iface)
{
    return CONTAINING_RECORD(iface, package_manager, extra.iface[3]);
}

static HRESULT STDMETHODCALLTYPE pm6_QueryInterface(object *iface, REFIID iid, void **out)
{
    return manager_query_interface(manager_from_pm6(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE pm6_AddRef(object *iface)
{
    return InterlockedIncrement(&manager_from_pm6(iface)->ref);
}

static ULONG STDMETHODCALLTYPE pm6_Release(object *iface)
{
    return manager_release(manager_from_pm6(iface));
}

static HRESULT STDMETHODCALLTYPE pm6_GetIids(object *iface, ULONG *count, IID **iids)
{
    return manager_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE pm6_GetRuntimeClassName(object *iface, HSTRING *name)
{
    return manager_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE pm6_GetTrustLevel(object *iface, TrustLevel *level)
{
    return manager_get_trust_level(level);
}

static const struct
{
    object_vtbl base;
    void *methods[6];
} pm6_vtbl =
{
    { pm6_QueryInterface, pm6_AddRef, pm6_Release, pm6_GetIids, pm6_GetRuntimeClassName, pm6_GetTrustLevel },
    {
        (void *)pm6_ProvisionPackageForAllUsersAsync,
        (void *)pm6_AddPackageByAppInstallerFileAsync,
        (void *)pm6_RequestAddPackageByAppInstallerFileAsync,
        (void *)pm6_AddPackageAsync,
        (void *)pm6_StagePackageAsync,
        (void *)pm6_RequestAddPackageAsync,
    },
};

static package_manager *manager_from_pm7(object *iface)
{
    return CONTAINING_RECORD(iface, package_manager, extra.iface[4]);
}

static HRESULT STDMETHODCALLTYPE pm7_QueryInterface(object *iface, REFIID iid, void **out)
{
    return manager_query_interface(manager_from_pm7(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE pm7_AddRef(object *iface)
{
    return InterlockedIncrement(&manager_from_pm7(iface)->ref);
}

static ULONG STDMETHODCALLTYPE pm7_Release(object *iface)
{
    return manager_release(manager_from_pm7(iface));
}

static HRESULT STDMETHODCALLTYPE pm7_GetIids(object *iface, ULONG *count, IID **iids)
{
    return manager_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE pm7_GetRuntimeClassName(object *iface, HSTRING *name)
{
    return manager_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE pm7_GetTrustLevel(object *iface, TrustLevel *level)
{
    return manager_get_trust_level(level);
}

static const struct
{
    object_vtbl base;
    void *methods[1];
} pm7_vtbl =
{
    { pm7_QueryInterface, pm7_AddRef, pm7_Release, pm7_GetIids, pm7_GetRuntimeClassName, pm7_GetTrustLevel },
    {
        (void *)pm7_RequestAddPackageAsync,
    },
};

static package_manager *manager_from_pm8(object *iface)
{
    return CONTAINING_RECORD(iface, package_manager, extra.iface[5]);
}

static HRESULT STDMETHODCALLTYPE pm8_QueryInterface(object *iface, REFIID iid, void **out)
{
    return manager_query_interface(manager_from_pm8(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE pm8_AddRef(object *iface)
{
    return InterlockedIncrement(&manager_from_pm8(iface)->ref);
}

static ULONG STDMETHODCALLTYPE pm8_Release(object *iface)
{
    return manager_release(manager_from_pm8(iface));
}

static HRESULT STDMETHODCALLTYPE pm8_GetIids(object *iface, ULONG *count, IID **iids)
{
    return manager_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE pm8_GetRuntimeClassName(object *iface, HSTRING *name)
{
    return manager_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE pm8_GetTrustLevel(object *iface, TrustLevel *level)
{
    return manager_get_trust_level(level);
}

static const struct
{
    object_vtbl base;
    void *methods[1];
} pm8_vtbl =
{
    { pm8_QueryInterface, pm8_AddRef, pm8_Release, pm8_GetIids, pm8_GetRuntimeClassName, pm8_GetTrustLevel },
    {
        (void *)pm8_DeprovisionPackageForAllUsersAsync,
    },
};

static package_manager *manager_from_pm9(object *iface)
{
    return CONTAINING_RECORD(iface, package_manager, extra.iface[6]);
}

static HRESULT STDMETHODCALLTYPE pm9_QueryInterface(object *iface, REFIID iid, void **out)
{
    return manager_query_interface(manager_from_pm9(iface), iid, out);
}

static ULONG STDMETHODCALLTYPE pm9_AddRef(object *iface)
{
    return InterlockedIncrement(&manager_from_pm9(iface)->ref);
}

static ULONG STDMETHODCALLTYPE pm9_Release(object *iface)
{
    return manager_release(manager_from_pm9(iface));
}

static HRESULT STDMETHODCALLTYPE pm9_GetIids(object *iface, ULONG *count, IID **iids)
{
    return manager_get_iids(count, iids);
}

static HRESULT STDMETHODCALLTYPE pm9_GetRuntimeClassName(object *iface, HSTRING *name)
{
    return manager_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE pm9_GetTrustLevel(object *iface, TrustLevel *level)
{
    return manager_get_trust_level(level);
}

static const struct
{
    object_vtbl base;
    void *methods[7];
} pm9_vtbl =
{
    { pm9_QueryInterface, pm9_AddRef, pm9_Release, pm9_GetIids, pm9_GetRuntimeClassName, pm9_GetTrustLevel },
    {
        (void *)pm9_FindProvisionedPackages,
        (void *)pm9_AddPackageByUriAsync,
        (void *)pm9_StagePackageByUriAsync,
        (void *)pm9_RegisterPackageByUriAsync,
        (void *)pm9_RegisterPackagesByFullNameAsync,
        (void *)pm9_SetPackageStubPreference,
        (void *)pm9_GetPackageStubPreference,
    },
};


/* ---- the activation factory: static, lives as long as the DLL ---- */

static struct
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
} factory;

static HRESULT STDMETHODCALLTYPE factory_QueryInterface(IActivationFactory *This, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    /* Windows' factory of this class is not agile */
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IActivationFactory))
    {
        *out = This;
        InterlockedIncrement(&factory.ref);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE factory_AddRef(IActivationFactory *This)
{
    return InterlockedIncrement(&factory.ref);
}

static ULONG STDMETHODCALLTYPE factory_Release(IActivationFactory *This)
{
    return InterlockedDecrement(&factory.ref);
}

static HRESULT STDMETHODCALLTYPE factory_GetIids(IActivationFactory *This, ULONG *count, IID **iids)
{
    IID *list;

    if (!count || !iids)
        return E_POINTER;
    list = CoTaskMemAlloc(sizeof(IID));
    if (!list)
        return E_OUTOFMEMORY;
    list[0] = IID_IActivationFactory;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_GetRuntimeClassName(IActivationFactory *This, HSTRING *name)
{
    return manager_get_class_name(name);
}

static HRESULT STDMETHODCALLTYPE factory_GetTrustLevel(IActivationFactory *This, TrustLevel *level)
{
    return manager_get_trust_level(level);
}

static HRESULT STDMETHODCALLTYPE factory_ActivateInstance(IActivationFactory *This, IInspectable **instance)
{
    package_manager *manager;

    TRACE("(%p)\n", instance);
    if (!instance)
        return E_POINTER;
    *instance = NULL;
    manager = HeapAlloc(GetProcessHeap(), 0, sizeof(*manager));
    if (!manager)
        return E_OUTOFMEMORY;
    manager->IPackageManager_iface.vtbl = &pm_vtbl.base;
    manager->IPackageManager2_iface.vtbl = &pm2_vtbl.base;
    manager->extra.iface[0].vtbl = &pm3_vtbl.base;
    manager->extra.iface[1].vtbl = &pm4_vtbl.base;
    manager->extra.iface[2].vtbl = &pm5_vtbl.base;
    manager->extra.iface[3].vtbl = &pm6_vtbl.base;
    manager->extra.iface[4].vtbl = &pm7_vtbl.base;
    manager->extra.iface[5].vtbl = &pm8_vtbl.base;
    manager->extra.iface[6].vtbl = &pm9_vtbl.base;
    manager->ref = 1;
    *instance = (IInspectable *)&manager->IPackageManager_iface;
    return S_OK;
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **out)
{
    LPCWSTR name = WindowsGetStringRawBuffer(classid, NULL);

    TRACE("(%s, %p)\n", debugstr_hstring(classid), out);

    if (!out)
        return E_POINTER;
    *out = NULL;

    if (!name)
        return CLASS_E_CLASSNOTAVAILABLE;
    if (_wcsicmp(name, class_name) != 0)
        return appservice_get_activation_factory(name, out);

    *out = &factory.IActivationFactory_iface;
    InterlockedIncrement(&factory.ref);
    return S_OK;
}

/* The factory is static and may be in use by anyone holding a reference: stay loaded */
HRESULT WINAPI DllCanUnloadNow(void)
{
    return S_FALSE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    switch (reason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(instance);
            factory.IActivationFactory_iface.lpVtbl = (IActivationFactoryVtbl *)&factory_vtbl;
            factory.ref = 1;
            break;
    }
    return TRUE;
}

/* The export of the per-logon child (appxlogon.exe, started by userinit): 0 on success. The work runs on a thread of its own with no COM
 * initialisation, as the operations of the client do: the shell link of the user part initialises its own single-threaded apartment, and
 * the shell link does not take the property store in the multithreaded one, which is what a caller's thread may be in */
static DWORD WINAPI logon_thread(void *context)
{
    return deploy_logon();
}

DWORD WINAPI AppxLogonSync(void)
{
    DWORD error = ERROR_OUTOFMEMORY;
    HANDLE thread = CreateThread(NULL, 0, logon_thread, NULL, 0, NULL);

    if (thread)
    {
        WaitForSingleObject(thread, INFINITE);
        GetExitCodeThread(thread, &error);
        CloseHandle(thread);
    }
    return error;
}

/* shell32: the packaged application of a user is started only when the service's own record of the calling user says the package is
 * registered for that user. ERROR_SUCCESS: registered; ERROR_NOT_FOUND: not; another code: the service could not say. */
DWORD WINAPI AppxIsPackageRegisteredForUser(const WCHAR *full_name)
{
    BOOL registered;
    DWORD error;

    if (!full_name) return ERROR_INVALID_PARAMETER;
    error = deploy_user_registered(full_name, &registered);
    if (error) return error;
    return registered ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

/* ---- the programs list (appwiz.cpl): the packages of the calling user, and their removal for this user ---- */

#define APPX_RECORDS_KEY L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Packages"

/* the value after "CN=" of a distinguished name, with its quotes taken off ("Contoso, Inc." stays one value) */
static void publisher_common_name(const WCHAR *dn, WCHAR *out, DWORD units)
{
    const WCHAR *p = dn, *end;
    DWORD n;

    out[0] = 0;
    while (*p)
    {
        if (!_wcsnicmp(p, L"CN=", 3)) { p += 3; break; }
        p++;
    }
    if (!*p) { lstrcpynW(out, dn, units); return; }
    if (*p == '"')
    {
        p++;
        end = wcschr(p, '"');
    }
    else
        end = wcschr(p, ',');
    n = end ? (DWORD)(end - p) : lstrlenW(p);
    if (n >= units) n = units - 1;
    memcpy(out, p, n * sizeof(WCHAR));
    out[n] = 0;
}

/* The display name of the first application that is listed (AppListEntry is 0 for "none"); FALSE when every application is unlisted
 * (a package of helpers only gets no row). The service writes its records in the 64-bit view of the registry: a 32-bit process under
 * WoW64 asks for that view, else it reads the redirected key, finds no application and would show the package name. */
static BOOL package_display_name(const WCHAR *full_name, WCHAR *out, DWORD units)
{
    WCHAR path[700], app[260];
    HKEY apps, key;
    DWORD i, size, type, entry;
    BOOL listed = FALSE, any = FALSE;

    out[0] = 0;
    if (_snwprintf(path, ARRAYSIZE(path), L"%ls\\%ls\\Applications", APPX_RECORDS_KEY, full_name) < 0) return FALSE;
    path[ARRAYSIZE(path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ | KEY_WOW64_64KEY, &apps) != ERROR_SUCCESS)
        return TRUE;                /* no application records: the package is shown by its name */
    for (i = 0;; i++)
    {
        DWORD len = ARRAYSIZE(app);

        if (RegEnumKeyExW(apps, i, app, &len, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
        if (RegOpenKeyExW(apps, app, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) continue;
        any = TRUE;
        size = sizeof(entry);
        if (RegQueryValueExW(key, L"AppListEntry", NULL, &type, (BYTE *)&entry, &size) != ERROR_SUCCESS || type != REG_DWORD || entry)
        {
            if (!listed)
            {
                WCHAR name[260];

                size = sizeof(name) - sizeof(WCHAR);
                if (RegQueryValueExW(key, L"DisplayName", NULL, &type, (BYTE *)name, &size) == ERROR_SUCCESS && type == REG_SZ)
                {
                    name[size / sizeof(WCHAR)] = 0;
                    lstrcpynW(out, name, units);
                }
            }
            listed = TRUE;
        }
        RegCloseKey(key);
        if (listed && out[0]) break;
    }
    RegCloseKey(apps);
    return !any || listed;
}

DWORD WINAPI AppxGetUserPackages(APPX_USER_PACKAGE **list, DWORD *count)
{
    APPXSVC_PACKAGE *items;
    DWORD n, i, error, used = 0;
    APPX_USER_PACKAGE *rows;

    if (!list || !count) return ERROR_INVALID_PARAMETER;
    *list = NULL;
    *count = 0;
    error = deploy_find(APPXSVC_FIND_USER, NULL, &items, &n);
    if (error) return error;
    rows = n ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n * sizeof(*rows)) : NULL;
    if (n && !rows) { HeapFree(GetProcessHeap(), 0, items); return ERROR_OUTOFMEMORY; }
    for (i = 0; i < n; i++)
    {
        BOOL registered;
        APPX_USER_PACKAGE *row = &rows[used];

        /* the user's own key must say registered (a key marked for removal or still pending is not an installed program) */
        if (deploy_user_registered(items[i].FullName, &registered) || !registered) continue;
        if (!package_display_name(items[i].FullName, row->DisplayName, ARRAYSIZE(row->DisplayName))) continue;
        lstrcpynW(row->FullName, items[i].FullName, ARRAYSIZE(row->FullName));
        if (!row->DisplayName[0]) lstrcpynW(row->DisplayName, items[i].Name, ARRAYSIZE(row->DisplayName));
        publisher_common_name(items[i].Publisher, row->Publisher, ARRAYSIZE(row->Publisher));
        row->VersionHigh = items[i].VersionHigh;
        row->VersionLow = items[i].VersionLow;
        used++;
    }
    HeapFree(GetProcessHeap(), 0, items);
    if (!used) { HeapFree(GetProcessHeap(), 0, rows); rows = NULL; }
    *list = rows;
    *count = used;
    return ERROR_SUCCESS;
}

/* Whether another user than the caller holds the package (a key in State 1 or 4 of the service's store, the test the service makes). Only for the
 * confirmation text of the uninstall: it is read from the store, which only administrators may read, so a standard user gets
 * ERROR_ACCESS_DENIED and no sentence; what the removal does is the service's decision, never this answer's. */
DWORD WINAPI AppxPackageHeldByOthers(const WCHAR *full_name, BOOL *held)
{
    HANDLE token;
    DWORD size = 0, error, index = 0, len;
    TOKEN_USER *user;
    WCHAR *own = NULL, sid[200];
    HKEY users, key, pk;

    if (!full_name || !*full_name || !held) return ERROR_INVALID_PARAMETER;
    *held = FALSE;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return GetLastError();
    GetTokenInformation(token, TokenUser, NULL, 0, &size);
    user = size ? HeapAlloc(GetProcessHeap(), 0, size) : NULL;
    if (!user || !GetTokenInformation(token, TokenUser, user, size, &size) || !ConvertSidToStringSidW(user->User.Sid, &own))
    {
        error = user ? GetLastError() : ERROR_OUTOFMEMORY;
        HeapFree(GetProcessHeap(), 0, user);
        CloseHandle(token);
        return error ? error : ERROR_GEN_FAILURE;
    }
    HeapFree(GetProcessHeap(), 0, user);
    CloseHandle(token);
    error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ReactOS\\Nitro\\Appx\\Users", 0, KEY_ENUMERATE_SUB_KEYS | KEY_READ | KEY_WOW64_64KEY, &users);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) { LocalFree(own); return ERROR_SUCCESS; }
    if (error) { LocalFree(own); return error; }
    for (;;)
    {
        len = ARRAYSIZE(sid);
        error = RegEnumKeyExW(users, index++, sid, &len, NULL, NULL, NULL, NULL);
        if (error == ERROR_NO_MORE_ITEMS) { error = ERROR_SUCCESS; break; }
        if (error) break;
        if (!_wcsicmp(sid, own) || RegOpenKeyExW(users, sid, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) continue;
        if (RegOpenKeyExW(key, full_name, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &pk) == ERROR_SUCCESS)
        {
            DWORD state = 0, type, cb = sizeof(state);

            if (!RegQueryValueExW(pk, L"State", NULL, &type, (BYTE *)&state, &cb) && type == REG_DWORD && (state == 1 || state == 4))
                *held = TRUE;
            RegCloseKey(pk);
        }
        RegCloseKey(key);
        if (*held) break;
    }
    RegCloseKey(users);
    LocalFree(own);
    return error;
}

/* The removal of an uninstall (Programs and Features), waited for: the service marks this user's key, the user's own part (link, protocol
 * keys) is done here, in this process, and the call ends with the operation. The request says that it is an uninstall; what that means
 * is the service's decision (for an elevated administrator whom nobody else shares the package with it is the removal for all users, for
 * anybody else the removal for the calling user only). What the service answers (a package that is not the user's, an elevation
 * refusal) comes back as its error code. */
DWORD WINAPI AppxRemovePackageForUser(const WCHAR *full_name)
{
    GUID id;
    APPXSVC_STATUS status;
    DWORD error, extended = 0, tries = 0;

    if (!full_name || !*full_name) return ERROR_INVALID_PARAMETER;
    error = deploy_begin(APPXSVC_OP_REMOVE, APPXSVC_REMOVE_AS_UNINSTALL, full_name, &id, &extended);
    if (error) return error;
    for (;;)
    {
        memset(&status, 0, sizeof(status));
        error = deploy_wait(&id, 500, &status);
        if (error)
        {
            if (++tries < 5) { Sleep(200); continue; }
            deploy_user_part();
            return error;
        }
        tries = 0;
        if (status.State == APPXSVC_STATE_QUEUED || status.State == APPXSVC_STATE_PROCESSING) continue;
        if (status.State == APPXSVC_STATE_COMPLETED) return deploy_user_part();
        return status.ErrorCode ? status.ErrorCode : ERROR_GEN_FAILURE;
    }
}
