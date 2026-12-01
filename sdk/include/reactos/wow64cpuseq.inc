/*
 * The instruction sequences of wow64cpu (dll/wow64cpu/cpu.S) that a context request of a 32-bit thread
 * completes or restarts instead of refusing (wow64.h, WOW64_CPU_SEQUENCES). wow64cpu runs them; the
 * kernel (ntoskrnl/ps/amd64/wow64seq.S) keeps a copy as data, compares the code at the addresses the
 * process publishes with it, and acts only where they are equal. One source, one assembler: the bytes
 * are the same. Nothing in a sequence may depend on where it is placed (no RIP-relative operand, no
 * jump out of it).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/* The system call entry up to InTransition = 0. Nothing the guest can see changes: no guest register
 * and no flag is written (only stores, MOV and LEA), ESP is kept in R10 from the first instruction on. */
MACRO(WOW64_SEQ_ENTRY)
    mov r10d, esp
    mov r11, gs:[TeTlsSlots + 8]
    mov [r11 + 44], ecx
    mov [r11 + 48], edx
    mov [r11 + 20], eax
    mov [r11 + 24], ebx
    mov [r11 + 28], esi
    mov [r11 + 32], edi
    mov [r11 + 36], ebp
    /* XMM0-XMM5 are volatile in the native ABI and the kernel and native ntdll use them; the rest of the
     * guest's x87/SSE state is not touched (see FpSaved in wow64.h) */
    movups [r11 + 224], xmm0
    movups [r11 + 240], xmm1
    movups [r11 + 256], xmm2
    movups [r11 + 272], xmm3
    movups [r11 + 288], xmm4
    movups [r11 + 304], xmm5
    /* Return to the stub, which pops its own arguments. */
    mov r9d, [r10]
    mov [r11 + 12], r9d
    lea r9d, [r10 + 4]
    mov [r11 + 8], r9d
    mov rsp, [r11]
    pushfq
    pop r9
    mov [r11 + 16], r9d
    /* ContextEaxChanged and FpSaved, then InTransition: the saved context is authoritative */
    mov word ptr [r11 + 56], 0
    mov dword ptr [r11 + 52], 0
ENDM

/* After the service: its result (EAX) is the guest's EAX unless a context write changed Eax meanwhile.
 * InTransition is set first: a request that does not recognize the sequence refuses from there on,
 * as it would anywhere else in the return; before it, a write is seen by the test that follows. */
MACRO(WOW64_SEQ_SERVICE_RESULT)
    mov r11, gs:[TeTlsSlots + 8]
    mov dword ptr [r11 + 52], 1
    cmp byte ptr [r11 + 56], 0
    jne 1f
    mov [r11 + 20], eax
1:
ENDM

/* The common return, with R11 the CPU area: a far jump back to the compatibility-mode code segment, as
 * Windows' wow64cpu does, where the general return below leaves with IRETQ. The data segments are as the
 * gate found them (nothing in the layer or a system call changes DS, ES or FS: a context switch reloads FS,
 * the kernel's entries restore DS and ES). SS is not: the kernel's SYSRET leaves a stack segment whose
 * hidden attributes the processor does not accept for 32-bit code (without this load a thread returning
 * here fails at random), so it is loaded again. Interrupts are held off for the instruction after it.
 * Seen on an AMD EPYC 9254 under KVM. An Intel Core i9-13900HK (performance and efficiency cores, KVM) ran
 * the same thread create/join loop without this load and did not fail, so the load is only needed there
 * for the AMD processors; it is harmless on Intel. */
MACRO(WOW64_SEQ_SERVICE_COMMIT)
    cmp byte ptr [r11 + 57], 0
    jne 2f
    movups xmm0, [r11 + 224]
    movups xmm1, [r11 + 240]
    movups xmm2, [r11 + 256]
    movups xmm3, [r11 + 272]
    movups xmm4, [r11 + 288]
    movups xmm5, [r11 + 304]
    jmp 3f
2:
    fxrstor [r11 + 64]
    mov byte ptr [r11 + 57], 0
3:
    mov rsp, [r11]
    mov r12, gs:[HEX(30)]
    mov r13, r11
    mov r14, rsp
    /* The flags: TF, DF and AC are the guest's to keep; the status flags are clobbered by a call in
     * both ABIs, and every other flag the system call left as the guest had it. POPFQ is slow, so
     * it is only done when one of those three is set (the general return always does it). */
    mov eax, [r11 + 16]
    test eax, HEX(40500)
    jz 4f
    and eax, HEX(240fd7)
    /* With TF the step belongs to the guest's first instruction (a debugger that set TF in the context of a
     * thread in a system call steps the guest): POPFQ here would trap in this 64-bit code instead, and the step
     * would be lost to the guest. IRETQ loads the flags together with the 32-bit code segment, as below. */
    test eax, HEX(100)
    jnz 6f
    push rax
    popfq
4:
    mov ebx, [r11 + 24]
    mov esi, [r11 + 28]
    mov edi, [r11 + 32]
    mov ebp, [r11 + 36]
    mov ecx, [r11 + 44]
    mov edx, [r11 + 48]
    mov eax, [r11 + 12]
    mov [r11 + 58], eax
    mov word ptr [r11 + 62], HEX(23)
    mov eax, HEX(2b)
    mov ss, ax
    mov eax, [r11 + 20]
    mov esp, [r11 + 8]
    jmp fword ptr [r11 + 58]
6:
    /* The return with TF: an IRETQ frame as the general return builds it (the x87/SSE state is loaded above) */
    mov [rsp + 48], rax
    mov qword ptr [rsp + 64], HEX(2b)
    mov eax, [r11 + 8]
    mov [rsp + 56], rax
    mov qword ptr [rsp + 40], HEX(23)
    mov eax, [r11 + 12]
    mov [rsp + 32], rax
    mov ebx, [r11 + 24]
    mov esi, [r11 + 28]
    mov edi, [r11 + 32]
    mov ebp, [r11 + 36]
    mov ecx, [r11 + 44]
    mov edx, [r11 + 48]
    mov eax, [r11 + 20]
    add rsp, 32
    iretq
ENDM

/* The general return, with R11 the CPU area. IRET in ring 3 switches only user selectors and restores the
 * 32-bit stack. Kernel transitions occur inside the native ntdll calls. */
MACRO(WOW64_SEQ_RETURN)
    mov rsp, [r11]
    /* The guest runs with the TEB in R12, its CPU area in R13 and the native stack in R14,
     * as on Windows: 64-bit code a guest enters with a far transfer uses R14 as its stack */
    mov r12, gs:[HEX(30)]
    mov r13, r11
    mov r14, rsp
    mov qword ptr [rsp + 64], HEX(2b)
    mov eax, [r11 + 8]
    mov [rsp + 56], rax
    /* A running guest sees only the flags Windows lets it see: no NT (an IRETQ with
     * NT set faults), IOPL, RF, VM, VIF or VIP. AC and ID stay. */
    mov eax, [r11 + 16]
    and eax, HEX(240fd7)
    mov [rsp + 48], rax
    mov qword ptr [rsp + 40], HEX(23)
    mov eax, [r11 + 12]
    mov [rsp + 32], rax
    mov ebx, [r11 + 24]
    mov esi, [r11 + 28]
    mov edi, [r11 + 32]
    mov ebp, [r11 + 36]
    mov eax, HEX(53)
    mov fs, ax
    mov eax, HEX(2b)
    mov ds, ax
    mov es, ax
    fxrstor [r11 + 64]
    mov byte ptr [r11 + 57], 0
    mov ecx, [r11 + 44]
    mov edx, [r11 + 48]
    mov eax, [r11 + 20]
    add rsp, 32
    iretq
ENDM

/* The FXSAVE of a service that can change the guest's x87/SSE registers, with RCX the CPU area. A context
 * write since the entry has stored the registers it was given already (FpSaved set): the area is complete
 * then. InTransition is set around it: a request that does not recognize the sequence refuses there. */
MACRO(WOW64_SEQ_SAVE_FP)
    mov dword ptr [rcx + 52], 1
    cmp byte ptr [rcx + 57], 0
    jne 5f
    fxsave [rcx + 64]
    mov byte ptr [rcx + 57], 1
5:
ENDM

/* Where a write that completed the save moves the thread, then the RET */
MACRO(WOW64_SEQ_SAVE_FP_END)
    mov dword ptr [rcx + 52], 0
ENDM
