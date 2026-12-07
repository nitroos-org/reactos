/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Helper functions for the FpuStateSwitch test
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <asm.inc>

.code64

//
// VOID
// FpuSwitchRound(
//    _Inout_ PFPU_AREAS Areas,          // Load at +0, Result at +512, Saved at +1024
//    _In_ ULONG Count,
//    _In_ VOID (NTAPI *Switch)(PVOID),
//    _In_ PVOID Context);
//
// Saves the caller's state, loads Areas->Load, calls Switch(Context) Count
// times, stores what the processor holds then into Areas->Result and puts the
// caller's state back. Nothing between the load and the store touches the
// x87 registers, MXCSR or XMM6-15 (Switch keeps the non-volatile ones).
//
PUBLIC FpuSwitchRound
.PROC FpuSwitchRound
    push rbx
    .PUSHREG rbx
    push rsi
    .PUSHREG rsi
    push rdi
    .PUSHREG rdi
    push r12
    .PUSHREG r12
    sub rsp, 40
    .ALLOCSTACK 40
    .ENDPROLOG

    mov rbx, rcx
    mov esi, edx
    mov rdi, r8
    mov r12, r9

    fxsave [rbx + 1024]
    fxrstor [rbx]

FpuSwitchRoundLoop:
    test esi, esi
    jz FpuSwitchRoundDone
    mov rcx, r12
    call rdi
    dec esi
    jmp FpuSwitchRoundLoop

FpuSwitchRoundDone:
    fxsave [rbx + 512]
    fxrstor [rbx + 1024]

    add rsp, 40
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
.ENDP

//
// VOID
// FpuSaveState(
//    _Out_ PXSAVE_FORMAT Area);
//
PUBLIC FpuSaveState
FpuSaveState:
    fxsave [rcx]
    ret

END
