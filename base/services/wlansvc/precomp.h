#ifndef _WLANSVC_PCH_
#define _WLANSVC_PCH_

#include <stdarg.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <windef.h>
#include <winbase.h>
#include <winsvc.h>
#include <wlansvc_s.h>

#include <ndk/rtlfuncs.h>
#include <ndk/obfuncs.h>

typedef struct _WLANSVCHANDLE
{
    LIST_ENTRY WlanSvcHandleListEntry;
    DWORD      dwClientVersion;
    /* The user that opened the handle, read from the client's token at open */
    BYTE       UserSid[SECURITY_MAX_SID_SIZE];
} WLANSVCHANDLE, *PWLANSVCHANDLE;

#endif /* _WLANSVC_PCH_ */
