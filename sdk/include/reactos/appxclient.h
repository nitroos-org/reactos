/*
 * PROJECT:     ReactOS AppXDeploymentClient
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What the programs list (appwiz.cpl) asks of the deployment client about the packages of the calling user
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#ifndef _APPXCLIENT_H
#define _APPXCLIENT_H

/* One row per package registered for the calling user */
typedef struct _APPX_USER_PACKAGE
{
    WCHAR FullName[260];
    WCHAR DisplayName[260];     /* the name of the package's first application that is in the application list, else the package name */
    WCHAR Publisher[260];       /* the common name of the publisher */
    DWORD VersionHigh;          /* major and minor */
    DWORD VersionLow;           /* build and revision */
} APPX_USER_PACKAGE;

/* the removal's answer for a caller that needs to be an administrator (the service's APPX_E_ELEVATION_REQUIRED, 0x80073D19 as an HRESULT) */
#ifndef APPX_E_ELEVATION_REQUIRED
#define APPX_E_ELEVATION_REQUIRED   15641L
#endif

/* appxdeploymentclient.dll, loaded by name */
typedef DWORD (WINAPI *PAPPXGETUSERPACKAGES)(APPX_USER_PACKAGE **list, DWORD *count);
typedef DWORD (WINAPI *PAPPXREMOVEPACKAGEFORUSER)(const WCHAR *full_name);
typedef DWORD (WINAPI *PAPPXPACKAGEHELDBYOTHERS)(const WCHAR *full_name, BOOL *held);

#endif
