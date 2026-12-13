/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include "core/refs_crc.h"
#include "core/refs_pcache.h"
#include "lz4.h"
#define ZSTD_STATIC_LINKING_ONLY
#include "../btrfs/zstd/zstd.h"

typedef struct
{
    struct refs_pcache_key Key;
    void *Data;
    unsigned int Pins;
} CACHE_PAGE;

#define PAGE_COUNT 64
typedef struct
{
    unsigned int Next;
    CACHE_PAGE Pages[PAGE_COUNT];
} PAGE_CACHE;

static void *CacheCreate(u64 Bytes)
{
    return Bytes >= PAGE_COUNT * 65536 ? refs_zalloc(sizeof(PAGE_CACHE)) : NULL;
}

static void CacheDestroy(void *Context)
{
    PAGE_CACHE *Cache = Context;
    unsigned int Index;
    for (Index = 0; Index < PAGE_COUNT; Index++)
        refs_free(Cache->Pages[Index].Data);
    refs_free(Cache);
}

static const void *CacheGet(void *Context, const struct refs_pcache_key *Key, void **Ref)
{
    PAGE_CACHE *Cache = Context;
    unsigned int Index;
    for (Index = 0; Index < PAGE_COUNT; Index++)
    {
        CACHE_PAGE *Page = &Cache->Pages[Index];
        if (Page->Data && !memcmp(&Page->Key, Key, sizeof(*Key)))
        {
            Page->Pins++;
            *Ref = Page;
            return Page->Data;
        }
    }
    return NULL;
}

static int CachePut(void *Context, const struct refs_pcache_key *Key, void *Data, void **Ref)
{
    PAGE_CACHE *Cache = Context;
    unsigned int Index;
    for (Index = 0; Index < PAGE_COUNT; Index++)
    {
        CACHE_PAGE *Page = &Cache->Pages[Cache->Next++ % PAGE_COUNT];
        if (!Page->Pins)
        {
            refs_free(Page->Data);
            Page->Data = Data;
            Page->Key = *Key;
            Page->Pins = 1;
            *Ref = Page;
            return 0;
        }
    }
    return -ENOMEM;
}

static void CacheRelease(void *Context, void *Ref)
{
    CACHE_PAGE *Page = Ref;
    Page->Pins--;
}

const struct refs_pcache_ops *refs_pcache_default(u64 *Bytes)
{
    static const struct refs_pcache_ops Ops = {CacheCreate, CacheDestroy, CacheGet, CachePut, CacheRelease};
    *Bytes = PAGE_COUNT * 65536;
    return &Ops;
}

u32 refs_crc32c_update(u32 Crc, const void *Data, size_t Length)
{
    return refs_crc32c_generic(Crc, Data, Length);
}

u64 refs_crc64_update(u64 Crc, const void *Data, size_t Length)
{
    return refs_crc64_generic(Crc, Data, Length);
}

int refs_decompress(void **Context, u16 Format, const void *Source, u32 Length, void *Output, u32 Size)
{
    size_t Result;
    if (Format == 1)
        return RefsDecodeBlock(Source, Length, Output, Size) ? 0 : -EINVAL;
    if (Format != 2 || ZSTD_findFrameCompressedSize(Source, Length) != Length)
        return -EINVAL;
    if (!*Context)
    {
        size_t Bytes = ZSTD_estimateDCtxSize();
        void *Buffer = refs_alloc(Bytes);
        if (!Buffer)
            return -ENOMEM;
        *Context = ZSTD_initStaticDCtx(Buffer, Bytes);
        if (!*Context)
        {
            refs_free(Buffer);
            return -ENOMEM;
        }
    }
    Result = ZSTD_decompressDCtx(*Context, Output, Size, Source, Length);
    return !ZSTD_isError(Result) && Result == Size ? 0 : -EINVAL;
}

void refs_decompress_free(void *Context)
{
    refs_free(Context);
}
