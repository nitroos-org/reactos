/*
 * FILE:            ntoskrnl/ke/amd64/trap.S
 * COPYRIGHT:       See COPYING in the top level directory
 * PURPOSE:         System Traps, Entrypoints and Exitpoints
 * PROGRAMMER:      Timo Kreuzer (timo.kreuzer@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <asm.inc>
#include <ksamd64.inc>
#include <trapamd64.inc>

EXTERN KiDispatchException:PROC
EXTERN KeBugCheckWithTf:PROC
EXTERN MmAccessFault:PROC
EXTERN KiSystemServiceIrqlFault:PROC
EXTERN KiSystemFatalException:PROC
EXTERN KiNpxNotAvailableFaultHandler:PROC
EXTERN KiGeneralProtectionFaultHandler:PROC
EXTERN KiCheckSListFault:PROC
EXTERN KiXmmExceptionHandler:PROC
EXTERN KiFloatingErrorHandler:PROC
EXTERN KiRaiseSecurityCheckFailureKernel:PROC
EXTERN KiDeliverApc:PROC
EXTERN KiDpcInterruptHandler:PROC
EXTERN KiIpiServiceRoutine:PROC
EXTERN PsConvertToGuiThread:PROC
EXTERN MmCreateKernelStack:PROC
EXTERN MmDeleteKernelStack:PROC
EXTERN KdSetOwedBreakpoints:PROC
EXTERN KeAcquireSpinLockAtDpcLevel:PROC
EXTERN KeReleaseSpinLockFromDpcLevel:PROC
EXTERN KiIsUnexpectedInterruptInService:PROC


/* Helper Macros *************************************************************/

MACRO(DispatchExceptionEx, Status, Flags, FirstChance, Number, P1, P2, P3)
    mov eax, Status
    mov r8d, Flags
    mov edx, Number
    mov r9, P1
    mov r10, P2
    mov r11, P3
    mov ecx, FirstChance
    call InternalDispatchException
ENDM

MACRO(DispatchException, Status, Number, P1, P2, P3)
    DispatchExceptionEx Status, 0, 1, Number, P1, P2, P3
ENDM

MACRO(Fatal, BugcheckCode)
    /* Bugcheck */
    mov ecx, BugcheckCode
    mov rdx, rbp
    call KiSystemFatalException
ENDM

/* Enable interrupts if the interrupted code ran with interrupts enabled */
MACRO(EnableInterruptsIfEnabledBefore)
    LOCAL InterruptsStayDisabled
    test dword ptr [rbp + KTRAP_FRAME_EFlags], EFLAGS_IF_MASK
    jz InterruptsStayDisabled
    sti
InterruptsStayDisabled:
ENDM


/* FUNCTIONS *****************************************************************/

.code64

ALIGN 8

MACRO(UnexpectedVectorStub, Vector)
    /* This nop is to make the relative jmp address 4 bytes aligned and to
       make the whole code 8 bytes long */
    nop
    /* This is a push instruction with 8bit operand. Since the instruction
       sign extends the value to 32 bits, we need to offset it */
PUBLIC KxUnexpectedInterrupt&Vector
KxUnexpectedInterrupt&Vector:
    push (Vector - 128)
    jmp KiUnexpectedInterrupt
ENDM

PUBLIC KiUnexpectedRange
KiUnexpectedRange:
Vector = 0
REPEAT 256
    UnexpectedVectorStub %Vector
    Vector = Vector+1
ENDR
PUBLIC KiUnexpectedRangeEnd
KiUnexpectedRangeEnd:

PUBLIC KiInterruptDispatchTemplate
KiInterruptDispatchTemplate:
    /* This instruction pushes the return address on the stack, which is the
       address of the interrupt object's DispatchCode member, then jumps
       to the address stored in the interrupt object's DispatchAddress member */
    call qword ptr KiInterruptDispatchTemplate[rip - KINTERRUPT_DispatchCode + KINTERRUPT_DispatchAddress]


// rbp = TrapFrame, eax = ExceptionCode, r8d = ExceptionFlags, edx = NumParams, r9,r10,r11 = params,
// cl = FirstChance
FUNC InternalDispatchException

    /* Allocate stack space for EXCEPTION_RECORD and KEXCEPTION_FRAME */
    sub rsp, EXCEPTION_RECORD_LENGTH + KEXCEPTION_FRAME_LENGTH
    .allocstack (EXCEPTION_RECORD_LENGTH + KEXCEPTION_FRAME_LENGTH)

    /* The nonvolatile registers of the interrupted code go into the KEXCEPTION_FRAME here, in the prolog, and the
       unwind data says so: a context request (a special kernel APC) that reaches the thread before KiDispatchException
       holds them off finds the registers by unwinding the stack, so it reads and writes them in this frame, where
       the dispatch takes the context from. Saved later in the body, a write landed in a register save of a function
       in between and was lost to the context the exception is dispatched with. */
    mov [rsp + KEXCEPTION_FRAME_Rbx], rbx
    .savereg rbx, KEXCEPTION_FRAME_Rbx
    mov [rsp + KEXCEPTION_FRAME_Rdi], rdi
    .savereg rdi, KEXCEPTION_FRAME_Rdi
    mov [rsp + KEXCEPTION_FRAME_Rsi], rsi
    .savereg rsi, KEXCEPTION_FRAME_Rsi
    mov [rsp + KEXCEPTION_FRAME_R12], r12
    .savereg r12, KEXCEPTION_FRAME_R12
    mov [rsp + KEXCEPTION_FRAME_R13], r13
    .savereg r13, KEXCEPTION_FRAME_R13
    mov [rsp + KEXCEPTION_FRAME_R14], r14
    .savereg r14, KEXCEPTION_FRAME_R14
    mov [rsp + KEXCEPTION_FRAME_R15], r15
    .savereg r15, KEXCEPTION_FRAME_R15
    movdqa [rsp + KEXCEPTION_FRAME_Xmm6], xmm6
    .savexmm128 xmm6, KEXCEPTION_FRAME_Xmm6
    movdqa [rsp + KEXCEPTION_FRAME_Xmm7], xmm7
    .savexmm128 xmm7, KEXCEPTION_FRAME_Xmm7
    movdqa [rsp + KEXCEPTION_FRAME_Xmm8], xmm8
    .savexmm128 xmm8, KEXCEPTION_FRAME_Xmm8
    movdqa [rsp + KEXCEPTION_FRAME_Xmm9], xmm9
    .savexmm128 xmm9, KEXCEPTION_FRAME_Xmm9
    movdqa [rsp + KEXCEPTION_FRAME_Xmm10], xmm10
    .savexmm128 xmm10, KEXCEPTION_FRAME_Xmm10
    movdqa [rsp + KEXCEPTION_FRAME_Xmm11], xmm11
    .savexmm128 xmm11, KEXCEPTION_FRAME_Xmm11
    movdqa [rsp + KEXCEPTION_FRAME_Xmm12], xmm12
    .savexmm128 xmm12, KEXCEPTION_FRAME_Xmm12
    movdqa [rsp + KEXCEPTION_FRAME_Xmm13], xmm13
    .savexmm128 xmm13, KEXCEPTION_FRAME_Xmm13
    movdqa [rsp + KEXCEPTION_FRAME_Xmm14], xmm14
    .savexmm128 xmm14, KEXCEPTION_FRAME_Xmm14
    movdqa [rsp + KEXCEPTION_FRAME_Xmm15], xmm15
    .savexmm128 xmm15, KEXCEPTION_FRAME_Xmm15
    .endprolog

    /* Save FirstChance before rcx is reused */
    mov byte ptr [rsp + KEXCEPTION_FRAME_P5], cl

    /* Set up EXCEPTION_RECORD */
    lea rcx, [rsp + KEXCEPTION_FRAME_LENGTH]
    mov [rcx + EXCEPTION_RECORD_ExceptionCode], eax
    mov [rcx + EXCEPTION_RECORD_ExceptionFlags], r8d
    xor rax, rax
    mov [rcx + EXCEPTION_RECORD_ExceptionRecord], rax

    /* Zero the padding and the unused parameters, the record goes to user mode debuggers */
    mov dword ptr [rcx + EXCEPTION_RECORD_NumberParameters + 4], eax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(18)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(20)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(28)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(30)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(38)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(40)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(48)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(50)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(58)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(60)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(68)], rax
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(70)], rax

    mov rax, [rbp + KTRAP_FRAME_Rip]

    /* The exception address of an int3 is the int3 itself, one before the
       address the CPU pushed (as on i386 and Windows). It is set here, once:
       a record that user mode raises again for the second chance carries the
       address it was given. Debug services keep the address after the int3. */
    cmp dword ptr [rcx + EXCEPTION_RECORD_ExceptionCode], STATUS_BREAKPOINT
    je InternalDispatchExceptionIsInt3
    cmp dword ptr [rcx + EXCEPTION_RECORD_ExceptionCode], KI_EXCEPTION_WX86_BREAKPOINT
    jne InternalDispatchExceptionAddressSet
InternalDispatchExceptionIsInt3:
    test edx, edx
    jz InternalDispatchExceptionAddressSet
    cmp r9, BREAKPOINT_BREAK
    jne InternalDispatchExceptionAddressSet
    dec rax
InternalDispatchExceptionAddressSet:
    mov [rcx + EXCEPTION_RECORD_ExceptionAddress], rax
    mov [rcx + EXCEPTION_RECORD_NumberParameters], edx
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(00)], r9
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(08)], r10
    mov [rcx + EXCEPTION_RECORD_ExceptionInformation + HEX(10)], r11

    /* Set up the rest of the KEXCEPTION_FRAME (the nonvolatile registers are in it from the prolog) */
    mov rax, [rbp + KTRAP_FRAME_Rbp]
    mov [rsp + KEXCEPTION_FRAME_Rbp], rax
    mov qword ptr [rsp + KEXCEPTION_FRAME_Return], 0

    /* Call KiDispatchException */
    // rcx already points to ExceptionRecord
    mov rdx, rsp                                // ExceptionFrame
    mov r8, rbp                                 // TrapFrame
    mov r9b, [r8 + KTRAP_FRAME_PreviousMode]    // PreviousMode
    call KiDispatchException

    /* Restore registers. The unwind data places all nonvolatile registers of the interrupted code in this frame, so
       a context request (a special kernel APC) that ran in KiDispatchException, a debugger's while the thread waited
       for it, wrote them here: load all of them, RBX, RDI and RSI included. No interrupt from here to the return of
       the trap (every caller goes on to ExitTrap, which disables them for the return anyway): a request delivered
       after a register below is loaded would write this frame, which is not read again, and that register would
       miss the write that the others took */
    cli
    mov rbx, [rsp + KEXCEPTION_FRAME_Rbx]
    mov rdi, [rsp + KEXCEPTION_FRAME_Rdi]
    mov rsi, [rsp + KEXCEPTION_FRAME_Rsi]
    mov r12, [rsp + KEXCEPTION_FRAME_R12]
    mov r13, [rsp + KEXCEPTION_FRAME_R13]
    mov r14, [rsp + KEXCEPTION_FRAME_R14]
    mov r15, [rsp + KEXCEPTION_FRAME_R15]
    movdqa xmm6, [rsp + KEXCEPTION_FRAME_Xmm6]
    movdqa xmm7, [rsp + KEXCEPTION_FRAME_Xmm7]
    movdqa xmm8, [rsp + KEXCEPTION_FRAME_Xmm8]
    movdqa xmm9, [rsp + KEXCEPTION_FRAME_Xmm9]
    movdqa xmm10, [rsp + KEXCEPTION_FRAME_Xmm10]
    movdqa xmm11, [rsp + KEXCEPTION_FRAME_Xmm11]
    movdqa xmm12, [rsp + KEXCEPTION_FRAME_Xmm12]
    movdqa xmm13, [rsp + KEXCEPTION_FRAME_Xmm13]
    movdqa xmm14, [rsp + KEXCEPTION_FRAME_Xmm14]
    movdqa xmm15, [rsp + KEXCEPTION_FRAME_Xmm15]

    add rsp, EXCEPTION_RECORD_LENGTH + KEXCEPTION_FRAME_LENGTH
    ret
ENDFUNC


/* CPU EXCEPTION HANDLERS ****************************************************/

PUBLIC KiDivideErrorFault
FUNC KiDivideErrorFault
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Enable interrupts if the interrupted code had them enabled */
    EnableInterruptsIfEnabledBefore

    /* Dispatch the exception */
    DispatchException STATUS_INTEGER_DIVIDE_BY_ZERO, 0, 0, 0, 0

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiDebugTrapOrFault
FUNC KiDebugTrapOrFault
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Check if the frame was from kernelmode */
    test word ptr [rbp + KTRAP_FRAME_SegCs], 3
    jz KiDebugTrapOrFaultKMode

    /* Enable interrupts for user-mode */
    sti

KiDebugTrapOrFaultKMode:
    /* Single stepping ends with the step, as on Windows and i386 (KiTrap01Handler): the
       exception reports EFLAGS without TF and a debugger that wants another step sets it again */
    and dword ptr [rbp + KTRAP_FRAME_EFlags], NOT EFLAGS_TF_MASK

    /* A step in 32-bit code is reported to a debugger as STATUS_WX86_SINGLE_STEP */
    cmp word ptr [rbp + KTRAP_FRAME_SegCs], (KGDT64_R3_CMCODE or RPL_MASK)
    je KiDebugTrapOrFaultWx86

    /* Dispatch the exception */
    DispatchException STATUS_SINGLE_STEP, 0, 0, 0, 0

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)

KiDebugTrapOrFaultWx86:
    DispatchException KI_EXCEPTION_WX86_SINGLE_STEP, 0, 0, 0, 0

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC

EXTERN KiNmiInterruptHandler:PROC

FUNC KiNmiInterruptWithEf
    /* Generate a KEXCEPTION_FRAME on the stack */
    GENERATE_EXCEPTION_FRAME

    /* Call the C handler */
    lea rcx, [rsp + KEXCEPTION_FRAME_LENGTH]
    lea rdx, [rsp]
    call KiNmiInterruptHandler

    /* Restore the registers from the KEXCEPTION_FRAME */
    RESTORE_EXCEPTION_STATE

    /* Return */
    ret
ENDFUNC

PUBLIC KiNmiInterrupt
FUNC KiNmiInterrupt
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    call KiNmiInterruptWithEf

    /* Return */
    ExitTrap TF_SAVE_ALL
ENDFUNC


PUBLIC KiBreakpointTrap
FUNC KiBreakpointTrap
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Check if the frame was from kernelmode */
    test word ptr [rbp + KTRAP_FRAME_SegCs], 3
    jz KiBreakpointTrapKMode

    /* Enable interrupts for user-mode */
    sti

KiBreakpointTrapKMode:
    /* An int3 in 32-bit code is reported to a debugger as STATUS_WX86_BREAKPOINT */
    cmp word ptr [rbp + KTRAP_FRAME_SegCs], (KGDT64_R3_CMCODE or RPL_MASK)
    je KiBreakpointTrapWx86

    /* Dispatch the exception. Like Windows x64, int3 has one parameter */
    DispatchException STATUS_BREAKPOINT, 1, BREAKPOINT_BREAK, 0, 0

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)

KiBreakpointTrapWx86:
    DispatchException KI_EXCEPTION_WX86_BREAKPOINT, 1, BREAKPOINT_BREAK, 0, 0

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiOverflowTrap
FUNC KiOverflowTrap
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Enable interrupts if the interrupted code had them enabled */
    EnableInterruptsIfEnabledBefore

    /* Dispatch the exception */
    DispatchException STATUS_INTEGER_OVERFLOW, 3, 0, 0, 0

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiBoundFault
FUNC KiBoundFault
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Check if the frame was from kernelmode */
    test word ptr [rbp + KTRAP_FRAME_SegCs], 3
    jnz KiBoundFaultUserMode

    /* Bugcheck */
    Fatal EXCEPTION_BOUND_CHECK

KiBoundFaultUserMode:
    /* Enable interrupts for user-mode */
    sti

    /* Dispatch the exception */
    DispatchException STATUS_ARRAY_BOUNDS_EXCEEDED, 0, 0, 0, 0

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiInvalidOpcodeFault
FUNC KiInvalidOpcodeFault
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Enable interrupts if the interrupted code had them enabled */
    EnableInterruptsIfEnabledBefore

    /* Check if the frame was from kernelmode */
    test word ptr [rbp + KTRAP_FRAME_SegCs], 3
    jz KiInvalidOpcodeKernel

    // FIXME: handle STATUS_INVALID_LOCK_SEQUENCE

KiInvalidOpcodeKernel:
    /* Kernel mode fault */

    /* Dispatch the exception */
    DispatchException STATUS_ILLEGAL_INSTRUCTION, 0, 0, 0, 0

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiNpxNotAvailableFault
FUNC KiNpxNotAvailableFault
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Enable interrupts if the interrupted code had them enabled */
    EnableInterruptsIfEnabledBefore

    /* Call the C handler */
    mov rcx, rbp
    call KiNpxNotAvailableFaultHandler

    /* Check the return status code */
    test eax, eax
    jz KiNpxNotAvailableFaultExit

    /* Dispatch the exception */
    DispatchException eax, 3, 0, 0, 0

KiNpxNotAvailableFaultExit:
    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiDoubleFaultAbort
FUNC KiDoubleFaultAbort

    /* Hack for VBox, which "forgets" to push an error code on the stack! */
    and rsp, HEX(FFFFFFFFFFFFFFF0)

    /* A zero error code is pushed */
    EnterTrap (TF_HAS_ERROR_CODE OR TF_SAVE_ALL)

#if DBG
    /* Let a kernel debugger look at the double fault. A free build has none: the breakpoint would be
       reported as STOP 0x1E (STATUS_BREAKPOINT) instead of the real double fault. */
    int 3
#endif

    /* Bugcheck */
    Fatal 8 // EXCEPTION_DOUBLE_FAULT
    jmp $
ENDFUNC


PUBLIC KiNpxSegmentOverrunAbort
FUNC KiNpxSegmentOverrunAbort
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Bugcheck */
    Fatal EXCEPTION_NPX_OVERRUN

    jmp $
ENDFUNC


PUBLIC KiInvalidTssFault
FUNC KiInvalidTssFault
    /* We have an error code */
    EnterTrap (TF_HAS_ERROR_CODE OR TF_SAVE_ALL)

    /* Bugcheck */
    Fatal EXCEPTION_INVALID_TSS
    jmp $
ENDFUNC


PUBLIC KiSegmentNotPresentFault
FUNC KiSegmentNotPresentFault
    /* We have an error code */
    EnterTrap (TF_HAS_ERROR_CODE OR TF_SAVE_ALL)

    /* Bugcheck */
    Fatal EXCEPTION_SEGMENT_NOT_PRESENT
    jmp $
ENDFUNC


PUBLIC KiStackFault
FUNC KiStackFault
    /* We have an error code */
    EnterTrap (TF_HAS_ERROR_CODE OR TF_SAVE_ALL)

    /* Check if the frame was from user mode */
    test word ptr [rbp + KTRAP_FRAME_SegCs], 3
    jnz KiStackFaultUserMode

    /* Bugcheck */
    Fatal EXCEPTION_STACK_FAULT
    jmp $

KiStackFaultUserMode:
    /* Enable interrupts for user-mode */
    sti

    /* Dispatch an access violation with parameters 3 and 0, which tell
       a stack fault apart from a #GP's (0 and -1) */
    DispatchException STATUS_ACCESS_VIOLATION, 2, 3, 0, 0

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiGeneralProtectionFault
FUNC KiGeneralProtectionFault
    /* We have an error code */
    EnterTrap (TF_HAS_ERROR_CODE OR TF_SAVE_ALL)

    /* Keep the interrupted rbx, rdi and rsi in the trap frame (not used by this trap otherwise): the
       report of an unexplained kernel #GP prints them with the volatile registers */
    mov [rbp + KTRAP_FRAME_Rbx], rbx
    mov [rbp + KTRAP_FRAME_Rdi], rdi
    mov [rbp + KTRAP_FRAME_Rsi], rsi

    /* Enable interrupts if the interrupted code had them enabled */
    EnableInterruptsIfEnabledBefore

    /* Call the C handler */
    mov rcx, rbp
    call KiGeneralProtectionFaultHandler

    /* Check for success */
    test eax, eax
    jge KiGpfExit

    /* Check for access violation */
    cmp eax, STATUS_ACCESS_VIOLATION
    je DispatchAccessViolation

    /* Dispatch privileged instruction fault */
    DispatchException eax, 0, 0, 0, 0
    jmp KiGpfExit

DispatchAccessViolation:

    /* Dispatch access violation */
    DispatchException eax, 2, 0, -1, 0

KiGpfExit:
    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiPageFault
FUNC KiPageFault
    /* We have an error code */
    EnterTrap (TF_HAS_ERROR_CODE OR TF_SAVE_ALL)

    /* Save page fault address */
    mov rdx, cr2
    mov [rbp  + KTRAP_FRAME_FaultAddress], rdx

    /* A fault inside the interlocked S-list pop is a lost race with a concurrent pop that freed the entry,
       not an error: restart the pop without invoking the memory manager */
    mov rcx, rbp
    call KiCheckSListFault
    test al, al
    jnz PageFaultReturn
    mov rdx, [rbp + KTRAP_FRAME_FaultAddress]

    /* If interrupts are off, do not enable them */
    test dword ptr [rbp + KTRAP_FRAME_EFlags], EFLAGS_IF_MASK
    jz IntsDisabled

    /* Enable interrupts for the page fault handler */
    sti

IntsDisabled:

    /* Call page fault handler */
    mov ecx, [rbp + KTRAP_FRAME_ErrorCode] // FaultCode
    // rdx == Address
    mov r8b, [rbp + KTRAP_FRAME_SegCs] // Mode
    and r8b, 1
    mov r9, rbp // TrapInformation
    call MmAccessFault

    /* Check for success */
    test eax, eax
    jl PageFaultError

    /* Check whether the kernel debugger has owed breakpoints to be inserted */
    call KdSetOwedBreakpoints
    /* We succeeded, return */
    jmp PageFaultReturn

PageFaultError:

    /* Set parameter 1 to write/execute flag.
       See https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-exception_record */
    mov r9d, [rbp + KTRAP_FRAME_ErrorCode]
    shr r9d, 1
    and r9d, 9

    /* Set parameter 2 to the faulting address saved on entry. CR2 is not read again: interrupts were enabled
       and MmAccessFault may have waited, so another page fault on this processor (another thread, after a
       context switch) can have changed it. The address of an access violation tells a deliberate fault (the
       JVM safepoint poll page, for instance) from a crash. */
    mov r10, [rbp + KTRAP_FRAME_FaultAddress] // Param2 = faulting address

    cmp eax, STATUS_ACCESS_VIOLATION
    je AccessViolation
    cmp eax, STATUS_GUARD_PAGE_VIOLATION
    je SpecialCode
    cmp eax, STATUS_STACK_OVERFLOW
    je SpecialCode

InPageException:
    /* Dispatch in-page exception */
    mov r11d, eax // Param3 = Status
    mov eax, STATUS_IN_PAGE_ERROR // ExceptionCode
    mov edx, 3    // ParamCount
    xor r8d, r8d  // ExceptionFlags
    mov ecx, 1    // FirstChance
    call InternalDispatchException
    jmp PageFaultReturn

AccessViolation:
    /* Use more proper status code */
    mov eax, KI_EXCEPTION_ACCESS_VIOLATION

SpecialCode:
    /* Setup a normal page fault exception */
    mov edx, 2   // ParamCount
    xor r8d, r8d // ExceptionFlags
    mov ecx, 1   // FirstChance
    call InternalDispatchException

PageFaultReturn:

    /* Disable interrupts for the return */
    cli

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiFloatingErrorFault
FUNC KiFloatingErrorFault
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Enable interrupts if the interrupted code had them enabled */
    EnableInterruptsIfEnabledBefore

    /* Local storage for the data offset, keeps the stack 16 byte aligned */
    sub rsp, 16

    /* Call the C handler: it reads and clears the pending x87 error */
    mov rcx, rbp
    lea rdx, [rsp]
    call KiFloatingErrorHandler

    /* Check for success (nothing to dispatch) */
    test eax, eax
    jge KiFloatingErrorExit

    /* Stack check carries the data offset as second parameter */
    cmp eax, STATUS_FLOAT_STACK_CHECK
    jne KiFloatingErrorOneParam
    DispatchException eax, 2, 0, [rsp], 0
    jmp KiFloatingErrorExit

KiFloatingErrorOneParam:
    DispatchException eax, 1, 0, 0, 0

KiFloatingErrorExit:
    add rsp, 16

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiAlignmentFault
FUNC KiAlignmentFault
    /* We have an error code */
    EnterTrap (TF_HAS_ERROR_CODE OR TF_SAVE_ALL)

    /* Bugcheck */
    Fatal EXCEPTION_ALIGNMENT_CHECK
    jmp $
ENDFUNC


PUBLIC KiMcheckAbort
FUNC KiMcheckAbort
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Bugcheck */
    Fatal HEX(12)
    jmp $
ENDFUNC


PUBLIC KiXmmException
FUNC KiXmmException
    /* Push pseudo error code */
    EnterTrap TF_SAVE_ALL

    /* Enable interrupts if the interrupted code had them enabled */
    EnableInterruptsIfEnabledBefore

    /* Call the C handler */
    mov rcx, rbp
    call KiXmmExceptionHandler

    /* Check for success */
    test eax, eax
    jge KiXmmExit

    /* Dispatch the exception. The second parameter is the 32 bit MXCSR value
       (r10 is moved to itself by the macro, eax holds the status) */
    mov r10d, dword ptr [rbp+KTRAP_FRAME_MxCsr]
    DispatchException eax, 2, 0, r10, 0

KiXmmExit:
    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


/* SOFTWARE INTERRUPT SERVICES ***********************************************/

PUBLIC KiRaiseAssertion
FUNC KiRaiseAssertion
    /* We have an error code */
    EnterTrap (TF_SAVE_ALL)

    /* Decrement RIP to point to the INT2C instruction (2 bytes, not 1 like INT3) */
    sub qword ptr [rbp + KTRAP_FRAME_Rip], 2

    /* Check if the frame was from kernelmode */
    test word ptr [rbp + KTRAP_FRAME_SegCs], 3
    jz KiRaiseAssertionKMode

    /* Enable interrupts for user-mode */
    sti

KiRaiseAssertionKMode:
    /* Dispatch the exception */
    DispatchException STATUS_ASSERTION_FAILURE, 0, 0, 0, 0

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiRaiseSecurityCheckFailure
FUNC KiRaiseSecurityCheckFailure
    /* No error code */
    EnterTrap TF_SAVE_ALL

    /* Decrement RIP to point to the INT29 instruction (2 bytes, not 1 like INT3) */
    sub qword ptr [rbp + KTRAP_FRAME_Rip], 2

    /* Check if the frame was from kernelmode */
    test word ptr [rbp + KTRAP_FRAME_SegCs], 3
    jz KiRaiseSecurityCheckFailureKMode

    /* Enable interrupts for user-mode */
    sti

    /* Dispatch a non-continuable second chance exception, so no handler of the
       process runs; the fast fail code is in rcx */
    DispatchExceptionEx STATUS_STACK_BUFFER_OVERRUN, EXCEPTION_NONCONTINUABLE, 0, 1, [rbp+KTRAP_FRAME_Rcx], 0, 0

    /* Disable interrupts for the return */
    cli

    /* Return; a debugger that continued the fast fail may have terminated the
       process meanwhile: run the pending exit APC instead of executing INT 29h again */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)

KiRaiseSecurityCheckFailureKMode:
    /* Bugcheck the system, this does not return */
    mov rcx, rbp
    call KiRaiseSecurityCheckFailureKernel
    jmp $
ENDFUNC


PUBLIC KiDebugServiceTrap
FUNC KiDebugServiceTrap
   /* No error code */
    EnterTrap TF_SAVE_ALL

    /* Increase Rip to skip the int3 */
    inc qword ptr [rbp + KTRAP_FRAME_Rip]

    /* Check if the frame was from kernelmode */
    test word ptr [rbp + KTRAP_FRAME_SegCs], 3
    jz KiDebugServiceTrapKMode

    /* Enable interrupts for user-mode */
    sti

    /* User mode: like Windows x64, only the service number is a parameter. The
       buffer and length registers stay in the record for the kernel debugger
       (they are not copied to user mode, the parameter count is 1) */
    DispatchException STATUS_BREAKPOINT, 1, [rbp+KTRAP_FRAME_Rax], [rbp+KTRAP_FRAME_Rcx], [rbp+KTRAP_FRAME_Rdx]
    jmp KiDebugServiceExit

KiDebugServiceTrapKMode:
    /* Dispatch the exception (Params = service, buffer, legth) */
    DispatchException STATUS_BREAKPOINT, 3, [rbp+KTRAP_FRAME_Rax], [rbp+KTRAP_FRAME_Rcx], [rbp+KTRAP_FRAME_Rdx]

KiDebugServiceExit:
    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_CHECKUSERAPC)
ENDFUNC


PUBLIC KiApcInterrupt
.PROC KiApcInterrupt
   /* No error code */
    EnterTrap (TF_SAVE_ALL or TF_IRQL)

    /* Raise to APC_LEVEL */
    mov rax, APC_LEVEL
    mov cr8, rax

    /* End the interrupt */
    SendApicEoi

    /* Enable interrupts  */
    sti

    /* Call the worker routine */
    mov cl, [rbp + KTRAP_FRAME_SegCs] // ProcessorMode
    and cl, 1
    mov rdx, 0                        // ExceptionFrame
    mov r8, rbp                       // TrapFrame
    call KiDeliverApc

    /* Disable interrupts */
    cli

    /* Lower IRQL back to PASSIVE */
    mov rax, PASSIVE_LEVEL
    mov cr8, rax

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_IRQL)
.ENDP

/*
 * VOID
 * KiRetireDpcList(
 *     PKPRCB Prcb);
 */
EXTERN KiRetireDpcList:PROC

/*
 * VOID
 * KiRetireDpcListInDpcStack(
 *     PKPRCB Prcb,
 *     PVOID DpcStack);
 */
PUBLIC KiRetireDpcListInDpcStack
.PROC KiRetireDpcListInDpcStack
    push rbp
    .pushreg rbp
    mov rbp, rsp
    .setframe rbp, 0
    .endprolog

    /* Switch to the DpcStack */
    mov rsp, rdx

    /* The stack is 16 byte aligned, allocate 32 bytes home space */
    sub rsp, 32

    /* Call KiRetireDpcList on the given stack */
    call KiRetireDpcList

    /* Restore stack, cleanup and return */
    mov rsp, rbp
    pop rbp
    ret
.ENDP

PUBLIC KiDpcInterrupt
.PROC KiDpcInterrupt
   /* No error code */
    EnterTrap (TF_SAVE_ALL or TF_IRQL)

    /* Call the worker routine */
    call KiDpcInterruptHandler

    /* Return, but don't send an EOI! */
    ExitTrap (TF_SAVE_ALL or TF_IRQL)
.ENDP


PUBLIC KiIpiInterrupt
.PROC KiIpiInterrupt
   /* No error code */
    EnterTrap (TF_SAVE_ALL or TF_IRQL)

    /* Raise to IPI_LEVEL */
    mov rax, IPI_LEVEL
    mov cr8, rax

    /* Serve the requests with interrupts disabled */
    mov rcx, rbp
    xor edx, edx
    call KiIpiServiceRoutine

    /* End the interrupt */
    SendApicEoi

    /* Go back to the previous IRQL */
    movzx eax, byte ptr [rbp + KTRAP_FRAME_PreviousIrql]
    mov cr8, rax

    /* Return */
    ExitTrap (TF_SAVE_ALL or TF_IRQL)
.ENDP


PUBLIC KiUnexpectedInterrupt
FUNC KiUnexpectedInterrupt
    /* The error code is the vector */
    EnterTrap (TF_HAS_ERROR_CODE OR TF_SAVE_ALL)

#if 0
    /* Set bugcheck parameters */
    mov ecx, TRAP_CAUSE_UNKNOWN
    mov rdx, [rbp + KTRAP_FRAME_ErrorCode] // the vector
    mov r8, 0 // The unknown floating-point exception
    mov r9, 0 // The enabled and asserted status bits
    sub rsp, 8
    mov [rbp + KTRAP_FRAME_P5 + 8], rbp // trap frame
    call KeBugCheckWithTf
    jmp $
#endif
    /* A device interrupt without a handler is in service until the EOI, but a
       software INT or an exception is not, and its EOI would end another one */
    mov rcx, rbp
    call KiIsUnexpectedInterruptInService
    test al, al
    jz KiUnexpectedInterruptReturn
    SendApicEoi

KiUnexpectedInterruptReturn:
    /* Return */
    ExitTrap TF_SAVE_ALL
ENDFUNC

PUBLIC KiInterruptDispatch
FUNC KiInterruptDispatch
    /* The error code is a pointer to the interrupt object's code */
    EnterTrap (TF_HAS_ERROR_CODE or TF_SAVE_ALL or TF_IRQL)

    /* Increase interrupt count */
    inc dword ptr gs:[PcInterruptCount];

    /* Save rbx and rsi in the trap frame */
    mov [rbp + KTRAP_FRAME_Rbx], rbx
    mov [rbp + KTRAP_FRAME_Rsi], rsi

    /* Load the address of the dispatch code into rbx */
    mov rbx, [rbp + KTRAP_FRAME_ErrorCode]

    /* Substract offset of the DispatchCode member plus 6 for the call instruction */
    sub rbx, KINTERRUPT_DispatchCode + 6

    /* Save the address of the InterruptListEntry in rsi */
    lea rsi, [rbx + KINTERRUPT_InterruptListEntry]

.DoDispatchInterrupt:
    /* Raise IRQL to SynchronizeIrql */
    movzx rax, byte ptr [rbx + KINTERRUPT_SynchronizeIrql]
    mov cr8, rax

    /* Enable interrupts */
    sti

#ifdef CONFIG_SMP
    /* Acquire interrupt lock */
    mov rcx, [rbx + KINTERRUPT_ActualLock]
    call KeAcquireSpinLockAtDpcLevel
#endif

    /* Call the ISR */
    mov rcx, rbx
    mov rdx, [rbx + KINTERRUPT_ServiceContext]
    call qword ptr [rbx + KINTERRUPT_ServiceRoutine]

#ifdef CONFIG_SMP
    /* Release interrupt lock */
    mov rcx, [rbx + KINTERRUPT_ActualLock]
    call KeReleaseSpinLockFromDpcLevel
#endif

    /* Disable interrupts */
    cli

    /* Check for chained interrupts */
    mov rax, [rbx + KINTERRUPT_InterruptListEntry]
    cmp rax, rsi
    je .Done

    /* Load the next interrupt object into rbx and repeat */
    lea rbx, [rax - KINTERRUPT_InterruptListEntry]
    jmp .DoDispatchInterrupt

.Done:
    /* End the interrupt first, then go back to the old IRQL (interrupts stay
       disabled until iretq). Lowering the TPR below the class of a vector that is
       still in service is legal, but KVM on Intel hosts without virtual-interrupt
       delivery then keeps a stale TPR threshold and the next VM entry fails */
    SendApicEoi
    movzx rax, byte ptr [rbp + KTRAP_FRAME_PreviousIrql]
    mov cr8, rax

    /* Restore rbx and rsi */
    mov rbx, [rbp + KTRAP_FRAME_Rbx]
    mov rsi, [rbp + KTRAP_FRAME_Rsi]

    /* Return */
    ExitTrap TF_SAVE_ALL
ENDFUNC

EXTERN KiSystemCallHandler:PROC

/*! \name KiSystemCallEntry64
 *
 *  \brief This is the entrypoint for syscalls from 64bit user mode
 *
 *  \param rax - The system call number
 *  \param rcx - User mode return address, set by the syscall instruction
 *  \param rdx,r8,r9 - Parameters 2-4 to the service function
 *  \param r10 - Parameter 1 to the service function
 *  \param r11 - RFLAGS saved by the syscall instruction
 *--*/
PUBLIC KiSystemCallEntry64
.PROC KiSystemCallEntry64
    /* The unwind info pretends we have a machine frame */
    .PUSHFRAME
    .ALLOCSTACK (KTRAP_FRAME_LENGTH + MAX_SYSCALL_PARAM_SIZE - MachineFrameLength)
    .SAVEREG rbp, MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rbp
    .ENDPROLOG

    /* Swap gs to kernel, so we can access the PCR */
    swapgs

    /* Save the user mode rsp in the PCR */
    mov gs:[PcUserRsp], rsp

    /* Get the kernel stack from the PCR */
    mov rsp, gs:[PcRspBase]

    /* Allocate a TRAP_FRAME and space for parameters */
    sub rsp, (KTRAP_FRAME_LENGTH + MAX_SYSCALL_PARAM_SIZE)

    /* Save volatile registers and rbp in the trap frame */
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rax], rax
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rip], rcx
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rdx], rdx
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R8], r8
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R9], r9
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rcx], r10
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_EFlags], r11
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rbp], rbp

    /* NtContinue/NtRaiseException can return through KiExceptionExit with a
     * partial context. Every trap slot that path restores or reports must
     * describe user state, including groups omitted from the supplied context. */
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R10], r10
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R11], r11
    movaps [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm0], xmm0
    movaps [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm1], xmm1
    movaps [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm2], xmm2
    movaps [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm3], xmm3
    movaps [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm4], xmm4
    movaps [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm5], xmm5
    mov word ptr [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_SegDs], ds
    mov word ptr [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_SegEs], es
    mov word ptr [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_SegFs], fs
    mov word ptr [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_SegGs], gs
    mov word ptr [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_SegCs], (KGDT64_R3_CODE or RPL_MASK)
    mov word ptr [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_SegSs], (KGDT64_R3_DATA or RPL_MASK)
    mov byte ptr [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_PreviousIrql], PASSIVE_LEVEL

    /* Mark the frame as a system call (CONTEXT_SERVICE_ACTIVE) */
    mov byte ptr [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_ExceptionActive], 1

    /* Store user stack pointer in the trap frame */
    mov rax, gs:[PcUserRsp]
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rsp], rax

    /* Set sane segments */
    mov ax, (KGDT64_R3_DATA or RPL_MASK)
    mov ds, ax
    mov es, ax

    /* Save MCXSR and set kernel value */
    stmxcsr [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_MxCsr]
    ldmxcsr gs:[PcMxCsr]

    /* Save the user hardware breakpoints, load the kernel's */
    lea rdx, [rsp + MAX_SYSCALL_PARAM_SIZE]
    SaveUserDebugRegisters rdx

    /* Get the current thread and the trap frame */
    mov rax, gs:[PcCurrentThread]
    mov rcx, [rax + ThTrapFrame]

    /* Save the old trap frame */
    lea rdx, [rsp + MAX_SYSCALL_PARAM_SIZE]
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_TrapFrame], rcx
    mov [rax + ThTrapFrame], rdx

#if DBG
    /* Check IRQL */
    mov rax, cr8
    test eax, eax
    jz KiSystemCall64Again
    int HEX(2C)
#endif

GLOBAL_LABEL KiSystemCall64Again

    /* Call the C-handler (will enable interrupts) */
    call KiSystemCallHandler

    /* The return value from KiSystemCallHandler is the address of the Nt-function */
    mov rcx, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rcx]
    mov rdx, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rdx]
    mov r8, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R8]
    mov r9, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R9]
    call rax

GLOBAL_LABEL KiSystemServiceExit

    /* A system service returns at PASSIVE_LEVEL; Windows bug checks
       IRQL_GT_ZERO_AT_SYSTEM_SERVICE here in every build */
    mov rcx, cr8
    test ecx, ecx
    jnz KiSystemServiceIrqlError

#if defined(NITRO_THREAD_LOCK_TRACE) && DBG
    /* Diagnostic: a service returns at PASSIVE_LEVEL with no thread lock held */
    sub rsp, 48
    mov [rsp + 40], rax
    call KiSystemServiceExitCheck
    mov rax, [rsp + 40]
    add rsp, 48
#endif

    ASSERT_TRAP_FRAME_INTS_ENABLED rsp + MAX_SYSCALL_PARAM_SIZE

    /* Check for pending user APCs with interrupts disabled, and keep them disabled up to
       sysretq. An APC interrupt taken after the check runs the kernel APCs of the thread in
       kernel mode; one of them can make a user APC pending (the termination of a thread
       does), and the thread would then return to user mode with it pending and, running
       only user code, never get it. KiInitiateUserApc enables interrupts while it delivers
       and returns with them disabled. */
    cli
    mov rcx, gs:[PcCurrentThread]
    cmp byte ptr [rcx + ThApcState + AsUserApcPending], 0
    jz NoUserApcPending

    /* Save missing regs in the trap frame */
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rax], rax
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rbp], rbp
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R9], rbp
    mov rax, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rsp]
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R8], rax
    mov rax, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rip]
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rcx], rax
    mov rax, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_EFlags]
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R11], rax
    xor rax, rax
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rdx], rax
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R10], rax
    pxor xmm0, xmm0
    movdqa [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm0], xmm0
    movdqa [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm1], xmm0
    movdqa [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm2], xmm0
    movdqa [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm3], xmm0
    movdqa [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm4], xmm0
    movdqa [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Xmm5], xmm0

    lea rcx, [rsp + MAX_SYSCALL_PARAM_SIZE]
    call KiInitiateUserApc

NoUserApcPending:
#ifdef BUILD_WOW64_ENABLED
    mov [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rax], rax
    call KiRestoreWow64Gs
    mov rax, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rax]
#endif
    /* Interrupts are disabled since the user APC check (cli kept as the return's own) */
    cli

    /* Restore MCXSR */
    ldmxcsr [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_MxCsr]

    /* Restore old trap frame */
    mov rcx, gs:[PcCurrentThread]
    mov rdx, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_TrapFrame]
    mov [rcx + KTHREAD_TrapFrame], rdx

    /* Load the user hardware breakpoints (rcx and rdx are reloaded or zeroed below) */
    lea rdx, [rsp + MAX_SYSCALL_PARAM_SIZE]
    RestoreUserDebugRegisters rdx, rcx, ecx

    /* Prepare user mode return address (rcx) and eflags (r11) for sysret. A context write can
       put any value into the Rip of the trap frame: make it one sysretq takes (on Intel a
       non-canonical one faults in kernel mode, on the user stack, see MakeUserRipReturnable) */
    mov rcx, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rip]
    MakeUserRipReturnable rcx, r11
    mov r11, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_EFlags]

    /* Load user mode stack (It was copied to the trap frame) */
    mov rsp, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rsp]

    /* r8 points to the user stack */
    mov r8, rsp

    /* r9 matches rbp */
    mov r9, rbp

    /* Swap gs back to user */
    swapgs

    /* Zero out volatiles */
    pxor xmm0, xmm0
    pxor xmm1, xmm1
    pxor xmm2, xmm2
    pxor xmm3, xmm3
    pxor xmm4, xmm4
    pxor xmm5, xmm5
    xor rdx, rdx
    xor r10, r10

    /* return to user mode */
    sysretq

KiSystemServiceIrqlError:
    /* rcx = IRQL; the service number is in the trap frame (rax at entry) */
    mov rdx, rcx
    mov rcx, [rsp + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rax]
    call KiSystemServiceIrqlFault

.ENDP


/*!
 * VOID
 * DECLSPEC_NORETURN
 * KiExceptionExit(
 *     _In_ PKTRAP_FRAME TrapFrame@<rcx>,
 *     _In_ PKEXCEPTION_FRAME ExceptionFrame@<rdx>);
 */
PUBLIC KiExceptionExit
KiExceptionExit:

    /* No interrupt from here to the return (ExitTrap; KiInitiateUserApc enables interrupts itself while it
       delivers user APCs and returns with them disabled): a context request (a special kernel APC) delivered
       after a register below is loaded would write the exception frame, which is not read again, and the write
       would be lost for that register while the others, and the trap frame's, took it */
    cli

    /* Restore registers from exception frame */
    movaps xmm6, [rdx + ExXmm6]
    movaps xmm7, [rdx + ExXmm7]
    movaps xmm8, [rdx + ExXmm8]
    movaps xmm9, [rdx + ExXmm9]
    movaps xmm10, [rdx + ExXmm10]
    movaps xmm11, [rdx + ExXmm11]
    movaps xmm12, [rdx + ExXmm12]
    movaps xmm13, [rdx + ExXmm13]
    movaps xmm14, [rdx + ExXmm14]
    movaps xmm15, [rdx + ExXmm15]
    mov rbx, [rdx + ExRbx]
    mov rdi, [rdx + ExRdi]
    mov rsi, [rdx + ExRsi]
    mov r12, [rdx + ExR12]
    mov r13, [rdx + ExR13]
    mov r14, [rdx + ExR14]
    mov r15, [rdx + ExR15]

    /* Point rsp at the trap frame */
    mov rsp, rcx
    /* Fall through */

/*
 * Internal function. Exits to user-mode with rsp pointing to the trap frame.
 * All non-volatile register context must be set up already.
 * Used by KiInitializeContextThread to set up the init path for a new thread.
 */
PUBLIC KiServiceExit3
.PROC KiServiceExit3
    .PUSHFRAME
    .ALLOCSTACK (KTRAP_FRAME_LENGTH - MachineFrameLength)
    .ENDPROLOG

    /* Return */
    mov rbp, rsp
    ExitTrap (TF_SEGMENTS or TF_CHECKUSERAPC)
.ENDP


PUBLIC KiSystemCallEntry32
KiSystemCallEntry32:
    /*
     * SYSCALL has not switched stacks or GS. No 32-bit argument thunk is
     * installed here: reject the call without touching user memory, taking
     * an exception on the user stack, or falling into KiZwSystemService.
     * Truncate RIP/RSP to compatibility width before the non-REX.W SYSRET.
     */
    mov eax, HEX(0C000001C) /* STATUS_INVALID_SYSTEM_SERVICE */
    mov ecx, ecx
    mov esp, esp
    .byte HEX(0F), HEX(07) /* SYSRET with 32-bit operand size, no REX.W. */


PUBLIC KiZwSystemService
FUNC KiZwSystemService
    push rbp
    .pushreg rbp
    sub rsp, KTRAP_FRAME_LENGTH
    .allocstack KTRAP_FRAME_LENGTH
    mov [rsp + KTRAP_FRAME_Rsi], rsi
    .savereg rsi, KTRAP_FRAME_Rsi
    mov [rsp + KTRAP_FRAME_Rdi], rdi
    .savereg rdi, KTRAP_FRAME_Rdi
    mov rbp, rsp
    .setframe rbp, 0
    .endprolog

    /* Get current thread */
    mov r11, gs:[PcCurrentThread]

    /* Save PreviousMode in the trap frame */
    mov dil, byte ptr [r11 + KTHREAD_PreviousMode]
    mov byte ptr [rbp + KTRAP_FRAME_PreviousMode], dil

    /* Save the old trap frame in TrapFrame.Rdx */
    mov rdi, [r11 + KTHREAD_TrapFrame]
    mov [rbp + KTRAP_FRAME_Rdx], rdi

    /* Set the new trap frame and previous mode */
    mov [r11 + ThTrapFrame], rbp
    mov byte ptr [r11 + KTHREAD_PreviousMode], 0

    /* allocate space for parameters */
    sub rsp, r10
    and rsp, HEX(0fffffffffffffff0)

    /* Save rcx */
    mov [rbp + KTRAP_FRAME_Rcx], rcx

    /* copy parameters to the new location */
    lea rsi, [rbp + KTRAP_FRAME_LENGTH + 16]
    lea rdi, [rsp]
    mov rcx, r10
    shr rcx, 3
    rep movsq

    /* Restore rcx */
    mov rcx, [rbp + KTRAP_FRAME_Rcx]

    /* Call the service function */
    call rax

    /* Restore the old trap frame */
    mov r11, gs:[PcCurrentThread]
    mov rsi, [rbp + KTRAP_FRAME_Rdx]
    mov [r11 + KTHREAD_TrapFrame], rsi

    /* Restore PreviousMode from the trap frame */
    mov dil, byte ptr [rbp + KTRAP_FRAME_PreviousMode]
    mov byte ptr [r11 + KTHREAD_PreviousMode], dil

    /* Restore rdi and rsi */
    mov rsi, [rbp + KTRAP_FRAME_Rsi]
    mov rdi, [rbp + KTRAP_FRAME_Rdi]

    /* Cleanup the stack and return */
    lea rsp, [rbp + KTRAP_FRAME_LENGTH]
    pop rbp
    ret

ENDFUNC

PUBLIC KiConvertToGuiThread
FUNC KiConvertToGuiThread

    sub rsp, 40
    .allocstack 40
    .endprolog

    /* Check if we already have a large stack */
    mov rax, gs:[PcCurrentThread]
    cmp byte ptr [rax + KTHREAD_LargeStack], 0
    jnz AlreadyLargeStack

    // NewStack = (ULONG_PTR)MmCreateKernelStack(TRUE, 0);
    mov cl, 1
    xor rdx, rdx
    call MmCreateKernelStack

    /* Check for failure */
    test rax, rax
    jz KiConvertToGuiThreadFailed

    /* OldStack = KeSwitchKernelStack((PVOID)NewStack, (PVOID)(NewStack - KERNEL_LARGE_STACK_COMMIT )); */
    mov rcx, rax
    mov rdx, rax
    sub rdx, KERNEL_LARGE_STACK_COMMIT
    call KeSwitchKernelStack

    // MmDeleteKernelStack(OldStack, FALSE);
    mov rcx, rax
    xor rdx, rdx
    call MmDeleteKernelStack

AlreadyLargeStack:

    /* Call the worker function */
    call PsConvertToGuiThread

    /* Check for failure */
    test eax, eax
    js KiConvertToGuiThreadFailed

    /* Disable interrupts for return */
    cli

    // Restore register parameters
    mov rcx, [rsp + 48 + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rip]
    mov rdx, [rsp + 48 + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_Rdx]
    mov r8, [rsp + 48 + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R8]
    mov r9, [rsp + 48 + MAX_SYSCALL_PARAM_SIZE + KTRAP_FRAME_R9]

    /* Run KiSystemCallHandler again */
    add rsp, 48
    jmp KiSystemCall64Again

KiConvertToGuiThreadFailed:

    /* Clean up the stack and return failure */
    add rsp, 40
    mov eax, HEX(C0000017) // STATUS_NO_MEMORY
    ret

ENDFUNC

/* Capture the service caller's nonvolatile state before any C prologue.
 * KeContextToTrapFrame replaces only the context groups explicitly supplied.
 * On a probing failure, the normal ABI return preserves the same registers. */
/* The return of NtContinue and NtRaiseException when they fail: the nonvolatile registers are loaded back from the
 * stub's KEXCEPTION_FRAME, where the stub's unwind data places them, so a context request writes them there. For a
 * user mode caller (the return goes on to KiSystemServiceExit, which disables interrupts for the return anyway) no
 * interrupt from the first load on: a request delivered after a register is loaded would write the frame and that
 * register would miss the write that the others took. A kernel mode caller gets its interrupt state back. */
MACRO(KiServiceFailedReturn)
    LOCAL KernelCaller
    mov rcx, gs:[PcCurrentThread]
    cmp byte ptr [rcx + KTHREAD_PreviousMode], 0
    je KernelCaller
    cli
KernelCaller:
    RESTORE_EXCEPTION_STATE
    ret
ENDM

EXTERN KiContinueService:PROC
PUBLIC NtContinue
.PROC NtContinue
    GENERATE_EXCEPTION_FRAME
    mov r8, rsp
    call KiContinueService
    /* It failed (it leaves through KiExceptionExit otherwise) */
    KiServiceFailedReturn
.ENDP

EXTERN KiRaiseExceptionService:PROC
PUBLIC NtRaiseException
.PROC NtRaiseException
    GENERATE_EXCEPTION_FRAME
    mov r9, rsp
    call KiRaiseExceptionService
    /* It failed (it leaves through KiExceptionExit otherwise) */
    KiServiceFailedReturn
.ENDP

/*
 * ULONG_PTR
 * KiSaveFlagsAndDisableInterrupts(VOID);
 *
 * Returns RFLAGS and disables interrupts. Reading RFLAGS takes a pushfq; inline
 * (__readeflags) the pushed value is not in the caller's unwind data, and an
 * interrupt between the pushfq and the pop (interrupts are still enabled there)
 * stops the caller with a stack pointer 8 bytes below what its unwind data
 * describes: a kernel stack walk from that interrupt, such as the context read of
 * NtGetContextThread/NtSetContextThread on that thread, takes the wrong slots for
 * the saved registers and the return address. Here the pushfq is the prolog,
 * described as an 8-byte allocation, and interrupts are off before the pop.
 */
PUBLIC KiSaveFlagsAndDisableInterrupts
.PROC KiSaveFlagsAndDisableInterrupts
    pushfq
    .allocstack 8
    .endprolog
    cli
    pop rax
    ret
.ENDP

EXTERN KiGetTrapContextInternal:PROC

/*
 * VOID
 * KiGetTrapContext(
 *     _Out_ PKTRAP_FRAME TrapFrame,
 *     _In_ PCONTEXT Context);
 */
PUBLIC KiGetTrapContext
.PROC KiGetTrapContext

    /* Generate a KEXCEPTION_FRAME on the stack */
    GENERATE_EXCEPTION_FRAME

    call KiGetTrapContextInternal

    /* Restore the registers from the KEXCEPTION_FRAME */
    RESTORE_EXCEPTION_STATE

    /* Return */
    ret

.ENDP

EXTERN KiSetTrapContextInternal:PROC

/*
 * VOID
 * KiSetTrapContext(
 *     _Out_ PKTRAP_FRAME TrapFrame,
 *     _In_ PCONTEXT Context,
 *     _In_ KPROCESSOR_MODE RequestorMode);
 */
PUBLIC KiSetTrapContext
.PROC KiSetTrapContext

    /* Generate a KEXCEPTION_FRAME on the stack */
    GENERATE_EXCEPTION_FRAME

    call KiSetTrapContextInternal

    /* Restore the registers from the KEXCEPTION_FRAME */
    RESTORE_EXCEPTION_STATE

    /* Return */
    ret

.ENDP


/*
 * VOID
 * KiDeliverApc(
 *     _In_ KPROCESSOR_MODE DeliveryMode,
 *     _In_ PKEXCEPTION_FRAME ExceptionFrame,
 *     _In_ PKTRAP_FRAME TrapFrame);
 *
 */
EXTERN KiDeliverApc:PROC

/*
 * VOID
 * KiInitiateUserApc(
 *     _In_ PKTRAP_FRAME TrapFrame@<rcx>);
 *
 * This function is called to deliver user mode APCs.
 * It clobbers all non-volatile registers, except rax.
 */
PUBLIC KiInitiateUserApc
.PROC KiInitiateUserApc

    /* Generate a KEXCEPTION_FRAME on the stack */
    GENERATE_EXCEPTION_FRAME

    /* Raise IRQL to APC_LEVEL */
    mov rax, APC_LEVEL
    mov cr8, rax

    /* Get the current thread */
    mov rbp, gs:[PcCurrentThread]

    /* Save the trap frame in rsi */
    mov rsi, rcx

    /* Enable interrupts */
    sti

    /* Call the C function */
    mov ecx, 1
    mov rdx, rsp
    mov r8, rsi
    call KiDeliverApc

    /* Disable interrupts again */
    cli

    /* Go back to PASSIVE_LEVEL */
    mov rax, PASSIVE_LEVEL
    mov cr8, rax

    /* Restore the registers from the KEXCEPTION_FRAME */
    RESTORE_EXCEPTION_STATE

    /* Return */
    ret

.ENDP


PUBLIC KiInitializeSegments
KiInitializeSegments:
    mov ax, KGDT64_R3_DATA or RPL_MASK
    mov gs, ax
    swapgs
    mov gs, ax
    ret

/*!
 * VOID
 * KiSwitchKernelStackHelper(
 *     LONG_PTR StackOffset,
 *     PVOID OldStackBase);
 */
PUBLIC KiSwitchKernelStackHelper
KiSwitchKernelStackHelper:

    /* Pop return address from the current stack */
    pop rax

    /* Switch to new stack */
    lea rsp, [rsp + rcx]

    /* Push return address on the new stack */
    push rax

    /* Return on new stack */
    mov rax, rdx
    ret

EXTERN KiSwitchKernelStack:PROC

PUBLIC KeSwitchKernelStack
FUNC KeSwitchKernelStack

    /* Save rcx and allocate callee home space */
    mov [rsp + P1Home], rcx
    .savereg rcx, P1Home
    sub rsp, 40
    .allocstack 40
    .endprolog

    /* Call the C handler, which returns the old stack in rax */
    call KiSwitchKernelStack

    /* Restore rcx (StackBase) */
    mov rcx, [rsp + 40 + P1Home]

    /* Switch to new stack: RSP += (StackBase - OldStackBase) */
    sub rcx, rax
    add rsp, rcx

    /* Deallocate the home frame */
    add rsp, 40
    ret

ENDFUNC




#ifdef _MSC_VER
#undef lgdt
#undef lidt

//void __lgdt(void *Source);
PUBLIC __lgdt
__lgdt:
    lgdt fword ptr [rcx]
    ret

//void __sgdt(void *Destination);
PUBLIC __sgdt
__sgdt:
    sgdt fword ptr [rcx]
    ret

// void __lldt(unsigned short Value)
PUBLIC __lldt
__lldt:
    lldt cx
    ret

//void __sldt(void *Destination);
PUBLIC __sldt
__sldt:
    sldt word ptr [rcx]
    ret

//void __ltr(unsigned short Source);
PUBLIC __ltr
__ltr:
    ltr cx
    ret

//void __str(unsigned short *Destination);
PUBLIC __str
__str:
    str word ptr [rcx]
    ret

PUBLIC __swapgs
__swapgs:
    swapgs
    ret

#endif

END
