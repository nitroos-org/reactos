/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Console Driver DLL
 * FILE:            win32ss/user/winsrv/consrv/condrv/text.c
 * PURPOSE:         Console Output Functions for text-mode screen-buffers
 * PROGRAMMERS:     Jeffrey Morlan
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include <consrv.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

/*
 * From MSDN:
 * "The lpMultiByteStr and lpWideCharStr pointers must not be the same.
 *  If they are the same, the function fails, and GetLastError returns
 *  ERROR_INVALID_PARAMETER."
 */
#define ConsoleOutputUnicodeToAnsiChar(Console, dChar, sWChar) \
do { \
    ASSERT((ULONG_PTR)(dChar) != (ULONG_PTR)(sWChar)); \
    WideCharToMultiByte((Console)->OutputCodePage, 0, (sWChar), 1, (dChar), 1, NULL, NULL); \
} while (0)

#define ConsoleOutputAnsiToUnicodeChar(Console, dWChar, sChar) \
do { \
    ASSERT((ULONG_PTR)(dWChar) != (ULONG_PTR)(sChar)); \
    MultiByteToWideChar((Console)->OutputCodePage, 0, (sChar), 1, (dWChar), 1); \
} while (0)

/* PRIVATE FUNCTIONS **********************************************************/

/*
 * Memory a text-mode buffer holds besides its cells (the scrollback rows for a pseudoconsole
 * host and the extended colors) is bounded: a client chooses when to make the server allocate
 * it, so each console has a limit and the server has one for all of them.
 */
#define CONIO_EXTRA_CONSOLE_MAX     (32 * 1024 * 1024)
#define CONIO_EXTRA_SERVER_MAX      (256 * 1024 * 1024)
#define CONIO_EXT_MAX_CELLS         (1024 * 1024)   /* the largest buffer that keeps extended colors */
#define CONIO_REFLOW_MAX_CELLS      (4UL * 1024 * 1024)             /* the most cells one re-wrap reads or writes */

static volatile LONG ConioExtraServerBytes = 0;

PVOID
ConioAllocExtra(PTEXTMODE_SCREEN_BUFFER Buff, SIZE_T Size)
{
    PCONSOLE Console = Buff->Header.Console;
    PLIST_ENTRY Entry;
    SIZE_T Used = 0;
    PVOID Memory;

    if (Size == 0 || Size > CONIO_EXTRA_CONSOLE_MAX) return NULL;

    /* What all the text-mode buffers of this console hold already */
    for (Entry = Console->BufferList.Flink; Entry != &Console->BufferList; Entry = Entry->Flink)
    {
        PCONSOLE_SCREEN_BUFFER Other = CONTAINING_RECORD(Entry, CONSOLE_SCREEN_BUFFER, ListEntry);
        if (Other->Header.Type == TEXTMODE_BUFFER)
            Used += ((PTEXTMODE_SCREEN_BUFFER)Other)->ExtraBytes;
    }
    if (Used + Size > CONIO_EXTRA_CONSOLE_MAX) return NULL;

    if ((ULONG)InterlockedExchangeAdd(&ConioExtraServerBytes, (LONG)Size) + Size > CONIO_EXTRA_SERVER_MAX)
    {
        InterlockedExchangeAdd(&ConioExtraServerBytes, -(LONG)Size);
        return NULL;
    }
    Memory = ConsoleAllocHeap(HEAP_ZERO_MEMORY, Size);
    if (!Memory)
    {
        InterlockedExchangeAdd(&ConioExtraServerBytes, -(LONG)Size);
        return NULL;
    }
    Buff->ExtraBytes += Size;
    return Memory;
}

VOID
ConioFreeExtra(PTEXTMODE_SCREEN_BUFFER Buff, PVOID Memory, SIZE_T Size)
{
    if (!Memory) return;
    ConsoleFreeHeap(Memory);
    ASSERT(Buff->ExtraBytes >= Size);
    Buff->ExtraBytes -= Size;
    InterlockedExchangeAdd(&ConioExtraServerBytes, -(LONG)Size);
}

#define CONIO_SCROLL_ROWS_BYTES(Width)  ((SIZE_T)CONSOLE_SCROLLBACK_ROWS * (Width) * sizeof(CHAR_INFO))
#define CONIO_SCROLL_EXT_BYTES(Width)   ((SIZE_T)CONSOLE_SCROLLBACK_ROWS * (Width) * sizeof(CONSOLE_EXT_CELL))

VOID
ConioDropScrollback(PTEXTMODE_SCREEN_BUFFER Buff)
{
    ConioFreeExtra(Buff, Buff->ScrollRows, CONIO_SCROLL_ROWS_BYTES(Buff->ScrollWidth));
    ConioFreeExtra(Buff, Buff->ScrollExt, CONIO_SCROLL_EXT_BYTES(Buff->ScrollWidth));
    Buff->ScrollRows = NULL;
    Buff->ScrollExt = NULL;
}

/* The scrollback rows of Width cells, if the limits allow them */
BOOLEAN
ConioEnableScrollback(PTEXTMODE_SCREEN_BUFFER Buff, ULONG Width)
{
    PCHAR_INFO Rows;

    /* Rows kept for another width are of no use */
    ConioDropScrollback(Buff);
    Rows = ConioAllocExtra(Buff, CONIO_SCROLL_ROWS_BYTES(Width));
    if (!Rows) return FALSE;
    Buff->ScrollRows = Rows;
    Buff->ScrollWidth = Width;
    Buff->ScrollFirst = Buff->ScrollTotal;
    return TRUE;
}

/*
 * The width of the buffer changes: the rows that scrolled off are kept, cut or padded to the new width. The host of a
 * pseudoconsole fetches them after the resize, and a client that prints meanwhile must not lose any.
 */
static VOID
ConioResizeScrollback(PTEXTMODE_SCREEN_BUFFER Buff, ULONG Width)
{
    PCHAR_INFO NewRows;
    PCONSOLE_EXT_CELL NewExt = NULL;
    ULONG OldWidth = Buff->ScrollWidth, Columns = min(OldWidth, Width), Slot, Held, Column;

    if (!Buff->ScrollRows || OldWidth == Width) return;
    NewRows = (Width <= CONSOLE_SCROLLBACK_MAX_WIDTH) ? ConioAllocExtra(Buff, CONIO_SCROLL_ROWS_BYTES(Width)) : NULL;
    if (!NewRows)
    {
        ConioDropScrollback(Buff);
        return;
    }
    if (Buff->ScrollExt)
        NewExt = ConioAllocExtra(Buff, CONIO_SCROLL_EXT_BYTES(Width));

    Held = (ULONG)min(Buff->ScrollTotal, CONSOLE_SCROLLBACK_ROWS);
    for (Slot = 0; Slot < Held; ++Slot)
    {
        PCHAR_INFO Source = &Buff->ScrollRows[(SIZE_T)Slot * OldWidth];
        PCHAR_INFO Dest = &NewRows[(SIZE_T)Slot * Width];

        RtlCopyMemory(Dest, Source, Columns * sizeof(CHAR_INFO));
        if (Width < OldWidth && (Dest[Width - 1].Attributes & COMMON_LVB_LEADING_BYTE))
        {
            /* A two-cell character cut in half */
            Dest[Width - 1].Char.UnicodeChar = L' ';
            Dest[Width - 1].Attributes &= ~COMMON_LVB_SBCSDBCS;
        }
        for (Column = Columns; Column < Width; ++Column)
        {
            Dest[Column].Char.UnicodeChar = L' ';
            Dest[Column].Attributes = Source[OldWidth - 1].Attributes & ~COMMON_LVB_SBCSDBCS;
        }
        if (NewExt)
        {
            RtlCopyMemory(&NewExt[(SIZE_T)Slot * Width], &Buff->ScrollExt[(SIZE_T)Slot * OldWidth],
                          Columns * sizeof(CONSOLE_EXT_CELL));
        }
    }
    ConioDropScrollback(Buff);
    Buff->ScrollRows = NewRows;
    Buff->ScrollExt = NewExt;
    Buff->ScrollWidth = Width;
}

/* The number of the oldest row that is still kept */
ULONGLONG
ConioOldestScrolledRow(PTEXTMODE_SCREEN_BUFFER Buff)
{
    ULONGLONG Oldest = 0;

    if (Buff->ScrollTotal > CONSOLE_SCROLLBACK_ROWS)
        Oldest = Buff->ScrollTotal - CONSOLE_SCROLLBACK_ROWS;
    return max(Oldest, Buff->ScrollFirst);
}

/* The extended colors are kept for a buffer of the size they were made for only */
BOOLEAN
ConioExtIsUsable(PTEXTMODE_SCREEN_BUFFER Buff)
{
    if (!Buff->ExtCells) return FALSE;
    if (Buff->ExtCount != (ULONG)Buff->ScreenBufferSize.X * Buff->ScreenBufferSize.Y)
    {
        ConioFreeExtra(Buff, Buff->ExtCells, (SIZE_T)Buff->ExtCount * sizeof(CONSOLE_EXT_CELL));
        Buff->ExtCells = NULL;
        Buff->ExtCount = 0;
        return FALSE;
    }
    return TRUE;
}

/* The cell Ptr was just written with the current attribute: it gets the current extended colors */
VOID
ConioStampExt(PTEXTMODE_SCREEN_BUFFER Buff, PCHAR_INFO Ptr)
{
    PCONSOLE_EXT_CELL Ext;
    ULONG Fore = Buff->Vt.ExtFore, Back = Buff->Vt.ExtBack;

    /* Colors that do not belong to the attribute any more (it was set by other means) do not count */
    if (Fore && CONSOLE_EXTCOLOR_SNAP(Fore) != (ULONG)(Buff->ScreenDefaultAttrib & 0x0F)) Fore = 0;
    if (Back && CONSOLE_EXTCOLOR_SNAP(Back) != (ULONG)((Buff->ScreenDefaultAttrib >> 4) & 0x0F)) Back = 0;

    if (!ConioExtIsUsable(Buff))
    {
        ULONG Cells = (ULONG)Buff->ScreenBufferSize.X * Buff->ScreenBufferSize.Y;

        if ((!Fore && !Back) || Cells > CONIO_EXT_MAX_CELLS) return;
        Buff->ExtCells = ConioAllocExtra(Buff, (SIZE_T)Cells * sizeof(CONSOLE_EXT_CELL));
        if (!Buff->ExtCells) return;
        Buff->ExtCount = Cells;
    }
    Ext = &Buff->ExtCells[Ptr - Buff->Buffer];
    Ext->Fore = Fore;
    Ext->Back = Back;
}

/* Cells written with a 16-color attribute by a legacy API have no extended colors */
VOID
ConioClearExt(PTEXTMODE_SCREEN_BUFFER Buff, PCHAR_INFO Ptr, ULONG Count)
{
    if (!Buff->ExtCells || !ConioExtIsUsable(Buff)) return;
    RtlZeroMemory(&Buff->ExtCells[Ptr - Buff->Buffer], (SIZE_T)Count * sizeof(CONSOLE_EXT_CELL));
}

/* The cells Src.. moved to Dst..: so did their extended colors */
VOID
ConioMoveExt(PTEXTMODE_SCREEN_BUFFER Buff, PCHAR_INFO Dst, PCHAR_INFO Src, ULONG Count)
{
    if (!Buff->ExtCells || !ConioExtIsUsable(Buff)) return;
    RtlMoveMemory(&Buff->ExtCells[Dst - Buff->Buffer], &Buff->ExtCells[Src - Buff->Buffer],
                  (SIZE_T)Count * sizeof(CONSOLE_EXT_CELL));
}

/*
 * Keep the top Rows rows of the buffer before they are scrolled off, for a pseudoconsole host
 * that asked for them (ConsolepGetScrollback): the host paints the rows into the scrollback of
 * its terminal, which only receives what scrolls off its own screen. The alternate screen
 * buffer of the virtual terminal sequences has no scrollback, as on a terminal.
 */
VOID
ConioRecordScrolledRows(PTEXTMODE_SCREEN_BUFFER Buff, ULONG Rows)
{
    ULONG Row, Width = Buff->ScreenBufferSize.X;
    BOOLEAN UseExt;

    if (!Buff->ScrollRows || Buff->Vt.InAltBuffer) return;
    if (Width != Buff->ScrollWidth)
    {
        /* What was kept has another layout */
        ConioDropScrollback(Buff);
        return;
    }
    UseExt = ConioExtIsUsable(Buff);
    if (UseExt && !Buff->ScrollExt)
    {
        /* Colors that cannot be kept (the limits) only cost the colors of the rows */
        Buff->ScrollExt = ConioAllocExtra(Buff, CONIO_SCROLL_EXT_BYTES(Width));
    }
    Rows = min(Rows, (ULONG)Buff->ScreenBufferSize.Y);
    for (Row = 0; Row < Rows; ++Row)
    {
        ULONG Slot = (ULONG)Buff->ScrollTotal & (CONSOLE_SCROLLBACK_ROWS - 1);
        PCHAR_INFO Source = ConioCoordToPointer(Buff, 0, Row);

        RtlCopyMemory(&Buff->ScrollRows[(SIZE_T)Slot * Width], Source, Width * sizeof(CHAR_INFO));
        if (Buff->ScrollExt)
        {
            PCONSOLE_EXT_CELL Dest = &Buff->ScrollExt[(SIZE_T)Slot * Width];

            if (UseExt)
                RtlCopyMemory(Dest, &Buff->ExtCells[Source - Buff->Buffer], Width * sizeof(CONSOLE_EXT_CELL));
            else
                RtlZeroMemory(Dest, Width * sizeof(CONSOLE_EXT_CELL));
        }
        ++Buff->ScrollTotal;
    }
}

/*static*/ VOID
ClearLineBuffer(PTEXTMODE_SCREEN_BUFFER Buff);

NTSTATUS
CONSOLE_SCREEN_BUFFER_Initialize(
    OUT PCONSOLE_SCREEN_BUFFER* Buffer,
    IN PCONSOLE Console,
    IN CONSOLE_IO_OBJECT_TYPE Type,
    IN SIZE_T Size);

VOID
CONSOLE_SCREEN_BUFFER_Destroy(IN OUT PCONSOLE_SCREEN_BUFFER Buffer);


NTSTATUS
TEXTMODE_BUFFER_Initialize(OUT PCONSOLE_SCREEN_BUFFER* Buffer,
                           IN PCONSOLE Console,
                           IN HANDLE ProcessHandle,
                           IN PTEXTMODE_BUFFER_INFO TextModeInfo)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PTEXTMODE_SCREEN_BUFFER NewBuffer = NULL;

    UNREFERENCED_PARAMETER(ProcessHandle);

    if (Console == NULL || Buffer == NULL || TextModeInfo == NULL)
        return STATUS_INVALID_PARAMETER;

    /* The same limits as ConioResizeBuffer: a positive size whose cells fit in CONIO_BUFFER_MAX_BYTES */
    if ((TextModeInfo->ScreenBufferSize.X <= 0) ||
        (TextModeInfo->ScreenBufferSize.Y <= 0))
    {
        return STATUS_INVALID_PARAMETER;
    }
    if ((ULONGLONG)TextModeInfo->ScreenBufferSize.X *
        TextModeInfo->ScreenBufferSize.Y * sizeof(CHAR_INFO) > CONIO_BUFFER_MAX_BYTES)
    {
        return STATUS_NO_MEMORY;
    }

    *Buffer = NULL;

    Status = CONSOLE_SCREEN_BUFFER_Initialize((PCONSOLE_SCREEN_BUFFER*)&NewBuffer,
                                              Console,
                                              TEXTMODE_BUFFER,
                                              sizeof(TEXTMODE_SCREEN_BUFFER));
    if (!NT_SUCCESS(Status)) return Status;

    NewBuffer->Buffer = ConsoleAllocHeap(HEAP_ZERO_MEMORY,
                                         (SIZE_T)TextModeInfo->ScreenBufferSize.X *
                                         TextModeInfo->ScreenBufferSize.Y *
                                            sizeof(CHAR_INFO));
    if (NewBuffer->Buffer == NULL)
    {
        CONSOLE_SCREEN_BUFFER_Destroy((PCONSOLE_SCREEN_BUFFER)NewBuffer);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    NewBuffer->RowFlags = ConsoleAllocHeap(HEAP_ZERO_MEMORY, TextModeInfo->ScreenBufferSize.Y);
    if (NewBuffer->RowFlags == NULL)
    {
        ConsoleFreeHeap(NewBuffer->Buffer);
        NewBuffer->Buffer = NULL;
        CONSOLE_SCREEN_BUFFER_Destroy((PCONSOLE_SCREEN_BUFFER)NewBuffer);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    NewBuffer->ScreenBufferSize = TextModeInfo->ScreenBufferSize;
    NewBuffer->OldScreenBufferSize = NewBuffer->ScreenBufferSize;

    /*
     * Set and fix the view size if needed.
     * The rule is: ScreenBufferSize >= ViewSize (== ConsoleSize)
     */
    NewBuffer->ViewSize.X = min(max(TextModeInfo->ViewSize.X, 1), NewBuffer->ScreenBufferSize.X);
    NewBuffer->ViewSize.Y = min(max(TextModeInfo->ViewSize.Y, 1), NewBuffer->ScreenBufferSize.Y);
    NewBuffer->OldViewSize = NewBuffer->ViewSize;
    NewBuffer->ReportedView.X = NewBuffer->ReportedView.Y = 0;

    NewBuffer->ViewOrigin.X = NewBuffer->ViewOrigin.Y = 0;
    NewBuffer->VirtualY = 0;

    NewBuffer->CursorBlinkOn = NewBuffer->ForceCursorOff = FALSE;
    NewBuffer->CursorInfo.bVisible = (TextModeInfo->IsCursorVisible && (TextModeInfo->CursorSize != 0));
    NewBuffer->CursorInfo.dwSize   = min(max(TextModeInfo->CursorSize, 0), 100);

    NewBuffer->ScreenDefaultAttrib = (TextModeInfo->ScreenAttrib & ~COMMON_LVB_SBCSDBCS);
    NewBuffer->PopupDefaultAttrib  = (TextModeInfo->PopupAttrib  & ~COMMON_LVB_SBCSDBCS);
    NewBuffer->Vt.DefaultAttrib    = (TextModeInfo->ScreenAttrib & 0xFF);

    /* Initialize buffer to be empty with default attributes */
    for (NewBuffer->CursorPosition.Y = 0 ; NewBuffer->CursorPosition.Y < NewBuffer->ScreenBufferSize.Y; NewBuffer->CursorPosition.Y++)
    {
        ClearLineBuffer(NewBuffer);
    }
    NewBuffer->CursorPosition.X = NewBuffer->CursorPosition.Y = 0;

    NewBuffer->Mode = ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT;
    /* As on Windows, a new buffer gets the virtual terminal mode last set on a screen buffer */
    if (Console->OutputVtMode)
        NewBuffer->Mode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;

    *Buffer = (PCONSOLE_SCREEN_BUFFER)NewBuffer;
    return STATUS_SUCCESS;
}

VOID
TEXTMODE_BUFFER_Destroy(IN OUT PCONSOLE_SCREEN_BUFFER Buffer)
{
    PTEXTMODE_SCREEN_BUFFER Buff = (PTEXTMODE_SCREEN_BUFFER)Buffer;

    /*
     * IMPORTANT !! Reinitialize the type so that we don't enter a recursive
     * infinite loop when calling CONSOLE_SCREEN_BUFFER_Destroy.
     */
    Buffer->Header.Type = SCREEN_BUFFER;

    ConsoleFreeHeap(Buff->Buffer);
    ConsoleFreeHeap(Buff->RowFlags);
    Buff->RowFlags = NULL;
    ConioDropScrollback(Buff);
    ConioFreeExtra(Buff, Buff->ExtCells, (SIZE_T)Buff->ExtCount * sizeof(CONSOLE_EXT_CELL));
    Buff->ExtCells = NULL;
    /* The main buffer saved while the alternate screen buffer is shown */
    if (Buff->Vt.AltMainBuffer)
        ConsoleFreeHeap(Buff->Vt.AltMainBuffer);
    ConsoleFreeHeap(Buff->Vt.AltMainRowFlags);
    Buff->Vt.AltMainRowFlags = NULL;
    ConioFreeExtra(Buff, Buff->Vt.AltMainExt, (SIZE_T)Buff->Vt.AltMainExtCount * sizeof(CONSOLE_EXT_CELL));
    Buff->Vt.AltMainExt = NULL;

    CONSOLE_SCREEN_BUFFER_Destroy(Buffer);
}


PCHAR_INFO
ConioCoordToPointer(PTEXTMODE_SCREEN_BUFFER Buff, ULONG X, ULONG Y)
{
    ASSERT(X < Buff->ScreenBufferSize.X);
    ASSERT(Y < Buff->ScreenBufferSize.Y);
    return &Buff->Buffer[((Y + Buff->VirtualY) % Buff->ScreenBufferSize.Y) * Buff->ScreenBufferSize.X + X];
}

/* Set and clear flags of row Y (counted from the top of the buffer; the flags belong to the physical row) */
VOID
ConioRowFlagsUpdate(PTEXTMODE_SCREEN_BUFFER Buff, ULONG Y, UCHAR Set, UCHAR Clear)
{
    PUCHAR Flags;

    if (!Buff->RowFlags || Y >= (ULONG)Buff->ScreenBufferSize.Y) return;
    Flags = &Buff->RowFlags[(Y + Buff->VirtualY) % Buff->ScreenBufferSize.Y];
    *Flags = (UCHAR)((*Flags & ~Clear) | Set);
}

/* The row SrcY moved to DstY: its flags went with it */
VOID
ConioRowFlagsCopy(PTEXTMODE_SCREEN_BUFFER Buff, ULONG DstY, ULONG SrcY)
{
    if (!Buff->RowFlags || DstY >= (ULONG)Buff->ScreenBufferSize.Y || SrcY >= (ULONG)Buff->ScreenBufferSize.Y) return;
    Buff->RowFlags[(DstY + Buff->VirtualY) % Buff->ScreenBufferSize.Y] =
        Buff->RowFlags[(SrcY + Buff->VirtualY) % Buff->ScreenBufferSize.Y];
}

/*static*/ VOID
ClearLineBuffer(PTEXTMODE_SCREEN_BUFFER Buff)
{
    PCHAR_INFO Ptr = ConioCoordToPointer(Buff, 0, Buff->CursorPosition.Y);
    SHORT Pos;

    for (Pos = 0; Pos < Buff->ScreenBufferSize.X; Pos++, Ptr++)
    {
        /* Fill the cell */
        Ptr->Char.UnicodeChar = L' ';
        Ptr->Attributes = Buff->ScreenDefaultAttrib;
        /* A new line has the current colors, which may be extended ones */
        ConioStampExt(Buff, Ptr);
    }
    /* A new line is not wrapped */
    ConioRowFlagsUpdate(Buff, Buff->CursorPosition.Y, 0, CONIO_ROW_WRAP | CONIO_ROW_PAD);
}

static VOID
ConioComputeUpdateRect(IN PTEXTMODE_SCREEN_BUFFER Buff,
                       IN OUT PSMALL_RECT UpdateRect,
                       IN PCOORD Start,
                       IN UINT Length)
{
    if ((UINT)Buff->ScreenBufferSize.X <= Start->X + Length)
    {
        UpdateRect->Left  = 0;
        UpdateRect->Right = Buff->ScreenBufferSize.X - 1;
    }
    else
    {
        UpdateRect->Left  = Start->X;
        UpdateRect->Right = Start->X + Length - 1;
    }
    UpdateRect->Top = Start->Y;
    UpdateRect->Bottom = Start->Y + (Start->X + Length - 1) / Buff->ScreenBufferSize.X;
    if (Buff->ScreenBufferSize.Y <= UpdateRect->Bottom)
    {
        UpdateRect->Bottom = Buff->ScreenBufferSize.Y - 1;
    }
}

/*
 * Copy from one rectangle to another. We must be careful about the order of
 * operations, to avoid overwriting parts of the source before they are copied.
 */
static VOID
ConioCopyRegion(
    IN PTEXTMODE_SCREEN_BUFFER ScreenBuffer,
    IN PSMALL_RECT SrcRegion,
    IN PCOORD DstOrigin)
{
    UINT Width, Height;
    SHORT SY, DY;
    SHORT YDelta;
    PCHAR_INFO PtrSrc, PtrDst;
#if 0
    SHORT SXOrg, DXOrg;
    SHORT SX, DX;
    SHORT XDelta;
    UINT i, j;
#endif

    if (ConioIsRectEmpty(SrcRegion))
        return;

#if 0
    ASSERT(SrcRegion->Left   >= 0 && SrcRegion->Left   < ScreenBuffer->ScreenBufferSize.X);
    ASSERT(SrcRegion->Right  >= 0 && SrcRegion->Right  < ScreenBuffer->ScreenBufferSize.X);
    ASSERT(SrcRegion->Top    >= 0 && SrcRegion->Top    < ScreenBuffer->ScreenBufferSize.Y);
    ASSERT(SrcRegion->Bottom >= 0 && SrcRegion->Bottom < ScreenBuffer->ScreenBufferSize.Y);
    // ASSERT(DstOrigin->X >= 0 && DstOrigin->X < ScreenBuffer->ScreenBufferSize.X);
    // ASSERT(DstOrigin->Y >= 0 && DstOrigin->Y < ScreenBuffer->ScreenBufferSize.Y);
#endif

    /* If the source and destination regions are the same, just bail out */
    if ((SrcRegion->Left == DstOrigin->X) && (SrcRegion->Top == DstOrigin->Y))
        return;

    SY = SrcRegion->Top;
    DY = DstOrigin->Y;
    YDelta = 1;
    if (SY < DY)
    {
        /* Moving down: work from bottom up */
        SY = SrcRegion->Bottom;
        DY = DstOrigin->Y + (SrcRegion->Bottom - SrcRegion->Top);
        YDelta = -1;
    }

#if 0
    SXOrg = SrcRegion->Left;
    DXOrg = DstOrigin->X;
    XDelta = 1;
    if (SXOrg < DXOrg)
    {
        /* Moving right: work from right to left */
        SXOrg = SrcRegion->Right;
        DXOrg = DstOrigin->X + (SrcRegion->Right - SrcRegion->Left);
        XDelta = -1;
    }
#endif

    /* Loop through the source region */
    Width  = ConioRectWidth(SrcRegion);
    Height = ConioRectHeight(SrcRegion);
#if 0
    for (i = 0; i < Height; ++i, SY += YDelta, DY += YDelta)
#else
    for (; Height-- > 0; SY += YDelta, DY += YDelta)
#endif
    {
#if 0
        SX = SXOrg;
        DX = DXOrg;

        PtrSrc = ConioCoordToPointer(ScreenBuffer, SX, SY);
        PtrDst = ConioCoordToPointer(ScreenBuffer, DX, DY);
#else
        PtrSrc = ConioCoordToPointer(ScreenBuffer, SrcRegion->Left, SY);
        PtrDst = ConioCoordToPointer(ScreenBuffer, DstOrigin->X, DY);
#endif

        // TODO: Correctly support copying full-width characters.
        // By construction the source region is supposed to contain valid
        // (possibly fullwidth) characters, so for these after the copy
        // we need to check the characters at the borders and adjust the
        // attributes accordingly.

#if 0
        for (j = 0; j < Width; ++j, SX += XDelta, DX += XDelta)
        {
            *PtrDst = *PtrSrc;
            PtrSrc += XDelta;
            PtrDst += XDelta;
        }
#else
        /* RtlMoveMemory() takes into account for the direction of the copy */
        RtlMoveMemory(PtrDst, PtrSrc, Width * sizeof(CHAR_INFO));
        ConioMoveExt(ScreenBuffer, PtrDst, PtrSrc, Width);
#endif

        /* A whole row that moved takes its wrap with it; part of a row does not (not measured: no wrap) */
        if (SrcRegion->Left == 0 && DstOrigin->X == 0 && Width == (UINT)ScreenBuffer->ScreenBufferSize.X)
            ConioRowFlagsCopy(ScreenBuffer, DY, SY);
        else
            ConioRowFlagsUpdate(ScreenBuffer, DY, 0, CONIO_ROW_WRAP | CONIO_ROW_PAD);
    }
}

static VOID
ConioFillRegion(
    IN PTEXTMODE_SCREEN_BUFFER ScreenBuffer,
    IN PSMALL_RECT Region,
    IN PSMALL_RECT ExcludeRegion OPTIONAL,
    IN CHAR_INFO FillChar)
{
    SHORT X, Y;
    PCHAR_INFO Ptr;
    // BOOLEAN bFullwidth;

    /* Bail out if the region to fill is empty */
    if (ConioIsRectEmpty(Region))
        return;

    /* Sanitize the exclusion region: if it's empty, ignore the region */
    if (ExcludeRegion && ConioIsRectEmpty(ExcludeRegion))
        ExcludeRegion = NULL;

#if 0
    ASSERT(Region->Left   >= 0 && Region->Left   < ScreenBuffer->ScreenBufferSize.X);
    ASSERT(Region->Right  >= 0 && Region->Right  < ScreenBuffer->ScreenBufferSize.X);
    ASSERT(Region->Top    >= 0 && Region->Top    < ScreenBuffer->ScreenBufferSize.Y);
    ASSERT(Region->Bottom >= 0 && Region->Bottom < ScreenBuffer->ScreenBufferSize.Y);

    if (ExcludeRegion)
    {
        ASSERT(ExcludeRegion->Left   >= 0 && ExcludeRegion->Left   < ScreenBuffer->ScreenBufferSize.X);
        ASSERT(ExcludeRegion->Right  >= 0 && ExcludeRegion->Right  < ScreenBuffer->ScreenBufferSize.X);
        ASSERT(ExcludeRegion->Top    >= 0 && ExcludeRegion->Top    < ScreenBuffer->ScreenBufferSize.Y);
        ASSERT(ExcludeRegion->Bottom >= 0 && ExcludeRegion->Bottom < ScreenBuffer->ScreenBufferSize.Y);
    }
#endif

    // bFullwidth = (ScreenBuffer->Header.Console->IsCJK && IS_FULL_WIDTH(FillChar.Char.UnicodeChar));

    /* Loop through the destination region */
    for (Y = Region->Top; Y <= Region->Bottom; ++Y)
    {
        Ptr = ConioCoordToPointer(ScreenBuffer, Region->Left, Y);
        for (X = Region->Left; X <= Region->Right; ++X)
        {
            // TODO: Correctly support filling with full-width characters.

            if (!ExcludeRegion ||
                !(X >= ExcludeRegion->Left && X <= ExcludeRegion->Right &&
                  Y >= ExcludeRegion->Top  && Y <= ExcludeRegion->Bottom))
            {
                /* We are outside the excluded region, fill the destination */
                *Ptr = FillChar;
                ConioClearExt(ScreenBuffer, Ptr, 1);
                // Ptr->Attributes &= ~COMMON_LVB_SBCSDBCS;
            }

            ++Ptr;
        }

        /*
         * A row filled to its last column: with a blank it is erased (not wrapped), with another character it is
         * wrapped like text that reached the last column. A row that had cells left out keeps what the copy gave it.
         */
        if (Region->Right >= ScreenBuffer->ScreenBufferSize.X - 1 &&
            (!ExcludeRegion || Y < ExcludeRegion->Top || Y > ExcludeRegion->Bottom))
        {
            if (FillChar.Char.UnicodeChar == L' ')
                ConioRowFlagsUpdate(ScreenBuffer, Y, 0, CONIO_ROW_WRAP | CONIO_ROW_PAD);
            else if (Region->Left == 0)
                ConioRowFlagsUpdate(ScreenBuffer, Y, CONIO_ROW_WRAP, CONIO_ROW_PAD);
        }
    }
}



// FIXME!
NTSTATUS NTAPI
ConDrvWriteConsoleInput(IN PCONSOLE Console,
                        IN PCONSOLE_INPUT_BUFFER InputBuffer,
                        IN BOOLEAN AppendToEnd,
                        IN PINPUT_RECORD InputRecord,
                        IN ULONG NumEventsToWrite,
                        OUT PULONG NumEventsWritten OPTIONAL);

/* The program reads a WINDOW_BUFFER_SIZE_EVENT with the size of the screen buffer (when it asked for window input) */
VOID
ConioNotifyBufferSize(PCONSOLE Console,
                      PTEXTMODE_SCREEN_BUFFER ScreenBuffer)
{
    if (Console->InputBuffer.Mode & ENABLE_WINDOW_INPUT)
    {
        ULONG NumEventsWritten;
        INPUT_RECORD er;

        er.EventType = WINDOW_BUFFER_SIZE_EVENT;
        er.Event.WindowBufferSizeEvent.dwSize = ScreenBuffer->ScreenBufferSize;

        // ConioProcessInputEvent(Console, &er);
        ConDrvWriteConsoleInput(Console,
                                &Console->InputBuffer,
                                TRUE,
                                &er,
                                1,
                                &NumEventsWritten);
    }
}

/*
 * RE-WRAPPING THE TEXT WHEN THE WIDTH OF THE BUFFER CHANGES (rows measured on Windows 10: ConsoleReflow.c)
 *
 * A logical line is a row plus the rows that follow it while the row is marked CONIO_ROW_WRAP (a write reached its
 * last column). The cells of the rows are joined (the blank that pads a row ending before a two-cell character, marked
 * CONIO_ROW_PAD, is dropped), the blanks after the last non-blank cell of the line are dropped, and the line is cut
 * again at the new width: every row but the last of the line is marked, a two-cell character that would straddle the
 * boundary moves whole to the next row and leaves a padding blank. A line that ends exactly at the end of a row and
 * had an empty row after it (the line break after a full row) gets that row back. When the new rows do not fit the
 * new height the OLDEST rows are dropped (a buffer that keeps its scrolled rows keeps these too). The cursor keeps its
 * place in the text of its line.
 *
 * The work is bounded: above CONIO_REFLOW_MAX_CELLS cells the width changes the way it did before (cells cut or
 * padded, flags cleared) and ReflowSkipped counts it. All sizes are 64-bit and checked before anything is allocated;
 * the new cells, flags, extended colors and the cursor are built on the side and swapped in at once (the console
 * is locked by the caller), so a failure leaves the buffer as it was and sends no event.
 */

typedef struct _CONIO_REFLOW
{
    PTEXTMODE_SCREEN_BUFFER Buff;
    ULONG W0, H0, W1, H1;
    ULONG Last;                 /* the last old row that holds something (or the cursor) */

    BOOLEAN Write;              /* FALSE: only count the rows */
    PCHAR_INFO NewBuffer;
    PCONSOLE_EXT_CELL NewExt;   /* may be NULL */
    PUCHAR NewFlags;
    ULONGLONG Skip;             /* the oldest rows that do not fit */
    ULONGLONG Rows;             /* rows produced so far */
    BOOLEAN KeepSkipped;        /* the oldest rows go to the rows kept for a pseudoconsole host */
    BOOLEAN OldExt;             /* the old cells have extended colors */

    ULONG CursorRow, CursorCol; /* the cursor in the old buffer */
    BOOLEAN CursorFound;
    ULONGLONG CursorNewRow;     /* in rows produced (before Skip) */
    ULONG CursorNewCol;
} CONIO_REFLOW, *PCONIO_REFLOW;

#define REFLOW_OLD_PHYS(c, y)   (((ULONG)(y) + (c)->Buff->VirtualY) % (c)->H0)
#define REFLOW_OLD_ROW(c, y)    (&(c)->Buff->Buffer[(ULONGLONG)REFLOW_OLD_PHYS(c, y) * (c)->W0])
#define REFLOW_OLD_FLAGS(c, y)  ((c)->Buff->RowFlags ? (c)->Buff->RowFlags[REFLOW_OLD_PHYS(c, y)] : 0)

static __inline BOOLEAN
ConioIsBlankCell(const CHAR_INFO *Cell)
{
    return !(Cell->Attributes & (COMMON_LVB_LEADING_BYTE | COMMON_LVB_TRAILING_BYTE)) &&
           (Cell->Char.UnicodeChar == L' ' || Cell->Char.UnicodeChar == UNICODE_NULL);
}

/* Where the cells (and the extended colors) of the new row Index go, NULL if nowhere */
static PCHAR_INFO
ConioReflowTarget(PCONIO_REFLOW Ctx, ULONGLONG Index, PCONSOLE_EXT_CELL *Ext)
{
    *Ext = NULL;
    if (!Ctx->Write) return NULL;
    if (Index < Ctx->Skip)
    {
        PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
        SIZE_T Slot = (SIZE_T)((Buff->ScrollTotal + Index) & (CONSOLE_SCROLLBACK_ROWS - 1));

        if (!Ctx->KeepSkipped) return NULL;
        if (Buff->ScrollExt) *Ext = &Buff->ScrollExt[Slot * Ctx->W1];
        return &Buff->ScrollRows[Slot * Ctx->W1];
    }
    Index -= Ctx->Skip;
    if (Index >= Ctx->H1) return NULL;  /* cannot happen (the count pass says how many rows there are) */
    if (Ctx->NewExt) *Ext = &Ctx->NewExt[Index * Ctx->W1];
    return &Ctx->NewBuffer[Index * Ctx->W1];
}

/* The row is complete: fill what is left of it with blanks and give it its flags */
static VOID
ConioReflowEndRow(PCONIO_REFLOW Ctx, ULONG Used, UCHAR Flags, WORD TailAttr)
{
    ULONGLONG Index = Ctx->Rows++;
    PCONSOLE_EXT_CELL Ext;
    PCHAR_INFO Cell = ConioReflowTarget(Ctx, Index, &Ext);
    ULONG i;

    if (!Cell) return;
    for (i = Used; i < Ctx->W1; ++i)
    {
        Cell[i].Char.UnicodeChar = L' ';
        Cell[i].Attributes = TailAttr;
    }
    if (Ext && Used < Ctx->W1)
        RtlZeroMemory(&Ext[Used], (Ctx->W1 - Used) * sizeof(*Ext));
    if (Index >= Ctx->Skip)
        Ctx->NewFlags[Index - Ctx->Skip] = Flags;
}

/*
 * Re-wrap the logical line that starts at row FirstRow of the old buffer. Returns the first row after the line.
 * CursorOffset is the position of the cursor in the cells of the line (or MAXULONG when it is not in the line).
 */
static ULONG
ConioReflowLine(PCONIO_REFLOW Ctx, ULONG FirstRow, ULONG CursorOffset)
{
    ULONG End = FirstRow, Row, Total = 0, Len = 0, i, Col;
    WORD TailAttr;
    BOOLEAN CursorHere = (CursorOffset != MAXULONG);

    /* The rows of the line: a marked row goes on in the next one (an empty row too) */
    while (End + 1 < Ctx->H0 && (REFLOW_OLD_FLAGS(Ctx, End) & CONIO_ROW_WRAP))
        ++End;

    /* The cells of the line (without the padding blanks) */
    for (Row = FirstRow; Row <= End; ++Row)
    {
        Total += Ctx->W0;
        if (Row != End && (REFLOW_OLD_FLAGS(Ctx, Row) & CONIO_ROW_PAD)) --Total;
    }

    /* The blanks after the last non-blank cell are not part of the text */
    {
        ULONG RowEnd = Total;

        for (Row = End + 1; Row-- > FirstRow; )
        {
            ULONG Cells = Ctx->W0 - ((Row != End && (REFLOW_OLD_FLAGS(Ctx, Row) & CONIO_ROW_PAD)) ? 1 : 0);
            PCHAR_INFO Cell = REFLOW_OLD_ROW(Ctx, Row);
            ULONG RowStart = RowEnd - Cells, k;

            for (k = Cells; k-- > 0; )
            {
                if (!ConioIsBlankCell(&Cell[k]))
                {
                    Len = RowStart + k + 1;
                    break;
                }
            }
            if (Len) break;
            RowEnd = RowStart;
        }
    }

    TailAttr = (WORD)(REFLOW_OLD_ROW(Ctx, End)[Ctx->W0 - 1].Attributes & ~COMMON_LVB_SBCSDBCS);

    /* Cut it at the new width */
    {
        ULONG R = FirstRow, K = 0, RowCells;

        Col = 0;
        RowCells = Ctx->W0 - ((R != End && (REFLOW_OLD_FLAGS(Ctx, R) & CONIO_ROW_PAD)) ? 1 : 0);
        for (i = 0; i < Len; )
        {
            PCHAR_INFO Cell = &REFLOW_OLD_ROW(Ctx, R)[K], Dst;
            PCONSOLE_EXT_CELL DstExt;
            ULONG Need = (Cell->Attributes & COMMON_LVB_LEADING_BYTE) ? 2 : 1, n;

            /* A leading cell without its trailing cell (not a character of two cells) is one cell */
            if (Need == 2 && (K + 1 >= RowCells || !(Cell[1].Attributes & COMMON_LVB_TRAILING_BYTE)))
                Need = 1;

            if (Col + Need > Ctx->W1)
            {
                /* The row is full, or a two-cell character does not fit its last cell (padding blank) */
                ConioReflowEndRow(Ctx, Col, (UCHAR)(CONIO_ROW_WRAP | (Col < Ctx->W1 ? CONIO_ROW_PAD : 0)), TailAttr);
                Col = 0;
            }

            if (CursorHere && CursorOffset >= i && CursorOffset < i + Need)
            {
                Ctx->CursorFound = TRUE;
                Ctx->CursorNewRow = Ctx->Rows;
                Ctx->CursorNewCol = Col + (CursorOffset - i);
            }

            Dst = ConioReflowTarget(Ctx, Ctx->Rows, &DstExt);
            if (Dst)
            {
                for (n = 0; n < Need; ++n)
                {
                    Dst[Col + n] = Cell[n];
                    if (DstExt && Ctx->OldExt)
                        DstExt[Col + n] = Ctx->Buff->ExtCells[&Cell[n] - Ctx->Buff->Buffer];
                    else if (DstExt)
                        RtlZeroMemory(&DstExt[Col + n], sizeof(*DstExt));
                }
                if (Need == 1)
                    Dst[Col].Attributes &= ~(COMMON_LVB_LEADING_BYTE | COMMON_LVB_TRAILING_BYTE);
            }
            Col += Need;
            i += Need;
            K += Need;
            while (K >= RowCells && i < Len)
            {
                ++R;
                K = 0;
                RowCells = Ctx->W0 - ((R != End && (REFLOW_OLD_FLAGS(Ctx, R) & CONIO_ROW_PAD)) ? 1 : 0);
            }
        }

        /*
         * A line that fills its rows exactly is followed by an empty row of the line (the row of the line break, or
         * the one the cursor waits in): measured, widening brings back the empty row that narrowing consumed.
         */
        if (Len != 0 && Col == Ctx->W1)
        {
            ConioReflowEndRow(Ctx, Col, CONIO_ROW_WRAP, TailAttr);
            Col = 0;
        }

        if (CursorHere && CursorOffset >= Len)
        {
            /* The cursor is after the text of the line (at its end, or in the blanks that were cut) */
            ULONGLONG At = (ULONGLONG)Col + (CursorOffset - Len);

            Ctx->CursorFound = TRUE;
            Ctx->CursorNewRow = Ctx->Rows;
            Ctx->CursorNewCol = (At < Ctx->W1) ? (ULONG)At : (Ctx->W1 - 1);
        }
        ConioReflowEndRow(Ctx, Col, 0, TailAttr);
    }
    return End + 1;
}

/*
 * Re-wrap the text of Buff to Size (the width differs from the one of the buffer). Returns STATUS_SUCCESS with
 * *Done TRUE when it is done, *Done FALSE when it was too big (nothing was changed), or an error status.
 */
static NTSTATUS
ConioReflowBuffer(PCONSOLE Console,
                  PTEXTMODE_SCREEN_BUFFER Buff,
                  COORD Size,
                  PBOOLEAN Done)
{
    CONIO_REFLOW Ctx;
    ULONG y, Row;
    ULONGLONG Rows, Cells;
    PCHAR_INFO NewBuffer, OldBuffer;
    PUCHAR NewFlags, OldFlags;
    PCONSOLE_EXT_CELL NewExt = NULL;
    WORD BottomAttr;
    COORD NewCursor;
    SHORT OldCursorY = Buff->CursorPosition.Y, OldTop = Buff->ViewOrigin.Y;
    ULONGLONG i;

    *Done = FALSE;
    RtlZeroMemory(&Ctx, sizeof(Ctx));
    Ctx.Buff = Buff;
    Ctx.W0 = Buff->ScreenBufferSize.X;
    Ctx.H0 = Buff->ScreenBufferSize.Y;
    Ctx.W1 = (ULONG)Size.X;
    Ctx.H1 = (ULONG)Size.Y;
    if (Ctx.W0 == 0 || Ctx.H0 == 0 || Ctx.W1 < 2 || Ctx.H1 == 0 || !Buff->RowFlags || !Buff->Buffer)
        return STATUS_SUCCESS;
    if ((ULONGLONG)Ctx.W1 * Ctx.H1 * sizeof(CHAR_INFO) > CONIO_BUFFER_MAX_BYTES)
        return STATUS_NO_MEMORY;

    Ctx.CursorRow = (ULONG)min(max((SHORT)0, Buff->CursorPosition.Y), (SHORT)(Ctx.H0 - 1));
    Ctx.CursorCol = (ULONG)min(max((SHORT)0, Buff->CursorPosition.X), (SHORT)(Ctx.W0 - 1));

    /* The last row that holds text, a mark or the cursor; what is below is blank */
    for (Row = Ctx.H0 - 1; Row > 0; --Row)
    {
        PCHAR_INFO Cell = REFLOW_OLD_ROW(&Ctx, Row);
        ULONG k;
        BOOLEAN Used = (REFLOW_OLD_FLAGS(&Ctx, Row) != 0);

        for (k = 0; !Used && k < Ctx.W0; ++k)
            Used = !ConioIsBlankCell(&Cell[k]);
        if (Used) break;
    }
    Ctx.Last = max(Row, Ctx.CursorRow);
    BottomAttr = (WORD)(REFLOW_OLD_ROW(&Ctx, Ctx.H0 - 1)[Ctx.W0 - 1].Attributes & ~COMMON_LVB_SBCSDBCS);

    /* The work is bounded (the rows read and the rows written) */
    Cells = (ULONGLONG)(Ctx.Last + 1) * max(Ctx.W0, Ctx.W1);
    if (Cells > CONIO_REFLOW_MAX_CELLS)
    {
        Buff->ReflowSkipped++;
        return STATUS_SUCCESS;
    }

    /* Pass 1: how many rows the text needs, and where the cursor goes */
    y = 0;
    while (y <= Ctx.Last)
    {
        ULONG Next, Offset = MAXULONG, e = y, Count, r;

        /* Is the cursor in this line? Its position is counted in the cells of the line */
        while (e + 1 < Ctx.H0 && (REFLOW_OLD_FLAGS(&Ctx, e) & CONIO_ROW_WRAP)) ++e;
        if (Ctx.CursorRow >= y && Ctx.CursorRow <= e)
        {
            Offset = 0;
            for (r = y; r < Ctx.CursorRow; ++r)
                Offset += Ctx.W0 - ((REFLOW_OLD_FLAGS(&Ctx, r) & CONIO_ROW_PAD) ? 1 : 0);
            Count = Ctx.W0 - ((Ctx.CursorRow != e && (REFLOW_OLD_FLAGS(&Ctx, Ctx.CursorRow) & CONIO_ROW_PAD)) ? 1 : 0);
            Offset += min(Ctx.CursorCol, Count);
        }
        Next = ConioReflowLine(&Ctx, y, Offset);
        if (Next <= y) break;           /* cannot happen */
        y = Next;
    }
    Rows = Ctx.Rows;
    if (Rows * Ctx.W1 > CONIO_REFLOW_MAX_CELLS)
    {
        Buff->ReflowSkipped++;
        return STATUS_SUCCESS;
    }

    /* The new buffer, built on the side */
    NewBuffer = ConsoleAllocHeap(0, (SIZE_T)Ctx.W1 * Ctx.H1 * sizeof(CHAR_INFO));
    if (!NewBuffer) return STATUS_NO_MEMORY;
    NewFlags = ConsoleAllocHeap(HEAP_ZERO_MEMORY, Ctx.H1);
    if (!NewFlags)
    {
        ConsoleFreeHeap(NewBuffer);
        return STATUS_NO_MEMORY;
    }
    for (i = 0; i < (ULONGLONG)Ctx.W1 * Ctx.H1; ++i)
    {
        NewBuffer[i].Char.UnicodeChar = L' ';
        NewBuffer[i].Attributes = BottomAttr;
    }
    if (ConioExtIsUsable(Buff) && (ULONGLONG)Ctx.W1 * Ctx.H1 <= CONIO_EXT_MAX_CELLS)
        NewExt = ConioAllocExtra(Buff, (SIZE_T)Ctx.W1 * Ctx.H1 * sizeof(CONSOLE_EXT_CELL));

    /* Nothing fails from here on: the rows that scrolled off get the new width */
    ConioResizeScrollback(Buff, Ctx.W1);
    Ctx.KeepSkipped = (Buff->ScrollRows != NULL);
    Ctx.OldExt = ConioExtIsUsable(Buff);
    if (Ctx.KeepSkipped && Ctx.OldExt && !Buff->ScrollExt)
        Buff->ScrollExt = ConioAllocExtra(Buff, CONIO_SCROLL_EXT_BYTES(Ctx.W1));

    /* Pass 2: write the rows; the oldest ones that do not fit are dropped, or kept with the scrolled ones */
    Ctx.Write = TRUE;
    Ctx.NewBuffer = NewBuffer;
    Ctx.NewFlags = NewFlags;
    Ctx.NewExt = NewExt;
    Ctx.Skip = (Rows > Ctx.H1) ? (Rows - Ctx.H1) : 0;
    Ctx.Rows = 0;
    Ctx.CursorFound = FALSE;
    y = 0;
    while (y <= Ctx.Last)
    {
        ULONG Next, Offset = MAXULONG, e = y, r, Count;

        while (e + 1 < Ctx.H0 && (REFLOW_OLD_FLAGS(&Ctx, e) & CONIO_ROW_WRAP)) ++e;
        if (Ctx.CursorRow >= y && Ctx.CursorRow <= e)
        {
            Offset = 0;
            for (r = y; r < Ctx.CursorRow; ++r)
                Offset += Ctx.W0 - ((REFLOW_OLD_FLAGS(&Ctx, r) & CONIO_ROW_PAD) ? 1 : 0);
            Count = Ctx.W0 - ((Ctx.CursorRow != e && (REFLOW_OLD_FLAGS(&Ctx, Ctx.CursorRow) & CONIO_ROW_PAD)) ? 1 : 0);
            Offset += min(Ctx.CursorCol, Count);
        }
        Next = ConioReflowLine(&Ctx, y, Offset);
        if (Next <= y) break;
        y = Next;
    }

    if (Ctx.KeepSkipped)
    {
        Buff->ScrollTotal += Ctx.Skip;
        Buff->ScrollMoved += Ctx.Skip;
    }

    /* ONE swap (the console is locked): cells, flags, extended colors, cursor, view */
    OldBuffer = Buff->Buffer;
    OldFlags = Buff->RowFlags;
    ConioFreeExtra(Buff, Buff->ExtCells, (SIZE_T)Buff->ExtCount * sizeof(CONSOLE_EXT_CELL));
    Buff->ExtCells = NewExt;
    Buff->ExtCount = NewExt ? Ctx.W1 * Ctx.H1 : 0;
    Buff->RowFlags = NewFlags;
    (void)InterlockedExchangePointer((PVOID volatile*)&Buff->Buffer, NewBuffer);
    Buff->ScreenBufferSize = Buff->OldScreenBufferSize = Size;
    Buff->VirtualY = 0;

    if (Ctx.CursorFound)
    {
        ULONGLONG CRow = (Ctx.CursorNewRow >= Ctx.Skip) ? (Ctx.CursorNewRow - Ctx.Skip) : 0;

        NewCursor.Y = (SHORT)min(CRow, (ULONGLONG)(Ctx.H1 - 1));
        NewCursor.X = (SHORT)min(Ctx.CursorNewCol, Ctx.W1 - 1);
    }
    else
    {
        NewCursor.X = (SHORT)min((ULONG)Buff->CursorPosition.X, Ctx.W1 - 1);
        NewCursor.Y = (SHORT)min((ULONG)Buff->CursorPosition.Y, Ctx.H1 - 1);
    }
    Buff->CursorPosition = NewCursor;
    Buff->Vt.DelayedWrap = FALSE;

    /* The view keeps its place relative to the cursor when the cursor was in it, and shows the cursor */
    {
        SHORT Delta = OldCursorY - OldTop;
        SHORT Top;
        SHORT MaxTop = (SHORT)(Ctx.H1 - Buff->ViewSize.Y);
        SHORT MaxLeft = (SHORT)(Ctx.W1 - Buff->ViewSize.X);

        if (Delta >= 0 && Delta < Buff->ViewSize.Y)
        {
            Top = NewCursor.Y - Delta;
            if (Top > MaxTop) Top = MaxTop;
            if (Top < 0) Top = 0;
            if (NewCursor.Y < Top) Top = NewCursor.Y;
            if (NewCursor.Y > Top + Buff->ViewSize.Y - 1) Top = NewCursor.Y - Buff->ViewSize.Y + 1;
        }
        else
        {
            Top = min(OldTop, MaxTop);
        }
        if (Top < 0) Top = 0;
        Buff->ViewOrigin.Y = Top;
        Buff->ViewOrigin.X = max((SHORT)0, min(Buff->ViewOrigin.X, MaxLeft));
    }

    ConsoleFreeHeap(OldBuffer);
    ConsoleFreeHeap(OldFlags);

    /* One event for the new width */
    ConioNotifyBufferSize(Console, Buff);

    *Done = TRUE;
    return STATUS_SUCCESS;
}

/* The width (or only the height) changes without re-wrapping: cells cut or padded, the wrap flags cleared on a width change */
static NTSTATUS
ConioResizePlain(PCONSOLE Console,
                 PTEXTMODE_SCREEN_BUFFER ScreenBuffer,
                 COORD Size)
{
    PCHAR_INFO Buffer;
    PCHAR_INFO Ptr;
    ULONG_PTR Offset = 0;
    WORD CurrentAttribute;
    USHORT CurrentY;
    PCHAR_INFO OldBuffer;
    PCONSOLE_EXT_CELL NewExt = NULL;
    DWORD i;
    DWORD diff;

    PUCHAR NewFlags, OldFlags;
    USHORT OldVirtualY;

    if ((ULONGLONG)Size.X * Size.Y * sizeof(CHAR_INFO) > CONIO_BUFFER_MAX_BYTES)
        return STATUS_NO_MEMORY;

    Buffer = ConsoleAllocHeap(HEAP_ZERO_MEMORY, (SIZE_T)Size.X * Size.Y * sizeof(CHAR_INFO));
    if (!Buffer) return STATUS_NO_MEMORY;
    NewFlags = ConsoleAllocHeap(HEAP_ZERO_MEMORY, Size.Y);
    if (!NewFlags)
    {
        ConsoleFreeHeap(Buffer);
        return STATUS_NO_MEMORY;
    }

    DPRINT("Resizing (%d,%d) to (%d,%d)\n", ScreenBuffer->ScreenBufferSize.X, ScreenBuffer->ScreenBufferSize.Y, Size.X, Size.Y);

    /*
     * In a pseudoconsole the rows move up when the cursor would be below the new last row, in every buffer (Windows 10
     * measured): what was printed last stays. The top rows are kept with the scrolled ones by a buffer that keeps those.
     */
    if ((Console->Hosted || ScreenBuffer->ScrollRows) && !ScreenBuffer->Vt.InAltBuffer && ScreenBuffer->CursorPosition.Y >= Size.Y)
    {
        SHORT Up = ScreenBuffer->CursorPosition.Y - Size.Y + 1;

        ConioRecordScrolledRows(ScreenBuffer, Up);
        ScreenBuffer->ScrollMoved += Up;
        ScreenBuffer->VirtualY = (USHORT)((ScreenBuffer->VirtualY + Up) % ScreenBuffer->ScreenBufferSize.Y);
        ScreenBuffer->CursorPosition.Y -= Up;
        ScreenBuffer->ViewOrigin.Y = max(0, ScreenBuffer->ViewOrigin.Y - Up);
    }
    ConioResizeScrollback(ScreenBuffer, Size.X);

    OldBuffer = ScreenBuffer->Buffer;

    for (CurrentY = 0; CurrentY < ScreenBuffer->ScreenBufferSize.Y && CurrentY < Size.Y; CurrentY++)
    {
        Ptr = ConioCoordToPointer(ScreenBuffer, 0, CurrentY);

        if (Size.X <= ScreenBuffer->ScreenBufferSize.X)
        {
            /* Reduce size */
            RtlCopyMemory(Buffer + Offset, Ptr, Size.X * sizeof(CHAR_INFO));
            Offset += Size.X;

            /* If we have cut a trailing full-width character in half, remove it completely */
            Ptr = Buffer + Offset - 1;
            if (Ptr->Attributes & COMMON_LVB_LEADING_BYTE)
            {
                Ptr->Char.UnicodeChar = L' ';
                /* Keep all the other original attributes intact */
                Ptr->Attributes &= ~COMMON_LVB_SBCSDBCS;
            }
        }
        else
        {
            /* Enlarge size */
            RtlCopyMemory(Buffer + Offset, Ptr, ScreenBuffer->ScreenBufferSize.X * sizeof(CHAR_INFO));
            Offset += ScreenBuffer->ScreenBufferSize.X;

            /* The attribute to be used is the one of the last cell of the current line */
            CurrentAttribute = ConioCoordToPointer(ScreenBuffer,
                                                   ScreenBuffer->ScreenBufferSize.X - 1,
                                                   CurrentY)->Attributes;
            CurrentAttribute &= ~COMMON_LVB_SBCSDBCS;

            diff = Size.X - ScreenBuffer->ScreenBufferSize.X;

            /* Zero-out the new part of the buffer */
            for (i = 0; i < diff; i++)
            {
                Ptr = Buffer + Offset;
                Ptr->Char.UnicodeChar = L' ';
                Ptr->Attributes = CurrentAttribute;
                ++Offset;
            }
        }
    }

    if (Size.Y > ScreenBuffer->ScreenBufferSize.Y)
    {
        diff = Size.X * (Size.Y - ScreenBuffer->ScreenBufferSize.Y);

        /* Zero-out the new part of the buffer */
        for (i = 0; i < diff; i++)
        {
            Ptr = Buffer + Offset;
            Ptr->Char.UnicodeChar = L' ';
            Ptr->Attributes = ScreenBuffer->ScreenDefaultAttrib;
            ++Offset;
        }
    }

    /* The extended colors follow the cells (without room for them the cells have the 16 colors) */
    if (ConioExtIsUsable(ScreenBuffer) && (ULONG)Size.X * Size.Y <= CONIO_EXT_MAX_CELLS)
    {
        NewExt = ConioAllocExtra(ScreenBuffer, (SIZE_T)Size.X * Size.Y * sizeof(CONSOLE_EXT_CELL));
        if (NewExt)
        {
            ULONG Columns = min((ULONG)Size.X, (ULONG)ScreenBuffer->ScreenBufferSize.X);

            for (CurrentY = 0; CurrentY < ScreenBuffer->ScreenBufferSize.Y && CurrentY < Size.Y; CurrentY++)
            {
                RtlCopyMemory(&NewExt[(SIZE_T)CurrentY * Size.X],
                              &ScreenBuffer->ExtCells[ConioCoordToPointer(ScreenBuffer, 0, CurrentY) - OldBuffer],
                              Columns * sizeof(CONSOLE_EXT_CELL));
            }
        }
    }
    ConioFreeExtra(ScreenBuffer, ScreenBuffer->ExtCells, (SIZE_T)ScreenBuffer->ExtCount * sizeof(CONSOLE_EXT_CELL));
    ScreenBuffer->ExtCells = NewExt;
    ScreenBuffer->ExtCount = NewExt ? (ULONG)Size.X * Size.Y : 0;

    /* The rows keep their flags when only the height changes (they are in the order of the new ring) */
    OldFlags = ScreenBuffer->RowFlags;
    OldVirtualY = ScreenBuffer->VirtualY;
    if (OldFlags && Size.X == ScreenBuffer->ScreenBufferSize.X)
    {
        for (CurrentY = 0; CurrentY < ScreenBuffer->ScreenBufferSize.Y && CurrentY < Size.Y; CurrentY++)
            NewFlags[CurrentY] = OldFlags[(CurrentY + OldVirtualY) % ScreenBuffer->ScreenBufferSize.Y];
    }
    ScreenBuffer->RowFlags = NewFlags;
    ConsoleFreeHeap(OldFlags);

    (void)InterlockedExchangePointer((PVOID volatile*)&ScreenBuffer->Buffer, Buffer);
    ConsoleFreeHeap(OldBuffer);
    ScreenBuffer->ScreenBufferSize = ScreenBuffer->OldScreenBufferSize = Size;
    ScreenBuffer->VirtualY = 0;

    /* Ensure the cursor and the view are within the buffer */
    ScreenBuffer->CursorPosition.X = min(ScreenBuffer->CursorPosition.X, Size.X - 1);
    ScreenBuffer->CursorPosition.Y = min(ScreenBuffer->CursorPosition.Y, Size.Y - 1);
    ScreenBuffer->ViewOrigin.X = min(ScreenBuffer->ViewOrigin.X, Size.X - ScreenBuffer->ViewSize.X);
    ScreenBuffer->ViewOrigin.Y = min(ScreenBuffer->ViewOrigin.Y, Size.Y - ScreenBuffer->ViewSize.Y);

    /* Trigger a buffer resize event */
    ConioNotifyBufferSize(Console, ScreenBuffer);

    return STATUS_SUCCESS;
}


NTSTATUS
ConioResizeBuffer(PCONSOLE Console,
                  PTEXTMODE_SCREEN_BUFFER ScreenBuffer,
                  COORD Size)
{
    /* Zero size is invalid */
    if (Size.X == 0 || Size.Y == 0)
        return STATUS_INVALID_PARAMETER;

    /* Buffer size is not allowed to be smaller than the view size */
    if (Size.X < ScreenBuffer->ViewSize.X || Size.Y < ScreenBuffer->ViewSize.Y)
        return STATUS_INVALID_PARAMETER;

    if (Size.X == ScreenBuffer->ScreenBufferSize.X && Size.Y == ScreenBuffer->ScreenBufferSize.Y)
    {
        // FIXME: Trigger a buffer resize event ??
        return STATUS_SUCCESS;
    }

    if (Console->FixedSize)
    {
        /*
         * The console is in fixed-size mode, so we cannot resize anything
         * at the moment. However, keep those settings somewhere so that
         * we can try to set them up when we will be allowed to do so.
         */
        ScreenBuffer->OldScreenBufferSize = Size;
        return STATUS_NOT_SUPPORTED; // STATUS_SUCCESS
    }

    /*
     * A change of the width re-wraps the text of the active screen buffer. The alternate screen of the virtual
     * terminal sequences is not re-wrapped (the program repaints it); a change of the height alone keeps every row.
     */
    if (Size.X != ScreenBuffer->ScreenBufferSize.X && !ScreenBuffer->Vt.InAltBuffer)
    {
        BOOLEAN Done;
        NTSTATUS Status = ConioReflowBuffer(Console, ScreenBuffer, Size, &Done);

        if (!NT_SUCCESS(Status) || Done) return Status;
    }
    return ConioResizePlain(Console, ScreenBuffer, Size);
}

NTSTATUS NTAPI
ConDrvChangeScreenBufferAttributes(IN PCONSOLE Console,
                                   IN PTEXTMODE_SCREEN_BUFFER Buffer,
                                   IN USHORT NewScreenAttrib,
                                   IN USHORT NewPopupAttrib)
{
    USHORT X, Y;
    PCHAR_INFO Ptr;

    COORD  TopLeft = {0};
    ULONG  NumCodesToWrite;
    USHORT OldScreenAttrib, OldPopupAttrib;

    if (Console == NULL || Buffer == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Validity check */
    ASSERT(Console == Buffer->Header.Console);

    /* Sanitize the new attributes */
    NewScreenAttrib &= ~COMMON_LVB_SBCSDBCS;
    NewPopupAttrib  &= ~COMMON_LVB_SBCSDBCS;

    NumCodesToWrite = Buffer->ScreenBufferSize.X * Buffer->ScreenBufferSize.Y;
    OldScreenAttrib = Buffer->ScreenDefaultAttrib;
    OldPopupAttrib  = Buffer->PopupDefaultAttrib;

    for (Y = 0; Y < Buffer->ScreenBufferSize.Y; ++Y)
    {
        Ptr = ConioCoordToPointer(Buffer, 0, Y);
        for (X = 0; X < Buffer->ScreenBufferSize.X; ++X)
        {
            /*
             * Change the current colors only if they are the old ones.
             */

            /* Foreground color */
            if ((Ptr->Attributes & 0x0F) == (OldScreenAttrib & 0x0F))
                Ptr->Attributes = (Ptr->Attributes & 0xFFF0) | (NewScreenAttrib & 0x0F);
            if ((Ptr->Attributes & 0x0F) == (OldPopupAttrib & 0x0F))
                Ptr->Attributes = (Ptr->Attributes & 0xFFF0) | (NewPopupAttrib & 0x0F);

            /* Background color */
            if ((Ptr->Attributes & 0xF0) == (OldScreenAttrib & 0xF0))
                Ptr->Attributes = (Ptr->Attributes & 0xFF0F) | (NewScreenAttrib & 0xF0);
            if ((Ptr->Attributes & 0xF0) == (OldPopupAttrib & 0xF0))
                Ptr->Attributes = (Ptr->Attributes & 0xFF0F) | (NewPopupAttrib & 0xF0);

            ++Ptr;
        }
    }

    /* Save foreground and background attributes for both screen and popup */
    Buffer->ScreenDefaultAttrib = NewScreenAttrib;
    Buffer->PopupDefaultAttrib  = NewPopupAttrib;

    /* These are also the colors that the virtual terminal resets to */
    Buffer->Vt.DefaultAttrib = (NewScreenAttrib & 0xFF);
    Buffer->Vt.Bold = Buffer->Vt.BoldBright = FALSE;
    Buffer->Vt.ExtFore = Buffer->Vt.ExtBack = 0;

    /* Refresh the display if needed */
    if ((PCONSOLE_SCREEN_BUFFER)Buffer == Console->ActiveBuffer)
    {
        SMALL_RECT UpdateRect;
        ConioComputeUpdateRect(Buffer, &UpdateRect, &TopLeft, NumCodesToWrite);
        TermDrawRegion(Console, &UpdateRect);
    }

    return STATUS_SUCCESS;
}


/* PUBLIC DRIVER APIS *********************************************************/

NTSTATUS NTAPI
ConDrvReadConsoleOutput(IN PCONSOLE Console,
                        IN PTEXTMODE_SCREEN_BUFFER Buffer,
                        IN BOOLEAN Unicode,
                        OUT PCHAR_INFO CharInfo/*Buffer*/,
                        IN OUT PSMALL_RECT ReadRegion)
{
    SHORT X, Y;
    SMALL_RECT ScreenBuffer;
    PCHAR_INFO CurCharInfo;
    SMALL_RECT CapturedReadRegion;
    PCHAR_INFO Ptr;

    if (Console == NULL || Buffer == NULL || CharInfo == NULL || ReadRegion == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Validity check */
    ASSERT(Console == Buffer->Header.Console);

    CapturedReadRegion = *ReadRegion;

    /* Make sure ReadRegion is inside the screen buffer */
    ConioInitRect(&ScreenBuffer, 0, 0,
                  Buffer->ScreenBufferSize.Y - 1,
                  Buffer->ScreenBufferSize.X - 1);
    if (!ConioGetIntersection(&CapturedReadRegion, &CapturedReadRegion, &ScreenBuffer))
    {
        /*
         * A ReadRegion with no cell in the screen buffer is refused: no data
         * is read and the region comes back empty (Right = Left - 1,
         * Bottom = Top - 1).
         */
        ReadRegion->Right  = ReadRegion->Left - 1;
        ReadRegion->Bottom = ReadRegion->Top  - 1;
        return STATUS_INVALID_PARAMETER;
    }

    CurCharInfo = CharInfo;

    for (Y = CapturedReadRegion.Top; Y <= CapturedReadRegion.Bottom; ++Y)
    {
        Ptr = ConioCoordToPointer(Buffer, CapturedReadRegion.Left, Y);
        for (X = CapturedReadRegion.Left; X <= CapturedReadRegion.Right; ++X)
        {
            if (Unicode)
            {
                CurCharInfo->Char.UnicodeChar = Ptr->Char.UnicodeChar;
            }
            else
            {
                // ConsoleOutputUnicodeToAnsiChar(Console, &CurCharInfo->Char.AsciiChar, &Ptr->Char.UnicodeChar);
                WideCharToMultiByte(Console->OutputCodePage, 0, &Ptr->Char.UnicodeChar, 1,
                                    &CurCharInfo->Char.AsciiChar, 1, NULL, NULL);
            }
#if (_WIN32_WINNT < _WIN32_WINNT_WIN8)
            /* NOTE: Windows < 8 compatibility: DBCS flags are filtered out */
            CurCharInfo->Attributes = (Ptr->Attributes & ~COMMON_LVB_SBCSDBCS);
#else
            CurCharInfo->Attributes = Ptr->Attributes;
#endif
            ++Ptr;
            ++CurCharInfo;
        }
    }

    *ReadRegion = CapturedReadRegion;

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
ConDrvWriteConsoleOutput(IN PCONSOLE Console,
                         IN PTEXTMODE_SCREEN_BUFFER Buffer,
                         IN BOOLEAN Unicode,
                         IN PCHAR_INFO CharInfo/*Buffer*/,
                         IN OUT PSMALL_RECT WriteRegion)
{
    SHORT X, Y;
    SMALL_RECT ScreenBuffer;
    PCHAR_INFO CurCharInfo;
    SMALL_RECT CapturedWriteRegion;
    PCHAR_INFO Ptr;

    if (Console == NULL || Buffer == NULL || CharInfo == NULL || WriteRegion == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Validity check */
    ASSERT(Console == Buffer->Header.Console);

    CapturedWriteRegion = *WriteRegion;

    /* Make sure WriteRegion is inside the screen buffer */
    ConioInitRect(&ScreenBuffer, 0, 0,
                  Buffer->ScreenBufferSize.Y - 1,
                  Buffer->ScreenBufferSize.X - 1);
    if (!ConioGetIntersection(&CapturedWriteRegion, &CapturedWriteRegion, &ScreenBuffer))
    {
        /*
         * It is okay to have a WriteRegion completely outside
         * the screen buffer. No data is written then.
         */
        return STATUS_SUCCESS;
    }

    CurCharInfo = CharInfo;

    for (Y = CapturedWriteRegion.Top; Y <= CapturedWriteRegion.Bottom; ++Y)
    {
        Ptr = ConioCoordToPointer(Buffer, CapturedWriteRegion.Left, Y);
        for (X = CapturedWriteRegion.Left; X <= CapturedWriteRegion.Right; ++X)
        {
            if (Unicode)
            {
                Ptr->Char.UnicodeChar = CurCharInfo->Char.UnicodeChar;
            }
            else
            {
                ConsoleOutputAnsiToUnicodeChar(Console, &Ptr->Char.UnicodeChar, &CurCharInfo->Char.AsciiChar);
            }
            // TODO: Sanitize DBCS attributes?
            Ptr->Attributes = CurCharInfo->Attributes;
            ConioClearExt(Buffer, Ptr, 1);
            ++Ptr;
            ++CurCharInfo;
        }
        /* A row written up to its last column is wrapped (measured, as for text) */
        if (CapturedWriteRegion.Right >= Buffer->ScreenBufferSize.X - 1)
            ConioRowFlagsUpdate(Buffer, Y, CONIO_ROW_WRAP, 0);
    }

    TermDrawRegion(Console, &CapturedWriteRegion);

    *WriteRegion = CapturedWriteRegion;

    return STATUS_SUCCESS;
}

/*
 * NOTE: This function is strongly inspired by ConDrvWriteConsoleOutput...
 * FIXME: This function MUST be moved into consrv/conoutput.c because only
 * consrv knows how to manipulate VDM screenbuffers.
 */
NTSTATUS NTAPI
ConDrvWriteConsoleOutputVDM(IN PCONSOLE Console,
                            IN PTEXTMODE_SCREEN_BUFFER Buffer,
                            IN PCHAR_CELL CharInfo/*Buffer*/,
                            IN COORD CharInfoSize,
                            IN PSMALL_RECT WriteRegion)
{
    SHORT X, Y;
    SMALL_RECT ScreenBuffer;
    PCHAR_CELL CurCharInfo;
    SMALL_RECT CapturedWriteRegion;
    PCHAR_INFO Ptr;

    if (Console == NULL || Buffer == NULL || CharInfo == NULL || WriteRegion == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Validity check */
    ASSERT(Console == Buffer->Header.Console);

    CapturedWriteRegion = *WriteRegion;

    /* Make sure WriteRegion is inside the screen buffer */
    ConioInitRect(&ScreenBuffer, 0, 0,
                  Buffer->ScreenBufferSize.Y - 1,
                  Buffer->ScreenBufferSize.X - 1);
    if (!ConioGetIntersection(&CapturedWriteRegion, &CapturedWriteRegion, &ScreenBuffer))
    {
        /*
         * It is okay to have a WriteRegion completely outside
         * the screen buffer. No data is written then.
         */
        return STATUS_SUCCESS;
    }

    // CurCharInfo = CharInfo;

    for (Y = CapturedWriteRegion.Top; Y <= CapturedWriteRegion.Bottom; ++Y)
    {
        /**/CurCharInfo = CharInfo + Y * CharInfoSize.X + CapturedWriteRegion.Left;/**/

        Ptr = ConioCoordToPointer(Buffer, CapturedWriteRegion.Left, Y);
        for (X = CapturedWriteRegion.Left; X <= CapturedWriteRegion.Right; ++X)
        {
            ConsoleOutputAnsiToUnicodeChar(Console, &Ptr->Char.UnicodeChar, &CurCharInfo->Char);
            Ptr->Attributes = CurCharInfo->Attributes;
            ConioClearExt(Buffer, Ptr, 1);
            ++Ptr;
            ++CurCharInfo;
        }
        if (CapturedWriteRegion.Right >= Buffer->ScreenBufferSize.X - 1)
            ConioRowFlagsUpdate(Buffer, Y, CONIO_ROW_WRAP, 0);
    }

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
ConDrvWriteConsole(IN PCONSOLE Console,
                   IN PTEXTMODE_SCREEN_BUFFER ScreenBuffer,
                   IN BOOLEAN Unicode,
                   IN PVOID StringBuffer,
                   IN ULONG NumCharsToWrite,
                   OUT PULONG NumCharsWritten OPTIONAL)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PWCHAR Buffer = NULL;
    ULONG Written = 0;
    ULONG Length;

    if (Console == NULL || ScreenBuffer == NULL /* || StringBuffer == NULL */)
        return STATUS_INVALID_PARAMETER;

    /* Validity checks */
    ASSERT(Console == ScreenBuffer->Header.Console);
    ASSERT((StringBuffer != NULL) || (StringBuffer == NULL && NumCharsToWrite == 0));

    /* Stop here if the console is paused */
    if (Console->ConsolePaused) return STATUS_PENDING;

    /* Convert the string to UNICODE */
    if (Unicode)
    {
        Buffer = StringBuffer;
    }
    else
    {
        Length = MultiByteToWideChar(Console->OutputCodePage, 0,
                                     (PCHAR)StringBuffer,
                                     NumCharsToWrite,
                                     NULL, 0);
        Buffer = ConsoleAllocHeap(0, Length * sizeof(WCHAR));
        if (Buffer)
        {
            MultiByteToWideChar(Console->OutputCodePage, 0,
                                (PCHAR)StringBuffer,
                                NumCharsToWrite,
                                (PWCHAR)Buffer, Length);
        }
        else
        {
            Status = STATUS_NO_MEMORY;
        }
    }

    /* Send it */
    if (Buffer)
    {
        if (NT_SUCCESS(Status))
        {
            /* An ANSI string can convert to fewer characters (DBCS, UTF-8) */
            Status = TermWriteStream(Console,
                                     ScreenBuffer,
                                     Buffer,
                                     Unicode ? NumCharsToWrite : Length,
                                     TRUE);
            if (NT_SUCCESS(Status))
            {
                Written = NumCharsToWrite;
            }
        }

        if (!Unicode) ConsoleFreeHeap(Buffer);
    }

    if (NumCharsWritten) *NumCharsWritten = Written;

    return Status;
}

static NTSTATUS
IntReadConsoleOutputStringChars(
    IN PCONSOLE Console,
    IN PTEXTMODE_SCREEN_BUFFER Buffer,
    OUT PVOID StringBuffer,
    IN BOOLEAN Unicode,
    IN ULONG NumCodesToRead,
    IN PCOORD ReadCoord,
    OUT PULONG NumCodesRead OPTIONAL)
{
    ULONG CodeSize;
    LPBYTE ReadBuffer = StringBuffer;
    SHORT X, Y;
    SHORT XStart = ReadCoord->X;
    ULONG nNumChars = 0;
    PCHAR_INFO Ptr;

    CodeSize = (Unicode ? RTL_FIELD_SIZE(CODE_ELEMENT, UnicodeChar)
                        : RTL_FIELD_SIZE(CODE_ELEMENT, AsciiChar));

    for (Y = ReadCoord->Y; Y < Buffer->ScreenBufferSize.Y; ++Y)
    {
        Ptr = ConioCoordToPointer(Buffer, XStart, Y);
        for (X = XStart; X < Buffer->ScreenBufferSize.X; ++X)
        {
            if (nNumChars >= NumCodesToRead)
                goto Quit;

            /*
             * For Chinese, Japanese and Korean.
             * For full-width characters: copy only the character specified
             * in the leading-byte cell, skipping the trailing-byte cell.
             */
            if (Ptr->Attributes & COMMON_LVB_TRAILING_BYTE)
            {
                /*
                 * Windows "compensates" for the fact this is a full-width
                 * character by reducing the amount of characters to be read.
                 * The understanding being that the specified amount of
                 * characters is also in "units" of (half-width) cells.
                 */
                if (NumCodesToRead > 0) --NumCodesToRead;
                ++Ptr;
                continue;
            }

            if (Unicode)
                *(PWCHAR)ReadBuffer = Ptr->Char.UnicodeChar;
            else
                ConsoleOutputUnicodeToAnsiChar(Console, (PCHAR)ReadBuffer, &Ptr->Char.UnicodeChar);

            ++Ptr;

            ReadBuffer += CodeSize;
            ++nNumChars;
        }
        /* Restart at the beginning of the next line */
        XStart = 0;
    }
Quit:

    if (NumCodesRead)
        *NumCodesRead = nNumChars;

    return STATUS_SUCCESS;
}

static NTSTATUS
IntReadConsoleOutputStringAttributes(
    IN PCONSOLE Console,
    IN PTEXTMODE_SCREEN_BUFFER Buffer,
    OUT PWORD StringBuffer,
    IN ULONG NumCodesToRead,
    IN PCOORD ReadCoord,
    OUT PULONG NumCodesRead OPTIONAL)
{
    SHORT X, Y;
    SHORT XStart = ReadCoord->X;
    ULONG nNumChars = 0;
    PCHAR_INFO Ptr;

    for (Y = ReadCoord->Y; Y < Buffer->ScreenBufferSize.Y; ++Y)
    {
        Ptr = ConioCoordToPointer(Buffer, XStart, Y);
        for (X = XStart; X < Buffer->ScreenBufferSize.X; ++X)
        {
            if (nNumChars >= NumCodesToRead)
                goto Quit;

            *StringBuffer = Ptr->Attributes;
            ++Ptr;

            ++StringBuffer;
            ++nNumChars;
        }
        /* Restart at the beginning of the next line */
        XStart = 0;
    }
Quit:

    if (NumCodesRead)
        *NumCodesRead = nNumChars;

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
ConDrvReadConsoleOutputString(
    IN PCONSOLE Console,
    IN PTEXTMODE_SCREEN_BUFFER Buffer,
    IN CODE_TYPE CodeType,
    OUT PVOID StringBuffer,
    IN ULONG NumCodesToRead,
    IN PCOORD ReadCoord,
    OUT PULONG NumCodesRead OPTIONAL)
{
    if (Console == NULL || Buffer == NULL || ReadCoord == NULL /* || EndCoord == NULL */)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Validity checks */
    ASSERT(Console == Buffer->Header.Console);
    ASSERT((StringBuffer != NULL) || (StringBuffer == NULL && NumCodesToRead == 0));

    if (NumCodesRead)
        *NumCodesRead = 0;

    if (!StringBuffer || (NumCodesToRead == 0))
        return STATUS_SUCCESS; // Nothing to do!

    /* Do nothing if the reading starting point is outside of the screen buffer */
    if ( ReadCoord->X < 0 || ReadCoord->X >= Buffer->ScreenBufferSize.X ||
         ReadCoord->Y < 0 || ReadCoord->Y >= Buffer->ScreenBufferSize.Y )
    {
        return STATUS_SUCCESS;
    }

    NumCodesToRead = min(NumCodesToRead, (ULONG)Buffer->ScreenBufferSize.X * Buffer->ScreenBufferSize.Y);

    switch (CodeType)
    {
        case CODE_ASCII:
        {
            return IntReadConsoleOutputStringChars(Console,
                                                   Buffer,
                                                   StringBuffer,
                                                   FALSE,
                                                   NumCodesToRead,
                                                   ReadCoord,
                                                   NumCodesRead);
        }

        case CODE_UNICODE:
        {
            return IntReadConsoleOutputStringChars(Console,
                                                   Buffer,
                                                   StringBuffer,
                                                   TRUE,
                                                   NumCodesToRead,
                                                   ReadCoord,
                                                   NumCodesRead);
        }

        case CODE_ATTRIBUTE:
        {
            C_ASSERT(RTL_FIELD_SIZE(CODE_ELEMENT, Attribute) == sizeof(WORD));
            return IntReadConsoleOutputStringAttributes(Console,
                                                        Buffer,
                                                        (PWORD)StringBuffer,
                                                        NumCodesToRead,
                                                        ReadCoord,
                                                        NumCodesRead);
        }

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

static NTSTATUS
IntWriteConsoleOutputStringChars(
    IN PCONSOLE Console,
    IN PTEXTMODE_SCREEN_BUFFER Buffer,
    IN PVOID StringBuffer,
    IN BOOLEAN Unicode,
    IN ULONG NumCodesToWrite,
    IN PCOORD WriteCoord,
    OUT PCOORD EndCoord,
    OUT PULONG NumCodesWritten OPTIONAL)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PWCHAR WriteBuffer = NULL;
    PWCHAR tmpString = NULL;
    ULONG Length;
    ULONG NumBytes = NumCodesToWrite;
    SHORT X, Y;
    SHORT XStart = WriteCoord->X;
    ULONG nNumChars = 0;
    PCHAR_INFO Ptr;

    *EndCoord = *WriteCoord;

    /* Convert the string to UNICODE */
    if (Unicode)
    {
        WriteBuffer = StringBuffer;
    }
    else
    {
        /* Convert the ASCII string into Unicode before writing it to the console */
        Length = MultiByteToWideChar(Console->OutputCodePage, 0,
                                     (PCHAR)StringBuffer,
                                     NumCodesToWrite,
                                     NULL, 0);
        tmpString = ConsoleAllocHeap(0, Length * sizeof(WCHAR));
        if (!tmpString)
        {
            Status = STATUS_NO_MEMORY;
            goto Quit;
        }

        MultiByteToWideChar(Console->OutputCodePage, 0,
                            (PCHAR)StringBuffer,
                            NumCodesToWrite,
                            tmpString, Length);

        NumCodesToWrite = Length;
        WriteBuffer = tmpString;
    }

    for (Y = WriteCoord->Y; Y < Buffer->ScreenBufferSize.Y; ++Y)
    {
        Ptr = ConioCoordToPointer(Buffer, XStart, Y);
        for (X = XStart; X < Buffer->ScreenBufferSize.X; ++X)
        {
            if (nNumChars >= NumCodesToWrite)
            {
                /* the cell that follows the last one written */
                EndCoord->X = X;
                EndCoord->Y = Y;
                goto Quit;
            }

            /* For Chinese, Japanese and Korean */
            if (CON_IS_FULL_WIDTH(Console, *WriteBuffer))
            {
                /* A full-width character cannot cross a line boundary */
                if (X >= Buffer->ScreenBufferSize.X - 1)
                {
                    /* Go to next line */
                    break; // Break the X-loop only.
                }

                /* Set the leading byte */
                Ptr->Char.UnicodeChar = *WriteBuffer;
                Ptr->Attributes &= ~COMMON_LVB_SBCSDBCS;
                Ptr->Attributes |= COMMON_LVB_LEADING_BYTE;
                ++Ptr;

                /* Set the trailing byte */
                Ptr->Char.UnicodeChar = L' ';
                Ptr->Attributes &= ~COMMON_LVB_SBCSDBCS;
                Ptr->Attributes |= COMMON_LVB_TRAILING_BYTE;

                /* The character took two cells: the column moves two (the loop moves it by one more) */
                ++X;
            }
            else
            {
                Ptr->Char.UnicodeChar = *WriteBuffer;
            }

            ++Ptr;

            ++WriteBuffer;
            ++nNumChars;
        }
        /* The text went through the last column of the row: the row is wrapped (measured) */
        if (X >= Buffer->ScreenBufferSize.X)
            ConioRowFlagsUpdate(Buffer, Y, CONIO_ROW_WRAP, 0);
        /* Restart at the beginning of the next line */
        XStart = 0;
    }
    /* the end of the screen buffer: the cell after the last one is below it */
    EndCoord->X = 0;
    EndCoord->Y = Buffer->ScreenBufferSize.Y;
Quit:

    if (tmpString)
    {
        ASSERT(!Unicode);
        ConsoleFreeHeap(tmpString);
    }

    /*
     * The count is of the codes that were sent: characters for a Unicode text, and bytes for an ANSI text, as on
     * Windows (measured: 30 bytes of UTF-8 for ten pairs of "a" and U+00E9 give 30, and 20 bytes of ten Japanese
     * characters in code page 932 give 20).
     */
    if (!Unicode && !NT_SUCCESS(Status))
    {
        nNumChars = 0;
    }
    else if (!Unicode && nNumChars < NumCodesToWrite)
    {
        /* not all of it fit: the bytes that make the characters that did */
        ULONG Low = 0, High = NumBytes;

        while (Low < High)
        {
            ULONG Mid = Low + (High - Low + 1) / 2;
            ULONG Chars = MultiByteToWideChar(Console->OutputCodePage, 0, (PCHAR)StringBuffer, Mid, NULL, 0);

            if (Chars <= nNumChars) Low = Mid; else High = Mid - 1;
        }
        nNumChars = Low;
    }
    else if (!Unicode)
    {
        nNumChars = NumBytes;
    }

    if (NumCodesWritten)
        *NumCodesWritten = nNumChars;

    return Status;
}

static NTSTATUS
IntWriteConsoleOutputStringAttribute(
    IN PCONSOLE Console,
    IN PTEXTMODE_SCREEN_BUFFER Buffer,
    IN PWORD StringBuffer,
    IN ULONG NumCodesToWrite,
    IN PCOORD WriteCoord,
    OUT PCOORD EndCoord,
    OUT PULONG NumCodesWritten OPTIONAL)
{
    SHORT X, Y;
    SHORT XStart = WriteCoord->X;
    ULONG nNumChars = 0;
    PCHAR_INFO Ptr;

    *EndCoord = *WriteCoord;

    for (Y = WriteCoord->Y; Y < Buffer->ScreenBufferSize.Y; ++Y)
    {
        Ptr = ConioCoordToPointer(Buffer, XStart, Y);
        for (X = XStart; X < Buffer->ScreenBufferSize.X; ++X)
        {
            if (nNumChars >= NumCodesToWrite)
            {
                /* the cell that follows the last one written */
                EndCoord->X = X;
                EndCoord->Y = Y;
                goto Quit;
            }

            Ptr->Attributes &= COMMON_LVB_SBCSDBCS;
            Ptr->Attributes |= (*StringBuffer & ~COMMON_LVB_SBCSDBCS);
            ConioClearExt(Buffer, Ptr, 1);

            ++Ptr;

            ++StringBuffer;
            ++nNumChars;
        }
        /* Restart at the beginning of the next line */
        XStart = 0;
    }
    /* the end of the screen buffer: the cell after the last one is below it */
    EndCoord->X = 0;
    EndCoord->Y = Buffer->ScreenBufferSize.Y;
Quit:

    if (NumCodesWritten)
        *NumCodesWritten = nNumChars;

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
ConDrvWriteConsoleOutputString(
    IN PCONSOLE Console,
    IN PTEXTMODE_SCREEN_BUFFER Buffer,
    IN CODE_TYPE CodeType,
    IN PVOID StringBuffer,
    IN ULONG NumCodesToWrite,
    IN PCOORD WriteCoord,
    OUT PCOORD EndCoord,
    OUT PULONG NumCodesWritten OPTIONAL)
{
    NTSTATUS Status;

    if (Console == NULL || Buffer == NULL || WriteCoord == NULL || EndCoord == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Where nothing is written, the cell that follows the last one is the starting point */
    *EndCoord = *WriteCoord;

    /* Validity checks */
    ASSERT(Console == Buffer->Header.Console);
    ASSERT((StringBuffer != NULL) || (StringBuffer == NULL && NumCodesToWrite == 0));

    if (NumCodesWritten)
        *NumCodesWritten = 0;

    if (!StringBuffer || (NumCodesToWrite == 0))
        return STATUS_SUCCESS; // Nothing to do!

    /* A starting point outside of the screen buffer: nothing is written, the call fails (Windows: ERROR_INVALID_PARAMETER, count 0) */
    if ( WriteCoord->X < 0 || WriteCoord->X >= Buffer->ScreenBufferSize.X ||
         WriteCoord->Y < 0 || WriteCoord->Y >= Buffer->ScreenBufferSize.Y )
    {
        return STATUS_INVALID_PARAMETER;
    }

    NumCodesToWrite = min(NumCodesToWrite, (ULONG)Buffer->ScreenBufferSize.X * Buffer->ScreenBufferSize.Y);

    switch (CodeType)
    {
        case CODE_ASCII:
        {
            C_ASSERT(RTL_FIELD_SIZE(CODE_ELEMENT, AsciiChar) == sizeof(CHAR));
            Status = IntWriteConsoleOutputStringChars(Console,
                                                      Buffer,
                                                      StringBuffer,
                                                      FALSE,
                                                      NumCodesToWrite,
                                                      WriteCoord,
                                                      EndCoord,
                                                      NumCodesWritten);
            break;
        }

        case CODE_UNICODE:
        {
            C_ASSERT(RTL_FIELD_SIZE(CODE_ELEMENT, UnicodeChar) == sizeof(WCHAR));
            Status = IntWriteConsoleOutputStringChars(Console,
                                                      Buffer,
                                                      StringBuffer,
                                                      TRUE,
                                                      NumCodesToWrite,
                                                      WriteCoord,
                                                      EndCoord,
                                                      NumCodesWritten);
            break;
        }

        case CODE_ATTRIBUTE:
        {
            C_ASSERT(RTL_FIELD_SIZE(CODE_ELEMENT, Attribute) == sizeof(WORD));
            Status = IntWriteConsoleOutputStringAttribute(Console,
                                                          Buffer,
                                                          (PWORD)StringBuffer,
                                                          NumCodesToWrite,
                                                          WriteCoord,
                                                          EndCoord,
                                                          NumCodesWritten);
            break;
        }

        default:
            return STATUS_INVALID_PARAMETER;
    }

    if ((PCONSOLE_SCREEN_BUFFER)Buffer == Console->ActiveBuffer)
    {
        SMALL_RECT UpdateRect;
        /* The cells that were written (a full-width character takes two), up to the cell that follows the last one */
        LONG Cells = ((LONG)EndCoord->Y - WriteCoord->Y) * Buffer->ScreenBufferSize.X + ((LONG)EndCoord->X - WriteCoord->X);

        if (Cells > 0)
        {
            ConioComputeUpdateRect(Buffer, &UpdateRect, WriteCoord, (UINT)Cells);
            TermDrawRegion(Console, &UpdateRect);
        }
    }

    return Status;
}

NTSTATUS NTAPI
ConDrvFillConsoleOutput(IN PCONSOLE Console,
                        IN PTEXTMODE_SCREEN_BUFFER Buffer,
                        IN CODE_TYPE CodeType,
                        IN CODE_ELEMENT Code,
                        IN ULONG NumCodesToWrite,
                        IN PCOORD WriteCoord,
                        OUT PULONG NumCodesWritten OPTIONAL)
{
    SHORT X, Y;
    SHORT XStart;
    ULONG nNumChars = 0, nCells;
    PCHAR_INFO Ptr;
    BOOLEAN bLead, bFullwidth;

    if (Console == NULL || Buffer == NULL || WriteCoord == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Validity check */
    ASSERT(Console == Buffer->Header.Console);

    if (NumCodesWritten)
        *NumCodesWritten = 0;

    if (NumCodesToWrite == 0)
        return STATUS_SUCCESS; // Nothing to do!

    /* Do nothing if the writing starting point is outside of the screen buffer */
    if ( WriteCoord->X < 0 || WriteCoord->X >= Buffer->ScreenBufferSize.X ||
         WriteCoord->Y < 0 || WriteCoord->Y >= Buffer->ScreenBufferSize.Y )
    {
        return STATUS_SUCCESS;
    }

    NumCodesToWrite = min(NumCodesToWrite, (ULONG)Buffer->ScreenBufferSize.X * Buffer->ScreenBufferSize.Y);

    if (CodeType == CODE_ASCII)
    {
        /* Conversion from the ASCII char to the UNICODE char */
        CODE_ELEMENT tmp;
        ConsoleOutputAnsiToUnicodeChar(Console, &tmp.UnicodeChar, &Code.AsciiChar);
        Code = tmp;
    }

    XStart = WriteCoord->X;

    /* For Chinese, Japanese and Korean */
    X = XStart;
    Y = WriteCoord->Y;
    bLead = TRUE;
    bFullwidth = FALSE;
    {
        /* Only a character code can be full-width: the value of an attribute fill is not a character */
        bFullwidth = (CodeType != CODE_ATTRIBUTE) && CON_IS_FULL_WIDTH(Console, Code.UnicodeChar);
        if (X > 0)
        {
            Ptr = ConioCoordToPointer(Buffer, X - 1, Y);
            if (Ptr->Attributes & COMMON_LVB_LEADING_BYTE)
            {
                Ptr->Char.UnicodeChar = L' ';
                Ptr->Attributes &= ~COMMON_LVB_SBCSDBCS;
            }
        }
    }

    if (bFullwidth)
    {
        /*
         * A full-width character takes two cells, a lead and a trail cell, and the count is of characters, not of
         * cells (measured on Windows 10). A character does not cross the end of a row: when one cell is left in the
         * row it is blanked and the character goes to the start of the next row. On the last row that cell is
         * blanked and the fill ends. The count returned is the number of characters written.
         */
        const SHORT Width = Buffer->ScreenBufferSize.X;
        const SHORT Height = Buffer->ScreenBufferSize.Y;

        X = XStart;
        Y = WriteCoord->Y;
        while (nNumChars < NumCodesToWrite && Y < Height)
        {
            if (X + 1 >= Width)
            {
                /*
                 * The fill goes on in the next row: this one wraps like text when the characters filled it up to
                 * its last cell; a blank cell left at its end ends the row (measured: the row is not wrapped)
                 */
                if (X == Width - 1)
                {
                    Ptr = ConioCoordToPointer(Buffer, X, Y);
                    Ptr->Char.UnicodeChar = L' ';
                    Ptr->Attributes &= ~COMMON_LVB_SBCSDBCS;
                    ConioRowFlagsUpdate(Buffer, Y, 0, CONIO_ROW_WRAP | CONIO_ROW_PAD);
                }
                else
                {
                    ConioRowFlagsUpdate(Buffer, Y, CONIO_ROW_WRAP, CONIO_ROW_PAD);
                }
                X = 0;
                ++Y;
                continue;
            }

            Ptr = ConioCoordToPointer(Buffer, X, Y);
            Ptr->Char.UnicodeChar = Code.UnicodeChar;
            Ptr->Attributes &= ~COMMON_LVB_SBCSDBCS;
            Ptr->Attributes |= COMMON_LVB_LEADING_BYTE;
            Ptr = ConioCoordToPointer(Buffer, X + 1, Y);
            Ptr->Char.UnicodeChar = Code.UnicodeChar;
            Ptr->Attributes &= ~COMMON_LVB_SBCSDBCS;
            Ptr->Attributes |= COMMON_LVB_TRAILING_BYTE;
            X += 2;
            ++nNumChars;
        }

        /* The characters filled the row up to its last cell and the count ended there: the row wraps like text */
        if (nNumChars > 0 && X >= Width && Y < Height)
            ConioRowFlagsUpdate(Buffer, Y, CONIO_ROW_WRAP, CONIO_ROW_PAD);

        /* The cells from the start to where the fill stopped, for the part of the window to redraw */
        nCells = ((ULONG)Y * Width + X) - ((ULONG)WriteCoord->Y * Width + WriteCoord->X);
        goto Done;
    }

    for (Y = WriteCoord->Y; Y < Buffer->ScreenBufferSize.Y; ++Y)
    {
        Ptr = ConioCoordToPointer(Buffer, XStart, Y);
        for (X = XStart; X < Buffer->ScreenBufferSize.X; ++X)
        {
            if (nNumChars >= NumCodesToWrite)
                goto Quit;

            switch (CodeType)
            {
                case CODE_ASCII:
                case CODE_UNICODE:
                    Ptr->Char.UnicodeChar = Code.UnicodeChar;
                    Ptr->Attributes &= ~COMMON_LVB_SBCSDBCS;
                    if (bFullwidth)
                    {
                        if (bLead)
                            Ptr->Attributes |= COMMON_LVB_LEADING_BYTE;
                        else
                            Ptr->Attributes |= COMMON_LVB_TRAILING_BYTE;
                    }
                    bLead = !bLead;
                    break;

                case CODE_ATTRIBUTE:
                    Ptr->Attributes &= COMMON_LVB_SBCSDBCS;
                    Ptr->Attributes |= (Code.Attribute & ~COMMON_LVB_SBCSDBCS);
                    ConioClearExt(Buffer, Ptr, 1);
                    break;
            }

            ++Ptr;

            ++nNumChars;
        }
        /*
         * A fill that went through the last column of the row: with a character it wraps the row like text, with a
         * blank (a cls) it erases it. The attributes alone change nothing.
         */
        if (X >= Buffer->ScreenBufferSize.X && CodeType != CODE_ATTRIBUTE)
        {
            if (Code.UnicodeChar == L' ')
                ConioRowFlagsUpdate(Buffer, Y, 0, CONIO_ROW_WRAP | CONIO_ROW_PAD);
            else
                ConioRowFlagsUpdate(Buffer, Y, CONIO_ROW_WRAP, CONIO_ROW_PAD);
        }
        /* Restart at the beginning of the next line */
        XStart = 0;
    }
Quit:
    nCells = nNumChars;

Done:
    if (NumCodesWritten)
        *NumCodesWritten = nNumChars;

    if ((PCONSOLE_SCREEN_BUFFER)Buffer == Console->ActiveBuffer)
    {
        SMALL_RECT UpdateRect;
        ConioComputeUpdateRect(Buffer, &UpdateRect, WriteCoord, nCells);
        TermDrawRegion(Console, &UpdateRect);

        /*
         * A region update for the cells filled (the character or the attribute). Measured on Windows: one
         * event for a fill within a row, whose right edge is one past the last cell filled (as far as the row goes).
         */
        if (TermWinEventsWanted(Console))
        {
            SHORT Right = UpdateRect.Right;

            if (UpdateRect.Top == UpdateRect.Bottom && Right < Buffer->ScreenBufferSize.X - 1)
                Right++;
            TermWinEvent(Console, EVENT_CONSOLE_UPDATE_REGION,
                         (LONG)MAKELONG(UpdateRect.Left, UpdateRect.Top),
                         (LONG)MAKELONG(Right, UpdateRect.Bottom));
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
ConDrvGetConsoleScreenBufferInfo(IN  PCONSOLE Console,
                                 IN  PTEXTMODE_SCREEN_BUFFER Buffer,
                                 OUT PCOORD ScreenBufferSize,
                                 OUT PCOORD CursorPosition,
                                 OUT PCOORD ViewOrigin,
                                 OUT PCOORD ViewSize,
                                 OUT PCOORD MaximumViewSize,
                                 OUT PWORD  Attributes)
{
    COORD LargestWindowSize;

    if (Console == NULL || Buffer == NULL || ScreenBufferSize == NULL ||
        CursorPosition  == NULL || ViewOrigin == NULL || ViewSize == NULL ||
        MaximumViewSize == NULL || Attributes == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Validity check */
    ASSERT(Console == Buffer->Header.Console);

    *ScreenBufferSize = Buffer->ScreenBufferSize;
    *CursorPosition   = Buffer->CursorPosition;
    *ViewOrigin       = Buffer->ViewOrigin;
    *ViewSize         = Buffer->ReportedView.X ? Buffer->ReportedView : Buffer->ViewSize;
    *Attributes       = Buffer->ScreenDefaultAttrib;

    /*
     * Retrieve the largest possible console window size, taking
     * into account the size of the console screen buffer.
     */
    TermGetLargestConsoleWindowSize(Console, &LargestWindowSize);
    LargestWindowSize.X = min(LargestWindowSize.X, Buffer->ScreenBufferSize.X);
    LargestWindowSize.Y = min(LargestWindowSize.Y, Buffer->ScreenBufferSize.Y);
    *MaximumViewSize = LargestWindowSize;

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
ConDrvSetConsoleTextAttribute(IN PCONSOLE Console,
                              IN PTEXTMODE_SCREEN_BUFFER Buffer,
                              IN WORD Attributes)
{
    if (Console == NULL || Buffer == NULL)
        return STATUS_INVALID_PARAMETER;

    /* Validity check */
    ASSERT(Console == Buffer->Header.Console);

    Buffer->ScreenDefaultAttrib = (Attributes & ~COMMON_LVB_SBCSDBCS);
    /* The attribute replaces the bold rendition of the virtual terminal */
    Buffer->Vt.Bold = Buffer->Vt.BoldBright = FALSE;
    Buffer->Vt.ExtFore = Buffer->Vt.ExtBack = 0;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
ConDrvSetConsoleScreenBufferSize(IN PCONSOLE Console,
                                 IN PTEXTMODE_SCREEN_BUFFER Buffer,
                                 IN PCOORD Size)
{
    NTSTATUS Status;
    COORD OldView, OldReported;

    if (Console == NULL || Buffer == NULL || Size == NULL)
        return STATUS_INVALID_PARAMETER;

    /* Validity check */
    ASSERT(Console == Buffer->Header.Console);

    OldView = Buffer->ViewSize;
    OldReported = Buffer->ReportedView;

    /*
     * In a pseudoconsole a program can make the buffer smaller than the window, and the window keeps its size
     * (Windows 10 measured). Here the view gets smaller with the buffer, and only the programs are told the old size.
     */
    if (Console->Hosted && Size->X > 0 && Size->Y > 0)
    {
        COORD Window = OldReported.X ? OldReported : OldView;

        Buffer->ViewSize.X = min(Window.X, Size->X);
        Buffer->ViewSize.Y = min(Window.Y, Size->Y);
        if (Window.X <= Size->X && Window.Y <= Size->Y)
            Window.X = Window.Y = 0;
        Buffer->ReportedView = Window;
    }

    Status = ConioResizeBuffer(Console, Buffer, *Size);
    if (NT_SUCCESS(Status))
    {
        TermResizeTerminal(Console);
    }
    else
    {
        Buffer->ViewSize = OldView;
        Buffer->ReportedView = OldReported;
    }

    return Status;
}

NTSTATUS NTAPI
ConDrvScrollConsoleScreenBuffer(
    IN PCONSOLE Console,
    IN PTEXTMODE_SCREEN_BUFFER Buffer,
    IN BOOLEAN Unicode,
    IN PSMALL_RECT ScrollRectangle,
    IN BOOLEAN UseClipRectangle,
    IN PSMALL_RECT ClipRectangle OPTIONAL,
    IN PCOORD DestinationOrigin,
    IN CHAR_INFO FillChar)
{
    COORD CapturedDestinationOrigin;
    SMALL_RECT ScreenBuffer;
    SMALL_RECT CapturedClipRectangle;
    SMALL_RECT SrcRegion;
    SMALL_RECT DstRegion;
    SMALL_RECT UpdateRegion;

    if (Console == NULL || Buffer == NULL || ScrollRectangle == NULL ||
        (UseClipRectangle && (ClipRectangle == NULL)) || DestinationOrigin == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Validity check */
    ASSERT(Console == Buffer->Header.Console);

    CapturedDestinationOrigin = *DestinationOrigin;

    /* Make sure the source rectangle is inside the screen buffer */
    ConioInitRect(&ScreenBuffer, 0, 0,
                  Buffer->ScreenBufferSize.Y - 1,
                  Buffer->ScreenBufferSize.X - 1);
    if (!ConioGetIntersection(&SrcRegion, ScrollRectangle, &ScreenBuffer))
    {
        return STATUS_SUCCESS;
    }

    /* If the source was clipped on the left or top, adjust the destination accordingly */
    if (ScrollRectangle->Left < 0)
        CapturedDestinationOrigin.X -= ScrollRectangle->Left;
    if (ScrollRectangle->Top < 0)
        CapturedDestinationOrigin.Y -= ScrollRectangle->Top;

    /*
     * If a clip rectangle is provided, clip it to the screen buffer,
     * otherwise use the latter one as the clip rectangle.
     */
    if (UseClipRectangle)
    {
        CapturedClipRectangle = *ClipRectangle;
        if (!ConioGetIntersection(&CapturedClipRectangle, &CapturedClipRectangle, &ScreenBuffer))
        {
            return STATUS_SUCCESS;
        }
    }
    else
    {
        CapturedClipRectangle = ScreenBuffer;
    }

    /*
     * Windows compatibility: Do nothing if the intersection of the source region
     * with the clip rectangle is empty, even if the intersection of destination
     * region with the clip rectangle is NOT empty and therefore it would have
     * been possible to copy contents to it...
     */
    if (!ConioGetIntersection(&UpdateRegion, &SrcRegion, &CapturedClipRectangle))
    {
        return STATUS_SUCCESS;
    }

    /* Initialize the destination rectangle, of same size as the source rectangle */
    ConioInitRect(&DstRegion,
                  CapturedDestinationOrigin.Y,
                  CapturedDestinationOrigin.X,
                  CapturedDestinationOrigin.Y + ConioRectHeight(&SrcRegion) - 1,
                  CapturedDestinationOrigin.X + ConioRectWidth(&SrcRegion ) - 1);

    if (ConioGetIntersection(&DstRegion, &DstRegion, &CapturedClipRectangle))
    {
        /*
         * Build the region image, within the source region,
         * of the destination region we should copy into.
         */
        SrcRegion.Left   += DstRegion.Left - CapturedDestinationOrigin.X;
        SrcRegion.Top    += DstRegion.Top  - CapturedDestinationOrigin.Y;
        SrcRegion.Right  = SrcRegion.Left + (DstRegion.Right - DstRegion.Left);
        SrcRegion.Bottom = SrcRegion.Top  + (DstRegion.Bottom - DstRegion.Top);

        /* Do the copy */
        CapturedDestinationOrigin.X = DstRegion.Left;
        CapturedDestinationOrigin.Y = DstRegion.Top;
        ConioCopyRegion(Buffer, &SrcRegion, &CapturedDestinationOrigin);
    }

    if (!Unicode)
    {
        /* Conversion from the ASCII char to the UNICODE char */
        WCHAR tmp;
        ConsoleOutputAnsiToUnicodeChar(Console, &tmp, &FillChar.Char.AsciiChar);
        FillChar.Char.UnicodeChar = tmp;
    }
    /* Sanitize the attribute */
    FillChar.Attributes &= ~COMMON_LVB_SBCSDBCS;

    /*
     * Fill the intersection (== UpdateRegion) of the source region with the
     * clip rectangle, excluding the destination region.
     */
    ConioFillRegion(Buffer, &UpdateRegion, &DstRegion, FillChar);

    if ((PCONSOLE_SCREEN_BUFFER)Buffer == Console->ActiveBuffer)
    {
        /* The shift of the contents, destination minus source (the event of a scrolled region) */
        if (TermWinEventsWanted(Console))
            TermWinEvent(Console, EVENT_CONSOLE_UPDATE_SCROLL,
                         DestinationOrigin->X - ScrollRectangle->Left,
                         DestinationOrigin->Y - ScrollRectangle->Top);

        ConioGetUnion(&UpdateRegion, &UpdateRegion, &DstRegion);
        if (ConioGetIntersection(&UpdateRegion, &UpdateRegion, &CapturedClipRectangle))
        {
            /* Draw update region */
            TermDrawRegion(Console, &UpdateRegion);
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS NTAPI
ConDrvSetConsoleWindowInfo(IN PCONSOLE Console,
                           IN PTEXTMODE_SCREEN_BUFFER Buffer,
                           IN BOOLEAN Absolute,
                           IN PSMALL_RECT WindowRect)
{
    struct { LONG Left, Top, Right, Bottom; } Rect;
    COORD LargestWindowSize;

    if (Console == NULL || Buffer == NULL || WindowRect == NULL)
        return STATUS_INVALID_PARAMETER;

    /* Validity check */
    ASSERT(Console == Buffer->Header.Console);

    /* The arithmetic is done in LONG: the rectangle is made of SHORTs and a sum must not wrap */
    Rect.Left   = WindowRect->Left;
    Rect.Top    = WindowRect->Top;
    Rect.Right  = WindowRect->Right;
    Rect.Bottom = WindowRect->Bottom;

    if (!Absolute)
    {
        /* Relative positions are given, transform them to absolute ones */
        Rect.Left   += Buffer->ViewOrigin.X;
        Rect.Top    += Buffer->ViewOrigin.Y;
        Rect.Right  += Buffer->ViewOrigin.X + Buffer->ViewSize.X - 1;
        Rect.Bottom += Buffer->ViewOrigin.Y + Buffer->ViewSize.Y - 1;
    }

    /*
     * The MSDN documentation on SetConsoleWindowInfo() is partially wrong about
     * the performed checks this API performs. While it is correct that the
     * 'Right'/'Bottom' members cannot be strictly smaller than the 'Left'/'Top'
     * members (the rectangle cannot be empty), they can be equal (describe one cell).
     */
    if (Rect.Left > Rect.Right || Rect.Top > Rect.Bottom)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /*
     * Forbid window sizes larger than the largest allowed console window size,
     * taking into account the size of the console screen buffer.
     */
    TermGetLargestConsoleWindowSize(Console, &LargestWindowSize);
    LargestWindowSize.X = min(LargestWindowSize.X, Buffer->ScreenBufferSize.X);
    LargestWindowSize.Y = min(LargestWindowSize.Y, Buffer->ScreenBufferSize.Y);
    if ((Rect.Right  - Rect.Left + 1 > LargestWindowSize.X) ||
        (Rect.Bottom - Rect.Top  + 1 > LargestWindowSize.Y))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /*
     * The window cannot extend beyond the screen buffer (documented for
     * SetConsoleWindowInfo). The error code is not documented precisely:
     * VERIFY ON ORACLE (ERROR_INVALID_PARAMETER is used here).
     */
    if (Rect.Right  > Buffer->ScreenBufferSize.X - 1 ||
        Rect.Bottom > Buffer->ScreenBufferSize.Y - 1)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /*
     * If the 'Left' or 'Top' member is negative the call succeeds and the window
     * is left as it is (Windows 10 22H2 measured, also for a relative move that
     * ends before the first column or row). A window that extends beyond
     * the screen buffer is refused first (not measured together with a
     * negative Left or Top).
     */
    if (Rect.Left < 0 || Rect.Top < 0)
        return STATUS_SUCCESS;

    /* The window is inside the buffer and at least one cell: these are the invariants of the view */
    Buffer->ViewOrigin.X = (SHORT)Rect.Left;
    Buffer->ViewOrigin.Y = (SHORT)Rect.Top;

    Buffer->ViewSize.X = (SHORT)(Rect.Right  - Rect.Left + 1);
    Buffer->ViewSize.Y = (SHORT)(Rect.Bottom - Rect.Top  + 1);
    Buffer->ReportedView.X = Buffer->ReportedView.Y = 0;

    TermResizeTerminal(Console);

    /* As on Windows 10 the program is told with one event that carries the size of the buffer (unchanged here) */
    if ((PCONSOLE_SCREEN_BUFFER)Buffer == Console->ActiveBuffer)
        ConioNotifyBufferSize(Console, Buffer);

    return STATUS_SUCCESS;
}

/* EOF */
