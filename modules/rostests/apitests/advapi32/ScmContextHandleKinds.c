/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service control manager: every function that takes a context handle refuses a handle of another kind
 *              (manager, service, lock, notification registration), changes nothing, and the four handles still
 *              work afterwards
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The context handles of the interface are not typed by the RPC runtime, so a client can pass any of them to any
 * function (ScmContextHandleKindsRpc.c calls the interface directly, with the arguments of an ordinary call). The
 * answer of a Windows service control manager to such a call is not recorded: verify on the Windows reference by
 * running these rows against it (they use the interface only).
 */

#include "precomp.h"
#include "NotifyServiceScmRpc.h"
#include "ScmContextHandleKindsRpc.h"

static const struct
{
    UINT Kind;
    const char *Name;
} Kinds[] =
{
    { KIND_MANAGER, "manager" },
    { KIND_SERVICE, "service" },
    { KIND_LOCK,    "lock" },
    { KIND_NOTIFY,  "notification" },
};

START_TEST(ScmContextHandleKinds)
{
    CHAR Name[64];
    SC_HANDLE hScm, hCreate, hOpen;
    PVOID Handles[RTL_NUMBER_OF(Kinds)], Copy;
    SERVICE_STATUS Status;
    DWORD Err, Count;
    UINT Case, k;
    BOOL bAllHandles = TRUE;

    hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!hScm)
    {
        skip("OpenSCManager failed with %lu (needs an administrator)\n", GetLastError());
        return;
    }

    StringCbPrintfA(Name, sizeof(Name), "RosScmKinds%lu", GetTickCount());
    hCreate = CreateServiceA(hScm, Name, Name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                             SERVICE_ERROR_NORMAL, "C:\\RosScmKindsNoSuchImage.exe", NULL, NULL, NULL, NULL, NULL);
    ok(hCreate != NULL, "CreateService failed with %lu\n", GetLastError());
    if (!hCreate)
    {
        CloseServiceHandle(hScm);
        return;
    }

    ZeroMemory(Handles, sizeof(Handles));
    Handles[0] = hScm;
    Handles[1] = hCreate;
    Err = NscRawLock(hScm, &Handles[2]);
    ok(Err == ERROR_SUCCESS && Handles[2] != NULL, "RLockServiceDatabase returned %lu\n", Err);
    Err = NscRawRegister(hCreate, SERVICE_NOTIFY_STOPPED, &Handles[3]);
    ok(Err == ERROR_SUCCESS && Handles[3] != NULL, "RNotifyServiceStatusChange returned %lu\n", Err);
    for (k = 0; k < RTL_NUMBER_OF(Handles); k++)
        bAllHandles = bAllHandles && Handles[k] != NULL;
    if (!bAllHandles)
    {
        skip("not every kind of handle could be made\n");
        goto cleanup;
    }

    trace("%u functions, 4 kinds of handle\n", ScmKindCaseCount());
    for (Case = 0; Case < ScmKindCaseCount(); Case++)
    {
        for (k = 0; k < RTL_NUMBER_OF(Kinds); k++)
        {
            if (ScmKindCaseAccepts(Case) & Kinds[k].Kind)
                continue;

            Copy = Handles[k];
            Err = ScmKindCall(Case, &Copy);
            ok(Err == ScmKindCaseExpected(Case), "%s with a %s handle returned %lu, expected %lu\n",
               ScmKindCaseName(Case), Kinds[k].Name, Err, ScmKindCaseExpected(Case));
            ok(Copy == Handles[k], "%s forgot the %s handle that was passed to it (%p, was %p)\n",
               ScmKindCaseName(Case), Kinds[k].Name, Copy, Handles[k]);
            if (Copy != Handles[k])
                Handles[k] = NULL;   /* no longer the client's: not ours to use or close */
        }
    }

    /* The handle of a notification is a number, not an address: every place that takes a handle for a service, a manager
       or a lock refuses it by its type before it reads anything, whatever the number is. The four of them, by name, and
       the service control manager still answers afterwards */
    if (Handles[3])
    {
        static const char *HelperPaths[] =
        {
            "RCloseServiceHandle",        /* manager handle and service handle */
            "RLockServiceDatabase",       /* manager handle */
            "RQueryServiceStatus",        /* service handle */
            "RNotifyServiceStatusChange", /* service or manager handle of the registration */
            "RUnlockServiceDatabase",     /* lock handle */
        };
        UINT n;

        for (n = 0; n < RTL_NUMBER_OF(HelperPaths); n++)
        {
            for (Case = 0; Case < ScmKindCaseCount(); Case++)
                if (!strcmp(ScmKindCaseName(Case), HelperPaths[n]))
                    break;
            ok(Case < ScmKindCaseCount(), "no case for %s\n", HelperPaths[n]);
            if (Case == ScmKindCaseCount())
                continue;
            Copy = Handles[3];
            Err = ScmKindCall(Case, &Copy);
            ok(Err == ScmKindCaseExpected(Case), "%s with a notification handle returned %lu, expected %lu\n",
               HelperPaths[n], Err, ScmKindCaseExpected(Case));
            ok(Copy == Handles[3], "%s forgot the notification handle that was passed to it\n", HelperPaths[n]);
        }

        hOpen = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
        ok(hOpen != NULL, "the service control manager does not answer after the notification handle (%lu)\n", GetLastError());
        if (hOpen)
            CloseServiceHandle(hOpen);
    }

    /* nothing was freed, changed or deleted: all four handles work, the service is there and was not started */
    if (Handles[0])
    {
        hOpen = OpenServiceA(hScm, Name, SERVICE_QUERY_STATUS);
        ok(hOpen != NULL, "the service is gone after the foreign calls (OpenService failed with %lu)\n", GetLastError());
        if (hOpen)
        {
            ok(QueryServiceStatus(hOpen, &Status), "QueryServiceStatus failed with %lu\n", GetLastError());
            ok(Status.dwCurrentState == SERVICE_STOPPED, "the service was started by a foreign call (state %lu)\n",
               Status.dwCurrentState);
            CloseServiceHandle(hOpen);
        }
    }
    if (Handles[1])
        ok(QueryServiceStatus(hCreate, &Status), "the service handle does not work any more: %lu\n", GetLastError());
    if (Handles[3])
    {
        Err = NscRawGetResults(Handles[3], &Count);
        ok(Err == ERROR_SUCCESS, "the registration does not answer any more: %lu\n", Err);
    }
    if (Handles[2])
    {
        Err = NscRawUnlock(&Handles[2]);
        ok(Err == ERROR_SUCCESS, "the lock cannot be released any more: %lu\n", Err);
        ok(Handles[2] == NULL, "RUnlockServiceDatabase did not forget the lock\n");
        /* the database is free again */
        Err = NscRawLock(hScm, &Handles[2]);
        ok(Err == ERROR_SUCCESS, "the database cannot be locked again after the lock was released: %lu\n", Err);
        if (Err == ERROR_SUCCESS)
            NscRawUnlock(&Handles[2]);
        Handles[2] = NULL;
    }
    if (Handles[3])
    {
        Err = NscRawCloseNotify(&Handles[3]);
        ok(Err == ERROR_SUCCESS, "RCloseNotifyHandle on the registration returned %lu\n", Err);
        ok(Handles[3] == NULL, "RCloseNotifyHandle did not forget the registration\n");
    }

cleanup:
    if (Handles[2])
        NscRawUnlock(&Handles[2]);
    if (Handles[3])
        NscRawCloseNotify(&Handles[3]);
    DeleteService(hCreate);
    CloseServiceHandle(hCreate);
    CloseServiceHandle(hScm);
}
