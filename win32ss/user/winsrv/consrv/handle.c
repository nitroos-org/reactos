/*
 * LICENSE:         GPL - See COPYING in the top level directory
 * PROJECT:         ReactOS Console Server DLL
 * FILE:            win32ss/user/winsrv/consrv/handle.c
 * PURPOSE:         Console I/O Handles functions
 * PROGRAMMERS:     David Welch
 *                  Jeffrey Morlan
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

/* INCLUDES *******************************************************************/

#include "consrv.h"

#include <stdlib.h>
#include <win/console.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

/*
 * Console handle.
 *
 * The value of a console handle is a real handle in the client process with
 * the low two bits set (IsConsoleHandle). The kernel ignores those two bits,
 * so a wait on the value made below kernel32 (NtWaitForSingleObject, a wait
 * completion packet, a thread pool wait) waits on that real handle: for an
 * input handle the console's input event, signaled while input is queued, and
 * for a screen buffer handle an event that is never signaled. Measured on
 * Windows 10 22H2 in a console window: both kinds of console handles can be
 * waited on that way, with these states (a pseudo console answers a screen
 * buffer wait as signaled; a console window does not). The real handle has
 * SYNCHRONIZE access only, so the
 * client cannot set or reset the events, and it is inheritable when the
 * console handle is, so that a child inherits it at the same value.
 */
typedef struct _CONSOLE_IO_HANDLE
{
    PCONSOLE_IO_OBJECT Object;   /* The object on which the handle points to */
    ULONG   Access;
    ULONG   ShareMode;
    BOOLEAN Inheritable;
    HANDLE  Value;               /* The console handle value: the client's wait handle | 3 */
    HANDLE  InheritedValue;      /* The parent's value, when inheriting gave the handle a new one */
} CONSOLE_IO_HANDLE, *PCONSOLE_IO_HANDLE;

/* The object behind the console handles of screen buffers: never signaled */
static HANDLE ConSrvOutputWaitEvent = NULL;


/* PRIVATE FUNCTIONS **********************************************************/

/* The event a console handle to Object stands for in the client process */
static HANDLE
ConSrvWaitObjectOf(IN PCONSOLE_IO_OBJECT Object)
{
    HANDLE Event;

    if (Object->Type == INPUT_BUFFER)
        return Object->Console->InputBuffer.ActiveEvent;

    if (ConSrvOutputWaitEvent == NULL)
    {
        if (!NT_SUCCESS(NtCreateEvent(&Event, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE)))
            return NULL;
        if (InterlockedCompareExchangePointer(&ConSrvOutputWaitEvent, Event, NULL) != NULL)
            NtClose(Event);
    }
    return ConSrvOutputWaitEvent;
}

/* Makes the client's wait handle for a new console handle to Object and returns the console handle value */
static NTSTATUS
ConSrvCreateHandleValue(IN PCONSOLE_PROCESS_DATA ProcessData,
                        IN PCONSOLE_IO_OBJECT Object,
                        IN BOOLEAN Inheritable,
                        OUT PHANDLE Value)
{
    HANDLE Source = ConSrvWaitObjectOf(Object), Target = NULL;
    NTSTATUS Status;

    if (Source == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = NtDuplicateObject(NtCurrentProcess(), Source,
                               ProcessData->Process->ProcessHandle, &Target,
                               SYNCHRONIZE, Inheritable ? OBJ_INHERIT : 0, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("NtDuplicateObject(console wait handle) failed: 0x%08lx\n", Status);
        return Status;
    }
    *Value = (HANDLE)((ULONG_PTR)Target | 0x3);
    return STATUS_SUCCESS;
}

/*
 * Whether the client's handle at a console handle value is the wait object of
 * Object. It is not when the client closed it itself (NtClose on the value)
 * and the slot was reused, or when the kernel did not give an inheriting
 * process the parent's handle (no inheritance, or not in its handle list).
 */
static BOOLEAN
ConSrvHandleValueIsLive(IN PCONSOLE_PROCESS_DATA ProcessData,
                        IN HANDLE Value,
                        IN PCONSOLE_IO_OBJECT Object)
{
    HANDLE Target = (HANDLE)((ULONG_PTR)Value & ~(ULONG_PTR)0x3);
    HANDLE Source, Copy = NULL;
    BOOLEAN Live;

    if (Object == NULL || Target == NULL || ProcessData->Process == NULL)
        return FALSE;
    Source = ConSrvWaitObjectOf(Object);
    if (Source == NULL ||
        !NT_SUCCESS(NtDuplicateObject(ProcessData->Process->ProcessHandle, Target,
                                      NtCurrentProcess(), &Copy, 0, 0, DUPLICATE_SAME_ACCESS)))
    {
        return FALSE;
    }
    Live = (NtCompareObjects(Copy, Source) == STATUS_SUCCESS);
    NtClose(Copy);
    return Live;
}

/* Closes the client's wait handle of a console handle, if the client still has it */
static VOID
ConSrvCloseHandleValue(IN PCONSOLE_PROCESS_DATA ProcessData,
                       IN PCONSOLE_IO_HANDLE Handle)
{
    if (ConSrvHandleValueIsLive(ProcessData, Handle->Value, Handle->Object))
    {
        NtDuplicateObject(ProcessData->Process->ProcessHandle,
                          (HANDLE)((ULONG_PTR)Handle->Value & ~(ULONG_PTR)0x3),
                          NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
    }
}

/* The entry of a console handle value, or NULL; the caller holds HandleTableLock */
static PCONSOLE_IO_HANDLE
ConSrvFindHandle(IN PCONSOLE_PROCESS_DATA ProcessData,
                 IN HANDLE Handle)
{
    ULONG i;

    if (!IsConsoleHandle(Handle) || ProcessData->HandleTable == NULL)
        return NULL;
    for (i = 0; i < ProcessData->HandleTableSize; i++)
    {
        if (ProcessData->HandleTable[i].Object != NULL &&
            ProcessData->HandleTable[i].Value == Handle)
        {
            return &ProcessData->HandleTable[i];
        }
    }
    return NULL;
}

static LONG
AdjustHandleCounts(IN PCONSOLE_IO_HANDLE Handle,
                   IN LONG Change)
{
    PCONSOLE_IO_OBJECT Object = Handle->Object;

    DPRINT("AdjustHandleCounts(0x%p, %d), Object = 0x%p\n",
           Handle, Change, Object);
    DPRINT("\tAdjustHandleCounts(0x%p, %d), Object = 0x%p, Object->ReferenceCount = %d, Object->Type = %lu\n",
           Handle, Change, Object, Object->ReferenceCount, Object->Type);

    if (Handle->Access & GENERIC_READ)           Object->AccessRead += Change;
    if (Handle->Access & GENERIC_WRITE)          Object->AccessWrite += Change;
    if (!(Handle->ShareMode & FILE_SHARE_READ))  Object->ExclusiveRead += Change;
    if (!(Handle->ShareMode & FILE_SHARE_WRITE)) Object->ExclusiveWrite += Change;

    Object->ReferenceCount += Change;

    return Object->ReferenceCount;
}

static VOID
ConSrvCloseHandle(IN PCONSOLE_PROCESS_DATA ProcessData,
                  IN PCONSOLE_IO_HANDLE Handle)
{
    PCONSOLE_IO_OBJECT Object = Handle->Object;
    if (Object != NULL)
    {
        ConSrvCloseHandleValue(ProcessData, Handle);

        /*
         * If this is a input handle, notify and dereference
         * all the waits related to this handle.
         */
        if (Object->Type == INPUT_BUFFER)
        {
            // PCONSOLE_INPUT_BUFFER InputBuffer = (PCONSOLE_INPUT_BUFFER)Object;
            PCONSRV_CONSOLE Console = (PCONSRV_CONSOLE)Object->Console;

            /*
             * Wake up all the writing waiters related to this handle for this
             * input buffer, if any, then dereference them and purge them all
             * from the list.
             * To select them amongst all the waiters for this input buffer,
             * pass the handle pointer to the waiters, then they will check
             * whether or not they are related to this handle and if so, they
             * return.
             */
            CsrNotifyWait(&Console->ReadWaitQueue,
                          TRUE,
                          NULL,
                          (PVOID)Handle);
            if (!IsListEmpty(&Console->ReadWaitQueue))
            {
                CsrDereferenceWait(&Console->ReadWaitQueue);
            }
        }

        /* If the last handle to a screen buffer is closed, delete it... */
        if (AdjustHandleCounts(Handle, -1) == 0)
        {
            if (Object->Type == TEXTMODE_BUFFER || Object->Type == GRAPHICS_BUFFER)
            {
                PCONSOLE_SCREEN_BUFFER Buffer = (PCONSOLE_SCREEN_BUFFER)Object;
                /* ...unless it's the only buffer left. Windows allows deletion
                 * even of the last buffer, but having to deal with a lack of
                 * any active buffer might be error-prone. */
                if (Buffer->ListEntry.Flink != Buffer->ListEntry.Blink)
                    ConDrvDeleteScreenBuffer(Buffer);
            }
            else if (Object->Type == INPUT_BUFFER)
            {
                DPRINT("Closing the input buffer\n");
            }
            else
            {
                DPRINT1("Invalid object type %d\n", Object->Type);
            }
        }

        /* Invalidate (zero-out) this handle entry */
        // Handle->Object = NULL;
        // RtlZeroMemory(Handle, sizeof(*Handle));
    }
    RtlZeroMemory(Handle, sizeof(*Handle)); // Be sure the whole entry is invalidated.
}


static int __cdecl
ConSrvCompareHandleValues(const void *Left, const void *Right)
{
    ULONG_PTR A = (ULONG_PTR)*(const HANDLE *)Left;
    ULONG_PTR B = (ULONG_PTR)*(const HANDLE *)Right;
    return (A > B) - (A < B);
}


NTSTATUS
ConSrvInheritHandlesTable(IN PCONSOLE_PROCESS_DATA SourceProcessData,
                          IN PCONSOLE_PROCESS_DATA TargetProcessData)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG i, j;
    PCSR_PROCESS TargetProcess = TargetProcessData->Process;

    RtlEnterCriticalSection(&SourceProcessData->HandleTableLock);

    /* Inherit a handles table only if there is no already */
    if (TargetProcessData->HandleTable != NULL /* || TargetProcessData->HandleTableSize != 0 */)
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    if (TargetProcess->HandleListPresent)
    {
        /* A valid selection cannot contain more entries than the table.
         * Sort the captured CSR buffer to validate duplicates in O(n log n). */
        if (TargetProcess->InheritHandleCount > SourceProcessData->HandleTableSize)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }
        if (TargetProcess->InheritHandleCount > 1)
            qsort(TargetProcess->InheritHandleList,
                  TargetProcess->InheritHandleCount, sizeof(HANDLE),
                  ConSrvCompareHandleValues);

        /* Validate and copy while the parent table remains locked. */
        for (i = 0; i < TargetProcess->InheritHandleCount; ++i)
        {
            PCONSOLE_IO_HANDLE Listed = ConSrvFindHandle(SourceProcessData,
                                                         TargetProcess->InheritHandleList[i]);
            if (i && TargetProcess->InheritHandleList[i - 1] == TargetProcess->InheritHandleList[i])
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Quit;
            }
            if (Listed == NULL || !Listed->Inheritable)
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Quit;
            }
        }
    }

    /* Allocate a new handle table for the child process */
    TargetProcessData->HandleTable = ConsoleAllocHeap(HEAP_ZERO_MEMORY,
                                                      SourceProcessData->HandleTableSize
                                                        * sizeof(CONSOLE_IO_HANDLE));
    if (TargetProcessData->HandleTable == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    TargetProcessData->HandleTableSize = SourceProcessData->HandleTableSize;

    /*
     * Parse the parent process' handles table and, for each handle,
     * do a copy of it and reference it, if the handle is inheritable.
     */
    for (i = 0, j = 0; i < SourceProcessData->HandleTableSize; i++)
    {
        if (SourceProcessData->HandleTable[i].Object != NULL &&
            SourceProcessData->HandleTable[i].Inheritable)
        {
            /*
             * Copy the handle data and increment the reference count of the
             * pointed object (via the call to ConSrvCreateHandleEntry == AdjustHandleCounts).
             */
            /* Windows 7 inherits console handles separately from the native
             * list. Preserve their values, including unlisted standard handles.
             * Keep the legacy path unchanged when there is no attribute. */
            PCONSOLE_IO_HANDLE Entry;

            if (TargetProcess->HandleListPresent) j = i;
            Entry = &TargetProcessData->HandleTable[j];
            *Entry = SourceProcessData->HandleTable[i];
            Entry->InheritedValue = NULL;
            AdjustHandleCounts(Entry, +1);
            ++j;

            /*
             * The kernel gave the child the wait handle of the parent only if it
             * inherited handles at all and this one was listed (with a handle list, only
             * a listed one has a wait handle of the parent's value). Otherwise the
             * value names nothing, or another object, in the child: the entry
             * gets a wait handle of its own and so a new value, and the child
             * learns the new values of its standard handles when it connects
             * (ConSrvRemapInheritedHandle), as a child that does not inherit
             * handles gets new standard handles on Windows.
             */
            if ((TargetProcess->HandleListPresent &&
                 (TargetProcess->InheritHandleCount == 0 ||
                  bsearch(&Entry->Value, TargetProcess->InheritHandleList, TargetProcess->InheritHandleCount,
                         sizeof(HANDLE), ConSrvCompareHandleValues) == NULL)) ||
                !ConSrvHandleValueIsLive(TargetProcessData, Entry->Value, Entry->Object))
            {
                HANDLE NewValue;

                if (NT_SUCCESS(ConSrvCreateHandleValue(TargetProcessData, Entry->Object,
                                                       Entry->Inheritable, &NewValue)))
                {
                    Entry->InheritedValue = Entry->Value;
                    Entry->Value = NewValue;
                }
                else
                {
                    /* The entry cannot get a value of its own and must not keep the value of the
                       parent, which does not name it in this process: the process has no such entry */
                    AdjustHandleCounts(Entry, -1);
                    RtlZeroMemory(Entry, sizeof(*Entry));
                    if (!TargetProcess->HandleListPresent)
                        --j;
                }
            }
        }
    }

Quit:
    RtlLeaveCriticalSection(&SourceProcessData->HandleTableLock);
    return Status;
}

/*
 * The value a standard handle of an inheriting process has now: a console
 * handle that ConSrvInheritHandlesTable gave a new value is replaced by it.
 * Anything else is left as it is.
 */
VOID
ConSrvRemapInheritedHandle(IN PCONSOLE_PROCESS_DATA ProcessData,
                           IN OUT PHANDLE Handle)
{
    ULONG i;

    if (!IsConsoleHandle(*Handle))
        return;

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);
    for (i = 0; i < ProcessData->HandleTableSize; i++)
    {
        if (ProcessData->HandleTable[i].Object != NULL &&
            ProcessData->HandleTable[i].InheritedValue == *Handle)
        {
            *Handle = ProcessData->HandleTable[i].Value;
            break;
        }
    }
    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
}

/*
 * Standard handles that the process was started with explicitly (STARTF_USESTDHANDLES)
 * and that name console handles of its parent which the kernel did not give it, because
 * they are not in the handle list: the process keeps those values, and they name nothing
 * in the process (measured on Windows 10, for the input, the output and the error handle
 * alike). The entries that inheriting renumbered for them are closed: the entry that
 * holds a kept value as its parent value, and any renumbered entry whose new value is a
 * kept value, so that a kept value names no console object in the process.
 * The console is locked first, then the handle table, as every other close does.
 */
VOID
ConSrvDiscardRenumberedHandles(IN PCONSOLE_PROCESS_DATA ProcessData,
                               IN HANDLE InputHandle,
                               IN HANDLE OutputHandle,
                               IN HANDLE ErrorHandle)
{
    PCONSRV_CONSOLE Console;
    HANDLE Kept[3];
    ULONG i, j;

    Kept[0] = InputHandle;
    Kept[1] = OutputHandle;
    Kept[2] = ErrorHandle;

    if (!NT_SUCCESS(ConSrvGetConsole(ProcessData, &Console, TRUE)))
        return;

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);
    for (j = 0; j < RTL_NUMBER_OF(Kept); j++)
    {
        if (!IsConsoleHandle(Kept[j]))
            continue;

        for (i = 0; i < ProcessData->HandleTableSize; i++)
        {
            PCONSOLE_IO_HANDLE Entry = &ProcessData->HandleTable[i];

            if (Entry->Object != NULL && Entry->InheritedValue != NULL &&
                (Entry->InheritedValue == Kept[j] || Entry->Value == Kept[j]))
            {
                ConSrvCloseHandle(ProcessData, Entry);
            }
        }
    }

    /*
     * With an explicit handle list and explicit standard handles, the process has the console
     * handles that are in the list and no other (measured on Windows 10: no value of the process
     * answers a console call for the console handles of the parent that were left out): the
     * entries that inheriting renumbered are not given to the process either.
     */
    if (ProcessData->Process->HandleListPresent)
    {
        for (i = 0; i < ProcessData->HandleTableSize; i++)
        {
            PCONSOLE_IO_HANDLE Entry = &ProcessData->HandleTable[i];

            if (Entry->Object != NULL && Entry->InheritedValue != NULL)
                ConSrvCloseHandle(ProcessData, Entry);
        }
    }
    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    ConSrvReleaseConsole(Console, TRUE);
}

VOID
ConSrvFreeHandlesTable(IN PCONSOLE_PROCESS_DATA ProcessData)
{
    RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    if (ProcessData->HandleTable != NULL)
    {
        ULONG i;

        /*
         * ProcessData->ConsoleHandle is NULL (and the assertion fails) when
         * ConSrvFreeHandlesTable is called in ConSrvConnect during the
         * allocation of a new console.
         */
        // ASSERT(ProcessData->ConsoleHandle);
        if (ProcessData->ConsoleHandle != NULL)
        {
            /* Close all the console handles */
            for (i = 0; i < ProcessData->HandleTableSize; i++)
            {
                ConSrvCloseHandle(ProcessData, &ProcessData->HandleTable[i]);
            }
        }
        /* Free the handles table memory */
        ConsoleFreeHeap(ProcessData->HandleTable);
        ProcessData->HandleTable = NULL;
    }

    ProcessData->HandleTableSize = 0;

    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
}






// ConSrvCreateObject
VOID
ConSrvInitObject(IN OUT PCONSOLE_IO_OBJECT Object,
                 IN CONSOLE_IO_OBJECT_TYPE Type,
                 IN PCONSOLE Console)
{
    ASSERT(Object);
    // if (!Object) return;

    Object->Type    = Type;
    Object->Console = Console;
    Object->ReferenceCount = 0;

    Object->AccessRead    = Object->AccessWrite    = 0;
    Object->ExclusiveRead = Object->ExclusiveWrite = 0;
}

NTSTATUS
ConSrvInsertObject(IN PCONSOLE_PROCESS_DATA ProcessData,
                   OUT PHANDLE Handle,
                   IN PCONSOLE_IO_OBJECT Object,
                   IN ULONG Access,
                   IN BOOLEAN Inheritable,
                   IN ULONG ShareMode)
{
#define IO_HANDLES_INCREMENT    2 * 3

    ULONG i = 0;
    PCONSOLE_IO_HANDLE Block;
    HANDLE Value;
    NTSTATUS Status;

    // NOTE: Commented out because calling code always lock HandleTableLock before.
    // RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    ASSERT( (ProcessData->HandleTable == NULL && ProcessData->HandleTableSize == 0) ||
            (ProcessData->HandleTable != NULL && ProcessData->HandleTableSize != 0) );

    Status = ConSrvCreateHandleValue(ProcessData, Object, Inheritable, &Value);
    if (!NT_SUCCESS(Status))
        return Status;

    if (ProcessData->HandleTable)
    {
        for (i = 0; i < ProcessData->HandleTableSize; i++)
        {
            if (ProcessData->HandleTable[i].Object == NULL)
                break;
        }
    }

    if (i >= ProcessData->HandleTableSize)
    {
        /* Allocate a new handles table */
        Block = ConsoleAllocHeap(HEAP_ZERO_MEMORY,
                                 (ProcessData->HandleTableSize +
                                    IO_HANDLES_INCREMENT) * sizeof(CONSOLE_IO_HANDLE));
        if (Block == NULL)
        {
            CONSOLE_IO_HANDLE Unused = { Object, Access, ShareMode, Inheritable, Value };
            ConSrvCloseHandleValue(ProcessData, &Unused);
            // RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
            return STATUS_UNSUCCESSFUL;
        }

        /* If we previously had a handles table, free it and use the new one */
        if (ProcessData->HandleTable)
        {
            /* Copy the handles from the old table to the new one */
            RtlCopyMemory(Block,
                          ProcessData->HandleTable,
                          ProcessData->HandleTableSize * sizeof(CONSOLE_IO_HANDLE));
            ConsoleFreeHeap(ProcessData->HandleTable);
        }
        ProcessData->HandleTable = Block;
        ProcessData->HandleTableSize += IO_HANDLES_INCREMENT;
    }

    ProcessData->HandleTable[i].Object      = Object;
    ProcessData->HandleTable[i].Access      = Access;
    ProcessData->HandleTable[i].Inheritable = Inheritable;
    ProcessData->HandleTable[i].ShareMode   = ShareMode;
    ProcessData->HandleTable[i].Value       = Value;
    AdjustHandleCounts(&ProcessData->HandleTable[i], +1);
    *Handle = Value;

    // RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    return STATUS_SUCCESS;
}

NTSTATUS
ConSrvRemoveObject(IN PCONSOLE_PROCESS_DATA ProcessData,
                   IN HANDLE Handle)
{
    PCONSOLE_IO_HANDLE Entry;

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    ASSERT(ProcessData->HandleTable);
    // ASSERT( (ProcessData->HandleTable == NULL && ProcessData->HandleTableSize == 0) ||
    //         (ProcessData->HandleTable != NULL && ProcessData->HandleTableSize != 0) );

    Entry = ConSrvFindHandle(ProcessData, Handle);
    if (Entry == NULL)
    {
        RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
        return STATUS_INVALID_HANDLE;
    }

    ASSERT(ProcessData->ConsoleHandle);
    ConSrvCloseHandle(ProcessData, Entry);

    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
    return STATUS_SUCCESS;
}

/*
 * The object behind Handle, only if it still belongs to Console, which the
 * caller holds locked: objects are destroyed only with their console locked,
 * so no reference is taken. For a caller that released the console lock for
 * a while, during which the process may have changed consoles and reused the
 * handle value.
 */
NTSTATUS
ConSrvGetObjectOfLockedConsole(IN PCONSOLE_PROCESS_DATA ProcessData,
                               IN HANDLE Handle,
                               IN PCONSOLE Console,
                               OUT PCONSOLE_IO_OBJECT* Object,
                               IN ULONG Access,
                               IN CONSOLE_IO_OBJECT_TYPE Type)
{
    NTSTATUS Status = STATUS_INVALID_HANDLE;
    PCONSOLE_IO_HANDLE HandleEntry;

    *Object = NULL;

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);
    HandleEntry = ConSrvFindHandle(ProcessData, Handle);
    if (HandleEntry != NULL)
    {
        if (HandleEntry->Object->Console == Console &&
            (HandleEntry->Access & Access) != 0 &&
            (Type == 0 || (HandleEntry->Object->Type & Type) != 0))
        {
            *Object = HandleEntry->Object;
            Status = STATUS_SUCCESS;
        }
    }
    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    return Status;
}

NTSTATUS
ConSrvGetObject(IN PCONSOLE_PROCESS_DATA ProcessData,
                IN HANDLE Handle,
                OUT PCONSOLE_IO_OBJECT* Object,
                OUT PVOID* Entry OPTIONAL,
                IN ULONG Access,
                IN BOOLEAN LockConsole,
                IN CONSOLE_IO_OBJECT_TYPE Type)
{
    // NTSTATUS Status;
    PCONSOLE_IO_HANDLE HandleEntry = NULL;
    PCONSOLE_IO_OBJECT ObjectEntry = NULL;
    // PCONSRV_CONSOLE ObjectConsole;

    ASSERT(Object);
    if (Entry) *Entry = NULL;

    DPRINT("ConSrvGetObject -- Object: 0x%x, Handle: 0x%x\n", Object, Handle);

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    HandleEntry = ConSrvFindHandle(ProcessData, Handle);
    if (HandleEntry != NULL)
        ObjectEntry = HandleEntry->Object;

    if ( HandleEntry == NULL ||
         ObjectEntry == NULL ||
         (HandleEntry->Access & Access) == 0 ||
         /*(Type != 0 && ObjectEntry->Type != Type)*/
         (Type != 0 && (ObjectEntry->Type & Type) == 0) )
    {
        DPRINT("ConSrvGetObject -- Invalid handle 0x%x of type %lu with access %lu ; retrieved object 0x%x (handle 0x%x) of type %lu with access %lu\n",
               Handle, Type, Access, ObjectEntry, HandleEntry, (ObjectEntry ? ObjectEntry->Type : 0), (HandleEntry ? HandleEntry->Access : 0));

        RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
        return STATUS_INVALID_HANDLE;
    }

    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    // Status = ConSrvGetConsole(ProcessData, &ObjectConsole, LockConsole);
    // if (NT_SUCCESS(Status))
    if (ConDrvValidateConsoleUnsafe(ObjectEntry->Console, CONSOLE_RUNNING, LockConsole))
    {
        _InterlockedIncrement(&ObjectEntry->Console->ReferenceCount);

        /* Return the objects to the caller */
        *Object = ObjectEntry;
        if (Entry) *Entry = HandleEntry;

        // RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
        return STATUS_SUCCESS;
    }
    else
    {
        // RtlLeaveCriticalSection(&ProcessData->HandleTableLock);
        return STATUS_INVALID_HANDLE;
    }
}

VOID
ConSrvReleaseObject(IN PCONSOLE_IO_OBJECT Object,
                    IN BOOLEAN IsConsoleLocked)
{
    PCONSRV_CONSOLE ObjectConsole = (PCONSRV_CONSOLE)Object->Console;
    ConSrvReleaseConsole(ObjectConsole, IsConsoleLocked);
}


/* PUBLIC SERVER APIS *********************************************************/

/* API_NUMBER: ConsolepOpenConsole */
CON_API(SrvOpenConsole,
        CONSOLE_OPENCONSOLE, OpenConsoleRequest)
{
    /*
     * This API opens a handle to either the input buffer or to
     * a screen-buffer of the console of the current process.
     */

    NTSTATUS Status;
    DWORD DesiredAccess = OpenConsoleRequest->DesiredAccess;
    DWORD ShareMode = OpenConsoleRequest->ShareMode;
    PCONSOLE_IO_OBJECT Object;

    OpenConsoleRequest->Handle = INVALID_HANDLE_VALUE;

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    /*
     * Open a handle to either the active screen buffer or the input buffer.
     */
    if (OpenConsoleRequest->HandleType == HANDLE_OUTPUT)
    {
        Object = &Console->ActiveBuffer->Header;
    }
    else // HANDLE_INPUT
    {
        Object = &Console->InputBuffer.Header;
    }

    /* The host of a pseudoconsole shows the active screen buffer to the terminal, also one that is not shared */
    if ((((DesiredAccess & GENERIC_READ)  && Object->ExclusiveRead  != 0) ||
         ((DesiredAccess & GENERIC_WRITE) && Object->ExclusiveWrite != 0) ||
         (!(ShareMode & FILE_SHARE_READ)  && Object->AccessRead     != 0) ||
         (!(ShareMode & FILE_SHARE_WRITE) && Object->AccessWrite    != 0)) &&
        (OpenConsoleRequest->HandleType != HANDLE_OUTPUT ||
         !ConSrvIsPseudoConsoleHost(Console, ProcessData)))
    {
        DPRINT1("Sharing violation\n");
        Status = STATUS_SHARING_VIOLATION;
    }
    else
    {
        Status = ConSrvInsertObject(ProcessData,
                                    &OpenConsoleRequest->Handle,
                                    Object,
                                    DesiredAccess,
                                    OpenConsoleRequest->InheritHandle,
                                    ShareMode);
    }

    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    return Status;
}

/* API_NUMBER: ConsolepDuplicateHandle */
CON_API(SrvDuplicateHandle,
        CONSOLE_DUPLICATEHANDLE, DuplicateHandleRequest)
{
    NTSTATUS Status;
    HANDLE SourceHandle = DuplicateHandleRequest->SourceHandle;
    PCONSOLE_IO_HANDLE Entry;
    DWORD DesiredAccess;

    DuplicateHandleRequest->TargetHandle = INVALID_HANDLE_VALUE;

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    // ASSERT( (ProcessData->HandleTable == NULL && ProcessData->HandleTableSize == 0) ||
    //         (ProcessData->HandleTable != NULL && ProcessData->HandleTableSize != 0) );

    Entry = ConSrvFindHandle(ProcessData, SourceHandle);
    if (Entry == NULL)
    {
        DPRINT1("Couldn't duplicate invalid handle 0x%p\n", SourceHandle);
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    if (DuplicateHandleRequest->Options & DUPLICATE_SAME_ACCESS)
    {
        DesiredAccess = Entry->Access;
    }
    else
    {
        DesiredAccess = DuplicateHandleRequest->DesiredAccess;
        /* Make sure the source handle has all the desired flags */
        if ((Entry->Access & DesiredAccess) == 0)
        {
            DPRINT1("Handle 0x%p only has access %X; requested %X\n",
                    SourceHandle, Entry->Access, DesiredAccess);
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }
    }

    /* Insert the new handle inside the process handles table */
    Status = ConSrvInsertObject(ProcessData,
                                &DuplicateHandleRequest->TargetHandle,
                                Entry->Object,
                                DesiredAccess,
                                DuplicateHandleRequest->InheritHandle,
                                Entry->ShareMode);
    if (NT_SUCCESS(Status) &&
        (DuplicateHandleRequest->Options & DUPLICATE_CLOSE_SOURCE))
    {
        /* Close the original handle if needed; the insertion may have moved the table */
        Entry = ConSrvFindHandle(ProcessData, SourceHandle);
        if (Entry != NULL)
            ConSrvCloseHandle(ProcessData, Entry);
    }

Quit:
    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    return Status;
}

/* API_NUMBER: ConsolepGetHandleInformation */
CON_API(SrvGetHandleInformation,
        CONSOLE_GETHANDLEINFO, GetHandleInfoRequest)
{
    NTSTATUS Status;
    HANDLE Handle = GetHandleInfoRequest->Handle;
    PCONSOLE_IO_HANDLE Entry;

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    ASSERT(ProcessData->HandleTable);
    // ASSERT( (ProcessData->HandleTable == NULL && ProcessData->HandleTableSize == 0) ||
    //         (ProcessData->HandleTable != NULL && ProcessData->HandleTableSize != 0) );

    Entry = ConSrvFindHandle(ProcessData, Handle);
    if (Entry == NULL)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    /*
     * Retrieve the handle information flags. The console server
     * doesn't support HANDLE_FLAG_PROTECT_FROM_CLOSE.
     */
    GetHandleInfoRequest->Flags = 0;
    if (Entry->Inheritable) GetHandleInfoRequest->Flags |= HANDLE_FLAG_INHERIT;

    Status = STATUS_SUCCESS;

Quit:
    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    return Status;
}

/* API_NUMBER: ConsolepSetHandleInformation */
CON_API(SrvSetHandleInformation,
        CONSOLE_SETHANDLEINFO, SetHandleInfoRequest)
{
    NTSTATUS Status;
    HANDLE Handle = SetHandleInfoRequest->Handle;
    PCONSOLE_IO_HANDLE Entry;

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    ASSERT(ProcessData->HandleTable);
    // ASSERT( (ProcessData->HandleTable == NULL && ProcessData->HandleTableSize == 0) ||
    //         (ProcessData->HandleTable != NULL && ProcessData->HandleTableSize != 0) );

    Entry = ConSrvFindHandle(ProcessData, Handle);
    if (Entry == NULL)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Quit;
    }

    /*
     * Modify the handle information flags. The console server
     * doesn't support HANDLE_FLAG_PROTECT_FROM_CLOSE.
     */
    if (SetHandleInfoRequest->Mask & HANDLE_FLAG_INHERIT)
    {
        Entry->Inheritable = ((SetHandleInfoRequest->Flags & HANDLE_FLAG_INHERIT) != 0);
    }

    Status = STATUS_SUCCESS;

Quit:
    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    return Status;
}

/* API_NUMBER: ConsolepCloseHandle */
CON_API(SrvCloseHandle,
        CONSOLE_CLOSEHANDLE, CloseHandleRequest)
{
    return ConSrvRemoveObject(ProcessData, CloseHandleRequest->Handle);
}

/* API_NUMBER: ConsolepVerifyIoHandle */
CON_API(SrvVerifyConsoleIoHandle,
        CONSOLE_VERIFYHANDLE, VerifyHandleRequest)
{
    HANDLE IoHandle = VerifyHandleRequest->Handle;

    VerifyHandleRequest->IsValid = FALSE;

    RtlEnterCriticalSection(&ProcessData->HandleTableLock);

    // ASSERT( (ProcessData->HandleTable == NULL && ProcessData->HandleTableSize == 0) ||
    //         (ProcessData->HandleTable != NULL && ProcessData->HandleTableSize != 0) );

    if (ConSrvFindHandle(ProcessData, IoHandle) == NULL)
    {
        DPRINT("SrvVerifyConsoleIoHandle failed\n");
    }
    else
    {
        VerifyHandleRequest->IsValid = TRUE;
    }

    RtlLeaveCriticalSection(&ProcessData->HandleTableLock);

    return STATUS_SUCCESS;
}

/* EOF */
