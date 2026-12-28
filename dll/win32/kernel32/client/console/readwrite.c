/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS system libraries
 * FILE:            dll/win32/kernel32/client/console/readwrite.c
 * PURPOSE:         Win32 Console Client read-write functions
 * PROGRAMMERS:     Emanuele Aliberti
 *                  Marty Dill
 *                  Filip Navara (xnavara@volny.cz)
 *                  Thomas Weidenmueller (w3seek@reactos.org)
 *                  Jeffrey Morlan
 */

/* INCLUDES *******************************************************************/

#include <k32.h>

#define NDEBUG
#include <debug.h>


/* See consrv/include/rect.h */
#define ConioRectHeight(Rect) \
    (((Rect)->Top > (Rect)->Bottom) ? 0 : ((Rect)->Bottom - (Rect)->Top + 1))
#define ConioRectWidth(Rect) \
    (((Rect)->Left > (Rect)->Right) ? 0 : ((Rect)->Right - (Rect)->Left + 1))


/* PRIVATE FUNCTIONS **********************************************************/

/*
 * A buffer of a console request that the caller cannot use is refused with ERROR_NOACCESS before any request
 * is sent and before any input is taken (as Windows does), instead of raising an exception in the caller.
 * The pages are checked (and a guard page is touched, as the stack does); the copies that follow stay under an
 * exception handler for a buffer that goes away in between.
 */
static
BOOLEAN
ConsoleBufferUsable(IN CONST VOID *Buffer,
                    IN ULONGLONG Size,
                    IN BOOLEAN Writable)
{
    MEMORY_BASIC_INFORMATION Info;
    ULONG_PTR Current = (ULONG_PTR)Buffer, End;

    if (Size == 0) return TRUE;
    if (!Buffer || Size > (ULONGLONG)~(ULONG_PTR)0 - Current) return FALSE;
    End = Current + (ULONG_PTR)Size;

    while (Current < End)
    {
        ULONG Protect;

        if (VirtualQuery((PVOID)Current, &Info, sizeof(Info)) < sizeof(Info) || Info.State != MEM_COMMIT)
            return FALSE;
        Protect = Info.Protect;
        if (Protect & PAGE_NOACCESS) return FALSE;
        if (Protect & PAGE_GUARD)
        {
            BOOLEAN Ok = TRUE;

            _SEH2_TRY
            {
                (VOID)*(volatile CONST UCHAR*)Current;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Ok = FALSE;
            }
            _SEH2_END;
            if (!Ok) return FALSE;
        }
        else if (Writable && !(Protect & (PAGE_READWRITE | PAGE_WRITECOPY |
                                          PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        {
            return FALSE;
        }
        Current = (ULONG_PTR)Info.BaseAddress + Info.RegionSize;
    }
    return TRUE;
}

#define CONSOLE_CHECK_BUFFER(Buffer, Size, Writable) \
    do { \
        if (!ConsoleBufferUsable((Buffer), (Size), (Writable))) \
        { \
            SetLastError(ERROR_NOACCESS); \
            return FALSE; \
        } \
    } while (0)

/*
 * A write that goes to the server in one request needs no check of the buffer before the call: the copy of the text
 * into the request is made under SEH and a buffer the caller cannot read ends the call with ERROR_NOACCESS. Only when
 * no capture buffer could be had, the buffer is looked at, so that a buffer that cannot be read is reported as that and
 * not as a lack of memory. (A write that has to be cut into several requests is checked once, before the first.)
 */
#define CONSOLE_NO_CAPTURE_BUFFER(Buffer, Size) \
    SetLastError(ConsoleBufferUsable((Buffer), (Size), FALSE) ? ERROR_NOT_ENOUGH_MEMORY : ERROR_NOACCESS)

/******************
 * Read functions *
 ******************/

/* The smallest transfer buffer of a console read the retry with a smaller buffer goes down to (the CSR heap is 64 kB) */
#define IN_READ_CAPTURE_MIN 0x400

static
BOOL
IntReadConsole(IN HANDLE hConsoleInput,
               OUT PVOID lpBuffer,
               IN DWORD nNumberOfCharsToRead,
               OUT LPDWORD lpNumberOfCharsRead,
               IN PCONSOLE_READCONSOLE_CONTROL pInputControl OPTIONAL,
               IN BOOLEAN bUnicode)
{
    BOOL Success;
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_READCONSOLE ReadConsoleRequest = &ApiMessage.Data.ReadConsoleRequest;
    PCSR_CAPTURE_BUFFER CaptureBuffer = NULL;
    ULONG CharSize, SizeBytes;

    DPRINT("IntReadConsole\n");

    CONSOLE_CHECK_BUFFER(lpBuffer, (ULONGLONG)nNumberOfCharsToRead * (bUnicode ? sizeof(WCHAR) : sizeof(CHAR)), TRUE);

    /* Set up the data to send to the Console Server */
    ReadConsoleRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    ReadConsoleRequest->InputHandle   = hConsoleInput;
    ReadConsoleRequest->Unicode       = bUnicode;

    /*
     * Retrieve the (current) Input EXE name string and length,
     * not NULL-terminated (always in UNICODE format).
     */
    ReadConsoleRequest->ExeLength =
        GetCurrentExeName((PWCHAR)ReadConsoleRequest->StaticBuffer,
                          sizeof(ReadConsoleRequest->StaticBuffer));

    /*** For DEBUGGING purposes ***/
    {
        UNICODE_STRING ExeName;
        ExeName.Length = ExeName.MaximumLength = ReadConsoleRequest->ExeLength;
        ExeName.Buffer = (PWCHAR)ReadConsoleRequest->StaticBuffer;
        DPRINT("IntReadConsole(ExeName = %wZ)\n", &ExeName);
    }
    /******************************/

    /* Determine the needed size */
    CharSize  = (bUnicode ? sizeof(WCHAR) : sizeof(CHAR));
    SizeBytes = nNumberOfCharsToRead * CharSize;

    ReadConsoleRequest->CaptureBufferSize =
    ReadConsoleRequest->NumBytes          = SizeBytes;

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than eighty
     * bytes are read. Otherwise a new buffer is allocated.
     * This behaviour is also expected in the server-side.
     */
    if (SizeBytes <= sizeof(ReadConsoleRequest->StaticBuffer))
    {
        ReadConsoleRequest->Buffer = ReadConsoleRequest->StaticBuffer;
        // CaptureBuffer = NULL;
    }
    else
    {
        /* Allocate a Capture Buffer */
        DWORD PreviousError = GetLastError();

        CaptureBuffer = CsrAllocateCaptureBuffer(1, SizeBytes);
        if (CaptureBuffer == NULL && SizeBytes > IN_READ_CAPTURE_MIN)
        {
            /*
             * The capture buffer lives in the 64 kB CSR heap, so a larger read can never get one
             * (and less when the heap is in use). A console read returns what the input buffer
             * holds (a line, or the pending keys), not necessarily as much as asked for, so ask
             * for the most that fits. Programs such as Bun read their standard input with a
             * buffer of 64 kB and more.
             */
            while (CaptureBuffer == NULL && SizeBytes > IN_READ_CAPTURE_MIN)
            {
                SizeBytes = (SizeBytes / 2) & ~(CharSize - 1);
                CaptureBuffer = CsrAllocateCaptureBuffer(1, SizeBytes);
            }
            ReadConsoleRequest->CaptureBufferSize =
            ReadConsoleRequest->NumBytes          = SizeBytes;
            /* The smaller buffer is no failure: leave the last error as the caller had it */
            if (CaptureBuffer) SetLastError(PreviousError);
        }
        if (CaptureBuffer == NULL)
        {
            DPRINT1("CsrAllocateCaptureBuffer failed!\n");
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }

        /* Allocate space in the Buffer */
        CsrAllocateMessagePointer(CaptureBuffer,
                                  SizeBytes,
                                  (PVOID*)&ReadConsoleRequest->Buffer);
    }

    ReadConsoleRequest->InitialNumBytes = 0;
    ReadConsoleRequest->CtrlWakeupMask  = 0;
    ReadConsoleRequest->ControlKeyState = 0;

    /*
     * From MSDN (ReadConsole function), the description
     * for pInputControl says:
     * "This parameter requires Unicode input by default.
     * For ANSI mode, set this parameter to NULL."
     */
    _SEH2_TRY
    {
        if (bUnicode && pInputControl &&
            pInputControl->nLength == sizeof(CONSOLE_READCONSOLE_CONTROL))
        {
            /* Sanity check */
            if (pInputControl->nInitialChars <= nNumberOfCharsToRead)
            {
                ReadConsoleRequest->InitialNumBytes =
                    pInputControl->nInitialChars * sizeof(WCHAR); // CharSize

                if (pInputControl->nInitialChars != 0)
                {
                    /*
                     * It is possible here to overwrite the static buffer, in case
                     * the number of bytes to read was smaller than the static buffer.
                     * In this case, this means we are continuing a pending read,
                     * and we do not need in fact the executable name that was
                     * stored in the static buffer because it was first grabbed when
                     * we started the first read.
                     */
                    RtlCopyMemory(ReadConsoleRequest->Buffer,
                                  lpBuffer,
                                  ReadConsoleRequest->InitialNumBytes);
                }

                ReadConsoleRequest->CtrlWakeupMask = pInputControl->dwCtrlWakeupMask;
            }
            else
            {
                /* More initial characters than the buffer holds: the read is refused */
                if (CaptureBuffer) CsrFreeCaptureBuffer(CaptureBuffer);
                SetLastError(ERROR_INVALID_PARAMETER);
                _SEH2_YIELD(return FALSE);
            }
        }
        else
        {
            /* We are in a situation where pInputControl has no meaning */
            pInputControl = NULL;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        // HACK
        if (CaptureBuffer) CsrFreeCaptureBuffer(CaptureBuffer);
        SetLastError(ERROR_NOACCESS);
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    /* FIXME: Check for sanity */
/*
    if (!NT_SUCCESS(Status) && pInputControl)
    {
        // Free CaptureBuffer if needed
        // Set last error to last status
        // Return FALSE
    }
*/

    /* Call the server */
    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        CaptureBuffer,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepReadConsole),
                        sizeof(*ReadConsoleRequest));

    /* Check for success */
    Success = NT_SUCCESS(ApiMessage.Status);

    /* Retrieve the results */
    if (Success)
    {
        _SEH2_TRY
        {
            *lpNumberOfCharsRead = ReadConsoleRequest->NumBytes / CharSize;

            if (bUnicode && pInputControl)
                pInputControl->dwControlKeyState = ReadConsoleRequest->ControlKeyState;

            RtlCopyMemory(lpBuffer,
                          ReadConsoleRequest->Buffer,
                          ReadConsoleRequest->NumBytes);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_NOACCESS);
            Success = FALSE;
        }
        _SEH2_END;
    }
    else
    {
        BaseSetLastNTError(ApiMessage.Status);
    }

    /* Release the capture buffer if needed */
    if (CaptureBuffer) CsrFreeCaptureBuffer(CaptureBuffer);

    if (Success)
    {
        /* Yield execution to another thread if Ctrl-C or Ctrl-Break happened */
        if (ApiMessage.Status == STATUS_ALERTED /* || ApiMessage.Status == STATUS_CANCELLED */)
        {
            NtYieldExecution();
            SetLastError(ERROR_OPERATION_ABORTED); // STATUS_CANCELLED
        }
    }

    /* Return success status */
    return Success;
}


static
BOOL
IntGetConsoleInput(IN HANDLE hConsoleInput,
                   OUT PINPUT_RECORD lpBuffer,
                   IN DWORD nLength,
                   OUT LPDWORD lpNumberOfEventsRead,
                   IN WORD wFlags,
                   IN BOOLEAN bUnicode)
{
    BOOL Success;
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_GETINPUT GetInputRequest = &ApiMessage.Data.GetInputRequest;
    PCSR_CAPTURE_BUFFER CaptureBuffer = NULL;

    /* A console of the console driver has ordinary file handles */
    if (!IsConsoleHandle(hConsoleInput) && !ConDrvAttached)
    {
        _SEH2_TRY
        {
            *lpNumberOfEventsRead = 0;
            SetLastError(ERROR_INVALID_HANDLE);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_INVALID_ACCESS);
        }
        _SEH2_END;

        return FALSE;
    }

    DPRINT("IntGetConsoleInput: %lx %p\n", nLength, lpNumberOfEventsRead);

    CONSOLE_CHECK_BUFFER(lpBuffer, (ULONGLONG)nLength * sizeof(INPUT_RECORD), TRUE);

    /* Set up the data to send to the Console Server */
    GetInputRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    GetInputRequest->InputHandle   = hConsoleInput;
    GetInputRequest->NumRecords    = nLength;
    GetInputRequest->Flags         = wFlags;
    GetInputRequest->Unicode       = bUnicode;

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than five
     * input records are read. Otherwise a new buffer is allocated.
     * This behaviour is also expected in the server-side.
     */
    if (nLength <= sizeof(GetInputRequest->RecordStaticBuffer)/sizeof(INPUT_RECORD))
    {
        GetInputRequest->RecordBufPtr = GetInputRequest->RecordStaticBuffer;
        // CaptureBuffer = NULL;
    }
    else
    {
        ULONG Size = nLength * sizeof(INPUT_RECORD);
        DWORD PreviousError = GetLastError();

        /* Allocate a Capture Buffer */
        CaptureBuffer = CsrAllocateCaptureBuffer(1, Size);
        if (CaptureBuffer == NULL && Size > IN_READ_CAPTURE_MIN)
        {
            /* As for the characters of a read: ask for the most records that fit the CSR heap */
            while (CaptureBuffer == NULL && Size > IN_READ_CAPTURE_MIN)
            {
                nLength /= 2;
                Size = nLength * sizeof(INPUT_RECORD);
                CaptureBuffer = CsrAllocateCaptureBuffer(1, Size);
            }
            GetInputRequest->NumRecords = nLength;
            if (CaptureBuffer) SetLastError(PreviousError);
        }
        if (CaptureBuffer == NULL)
        {
            DPRINT1("CsrAllocateCaptureBuffer failed!\n");
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }

        /* Allocate space in the Buffer */
        CsrAllocateMessagePointer(CaptureBuffer,
                                  Size,
                                  (PVOID*)&GetInputRequest->RecordBufPtr);
    }

    /* Call the server */
    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        CaptureBuffer,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepGetConsoleInput),
                        sizeof(*GetInputRequest));

    /* Check for success */
    Success = NT_SUCCESS(ApiMessage.Status);

    /* Retrieve the results */
    _SEH2_TRY
    {
        DPRINT("Events read: %lx\n", GetInputRequest->NumRecords);
        *lpNumberOfEventsRead = GetInputRequest->NumRecords;

        if (Success)
        {
            RtlCopyMemory(lpBuffer,
                          GetInputRequest->RecordBufPtr,
                          GetInputRequest->NumRecords * sizeof(INPUT_RECORD));
        }
        else
        {
            BaseSetLastNTError(ApiMessage.Status);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastError(ERROR_NOACCESS);
        Success = FALSE;
    }
    _SEH2_END;

    /* Release the capture buffer if needed */
    if (CaptureBuffer) CsrFreeCaptureBuffer(CaptureBuffer);

    /* Return success status */
    return Success;
}


static
BOOL
IntReadConsoleOutput(IN HANDLE hConsoleOutput,
                     OUT PCHAR_INFO lpBuffer,
                     IN COORD dwBufferSize,
                     IN COORD dwBufferCoord,
                     IN OUT PSMALL_RECT lpReadRegion,
                     IN BOOLEAN bUnicode)
{
    BOOL Success;
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_READOUTPUT ReadOutputRequest = &ApiMessage.Data.ReadOutputRequest;
    PCSR_CAPTURE_BUFFER CaptureBuffer = NULL;

    SHORT SizeX, SizeY;
    ULONG NumCells;

    /* Set up the data to send to the Console Server */
    ReadOutputRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    ReadOutputRequest->OutputHandle  = hConsoleOutput;
    ReadOutputRequest->Unicode       = bUnicode;

    /* Update lpReadRegion */
    _SEH2_TRY
    {
        SizeX = min(dwBufferSize.X - dwBufferCoord.X, ConioRectWidth(lpReadRegion));
        SizeY = min(dwBufferSize.Y - dwBufferCoord.Y, ConioRectHeight(lpReadRegion));
        if (SizeX <= 0 || SizeY <= 0)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            _SEH2_YIELD(return FALSE);
        }
        lpReadRegion->Right  = lpReadRegion->Left + SizeX - 1;
        lpReadRegion->Bottom = lpReadRegion->Top  + SizeY - 1;

        ReadOutputRequest->ReadRegion = *lpReadRegion;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastError(ERROR_INVALID_ACCESS);
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    NumCells = SizeX * SizeY;
    DPRINT("IntReadConsoleOutput: (%d x %d)\n", SizeX, SizeY);

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than one
     * cell is read. Otherwise a new buffer is allocated.
     * This behaviour is also expected in the server-side.
     */
    if (NumCells <= 1)
    {
        ReadOutputRequest->CharInfo = &ReadOutputRequest->StaticBuffer;
        // CaptureBuffer = NULL;
    }
    else
    {
        ULONG Size = NumCells * sizeof(CHAR_INFO);

        /* Allocate a Capture Buffer */
        CaptureBuffer = CsrAllocateCaptureBuffer(1, Size);
        if (CaptureBuffer == NULL)
        {
            DPRINT1("CsrAllocateCaptureBuffer failed with size %ld!\n", Size);
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }

        /* Allocate space in the Buffer */
        CsrAllocateMessagePointer(CaptureBuffer,
                                  Size,
                                  (PVOID*)&ReadOutputRequest->CharInfo);
    }

    /* Call the server */
    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        CaptureBuffer,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepReadConsoleOutput),
                        sizeof(*ReadOutputRequest));

    /* Check for success */
    Success = NT_SUCCESS(ApiMessage.Status);

    /* Retrieve the results */
    _SEH2_TRY
    {
        *lpReadRegion = ReadOutputRequest->ReadRegion;

        if (Success)
        {
#if 0
            SHORT x, X;
#endif
            SHORT y, Y;

            /* Copy into the buffer */

            SizeX = ConioRectWidth(&ReadOutputRequest->ReadRegion);

            for (y = 0, Y = ReadOutputRequest->ReadRegion.Top; Y <= ReadOutputRequest->ReadRegion.Bottom; ++y, ++Y)
            {
                RtlCopyMemory(lpBuffer + (y + dwBufferCoord.Y) * dwBufferSize.X + dwBufferCoord.X,
                              ReadOutputRequest->CharInfo + y * SizeX,
                              SizeX * sizeof(CHAR_INFO));
#if 0
                for (x = 0, X = ReadOutputRequest->ReadRegion.Left; X <= ReadOutputRequest->ReadRegion.Right; ++x, ++X)
                {
                    *(lpBuffer + (y + dwBufferCoord.Y) * dwBufferSize.X + (x + dwBufferCoord.X)) =
                    *(ReadOutputRequest->CharInfo + y * SizeX + x);
                }
#endif
            }
        }
        else
        {
            BaseSetLastNTError(ApiMessage.Status);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastError(ERROR_INVALID_ACCESS);
        Success = FALSE;
    }
    _SEH2_END;

    /* Release the capture buffer if needed */
    if (CaptureBuffer) CsrFreeCaptureBuffer(CaptureBuffer);

    /* Return success status */
    return Success;
}


static
BOOL
IntReadConsoleOutputCode(IN HANDLE hConsoleOutput,
                         IN CODE_TYPE CodeType,
                         OUT PVOID pCode,
                         IN DWORD nLength,
                         IN COORD dwReadCoord,
                         OUT LPDWORD lpNumberOfCodesRead)
{
    BOOL Success;
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_READOUTPUTCODE ReadOutputCodeRequest = &ApiMessage.Data.ReadOutputCodeRequest;
    PCSR_CAPTURE_BUFFER CaptureBuffer = NULL;
    ULONG CodeSize, SizeBytes;

    DPRINT("IntReadConsoleOutputCode\n");

    if ( (CodeType != CODE_ASCII    ) &&
         (CodeType != CODE_UNICODE  ) &&
         (CodeType != CODE_ATTRIBUTE) )
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Set up the data to send to the Console Server */
    ReadOutputCodeRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    ReadOutputCodeRequest->OutputHandle  = hConsoleOutput;
    ReadOutputCodeRequest->Coord         = dwReadCoord;
    ReadOutputCodeRequest->NumCodes      = nLength;

    /* Determine the needed size */
    ReadOutputCodeRequest->CodeType = CodeType;
    switch (CodeType)
    {
        case CODE_ASCII:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, AsciiChar);
            break;

        case CODE_UNICODE:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, UnicodeChar);
            break;

        case CODE_ATTRIBUTE:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, Attribute);
            break;
    }
    SizeBytes = nLength * CodeSize;

    CONSOLE_CHECK_BUFFER(pCode, (ULONGLONG)nLength * CodeSize, TRUE);

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than eighty
     * bytes are read. Otherwise a new buffer is allocated.
     * This behaviour is also expected in the server-side.
     */
    if (SizeBytes <= sizeof(ReadOutputCodeRequest->CodeStaticBuffer))
    {
        ReadOutputCodeRequest->pCode = ReadOutputCodeRequest->CodeStaticBuffer;
        // CaptureBuffer = NULL;
    }
    else
    {
        /* Allocate a Capture Buffer */
        CaptureBuffer = CsrAllocateCaptureBuffer(1, SizeBytes);
        if (CaptureBuffer == NULL)
        {
            DPRINT1("CsrAllocateCaptureBuffer failed!\n");
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }

        /* Allocate space in the Buffer */
        CsrAllocateMessagePointer(CaptureBuffer,
                                  SizeBytes,
                                  (PVOID*)&ReadOutputCodeRequest->pCode);
    }

    /* Call the server */
    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        CaptureBuffer,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepReadConsoleOutputString),
                        sizeof(*ReadOutputCodeRequest));

    /* Check for success */
    Success = NT_SUCCESS(ApiMessage.Status);

    /* Retrieve the results */
    _SEH2_TRY
    {
        *lpNumberOfCodesRead = ReadOutputCodeRequest->NumCodes;

        if (Success)
        {
            RtlCopyMemory(pCode,
                          ReadOutputCodeRequest->pCode,
                          ReadOutputCodeRequest->NumCodes * CodeSize);
        }
        else
        {
            BaseSetLastNTError(ApiMessage.Status);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastError(ERROR_NOACCESS);
        Success = FALSE;
    }
    _SEH2_END;

    /* Release the capture buffer if needed */
    if (CaptureBuffer) CsrFreeCaptureBuffer(CaptureBuffer);

    /* Return success status */
    return Success;
}


/*******************
 * Write functions *
 *******************/

/* The most characters of one write request to the console server (the transfer buffer is a CSR capture buffer, and the CSR heap is 64 kB) */
#define OUT_WRITE_CHUNK_MAX  0x4000

static
BOOL
IntWriteConsoleChunk(IN HANDLE hConsoleOutput,
                     IN PVOID lpBuffer,
                     IN DWORD nNumberOfCharsToWrite,
                     OUT LPDWORD lpNumberOfCharsWritten,
                     LPVOID lpReserved,
                     IN BOOLEAN bUnicode)
{
    BOOL Success;
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_WRITECONSOLE WriteConsoleRequest = &ApiMessage.Data.WriteConsoleRequest;
    PCSR_CAPTURE_BUFFER CaptureBuffer = NULL;
    ULONG CharSize, SizeBytes;

    DPRINT("IntWriteConsole\n");

    /* Set up the data to send to the Console Server */
    WriteConsoleRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    WriteConsoleRequest->OutputHandle  = hConsoleOutput;
    WriteConsoleRequest->Unicode       = bUnicode;

    /* Those members are unused by the client, on Windows */
    WriteConsoleRequest->Reserved1 = 0;
    // WriteConsoleRequest->Reserved2 = {0};

    /* Determine the needed size */
    CharSize  = (bUnicode ? sizeof(WCHAR) : sizeof(CHAR));
    SizeBytes = nNumberOfCharsToWrite * CharSize;

    WriteConsoleRequest->NumBytes = SizeBytes;

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than eighty
     * bytes are written. Otherwise a new buffer is allocated.
     * This behaviour is also expected in the server-side.
     */
    if (SizeBytes <= sizeof(WriteConsoleRequest->StaticBuffer))
    {
        WriteConsoleRequest->Buffer = WriteConsoleRequest->StaticBuffer;
        // CaptureBuffer = NULL;
        WriteConsoleRequest->UsingStaticBuffer = TRUE;

        _SEH2_TRY
        {
            RtlCopyMemory(WriteConsoleRequest->Buffer,
                          lpBuffer,
                          SizeBytes);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_NOACCESS);
            _SEH2_YIELD(return FALSE);
        }
        _SEH2_END;
    }
    else
    {
        /* Allocate a Capture Buffer */
        CaptureBuffer = CsrAllocateCaptureBuffer(1, SizeBytes);
        if (CaptureBuffer == NULL)
        {
            DPRINT1("CsrAllocateCaptureBuffer failed!\n");
            CONSOLE_NO_CAPTURE_BUFFER(lpBuffer, SizeBytes);
            return FALSE;
        }

        /* Capture the buffer to write */
        _SEH2_TRY
        {
            CsrCaptureMessageBuffer(CaptureBuffer,
                                    (PVOID)lpBuffer,
                                    SizeBytes,
                                    (PVOID*)&WriteConsoleRequest->Buffer);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* the buffer went away after it was checked */
            CsrFreeCaptureBuffer(CaptureBuffer);
            SetLastError(ERROR_NOACCESS);
            _SEH2_YIELD(return FALSE);
        }
        _SEH2_END;
        WriteConsoleRequest->UsingStaticBuffer = FALSE;
    }

    /* Call the server */
    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        CaptureBuffer,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepWriteConsole),
                        sizeof(*WriteConsoleRequest));

    /* Check for success */
    Success = NT_SUCCESS(ApiMessage.Status);

    /* Release the capture buffer if needed */
    if (CaptureBuffer) CsrFreeCaptureBuffer(CaptureBuffer);

    /* Retrieve the results. NOTE: lpNumberOfCharsWritten optional since Vista+ */
    if (Success && lpNumberOfCharsWritten)
    {
        _SEH2_TRY
        {
            *lpNumberOfCharsWritten = WriteConsoleRequest->NumBytes / CharSize;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_INVALID_ACCESS);
            Success = FALSE;
        }
        _SEH2_END;
    }
    else if (!Success)
    {
        BaseSetLastNTError(ApiMessage.Status);
    }

    /* Return success status */
    return Success;
}


/* Whether a byte is a lead byte, from the lead byte ranges of GetCPInfo (pairs, ended by a pair of zeros) */
static
BOOL
IntIsLeadByte(IN const BYTE *LeadByte, IN BYTE Byte)
{
    ULONG i;

    for (i = 0; i < MAX_LEADBYTES && (LeadByte[i] || LeadByte[i + 1]); i += 2)
    {
        if (Byte >= LeadByte[i] && Byte <= LeadByte[i + 1]) return TRUE;
    }
    return FALSE;
}

/* How the pieces of a text in the output code page are cut at characters */
typedef struct _CONSOLE_CUT
{
    BOOL Unicode;
    BOOL Utf8;
    BOOL Dbcs;
    CPINFO CpInfo;
} CONSOLE_CUT;

static
VOID
IntCutInit(OUT CONSOLE_CUT *Cut, IN BOOL bUnicode)
{
    UINT CodePage;

    Cut->Unicode = bUnicode;
    Cut->Utf8 = Cut->Dbcs = FALSE;
    if (bUnicode) return;

    CodePage = GetConsoleOutputCP();
    if (CodePage == CP_UTF8)
    {
        Cut->Utf8 = TRUE;
    }
    else if (CodePage != CP_UTF7)
    {
        /* Only a double byte code page needs a walk over the text; the query must not change the last error */
        DWORD LastError = GetLastError();

        Cut->Dbcs = GetCPInfo(CodePage, &Cut->CpInfo) && Cut->CpInfo.MaxCharSize == 2;
        SetLastError(LastError);
    }
}

/*
 * The length of a piece that starts at Text (on a character) and is cut at Piece, when more text follows it:
 * a piece does not end between the two units of a surrogate pair, inside a UTF-8 sequence, or between a lead byte
 * and its trail byte.
 */
static
DWORD
IntCutPiece(IN CONSOLE_CUT *Cut, IN const VOID *Text, IN DWORD Piece)
{
    if (Cut->Unicode)
    {
        const WCHAR *Chars = Text;

        if (Piece > 1 && IS_HIGH_SURROGATE(Chars[Piece - 1]) && IS_LOW_SURROGATE(Chars[Piece])) Piece--;
    }
    else if (Cut->Utf8)
    {
        const BYTE *Bytes = Text;

        /* the next piece must not begin with a continuation byte */
        while (Piece > 1 && (Bytes[Piece] & 0xC0) == 0x80) Piece--;
    }
    else if (Cut->Dbcs)
    {
        const BYTE *Bytes = Text;
        DWORD At = 0;

        /* find where the character that contains the cut begins */
        while (At < Piece)
        {
            DWORD Next = At + (IntIsLeadByte(Cut->CpInfo.LeadByte, Bytes[At]) ? 2 : 1);

            if (Next > Piece) { if (At) Piece = At; break; }
            At = Next;
        }
    }
    return Piece;
}

/*
 * A write of any size: the text goes to the console server in pieces that fit a capture buffer, one after the other, so
 * that all of it is written (WriteConsole documents no size limit). A piece never ends inside a character: not between
 * the two units of a surrogate pair, and, for the ANSI form, not inside a multibyte character of the output code page.
 *
 * The pieces are separate requests to the server, and the server takes the console lock for each one. Two threads that
 * each write a large text to one console can therefore interleave at the boundary of a piece (16384 characters at most).
 */
static
BOOL
IntWriteConsole(IN HANDLE hConsoleOutput,
                IN PVOID lpBuffer,
                IN DWORD nNumberOfCharsToWrite,
                OUT LPDWORD lpNumberOfCharsWritten,
                LPVOID lpReserved,
                IN BOOLEAN bUnicode)
{
    DWORD Done = 0, Piece, Written, Limit = OUT_WRITE_CHUNK_MAX;
    CONSOLE_CUT Cut;
    BOOL Success = TRUE;

    if (nNumberOfCharsToWrite <= OUT_WRITE_CHUNK_MAX)
    {
        return IntWriteConsoleChunk(hConsoleOutput, lpBuffer, nNumberOfCharsToWrite,
                                    lpNumberOfCharsWritten, lpReserved, bUnicode);
    }

    CONSOLE_CHECK_BUFFER(lpBuffer, (ULONGLONG)nNumberOfCharsToWrite * (bUnicode ? sizeof(WCHAR) : sizeof(CHAR)), FALSE);
    IntCutInit(&Cut, bUnicode);

    while (Done < nNumberOfCharsToWrite)
    {
        PUCHAR Text = (PUCHAR)lpBuffer + (ULONG_PTR)Done * (bUnicode ? sizeof(WCHAR) : sizeof(CHAR));

        Piece = min(nNumberOfCharsToWrite - Done, Limit);
        if (Done + Piece < nNumberOfCharsToWrite)
            Piece = IntCutPiece(&Cut, Text, Piece); /* not the last piece: do not cut a character */

        Written = 0;
        Success = IntWriteConsoleChunk(hConsoleOutput, Text, Piece, &Written, lpReserved, bUnicode);
        if (!Success && GetLastError() == ERROR_NOT_ENOUGH_MEMORY && Limit > 0x400)
        {
            /* the CSR heap is in use by others: a smaller piece */
            Limit /= 2;
            continue;
        }
        if (!Success) break;
        Done += Written;
        if (Written < Piece) break;
    }

    /* As for a short text, a write that failed with nothing written leaves the count alone */
    if (lpNumberOfCharsWritten && (Success || Done))
    {
        _SEH2_TRY
        {
            *lpNumberOfCharsWritten = Done;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_INVALID_ACCESS);
            Success = FALSE;
        }
        _SEH2_END;
    }
    return Success;
}


/* A pipe or a socket is a valid handle, only not one that these calls can write to: they fail with another error */
static
BOOL
IntWriteConsoleOrPipeError(IN HANDLE hConsoleOutput,
                           IN PVOID lpBuffer,
                           IN DWORD nNumberOfCharsToWrite,
                           OUT LPDWORD lpNumberOfCharsWritten,
                           LPVOID lpReserved,
                           IN BOOLEAN bUnicode)
{
    BOOL Success = IntWriteConsole(hConsoleOutput, lpBuffer, nNumberOfCharsToWrite,
                                   lpNumberOfCharsWritten, lpReserved, bUnicode);

    if (!Success && GetLastError() == ERROR_INVALID_HANDLE)
        SetLastError(GetFileType(hConsoleOutput) == FILE_TYPE_PIPE ? ERROR_INVALID_FUNCTION : ERROR_INVALID_HANDLE);

    return Success;
}


static
BOOL
IntWriteConsoleInput(IN HANDLE hConsoleInput,
                     IN PINPUT_RECORD lpBuffer,
                     IN DWORD nLength,
                     OUT LPDWORD lpNumberOfEventsWritten,
                     IN BOOLEAN bUnicode,
                     IN BOOLEAN bAppendToEnd)
{
    BOOL Success;
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_WRITEINPUT WriteInputRequest = &ApiMessage.Data.WriteInputRequest;
    PCSR_CAPTURE_BUFFER CaptureBuffer = NULL;

    DPRINT("IntWriteConsoleInput: %lx %p\n", nLength, lpNumberOfEventsWritten);

    /* Set up the data to send to the Console Server */
    WriteInputRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    WriteInputRequest->InputHandle   = hConsoleInput;
    WriteInputRequest->NumRecords    = nLength;
    WriteInputRequest->Unicode       = bUnicode;
    WriteInputRequest->AppendToEnd   = bAppendToEnd;

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than five
     * input records are written. Otherwise a new buffer is allocated.
     * This behaviour is also expected in the server-side.
     */
    if (nLength <= sizeof(WriteInputRequest->RecordStaticBuffer)/sizeof(INPUT_RECORD))
    {
        WriteInputRequest->RecordBufPtr = WriteInputRequest->RecordStaticBuffer;
        // CaptureBuffer = NULL;

        _SEH2_TRY
        {
            RtlCopyMemory(WriteInputRequest->RecordBufPtr,
                          lpBuffer,
                          nLength * sizeof(INPUT_RECORD));
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_NOACCESS);
            _SEH2_YIELD(return FALSE);
        }
        _SEH2_END;
    }
    else
    {
        ULONG Size = nLength * sizeof(INPUT_RECORD);

        /* Allocate a Capture Buffer */
        CaptureBuffer = CsrAllocateCaptureBuffer(1, Size);
        if (CaptureBuffer == NULL)
        {
            DPRINT1("CsrAllocateCaptureBuffer failed!\n");
            CONSOLE_NO_CAPTURE_BUFFER(lpBuffer, Size);
            return FALSE;
        }

        /* Capture the user buffer */
        _SEH2_TRY
        {
            CsrCaptureMessageBuffer(CaptureBuffer,
                                    lpBuffer,
                                    Size,
                                    (PVOID*)&WriteInputRequest->RecordBufPtr);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* the buffer went away after it was checked */
            CsrFreeCaptureBuffer(CaptureBuffer);
            SetLastError(ERROR_NOACCESS);
            _SEH2_YIELD(return FALSE);
        }
        _SEH2_END;
    }

    /* Call the server */
    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        CaptureBuffer,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepWriteConsoleInput),
                        sizeof(*WriteInputRequest));

    /* Check for success */
    Success = NT_SUCCESS(ApiMessage.Status);

    /* Release the capture buffer if needed */
    if (CaptureBuffer) CsrFreeCaptureBuffer(CaptureBuffer);

    /* Retrieve the results */
    _SEH2_TRY
    {
        DPRINT("Events written: %lx\n", WriteInputRequest->NumRecords);
        *lpNumberOfEventsWritten = WriteInputRequest->NumRecords;

        if (!Success)
            BaseSetLastNTError(ApiMessage.Status);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastError(ERROR_INVALID_ACCESS);
        Success = FALSE;
    }
    _SEH2_END;

    /* Return success status */
    return Success;
}


static
BOOL
IntWriteConsoleOutput(IN HANDLE hConsoleOutput,
                      IN CONST CHAR_INFO *lpBuffer,
                      IN COORD dwBufferSize,
                      IN COORD dwBufferCoord,
                      IN OUT PSMALL_RECT lpWriteRegion,
                      IN BOOLEAN bUnicode)
{
    BOOL Success;
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_WRITEOUTPUT WriteOutputRequest = &ApiMessage.Data.WriteOutputRequest;
    PCSR_CAPTURE_BUFFER CaptureBuffer = NULL;

    SHORT SizeX, SizeY;
    ULONG NumCells;

    /* Set up the data to send to the Console Server */
    WriteOutputRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    WriteOutputRequest->OutputHandle  = hConsoleOutput;
    WriteOutputRequest->Unicode       = bUnicode;

    /* Update lpWriteRegion */
    _SEH2_TRY
    {
        SizeX = min(dwBufferSize.X - dwBufferCoord.X, ConioRectWidth(lpWriteRegion));
        SizeY = min(dwBufferSize.Y - dwBufferCoord.Y, ConioRectHeight(lpWriteRegion));
        if (SizeX <= 0 || SizeY <= 0)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            _SEH2_YIELD(return FALSE);
        }
        lpWriteRegion->Right  = lpWriteRegion->Left + SizeX - 1;
        lpWriteRegion->Bottom = lpWriteRegion->Top  + SizeY - 1;

        WriteOutputRequest->WriteRegion = *lpWriteRegion;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastError(ERROR_INVALID_ACCESS);
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    NumCells = SizeX * SizeY;
    DPRINT("IntWriteConsoleOutput: (%d x %d)\n", SizeX, SizeY);

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than one
     * cell is written. Otherwise a new buffer is allocated.
     * This behaviour is also expected in the server-side.
     */
    if (NumCells <= 1)
    {
        WriteOutputRequest->CharInfo = &WriteOutputRequest->StaticBuffer;
        // CaptureBuffer = NULL;
        WriteOutputRequest->UseVirtualMemory = FALSE;
    }
    else
    {
        ULONG Size = NumCells * sizeof(CHAR_INFO);

        /* Allocate a Capture Buffer */
        CaptureBuffer = CsrAllocateCaptureBuffer(1, Size);
        if (CaptureBuffer)
        {
            /* Allocate space in the Buffer */
            CsrAllocateMessagePointer(CaptureBuffer,
                                      Size,
                                      (PVOID*)&WriteOutputRequest->CharInfo);
            WriteOutputRequest->UseVirtualMemory = FALSE;
        }
        else
        {
            /*
             * CsrAllocateCaptureBuffer failed because we tried to allocate
             * a too large (>= 64 kB, size of the CSR heap) data buffer.
             * To circumvent this, Windows uses a trick (that we reproduce for
             * compatibility reasons): we allocate a heap buffer in the process'
             * memory, and CSR will read it via NtReadVirtualMemory.
             */
            DPRINT1("CsrAllocateCaptureBuffer failed with size %ld, let's use local heap buffer...\n", Size);

            WriteOutputRequest->CharInfo = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
            WriteOutputRequest->UseVirtualMemory = TRUE;

            /* Bail out if we still cannot allocate memory */
            if (WriteOutputRequest->CharInfo == NULL)
            {
                DPRINT1("Failed to allocate heap buffer with size %ld!\n", Size);
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return FALSE;
            }
        }
    }

    /* Capture the user buffer contents */
    _SEH2_TRY
    {
#if 0
        SHORT x, X;
#endif
        SHORT y, Rows;

        /* Copy into the buffer */

        SizeX = ConioRectWidth(&WriteOutputRequest->WriteRegion);

        /* Count the rows: the region can end at the largest SHORT, which a row number never passes */
        Rows = ConioRectHeight(&WriteOutputRequest->WriteRegion);

        for (y = 0; y < Rows; ++y)
        {
            RtlCopyMemory(WriteOutputRequest->CharInfo + y * SizeX,
                          lpBuffer + (y + dwBufferCoord.Y) * dwBufferSize.X + dwBufferCoord.X,
                          SizeX * sizeof(CHAR_INFO));
#if 0
            for (x = 0, X = WriteOutputRequest->WriteRegion.Left; X <= WriteOutputRequest->WriteRegion.Right; ++x, ++X)
            {
                *(WriteOutputRequest->CharInfo + y * SizeX + x) =
                *(lpBuffer + (y + dwBufferCoord.Y) * dwBufferSize.X + (x + dwBufferCoord.X));
            }
#endif
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        /* Give the buffer back: the CSR heap is 64 kB for the whole process */
        if (CaptureBuffer)
            CsrFreeCaptureBuffer(CaptureBuffer);
        else if (WriteOutputRequest->UseVirtualMemory)
            RtlFreeHeap(RtlGetProcessHeap(), 0, WriteOutputRequest->CharInfo);
        SetLastError(ERROR_INVALID_ACCESS);
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    /* Call the server */
    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        CaptureBuffer,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepWriteConsoleOutput),
                        sizeof(*WriteOutputRequest));

    /* Check for success */
    Success = NT_SUCCESS(ApiMessage.Status);

    /* Release the capture buffer if needed */
    if (CaptureBuffer)
    {
        CsrFreeCaptureBuffer(CaptureBuffer);
    }
    else
    {
        /* If we used a heap buffer, free it */
        if (WriteOutputRequest->UseVirtualMemory)
            RtlFreeHeap(RtlGetProcessHeap(), 0, WriteOutputRequest->CharInfo);
    }

    /* Retrieve the results */
    _SEH2_TRY
    {
        *lpWriteRegion = WriteOutputRequest->WriteRegion;

        if (!Success)
            BaseSetLastNTError(ApiMessage.Status);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastError(ERROR_INVALID_ACCESS);
        Success = FALSE;
    }
    _SEH2_END;

    /* Return success status */
    return Success;
}


/* The most bytes of the codes of one request to the console server (the transfer buffer is a CSR capture buffer, and the CSR heap is 64 kB) */
#define OUT_CODE_CHUNK_BYTES  0x8000

/* EndCoord, when it is given, receives the cell that follows the last one the server wrote */
static
BOOL
IntWriteConsoleOutputCodeChunk(IN HANDLE hConsoleOutput,
                               IN CODE_TYPE CodeType,
                               IN CONST VOID *pCode,
                               IN DWORD nLength,
                               IN COORD dwWriteCoord,
                               OUT LPDWORD lpNumberOfCodesWritten,
                               OUT PCOORD EndCoord OPTIONAL)
{
    BOOL Success;
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_WRITEOUTPUTCODE WriteOutputCodeRequest = &ApiMessage.Data.WriteOutputCodeRequest;
    PCSR_CAPTURE_BUFFER CaptureBuffer = NULL;
    ULONG CodeSize, SizeBytes;

    if ( (CodeType != CODE_ASCII    ) &&
         (CodeType != CODE_UNICODE  ) &&
         (CodeType != CODE_ATTRIBUTE) )
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    DPRINT("IntWriteConsoleOutputCode\n");

    /* Set up the data to send to the Console Server */
    WriteOutputCodeRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    WriteOutputCodeRequest->OutputHandle  = hConsoleOutput;
    WriteOutputCodeRequest->Coord         = dwWriteCoord;
    WriteOutputCodeRequest->NumCodes      = nLength;

    /* Determine the needed size */
    WriteOutputCodeRequest->CodeType = CodeType;
    switch (CodeType)
    {
        case CODE_ASCII:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, AsciiChar);
            break;

        case CODE_UNICODE:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, UnicodeChar);
            break;

        case CODE_ATTRIBUTE:
            CodeSize = RTL_FIELD_SIZE(CODE_ELEMENT, Attribute);
            break;
    }
    SizeBytes = nLength * CodeSize;

    /*
     * For optimization purposes, Windows (and hence ReactOS, too, for
     * compatibility reasons) uses a static buffer if no more than eighty
     * bytes are written. Otherwise a new buffer is allocated.
     * This behaviour is also expected in the server-side.
     */
    if (SizeBytes <= sizeof(WriteOutputCodeRequest->CodeStaticBuffer))
    {
        WriteOutputCodeRequest->pCode = WriteOutputCodeRequest->CodeStaticBuffer;
        // CaptureBuffer = NULL;

        _SEH2_TRY
        {
            RtlCopyMemory(WriteOutputCodeRequest->pCode,
                          pCode,
                          SizeBytes);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_NOACCESS);
            _SEH2_YIELD(return FALSE);
        }
        _SEH2_END;
    }
    else
    {
        /* Allocate a Capture Buffer */
        CaptureBuffer = CsrAllocateCaptureBuffer(1, SizeBytes);
        if (CaptureBuffer == NULL)
        {
            DPRINT1("CsrAllocateCaptureBuffer failed!\n");
            CONSOLE_NO_CAPTURE_BUFFER(pCode, SizeBytes);
            return FALSE;
        }

        /* Capture the buffer to write */
        _SEH2_TRY
        {
            CsrCaptureMessageBuffer(CaptureBuffer,
                                    (PVOID)pCode,
                                    SizeBytes,
                                    (PVOID*)&WriteOutputCodeRequest->pCode);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            /* the buffer went away after it was checked */
            CsrFreeCaptureBuffer(CaptureBuffer);
            SetLastError(ERROR_NOACCESS);
            _SEH2_YIELD(return FALSE);
        }
        _SEH2_END;
    }

    /* Call the server */
    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        CaptureBuffer,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepWriteConsoleOutputString),
                        sizeof(*WriteOutputCodeRequest));

    /* Check for success */
    Success = NT_SUCCESS(ApiMessage.Status);

    /* Release the capture buffer if needed */
    if (CaptureBuffer) CsrFreeCaptureBuffer(CaptureBuffer);

    /* Retrieve the results */
    _SEH2_TRY
    {
        *lpNumberOfCodesWritten = WriteOutputCodeRequest->NumCodes;
        if (EndCoord)
            *EndCoord = WriteOutputCodeRequest->Coord; /* the server leaves the cell after the last one here */

        if (!Success)
            BaseSetLastNTError(ApiMessage.Status);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastError(ERROR_INVALID_ACCESS);
        Success = FALSE;
    }
    _SEH2_END;

    /* Return success status */
    return Success;
}


/*
 * A write of any number of codes: the codes go to the console server in pieces that fit a capture buffer. Each piece
 * starts at the cell the server reports after the previous one (a full-width character takes two cells, and one that
 * would cross the end of a row moves to the next, so the cell cannot be computed here). For the ANSI form a piece does
 * not end inside a multibyte character, and the count is in bytes, as on Windows. A write of one request, and a handle
 * that cannot be asked for the buffer size, go to the server as they are; a start outside of the screen buffer sends
 * one piece, because the server writes nothing from there.
 */
static
BOOL
IntWriteConsoleOutputCode(IN HANDLE hConsoleOutput,
                          IN CODE_TYPE CodeType,
                          IN CONST VOID *pCode,
                          IN DWORD nLength,
                          IN COORD dwWriteCoord,
                          OUT LPDWORD lpNumberOfCodesWritten)
{
    ULONG CodeSize;
    DWORD Done = 0, Piece, Written, Per;
    CONSOLE_SCREEN_BUFFER_INFO Info;
    CONSOLE_CUT Cut;
    COORD At = dwWriteCoord, End;
    BOOL Success = TRUE;

    if (CodeType == CODE_ASCII) CodeSize = sizeof(CHAR);
    else if (CodeType == CODE_UNICODE || CodeType == CODE_ATTRIBUTE) CodeSize = sizeof(WCHAR);
    else
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Per = OUT_CODE_CHUNK_BYTES / CodeSize;
    if (nLength <= Per || !GetConsoleScreenBufferInfo(hConsoleOutput, &Info))
    {
        return IntWriteConsoleOutputCodeChunk(hConsoleOutput, CodeType, pCode, nLength, dwWriteCoord,
                                              lpNumberOfCodesWritten, NULL);
    }
    if (dwWriteCoord.X < 0 || dwWriteCoord.X >= Info.dwSize.X ||
        dwWriteCoord.Y < 0 || dwWriteCoord.Y >= Info.dwSize.Y)
    {
        /* The server writes nothing from a start outside of the buffer: one piece gets its answer */
        return IntWriteConsoleOutputCodeChunk(hConsoleOutput, CodeType, pCode, Per, dwWriteCoord,
                                              lpNumberOfCodesWritten, NULL);
    }

    CONSOLE_CHECK_BUFFER(pCode, (ULONGLONG)nLength * CodeSize, FALSE);
    /* The units of a surrogate pair are cells of their own, so only an ANSI text needs the cuts */
    if (CodeType == CODE_ASCII)
        IntCutInit(&Cut, FALSE);
    else
        Cut.Unicode = Cut.Utf8 = Cut.Dbcs = FALSE;

    while (Done < nLength)
    {
        PUCHAR Codes = (PUCHAR)pCode + (ULONG_PTR)Done * CodeSize;

        Piece = min(nLength - Done, Per);
        if (Done + Piece < nLength)
            Piece = IntCutPiece(&Cut, Codes, Piece);

        Written = 0;
        End = At;
        Success = IntWriteConsoleOutputCodeChunk(hConsoleOutput, CodeType, Codes, Piece, At, &Written, &End);
        if (!Success && GetLastError() == ERROR_NOT_ENOUGH_MEMORY && Per > 0x400)
        {
            Per /= 2;
            continue;
        }
        if (!Success) break;
        Done += Written;
        if (Written < Piece) break;
        At = End;
        if (At.X < 0 || At.X >= Info.dwSize.X || At.Y < 0 || At.Y >= Info.dwSize.Y) break; /* the end of the buffer */
    }

    if (lpNumberOfCodesWritten)
    {
        _SEH2_TRY
        {
            *lpNumberOfCodesWritten = Done;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_INVALID_ACCESS);
            Success = FALSE;
        }
        _SEH2_END;
    }
    return Success;
}


static
BOOL
IntFillConsoleOutputCode(IN HANDLE hConsoleOutput,
                         IN CODE_TYPE CodeType,
                         IN CODE_ELEMENT Code,
                         IN DWORD nLength,
                         IN COORD dwWriteCoord,
                         OUT LPDWORD lpNumberOfCodesWritten)
{
    BOOL Success;
    CONSOLE_API_MESSAGE ApiMessage;
    PCONSOLE_FILLOUTPUTCODE FillOutputRequest = &ApiMessage.Data.FillOutputRequest;

    DPRINT("IntFillConsoleOutputCode\n");

    if ( (CodeType != CODE_ASCII    ) &&
         (CodeType != CODE_UNICODE  ) &&
         (CodeType != CODE_ATTRIBUTE) )
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Set up the data to send to the Console Server */
    FillOutputRequest->ConsoleHandle = NtCurrentPeb()->ProcessParameters->ConsoleHandle;
    FillOutputRequest->OutputHandle  = hConsoleOutput;
    FillOutputRequest->WriteCoord    = dwWriteCoord;
    FillOutputRequest->CodeType = CodeType;
    FillOutputRequest->Code     = Code;
    FillOutputRequest->NumCodes = nLength;

    /* Call the server */
    ConsoleCallServer((PCSR_API_MESSAGE)&ApiMessage,
                        NULL,
                        CSR_CREATE_API_NUMBER(CONSRV_SERVERDLL_INDEX, ConsolepFillConsoleOutput),
                        sizeof(*FillOutputRequest));

    /* Check for success */
    Success = NT_SUCCESS(ApiMessage.Status);

    /* Retrieve the results */
    _SEH2_TRY
    {
        *lpNumberOfCodesWritten = FillOutputRequest->NumCodes;

        if (!Success)
            BaseSetLastNTError(ApiMessage.Status);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastError(ERROR_INVALID_ACCESS);
        Success = FALSE;
    }
    _SEH2_END;

    /* Return success status */
    return Success;
}


/* FUNCTIONS ******************************************************************/

/******************
 * Read functions *
 ******************/

/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleW(IN HANDLE hConsoleInput,
             OUT LPVOID lpBuffer,
             IN DWORD nNumberOfCharsToRead,
             OUT LPDWORD lpNumberOfCharsRead,
             IN PCONSOLE_READCONSOLE_CONTROL pInputControl OPTIONAL)
{
    return IntReadConsole(hConsoleInput,
                          lpBuffer,
                          nNumberOfCharsToRead,
                          lpNumberOfCharsRead,
                          pInputControl,
                          TRUE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleA(IN HANDLE hConsoleInput,
             OUT LPVOID lpBuffer,
             IN DWORD nNumberOfCharsToRead,
             OUT LPDWORD lpNumberOfCharsRead,
             IN PCONSOLE_READCONSOLE_CONTROL pInputControl OPTIONAL)
{
    return IntReadConsole(hConsoleInput,
                          lpBuffer,
                          nNumberOfCharsToRead,
                          lpNumberOfCharsRead,
                          NULL,
                          FALSE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
PeekConsoleInputW(IN HANDLE hConsoleInput,
                  OUT PINPUT_RECORD lpBuffer,
                  IN DWORD nLength,
                  OUT LPDWORD lpNumberOfEventsRead)
{
    return IntGetConsoleInput(hConsoleInput,
                              lpBuffer,
                              nLength,
                              lpNumberOfEventsRead,
                              CONSOLE_READ_NOREMOVE | CONSOLE_READ_NOWAIT,
                              TRUE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
PeekConsoleInputA(IN HANDLE hConsoleInput,
                  OUT PINPUT_RECORD lpBuffer,
                  IN DWORD nLength,
                  OUT LPDWORD lpNumberOfEventsRead)
{
    return IntGetConsoleInput(hConsoleInput,
                              lpBuffer,
                              nLength,
                              lpNumberOfEventsRead,
                              CONSOLE_READ_NOREMOVE | CONSOLE_READ_NOWAIT,
                              FALSE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleInputW(IN HANDLE hConsoleInput,
                  OUT PINPUT_RECORD lpBuffer,
                  IN DWORD nLength,
                  OUT LPDWORD lpNumberOfEventsRead)
{
    return IntGetConsoleInput(hConsoleInput,
                              lpBuffer,
                              nLength,
                              lpNumberOfEventsRead,
                              0,
                              TRUE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleInputA(IN HANDLE hConsoleInput,
                  OUT PINPUT_RECORD lpBuffer,
                  IN DWORD nLength,
                  OUT LPDWORD lpNumberOfEventsRead)
{
    return IntGetConsoleInput(hConsoleInput,
                              lpBuffer,
                              nLength,
                              lpNumberOfEventsRead,
                              0,
                              FALSE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleInputExW(IN HANDLE hConsoleInput,
                    OUT PINPUT_RECORD lpBuffer,
                    IN DWORD nLength,
                    OUT LPDWORD lpNumberOfEventsRead,
                    IN WORD wFlags)
{
    return IntGetConsoleInput(hConsoleInput,
                              lpBuffer,
                              nLength,
                              lpNumberOfEventsRead,
                              wFlags,
                              TRUE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleInputExA(IN HANDLE hConsoleInput,
                    OUT PINPUT_RECORD lpBuffer,
                    IN DWORD nLength,
                    OUT LPDWORD lpNumberOfEventsRead,
                    IN WORD wFlags)
{
    return IntGetConsoleInput(hConsoleInput,
                              lpBuffer,
                              nLength,
                              lpNumberOfEventsRead,
                              wFlags,
                              FALSE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleOutputW(IN HANDLE hConsoleOutput,
                   OUT PCHAR_INFO lpBuffer,
                   IN COORD dwBufferSize,
                   IN COORD dwBufferCoord,
                   IN OUT PSMALL_RECT lpReadRegion)
{
    return IntReadConsoleOutput(hConsoleOutput,
                                lpBuffer,
                                dwBufferSize,
                                dwBufferCoord,
                                lpReadRegion,
                                TRUE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleOutputA(IN HANDLE hConsoleOutput,
                   OUT PCHAR_INFO lpBuffer,
                   IN COORD dwBufferSize,
                   IN COORD dwBufferCoord,
                   IN OUT PSMALL_RECT lpReadRegion)
{
    return IntReadConsoleOutput(hConsoleOutput,
                                lpBuffer,
                                dwBufferSize,
                                dwBufferCoord,
                                lpReadRegion,
                                FALSE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleOutputCharacterW(IN HANDLE hConsoleOutput,
                            OUT LPWSTR lpCharacter,
                            IN DWORD nLength,
                            IN COORD dwReadCoord,
                            OUT LPDWORD lpNumberOfCharsRead)
{
    return IntReadConsoleOutputCode(hConsoleOutput,
                                    CODE_UNICODE,
                                    lpCharacter,
                                    nLength,
                                    dwReadCoord,
                                    lpNumberOfCharsRead);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleOutputCharacterA(IN HANDLE hConsoleOutput,
                            OUT LPSTR lpCharacter,
                            IN DWORD nLength,
                            IN COORD dwReadCoord,
                            OUT LPDWORD lpNumberOfCharsRead)
{
    return IntReadConsoleOutputCode(hConsoleOutput,
                                    CODE_ASCII,
                                    lpCharacter,
                                    nLength,
                                    dwReadCoord,
                                    lpNumberOfCharsRead);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
ReadConsoleOutputAttribute(IN HANDLE hConsoleOutput,
                           OUT LPWORD lpAttribute,
                           IN DWORD nLength,
                           IN COORD dwReadCoord,
                           OUT LPDWORD lpNumberOfAttrsRead)
{
    return IntReadConsoleOutputCode(hConsoleOutput,
                                    CODE_ATTRIBUTE,
                                    lpAttribute,
                                    nLength,
                                    dwReadCoord,
                                    lpNumberOfAttrsRead);
}


/*******************
 * Write functions *
 *******************/

/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleW(IN HANDLE hConsoleOutput,
              IN CONST VOID *lpBuffer,
              IN DWORD nNumberOfCharsToWrite,
              OUT LPDWORD lpNumberOfCharsWritten,
              LPVOID lpReserved)
{
    return IntWriteConsoleOrPipeError(hConsoleOutput,
                                      (PVOID)lpBuffer,
                                      nNumberOfCharsToWrite,
                                      lpNumberOfCharsWritten,
                                      lpReserved,
                                      TRUE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleA(IN HANDLE hConsoleOutput,
              IN CONST VOID *lpBuffer,
              IN DWORD nNumberOfCharsToWrite,
              OUT LPDWORD lpNumberOfCharsWritten,
              LPVOID lpReserved)
{
    return IntWriteConsoleOrPipeError(hConsoleOutput,
                                      (PVOID)lpBuffer,
                                      nNumberOfCharsToWrite,
                                      lpNumberOfCharsWritten,
                                      lpReserved,
                                      FALSE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleInputW(IN HANDLE hConsoleInput,
                   IN CONST INPUT_RECORD *lpBuffer,
                   IN DWORD nLength,
                   OUT LPDWORD lpNumberOfEventsWritten)
{
    return IntWriteConsoleInput(hConsoleInput,
                                (PINPUT_RECORD)lpBuffer,
                                nLength,
                                lpNumberOfEventsWritten,
                                TRUE,
                                TRUE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleInputA(IN HANDLE hConsoleInput,
                   IN CONST INPUT_RECORD *lpBuffer,
                   IN DWORD nLength,
                   OUT LPDWORD lpNumberOfEventsWritten)
{
    return IntWriteConsoleInput(hConsoleInput,
                                (PINPUT_RECORD)lpBuffer,
                                nLength,
                                lpNumberOfEventsWritten,
                                FALSE,
                                TRUE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleInputVDMW(IN HANDLE hConsoleInput,
                      IN CONST INPUT_RECORD *lpBuffer,
                      IN DWORD nLength,
                      OUT LPDWORD lpNumberOfEventsWritten)
{
    return IntWriteConsoleInput(hConsoleInput,
                                (PINPUT_RECORD)lpBuffer,
                                nLength,
                                lpNumberOfEventsWritten,
                                TRUE,
                                FALSE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleInputVDMA(IN HANDLE hConsoleInput,
                      IN CONST INPUT_RECORD *lpBuffer,
                      IN DWORD nLength,
                      OUT LPDWORD lpNumberOfEventsWritten)
{
    return IntWriteConsoleInput(hConsoleInput,
                                (PINPUT_RECORD)lpBuffer,
                                nLength,
                                lpNumberOfEventsWritten,
                                FALSE,
                                FALSE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleOutputW(IN HANDLE hConsoleOutput,
                    IN CONST CHAR_INFO *lpBuffer,
                    IN COORD dwBufferSize,
                    IN COORD dwBufferCoord,
                    IN OUT PSMALL_RECT lpWriteRegion)
{
    return IntWriteConsoleOutput(hConsoleOutput,
                                 lpBuffer,
                                 dwBufferSize,
                                 dwBufferCoord,
                                 lpWriteRegion,
                                 TRUE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleOutputA(IN HANDLE hConsoleOutput,
                    IN CONST CHAR_INFO *lpBuffer,
                    IN COORD dwBufferSize,
                    IN COORD dwBufferCoord,
                    IN OUT PSMALL_RECT lpWriteRegion)
{
    return IntWriteConsoleOutput(hConsoleOutput,
                                 lpBuffer,
                                 dwBufferSize,
                                 dwBufferCoord,
                                 lpWriteRegion,
                                 FALSE);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleOutputCharacterW(IN HANDLE hConsoleOutput,
                             IN LPCWSTR lpCharacter,
                             IN DWORD nLength,
                             IN COORD dwWriteCoord,
                             OUT LPDWORD lpNumberOfCharsWritten)
{
    return IntWriteConsoleOutputCode(hConsoleOutput,
                                     CODE_UNICODE,
                                     lpCharacter,
                                     nLength,
                                     dwWriteCoord,
                                     lpNumberOfCharsWritten);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleOutputCharacterA(IN HANDLE hConsoleOutput,
                             IN LPCSTR lpCharacter,
                             IN DWORD nLength,
                             IN COORD dwWriteCoord,
                             OUT LPDWORD lpNumberOfCharsWritten)
{
    return IntWriteConsoleOutputCode(hConsoleOutput,
                                     CODE_ASCII,
                                     lpCharacter,
                                     nLength,
                                     dwWriteCoord,
                                     lpNumberOfCharsWritten);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
WriteConsoleOutputAttribute(IN HANDLE hConsoleOutput,
                            IN CONST WORD *lpAttribute,
                            IN DWORD nLength,
                            IN COORD dwWriteCoord,
                            OUT LPDWORD lpNumberOfAttrsWritten)
{
    return IntWriteConsoleOutputCode(hConsoleOutput,
                                     CODE_ATTRIBUTE,
                                     lpAttribute,
                                     nLength,
                                     dwWriteCoord,
                                     lpNumberOfAttrsWritten);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
FillConsoleOutputCharacterW(IN HANDLE hConsoleOutput,
                            IN WCHAR cCharacter,
                            IN DWORD nLength,
                            IN COORD dwWriteCoord,
                            OUT LPDWORD lpNumberOfCharsWritten)
{
    CODE_ELEMENT Code;
    Code.UnicodeChar = cCharacter;
    return IntFillConsoleOutputCode(hConsoleOutput,
                                    CODE_UNICODE,
                                    Code,
                                    nLength,
                                    dwWriteCoord,
                                    lpNumberOfCharsWritten);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
FillConsoleOutputCharacterA(IN HANDLE hConsoleOutput,
                            IN CHAR cCharacter,
                            IN DWORD nLength,
                            IN COORD dwWriteCoord,
                            LPDWORD lpNumberOfCharsWritten)
{
    CODE_ELEMENT Code;
    Code.AsciiChar = cCharacter;
    return IntFillConsoleOutputCode(hConsoleOutput,
                                    CODE_ASCII,
                                    Code,
                                    nLength,
                                    dwWriteCoord,
                                    lpNumberOfCharsWritten);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
FillConsoleOutputAttribute(IN HANDLE hConsoleOutput,
                           IN WORD wAttribute,
                           IN DWORD nLength,
                           IN COORD dwWriteCoord,
                           OUT LPDWORD lpNumberOfAttrsWritten)
{
    CODE_ELEMENT Code;
    Code.Attribute = wAttribute;
    return IntFillConsoleOutputCode(hConsoleOutput,
                                    CODE_ATTRIBUTE,
                                    Code,
                                    nLength,
                                    dwWriteCoord,
                                    lpNumberOfAttrsWritten);
}

/* EOF */
