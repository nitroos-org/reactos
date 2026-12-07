/*
 * PROJECT:     appshim_apitest
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Every way a program can learn the Windows build: one line per question, for versionlayer.c.
 *              The manifest names Windows 10, so without a layer the version APIs answer with the real version.
 *              Writes the lines to the file named by argv[1].
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>

#ifndef RRF_RT_ANY
#define RRF_RT_ANY 0x0000ffff
#endif

typedef LONG (WINAPI *RTLGETVERSIONPROC)(OSVERSIONINFOEXW *);
typedef BOOLEAN (WINAPI *RTLVERIFYPROC)(OSVERSIONINFOEXW *, ULONG, ULONGLONG);
typedef VOID (WINAPI *RTLNTNUMBERSPROC)(PULONG, PULONG, PULONG);
typedef LONG (WINAPI *REGGETVALUEWPROC)(HKEY, LPCWSTR, LPCWSTR, DWORD, LPDWORD, PVOID, LPDWORD);

static FILE *g_Out;

/* Is the system at least this build, asked with the build alone (major and minor 10.0 by equality) */
static int Verify(DWORD Build, BYTE Condition)
{
    OSVERSIONINFOEXW Want = { sizeof(Want) };
    DWORDLONG Mask = 0;

    Want.dwMajorVersion = 10;
    Want.dwBuildNumber = Build;
    Mask = VerSetConditionMask(Mask, VER_MAJORVERSION, VER_EQUAL);
    Mask = VerSetConditionMask(Mask, VER_BUILDNUMBER, Condition);
    return VerifyVersionInfoW(&Want, VER_MAJORVERSION | VER_BUILDNUMBER, Mask) ? 1 : 0;
}

static int VerifyRtl(RTLVERIFYPROC pVerify, DWORD Build, BYTE Condition)
{
    OSVERSIONINFOEXW Want = { sizeof(Want) };
    DWORDLONG Mask = 0;

    Want.dwMajorVersion = 10;
    Want.dwBuildNumber = Build;
    Mask = VerSetConditionMask(Mask, VER_MAJORVERSION, VER_EQUAL);
    Mask = VerSetConditionMask(Mask, VER_BUILDNUMBER, Condition);
    return pVerify(&Want, VER_MAJORVERSION | VER_BUILDNUMBER, Mask) == 0 ? 1 : 0;
}

/* One registry value, read by RegQueryValueExW, RegQueryValueExA and RegGetValueW: the three have to agree */
static void Reg(HKEY Key, PCSTR Name)
{
    WCHAR WideName[64], Wide[64] = L"", Got[64] = L"";
    char Ansi[64] = "";
    DWORD Type = 0, Size = sizeof(Wide), Dword = 0, TypeA = 0, SizeA = sizeof(Ansi), TypeG = 0, SizeG = sizeof(Got);
    LONG Q, A, G;
    HMODULE hAdvapi32 = GetModuleHandleW(L"advapi32.dll");
    REGGETVALUEWPROC pRegGetValueW = (REGGETVALUEWPROC)GetProcAddress(hAdvapi32, "RegGetValueW");

    MultiByteToWideChar(CP_ACP, 0, Name, -1, WideName, 64);
    Q = RegQueryValueExW(Key, WideName, NULL, &Type, (BYTE *)Wide, &Size);
    A = RegQueryValueExA(Key, Name, NULL, &TypeA, (BYTE *)Ansi, &SizeA);
    G = pRegGetValueW ? pRegGetValueW(Key, NULL, WideName, RRF_RT_ANY, &TypeG, Got, &SizeG) : -1;

    if (Q == ERROR_SUCCESS && Type == REG_DWORD)
    {
        memcpy(&Dword, Wide, sizeof(Dword));
        fprintf(g_Out, "REG %s=%lu type=%lu ansi=%ld/%lu getvalue=%ld\n", Name, Dword, Type, A, TypeA, G);
        if (G == ERROR_SUCCESS)
        {
            DWORD Other;
            memcpy(&Other, Got, sizeof(Other));
            fprintf(g_Out, "REG %s getvalue=%lu\n", Name, Other);
        }
    }
    else if (Q == ERROR_SUCCESS)
    {
        fprintf(g_Out, "REG %s=%ls type=%lu ansi=%ld:%s getvalue=%ld:%ls\n", Name, Wide, Type, A, Ansi, G, Got);
    }
    else
        fprintf(g_Out, "REG %s: absent (%ld, ansi %ld, getvalue %ld)\n", Name, Q, A, G);
}

int main(int argc, char **argv)
{
    HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
    RTLGETVERSIONPROC pRtlGetVersion = (RTLGETVERSIONPROC)GetProcAddress(hNtdll, "RtlGetVersion");
    RTLVERIFYPROC pRtlVerify = (RTLVERIFYPROC)GetProcAddress(hNtdll, "RtlVerifyVersionInfo");
    RTLNTNUMBERSPROC pNtNumbers = (RTLNTNUMBERSPROC)GetProcAddress(hNtdll, "RtlGetNtVersionNumbers");
    OSVERSIONINFOEXW Ex = { sizeof(Ex) }, Rtl = { sizeof(Rtl) };
    OSVERSIONINFOEXA ExA = { sizeof(ExA) };
    ULONG NtMajor = 0, NtMinor = 0, NtBuild = 0;
    DWORD Gv = GetVersion();
    HKEY Key;
    PCSTR Names[] = { "CurrentBuild", "CurrentBuildNumber", "UBR", "DisplayVersion", "ReleaseId",
                      "CurrentMajorVersionNumber", "CurrentMinorVersionNumber" };
    int i;

    if (argc < 2)
        return 2;
    g_Out = fopen(argv[1], "w");
    if (!g_Out)
        return 2;

    GetVersionExW((OSVERSIONINFOW *)&Ex);
    GetVersionExA((OSVERSIONINFOA *)&ExA);
    pRtlGetVersion(&Rtl);
    pNtNumbers(&NtMajor, &NtMinor, &NtBuild);

    fprintf(g_Out, "GetVersion build %lu\n", Gv >> 16);
    fprintf(g_Out, "GetVersionExW %lu.%lu.%lu\n", Ex.dwMajorVersion, Ex.dwMinorVersion, Ex.dwBuildNumber);
    fprintf(g_Out, "GetVersionExA %lu.%lu.%lu\n", ExA.dwMajorVersion, ExA.dwMinorVersion, ExA.dwBuildNumber);
    fprintf(g_Out, "RtlGetVersion %lu.%lu.%lu\n", Rtl.dwMajorVersion, Rtl.dwMinorVersion, Rtl.dwBuildNumber);
    fprintf(g_Out, "RtlGetNtVersionNumbers %lu.%lu.%lu\n", NtMajor, NtMinor, NtBuild & 0xffff);
    /* The build the program was told by RtlGetVersion: at least it, not more than it */
    fprintf(g_Out, "VerifyVersionInfo build>=own %d build>own %d build==own %d\n",
            Verify(Rtl.dwBuildNumber, VER_GREATER_EQUAL), Verify(Rtl.dwBuildNumber, VER_GREATER),
            Verify(Rtl.dwBuildNumber, VER_EQUAL));
    fprintf(g_Out, "RtlVerifyVersionInfo build>=own %d build>own %d build==own %d\n",
            VerifyRtl(pRtlVerify, Rtl.dwBuildNumber, VER_GREATER_EQUAL), VerifyRtl(pRtlVerify, Rtl.dwBuildNumber, VER_GREATER),
            VerifyRtl(pRtlVerify, Rtl.dwBuildNumber, VER_EQUAL));

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        for (i = 0; i < (int)(sizeof(Names) / sizeof(Names[0])); ++i)
            Reg(Key, Names[i]);
        RegCloseKey(Key);
    }
    else
        fprintf(g_Out, "REG key: cannot open\n");

    fclose(g_Out);
    return 0;
}
