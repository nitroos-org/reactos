/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The handle of a private namespace goes to the caller's pointer: normal calls, and pointers that cannot be written
 *
 * A call whose handle pointer is refused returns the access violation, leaves no handle behind and (for the
 * create call) no namespace. Nothing here asserts how Windows answers beyond that.
 */

#include "precomp.h"
#include <sddl.h>

#ifndef PRIVATE_NAMESPACE_FLAG_DESTROY
#define PRIVATE_NAMESPACE_FLAG_DESTROY 0x1
#endif

typedef HANDLE (WINAPI *PFN_CreateBoundaryDescriptorW)(LPCWSTR, ULONG);
typedef BOOL (WINAPI *PFN_AddSIDToBoundaryDescriptor)(HANDLE *, PSID);
typedef VOID (WINAPI *PFN_DeleteBoundaryDescriptor)(HANDLE);
typedef HANDLE (WINAPI *PFN_CreatePrivateNamespaceW)(LPSECURITY_ATTRIBUTES, LPVOID, LPCWSTR);
typedef HANDLE (WINAPI *PFN_OpenPrivateNamespaceW)(LPVOID, LPCWSTR);
typedef BOOLEAN (WINAPI *PFN_ClosePrivateNamespace)(HANDLE, ULONG);
typedef NTSTATUS (NTAPI *PFN_NtCreatePrivateNamespace)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PVOID);
typedef NTSTATUS (NTAPI *PFN_NtOpenPrivateNamespace)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PVOID);

static DWORD HandleCount(void)
{
    DWORD Count = 0;

    ok(GetProcessHandleCount(GetCurrentProcess(), &Count), "GetProcessHandleCount: %lu\n", GetLastError());
    return Count;
}

START_TEST(PrivateNamespaceHandleOut)
{
    HMODULE hKernel = GetModuleHandleW(L"kernel32.dll");
    HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
    PFN_CreateBoundaryDescriptorW pCreateBoundaryDescriptorW = (PVOID)GetProcAddress(hKernel, "CreateBoundaryDescriptorW");
    PFN_AddSIDToBoundaryDescriptor pAddSIDToBoundaryDescriptor = (PVOID)GetProcAddress(hKernel, "AddSIDToBoundaryDescriptor");
    PFN_DeleteBoundaryDescriptor pDeleteBoundaryDescriptor = (PVOID)GetProcAddress(hKernel, "DeleteBoundaryDescriptor");
    PFN_CreatePrivateNamespaceW pCreatePrivateNamespaceW = (PVOID)GetProcAddress(hKernel, "CreatePrivateNamespaceW");
    PFN_OpenPrivateNamespaceW pOpenPrivateNamespaceW = (PVOID)GetProcAddress(hKernel, "OpenPrivateNamespaceW");
    PFN_ClosePrivateNamespace pClosePrivateNamespace = (PVOID)GetProcAddress(hKernel, "ClosePrivateNamespace");
    PFN_NtCreatePrivateNamespace pNtCreatePrivateNamespace = (PVOID)GetProcAddress(hNtdll, "NtCreatePrivateNamespace");
    PFN_NtOpenPrivateNamespace pNtOpenPrivateNamespace = (PVOID)GetProcAddress(hNtdll, "NtOpenPrivateNamespace");
    HANDLE Boundary, Namespace, Namespace2, Handle;
    PSID Everyone;
    PVOID NoAccess;
    OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;
    DWORD Before, After;
    UINT i;

    if (!pCreateBoundaryDescriptorW || !pAddSIDToBoundaryDescriptor || !pDeleteBoundaryDescriptor ||
        !pCreatePrivateNamespaceW || !pOpenPrivateNamespaceW || !pClosePrivateNamespace ||
        !pNtCreatePrivateNamespace || !pNtOpenPrivateNamespace)
    {
        skip("Private namespaces are not there\n");
        return;
    }

    Boundary = pCreateBoundaryDescriptorW(L"HandleOutBoundary", 0);
    ok(Boundary != NULL, "CreateBoundaryDescriptorW: %lu\n", GetLastError());
    if (!Boundary)
        return;
    ok(ConvertStringSidToSidW(L"S-1-1-0", &Everyone), "ConvertStringSidToSidW: %lu\n", GetLastError());
    ok(pAddSIDToBoundaryDescriptor(&Boundary, Everyone), "AddSIDToBoundaryDescriptor: %lu\n", GetLastError());
    LocalFree(Everyone);

    NoAccess = VirtualAlloc(NULL, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
    ok(NoAccess != NULL, "VirtualAlloc: %lu\n", GetLastError());
    InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);

    /* Pointers that cannot take the handle: no handle is left and the namespace is not made */
    {
        PHANDLE BadPointers[] = { (PHANDLE)(ULONG_PTR)0x10, (PHANDLE)NoAccess, NULL };

        for (i = 0; i < ARRAYSIZE(BadPointers); i++)
        {
            Before = HandleCount();
            Status = pNtCreatePrivateNamespace(BadPointers[i], 0x1F0001, &Attributes, Boundary);
            After = HandleCount();
            ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
            ok(After == Before, "create, pointer %u: handle count %lu -> %lu\n", i, Before, After);
        }
    }

    /* The namespace was not made by those calls: a normal create works, a second one collides */
    Before = HandleCount();
    Namespace = pCreatePrivateNamespaceW(NULL, Boundary, L"HandleOutNamespace");
    After = HandleCount();
    ok(Namespace != NULL, "CreatePrivateNamespaceW: %lu\n", GetLastError());
    ok(After == Before + 1, "create: handle count %lu -> %lu\n", Before, After);
    if (!Namespace)
        goto Done;

    SetLastError(0xDEADBEEF);
    Namespace2 = pCreatePrivateNamespaceW(NULL, Boundary, L"HandleOutNamespace");
    ok(Namespace2 == NULL, "a second create succeeded\n");
    ok(GetLastError() == ERROR_ALREADY_EXISTS, "last error %lu\n", GetLastError());

    /* Open: bad pointers, then a normal one */
    {
        PHANDLE BadPointers[] = { (PHANDLE)(ULONG_PTR)0x10, (PHANDLE)NoAccess, NULL };

        for (i = 0; i < ARRAYSIZE(BadPointers); i++)
        {
            Before = HandleCount();
            Status = pNtOpenPrivateNamespace(BadPointers[i], 0x1F0001, &Attributes, Boundary);
            After = HandleCount();
            ok_ntstatus(Status, STATUS_ACCESS_VIOLATION);
            ok(After == Before, "open, pointer %u: handle count %lu -> %lu\n", i, Before, After);
        }
    }
    Before = HandleCount();
    Handle = pOpenPrivateNamespaceW(Boundary, L"HandleOutNamespace");
    After = HandleCount();
    ok(Handle != NULL, "OpenPrivateNamespaceW: %lu\n", GetLastError());
    ok(After == Before + 1, "open: handle count %lu -> %lu\n", Before, After);
    if (Handle)
        pClosePrivateNamespace(Handle, 0);
    pClosePrivateNamespace(Namespace, PRIVATE_NAMESPACE_FLAG_DESTROY);

Done:
    if (NoAccess)
        VirtualFree(NoAccess, 0, MEM_RELEASE);
    pDeleteBoundaryDescriptor(Boundary);
}
