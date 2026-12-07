/*
 * PROJECT:     appshim_apitest
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     A program under the Windows 10 layers is told the build of the system itself, by every API and
 *              registry value that answers it; the Server 2016 and 2019 layers keep their own builds.
 *              The child (appshim_vl_probe.exe, manifest: Windows 10) runs without a layer and under each
 *              layer named in __COMPAT_LAYER.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "wine/test.h"

typedef LONG (WINAPI *RTLGETVERSIONPROC)(OSVERSIONINFOEXW *);

#define MAX_LINES   32
#define LINE_SIZE   256

typedef struct Lines
{
    int Count;
    char Line[MAX_LINES][LINE_SIZE];
} Lines;

/* Runs the probe with __COMPAT_LAYER set to Layer (NULL: none) and reads its lines */
static BOOL run_probe(PCSTR Layer, Lines *Out)
{
    char Exe[MAX_PATH], TmpDir[MAX_PATH], File[MAX_PATH], Cmd[2 * MAX_PATH + 16], *Slash;
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    DWORD Code = 0xdeadbeef;
    BOOL Created;
    FILE *f;

    Out->Count = 0;
    GetModuleFileNameA(NULL, Exe, sizeof(Exe));
    Slash = strrchr(Exe, '\\');
    if (!Slash)
        return FALSE;
    strcpy(Slash + 1, "appshim_vl_probe.exe");
    GetTempPathA(sizeof(TmpDir), TmpDir);
    GetTempFileNameA(TmpDir, "vlp", 0, File);
    sprintf(Cmd, "\"%s\" \"%s\"", Exe, File);

    SetEnvironmentVariableA("__COMPAT_LAYER", Layer);
    Created = CreateProcessA(Exe, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process);
    SetEnvironmentVariableA("__COMPAT_LAYER", NULL);
    ok(Created, "CreateProcess(%s) under '%s' failed: %lu\n", Exe, Layer ? Layer : "", GetLastError());
    if (!Created)
    {
        DeleteFileA(File);
        return FALSE;
    }
    if (WaitForSingleObject(Process.hProcess, 60000) != WAIT_OBJECT_0)
    {
        ok(0, "The probe under '%s' does not finish\n", Layer ? Layer : "");
        TerminateProcess(Process.hProcess, 1);
        WaitForSingleObject(Process.hProcess, 10000);
    }
    else
        GetExitCodeProcess(Process.hProcess, &Code);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);

    f = fopen(File, "r");
    if (f)
    {
        while (Out->Count < MAX_LINES && fgets(Out->Line[Out->Count], LINE_SIZE, f))
        {
            Out->Line[Out->Count][strcspn(Out->Line[Out->Count], "\r\n")] = 0;
            Out->Count++;
        }
        fclose(f);
    }
    DeleteFileA(File);
    ok(Code == 0 && Out->Count > 0, "The probe under '%s' gave exit code %lu and %d lines\n", Layer ? Layer : "", Code, Out->Count);
    return Code == 0 && Out->Count > 0;
}

static PCSTR find_line(const Lines *L, PCSTR Prefix)
{
    int i;

    for (i = 0; i < L->Count; ++i)
        if (!strncmp(L->Line[i], Prefix, strlen(Prefix)))
            return L->Line[i];
    return NULL;
}

/* Every line the probe wrote has to be the same as without a layer */
static void expect_same(PCSTR Layer, const Lines *Base, const Lines *Got)
{
    int i;

    ok(Got->Count == Base->Count, "%s: %d lines, without a layer %d\n", Layer, Got->Count, Base->Count);
    for (i = 0; i < Base->Count && i < Got->Count; ++i)
        ok(!strcmp(Got->Line[i], Base->Line[i]), "%s: got '%s', the system says '%s'\n", Layer, Got->Line[i], Base->Line[i]);
}

/* A layer that keeps its own build: the API lines and CurrentBuild/CurrentBuildNumber say Build */
static void expect_build(PCSTR Layer, const Lines *Got, DWORD Build)
{
    static const char *const Prefix[] = { "GetVersionExW ", "GetVersionExA ", "RtlGetVersion ", "RtlGetNtVersionNumbers " };
    char Want[LINE_SIZE];
    PCSTR Line;
    int i;

    for (i = 0; i < 4; ++i)
    {
        sprintf(Want, "%s10.0.%lu", Prefix[i], Build);
        Line = find_line(Got, Prefix[i]);
        ok(Line && !strcmp(Line, Want), "%s: got '%s', expected '%s'\n", Layer, Line ? Line : "(none)", Want);
    }
    sprintf(Want, "GetVersion build %lu", Build);
    Line = find_line(Got, "GetVersion build");
    ok(Line && !strcmp(Line, Want), "%s: got '%s', expected '%s'\n", Layer, Line ? Line : "(none)", Want);
    sprintf(Want, "REG CurrentBuild=%lu ", Build);
    Line = find_line(Got, "REG CurrentBuild=");
    ok(Line && !strncmp(Line, Want, strlen(Want)), "%s: got '%s', expected '%s...'\n", Layer, Line ? Line : "(none)", Want);
    sprintf(Want, "REG CurrentBuildNumber=%lu ", Build);
    Line = find_line(Got, "REG CurrentBuildNumber=");
    ok(Line && !strncmp(Line, Want, strlen(Want)), "%s: got '%s', expected '%s...'\n", Layer, Line ? Line : "(none)", Want);
}

START_TEST(versionlayer)
{
    RTLGETVERSIONPROC pRtlGetVersion = (RTLGETVERSIONPROC)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOEXW Real = { sizeof(Real) };
    static Lines Base, Got;
    char Want[LINE_SIZE];
    PCSTR Line;
    static const char *const SameLayers[] = { "WIN10RTM", "WIN10VERSIONDEFAULT" };
    int i;

    if (!is_reactos())
    {
        skip("The Windows 10 layers are ReactOS specific\n");
        return;
    }

    pRtlGetVersion(&Real);
    if (Real.dwMajorVersion < 10)
    {
        skip("The system is %lu.%lu, not Windows 10\n", Real.dwMajorVersion, Real.dwMinorVersion);
        return;
    }
    trace("system build %lu\n", Real.dwBuildNumber);

    if (!run_probe(NULL, &Base))
        return;

    /* Without a layer the probe is told what this process sees itself */
    sprintf(Want, "RtlGetVersion %lu.%lu.%lu", Real.dwMajorVersion, Real.dwMinorVersion, Real.dwBuildNumber);
    Line = find_line(&Base, "RtlGetVersion ");
    ok(Line && !strcmp(Line, Want), "Without a layer: got '%s', expected '%s'\n", Line ? Line : "(none)", Want);
    sprintf(Want, "GetVersionExW %lu.%lu.%lu", Real.dwMajorVersion, Real.dwMinorVersion, Real.dwBuildNumber);
    Line = find_line(&Base, "GetVersionExW ");
    ok(Line && !strcmp(Line, Want), "Without a layer: got '%s', expected '%s'\n", Line ? Line : "(none)", Want);

    /* The Windows 10 layers say what the system says */
    for (i = 0; i < ARRAYSIZE(SameLayers); ++i)
    {
        if (run_probe(SameLayers[i], &Got))
            expect_same(SameLayers[i], &Base, &Got);
    }

    /* The older Windows 10 era layers keep their builds (Windows Server 2016 and 2019) */
    if (run_probe("WINSRV16RTM", &Got))
        expect_build("WINSRV16RTM", &Got, 16299);
    if (run_probe("WINSRV19RTM", &Got))
        expect_build("WINSRV19RTM", &Got, 17763);
}
