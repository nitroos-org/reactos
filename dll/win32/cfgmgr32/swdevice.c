/*
 * PROJECT:     ReactOS cfgmgr32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     SwDeviceCreate and SwDeviceClose
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * There is no software device enumerator in the plug and play manager, so a call whose arguments are
 * valid cannot create a device. It returns HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) and no handle, and the
 * callback is not called. The argument checks are as measured on Windows 10 22H2 (a throwaway VM): the
 * enumerator name, the parent instance and the callback must be given, the enumerator name must not be
 * empty, the size field must be exactly the size of the structure, the instance id must not be NULL or
 * empty, and a property count other than 0 needs a property array. Every one of them gives E_INVALIDARG and
 * clears the output handle first. The hardware ids and the description are optional. Like Windows, a NULL
 * output pointer or a NULL create info is dereferenced.
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <swdevice.h>

HRESULT
WINAPI
SwDeviceCreate(
    _In_ PCWSTR pszEnumeratorName,
    _In_ PCWSTR pszParentDeviceInstance,
    _In_ const SW_DEVICE_CREATE_INFO *pCreateInfo,
    _In_ ULONG cPropertyCount,
    _In_reads_opt_(cPropertyCount) const DEVPROPERTY *pProperties,
    _In_ SW_DEVICE_CREATE_CALLBACK pCallback,
    _In_opt_ PVOID pContext,
    _Out_ PHSWDEVICE phSwDevice)
{
    *phSwDevice = NULL;

    if (!pszEnumeratorName || !*pszEnumeratorName ||
        !pszParentDeviceInstance ||
        pCreateInfo->cbSize != sizeof(*pCreateInfo) ||
        !pCreateInfo->pszInstanceId || !*pCreateInfo->pszInstanceId ||
        !pCallback ||
        (cPropertyCount != 0 && !pProperties))
    {
        return E_INVALIDARG;
    }

    return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
}

VOID
WINAPI
SwDeviceClose(
    _In_ HSWDEVICE hSwDevice)
{
    /* No device is ever created, so no handle can be valid. */
    UNREFERENCED_PARAMETER(hSwDevice);
}
