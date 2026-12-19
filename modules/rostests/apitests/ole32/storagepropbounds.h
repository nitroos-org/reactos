/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Helpers for the property set read rows: an allocator for StgConvertPropertyToVariant
 *              that can end its blocks at a page that cannot be accessed or fail on a call
 */

#pragma once

#include "storagebounds.h"

typedef struct sp_allocator sp_allocator;

struct sp_allocator_vtable
{
    void *Allocate; /* virtual void *Allocate(ULONG size); */
    void *Free;     /* virtual void Free(void *p); */
};

struct sp_allocator
{
    struct sp_allocator_vtable *vt;
    BOOL guard;         /* blocks end where the next page cannot be accessed */
    ULONG fail_at;      /* the call that returns NULL, counted from 1; 0: none */
    ULONG calls;
    ULONG last_size;
};

static void * WINAPI sp_allocate(sp_allocator *This, ULONG size)
{
    This->calls++;
    This->last_size = size;
    if (This->fail_at && This->calls == This->fail_at)
        return NULL;
    if (This->guard)
    {
        BYTE *base;
        DWORD old;

        if (size > 4096)
            return NULL;
        base = VirtualAlloc(NULL, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!base)
            return NULL;
        VirtualProtect(base + 4096, 4096, PAGE_NOACCESS, &old);
        return base + 4096 - size;
    }
    return CoTaskMemAlloc(size);
}

static void WINAPI sp_free(sp_allocator *This, void *p)
{
    if (!This->guard)
        CoTaskMemFree(p);
}

#ifdef __i386__

#include "pshpack1.h"
typedef struct
{
    BYTE pop_eax;  /* popl  %eax  */
    BYTE push_ecx; /* pushl %ecx  */
    BYTE push_eax; /* pushl %eax  */
    BYTE jmp_func; /* jmp   $func */
    DWORD func;
} sp_thunk;
#include "poppack.h"

static void sp_fill_thunk(sp_thunk *thunk, void *fn)
{
    thunk->pop_eax = 0x58;
    thunk->push_ecx = 0x51;
    thunk->push_eax = 0x50;
    thunk->jmp_func = 0xe9;
    thunk->func = (char *)fn - (char *)(&thunk->func + 1);
}

/* The virtual functions of the allocator take their object in ecx. */
static void sp_init_allocator(sp_allocator *a, struct sp_allocator_vtable *vt, BOOL guard, ULONG fail_at)
{
    sp_thunk *code = VirtualAlloc(NULL, 2 * sizeof(*code), MEM_COMMIT, PAGE_EXECUTE_READWRITE);

    sp_fill_thunk(&code[0], sp_allocate);
    sp_fill_thunk(&code[1], sp_free);
    vt->Allocate = &code[0];
    vt->Free = &code[1];
    memset(a, 0, sizeof(*a));
    a->vt = vt;
    a->guard = guard;
    a->fail_at = fail_at;
}

#else

static void sp_init_allocator(sp_allocator *a, struct sp_allocator_vtable *vt, BOOL guard, ULONG fail_at)
{
    vt->Allocate = sp_allocate;
    vt->Free = sp_free;
    memset(a, 0, sizeof(*a));
    a->vt = vt;
    a->guard = guard;
    a->fail_at = fail_at;
}

#endif

typedef BOOLEAN (WINAPI *sp_convert_t)(const void *prop, USHORT codepage, PROPVARIANT *pvar, sp_allocator *pma);

static inline sp_convert_t sp_get_convert(void)
{
    return (sp_convert_t)GetProcAddress(GetModuleHandleA("ole32"), "StgConvertPropertyToVariant");
}
