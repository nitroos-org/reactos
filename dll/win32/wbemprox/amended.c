/*
 * PROJECT:     ReactOS WMI provider (wbemprox)
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Localized (amended) Values and ValueMap qualifiers of the classes that scripts read them from
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A class object read with WBEM_FLAG_USE_AMENDED_QUALIFIERS returns the Values of the enumerated properties next
 * to their ValueMap; a plain read returns the ValueMap only. Windows keeps the localized ones in the ms_409 namespace. The lists below are the interface strings
 * Windows returns for these enumerations (what a program compares a property value against), in the order and with
 * the flavor measured: Values is Translatable and propagated to derived classes, ValueMap is propagated-origin and
 * propagated to derived classes. There is no Description qualifier here on purpose: Windows returns a descriptive
 * text for a class and for each property, this provider has none.
 */

#define COBJMACROS

#include <stdarg.h>
#include <wchar.h>

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "oleauto.h"
#include "wbemcli.h"

#include "wine/debug.h"
#include "wbemprox_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(wbemprox);

#define FLAVOR_TEXT (WBEM_FLAVOR_AMENDED | WBEM_FLAVOR_FLAG_PROPAGATE_TO_DERIVED_CLASS)
#define FLAVOR_MAP  (WBEM_FLAVOR_ORIGIN_PROPAGATED | WBEM_FLAVOR_FLAG_PROPAGATE_TO_DERIVED_CLASS)

/* Win32_LogicalDisk */

static const WCHAR *const disk_access_values[] =
{
    L"Unknown", L"Readable", L"Writeable", L"Read/Write Supported", L"Write Once",
};

static const WCHAR *const disk_availability_values[] =
{
    L"Other", L"Unknown", L"Running/Full Power", L"Warning", L"In Test", L"Not Applicable", L"Power Off",
    L"Off Line", L"Off Duty", L"Degraded", L"Not Installed", L"Install Error", L"Power Save - Unknown",
    L"Power Save - Low Power Mode", L"Power Save - Standby", L"Power Cycle", L"Power Save - Warning", L"Paused",
    L"Not Ready", L"Not Configured", L"Quiesced",
};

static const WCHAR *const disk_availability_map[] =
{
    L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8", L"9", L"10", L"11", L"12", L"13", L"14", L"15", L"16", L"17",
    L"18", L"19", L"20", L"21",
};

/* ConfigManagerErrorCode: the ValueMap only. Its Values on Windows are the sentences of the device problem
 * codes; they are not reproduced here. */
static const WCHAR *const disk_cmerror_map[] =
{
    L"0", L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8", L"9", L"10", L"11", L"12", L"13", L"14", L"15", L"16",
    L"17", L"18", L"19", L"20", L"21", L"22", L"23", L"24", L"25", L"26", L"27", L"28", L"29", L"30", L"31",
};

static const WCHAR *const disk_drivetype_values[] =
{
    L"Unknown", L"No Root Directory", L"Removable Disk", L"Local Disk", L"Network Drive", L"Compact Disc",
    L"RAM Disk",
};

#define FLOPPY_5 L"5¼-Inch Floppy Disk"
#define FLOPPY_3 L"3½-Inch Floppy Disk"

static const WCHAR *const disk_mediatype_values[] =
{
    L"Format is unknown", FLOPPY_5, FLOPPY_3, FLOPPY_3, FLOPPY_3, FLOPPY_3, FLOPPY_5, FLOPPY_5, FLOPPY_5, FLOPPY_5,
    FLOPPY_5, L"Removable media other than floppy", L"Fixed hard disk media", FLOPPY_3, FLOPPY_3, FLOPPY_5, FLOPPY_5,
    FLOPPY_3, FLOPPY_3, FLOPPY_5, FLOPPY_3, FLOPPY_3, L"8-Inch Floppy Disk",
};

static const WCHAR *const disk_power_values[] =
{
    L"Unknown", L"Not Supported", L"Disabled", L"Enabled", L"Power Saving Modes Entered Automatically",
    L"Power State Settable", L"Power Cycling Supported", L"Timed Power On Supported",
};

static const WCHAR *const status_map[] =
{
    L"OK", L"Error", L"Degraded", L"Unknown", L"Pred Fail", L"Starting", L"Stopping", L"Service", L"Stressed",
    L"NonRecover", L"No Contact", L"Lost Comm",
};

static const WCHAR *const disk_statusinfo_values[] =
{
    L"Other", L"Unknown", L"Enabled", L"Disabled", L"Not Applicable",
};

static const WCHAR *const disk_statusinfo_map[] =
{
    L"1", L"2", L"3", L"4", L"5",
};

/* Win32_Service */

static const WCHAR *const service_errorcontrol_values[] =
{
    L"Ignore", L"Normal", L"Severe", L"Critical", L"Unknown",
};

static const WCHAR *const service_type_values[] =
{
    L"Kernel Driver", L"File System Driver", L"Adapter", L"Recognizer Driver", L"Own Process", L"Share Process",
    L"Interactive Process",
};

static const WCHAR *const service_startmode_values[] =
{
    L"Boot", L"System", L"Auto", L"Manual", L"Disabled",
};

static const WCHAR *const service_state_values[] =
{
    L"Stopped", L"Start Pending", L"Stop Pending", L"Running", L"Continue Pending", L"Pause Pending", L"Paused",
    L"Unknown",
};

/* Win32_Process */

static const WCHAR *const process_executionstate_values[] =
{
    L"Unknown", L"Other", L"Ready", L"Running", L"Blocked", L"Suspended Blocked", L"Suspended Ready",
    L"Terminated", L"Stopped", L"Growing",
};

/* Values is only for a class object read with the amended flag; a ValueMap is there on a plain read too
 * (measured on Windows 10 22H2) */
#define VALUES_ROW(c, m, v) { c, m, L"Values", FLAVOR_TEXT, FALSE, v, ARRAY_SIZE(v) }
#define MAP_ROW(c, m, v) { c, m, L"ValueMap", FLAVOR_MAP, TRUE, v, ARRAY_SIZE(v) }

#define DISK L"Win32_LogicalDisk"
#define SERVICE L"Win32_Service"
#define PROCESS L"Win32_Process"

/* per property the order is Values, ValueMap */
static const struct
{
    const WCHAR *class;
    const WCHAR *member;
    const WCHAR *name;
    LONG flavor;
    BOOL plain; /* also returned to a read without WBEM_FLAG_USE_AMENDED_QUALIFIERS */
    const WCHAR *const *values;
    UINT count;
}
amended_qualifiers[] =
{
    VALUES_ROW( DISK, L"Access", disk_access_values ),
    VALUES_ROW( DISK, L"Availability", disk_availability_values ),
    MAP_ROW( DISK, L"Availability", disk_availability_map ),
    MAP_ROW( DISK, L"ConfigManagerErrorCode", disk_cmerror_map ),
    VALUES_ROW( DISK, L"DriveType", disk_drivetype_values ),
    VALUES_ROW( DISK, L"MediaType", disk_mediatype_values ),
    VALUES_ROW( DISK, L"PowerManagementCapabilities", disk_power_values ),
    MAP_ROW( DISK, L"Status", status_map ),
    VALUES_ROW( DISK, L"StatusInfo", disk_statusinfo_values ),
    MAP_ROW( DISK, L"StatusInfo", disk_statusinfo_map ),

    VALUES_ROW( SERVICE, L"ErrorControl", service_errorcontrol_values ),
    MAP_ROW( SERVICE, L"ErrorControl", service_errorcontrol_values ),
    VALUES_ROW( SERVICE, L"ServiceType", service_type_values ),
    MAP_ROW( SERVICE, L"ServiceType", service_type_values ),
    VALUES_ROW( SERVICE, L"StartMode", service_startmode_values ),
    MAP_ROW( SERVICE, L"StartMode", service_startmode_values ),
    VALUES_ROW( SERVICE, L"State", service_state_values ),
    MAP_ROW( SERVICE, L"State", service_state_values ),
    MAP_ROW( SERVICE, L"Status", status_map ),

    VALUES_ROW( PROCESS, L"ExecutionState", process_executionstate_values ),
    MAP_ROW( PROCESS, L"Status", status_map ),
};

/* the names of the localized qualifiers of a property: all of them for an amended class object, the ones a plain
 * read returns otherwise */
UINT get_amended_qualifier_names( const WCHAR *classname, const WCHAR *member, BOOL amended, const WCHAR **names,
                                  UINT max )
{
    UINT i, count = 0;

    if (!classname || !member) return 0;
    for (i = 0; i < ARRAY_SIZE(amended_qualifiers); i++)
    {
        if (wcsicmp( amended_qualifiers[i].class, classname ) || wcsicmp( amended_qualifiers[i].member, member ))
            continue;
        if (!amended && !amended_qualifiers[i].plain) continue;
        if (count < max) names[count] = amended_qualifiers[i].name;
        count++;
    }
    return count;
}

HRESULT get_amended_qualifier( const WCHAR *classname, const WCHAR *member, const WCHAR *name, BOOL amended,
                               VARIANT *ret, LONG *flavor )
{
    UINT i, j;

    if (!classname || !member || !name) return WBEM_E_NOT_FOUND;
    for (i = 0; i < ARRAY_SIZE(amended_qualifiers); i++)
    {
        SAFEARRAY *sa;

        if (wcsicmp( amended_qualifiers[i].class, classname ) || wcsicmp( amended_qualifiers[i].member, member ) ||
            wcsicmp( amended_qualifiers[i].name, name )) continue;
        if (!amended && !amended_qualifiers[i].plain) continue;
        if (ret)
        {
            if (!(sa = SafeArrayCreateVector( VT_BSTR, 0, amended_qualifiers[i].count ))) return E_OUTOFMEMORY;
            for (j = 0; j < amended_qualifiers[i].count; j++)
            {
                LONG idx = j;
                BSTR str = SysAllocString( amended_qualifiers[i].values[j] );
                if (!str || SafeArrayPutElement( sa, &idx, str ) != S_OK)
                {
                    SysFreeString( str );
                    SafeArrayDestroy( sa );
                    return E_OUTOFMEMORY;
                }
                SysFreeString( str );
            }
            V_VT( ret ) = VT_BSTR | VT_ARRAY;
            V_ARRAY( ret ) = sa;
        }
        if (flavor) *flavor = amended_qualifiers[i].flavor;
        return S_OK;
    }
    return WBEM_E_NOT_FOUND;
}
