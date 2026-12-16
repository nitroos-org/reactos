/*
 * PROJECT:     ReactOS advapi32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     EventAccessControl, EventAccessQuery, EventAccessRemove, TraceSetInformation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (an administrator, a throwaway VM). There is no store of event provider security
 * descriptors and no trace session that can be changed here, so the EventAccess calls are ERROR_NOT_SUPPORTED
 * once the arguments pass the checks that Windows makes first, and TraceSetInformation answers as Windows does
 * for a handle that is not a session.
 */

#include <advapi32.h>

#include <wmistr.h>
#include <evntrace.h>

WINE_DEFAULT_DEBUG_CHANNEL(advapi);

#define K_EventSecurityMax 4

/******************************************************************************
 * EventAccessControl [ADVAPI32.@]
 *
 * Measured: a NULL provider GUID, a NULL SID and an operation of 4 or more are ERROR_INVALID_PARAMETER.
 */
ULONG
WINAPI
EventAccessControl(
    _In_ LPGUID Guid,
    _In_ ULONG Operation,
    _In_ PSID Sid,
    _In_ ULONG Rights,
    _In_ BOOLEAN AllowOrDeny)
{
    if (!Guid || !Sid || Operation >= K_EventSecurityMax)
        return ERROR_INVALID_PARAMETER;

    return ERROR_NOT_SUPPORTED;
}

/******************************************************************************
 * EventAccessQuery [ADVAPI32.@]
 *
 * Measured: a NULL provider GUID and a NULL size pointer are ERROR_INVALID_PARAMETER.
 */
ULONG
WINAPI
EventAccessQuery(
    _In_ LPGUID Guid,
    _Out_ PSECURITY_DESCRIPTOR Buffer,
    _Inout_ PULONG BufferSize)
{
    if (!Guid || !BufferSize)
        return ERROR_INVALID_PARAMETER;

    return ERROR_NOT_SUPPORTED;
}

/******************************************************************************
 * EventAccessRemove [ADVAPI32.@]
 *
 * Measured: a NULL provider GUID is ERROR_INVALID_PARAMETER.
 */
ULONG
WINAPI
EventAccessRemove(
    _In_ LPGUID Guid)
{
    if (!Guid)
        return ERROR_INVALID_PARAMETER;

    return ERROR_NOT_SUPPORTED;
}

/* Information classes of TraceSetInformation, in the order of the public TRACE_QUERY_INFO_CLASS */
#define K_TraceGuidQueryList                 0
#define K_TraceGuidQueryInfo                 1
#define K_TraceGuidQueryProcess              2
#define K_TraceStackTracingInfo              3
#define K_TraceSystemTraceEnableFlagsInfo    4
#define K_TraceSampledProfileIntervalInfo    5
#define K_TraceProfileSourceConfigInfo       6
#define K_TraceProfileSourceListInfo         7
#define K_TracePmcEventListInfo              8
#define K_TracePmcCounterListInfo            9
#define K_TraceSetDisallowList               10
#define K_TraceInfoClassLast                 14

/******************************************************************************
 * TraceSetInformation [ADVAPI32.@]
 *
 * The answers for a handle that names no session, for every information class from 0 to 15, as measured with the
 * handles 0, 1, 2 and 0x1234, a 4 byte buffer and also a NULL or empty buffer (class 1): 50 for the classes that
 * are not supported, ERROR_INCORRECT_SIZE for 3, 8 and 10, 4201 (WMI instance not found) for 4 and 9, 24 for class 5 with
 * handle 0 and 87 for it with any other handle, and 87 for every class above 14. Class 6 gives 0 on Windows, which
 * would be a success without an effect here: it is ERROR_NOT_SUPPORTED. No session can be started here that
 * could be changed, so this table is the answer for every handle.
 */
ULONG
WINAPI
TraceSetInformation(
    _In_ TRACEHANDLE SessionHandle,
    _In_ TRACE_INFO_CLASS InformationClass,
    _In_ PVOID TraceInformation,
    _In_ ULONG InformationLength)
{
    switch ((ULONG)InformationClass)
    {
        case K_TraceStackTracingInfo:
        case K_TracePmcEventListInfo:
        case K_TraceSetDisallowList:
            return ERROR_INCORRECT_SIZE;
        case K_TraceSystemTraceEnableFlagsInfo:
        case K_TracePmcCounterListInfo:
            return ERROR_WMI_INSTANCE_NOT_FOUND;
        case K_TraceSampledProfileIntervalInfo:
            return SessionHandle == 0 ? ERROR_BAD_LENGTH : ERROR_INVALID_PARAMETER;
        default:
            /* The other classes up to the last one are not supported; Windows gives 0 for class 6
             * (K_TraceProfileSourceConfigInfo), which would be a success without an effect here. Classes
             * above the last one are invalid. */
            if ((ULONG)InformationClass <= K_TraceInfoClassLast)
                return ERROR_NOT_SUPPORTED;
            return ERROR_INVALID_PARAMETER;
    }
}
