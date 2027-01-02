/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the requests of kernel streaming filters and pins
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static const GUID AudioCategory = {STATIC_KSCATEGORY_AUDIO};
static const GUID SysaudioCategory = {0xA7C7A5B1L, 0x5AF3, 0x11D1, {0x9C, 0xED, 0x00, 0xA0, 0x24, 0xBF, 0x04, 0x07}};
static const GUID PinSet = {STATIC_KSPROPSETID_Pin};
static const GUID TopologySet = {STATIC_KSPROPSETID_Topology};
static const GUID ConnectionSet = {STATIC_KSPROPSETID_Connection};
static const GUID AudioSet = {STATIC_KSPROPSETID_Audio};
static const GUID SysaudioSet = {STATIC_KSPROPSETID_Sysaudio};
static const GUID StandardInterfaces = {STATIC_KSINTERFACESETID_Standard};
static const GUID StandardMediums = {STATIC_KSMEDIUMSETID_Standard};
static const GUID TypeAudio = {STATIC_KSDATAFORMAT_TYPE_AUDIO};
static const GUID SubtypePcm = {STATIC_KSDATAFORMAT_SUBTYPE_PCM};
static const GUID SpecifierWave = {STATIC_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX};

typedef struct
{
    KSPIN_CONNECT Connect;
    KSDATAFORMAT_WAVEFORMATEX Format;
} PIN_REQUEST;

typedef struct
{
    KSP_PIN Pin;
    KSMULTIPLE_ITEM Item;
    KSDATARANGE_AUDIO Range;
} INTERSECTION_REQUEST;

static HANDLE OpenInterface(const GUID *Category, DWORD Index)
{
    struct
    {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W Data;
        WCHAR Path[MAX_PATH];
    } Detail;
    SP_DEVICE_INTERFACE_DATA Interface;
    HANDLE Device = NULL;
    HDEVINFO Set;

    Set = SetupDiGetClassDevsW(Category, NULL, NULL, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    if (Set == INVALID_HANDLE_VALUE)
        return NULL;

    Interface.cbSize = sizeof(Interface);
    Detail.Data.cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
    if (SetupDiEnumDeviceInterfaces(Set, NULL, Category, Index, &Interface) &&
        SetupDiGetDeviceInterfaceDetailW(Set, &Interface, &Detail.Data, sizeof(Detail), NULL, NULL))
    {
        Device = CreateFileW(Detail.Data.DevicePath, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                             OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    }
    SetupDiDestroyDeviceInfoList(Set);
    return Device;
}

static NTSTATUS Request(HANDLE Device, ULONG Code, PVOID In, ULONG InLength, PVOID Out, ULONG OutLength, ULONG *Returned)
{
    HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    IO_STATUS_BLOCK Iosb, CancelIosb;
    NTSTATUS Status;

    Iosb.Status = STATUS_PENDING;
    Iosb.Information = 0;
    Status = NtDeviceIoControlFile(Device, Event, NULL, NULL, &Iosb, Code, In, InLength, Out, OutLength);
    if (Status == STATUS_PENDING)
    {
        if (WaitForSingleObject(Event, 10000) != WAIT_OBJECT_0)
        {
            NtCancelIoFile(Device, &CancelIosb);
            WaitForSingleObject(Event, INFINITE);
            Iosb.Status = STATUS_IO_TIMEOUT;
        }
        Status = Iosb.Status;
    }
    if (Returned)
        *Returned = (ULONG)Iosb.Information;
    CloseHandle(Event);
    return Status;
}

static NTSTATUS Property(HANDLE Device, const GUID *Set, ULONG Id, ULONG Flags, PVOID Out, ULONG OutLength, ULONG *Returned)
{
    KSPROPERTY In;

    In.Set = *Set;
    In.Id = Id;
    In.Flags = Flags;
    return Request(Device, IOCTL_KS_PROPERTY, &In, sizeof(In), Out, OutLength, Returned);
}

static NTSTATUS PinProperty(HANDLE Device, const GUID *Set, ULONG Id, ULONG PinId, PVOID Out, ULONG OutLength, ULONG *Returned)
{
    KSP_PIN In;

    ZeroMemory(&In, sizeof(In));
    In.Property.Set = *Set;
    In.Property.Id = Id;
    In.Property.Flags = KSPROPERTY_TYPE_GET;
    In.PinId = PinId;
    return Request(Device, IOCTL_KS_PROPERTY, &In, sizeof(In), Out, OutLength, Returned);
}

static void InitFormat(PKSDATAFORMAT_WAVEFORMATEX Format, ULONG Rate)
{
    ZeroMemory(Format, sizeof(*Format));
    Format->DataFormat.FormatSize = sizeof(*Format);
    Format->DataFormat.SampleSize = 4;
    Format->DataFormat.MajorFormat = TypeAudio;
    Format->DataFormat.SubFormat = SubtypePcm;
    Format->DataFormat.Specifier = SpecifierWave;
    Format->WaveFormatEx.wFormatTag = WAVE_FORMAT_PCM;
    Format->WaveFormatEx.nChannels = 2;
    Format->WaveFormatEx.nSamplesPerSec = Rate;
    Format->WaveFormatEx.wBitsPerSample = 16;
    Format->WaveFormatEx.nBlockAlign = 4;
    Format->WaveFormatEx.nAvgBytesPerSec = Rate * 4;
}

static void InitPinRequest(PIN_REQUEST *PinRequest, ULONG PinId)
{
    ZeroMemory(PinRequest, sizeof(*PinRequest));
    PinRequest->Connect.Interface.Set = StandardInterfaces;
    PinRequest->Connect.Interface.Id = KSINTERFACE_STANDARD_STREAMING;
    PinRequest->Connect.Medium.Set = StandardMediums;
    PinRequest->Connect.Medium.Id = KSMEDIUM_TYPE_ANYINSTANCE;
    PinRequest->Connect.PinId = PinId;
    PinRequest->Connect.Priority.PriorityClass = KSPRIORITY_NORMAL;
    PinRequest->Connect.Priority.PrioritySubClass = 1;
    InitFormat(&PinRequest->Format, 44100);
}

/* The request is the name of the pin object: the class, a backslash and the bytes of the request */
static NTSTATUS CreatePin(HANDLE Filter, const PIN_REQUEST *PinRequest, ULONG Length, HANDLE *Pin)
{
    static const WCHAR Class[] = L"{146F1A80-4791-11D0-A5D6-28DB04C10000}\\";
    UCHAR Buffer[sizeof(Class) + sizeof(PIN_REQUEST)];
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name;
    IO_STATUS_BLOCK Iosb;

    CopyMemory(Buffer, Class, sizeof(Class) - sizeof(WCHAR));
    CopyMemory(Buffer + sizeof(Class) - sizeof(WCHAR), PinRequest, Length);
    Name.Buffer = (PWSTR)Buffer;
    Name.Length = Name.MaximumLength = (USHORT)(sizeof(Class) - sizeof(WCHAR) + Length);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, Filter, NULL);
    *Pin = NULL;
    return NtCreateFile(Pin, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &ObjectAttributes, &Iosb, NULL,
                        FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN, 0, NULL, 0);
}

static void InitIntersection(INTERSECTION_REQUEST *In, ULONG PinId)
{
    ZeroMemory(In, sizeof(*In));
    In->Pin.Property.Set = PinSet;
    In->Pin.Property.Id = KSPROPERTY_PIN_DATAINTERSECTION;
    In->Pin.Property.Flags = KSPROPERTY_TYPE_GET;
    In->Pin.PinId = PinId;
    In->Item.Size = sizeof(In->Item) + sizeof(In->Range);
    In->Item.Count = 1;
    In->Range.DataRange.FormatSize = sizeof(In->Range);
    In->Range.DataRange.MajorFormat = TypeAudio;
    In->Range.DataRange.SubFormat = SubtypePcm;
    In->Range.DataRange.Specifier = SpecifierWave;
    In->Range.MaximumChannels = 2;
    In->Range.MinimumBitsPerSample = 16;
    In->Range.MaximumBitsPerSample = 16;
    In->Range.MinimumSampleFrequency = 44100;
    In->Range.MaximumSampleFrequency = 44100;
}

/* The filter which has a pin that takes audio data from a program, or gives it */
static HANDLE OpenStreamFilter(KSPIN_DATAFLOW Wanted, ULONG *PinId)
{
    KSPIN_COMMUNICATION Communication;
    KSPIN_DATAFLOW DataFlow;
    KSPIN_CINSTANCES Instances;
    ULONG Index, Pin, Pins;
    HANDLE Filter;

    for (Index = 0; (Filter = OpenInterface(&AudioCategory, Index)) != NULL; Index++)
    {
        if (Filter == INVALID_HANDLE_VALUE)
            continue;

        Pins = 0;
        Property(Filter, &PinSet, KSPROPERTY_PIN_CTYPES, KSPROPERTY_TYPE_GET, &Pins, sizeof(Pins), NULL);
        for (Pin = 0; Pin < Pins; Pin++)
        {
            if (PinProperty(Filter, &PinSet, KSPROPERTY_PIN_COMMUNICATION, Pin, &Communication, sizeof(Communication), NULL) == STATUS_SUCCESS &&
                PinProperty(Filter, &PinSet, KSPROPERTY_PIN_DATAFLOW, Pin, &DataFlow, sizeof(DataFlow), NULL) == STATUS_SUCCESS &&
                PinProperty(Filter, &PinSet, KSPROPERTY_PIN_CINSTANCES, Pin, &Instances, sizeof(Instances), NULL) == STATUS_SUCCESS &&
                (Communication == KSPIN_COMMUNICATION_SINK || Communication == KSPIN_COMMUNICATION_BOTH) &&
                DataFlow == Wanted && Instances.PossibleCount != 0)
            {
                *PinId = Pin;
                return Filter;
            }
        }
        CloseHandle(Filter);
    }
    return NULL;
}

static HANDLE OpenRenderFilter(ULONG *PinId)
{
    return OpenStreamFilter(KSPIN_DATAFLOW_IN, PinId);
}

static NTSTATUS SetState(HANDLE Pin, KSSTATE State)
{
    return Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_STATE, KSPROPERTY_TYPE_SET, &State, sizeof(State), NULL);
}

static void InitHeader(PKSSTREAM_HEADER Header, PVOID Data, ULONG Length)
{
    ZeroMemory(Header, sizeof(*Header));
    Header->Size = sizeof(*Header);
    Header->PresentationTime.Numerator = 1;
    Header->PresentationTime.Denominator = 1;
    Header->Data = Data;
    Header->FrameExtent = Length;
    Header->DataUsed = Length;
}

#define NO_PIN MAXULONG

/* A list of a filter or of one of its pins: every form of the query names the size of the whole list */
static void CheckList(HANDLE Filter, const GUID *Set, ULONG Id, ULONG PinId, ULONG ItemSize)
{
    KSP_PIN In;
    ULONG InLength, Returned, Needed = 0, Size = 0;
    KSMULTIPLE_ITEM Header;
    PKSMULTIPLE_ITEM Item;
    NTSTATUS Status;

    ZeroMemory(&In, sizeof(In));
    In.Property.Set = *Set;
    In.Property.Id = Id;
    In.Property.Flags = KSPROPERTY_TYPE_GET;
    In.PinId = PinId;
    InLength = PinId == NO_PIN ? sizeof(KSPROPERTY) : sizeof(KSP_PIN);

    Status = Request(Filter, IOCTL_KS_PROPERTY, &In, InLength, NULL, 0, &Needed);
    ok(Status == STATUS_BUFFER_OVERFLOW, "List %lu of pin %lx: status %lx\n", Id, PinId, Status);
    if (Status != STATUS_BUFFER_OVERFLOW || Needed < sizeof(Header))
        return;

    ok_ntstatus(Request(Filter, IOCTL_KS_PROPERTY, &In, InLength, &Size, sizeof(Size), &Returned), STATUS_SUCCESS);
    ok(Size == Needed && Returned == sizeof(Size), "List %lu: size %lu of %lu, %lu bytes\n", Id, Size, Needed, Returned);

    ZeroMemory(&Header, sizeof(Header));
    ok_ntstatus(Request(Filter, IOCTL_KS_PROPERTY, &In, InLength, &Header, sizeof(Header), &Returned), STATUS_SUCCESS);
    ok(Header.Size == Needed && Returned == sizeof(Header), "List %lu: size %lu of %lu, %lu bytes\n", Id, Header.Size, Needed, Returned);
    ok(Needed == sizeof(Header) + Header.Count * ItemSize, "List %lu: %lu items in %lu bytes\n", Id, Header.Count, Needed);

    Item = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Needed);
    ok_ntstatus(Request(Filter, IOCTL_KS_PROPERTY, &In, InLength, Item, Needed, &Returned), STATUS_SUCCESS);
    ok(Item->Size == Needed && Returned == Needed, "List %lu: size %lu of %lu, %lu bytes\n", Id, Item->Size, Needed, Returned);
    ok(Item->Count == Header.Count, "List %lu: %lu and %lu items\n", Id, Item->Count, Header.Count);
    HeapFree(GetProcessHeap(), 0, Item);
}

static void CheckFilter(HANDLE Filter, ULONG FilterIndex)
{
    ULONG Pins = 0, Pin, Returned, Index, Offset;
    INTERSECTION_REQUEST Intersection;
    KSDATAFORMAT_WAVEFORMATEX Format;
    PKSMULTIPLE_ITEM Item;
    PKSDATARANGE Range;
    NTSTATUS Status;

    ok_ntstatus(Property(Filter, &PinSet, KSPROPERTY_PIN_CTYPES, KSPROPERTY_TYPE_GET, &Pins, sizeof(Pins), &Returned), STATUS_SUCCESS);
    ok(Pins != 0, "Filter %lu has no pin\n", FilterIndex);

    Status = Property(Filter, &TopologySet, KSPROPERTY_TOPOLOGY_NODES, KSPROPERTY_TYPE_GET, NULL, 0, &Returned);
    trace("filter %lu: %lu pins, nodes %lx %lu\n", FilterIndex, Pins, Status, Returned);

    CheckList(Filter, &TopologySet, KSPROPERTY_TOPOLOGY_CATEGORIES, NO_PIN, sizeof(GUID));
    CheckList(Filter, &TopologySet, KSPROPERTY_TOPOLOGY_NODES, NO_PIN, sizeof(GUID));
    CheckList(Filter, &TopologySet, KSPROPERTY_TOPOLOGY_CONNECTIONS, NO_PIN, sizeof(KSTOPOLOGY_CONNECTION));
    for (Pin = 0; Pin < Pins && Pin < 32; Pin++)
    {
        CheckList(Filter, &PinSet, KSPROPERTY_PIN_INTERFACES, Pin, sizeof(KSPIN_INTERFACE));
        CheckList(Filter, &PinSet, KSPROPERTY_PIN_MEDIUMS, Pin, sizeof(KSPIN_MEDIUM));
    }

    for (Pin = 0; Pin < Pins && Pin < 32; Pin++)
    {
        Returned = 0;
        Status = PinProperty(Filter, &PinSet, KSPROPERTY_PIN_DATARANGES, Pin, NULL, 0, &Returned);
        trace("filter %lu pin %lu: ranges %lx %lu\n", FilterIndex, Pin, Status, Returned);
        ok(Returned >= sizeof(KSMULTIPLE_ITEM), "Size %lu\n", Returned);
        if (Returned < sizeof(KSMULTIPLE_ITEM))
            continue;

        Item = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Returned);
        ok_ntstatus(PinProperty(Filter, &PinSet, KSPROPERTY_PIN_DATARANGES, Pin, Item, Returned, &Returned), STATUS_SUCCESS);
        ok(Item->Size == Returned, "Size %lu, returned %lu\n", Item->Size, Returned);
        for (Index = 0, Offset = sizeof(*Item); Index < Item->Count && Offset + sizeof(*Range) <= Returned; Index++)
        {
            Range = (PKSDATARANGE)((PUCHAR)Item + Offset);
            ok(Range->FormatSize >= sizeof(*Range) && Offset + Range->FormatSize <= Returned, "Range of %lu bytes\n", Range->FormatSize);
            Offset += (Range->FormatSize + 7) & ~7;
        }
        ok(Index == Item->Count, "%lu ranges of %lu\n", Index, Item->Count);
        HeapFree(GetProcessHeap(), 0, Item);

        InitIntersection(&Intersection, Pin);
        ZeroMemory(&Format, sizeof(Format));
        Returned = 0;
        Status = Request(Filter, IOCTL_KS_PROPERTY, &Intersection, sizeof(Intersection), &Format, sizeof(Format), &Returned);
        trace("filter %lu pin %lu: intersection %lx %lu, %u channels %lu Hz %u bits\n", FilterIndex, Pin, Status, Returned,
              Format.WaveFormatEx.nChannels, Format.WaveFormatEx.nSamplesPerSec, Format.WaveFormatEx.wBitsPerSample);
    }
}

START_TEST(wellformed)
{
    KSDATAFORMAT_WAVEFORMATEX Format, Current;
    KSAUDIO_POSITION Position;
    KSSTREAM_HEADER Header;
    PIN_REQUEST PinRequest;
    HANDLE Filter, Pin;
    ULONG Index, PinId, Returned, Count;
    KSSTATE State;
    NTSTATUS Status;
    PVOID Data;

    for (Index = 0; (Filter = OpenInterface(&AudioCategory, Index)) != NULL; Index++)
    {
        ok(Filter != INVALID_HANDLE_VALUE, "Filter %lu does not open\n", Index);
        if (Filter == INVALID_HANDLE_VALUE)
            continue;
        CheckFilter(Filter, Index);
        CloseHandle(Filter);
    }

    Filter = OpenRenderFilter(&PinId);
    if (!Filter)
    {
        skip("No filter with a render pin\n");
        return;
    }

    InitPinRequest(&PinRequest, PinId);
    Status = CreatePin(Filter, &PinRequest, sizeof(PinRequest), &Pin);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        State = 77;
        ok_ntstatus(Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_STATE, KSPROPERTY_TYPE_GET, &State, sizeof(State), &Returned), STATUS_SUCCESS);
        ok(State == KSSTATE_STOP && Returned == sizeof(State), "State %u, %lu bytes\n", State, Returned);

        ZeroMemory(&Current, sizeof(Current));
        ok_ntstatus(Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_GET, &Current, sizeof(Current), &Returned), STATUS_SUCCESS);
        ok(Current.DataFormat.FormatSize == Returned, "Size %lu, %lu bytes\n", Current.DataFormat.FormatSize, Returned);
        ok(Current.WaveFormatEx.nSamplesPerSec == 44100, "%lu Hz\n", Current.WaveFormatEx.nSamplesPerSec);

        /* a property the pin does not have: an unknown set, an unknown number of a known set */
        Status = Property(Pin, &TypeAudio, 0, KSPROPERTY_TYPE_GET, &State, sizeof(State), NULL);
        ok(!NT_SUCCESS(Status), "Status %lx\n", Status);
        Status = Property(Pin, &ConnectionSet, 1000, KSPROPERTY_TYPE_GET, &State, sizeof(State), NULL);
        ok(!NT_SUCCESS(Status), "Status %lx\n", Status);
        Status = Property(Pin, &TypeAudio, 0, KSPROPERTY_TYPE_SET, &State, sizeof(State), NULL);
        ok(!NT_SUCCESS(Status), "Status %lx\n", Status);

        /* the current format and another one */
        InitFormat(&Format, 44100);
        ok_ntstatus(Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_SET, &Format, sizeof(Format), NULL), STATUS_SUCCESS);
        InitFormat(&Format, 48000);
        Status = Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_SET, &Format, sizeof(Format), NULL);
        ZeroMemory(&Current, sizeof(Current));
        Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_GET, &Current, sizeof(Current), NULL);
        trace("48000 Hz: %lx, now %lu Hz\n", Status, Current.WaveFormatEx.nSamplesPerSec);

        ok_ntstatus(SetState(Pin, KSSTATE_ACQUIRE), STATUS_SUCCESS);
        ok_ntstatus(SetState(Pin, KSSTATE_PAUSE), STATUS_SUCCESS);
        ok_ntstatus(SetState(Pin, KSSTATE_RUN), STATUS_SUCCESS);

        /* silence */
        Data = VirtualAlloc(NULL, 0x4000, MEM_COMMIT, PAGE_READWRITE);
        for (Index = 0; Index < 3; Index++)
        {
            InitHeader(&Header, Data, 0x4000);
            ok_ntstatus(Request(Pin, IOCTL_KS_WRITE_STREAM, NULL, 0, &Header, sizeof(Header), NULL), STATUS_SUCCESS);
        }
        VirtualFree(Data, 0, MEM_RELEASE);

        ZeroMemory(&Position, sizeof(Position));
        ok_ntstatus(Property(Pin, &AudioSet, KSPROPERTY_AUDIO_POSITION, KSPROPERTY_TYPE_GET, &Position, sizeof(Position), &Returned), STATUS_SUCCESS);
        ok(Position.PlayOffset != 0, "Nothing was played\n");

        ok_ntstatus(SetState(Pin, KSSTATE_PAUSE), STATUS_SUCCESS);
        ok_ntstatus(SetState(Pin, KSSTATE_STOP), STATUS_SUCCESS);
        NtClose(Pin);
    }
    CloseHandle(Filter);

    /* the virtual devices */
    Filter = OpenInterface(&SysaudioCategory, 0);
    if (!Filter || Filter == INVALID_HANDLE_VALUE)
    {
        skip("No sysaudio device\n");
        return;
    }
    Count = 0;
    ok_ntstatus(Property(Filter, &SysaudioSet, KSPROPERTY_SYSAUDIO_DEVICE_COUNT, KSPROPERTY_TYPE_GET, &Count, sizeof(Count), &Returned), STATUS_SUCCESS);
    trace("%lu virtual devices\n", Count);
    for (Index = 0; Index < Count; Index++)
    {
        WCHAR Name[MAX_PATH];
        KSP_PIN Pins;

        Status = PinProperty(Filter, &SysaudioSet, KSPROPERTY_SYSAUDIO_DEVICE_INTERFACE_NAME, Index, NULL, 0, NULL);
        ok_ntstatus(Status, STATUS_BUFFER_TOO_SMALL);
        ZeroMemory(Name, sizeof(Name));
        ok_ntstatus(PinProperty(Filter, &SysaudioSet, KSPROPERTY_SYSAUDIO_DEVICE_INTERFACE_NAME, Index, Name, sizeof(Name), &Returned), STATUS_SUCCESS);
        ok((wcslen(Name) + 1) * sizeof(WCHAR) == Returned, "%lu bytes, '%ls'\n", Returned, Name);

        /* the pins of the selected device */
        ok_ntstatus(Property(Filter, &SysaudioSet, KSPROPERTY_SYSAUDIO_DEVICE_INSTANCE, KSPROPERTY_TYPE_SET, &Index, sizeof(Index), NULL), STATUS_SUCCESS);
        PinId = 0;
        ZeroMemory(&Pins, sizeof(Pins));
        Pins.Property.Set = PinSet;
        Pins.Property.Id = KSPROPERTY_PIN_CTYPES;
        Pins.Property.Flags = KSPROPERTY_TYPE_GET;
        Pins.Reserved = Index;
        ok_ntstatus(Request(Filter, IOCTL_KS_PROPERTY, &Pins, sizeof(Pins), &PinId, sizeof(PinId), &Returned), STATUS_SUCCESS);
        ok(PinId != 0, "Virtual device %lu has no pin\n", Index);
    }
    CloseHandle(Filter);
}

static volatile LONG StopThreads;

static NTSTATUS SetRate(HANDLE Pin, ULONG Rate)
{
    KSDATAFORMAT_WAVEFORMATEX Format;

    InitFormat(&Format, Rate);
    return Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_SET, &Format, sizeof(Format), NULL);
}

static ULONG GetRate(HANDLE Pin)
{
    KSDATAFORMAT_WAVEFORMATEX Format;

    ZeroMemory(&Format, sizeof(Format));
    Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_GET, &Format, sizeof(Format), NULL);
    return Format.WaveFormatEx.nSamplesPerSec;
}

static DWORD WINAPI FormatThread(PVOID Pin)
{
    ULONG Changes = 0;

    while (!StopThreads)
    {
        Changes += NT_SUCCESS(SetRate(Pin, 48000)) != 0;
        Changes += NT_SUCCESS(SetRate(Pin, 44100)) != 0;
    }
    return Changes;
}

/* The format and the state of one pin are set at the same time. The format of a running pin stays */
START_TEST(concurrent)
{
    PIN_REQUEST PinRequest;
    KSSTREAM_HEADER Header;
    HANDLE Filter, Pin, Thread;
    ULONG PinId, Rate, Index;
    DWORD Changes = 0;
    NTSTATUS Status;
    PVOID Data;

    Filter = OpenRenderFilter(&PinId);
    if (!Filter)
    {
        skip("No filter with a render pin\n");
        return;
    }

    InitPinRequest(&PinRequest, PinId);
    Status = CreatePin(Filter, &PinRequest, sizeof(PinRequest), &Pin);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_ntstatus(SetState(Pin, KSSTATE_ACQUIRE), STATUS_SUCCESS);
        ok_ntstatus(SetState(Pin, KSSTATE_PAUSE), STATUS_SUCCESS);
        ok_ntstatus(SetState(Pin, KSSTATE_RUN), STATUS_SUCCESS);
        ok_ntstatus(SetRate(Pin, 48000), STATUS_UNSUCCESSFUL);
        Rate = GetRate(Pin);
        ok(Rate == 44100, "%lu Hz\n", Rate);

        Data = VirtualAlloc(NULL, 0x4000, MEM_COMMIT, PAGE_READWRITE);
        Thread = CreateThread(NULL, 0, FormatThread, Pin, 0, NULL);
        for (Index = 0; Index < 200; Index++)
        {
            Status = SetState(Pin, KSSTATE_PAUSE);
            ok(NT_SUCCESS(Status), "Pause %lu: %lx\n", Index, Status);
            Sleep(Index % 4);
            Status = SetState(Pin, KSSTATE_RUN);
            ok(NT_SUCCESS(Status), "Run %lu: %lx\n", Index, Status);
            Sleep(Index % 3);
        }
        StopThreads = TRUE;
        WaitForSingleObject(Thread, INFINITE);
        GetExitCodeThread(Thread, &Changes);
        CloseHandle(Thread);
        trace("%lu changes of the format\n", Changes);

        /* the pin still plays */
        InitHeader(&Header, Data, 0x4000);
        ok_ntstatus(Request(Pin, IOCTL_KS_WRITE_STREAM, NULL, 0, &Header, sizeof(Header), NULL), STATUS_SUCCESS);
        VirtualFree(Data, 0, MEM_RELEASE);
        Rate = GetRate(Pin);
        ok(Rate == 44100 || Rate == 48000, "%lu Hz\n", Rate);
        ok_ntstatus(SetState(Pin, KSSTATE_PAUSE), STATUS_SUCCESS);
        ok_ntstatus(SetState(Pin, KSSTATE_STOP), STATUS_SUCCESS);
        NtClose(Pin);
    }
    CloseHandle(Filter);
}

/* Requests which are wrong in one place. All buffers belong to this program */
START_TEST(refused)
{
    static const struct
    {
        ULONG Rate;
        USHORT BlockAlign;
    } NoBuffer[] = { { 0, 4 }, { 50, 4 }, { 44100, 0 }, { 0x80000000, 4 } };
    struct
    {
        KSMULTIPLE_ITEM Item;
        UCHAR Rest[4096];
    } Ranges;
    INTERSECTION_REQUEST Intersection;
    KSDATAFORMAT_WAVEFORMATEX Format;
    KSSTREAM_HEADER Header;
    PIN_REQUEST PinRequest;
    HANDLE Filter, Pin;
    ULONG PinId, Size, Value;
    NTSTATUS Status;
    PVOID Reserved;

    Reserved = VirtualAlloc(NULL, 0x4000, MEM_RESERVE, PAGE_NOACCESS);

    Filter = OpenRenderFilter(&PinId);
    if (!Filter)
    {
        skip("No filter with a render pin\n");
        return;
    }

    /* pin numbers and buffers of the filter properties */
    ok_ntstatus(PinProperty(Filter, &PinSet, KSPROPERTY_PIN_DATAFLOW, 1000, &Value, sizeof(Value), NULL), STATUS_INVALID_PARAMETER);
    ok_ntstatus(PinProperty(Filter, &PinSet, KSPROPERTY_PIN_CINSTANCES, 1000, &Ranges, sizeof(KSPIN_CINSTANCES), NULL), STATUS_INVALID_PARAMETER);
    ok_ntstatus(Property(Filter, &PinSet, KSPROPERTY_PIN_CTYPES, KSPROPERTY_TYPE_GET, Reserved, sizeof(Value), NULL), STATUS_ACCESS_VIOLATION);

    Size = 0;
    PinProperty(Filter, &PinSet, KSPROPERTY_PIN_DATARANGES, PinId, NULL, 0, &Size);
    if (Size > sizeof(KSMULTIPLE_ITEM) && Size <= sizeof(Ranges))
    {
        ok_ntstatus(PinProperty(Filter, &PinSet, KSPROPERTY_PIN_DATARANGES, PinId, &Ranges, Size - 1, NULL), STATUS_BUFFER_TOO_SMALL);
    }

    /* data intersection: pin number, list without a range, range outside of the list */
    InitIntersection(&Intersection, 1000);
    ok_ntstatus(Request(Filter, IOCTL_KS_PROPERTY, &Intersection, sizeof(Intersection), &Format, sizeof(Format), NULL), STATUS_INVALID_PARAMETER);
    InitIntersection(&Intersection, PinId);
    ok_ntstatus(Request(Filter, IOCTL_KS_PROPERTY, &Intersection, FIELD_OFFSET(INTERSECTION_REQUEST, Range), &Format, sizeof(Format), NULL), STATUS_INVALID_PARAMETER);
    Intersection.Range.DataRange.FormatSize++;
    ok_ntstatus(Request(Filter, IOCTL_KS_PROPERTY, &Intersection, sizeof(Intersection), &Format, sizeof(Format), NULL), STATUS_INVALID_PARAMETER);
    Intersection.Range.DataRange.FormatSize = 0;
    ok_ntstatus(Request(Filter, IOCTL_KS_PROPERTY, &Intersection, sizeof(Intersection), &Format, sizeof(Format), NULL), STATUS_INVALID_PARAMETER);

    /* pin creation: pin number, format larger than the request, format without a header, request without a format */
    InitPinRequest(&PinRequest, 1000);
    Status = CreatePin(Filter, &PinRequest, sizeof(PinRequest), &Pin);
    ok(!NT_SUCCESS(Status), "Status %lx\n", Status);
    InitPinRequest(&PinRequest, PinId);
    trace("format %lu bytes, room for %lu\n", (ULONG)sizeof(PinRequest.Format), (ULONG)(sizeof(PinRequest) - FIELD_OFFSET(PIN_REQUEST, Format)));
    /* the request can have padding behind the format, its size counts */
    for (Size = 1; Size <= 16; Size++)
    {
        PinRequest.Format.DataFormat.FormatSize = sizeof(PinRequest) - FIELD_OFFSET(PIN_REQUEST, Format) + Size;
        Status = CreatePin(Filter, &PinRequest, sizeof(PinRequest), &Pin);
        ok(!NT_SUCCESS(Status), "%lu bytes too many: status %lx\n", Size, Status);
        if (NT_SUCCESS(Status))
            NtClose(Pin);
    }
    PinRequest.Format.DataFormat.FormatSize = sizeof(KSDATAFORMAT) - 1;
    Status = CreatePin(Filter, &PinRequest, sizeof(PinRequest), &Pin);
    ok(!NT_SUCCESS(Status), "Status %lx\n", Status);
    Status = CreatePin(Filter, &PinRequest, sizeof(KSPIN_CONNECT), &Pin);
    ok(!NT_SUCCESS(Status), "Status %lx\n", Status);

    InitPinRequest(&PinRequest, PinId);
    Status = CreatePin(Filter, &PinRequest, sizeof(PinRequest), &Pin);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        /* formats larger than the buffer, without a header and at an address without memory */
        InitFormat(&Format, 48000);
        Format.DataFormat.FormatSize++;
        ok_ntstatus(Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_SET, &Format, sizeof(Format), NULL), STATUS_INVALID_BUFFER_SIZE);
        Format.DataFormat.FormatSize = 0;
        ok_ntstatus(Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_SET, &Format, sizeof(Format), NULL), STATUS_INVALID_BUFFER_SIZE);
        ok_ntstatus(Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_SET, Reserved, sizeof(Format), NULL), STATUS_ACCESS_VIOLATION);

        /* the format did not change */
        ZeroMemory(&Format, sizeof(Format));
        ok_ntstatus(Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_GET, &Format, sizeof(Format), NULL), STATUS_SUCCESS);
        ok(Format.WaveFormatEx.nSamplesPerSec == 44100, "%lu Hz\n", Format.WaveFormatEx.nSamplesPerSec);

        /* formats for which a stream has no buffer */
        for (Size = 0; Size < ARRAYSIZE(NoBuffer); Size++)
        {
            InitFormat(&Format, NoBuffer[Size].Rate);
            Format.WaveFormatEx.nBlockAlign = NoBuffer[Size].BlockAlign;
            Status = Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_SET, &Format, sizeof(Format), NULL);
            ok(!NT_SUCCESS(Status), "%lu Hz, %u bytes: status %lx\n", NoBuffer[Size].Rate, NoBuffer[Size].BlockAlign, Status);
        }
        ZeroMemory(&Format, sizeof(Format));
        ok_ntstatus(Property(Pin, &ConnectionSet, KSPROPERTY_CONNECTION_DATAFORMAT, KSPROPERTY_TYPE_GET, &Format, sizeof(Format), NULL), STATUS_SUCCESS);
        ok(Format.WaveFormatEx.nSamplesPerSec == 44100, "%lu Hz\n", Format.WaveFormatEx.nSamplesPerSec);

        ok_ntstatus(SetState(Pin, KSSTATE_ACQUIRE), STATUS_SUCCESS);
        ok_ntstatus(SetState(Pin, KSSTATE_PAUSE), STATUS_SUCCESS);

        /* stream headers: incomplete, without a buffer, more data than the buffer holds, buffer without memory */
        InitHeader(&Header, &Value, sizeof(Value));
        Status = Request(Pin, IOCTL_KS_WRITE_STREAM, NULL, 0, &Header, sizeof(Header) - 4, NULL);
        ok(!NT_SUCCESS(Status), "Status %lx\n", Status);
        InitHeader(&Header, NULL, 0);
        ok_ntstatus(Request(Pin, IOCTL_KS_WRITE_STREAM, NULL, 0, &Header, sizeof(Header), NULL), STATUS_INVALID_PARAMETER);
        InitHeader(&Header, &Value, sizeof(Value));
        Header.DataUsed++;
        ok_ntstatus(Request(Pin, IOCTL_KS_WRITE_STREAM, NULL, 0, &Header, sizeof(Header), NULL), STATUS_INVALID_BUFFER_SIZE);
        InitHeader(&Header, Reserved, 0x4000);
        ok_ntstatus(Request(Pin, IOCTL_KS_WRITE_STREAM, NULL, 0, &Header, sizeof(Header), NULL), STATUS_ACCESS_VIOLATION);

        ok_ntstatus(SetState(Pin, KSSTATE_STOP), STATUS_SUCCESS);
        NtClose(Pin);

        /* a new pin with such a format is refused too */
        for (Size = 0; Size < ARRAYSIZE(NoBuffer); Size++)
        {
            InitPinRequest(&PinRequest, PinId);
            PinRequest.Format.WaveFormatEx.nSamplesPerSec = NoBuffer[Size].Rate;
            PinRequest.Format.WaveFormatEx.nBlockAlign = NoBuffer[Size].BlockAlign;
            Status = CreatePin(Filter, &PinRequest, sizeof(PinRequest), &Pin);
            ok(!NT_SUCCESS(Status), "%lu Hz, %u bytes: status %lx\n", NoBuffer[Size].Rate, NoBuffer[Size].BlockAlign, Status);
            if (NT_SUCCESS(Status))
                NtClose(Pin);
        }
    }
    CloseHandle(Filter);

    Filter = OpenInterface(&SysaudioCategory, 0);
    if (Filter && Filter != INVALID_HANDLE_VALUE)
    {
        /* no virtual device is selected */
        InitPinRequest(&PinRequest, PinId);
        ok_ntstatus(CreatePin(Filter, &PinRequest, sizeof(PinRequest), &Pin), STATUS_INVALID_DEVICE_STATE);
        ok_ntstatus(PinProperty(Filter, &SysaudioSet, KSPROPERTY_SYSAUDIO_DEVICE_INTERFACE_NAME, 1000, &Ranges, sizeof(Ranges), NULL), STATUS_INVALID_PARAMETER);
        Value = 1000;
        Status = Property(Filter, &SysaudioSet, KSPROPERTY_SYSAUDIO_DEVICE_INSTANCE, KSPROPERTY_TYPE_SET, &Value, sizeof(Value), NULL);
        ok(!NT_SUCCESS(Status), "Status %lx\n", Status);
        ok_ntstatus(Property(Filter, &SysaudioSet, KSPROPERTY_SYSAUDIO_DEVICE_COUNT, KSPROPERTY_TYPE_GET, Reserved, sizeof(Value), NULL), STATUS_ACCESS_VIOLATION);
        CloseHandle(Filter);
    }
    else
    {
        skip("No sysaudio device\n");
    }

    VirtualFree(Reserved, 0, MEM_RELEASE);
}

/* two seconds of 44100 Hz stereo: far from done when it is cancelled */
#define LONG_PACKET (44100 * 4 * 2)

typedef struct
{
    HANDLE Pin, Event;
    ULONG Code;
    KSSTREAM_HEADER Header;
    IO_STATUS_BLOCK Iosb;
} PACKET;

static NTSTATUS SendPacket(PACKET *Packet, PVOID Data, ULONG Length)
{
    InitHeader(&Packet->Header, Data, Length);
    if (Packet->Code == IOCTL_KS_READ_STREAM)
        Packet->Header.DataUsed = 0;
    Packet->Iosb.Status = STATUS_PENDING;
    ResetEvent(Packet->Event);
    return NtDeviceIoControlFile(Packet->Pin, Packet->Event, NULL, NULL, &Packet->Iosb, Packet->Code, NULL, 0,
                                 &Packet->Header, sizeof(Packet->Header));
}

/* The status of a packet which has to end now; a pin that keeps it is stopped, to get the memory back. A packet
 * which STOP does not bring back either ends this process: its memory is still the driver's. The parent has a time
 * limit of its own. */
static NTSTATUS EndOfPacket(PACKET *Packet)
{
    if (WaitForSingleObject(Packet->Event, 5000) == WAIT_OBJECT_0)
        return Packet->Iosb.Status;
    SetState(Packet->Pin, KSSTATE_STOP);
    if (WaitForSingleObject(Packet->Event, 5000) != WAIT_OBJECT_0)
    {
        ok(0, "A packet does not end\n");
        ExitProcess(winetest_get_failures());
    }
    return STATUS_IO_TIMEOUT;
}

/* The packet is the one being worked on: the pin ran for part of its length */
static void BeginPacket(PACKET *Packet, PVOID Data, KSSTATE Left)
{
    ok_ntstatus(SetState(Packet->Pin, KSSTATE_ACQUIRE), STATUS_SUCCESS);
    ok_ntstatus(SetState(Packet->Pin, KSSTATE_PAUSE), STATUS_SUCCESS);
    ok_ntstatus(SendPacket(Packet, Data, LONG_PACKET), STATUS_PENDING);
    ok_ntstatus(SetState(Packet->Pin, KSSTATE_RUN), STATUS_SUCCESS);
    Sleep(200);
    if (Left != KSSTATE_RUN)
        ok_ntstatus(SetState(Packet->Pin, Left), STATUS_SUCCESS);
    ok(WaitForSingleObject(Packet->Event, 0) == WAIT_TIMEOUT, "The packet is done already\n");
}

typedef struct
{
    PACKET *Packet;
    PVOID Data;
} THREAD_PACKET;

static DWORD WINAPI PacketThread(PVOID Parameter)
{
    THREAD_PACKET *Context = Parameter;

    BeginPacket(Context->Packet, Context->Data, KSSTATE_PAUSE);
    return 0;
}

static void CheckCancel(KSPIN_DATAFLOW Flow, const char *Name)
{
    PIN_REQUEST PinRequest;
    THREAD_PACKET Context;
    PACKET Packet, Second;
    IO_STATUS_BLOCK Iosb;
    HANDLE Filter, Thread;
    ULONG PinId, Index;
    NTSTATUS Status;
    PVOID Data;

    Filter = OpenStreamFilter(Flow, &PinId);
    if (!Filter)
    {
        skip("No filter with a %s pin\n", Name);
        return;
    }

    ZeroMemory(&Packet, sizeof(Packet));
    Packet.Code = Flow == KSPIN_DATAFLOW_IN ? IOCTL_KS_WRITE_STREAM : IOCTL_KS_READ_STREAM;
    Packet.Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    Second = Packet;
    Second.Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    Data = VirtualAlloc(NULL, LONG_PACKET, MEM_COMMIT, PAGE_READWRITE);

    InitPinRequest(&PinRequest, PinId);
    Status = CreatePin(Filter, &PinRequest, sizeof(PinRequest), &Packet.Pin);
    ok(Status == STATUS_SUCCESS, "%s: CreatePin %lx\n", Name, Status);
    if (!NT_SUCCESS(Status) || !Data)
        goto Done;
    Second.Pin = Packet.Pin;

    /* cancelled on a paused pin and on a running one */
    for (Index = 0; Index < 2; Index++)
    {
        BeginPacket(&Packet, Data, Index ? KSSTATE_RUN : KSSTATE_PAUSE);
        NtCancelIoFile(Packet.Pin, &Iosb);
        Status = EndOfPacket(&Packet);
        ok(Status == STATUS_CANCELLED, "%s %lu: packet %lx\n", Name, Index, Status);
        ok_ntstatus(SetState(Packet.Pin, KSSTATE_STOP), STATUS_SUCCESS);
    }

    /* the one being worked on and one that waits */
    BeginPacket(&Packet, Data, KSSTATE_PAUSE);
    ok_ntstatus(SendPacket(&Second, Data, 4096), STATUS_PENDING);
    NtCancelIoFile(Packet.Pin, &Iosb);
    Status = EndOfPacket(&Packet);
    ok(Status == STATUS_CANCELLED, "%s: first packet %lx\n", Name, Status);
    Status = EndOfPacket(&Second);
    ok(Status == STATUS_CANCELLED, "%s: second packet %lx\n", Name, Status);

    /* the pin takes packets as before */
    ok_ntstatus(SendPacket(&Packet, Data, 4096), STATUS_PENDING);
    ok_ntstatus(SetState(Packet.Pin, KSSTATE_RUN), STATUS_SUCCESS);
    Status = EndOfPacket(&Packet);
    ok(Status == STATUS_SUCCESS, "%s: packet after a cancel %lx\n", Name, Status);
    ok_ntstatus(SetState(Packet.Pin, KSSTATE_STOP), STATUS_SUCCESS);

    /* STOP on a running pin gets every packet back */
    for (Index = 0; Index < 20; Index++)
    {
        BeginPacket(&Packet, Data, KSSTATE_RUN);
        ok_ntstatus(SendPacket(&Second, Data, 4096), STATUS_PENDING);
        ok_ntstatus(SetState(Packet.Pin, KSSTATE_STOP), STATUS_SUCCESS);
        ok(WaitForSingleObject(Packet.Event, 5000) == WAIT_OBJECT_0, "%s %lu: first packet stays\n", Name, Index);
        ok(WaitForSingleObject(Second.Event, 5000) == WAIT_OBJECT_0, "%s %lu: second packet stays\n", Name, Index);
        EndOfPacket(&Packet);
        EndOfPacket(&Second);
    }

    /* a thread ends with its packet on a paused pin */
    Context.Packet = &Packet;
    Context.Data = Data;
    Thread = CreateThread(NULL, 0, PacketThread, &Context, 0, NULL);
    if (WaitForSingleObject(Thread, 10000) != WAIT_OBJECT_0)
    {
        ok(0, "%s: the thread does not end\n", Name);
        SetState(Packet.Pin, KSSTATE_STOP);
        if (WaitForSingleObject(Thread, 5000) != WAIT_OBJECT_0)
            ExitProcess(winetest_get_failures());
    }
    CloseHandle(Thread);
    Status = EndOfPacket(&Packet);
    ok(Status == STATUS_CANCELLED, "%s: packet of the ended thread %lx\n", Name, Status);
    ok_ntstatus(SetState(Packet.Pin, KSSTATE_STOP), STATUS_SUCCESS);

    CloseHandle(Packet.Pin);
Done:
    if (Data)
        VirtualFree(Data, 0, MEM_RELEASE);
    CloseHandle(Packet.Event);
    CloseHandle(Second.Event);
    CloseHandle(Filter);
}

/* Runs a test of this program in a process of its own, with a time limit: a process which a driver holds stops
 * neither the test nor what runs after it */
static void RunChild(const char *Arguments)
{
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    char Command[MAX_PATH + 64], Path[MAX_PATH];
    DWORD Code = ~0u, Wait;

    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(Command, "\"%s\" %s", Path, Arguments);
    if (!CreateProcessA(NULL, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process))
    {
        ok(0, "CreateProcessA failed %lu\n", GetLastError());
        return;
    }
    Wait = WaitForSingleObject(Process.hProcess, 45000);
    ok(Wait == WAIT_OBJECT_0, "%s: the process does not end\n", Arguments);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(Process.hProcess, 1);
    GetExitCodeProcess(Process.hProcess, &Code);
    ok(!Code, "%s: exit code %lu\n", Arguments, Code);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}

#define ROUNDS 20
#define QUEUED 4
#define SHORT_PACKET (44100 * 4 / 100)

/* Keeps packets going on a running pin until the parent ends this process, or closes the pin under them */
static void PlayUntilKilled(KSPIN_DATAFLOW Flow, const char *What)
{
    PIN_REQUEST PinRequest;
    PACKET Packets[QUEUED];
    HANDLE Filter, Pin, Ready;
    ULONG PinId, Index, Next = 0;
    PVOID Data;

    Ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, "ks_apitest_running");
    Filter = OpenStreamFilter(Flow, &PinId);
    Data = VirtualAlloc(NULL, SHORT_PACKET, MEM_COMMIT, PAGE_READWRITE);
    InitPinRequest(&PinRequest, PinId);
    if (!Ready || !Filter || !Data || !NT_SUCCESS(CreatePin(Filter, &PinRequest, sizeof(PinRequest), &Pin)))
    {
        ok(0, "No pin to play on\n");
        return;
    }
    ok_ntstatus(SetState(Pin, KSSTATE_ACQUIRE), STATUS_SUCCESS);
    ok_ntstatus(SetState(Pin, KSSTATE_PAUSE), STATUS_SUCCESS);
    for (Index = 0; Index < QUEUED; Index++)
    {
        ZeroMemory(&Packets[Index], sizeof(Packets[Index]));
        Packets[Index].Pin = Pin;
        Packets[Index].Code = Flow == KSPIN_DATAFLOW_IN ? IOCTL_KS_WRITE_STREAM : IOCTL_KS_READ_STREAM;
        Packets[Index].Event = CreateEventW(NULL, TRUE, FALSE, NULL);
        SendPacket(&Packets[Index], Data, SHORT_PACKET);
    }
    ok_ntstatus(SetState(Pin, KSSTATE_RUN), STATUS_SUCCESS);
    if (!strcmp(What, "paused"))
    {
        Sleep(30);
        ok_ntstatus(SetState(Pin, KSSTATE_PAUSE), STATUS_SUCCESS);
    }
    if (!strcmp(What, "close"))
    {
        /* the packets stay with the driver until the close has dealt with them, so the memory is not touched */
        Sleep(30);
        NtClose(Pin);
        for (Index = 0; Index < QUEUED; Index++)
            ok(WaitForSingleObject(Packets[Index].Event, 5000) == WAIT_OBJECT_0, "A packet outlives its pin\n");
        return;
    }
    SetEvent(Ready);
    for (;;)
    {
        if (WaitForSingleObject(Packets[Next].Event, 100) == WAIT_OBJECT_0)
        {
            SendPacket(&Packets[Next], Data, SHORT_PACKET);
            Next = (Next + 1) % QUEUED;
        }
    }
}

/* Ends a player at various points of its stream */
static void KillPlayer(const char *Flow, const char *What, ULONG Round)
{
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    char Command[MAX_PATH + 64], Path[MAX_PATH];
    HANDLE Ready, Handles[2];
    DWORD Wait, Code = ~0u;

    Ready = CreateEventA(NULL, TRUE, FALSE, "ks_apitest_running");
    ResetEvent(Ready);
    GetModuleFileNameA(NULL, Path, ARRAYSIZE(Path));
    sprintf(Command, "\"%s\" killed %s %s", Path, Flow, What);
    if (!CreateProcessA(NULL, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process))
    {
        ok(0, "CreateProcessA failed %lu\n", GetLastError());
        return;
    }
    Handles[0] = Ready;
    Handles[1] = Process.hProcess;
    Wait = WaitForMultipleObjects(2, Handles, FALSE, 10000);
    if (strcmp(What, "close"))
    {
        ok(Wait == WAIT_OBJECT_0, "%s %s %lu: the player does not run\n", Flow, What, Round);
        Sleep(Round * 7 % 45);
        TerminateProcess(Process.hProcess, 0);
    }
    Wait = WaitForSingleObject(Process.hProcess, 10000);
    ok(Wait == WAIT_OBJECT_0, "%s %s %lu: the process does not end\n", Flow, What, Round);
    if (Wait != WAIT_OBJECT_0)
        TerminateProcess(Process.hProcess, 1);
    if (!strcmp(What, "close"))
    {
        GetExitCodeProcess(Process.hProcess, &Code);
        ok(!Code, "%s %s %lu: exit code %lu\n", Flow, What, Round, Code);
    }
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    CloseHandle(Ready);
}

/* A program may be ended while its stream runs or is paused, and may close a running pin */
START_TEST(killed)
{
    static const char *const Ways[] = { "running", "paused", "close" };
    char **Argv;
    ULONG Round, Way, PinId;
    HANDLE Render, Capture;
    int Argc = winetest_get_mainargs(&Argv);

    if (Argc >= 4)
    {
        PlayUntilKilled(strcmp(Argv[2], "capture") ? KSPIN_DATAFLOW_IN : KSPIN_DATAFLOW_OUT, Argv[3]);
        return;
    }
    Render = OpenStreamFilter(KSPIN_DATAFLOW_IN, &PinId);
    Capture = OpenStreamFilter(KSPIN_DATAFLOW_OUT, &PinId);
    if (Render)
        CloseHandle(Render);
    if (Capture)
        CloseHandle(Capture);
    if (!Render || !Capture)
    {
        skip("No filter with pins for both directions\n");
        return;
    }
    for (Way = 0; Way < ARRAYSIZE(Ways); Way++)
    {
        /* one failed round ends the test: a driver which holds a process holds the next one too */
        for (Round = 0; Round < ROUNDS && !winetest_get_failures(); Round++)
        {
            KillPlayer("render", Ways[Way], Round);
            KillPlayer("capture", Ways[Way], Round);
        }
    }
    /* the pins are free again and stream as before */
    RunChild("cancel child");
}

/* A packet can be cancelled, whatever the state of its pin and however much of it has been transferred */
START_TEST(cancel)
{
    char **Argv;

    if (winetest_get_mainargs(&Argv) < 3)
    {
        RunChild("cancel child");
        return;
    }
    CheckCancel(KSPIN_DATAFLOW_IN, "render");
    CheckCancel(KSPIN_DATAFLOW_OUT, "capture");
}
