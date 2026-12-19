/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Common includes of the snap-in host
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <commctrl.h>
#include <objbase.h>
#include <ole2.h>
#include <atlbase.h>
#include <atlstr.h>
#include <atlcoll.h>
#include <msxml2.h>
#include <mmc.h>

#include "HostUtil.h"
#include "HandleTable.h"
#include "HostLimits.h"
#include "Base64.h"
#include "SafeXml.h"
#include "ScopeTree.h"
#include "SnapinInstance.h"
#include "BusyCount.h"
#include "ConsoleObj.h"
#include "ResultPane.h"
