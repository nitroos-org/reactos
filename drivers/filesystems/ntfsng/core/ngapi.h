/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ngapi.h - the interface between the NT glue (nt/, compiled with NT headers)
 * and the fs/ntfs core plus shim (compiled with Linux-API headers only).
 * Only basic C types cross it.  Errors are negative Linux errno values.
 */
#ifndef NGAPI_H
#define NGAPI_H

typedef struct ngc_vol ngc_vol;      /* a mounted fs/ntfs super_block */
typedef struct ngc_node ngc_node;    /* a referenced fs/ntfs VFS inode */

#define NGC_ENOENT 2
#define NGC_EIO 5
#define NGC_EAGAIN 11
#define NGC_ENOMEM 12
#define NGC_ENOTDIR 20
#define NGC_EISDIR 21
#define NGC_EINVAL 22
#define NGC_EROFS 30
#define NGC_ENAMETOOLONG 36
#define NGC_EOPNOTSUPP 95
#define NGC_EUCLEAN 117
#define NGC_ENOSPC 28
#define NGC_EEXIST 17
#define NGC_ENOTEMPTY 39
#define NGC_EACCES 13
#define NGC_EPERM 1
#define NGC_EFBIG 27
#define NGC_EXDEV 18
#define NGC_ENODATA 61
#define NGC_EBUSY 16

#define NGC_LABEL_MAX 32         /* volume label, UTF-16 units (Windows' limit) */

#define NGC_ATTR_COMPRESSED 1
#define NGC_ATTR_SPARSE 2
#define NGC_ATTR_ENCRYPTED 4
#define NGC_ATTR_NOWRITE 8      /* compressed, encrypted, WOF or sparse with holes: the driver does not write it */
#define NGC_ATTR_RESIDENT 16    /* the stream's data is resident in its file record */

struct ngc_stat {
	unsigned long long mft_ref;      /* MFT number | sequence << 48 */
	unsigned long long size;
	unsigned long long alloc;        /* on-disk allocation (compressed size if compressed) */
	long long crtime, atime, mtime, ctime;  /* NT time, 100 ns since 1601 */
	unsigned int file_attributes;    /* $STANDARD_INFORMATION flags (FILE_ATTRIBUTE_* values) */
	unsigned int nlink;
	unsigned int flags;              /* NGC_ATTR_* of this stream */
	int is_dir;
	int is_link;
};

struct ngc_volinfo {
	unsigned long long total_clusters;
	unsigned long long free_clusters;
	unsigned long long avail_clusters;   /* free_clusters less the delete reserve: what a caller can allocate */
	unsigned long long serial;
	unsigned int cluster_size;
	unsigned int sector_size;
	unsigned int label_len;          /* in UTF-16 units */
	unsigned short label[NGC_LABEL_MAX];
	unsigned char major, minor;
	unsigned char read_only;         /* mounted read-only (policy or request) */
	unsigned char dirty;             /* VOLUME_IS_DIRTY currently set */
	unsigned char damaged;           /* the mount-time consistency check found damage (read-only) */
	unsigned char label_valid;       /* label was read (0: reading it ran out of memory, ask again) */
};

#if DBG
/* Test only (registry MountCheck=1, checked builds): the mount-time consistency check runs at every mount; otherwise after an unclean shutdown or for small MFTs. */
extern int ngc_check_always;
#endif

typedef int (*ngc_filldir_t)(void *ctx, const unsigned short *name, unsigned int len,
		unsigned long long mft_no, unsigned int dtype);
typedef int (*ngc_stream_t)(void *ctx, const unsigned short *name, unsigned int len,
		unsigned long long size, unsigned long long alloc);

int ngc_init(void);
/*
 * Mounts; with want_rw the volume goes read-write unless policy refuses (*why_ro says why).  want_rw NGC_MOUNT_REPAIR: as
 * read-write, and a volume whose only damage is stale directory entries is repaired even when it is not marked dirty (a
 * repair the user asked for: chkdsk /F).
 */
#define NGC_MOUNT_REPAIR 2
int ngc_mount(void *osdev, unsigned long long size, unsigned int sector_size, int want_rw,
		ngc_vol **out, const char **why_ro);
/* Unmounts; with discard nothing of the mounted state is written (the disk was rewritten behind it). */
void ngc_umount(ngc_vol *v, int discard);
void ngc_volinfo(ngc_vol *v, struct ngc_volinfo *vi);

/*
 * The inode cache and the compact stat cache (FSCTL_NG_CACHE_STATS).  Machine-wide, over all volumes since the driver
 * started: evicted[], first_* and cache_pages (one volume's handle shows eviction caused by files of other volumes);
 * the rest (unused*, stc_*) is the volume's whose handle asked.
 */
#define NGC_EVICT_REASONS 5	/* count limit, byte limit, cache pages, memory pressure, flush (unmount, purge) */
struct ngc_cachestats {
	unsigned long long evicted[NGC_EVICT_REASONS];
	unsigned long long first_seen;		/* 1: an eviction other than a flush happened; the next three describe the first */
	unsigned long long first_reason;	/* index into evicted */
	unsigned long long first_unused;	/* unused inodes of its volume then */
	unsigned long long first_pages;		/* cache pages (all volumes) then */
	unsigned long long unused;		/* unused inodes of this volume */
	unsigned long long unused_max;		/* their count limit */
	unsigned long long unused_bytes;	/* what they cost */
	unsigned long long cache_pages;		/* cache pages, all volumes */
	unsigned long long stc_slots;		/* slots of the stat cache, 0: off */
	unsigned long long stc_bytes;		/* its size */
	unsigned long long stc_stores;		/* stats kept at an eviction */
	unsigned long long stc_hits;		/* listing entries served from it */
	unsigned long long stc_voided;		/* kept stats voided by a new inode of the record */
	unsigned long long stc_loads;		/* listing entries whose inode was read */
	unsigned long long stc_full;		/* the most slots the table may have (it starts at the volume's record count) */
	unsigned long long stc_grows;		/* times it was replaced by a larger one (the volume outgrew it) */
	unsigned long long stc_grow_fails;	/* grows whose allocation failed */
	unsigned long long stc_failed;		/* slots of the last failed grow, 0: none since the last grow */
};
void ngc_cache_stats(ngc_vol *v, struct ngc_cachestats *cs);
void ngc_cache_fail_grows(ngc_vol *v, unsigned long n);	/* test hook: the next @n grow allocations fail */
ngc_node *ngc_root(ngc_vol *v);
/* Looks @name up in @dir; with @real (NTFS_MAX_NAME_LEN units) also returns the name as stored on disk. */
int ngc_lookup(ngc_vol *v, ngc_node *dir, const unsigned short *name, unsigned int len, ngc_node **out,
		unsigned short *real, unsigned int *real_len);
int ngc_open_stream(ngc_vol *v, ngc_node *base, const unsigned short *sname, unsigned int len, ngc_node **out);
int ngc_iget(ngc_vol *v, unsigned long long mft_no, ngc_node **out);
int ngc_iget_by_id(ngc_vol *v, unsigned long long mft_no, ngc_node **out);	/* caller-supplied number */
void ngc_medium_gone(ngc_vol *v);
/* The disk was written under the mount: every later device write of the core is refused (reads go on). */
void ngc_stop_writes(ngc_vol *v);
void ngc_put(ngc_node *n);
void ngc_stat(ngc_node *n, struct ngc_stat *st);
int ngc_readdir(ngc_vol *v, ngc_node *dir, ngc_filldir_t fn, void *ctx);

/* One directory entry with what a directory listing shows (ngc_readdir_full). */
struct ngc_dirent {
	const unsigned short *name;
	unsigned int len;                /* in UTF-16 units */
	int is_dot;                      /* "." or ".." (st not filled) */
	struct ngc_stat st;
	unsigned short short_name[12];   /* the 8.3 name of this link in this directory, if any */
	unsigned int short_len;
	unsigned int reparse_tag;
	unsigned long long index_ref;    /* the file reference the index entry holds (record and sequence number) */
};
typedef int (*ngc_dirent_t)(void *ctx, const struct ngc_dirent *e);
/* Not entries: fn(ctx, NGC_DIRENT_ASK) asks whether the caller wants to let its lock of the core go (non-zero: yes);
 * fn(ctx, NGC_DIRENT_GAP) is that gap: nothing of the directory is held then; fn lets the lock go, takes it again and
 * returns non-zero if the volume went away meanwhile (the listing then ends with -ENODEV, dir not touched again). */
#define NGC_DIRENT_ASK ((const struct ngc_dirent *)1)
#define NGC_DIRENT_GAP ((const struct ngc_dirent *)2)
/*
 * Calls fn for each entry of dir.  The index is walked into a private list first, then each entry gets its stat.  Every
 * so many entries of both the walk and the stats it asks fn for a gap (fn stays called with the caller's lock held
 * otherwise); dir must stay referenced across the gaps.  After a gap the walk goes on after the last key it took
 * (collation order): a name present for the whole listing is listed exactly once; names added or removed meanwhile may
 * or may not be.  An entry whose stat is taken after a gap may name a file that was deleted meanwhile, whose record
 * another file may hold by then: st is then that file's (st.mft_ref differs from index_ref, the file the entry named).
 */
int ngc_readdir_full(ngc_vol *v, ngc_node *dir, ngc_dirent_t fn, void *ctx);
int ngc_streams(ngc_node *n, ngc_stream_t fn, void *ctx);
/* Reads [off, off+len) through the private page cache; bytes past EOF are zero.  Returns bytes copied or <0. */
long ngc_read(ngc_node *n, unsigned long long off, unsigned int len, void *buf, int drop_cache);
long ngc_read_direct(ngc_vol *v, ngc_node *n, unsigned long long off, unsigned int len, void *buf);
/* Write side (all under the caller's volume lock). */
/* ntfsng mounts no device of this size or more: its page index is 32 bits (2^32 pages of 4 KiB). */
#define NGC_MAX_DEVICE_BYTES (1ULL << 44)
int ngc_is_rw(ngc_vol *v);
/* True when the core stopped writing for good: changes not committed yet are lost. */
int ngc_failed(ngc_vol *v);
int ngc_mark_dirty(ngc_vol *v);
/* The volume stays dirty on disk until a mount-time check clears it (FSCTL_MARK_VOLUME_DIRTY); -EROFS on a read-only volume. */
int ngc_mark_volume_dirty(ngc_vol *v);
int ngc_sync(ngc_vol *v);
int ngc_commit_now(ngc_vol *v);
/* Commit with the journal I/O outside the volume lock (the glue's NgCommit; details at ngc_commit_begin in ngcore.c). */
#define NGC_COMMIT_IO 1
#define NGC_COMMIT_BUSY (-1000)
void ngc_set_fua(ngc_vol *v, int on);	/* the device honours FUA (glue, at mount): the journal uses it in place of flushes where it can */
void ngc_set_data_fua(ngc_vol *v, int on);	/* under the volume lock, around a write-through write: its file data is written with FUA */
void ngc_set_defer(ngc_vol *v, int on);	/* under the volume lock, around a write-through write: its direct data writes are sent and waited for later */
int ngc_drain_data(ngc_vol *v);	/* waits for them (the calling thread's); -EIO if one failed */
void ngc_commit_prestart(ngc_vol *v);	/* after ngc_commit_begin returned NGC_COMMIT_IO, still under the lock: slot writes in flight with the data writes, both waited for */
#if DBG
void ngc_set_namecache_verify(void);	/* test only (registry NameCacheVerify=1): every name cache hit is checked against the directory */
#endif
/* The core calls fn(ctx) (under the volume lock, never blocking) when the overlay is past its threshold and a commit is wanted. */
void ngc_set_commit_kick(ngc_vol *v, void (*fn)(void *ctx), void *ctx);
int ngc_commit_begin(ngc_vol *v, int retain);	/* retain: the caller waits for durability, a small commit may stay out of place (kshim_jnl.c) */
int ngc_commit_io(ngc_vol *v);
void ngc_commit_end(ngc_vol *v);
void ngc_commit_wait(ngc_vol *v);
/*
 * Under the volume lock, between core operations: every change committed so far is written to its place on the volume
 * (the retained transaction checkpointed, kshim_jnl.c), so a reader that does not replay the journal sees it.  0, or
 * <0 when a write failed (the journal still holds the changes; the next mount replays them).
 */
int ngc_checkpoint(ngc_vol *v);
/*
 * Under the volume lock, right after the system shutdown's last ngc_sync: nothing of the volume is written back or committed
 * any more (ngc_commit_prep: -EROFS).  A program or thread that still runs until the power goes off cannot leave a transaction
 * for the journal's replay, or anything else that a reader which does not replay the journal would miss.
 */
void ngc_freeze(ngc_vol *v);
/*
 * A file flush after its retained commit: the file's base MFT record on the volume itself is the committed one apart from times
 * and attributes when this returns 0, by knowing it is there (@memo, without a device read when possible) or by ngc_checkpoint
 * (details at the definition).  @memo: per file, NULL at first, kept between flushes, freed with ngc_home_free.  @fresh: the
 * file's record was made by the create of the caller's file object and has not been flushed since (no point reading the disk).
 */
typedef struct ngc_home ngc_home;
int ngc_flush_home(ngc_vol *v, ngc_node *n, ngc_home **memo, int fresh);
void ngc_home_free(ngc_home *h);
/* A write of file data that the glue sends to the device itself (unlocked paging writes): before it is sent and after it ended. */
void ngc_home_mark(ngc_vol *v, unsigned long long off, unsigned long long len);
/* The overlay is past its threshold, or (alloc_bytes > 0: a growth of about that many bytes) a free is not committed and an allocation follows that cannot go around the freed clusters. */
int ngc_commit_wanted(ngc_vol *v, long long alloc_bytes);
int ngc_changed(ngc_vol *v);
void ngc_icache_trim(ngc_vol *v);
int ngc_dirty(ngc_vol *v);
void ngc_jnl_report(ngc_vol *v);
#if DBG
void ngc_set_journal_fault(unsigned long commit_no);
/* Test only: where in the commit JournalFault stops the machine (0 half way through the in-place pass, 1 before the
 * COMMITTED header, 2 after it, 3 after the in-place pass), and a pause in ms of the unlocked journal I/O between its phases. */
void ngc_set_journal_fault_stage(unsigned long stage);
void ngc_set_journal_stall(unsigned long ms);
/* Test only: every mark or clear of a sparse stream fails at one site, or (4) every mark moves the attribute to another
 * record (ntfs_sparse_fault in fs/ntfs/attrib.c); 0 = off. */
void ngc_set_sparse_fault(unsigned long site);
/* Test only: the next n writes of a COMMITTED header, from commit number "after" on, report a failure after they reached the
 * medium (the retry of the header write). */
void ngc_set_journal_hdr_fail(unsigned long n, unsigned long after);
/* Test only (JournalStageRefuse, JournalRetryFault, read at each mount): every Nth stage refused for room; every Nth in-place pass
 * with stages failing once after its first round.  0 = off. */
void ngc_set_journal_order_test(unsigned long stage_refuse, unsigned long retry_fault);
/* Test only (JournalStartFail, JournalDropFail, read at each mount): the journal's start after the remount fails at step 1 sync,
 * 2 flush, 3 activation; dropping our clean restart pages then fails at step 1..4 (write, flush of page 0; of page 1).  0 = off. */
void ngc_set_journal_start_test(unsigned long start_fail, unsigned long drop_fail);
/* Test only: report every every'th unlocked write (ngc_dio_end) as "mapping changed", to run the glue's write-again path; 0 = off. */
void ngc_set_dio_fault(unsigned long every);
extern unsigned long ngc_dio_forced;
#endif
typedef int (*ngc_run_t)(void *ctx, unsigned long long vcn, long long lcn, unsigned long long len);
int ngc_runs(ngc_vol *v, ngc_node *n, ngc_run_t fn, void *ctx);
/* ngc_runs of a sparse stream that is not compressed, encrypted or WOF (its runs are its data); -EOPNOTSUPP for others. */
int ngc_sparse_runs(ngc_vol *v, ngc_node *n, ngc_run_t fn, void *ctx);
int ngc_raw_write(ngc_vol *v, unsigned long long off, const void *buf, unsigned int len);
int ngc_links(ngc_node *n);
/* True when @n's file has no name left (its record is freed with the last reference): ngc_stat's nlink == 0, cheaply. */
int ngc_unlinked(ngc_node *n);
int ngc_parent_name(ngc_node *n, unsigned long long *parent, unsigned short *out, unsigned int *len);
/* The long name of @n in directory @parent_mref (0: in any), the one equal to @hint when there is such; -ENOENT when it has none there. */
int ngc_long_name_in(ngc_node *n, unsigned long long parent_mref, const unsigned short *hint, unsigned int hintlen,
		     unsigned short *out, unsigned int *len);
int ngc_get_security(ngc_vol *v, ngc_node *n, void **out, unsigned int *len);
int ngc_set_security(ngc_vol *v, ngc_node *n, const void *sd, unsigned int len);
/* Volume size (under the caller's volume lock).  Sectors are of the volume's sector size. */
struct ngc_ntfsdata {
	unsigned long long serial, sectors, total_clusters, free_clusters;
	unsigned long long mft_valid_data, mft_lcn, mft2_lcn, mft_zone_start, mft_zone_end;
	unsigned int bytes_per_sector, bytes_per_cluster, bytes_per_record;
	unsigned char major, minor;
};
void ngc_ntfs_data(ngc_vol *v, struct ngc_ntfsdata *d);
int ngc_read_bitmap(ngc_vol *v, unsigned long long off, unsigned int len, void *buf);
/* Grows the volume to @sectors on a device of @dev_size bytes (the sector after the volume holds the boot copy). */
int ngc_extend(ngc_vol *v, unsigned long long sectors, unsigned long long dev_size);
/* 0 when @sectors leaves fewer clusters (at least one), else -EINVAL. */
int ngc_shrink_valid(ngc_vol *v, unsigned long long sectors);
/* Shrinks to @sectors when every cluster past them is free (-ENOSPC otherwise; no data moves). */
int ngc_shrink(ngc_vol *v, unsigned long long sectors);
/* Test only (the "ResizeFault" DWORD of the Ntfs service key): the next resize fails at that stage
 * (1: extend after the $Bitmap changes, before any commit; 2: extend after the $Bitmap commit;
 * 3: shrink after the padding-bit commit; 4: the in-place pass of the extend's first commit fails
 * half way; 5: the journal is degraded when the extend starts; 6: no overlay page can be allocated
 * during the extend; 7: the in-place pass of the extend's boot-sector commit fails half way), as a
 * failing device write or allocation would. */
#if DBG
extern int ngc_resize_fault;
#else
#define ngc_resize_fault 0   /* fault injection compiled out of release */
#endif
/* Sets the volume label (@len UTF-16 units, at most NGC_LABEL_MAX; 0 clears it). */
int ngc_set_label(ngc_vol *v, const unsigned short *label, unsigned int len);
void ngc_free(void *p);
int ngc_create_stream(ngc_vol *v, ngc_node *base, const unsigned short *sname, unsigned int len, ngc_node **out);
int ngc_delete_stream(ngc_vol *v, ngc_node *n);
int ngc_is_reparse(ngc_node *n);
int ngc_get_reparse(ngc_node *n, void **out, unsigned int *len);
int ngc_set_reparse(ngc_vol *v, ngc_node *n, const void *data, unsigned int len);
int ngc_delete_reparse(ngc_vol *v, ngc_node *n, unsigned int tag);
/* The reparse point index in key order: the first entry at or after (tag, ref), after it when @after; -NGC_ENOENT when none. */
int ngc_reparse_next(ngc_vol *v, unsigned int tag, unsigned long long ref, int after,
                     unsigned int *otag, unsigned long long *oref);
int ngc_short_name(ngc_node *n, unsigned long long parent_mref, unsigned short *out, unsigned int *len);
int ngc_add_short_name(ngc_vol *v, ngc_node *dir, ngc_node *n, const unsigned short *lname, unsigned int llen,
		const unsigned short *sname, unsigned int slen);
long ngc_write(ngc_vol *v, ngc_node *n, unsigned long long off, unsigned int len, const void *buf);
/*
 * A data write in three steps, so the device transfer runs without the volume lock (paging writes):
 * ngc_dio_begin (locked) checks the write needs no metadata change other than raising the initialized
 * size, maps its clusters and pins the node; the caller writes each run to the device (unlocked:
 * dev = device offset, len = bytes, boff = offset in the caller's buffer; the last run is rounded up
 * to a whole sector, so the buffer must hold @cap >= that many bytes); ngc_dio_end (locked) checks
 * the mapping still holds, raises the initialized size, updates the page cache and unpins.
 * ngc_dio_begin returns 0 (pinned: ngc_dio_end must follow), -NGC_EAGAIN (use ngc_write instead,
 * nothing changed) or another error.  ngc_dio_end returns the bytes written, -NGC_EAGAIN (the mapping
 * changed under the transfer: write again with ngc_write) or another error.
 */
#define NGC_DIO_RUNS 16
struct ngc_dio_run {
	unsigned long long dev;
	unsigned int len;
	unsigned int boff;
};
struct ngc_dio {
	ngc_node *n;
	unsigned long long off;
	unsigned int len;                /* clipped to the stream size */
	unsigned int cap;
	unsigned int nruns;
	unsigned int zero;               /* the transfer writes zeros (ngc_dio_zero_begin): the buffer is not used */
	struct ngc_dio_run run[NGC_DIO_RUNS];
};
int ngc_dio_begin(ngc_vol *v, ngc_node *n, unsigned long long off, unsigned int len, unsigned int cap, struct ngc_dio *d,
		  unsigned long long init_ahead);
long ngc_dio_end(ngc_vol *v, struct ngc_dio *d, const void *buf, int io_err);
/* A pinned transfer that is given up without writing anything or touching the sizes (ngc_dio_end without the work). */
void ngc_dio_abandon(ngc_vol *v, struct ngc_dio *d);
/*
 * @init_ahead of ngc_dio_begin: the end of the transfers of this stream that are in flight and reach from the initialized
 * size up to there without a gap (their ngc_dio_end raises the initialized size in order, the glue sees to that).  A write
 * that starts at or below max(initialized size, init_ahead) needs no zero fill.  0: none in flight.
 */
/*
 * The zero fill between the initialized size and the start of a write, in pieces of at most NGC_ZERO_CHUNK bytes, each
 * a dio of zeros (ngc_dio_zero_begin, the caller writes zeros to the runs, ngc_dio_end raises the initialized size)
 * that runs without the volume lock.  @upto = the start of the write.  Returns 0 (a piece is pinned: write zeros to its
 * runs, then ngc_dio_end; call again), NGC_ZERO_DONE (nothing more for this to do: go on with ngc_dio_begin/ngc_write,
 * which fill what is left) or -NGC_EAGAIN (ngc_write fills the gap under the lock).
 */
#define NGC_ZERO_CHUNK (1u << 20)
#define NGC_ZERO_DONE 1
int ngc_dio_zero_begin(ngc_vol *v, ngc_node *n, unsigned long long upto, struct ngc_dio *d);
/*
 * Paging and non-cached reads the same way (ngc_rdio_begin/end, for streams ngc_read_direct handles): begin
 * (locked) maps the clusters of [off, off+len) into runs and pins the node; the caller then fills the
 * buffer without the volume lock: a run with dev == NGC_DIO_ZERO is zeroed (hole, past the initialized size or
 * EOF), any other is read from the device (dev = device offset, len = bytes, boff = offset in the buffer; runs
 * are in buffer order and a later run may overwrite the tail of an earlier one; only the last run's len can be
 * unaligned, when the request's is: the caller reads that last sector through a bounce buffer); ngc_rdio_end (locked) unpins.
 * ngc_rdio_begin returns 0 (pinned: ngc_rdio_end must follow) or -NGC_EAGAIN (use ngc_read_direct / ngc_read
 * instead, nothing changed).  The data is what the stream held when ngc_rdio_begin ran (the clusters cannot be
 * freed meanwhile: see the drain below).
 */
#define NGC_DIO_ZERO (~0ULL)
int ngc_rdio_begin(ngc_vol *v, ngc_node *n, unsigned long long off, unsigned int len, void *buf, struct ngc_dio *d);
void ngc_rdio_end(ngc_vol *v, struct ngc_dio *d);
/* Registers the glue's drain (see kshim_drain in kshim_vfs.h); NULL unregisters. */
void ngc_set_dio_drain(ngc_vol *v, void (*fn)(void *ctx), void *ctx);
/* The system boot volume: the root keeps every index block in the run list its boot sector reads (record 5). */
void ngc_set_boot_volume(ngc_vol *v, int on);
/* The narrowed wait of a cluster free: only for transfers touching the device bytes [off, off + len); same context as above. */
void ngc_set_dio_drain_range(ngc_vol *v, void (*fn)(void *ctx, unsigned long long off, unsigned long long len), void *ctx);
int ngc_set_size(ngc_vol *v, ngc_node *n, unsigned long long newsize);
/* 0 when the stream can grow to @newsize, -ENOSPC when that needs more clusters than the volume has free; changes nothing. */
int ngc_grow_check(ngc_vol *v, ngc_node *n, unsigned long long newsize);
/* Frees the clusters ngc_set_size allocated ahead of the size (the stream's last close); 0 when there are none. */
int ngc_trim_alloc(ngc_vol *v, ngc_node *n);
/* Marks a data stream sparse (@set) or clears the mark, data and clusters unchanged; -EEXIST: the stream has holes and
 * keeps the mark; -EOPNOTSUPP: compressed, encrypted, WOF or not a data stream. */
int ngc_set_sparse(ngc_vol *v, ngc_node *n, int set);
int ngc_set_info(ngc_vol *v, ngc_node *n, const long long times[4], unsigned int attrs, unsigned int attrs_mask);
int ngc_create(ngc_vol *v, ngc_node *dir, const unsigned short *name, unsigned int len, int is_dir, ngc_node **out);
int ngc_unlink(ngc_vol *v, ngc_node *dir, const unsigned short *name, unsigned int len, ngc_node *n);
int ngc_rename(ngc_vol *v, ngc_node *odir, const unsigned short *oname, unsigned int olen, ngc_node *n,
		ngc_node *ndir, const unsigned short *nname, unsigned int nlen, ngc_node *target);
int ngc_link(ngc_vol *v, ngc_node *n, ngc_node *ndir, const unsigned short *nname, unsigned int nlen);
int ngc_dir_empty(ngc_vol *v, ngc_node *dir);
/*
 * $Extend\$Deleted, where a POSIX-semantics delete (FileDispositionInformationEx) moves a file whose last name goes
 * while other handles keep it open, as Windows 10 NTFS does; created (hidden, system, with $Extend's descriptor)
 * when @create and missing.  ngc_purge_deleted removes every entry left there (a crash before the last close, or
 * another system's session) at mount, before anything is opened; @count gets the number removed.
 */
int ngc_deleted_dir(ngc_vol *v, int create, ngc_node **out);
int ngc_purge_deleted(ngc_vol *v, unsigned int *count);
void ngc_write_stats(unsigned long *writes, unsigned long long *bytes, unsigned long *syncs, unsigned long *skips, unsigned long *dirties);

/*
 * ngc_check: the consistency check of ngfsck.c on the mounted volume (under the caller's volume lock), as FSCTL_NG_CHECK.
 * The dirty mappings are written back first, so the device (with the journal overlay) is what the check reads.
 * NGC_CHECK_FIX: when the check finds no damage, leaked clusters and records are freed, the volume is committed
 * and VOLUME_IS_DIRTY is cleared; when it finds damage the volume is made read-only (and stays dirty): nothing
 * else is ever repaired.  NGC_CHECK_QUERY: only the state flags, no check.
 */
#define NGC_CHECK_FIX 1
#define NGC_CHECK_QUERY 2
/* No repair; what is in use but free in a bitmap is counted apart, as the mount-time check does (the repair mount sets it). */
#define NGC_CHECK_DEFER_MARKS 4
/* out: state before the check */
#define NGC_CHK_READONLY 0x01		/* mounted read-only */
#define NGC_CHK_DAMAGED 0x02		/* read-only because damage was found */
#define NGC_CHK_DIRTY 0x04		/* VOLUME_IS_DIRTY on disk */
#define NGC_CHK_NEEDS_CHECK 0x08	/* dirty for a reason a check settles (kept dirty, read-only, damaged, errors), not a change in flight */
/* out: what the check did */
#define NGC_CHK_RAN 0x10		/* the check ran to its verdict */
#define NGC_CHK_REPAIRED 0x20		/* leaks were freed */
#define NGC_CHK_DIRTY_CLEARED 0x40	/* VOLUME_IS_DIRTY was cleared */
#define NGC_CHK_NOW_READONLY 0x80	/* damage found with NGC_CHECK_FIX: the volume was made read-only */
#define NGC_CHK_REFUSED 0x100		/* a repair was asked for and not done (damage, read-only, or cluster map not checked) */
#define NGC_CHK_STALE_ONLY 0x200	/* the only damage found is stale names (ngfsck.h) */
#define NGC_CHK_STALE_REMOVED 0x400	/* stale names were removed (by this check, or at the mount) */
#define NGC_CHK_CHANGED 0x800		/* a repair wrote changes (by this check, or at the mount), whatever else it could not repair */
#define NGC_CHK_JOURNAL_REPAIR 0x1000	/* damaged only because the journal header says "needs repair" (no finding of a check) */
#define NGC_CHK_REPAIR_ARMED 0x2000	/* NG_CHECK_REPAIR_MOUNT: the next mount of the device is a repair mount */
#define NGC_CHK_MFTBMP_LENGTH 0x4000	/* $MFT:$BITMAP length is not a multiple of 8 bytes (a problem, not damage) */
#define NGC_CHK_MFTBMP_FIXED 0x8000	/* ... and this check rounded it up (NGC_CHECK_FIX) */
#define NGC_CHK_IBMP_INIT 0x10000	/* a directory's index $BITMAP is initialized short of its size (a problem, not damage) */
#define NGC_CHK_IBMP_INITED 0x20000	/* ... and this check initialized it up to its size (NGC_CHECK_FIX) */
struct ngc_check {
	unsigned long long records, inuse, dirs, ientries, clusters, leaked_clusters, fixed_clusters;
	unsigned int fatal, leaks, leaked_records, fixed_records, dirs_skipped, clusters_skipped, ms, repair_errors;
	unsigned int flags;
	unsigned int cluster_size;
	unsigned int replayed;		/* pages the journal replayed at this mount */
	unsigned int pass_ms[3];
	unsigned long long total_clusters, free_clusters;
	unsigned long long ext_records, reparse, sys_clusters, log_clusters, index_clusters;
	char why[128];
	unsigned int stale;		/* stale names and orphan records found (counted in fatal) */
	unsigned int stale_removed;	/* stale names removed by this check and at the mount of the volume */
	unsigned int reconnected;	/* orphan records entered again in their directories, the same */
	unsigned int replaced_iblocks;	/* lost index blocks written again as empty leaf blocks, the same */
	unsigned int rehomed;		/* orphans whose own directory is not in use, moved into a found directory, the same */
	unsigned int dups_removed;	/* copies of a name that a lookup does not reach (duplicate names) removed, the same */
};
int ngc_check(ngc_vol *v, unsigned int flags, struct ngc_check *out);

#endif
