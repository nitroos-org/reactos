/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdio.h>
#include <stdlib.h>
#include "../device.h"
#include "../core/refs_stream.h"
#include "../core/refs_reparse.h"
#include "../core/refs_volinfo.h"
#include "mutate.h"

void *refs_alloc(size_t Size) { return Size && Size <= 32 * 1024 * 1024 ? malloc(Size) : NULL; }
void *refs_zalloc(size_t Size) { return Size && Size <= 32 * 1024 * 1024 ? calloc(1, Size) : NULL; }
void refs_free(void *Pointer) { free(Pointer); }
void refs_log(enum refs_log_level Level, const char *Format, ...) {}
void refs_log_ratelimited(enum refs_log_level Level, const char *Format, ...) {}

static unsigned Images, Mounted, Walked, Errors, Files, Depth, Entries;
static unsigned char Bounce[65536], Data[65536];

static int Transfer(void *Target, u64 Offset, u32 Length, u32 Skip, void *Buffer, u32 Count)
{
    if ((Offset | Length) & 511 || Length > sizeof(Bounce) || Skip + Count > Length)
        abort();
    memcpy(Bounce, (u8 *)Target + Offset, Length);
    memcpy(Buffer, Bounce + Skip, Count);
    return 0;
}

static int Walk(void *Context, const struct refs_entry *Entry)
{
    struct refs_ns *Namespace = Context;
    struct refs_stream *Stream;
    struct refs_entry Found;
    u8 Name[510];
    int Error = Entry->rec_err;
    u64 Offset = 0;
    if (Depth > 16 || ++Entries > 1024)
        return -ELOOP;
    if (!Error)
        Error = refs_ns_lookup(Namespace, Entry->dir_id, Entry->name, Entry->name_len, &Found, Name);
    if (Entry->is_dir)
    {
        Depth++;
        Error = refs_ns_list(Namespace, Entry->dir_id, REFS_NS_INFO, Walk, Namespace);
        Depth--;
        return Error;
    }
    if (Entry->rec_err)
        return Entry->rec_err;
    Error = refs_stream_open(Namespace, Entry, REFS_S_DATA, NULL, 0, &Stream);
    if (Error)
        return Error;
    Files++;
    while (Offset < Entry->rec.size && Offset < 1024 * 1024)
    {
        u32 Done;
        Error = refs_stream_read(Stream, Offset, Data, sizeof(Data), &Done);
        if (Error || !Done)
            break;
        Offset += Done;
    }
    refs_stream_close(Stream);
    return Error;
}

static void Open(unsigned char *Image, uint32_t Size)
{
    REFS_DISK Disk = {{&RefsDeviceOps, NULL, Size}, 512, Image, Transfer};
    struct refs_volume *Core = NULL;
    struct refs_ns *Namespace = NULL;
    int Error;
    Disk.Device.priv = &Disk;
    Images++;
    Entries = 0;
    Error = refs_volume_open(&Disk.Device, NULL, &Core);
    if (!Error)
    {
        Mounted++;
        Error = refs_ns_open(Core, &Namespace);
    }
    if (!Error)
    {
        Walked++;
        Error = refs_ns_list(Namespace, REFS_NS_ROOT, REFS_NS_INFO, Walk, Namespace);
    }
    if (Error)
        Errors++;
    refs_ns_close(Namespace);
    refs_volume_close(Core);
}

int main(int Argc, char **Argv)
{
    uint32_t Targets[4096];
    unsigned Seed, Count, Limit = atoi(Argv[1]);
    refs_vbr_any_container_size = true;
    for (int Index = 2; Index < Argc; Index++)
    {
        FILE *Input = fopen(Argv[Index], "rb");
        uint32_t Size;
        unsigned char *Image;
        if (!Input || fseek(Input, 0, SEEK_END))
            return 2;
        Size = ftell(Input);
        if (Size < 8192 || Size > 128 * 1024 * 1024)
            return 2;
        rewind(Input);
        Image = malloc(Size);
        if (!Image || fread(Image, 1, Size, Input) != Size)
            return 2;
        fclose(Input);
        Count = MutationTargets(Image, Size, Targets);
        for (Seed = 1; Seed <= Limit; ++Seed)
        {
            Mutate(Image, Size, Targets, Count, Seed);
            Open(Image, Size);
            Mutate(Image, Size, Targets, Count, Seed);
        }
        if (!Limit)
            Open(Image, Size);
        free(Image);
        printf("%s cumulative images=%u opened=%u walks=%u files=%u errors=%u\n",
               Argv[Index], Images, Mounted, Walked, Files, Errors);
        fflush(stdout);
    }
    return 0;
}
