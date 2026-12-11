/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A 32-bit program sees the audio devices and the ACM codecs of the system it runs on
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The same source runs as a 64-bit program and as a 32-bit (WoW64) program; the lines that start with
 * "WAVE" must be identical in the two runs. A machine without an audio device is skipped: the audio driver
 * (wave1 in Drivers32 of the 64-bit view) is registered by the class installer of the first audio device.
 */

#include <apitest.h>

#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <msacm.h>
#include <stdio.h>

#define DRIVERS32 L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Drivers32"

static BOOL CALLBACK CountDriver(HACMDRIVERID Id, DWORD_PTR Instance, DWORD Support)
{
    (*(ULONG *)Instance)++;
    return TRUE;
}

/* wave1 present in the 64-bit view; also counts the msacm.* values of the view the process runs in */
static BOOL ReadRegistry(ULONG *AcmValues)
{
    HKEY Key;
    BOOL HasWave = FALSE;
    WCHAR Name[64];
    DWORD Index, Length;
#ifndef KEY_WOW64_64KEY
#define KEY_WOW64_64KEY 0x0100
#endif

    *AcmValues = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, DRIVERS32, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key) == ERROR_SUCCESS)
    {
        HasWave = RegQueryValueExW(Key, L"wave1", NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
        RegCloseKey(Key);
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, DRIVERS32, 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        for (Index = 0; ; Index++)
        {
            Length = ARRAYSIZE(Name);
            if (RegEnumValueW(Key, Index, Name, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;
            if (!_wcsnicmp(Name, L"msacm.", 6))
                (*AcmValues)++;
        }
        RegCloseKey(Key);
    }
    return HasWave;
}

START_TEST(WaveDevices)
{
    UINT WaveOut, WaveIn, MidiOut, Mixer;
    WAVEOUTCAPSW Caps;
    MMRESULT Result;
    ULONG AcmValues, AcmDrivers = 0;
    BOOL HasWave = ReadRegistry(&AcmValues);
    HMODULE Msacm;
    MMRESULT (WINAPI *EnumDrivers)(ACMDRIVERENUMCB, DWORD_PTR, DWORD);

    Msacm = LoadLibraryA("msacm32.dll");
    EnumDrivers = Msacm ? (PVOID)GetProcAddress(Msacm, "acmDriverEnum") : NULL;
    if (EnumDrivers)
    {
        Result = EnumDrivers(CountDriver, (DWORD_PTR)&AcmDrivers, 0);
        ok(Result == MMSYSERR_NOERROR, "acmDriverEnum returned %u\n", Result);
        trace("WAVE acm drivers registered=%lu\n", AcmValues);
        ok(AcmDrivers >= AcmValues, "acmDriverEnum found %lu drivers, %lu are registered\n", AcmDrivers, AcmValues);
    }
    else
        skip("msacm32 is not there\n");

    if (!HasWave)
    {
        skip("no audio device is installed (no wave1 in Drivers32)\n");
        return;
    }

    WaveOut = waveOutGetNumDevs();
    WaveIn = waveInGetNumDevs();
    MidiOut = midiOutGetNumDevs();
    Mixer = mixerGetNumDevs();
    trace("WAVE counts waveOut>0=%d waveIn>0=%d midiOut>0=%d mixer>0=%d\n", WaveOut > 0, WaveIn > 0, MidiOut > 0, Mixer > 0);
    ok(WaveOut > 0, "waveOutGetNumDevs returned 0 although the audio driver is installed\n");
    ok(Mixer > 0, "mixerGetNumDevs returned 0 although the audio driver is installed\n");
    ok(MidiOut > 0, "midiOutGetNumDevs returned 0\n");

    if (WaveOut > 0)
    {
        memset(&Caps, 0, sizeof(Caps));
        Result = waveOutGetDevCapsW(0, &Caps, sizeof(Caps));
        ok(Result == MMSYSERR_NOERROR, "waveOutGetDevCaps returned %u\n", Result);
        ok(Caps.szPname[0] != 0, "the device has no name\n");
    }
}
