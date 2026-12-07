/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Helper functions for the FpuStateSwitch test
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <asm.inc>

.code

//
// VOID
// __cdecl
// FpuSwitchRound(
//    _Inout_ PFPU_AREAS Areas,          // Load at +0, Result at +512, Saved at +1024
//    _In_ ULONG Count,
//    _In_ VOID (NTAPI *Switch)(PVOID),
//    _In_ PVOID Context);
//
// Saves the caller's state, loads Areas->Load, calls Switch(Context) Count
// times, stores what the processor holds then into Areas->Result and puts the
// caller's state back.
//
PUBLIC _FpuSwitchRound
.PROC _FpuSwitchRound
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi

    mov ebx, [ebp + 8]
    mov esi, [ebp + 12]
    mov edi, [ebp + 16]

    fxsave [ebx + 1024]
    fxrstor [ebx]

FpuSwitchRoundLoop:
    test esi, esi
    jz FpuSwitchRoundDone
    push dword ptr [ebp + 20]
    call edi
    dec esi
    jmp FpuSwitchRoundLoop

FpuSwitchRoundDone:
    fxsave [ebx + 512]
    fxrstor [ebx + 1024]

    pop edi
    pop esi
    pop ebx
    pop ebp
    ret
.ENDP

//
// VOID
// __cdecl
// FpuSaveState(
//    _Out_ PXSAVE_FORMAT Area);
//
PUBLIC _FpuSaveState
.PROC _FpuSaveState
    mov eax, [esp + 4]
    fxsave [eax]
    ret
.ENDP

END
