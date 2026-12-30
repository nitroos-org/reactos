/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the requests of the wdmaud driver
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static const GUID WdmaudCategory = {0x3E227E76L, 0x690D, 0x11D2, {0x81, 0x61, 0x00, 0x00, 0xF8, 0x77, 0x5B, 0xF1}};

static HANDLE OpenWdmaud(void)
{
    struct
    {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W Data;
        WCHAR Path[MAX_PATH];
    } Detail;
    SP_DEVICE_INTERFACE_DATA Interface;
    HANDLE Device = INVALID_HANDLE_VALUE;
    HDEVINFO Set;
    DWORD Index;

    Set = SetupDiGetClassDevsW(&WdmaudCategory, NULL, NULL, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    if (Set == INVALID_HANDLE_VALUE)
        return INVALID_HANDLE_VALUE;

    Interface.cbSize = sizeof(Interface);
    for (Index = 0; Device == INVALID_HANDLE_VALUE &&
                    SetupDiEnumDeviceInterfaces(Set, NULL, &WdmaudCategory, Index, &Interface); Index++)
    {
        Detail.Data.cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(Set, &Interface, &Detail.Data, sizeof(Detail), NULL, NULL))
        {
            Device = CreateFileW(Detail.Data.DevicePath, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                                 OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        }
    }
    SetupDiDestroyDeviceInfoList(Set);
    return Device;
}

static NTSTATUS WaitRequest(HANDLE Device, HANDLE Event, PIO_STATUS_BLOCK Iosb, NTSTATUS Status)
{
    IO_STATUS_BLOCK CancelIosb;

    if (Status != STATUS_PENDING)
        return Status;

    if (WaitForSingleObject(Event, 10000) != WAIT_OBJECT_0)
    {
        NtCancelIoFile(Device, &CancelIosb);
        WaitForSingleObject(Event, INFINITE);
        return STATUS_IO_TIMEOUT;
    }
    return Iosb->Status;
}

static NTSTATUS RequestEx(HANDLE Device, ULONG Code, PVOID Info, ULONG InLength, ULONG OutLength, ULONG_PTR *Information)
{
    HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    Iosb.Status = STATUS_PENDING;
    Iosb.Information = 0;
    Status = NtDeviceIoControlFile(Device, Event, NULL, NULL, &Iosb, Code, Info, InLength, OutLength ? Info : NULL, OutLength);
    Status = WaitRequest(Device, Event, &Iosb, Status);
    if (Information)
        *Information = Iosb.Information;
    CloseHandle(Event);
    return Status;
}

static NTSTATUS Request(HANDLE Device, ULONG Code, PWDMAUD_DEVICE_INFO Info)
{
    return RequestEx(Device, Code, Info, sizeof(*Info), sizeof(*Info), NULL);
}

static NTSTATUS Transfer(HANDLE Device, BOOL Write, PVOID Buffer, ULONG Length)
{
    HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    LARGE_INTEGER Offset;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    Offset.QuadPart = 0;
    Iosb.Status = STATUS_PENDING;
    if (Write)
        Status = NtWriteFile(Device, Event, NULL, NULL, &Iosb, Buffer, Length, &Offset, NULL);
    else
        Status = NtReadFile(Device, Event, NULL, NULL, &Iosb, Buffer, Length, &Offset, NULL);
    Status = WaitRequest(Device, Event, &Iosb, Status);
    CloseHandle(Event);
    return Status;
}

static void InitInfo(PWDMAUD_DEVICE_INFO Info, SOUND_DEVICE_TYPE Type)
{
    ZeroMemory(Info, sizeof(*Info));
    Info->DeviceType = Type;
}

static NTSTATUS OpenWaveOut(HANDLE Device, HANDLE *Pin)
{
    WDMAUD_DEVICE_INFO Info;
    NTSTATUS Status;

    InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
    Info.u.WaveFormatEx.wFormatTag = WAVE_FORMAT_PCM;
    Info.u.WaveFormatEx.nChannels = 2;
    Info.u.WaveFormatEx.nSamplesPerSec = 44100;
    Info.u.WaveFormatEx.wBitsPerSample = 16;
    Info.u.WaveFormatEx.nBlockAlign = 4;
    Info.u.WaveFormatEx.nAvgBytesPerSec = 44100 * 4;
    Status = Request(Device, IOCTL_OPEN_WDMAUD, &Info);
    *Pin = NT_SUCCESS(Status) ? Info.hDevice : NULL;
    return Status;
}

static NTSTATUS SetState(HANDLE Device, HANDLE Pin, KSSTATE State)
{
    WDMAUD_DEVICE_INFO Info;

    InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
    Info.hDevice = Pin;
    Info.u.State = State;
    return Request(Device, IOCTL_SETDEVICE_STATE, &Info);
}

static NTSTATUS ClosePin(HANDLE Device, HANDLE Pin, SOUND_DEVICE_TYPE Type)
{
    WDMAUD_DEVICE_INFO Info;

    InitInfo(&Info, Type);
    Info.hDevice = Pin;
    return Request(Device, IOCTL_CLOSE_WDMAUD, &Info);
}

static NTSTATUS Details(HANDLE Device, ULONG Code, ULONG Flags, DWORD ControlId, DWORD Channels, DWORD Items, DWORD Size, PVOID Array)
{
    WDMAUD_DEVICE_INFO Info;

    InitInfo(&Info, MIXER_DEVICE_TYPE);
    Info.Flags = Flags;
    Info.u.MixDetails.cbStruct = sizeof(MIXERCONTROLDETAILS);
    Info.u.MixDetails.dwControlID = ControlId;
    Info.u.MixDetails.cChannels = Channels;
    Info.u.MixDetails.cMultipleItems = Items;
    Info.u.MixDetails.cbDetails = Size;
    Info.u.MixDetails.paDetails = Array;
    return Request(Device, Code, &Info);
}

static NTSTATUS LineControls(HANDLE Device, ULONG Flags, DWORD Id, DWORD Type, DWORD Count, LPMIXERCONTROLW Array)
{
    WDMAUD_DEVICE_INFO Info;

    InitInfo(&Info, MIXER_DEVICE_TYPE);
    Info.Flags = Flags;
    Info.u.MixControls.cbStruct = sizeof(MIXERLINECONTROLSW);
    if (Flags == MIXER_GETLINECONTROLSF_ONEBYTYPE)
        Info.u.MixControls.dwControlType = Type;
    Info.u.MixControls.dwLineID = Id;
    if (Flags == MIXER_GETLINECONTROLSF_ONEBYID)
        Info.u.MixControls.dwControlID = Id;
    Info.u.MixControls.cControls = Count;
    Info.u.MixControls.cbmxctrl = sizeof(MIXERCONTROLW);
    Info.u.MixControls.pamxctrl = Array;
    return Request(Device, IOCTL_GETLINECONTROLS, &Info);
}

static NTSTATUS LineInfo(HANDLE Device, ULONG Flags, DWORD Destination, DWORD Source, LPMIXERLINEW Line)
{
    WDMAUD_DEVICE_INFO Info;
    NTSTATUS Status;

    InitInfo(&Info, MIXER_DEVICE_TYPE);
    Info.Flags = Flags;
    Info.u.MixLine.cbStruct = sizeof(MIXERLINEW);
    Info.u.MixLine.dwDestination = Destination;
    Info.u.MixLine.dwSource = Source;
    Status = Request(Device, IOCTL_GETLINEINFO, &Info);
    *Line = Info.u.MixLine;
    return Status;
}

/* Reads every control of a line, writes the values back and reads them again */
static void CheckLine(HANDLE Device, const MIXERLINEW *Line, DWORD *VolumeId, DWORD *VolumeChannels, DWORD *MuxId, DWORD *MuxItems)
{
    MIXERCONTROLDETAILS_LISTTEXTW *Text;
    MIXERCONTROLW *Controls, One;
    DWORD Values[64], Again[64], Index, Item, Items, Channels, Active;
    NTSTATUS Status;

    if (!Line->cControls)
        return;

    Controls = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Line->cControls * sizeof(*Controls));
    Status = LineControls(Device, MIXER_GETLINECONTROLSF_ALL, Line->dwLineID, 0, Line->cControls, Controls);
    ok_ntstatus(Status, STATUS_SUCCESS);

    for (Index = 0; NT_SUCCESS(Status) && Index < Line->cControls; Index++)
    {
        ok(Controls[Index].cbStruct == sizeof(MIXERCONTROLW), "Control %lu has size %lu\n", Index, Controls[Index].cbStruct);

        ZeroMemory(&One, sizeof(One));
        ok_ntstatus(LineControls(Device, MIXER_GETLINECONTROLSF_ONEBYID, Controls[Index].dwControlID, 0, 1, &One), STATUS_SUCCESS);
        ok(One.dwControlID == Controls[Index].dwControlID, "Control %lx, expected %lx\n", One.dwControlID, Controls[Index].dwControlID);
        ok(One.dwControlType == Controls[Index].dwControlType, "Type %lx, expected %lx\n", One.dwControlType, Controls[Index].dwControlType);

        ZeroMemory(&One, sizeof(One));
        ok_ntstatus(LineControls(Device, MIXER_GETLINECONTROLSF_ONEBYTYPE, Line->dwLineID, Controls[Index].dwControlType, 1, &One), STATUS_SUCCESS);
        ok(One.dwControlType == Controls[Index].dwControlType, "Type %lx, expected %lx\n", One.dwControlType, Controls[Index].dwControlType);

        ZeroMemory(Values, sizeof(Values));
        ZeroMemory(Again, sizeof(Again));
        switch (Controls[Index].dwControlType)
        {
            case MIXERCONTROL_CONTROLTYPE_VOLUME:
            case MIXERCONTROL_CONTROLTYPE_MUTE:
                Channels = Controls[Index].dwControlType == MIXERCONTROL_CONTROLTYPE_MUTE ? 1 : min(Line->cChannels, 2);
                ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, MIXER_GETCONTROLDETAILSF_VALUE, Controls[Index].dwControlID, Channels, 0, sizeof(DWORD), Values), STATUS_SUCCESS);
                ok_ntstatus(Details(Device, IOCTL_SETCONTROLDETAILS, MIXER_SETCONTROLDETAILSF_VALUE, Controls[Index].dwControlID, Channels, 0, sizeof(DWORD), Values), STATUS_SUCCESS);
                ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, MIXER_GETCONTROLDETAILSF_VALUE, Controls[Index].dwControlID, Channels, 0, sizeof(DWORD), Again), STATUS_SUCCESS);
                if (Controls[Index].dwControlType == MIXERCONTROL_CONTROLTYPE_MUTE)
                {
                    ok(!Values[0] == !Again[0], "Mute was %lu, is %lu\n", Values[0], Again[0]);
                }
                else
                {
                    ok(Values[Channels] == 0, "Channel %lu was written\n", Channels);
                    *VolumeId = Controls[Index].dwControlID;
                    *VolumeChannels = Channels;
                }
                trace("line %lx control %lx type %lx: %lu %lu, again %lu %lu\n", Line->dwLineID, Controls[Index].dwControlID,
                      Controls[Index].dwControlType, Values[0], Values[1], Again[0], Again[1]);
                break;

            case MIXERCONTROL_CONTROLTYPE_MUX:
                Items = Controls[Index].cMultipleItems;
                if (!Items || Items > ARRAYSIZE(Values) - 1)
                    break;
                ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, MIXER_GETCONTROLDETAILSF_VALUE, Controls[Index].dwControlID, 1, Items, sizeof(DWORD), Values), STATUS_SUCCESS);
                for (Active = 0, Item = 0; Item < Items; Item++)
                    Active += !!Values[Item];
                ok(Active <= 1, "%lu active items\n", Active);
                ok(Values[Items] == 0, "Item %lu was written\n", Items);

                Text = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Items * sizeof(*Text));
                ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, MIXER_GETCONTROLDETAILSF_LISTTEXT, Controls[Index].dwControlID, 1, Items, sizeof(*Text), Text), STATUS_SUCCESS);
                for (Item = 0; Item < Items; Item++)
                {
                    ok(Text[Item].szName[0] != 0, "Item %lu has no name\n", Item);
                    trace("mux %lx item %lu '%ls' %lu\n", Controls[Index].dwControlID, Item, Text[Item].szName, Values[Item]);
                }
                HeapFree(GetProcessHeap(), 0, Text);
                *MuxId = Controls[Index].dwControlID;
                *MuxItems = Items;
                break;
        }
    }
    HeapFree(GetProcessHeap(), 0, Controls);
}

static void CheckMixer(HANDLE Device, DWORD *LineId, DWORD *VolumeId, DWORD *VolumeChannels, DWORD *MuxId, DWORD *MuxItems)
{
    WDMAUD_DEVICE_INFO Info;
    MIXERLINEW Line, Source;
    DWORD Destinations, Index, SourceIndex;

    *LineId = *VolumeId = *MuxId = MAXDWORD;
    *VolumeChannels = *MuxItems = 0;

    InitInfo(&Info, MIXER_DEVICE_TYPE);
    ok_ntstatus(Request(Device, IOCTL_GETCAPABILITIES, &Info), STATUS_SUCCESS);
    Destinations = Info.u.MixCaps.cDestinations;
    ok(Destinations != 0, "No destinations\n");

    for (Index = 0; Index < Destinations && Index < 16; Index++)
    {
        ok_ntstatus(LineInfo(Device, MIXER_GETLINEINFOF_DESTINATION, Index, 0, &Line), STATUS_SUCCESS);
        trace("destination %lu id %lx controls %lu connections %lu '%ls'\n", Index, Line.dwLineID, Line.cControls, Line.cConnections, Line.szName);
        *LineId = Line.dwLineID;
        CheckLine(Device, &Line, VolumeId, VolumeChannels, MuxId, MuxItems);
        for (SourceIndex = 0; SourceIndex < Line.cConnections && SourceIndex < 32; SourceIndex++)
        {
            ok_ntstatus(LineInfo(Device, MIXER_GETLINEINFOF_SOURCE, Index, SourceIndex, &Source), STATUS_SUCCESS);
            CheckLine(Device, &Source, VolumeId, VolumeChannels, MuxId, MuxItems);
        }
    }
}

static NTSTATUS PlayBuffer(HANDLE Device, HANDLE Pin, PVOID Data, ULONG Length)
{
    WDMAUD_DEVICE_INFO Info;

    InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
    Info.Header.Size = sizeof(Info);
    Info.Header.FrameExtent = Length;
    Info.Header.DataUsed = Length;
    Info.Header.Data = Data;
    Info.Header.PresentationTime.Numerator = 1;
    Info.Header.PresentationTime.Denominator = 1;
    Info.hDevice = Pin;
    return Transfer(Device, TRUE, &Info, sizeof(Info));
}

/* Requests as the audio driver of the winmm library sends them */
START_TEST(wellformed)
{
    WDMAUD_DEVICE_INFO Info;
    HANDLE Device, Mixer, Pin, Event;
    DWORD LineId, VolumeId, Channels, MuxId, Items, Value, Index;
    ULONG WaveOut = 0, Mixers = 0;
    WCHAR Path[MAX_PATH];
    PVOID Data;

    Device = OpenWdmaud();
    if (Device == INVALID_HANDLE_VALUE)
    {
        skip("The wdmaud device is not installed\n");
        return;
    }

    InitInfo(&Info, MIXER_DEVICE_TYPE);
    ok_ntstatus(Request(Device, IOCTL_GETNUMDEVS_TYPE, &Info), STATUS_SUCCESS);
    Mixers = Info.DeviceCount;
    InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
    ok_ntstatus(Request(Device, IOCTL_GETNUMDEVS_TYPE, &Info), STATUS_SUCCESS);
    WaveOut = Info.DeviceCount;
    trace("%lu mixers, %lu wave out devices\n", Mixers, WaveOut);

    if (Mixers)
    {
        Event = CreateEventW(NULL, TRUE, FALSE, NULL);
        InitInfo(&Info, MIXER_DEVICE_TYPE);
        Info.u.hNotifyEvent = Event;
        ok_ntstatus(Request(Device, IOCTL_OPEN_WDMAUD, &Info), STATUS_SUCCESS);
        Mixer = Info.hDevice;
        ok(Mixer != NULL, "No mixer handle\n");

        CheckMixer(Device, &LineId, &VolumeId, &Channels, &MuxId, &Items);

        if (VolumeId != MAXDWORD)
        {
            /* the change of a control is reported through the event */
            ok(WaitForSingleObject(Event, 0) == WAIT_OBJECT_0, "The event is not set\n");
            InitInfo(&Info, MIXER_DEVICE_TYPE);
            Info.hDevice = Mixer;
            ok_ntstatus(Request(Device, IOCTL_GET_MIXER_EVENT, &Info), STATUS_SUCCESS);
            ok(Info.u.MixerEvent.hMixer == Mixer, "Wrong mixer\n");
            ok(Info.u.MixerEvent.NotificationType == MM_MIXM_CONTROL_CHANGE ||
               Info.u.MixerEvent.NotificationType == MM_MIXM_LINE_CHANGE, "Type %lx\n", Info.u.MixerEvent.NotificationType);

            for (Index = 0; Index < 1000; Index++)
            {
                InitInfo(&Info, MIXER_DEVICE_TYPE);
                Info.hDevice = Mixer;
                if (!NT_SUCCESS(Request(Device, IOCTL_GET_MIXER_EVENT, &Info)))
                    break;
            }
            ok(Index < 1000, "The event list does not end\n");
        }

        ok_ntstatus(ClosePin(Device, Mixer, MIXER_DEVICE_TYPE), STATUS_SUCCESS);
        CloseHandle(Event);

        /* without an event, and left open for the close of the file */
        InitInfo(&Info, MIXER_DEVICE_TYPE);
        ok_ntstatus(Request(Device, IOCTL_OPEN_WDMAUD, &Info), STATUS_SUCCESS);
        if (VolumeId != MAXDWORD)
        {
            Value = 0;
            ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, MIXER_GETCONTROLDETAILSF_VALUE, VolumeId, 1, 0, sizeof(Value), &Value), STATUS_SUCCESS);
        }
    }
    else
    {
        skip("No mixer\n");
    }

    if (WaveOut)
    {
        InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
        ok_ntstatus(Request(Device, IOCTL_GETCAPABILITIES, &Info), STATUS_SUCCESS);
        ok(Info.u.WaveOutCaps.dwFormats != 0, "No formats\n");

        InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
        ok_ntstatus(Request(Device, IOCTL_QUERYDEVICEINTERFACESTRING, &Info), STATUS_SUCCESS);
        ok(Info.u.Interface.DeviceInterfaceStringSize > sizeof(WCHAR), "Size %lu\n", Info.u.Interface.DeviceInterfaceStringSize);
        if (Info.u.Interface.DeviceInterfaceStringSize <= sizeof(Path))
        {
            ZeroMemory(Path, sizeof(Path));
            Info.u.Interface.DeviceInterfaceString = Path;
            ok_ntstatus(Request(Device, IOCTL_QUERYDEVICEINTERFACESTRING, &Info), STATUS_SUCCESS);
            ok(Path[0] == L'\\', "Path '%ls'\n", Path);
        }

        ok_ntstatus(OpenWaveOut(Device, &Pin), STATUS_SUCCESS);
        if (Pin)
        {
            InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
            Info.hDevice = Pin;
            trace("frame size %08lx\n", Request(Device, IOCTL_GETFRAMESIZE, &Info));

            ok_ntstatus(SetState(Device, Pin, KSSTATE_ACQUIRE), STATUS_SUCCESS);
            ok_ntstatus(SetState(Device, Pin, KSSTATE_PAUSE), STATUS_SUCCESS);
            ok_ntstatus(SetState(Device, Pin, KSSTATE_RUN), STATUS_SUCCESS);

            Data = VirtualAlloc(NULL, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            for (Index = 0; Index < 4; Index++)
                ok_ntstatus(PlayBuffer(Device, Pin, Data, 17640), STATUS_SUCCESS);

            InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
            Info.hDevice = Pin;
            ok_ntstatus(Request(Device, IOCTL_GETPOS, &Info), STATUS_SUCCESS);

            ok_ntstatus(SetState(Device, Pin, KSSTATE_PAUSE), STATUS_SUCCESS);
            ok_ntstatus(SetState(Device, Pin, KSSTATE_ACQUIRE), STATUS_SUCCESS);
            ok_ntstatus(SetState(Device, Pin, KSSTATE_STOP), STATUS_SUCCESS);
            ok_ntstatus(ClosePin(Device, Pin, WAVE_OUT_DEVICE_TYPE), STATUS_SUCCESS);
            VirtualFree(Data, 0, MEM_RELEASE);
        }

        /* left open for the close of the file */
        ok_ntstatus(OpenWaveOut(Device, &Pin), STATUS_SUCCESS);
    }
    else
    {
        skip("No wave out device\n");
    }

    CloseHandle(Device);

    /* everything can be opened again */
    Device = OpenWdmaud();
    ok(Device != INVALID_HANDLE_VALUE, "The second open failed\n");
    if (Device != INVALID_HANDLE_VALUE)
    {
        if (WaveOut)
            ok_ntstatus(OpenWaveOut(Device, &Pin), STATUS_SUCCESS);
        CloseHandle(Device);
    }
}

/* Requests which the driver refuses with an error */
START_TEST(refused)
{
    union
    {
        WDMAUD_DEVICE_INFO Info;
        UCHAR Bytes[sizeof(WDMAUD_DEVICE_INFO) + 16];
    } u;
    WDMAUD_DEVICE_INFO Info;
    HANDLE Device, Second, Pin, Event;
    DWORD LineId, VolumeId, Channels, MuxId, Items, Value;
    ULONG_PTR Information;
    PDWORD ReadOnly;
    PVOID Reserved;
    ULONG Index;

    Device = OpenWdmaud();
    if (Device == INVALID_HANDLE_VALUE)
    {
        skip("The wdmaud device is not installed\n");
        return;
    }

    Reserved = VirtualAlloc(NULL, 65536, MEM_RESERVE, PAGE_NOACCESS);
    ReadOnly = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READONLY);
    Event = CreateEventW(NULL, TRUE, FALSE, NULL);

    /* the answer is never longer than the output buffer */
    ZeroMemory(&u, sizeof(u));
    u.Info.DeviceType = MIXER_DEVICE_TYPE;
    ok_ntstatus(RequestEx(Device, IOCTL_GETNUMDEVS_TYPE, &u, sizeof(WDMAUD_DEVICE_INFO), 4, &Information), STATUS_SUCCESS);
    ok(Information <= 4, "Information %lu\n", (ULONG)Information);
    ok(u.Info.DeviceCount == 0, "Written behind the output buffer\n");

    /* a request needs a whole structure */
    InitInfo(&Info, MIXER_DEVICE_TYPE);
    ok_ntstatus(RequestEx(Device, IOCTL_GETNUMDEVS_TYPE, &Info, sizeof(Info) - 1, sizeof(Info), NULL), STATUS_INVALID_PARAMETER);

    /* mixer arrays */
    CheckMixer(Device, &LineId, &VolumeId, &Channels, &MuxId, &Items);

    if (LineId != MAXDWORD)
    {
        ok_ntstatus(LineControls(Device, MIXER_GETLINECONTROLSF_ALL, LineId, 0, MAXDWORD, (LPMIXERCONTROLW)ReadOnly),STATUS_UNSUCCESSFUL);
        ok_ntstatus(LineControls(Device, MIXER_GETLINECONTROLSF_ALL, LineId, 0, 0x20000000, (LPMIXERCONTROLW)ReadOnly),STATUS_UNSUCCESSFUL);
    }

    if (VolumeId != MAXDWORD)
    {
        ok_ntstatus(LineControls(Device, MIXER_GETLINECONTROLSF_ONEBYID, VolumeId, 0, 1, NULL), STATUS_UNSUCCESSFUL);
        ok_ntstatus(LineControls(Device, MIXER_GETLINECONTROLSF_ONEBYID, VolumeId, 0, 1, Reserved), STATUS_ACCESS_VIOLATION);
        ok_ntstatus(LineControls(Device, MIXER_GETLINECONTROLSF_ONEBYID, VolumeId, 0, 1, (LPMIXERCONTROLW)ReadOnly), STATUS_ACCESS_VIOLATION);

        ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, 0, VolumeId, Channels, 0, sizeof(DWORD), NULL), STATUS_UNSUCCESSFUL);
        ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, 0, VolumeId, Channels, 0, sizeof(DWORD), Reserved), STATUS_ACCESS_VIOLATION);
        ok_ntstatus(Details(Device, IOCTL_SETCONTROLDETAILS, 0, VolumeId, Channels, 0, sizeof(DWORD), Reserved), STATUS_ACCESS_VIOLATION);
        ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, 0, VolumeId, Channels, 0, sizeof(DWORD), ReadOnly), STATUS_ACCESS_VIOLATION);
        ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, 0, VolumeId, MAXDWORD, 0, sizeof(DWORD), ReadOnly), STATUS_UNSUCCESSFUL);
        ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, 0, VolumeId, 0x40000001, 0, sizeof(DWORD), ReadOnly), STATUS_UNSUCCESSFUL);
        Value = 0;
        ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, 0, VolumeId, 1, 0, 1, &Value), STATUS_UNSUCCESSFUL);
        ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, 0, MAXDWORD, 1, 0, sizeof(DWORD), &Value), STATUS_UNSUCCESSFUL);
    }

    if (MuxId != MAXDWORD)
    {
        ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, MIXER_GETCONTROLDETAILSF_LISTTEXT, MuxId, 1, Items,
                            sizeof(MIXERCONTROLDETAILS_LISTTEXTW), ReadOnly), STATUS_ACCESS_VIOLATION);
        ok_ntstatus(Details(Device, IOCTL_GETCONTROLDETAILS, MIXER_GETCONTROLDETAILSF_VALUE, MuxId, 1, Items + 1, sizeof(DWORD), ReadOnly), STATUS_UNSUCCESSFUL);
        ok_ntstatus(Details(Device, IOCTL_SETCONTROLDETAILS, MIXER_SETCONTROLDETAILSF_CUSTOM, MuxId, 1, Items, sizeof(DWORD), ReadOnly), STATUS_UNSUCCESSFUL);
    }

    /* an event which is not a handle */
    InitInfo(&Info, MIXER_DEVICE_TYPE);
    Info.u.hNotifyEvent = (HANDLE)(ULONG_PTR)0x7FF0;
    ok_ntstatus(Request(Device, IOCTL_OPEN_WDMAUD, &Info), STATUS_INVALID_HANDLE);

    /* a handle which is not an event */
    Second = CreateSemaphoreW(NULL, 0, 1, NULL);
    InitInfo(&Info, MIXER_DEVICE_TYPE);
    Info.u.hNotifyEvent = Second;
    ok_ntstatus(Request(Device, IOCTL_OPEN_WDMAUD, &Info), STATUS_OBJECT_TYPE_MISMATCH);
    CloseHandle(Second);

    /* a mixer which does not exist, with and without an event */
    for (Index = 0; Index < 2; Index++)
    {
        InitInfo(&Info, MIXER_DEVICE_TYPE);
        Info.DeviceIndex = 1000;
        Info.u.hNotifyEvent = Index ? Event : NULL;
        ok_ntstatus(Request(Device, IOCTL_OPEN_WDMAUD, &Info), STATUS_UNSUCCESSFUL);
    }

    /* format bytes behind the input buffer */
    InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
    Info.u.WaveFormatEx.wFormatTag = WAVE_FORMAT_ADPCM;
    Info.u.WaveFormatEx.nChannels = 2;
    Info.u.WaveFormatEx.nSamplesPerSec = 44100;
    Info.u.WaveFormatEx.cbSize = 0xFFFF;
    ok_ntstatus(Request(Device, IOCTL_OPEN_WDMAUD, &Info), STATUS_INVALID_PARAMETER);

    /* reads and writes without a complete structure */
    ZeroMemory(&Info, sizeof(Info));
    ok_ntstatus(Transfer(Device, TRUE, &Info, 0), STATUS_INVALID_PARAMETER);
    ok_ntstatus(Transfer(Device, FALSE, &Info, 0), STATUS_INVALID_PARAMETER);
    ok_ntstatus(Transfer(Device, TRUE, &Info, sizeof(KSSTREAM_HEADER)), STATUS_INVALID_PARAMETER);
    ok_ntstatus(Transfer(Device, FALSE, &Info, sizeof(KSSTREAM_HEADER)), STATUS_INVALID_PARAMETER);

    /* only pins of this file object are accepted: an event, no handle, and a pin of another file object */
    Second = OpenWdmaud();
    ok(Second != INVALID_HANDLE_VALUE, "The second open failed\n");
    if (OpenWaveOut(Second, &Pin) == STATUS_SUCCESS)
    {
        HANDLE Values[3];

        Values[0] = Event;
        Values[1] = NULL;
        Values[2] = Pin;
        for (Index = 0; Index < ARRAYSIZE(Values); Index++)
        {
            ok_ntstatus(SetState(Device, Values[Index], KSSTATE_STOP), STATUS_UNSUCCESSFUL);
            ok_ntstatus(ClosePin(Device, Values[Index], WAVE_OUT_DEVICE_TYPE), STATUS_INVALID_PARAMETER);
            ok_ntstatus(PlayBuffer(Device, Values[Index], &Value, sizeof(Value)), STATUS_INVALID_HANDLE);

            InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
            Info.hDevice = Values[Index];
            ok_ntstatus(Request(Device, IOCTL_GETFRAMESIZE, &Info), STATUS_INVALID_HANDLE);
            ok_ntstatus(Request(Device, IOCTL_GETPOS, &Info), STATUS_UNSUCCESSFUL);
            Info.u.ResetStream = KSRESET_BEGIN;
            ok_ntstatus(Request(Device, IOCTL_RESET_STREAM, &Info), STATUS_UNSUCCESSFUL);
        }

        /* the pin still belongs to the other file object */
        ok_ntstatus(SetState(Second, Pin, KSSTATE_ACQUIRE), STATUS_SUCCESS);

        /* a buffer without data, and a read from a render pin */
        ok_ntstatus(PlayBuffer(Second, Pin, NULL, 0), STATUS_INVALID_PARAMETER);
        InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
        Info.Header.Size = sizeof(Info);
        Info.Header.FrameExtent = sizeof(Value);
        Info.Header.Data = &Value;
        Info.hDevice = Pin;
        ok_ntstatus(Transfer(Second, FALSE, &Info, sizeof(Info)), STATUS_INVALID_HANDLE);

        /* the data is not mapped */
        ok_ntstatus(PlayBuffer(Second, Pin, Reserved, 4096), STATUS_ACCESS_VIOLATION);

        InitInfo(&Info, WAVE_OUT_DEVICE_TYPE);
        Info.hDevice = Pin;
        Info.u.ResetStream = (KSRESET)77;
        ok_ntstatus(Request(Second, IOCTL_RESET_STREAM, &Info), STATUS_INVALID_PARAMETER);

        ok_ntstatus(SetState(Second, Pin, KSSTATE_STOP), STATUS_SUCCESS);
        ok_ntstatus(ClosePin(Second, Pin, WAVE_OUT_DEVICE_TYPE), STATUS_SUCCESS);

        /* a closed pin is unknown */
        ok_ntstatus(SetState(Second, Pin, KSSTATE_ACQUIRE), STATUS_UNSUCCESSFUL);
        ok_ntstatus(ClosePin(Second, Pin, WAVE_OUT_DEVICE_TYPE), STATUS_INVALID_PARAMETER);
    }
    else
    {
        skip("No wave out pin\n");
    }

    CloseHandle(Second);
    CloseHandle(Device);
    CloseHandle(Event);
    VirtualFree(ReadOnly, 0, MEM_RELEASE);
    VirtualFree(Reserved, 0, MEM_RELEASE);
}
