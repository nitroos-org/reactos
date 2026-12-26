/*
 * PROJECT:     NitroOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console calls of a process whose console is served through \Device\ConDrv
 *
 * Most consoles are served by consrv over CSR. A process started on a
 * pseudoconsole whose host speaks the console driver protocol (an
 * OpenConsole.exe started by a conpty.dll) gets a handle to \Device\ConDrv as
 * its console instead. Such a process connects through the driver, and every
 * console call kernel32 builds for consrv is translated here into the message
 * that server understands. Console handles of such a console are ordinary
 * file handles of the driver.
 */

#include <k32.h>
#include <drivers/condrv/condrvio.h>
#include <win/conmsgnt.h>

#define NDEBUG
#include <debug.h>

/* The process is attached to a console of the driver (changes under ConsoleLock) */
BOOLEAN ConDrvAttached = FALSE;
/* The connection: console calls without a handle of their own go through it */
static HANDLE ConDrvConnection;
/* Standard handles kernel32 opened at attach time, closed again by FreeConsole */
static HANDLE ConDrvOwnInput, ConDrvOwnOutput, ConDrvOwnError;

/* A handle that may be a file of the console driver (not NULL, not a CSR console handle) */
static
BOOLEAN
ConDrvMayBeFile(
    _In_opt_ HANDLE Handle)
{
    return Handle != NULL && ((ULONG_PTR)Handle & 3) == 0;
}

BOOLEAN
ConDrvIsConsoleFile(
    _In_opt_ HANDLE Handle)
{
    FILE_FS_DEVICE_INFORMATION Device;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    if (!ConDrvMayBeFile(Handle))
        return FALSE;

    Status = NtQueryVolumeInformationFile(Handle, &IoStatus, &Device, sizeof(Device),
                                          FileFsDeviceInformation);
    return NT_SUCCESS(Status) && Device.DeviceType == FILE_DEVICE_CONSOLE;
}

static
NTSTATUS
ConDrvOpen(
    _In_ PCWSTR Name,
    _In_opt_ HANDLE Root,
    _In_ ACCESS_MASK Access,
    _In_ ULONG Attributes,
    _In_ ULONG ShareMode,
    _In_ ULONG Options,
    _In_opt_ PVOID Ea,
    _In_ ULONG EaLength,
    _Out_ PHANDLE Handle)
{
    UNICODE_STRING String;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatus;

    *Handle = NULL;
    RtlInitUnicodeString(&String, Name);
    InitializeObjectAttributes(&ObjectAttributes, &String, OBJ_CASE_INSENSITIVE | Attributes, Root, NULL);
    return NtCreateFile(Handle, Access | SYNCHRONIZE, &ObjectAttributes, &IoStatus, NULL, 0,
                        ShareMode, FILE_OPEN, Options, Ea, EaLength);
}

/* Copies at most Max - 1 characters and terminates; returns the byte length without the terminator */
static
USHORT
ConDrvCopyString(
    _Out_writes_(Max) PWCHAR Target,
    _In_ ULONG Max,
    _In_opt_ PCUNICODE_STRING Source)
{
    ULONG Chars = 0;

    if (Source && Source->Buffer)
    {
        Chars = min(Source->Length / sizeof(WCHAR), Max - 1);
        RtlCopyMemory(Target, Source->Buffer, Chars * sizeof(WCHAR));
    }
    Target[Chars] = UNICODE_NULL;
    return (USHORT)(Chars * sizeof(WCHAR));
}

/*
 * Connects the process to the server behind Reference (a reference or a
 * connection of the driver). Standard handles that are not set yet are
 * opened on the new connection.
 */
NTSTATUS
ConDrvConnect(
    _In_ HANDLE Reference,
    _In_ BOOLEAN IsConsoleApp)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters = NtCurrentPeb()->ProcessParameters;
    PFILE_FULL_EA_INFORMATION Ea;
    PCDNT_SERVER_MSG Msg;
    UNICODE_STRING AppName;
    HANDLE Connection, Input = NULL, Output = NULL, Error = NULL;
    ULONG NameLength = sizeof(CD_SERVER_EA_NAME) - 1;
    ULONG EaLength;
    NTSTATUS Status;

    EaLength = FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) + NameLength + 1 + sizeof(CDNT_SERVER_MSG);
    Ea = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, EaLength);
    if (!Ea)
        return STATUS_NO_MEMORY;

    Ea->EaNameLength = (UCHAR)NameLength;
    Ea->EaValueLength = sizeof(CDNT_SERVER_MSG);
    RtlCopyMemory(Ea->EaName, CD_SERVER_EA_NAME, NameLength + 1);
    Msg = (PCDNT_SERVER_MSG)(Ea->EaName + NameLength + 1);

    /* What the server needs to set the console up the way STARTUPINFO asked for */
    Msg->StartupFlags = Parameters->WindowFlags;
    Msg->FillAttribute = (USHORT)Parameters->FillAttribute;
    Msg->ShowWindow = (USHORT)Parameters->ShowWindowFlags;
    Msg->ScreenBufferSize.X = (SHORT)Parameters->CountCharsX;
    Msg->ScreenBufferSize.Y = (SHORT)Parameters->CountCharsY;
    Msg->WindowSize.X = (SHORT)Parameters->CountX;
    Msg->WindowSize.Y = (SHORT)Parameters->CountY;
    Msg->WindowOrigin.X = (SHORT)Parameters->StartingX;
    Msg->WindowOrigin.Y = (SHORT)Parameters->StartingY;
    Msg->ProcessGroupId = 0;
    Msg->ConsoleApp = IsConsoleApp;
    Msg->WindowVisible = TRUE;
    Msg->TitleLength = ConDrvCopyString(Msg->Title, ARRAYSIZE(Msg->Title), &Parameters->WindowTitle);

    /* The application name is the image file name */
    AppName = Parameters->ImagePathName;
    if (AppName.Buffer)
    {
        USHORT i;
        for (i = AppName.Length / sizeof(WCHAR); i > 0; i--)
        {
            if (AppName.Buffer[i - 1] == L'\\')
            {
                AppName.Buffer += i;
                AppName.Length -= i * sizeof(WCHAR);
                break;
            }
        }
    }
    Msg->ApplicationNameLength = ConDrvCopyString(Msg->ApplicationName, ARRAYSIZE(Msg->ApplicationName), &AppName);
    Msg->CurrentDirectoryLength = ConDrvCopyString(Msg->CurrentDirectory, ARRAYSIZE(Msg->CurrentDirectory),
                                                   &Parameters->CurrentDirectory.DosPath);

    /* Asynchronous: console calls of several threads must not wait for each other */
    Status = ConDrvOpen(L"\\Connect", Reference, GENERIC_READ | GENERIC_WRITE, 0,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, 0, Ea, EaLength, &Connection);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Ea);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("ConDrv: connect failed 0x%lx\n", Status);
        return Status;
    }

    /* Console handles are inheritable, as CreateFile("CONIN$") with an inheritable handle */
    if (IsConsoleApp && !Parameters->StandardInput)
    {
        Status = ConDrvOpen(L"\\Input", Connection, GENERIC_READ | GENERIC_WRITE, OBJ_INHERIT,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Input);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }
    if (IsConsoleApp && !Parameters->StandardOutput)
    {
        Status = ConDrvOpen(L"\\Output", Connection, GENERIC_READ | GENERIC_WRITE, OBJ_INHERIT,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Output);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }
    if (IsConsoleApp && !Parameters->StandardError)
    {
        Status = ConDrvOpen(L"\\Output", Connection, GENERIC_READ | GENERIC_WRITE, OBJ_INHERIT,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Error);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }

    if (Input)
        Parameters->StandardInput = ConDrvOwnInput = Input;
    if (Output)
        Parameters->StandardOutput = ConDrvOwnOutput = Output;
    if (Error)
        Parameters->StandardError = ConDrvOwnError = Error;

    ConDrvConnection = Connection;
    Parameters->ConsoleHandle = Connection;
    ConDrvAttached = TRUE;
    return STATUS_SUCCESS;

Fail:
    if (Input)
        NtClose(Input);
    if (Output)
        NtClose(Output);
    if (Error)
        NtClose(Error);
    NtClose(Connection);
    return Status;
}

/* FreeConsole: the connection goes, and with it the handles kernel32 opened for it */
static
NTSTATUS
ConDrvDisconnect(VOID)
{
    PRTL_USER_PROCESS_PARAMETERS Parameters = NtCurrentPeb()->ProcessParameters;

    if (ConDrvOwnInput && Parameters->StandardInput == ConDrvOwnInput)
        Parameters->StandardInput = NULL;
    if (ConDrvOwnOutput && Parameters->StandardOutput == ConDrvOwnOutput)
        Parameters->StandardOutput = NULL;
    if (ConDrvOwnError && Parameters->StandardError == ConDrvOwnError)
        Parameters->StandardError = NULL;
    if (ConDrvOwnInput)
        NtClose(ConDrvOwnInput);
    if (ConDrvOwnOutput)
        NtClose(ConDrvOwnOutput);
    if (ConDrvOwnError)
        NtClose(ConDrvOwnError);
    ConDrvOwnInput = ConDrvOwnOutput = ConDrvOwnError = NULL;

    if (ConDrvConnection)
        NtClose(ConDrvConnection);
    ConDrvConnection = NULL;
    Parameters->ConsoleHandle = NULL;
    ConDrvAttached = FALSE;
    return STATUS_SUCCESS;
}

/*
 * A fresh reference to the console of this process, for a child that
 * inherits the console. NULL if the process has no console of the driver.
 */
HANDLE
ConDrvCreateChildReference(VOID)
{
    HANDLE Reference;

    if (!ConDrvAttached || !ConDrvConnection)
        return NULL;
    if (!NT_SUCCESS(ConDrvOpen(L"\\Reference", ConDrvConnection, GENERIC_READ | GENERIC_WRITE, 0,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT,
                               NULL, 0, &Reference)))
    {
        return NULL;
    }
    return Reference;
}

/*
 * One console call: the message header and body go first, extra input after
 * them; the server writes the body back, then extra output after it.
 */
static
NTSTATUS
ConDrvCall(
    _In_opt_ HANDLE Object,
    _In_ ULONG ApiNumber,
    _Inout_updates_bytes_(BodySize) PVOID Body,
    _In_ ULONG BodySize,
    _In_reads_bytes_opt_(InSize) const VOID *In,
    _In_ ULONG InSize,
    _In_reads_bytes_opt_(In2Size) const VOID *In2,
    _In_ ULONG In2Size,
    _Out_writes_bytes_opt_(OutSize) PVOID Out,
    _In_ ULONG OutSize,
    _Out_opt_ PULONG_PTR Information)
{
    /* CD_USER_DEFINED_IO with room for every buffer of one call */
    struct
    {
        HANDLE Client;
        ULONG InputCount;
        ULONG OutputCount;
        CD_IO_BUFFER Buffers[5];
    } Call;
    struct
    {
        CDNT_MSG_HEADER Header;
        UCHAR Body[256];
    } Packet;
    IO_STATUS_BLOCK IoStatus;
    HANDLE Event;
    ULONG Count = 0;
    NTSTATUS Status;

    if (Information)
        *Information = 0;
    if (!ConDrvConnection || BodySize > sizeof(Packet.Body))
        return STATUS_INVALID_HANDLE;
    if (Object && !ConDrvMayBeFile(Object))
        return STATUS_INVALID_HANDLE;

    Packet.Header.ApiNumber = ApiNumber;
    Packet.Header.ApiDescriptorSize = BodySize;
    RtlCopyMemory(Packet.Body, Body, BodySize);

    Call.Client = Object;
    Call.Buffers[Count].Buffer = &Packet;
    Call.Buffers[Count++].Size = sizeof(Packet.Header) + BodySize;
    if (InSize)
    {
        Call.Buffers[Count].Buffer = (PVOID)In;
        Call.Buffers[Count++].Size = InSize;
    }
    if (In2Size)
    {
        Call.Buffers[Count].Buffer = (PVOID)In2;
        Call.Buffers[Count++].Size = In2Size;
    }
    Call.InputCount = Count;
    Call.Buffers[Count].Buffer = Body;
    Call.Buffers[Count++].Size = BodySize;
    if (OutSize)
    {
        Call.Buffers[Count].Buffer = Out;
        Call.Buffers[Count++].Size = OutSize;
    }
    Call.OutputCount = Count - Call.InputCount;

    Status = NtCreateEvent(&Event, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    IoStatus.Status = STATUS_PENDING;
    IoStatus.Information = 0;
    Status = NtDeviceIoControlFile(ConDrvConnection, Event, NULL, NULL, &IoStatus,
                                   IOCTL_CONDRV_ISSUE_USER_IO, &Call,
                                   FIELD_OFFSET(CD_USER_DEFINED_IO, Buffers) + Count * sizeof(CD_IO_BUFFER),
                                   NULL, 0);
    if (Status == STATUS_PENDING)
    {
        NtWaitForSingleObject(Event, FALSE, NULL);
        Status = IoStatus.Status;
    }
    NtClose(Event);

    if (Information && NT_SUCCESS(Status))
        *Information = IoStatus.Information;
    return Status;
}

#define CDCALL(Object, Api, Body) \
    ConDrvCall((Object), (Api), &(Body), sizeof(Body), NULL, 0, NULL, 0, NULL, 0, NULL)

/* CONIN$ and CONOUT$ */
static
NTSTATUS
ConDrvOpenConsole(
    _Inout_ PCONSOLE_OPENCONSOLE Request)
{
    ULONG Attributes = Request->InheritHandle ? OBJ_INHERIT : 0;
    PCWSTR Name;

    if (Request->HandleType == HANDLE_INPUT)
        Name = L"\\Device\\ConDrv\\CurrentIn";
    else if (Request->HandleType == HANDLE_OUTPUT)
        Name = L"\\Device\\ConDrv\\CurrentOut";
    else
        return STATUS_INVALID_PARAMETER;

    return ConDrvOpen(Name, NULL, Request->DesiredAccess, Attributes, Request->ShareMode,
                      FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0, &Request->Handle);
}

static
NTSTATUS
ConDrvReadConsole(
    _Inout_ PCONSOLE_READCONSOLE Request)
{
    CDNT_READCONSOLE Body;
    WCHAR ExeName[64];
    PUCHAR Initial = NULL;
    ULONG_PTR Information;
    NTSTATUS Status;

    RtlZeroMemory(&Body, sizeof(Body));
    Body.Unicode = Request->Unicode;
    Body.ProcessControlZ = FALSE;
    Body.ExeNameLength = GetCurrentExeName(ExeName, sizeof(ExeName)) / sizeof(WCHAR);
    Body.InitialNumBytes = Request->InitialNumBytes;
    Body.CtrlWakeupMask = Request->CtrlWakeupMask;

    /* The characters already typed come in after the executable name */
    if (Body.InitialNumBytes)
    {
        if (Body.InitialNumBytes > Request->NumBytes)
            return STATUS_INVALID_PARAMETER;
        Initial = RtlAllocateHeap(RtlGetProcessHeap(), 0, Body.InitialNumBytes);
        if (!Initial)
            return STATUS_NO_MEMORY;
        RtlCopyMemory(Initial, Request->Buffer, Body.InitialNumBytes);
    }

    Status = ConDrvCall(Request->InputHandle, CdntReadConsole, &Body, sizeof(Body),
                        ExeName, Body.ExeNameLength * sizeof(WCHAR),
                        Initial, Body.InitialNumBytes,
                        Request->Buffer, Request->NumBytes, &Information);
    if (Initial)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Initial);

    if (NT_SUCCESS(Status))
    {
        Request->NumBytes = min(Body.NumBytes, Request->NumBytes);
        Request->ControlKeyState = Body.ControlKeyState;
    }
    return Status;
}

/* As the check of consrv for the calls that Windows 10 answers with "not implemented" when the handle is good */
static
NTSTATUS
ConDrvCheckBufferOfOldCall(
    _In_ HANDLE OutputHandle)
{
    CDNT_SCREENBUFFERINFO Body;
    NTSTATUS Status;

    /* Without a handle the call would go to the connection */
    if (!OutputHandle)
        return STATUS_INVALID_HANDLE;

    RtlZeroMemory(&Body, sizeof(Body));
    Status = CDCALL(OutputHandle, CdntGetScreenBufferInfo, Body);
    return NT_SUCCESS(Status) ? STATUS_NOT_IMPLEMENTED : Status;
}

/* The console call kernel32 built for consrv, done through the driver instead */
static
NTSTATUS
ConDrvTranslate(
    _Inout_ PCONSOLE_API_MESSAGE Msg,
    _In_ ULONG ApiId)
{
    NTSTATUS Status;
    ULONG_PTR Information = 0;

    switch (ApiId)
    {
        case ConsolepGetCP:
        {
            CDNT_GETCP Body = { 0, (BOOLEAN)Msg->Data.GetConsoleCPRequest.OutputCP };
            Status = CDCALL(NULL, CdntGetCP, Body);
            Msg->Data.GetConsoleCPRequest.CodePage = Body.CodePage;
            return Status;
        }

        case ConsolepSetCP:
        {
            CDNT_SETCP Body = { Msg->Data.SetConsoleCPRequest.CodePage,
                                (BOOLEAN)Msg->Data.SetConsoleCPRequest.OutputCP };
            return CDCALL(NULL, CdntSetCP, Body);
        }

        case ConsolepGetMode:
        {
            CDNT_MODE Body = { 0 };
            Status = CDCALL(Msg->Data.ConsoleModeRequest.Handle, CdntGetMode, Body);
            Msg->Data.ConsoleModeRequest.Mode = Body.Mode;
            return Status;
        }

        case ConsolepSetMode:
        {
            CDNT_MODE Body = { Msg->Data.ConsoleModeRequest.Mode };
            return CDCALL(Msg->Data.ConsoleModeRequest.Handle, CdntSetMode, Body);
        }

        case ConsolepGetNumberOfInputEvents:
        {
            CDNT_GETNUMBEROFINPUTEVENTS Body = { 0 };
            Status = CDCALL(Msg->Data.GetNumInputEventsRequest.InputHandle, CdntGetNumberOfInputEvents, Body);
            Msg->Data.GetNumInputEventsRequest.NumberOfEvents = Body.ReadyEvents;
            return Status;
        }

        case ConsolepGetConsoleInput:
        {
            PCONSOLE_GETINPUT Request = &Msg->Data.GetInputRequest;
            CDNT_GETCONSOLEINPUT Body = { 0, Request->Flags, Request->Unicode };

            Status = ConDrvCall(Request->InputHandle, CdntGetConsoleInput, &Body, sizeof(Body),
                                NULL, 0, NULL, 0, Request->RecordBufPtr,
                                Request->NumRecords * sizeof(INPUT_RECORD), &Information);
            Request->NumRecords = NT_SUCCESS(Status) ? min(Body.NumRecords, Request->NumRecords) : 0;
            return Status;
        }

        case ConsolepReadConsole:
            return ConDrvReadConsole(&Msg->Data.ReadConsoleRequest);

        case ConsolepWriteConsole:
        {
            PCONSOLE_WRITECONSOLE Request = &Msg->Data.WriteConsoleRequest;
            CDNT_WRITECONSOLE Body = { 0, Request->Unicode };

            Status = ConDrvCall(Request->OutputHandle, CdntWriteConsole, &Body, sizeof(Body),
                                Request->Buffer, Request->NumBytes, NULL, 0, NULL, 0, NULL);
            Request->NumBytes = NT_SUCCESS(Status) ? min(Body.NumBytes, Request->NumBytes) : 0;
            return Status;
        }

        case ConsolepGetLangId:
        {
            CDNT_LANGID Body = { 0 };
            Status = CDCALL(NULL, CdntGetLangId, Body);
            Msg->Data.LangIdRequest.LangId = Body.LangId;
            return Status;
        }

        case ConsolepFillConsoleOutput:
        {
            PCONSOLE_FILLOUTPUTCODE Request = &Msg->Data.FillOutputRequest;
            CDNT_FILLCONSOLEOUTPUT Body;

            Body.WriteCoord = Request->WriteCoord;
            Body.ElementType = Request->CodeType;
            Body.Element = (Request->CodeType == CODE_ASCII) ? (UCHAR)Request->Code.AsciiChar
                                                             : Request->Code.Attribute;
            Body.Length = Request->NumCodes;
            Status = CDCALL(Request->OutputHandle, CdntFillConsoleOutput, Body);
            Request->NumCodes = NT_SUCCESS(Status) ? Body.Length : 0;
            return Status;
        }

        case ConsolepGenerateCtrlEvent:
        {
            CDNT_CTRLEVENT Body = { Msg->Data.GenerateCtrlEventRequest.CtrlEvent,
                                    Msg->Data.GenerateCtrlEventRequest.ProcessGroupId };
            return CDCALL(NULL, CdntGenerateCtrlEvent, Body);
        }

        case ConsolepSetActiveScreenBuffer:
        {
            CDNT_MODE Body = { 0 };
            return ConDrvCall(Msg->Data.SetScreenBufferRequest.OutputHandle, CdntSetActiveScreenBuffer,
                              &Body, 0, NULL, 0, NULL, 0, NULL, 0, NULL);
        }

        case ConsolepFlushInputBuffer:
        {
            CDNT_MODE Body = { 0 };
            return ConDrvCall(Msg->Data.FlushInputBufferRequest.InputHandle, CdntFlushInputBuffer,
                              &Body, 0, NULL, 0, NULL, 0, NULL, 0, NULL);
        }

        case ConsolepGetCursorInfo:
        {
            CDNT_CURSORINFO Body = { 0 };
            Status = CDCALL(Msg->Data.CursorInfoRequest.OutputHandle, CdntGetCursorInfo, Body);
            Msg->Data.CursorInfoRequest.Info.dwSize = Body.CursorSize;
            Msg->Data.CursorInfoRequest.Info.bVisible = Body.Visible;
            return Status;
        }

        case ConsolepSetCursorInfo:
        {
            CDNT_CURSORINFO Body = { Msg->Data.CursorInfoRequest.Info.dwSize,
                                     (BOOLEAN)Msg->Data.CursorInfoRequest.Info.bVisible };
            return CDCALL(Msg->Data.CursorInfoRequest.OutputHandle, CdntSetCursorInfo, Body);
        }

        case ConsolepGetScreenBufferInfo:
        {
            PCONSOLE_GETSCREENBUFFERINFO Request = &Msg->Data.ScreenBufferInfoRequest;
            CDNT_SCREENBUFFERINFO Body;

            RtlZeroMemory(&Body, sizeof(Body));
            Status = CDCALL(Request->OutputHandle, CdntGetScreenBufferInfo, Body);
            if (NT_SUCCESS(Status))
            {
                Request->ScreenBufferSize = Body.Size;
                Request->CursorPosition = Body.CursorPosition;
                Request->ViewOrigin = Body.ScrollPosition;
                Request->Attributes = Body.Attributes;
                Request->ViewSize = Body.CurrentWindowSize;
                Request->MaximumViewSize = Body.MaximumWindowSize;
            }
            return Status;
        }

        case ConsolepSetScreenBufferSize:
        {
            CDNT_COORD Body = { Msg->Data.SetScreenBufferSizeRequest.Size };
            return CDCALL(Msg->Data.SetScreenBufferSizeRequest.OutputHandle, CdntSetScreenBufferSize, Body);
        }

        case ConsolepSetCursorPosition:
        {
            CDNT_COORD Body = { Msg->Data.SetCursorPositionRequest.Position };
            return CDCALL(Msg->Data.SetCursorPositionRequest.OutputHandle, CdntSetCursorPosition, Body);
        }

        case ConsolepGetLargestWindowSize:
        {
            CDNT_COORD Body = { { 0, 0 } };
            Status = CDCALL(Msg->Data.GetLargestWindowSizeRequest.OutputHandle, CdntGetLargestWindowSize, Body);
            Msg->Data.GetLargestWindowSizeRequest.Size = Body.Coord;
            return Status;
        }

        case ConsolepScrollScreenBuffer:
        {
            PCONSOLE_SCROLLSCREENBUFFER Request = &Msg->Data.ScrollScreenBufferRequest;
            CDNT_SCROLLSCREENBUFFER Body;

            Body.ScrollRectangle = Request->ScrollRectangle;
            Body.ClipRectangle = Request->ClipRectangle;
            Body.Clip = (BOOLEAN)Request->UseClipRectangle;
            Body.Unicode = Request->Unicode;
            Body.DestinationOrigin = Request->DestinationOrigin;
            Body.Fill = Request->Fill;
            return CDCALL(Request->OutputHandle, CdntScrollScreenBuffer, Body);
        }

        case ConsolepSetTextAttribute:
        {
            CDNT_SETTEXTATTRIBUTE Body = { Msg->Data.SetTextAttribRequest.Attributes };
            return CDCALL(Msg->Data.SetTextAttribRequest.OutputHandle, CdntSetTextAttribute, Body);
        }

        case ConsolepSetWindowInfo:
        {
            CDNT_SETWINDOWINFO Body = { (BOOLEAN)Msg->Data.SetWindowInfoRequest.Absolute,
                                        Msg->Data.SetWindowInfoRequest.WindowRect };
            return CDCALL(Msg->Data.SetWindowInfoRequest.OutputHandle, CdntSetWindowInfo, Body);
        }

        case ConsolepReadConsoleOutputString:
        {
            PCONSOLE_READOUTPUTCODE Request = &Msg->Data.ReadOutputCodeRequest;
            CDNT_OUTPUTSTRING Body = { Request->Coord, Request->CodeType, 0 };
            ULONG Size = (Request->CodeType == CODE_ASCII) ? sizeof(CHAR) : sizeof(WCHAR);

            Status = ConDrvCall(Request->OutputHandle, CdntReadConsoleOutputString, &Body, sizeof(Body),
                                NULL, 0, NULL, 0, Request->pCode, Request->NumCodes * Size, &Information);
            Request->NumCodes = NT_SUCCESS(Status) ? min(Body.NumRecords, Request->NumCodes) : 0;
            return Status;
        }

        case ConsolepWriteConsoleOutputString:
        {
            PCONSOLE_WRITEOUTPUTCODE Request = &Msg->Data.WriteOutputCodeRequest;
            CDNT_OUTPUTSTRING Body = { Request->Coord, Request->CodeType, 0 };
            ULONG Size = (Request->CodeType == CODE_ASCII) ? sizeof(CHAR) : sizeof(WCHAR);

            Status = ConDrvCall(Request->OutputHandle, CdntWriteConsoleOutputString, &Body, sizeof(Body),
                                Request->pCode, Request->NumCodes * Size, NULL, 0, NULL, 0, NULL);
            Request->NumCodes = NT_SUCCESS(Status) ? Body.NumRecords : 0;
            return Status;
        }

        case ConsolepWriteConsoleInput:
        {
            PCONSOLE_WRITEINPUT Request = &Msg->Data.WriteInputRequest;
            CDNT_WRITECONSOLEINPUT Body = { 0, Request->Unicode, Request->AppendToEnd };

            Status = ConDrvCall(Request->InputHandle, CdntWriteConsoleInput, &Body, sizeof(Body),
                                Request->RecordBufPtr, Request->NumRecords * sizeof(INPUT_RECORD),
                                NULL, 0, NULL, 0, NULL);
            Request->NumRecords = NT_SUCCESS(Status) ? Body.NumRecords : 0;
            return Status;
        }

        case ConsolepWriteConsoleOutput:
        case ConsolepReadConsoleOutput:
        {
            BOOLEAN Write = (ApiId == ConsolepWriteConsoleOutput);
            PSMALL_RECT Region = Write ? &Msg->Data.WriteOutputRequest.WriteRegion
                                       : &Msg->Data.ReadOutputRequest.ReadRegion;
            HANDLE Output = Write ? Msg->Data.WriteOutputRequest.OutputHandle
                                  : Msg->Data.ReadOutputRequest.OutputHandle;
            PCHAR_INFO Cells = Write ? Msg->Data.WriteOutputRequest.CharInfo
                                     : Msg->Data.ReadOutputRequest.CharInfo;
            CDNT_CONSOLEOUTPUT Body;
            ULONG Count;

            if (Region->Right < Region->Left || Region->Bottom < Region->Top)
                return STATUS_INVALID_PARAMETER;
            Count = (ULONG)(Region->Right - Region->Left + 1) * (ULONG)(Region->Bottom - Region->Top + 1);

            Body.CharRegion = *Region;
            Body.Unicode = Write ? Msg->Data.WriteOutputRequest.Unicode : Msg->Data.ReadOutputRequest.Unicode;
            if (Write)
                Status = ConDrvCall(Output, CdntWriteConsoleOutput, &Body, sizeof(Body),
                                    Cells, Count * sizeof(CHAR_INFO), NULL, 0, NULL, 0, NULL);
            else
                Status = ConDrvCall(Output, CdntReadConsoleOutput, &Body, sizeof(Body),
                                    NULL, 0, NULL, 0, Cells, Count * sizeof(CHAR_INFO), NULL);
            if (NT_SUCCESS(Status))
                *Region = Body.CharRegion;
            return Status;
        }

        case ConsolepGetTitle:
        {
            PCONSOLE_GETSETCONSOLETITLE Request = &Msg->Data.TitleRequest;
            CDNT_GETTITLE Body = { 0, Request->Unicode, FALSE };

            Status = ConDrvCall(NULL, CdntGetTitle, &Body, sizeof(Body), NULL, 0, NULL, 0,
                                Request->Title, Request->Length, &Information);
            Request->Length = NT_SUCCESS(Status) ? (ULONG)min(Information, (ULONG_PTR)Request->Length) : 0;
            return Status;
        }

        case ConsolepSetTitle:
        {
            PCONSOLE_GETSETCONSOLETITLE Request = &Msg->Data.TitleRequest;
            CDNT_SETTITLE Body = { Request->Unicode };

            return ConDrvCall(NULL, CdntSetTitle, &Body, sizeof(Body), Request->Title, Request->Length,
                              NULL, 0, NULL, 0, NULL);
        }

        case ConsolepGetConsoleWindow:
        {
            CDNT_GETCONSOLEWINDOW Body = { NULL };
            Status = CDCALL(NULL, CdntGetConsoleWindow, Body);
            Msg->Data.GetWindowRequest.WindowHandle = NT_SUCCESS(Status) ? Body.Window : NULL;
            return Status;
        }

        case ConsolepGetProcessList:
        {
            PCONSOLE_GETPROCESSLIST Request = &Msg->Data.GetProcessListRequest;
            CDNT_ULONG Body = { 0 };

            Status = ConDrvCall(NULL, CdntGetConsoleProcessList, &Body, sizeof(Body), NULL, 0, NULL, 0,
                                Request->ProcessIdsList, Request->ProcessCount * sizeof(DWORD), NULL);
            if (NT_SUCCESS(Status))
                Request->ProcessCount = Body.Value;
            return Status;
        }

        case ConsolepGetDisplayMode:
        {
            CDNT_ULONG Body = { 0 };
            Status = CDCALL(NULL, CdntGetDisplayMode, Body);
            Msg->Data.GetDisplayModeRequest.DisplayMode = Body.Value;
            return Status;
        }

        case ConsolepGetSelectionInfo:
        {
            CDNT_GETSELECTIONINFO Body;
            RtlZeroMemory(&Body, sizeof(Body));
            Status = CDCALL(NULL, CdntGetSelectionInfo, Body);
            Msg->Data.GetSelectionInfoRequest.Info = Body.Info;
            return Status;
        }

        case ConsolepGetMouseInfo:
        {
            CDNT_ULONG Body = { 0 };
            Status = CDCALL(NULL, CdntGetMouseInfo, Body);
            Msg->Data.GetMouseInfoRequest.NumButtons = Body.Value;
            return Status;
        }

        case ConsolepGetNumberOfFonts:
        {
            CDNT_ULONG Body = { 0 };
            Status = CDCALL(NULL, CdntGetNumberOfFonts, Body);
            Msg->Data.GetNumFontsRequest.NumFonts = Body.Value;
            return Status;
        }

        case ConsolepSetCursor:
            return ConDrvCheckBufferOfOldCall(Msg->Data.SetCursorRequest.OutputHandle);

        case ConsolepSetPalette:
            return ConDrvCheckBufferOfOldCall(Msg->Data.SetPaletteRequest.OutputHandle);

        case ConsolepOpenConsole:
            return ConDrvOpenConsole(&Msg->Data.OpenConsoleRequest);

        case ConsolepFree:
            return ConDrvDisconnect();

        case ConsolepAlloc:
        case ConsolepAttach:
            /* Already attached: the caller checks this before asking */
            return STATUS_ACCESS_DENIED;

        case ConsolepNotifyLastClose:
            return STATUS_SUCCESS;

        default:
            DPRINT1("ConDrv: console call %lu has no translation\n", ApiId);
            return STATUS_NOT_IMPLEMENTED;
    }
}

/*
 * Every console call of kernel32 goes through here. With a console of consrv
 * nothing changes; with a console of the driver the call is translated.
 */
NTSTATUS
NTAPI
ConsoleCallServer(
    _Inout_ PCSR_API_MESSAGE ApiMessage,
    _Inout_opt_ PCSR_CAPTURE_BUFFER CaptureBuffer,
    _In_ CSR_API_NUMBER ApiNumber,
    _In_ ULONG DataLength)
{
    PCONSOLE_API_MESSAGE Msg = (PCONSOLE_API_MESSAGE)ApiMessage;
    NTSTATUS Status;

    if (!ConDrvAttached || CSR_API_NUMBER_TO_SERVER_ID(ApiNumber) != CONSRV_SERVERDLL_INDEX)
        return CsrClientCallServer(ApiMessage, CaptureBuffer, ApiNumber, DataLength);

    _SEH2_TRY
    {
        Status = ConDrvTranslate(Msg, CSR_API_NUMBER_TO_API_ID(ApiNumber));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    Msg->Status = Status;
    return Status;
}

/* EOF */
