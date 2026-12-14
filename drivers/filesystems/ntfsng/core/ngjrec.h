/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGJREC_H
#define NGJREC_H

#define NGJ_MAXRUNS 32
enum { NGJ_NONE, NGJ_CLEAN, NGJ_REPAIR, NGJ_UNREAD };

struct ngj_run { s64 vcn, lcn, len; };

struct ngj_vol {
	void *osdev;
	u64 size;
	unsigned int devsec;
	u32 bps, cluster, recsz;
	u64 mft_lcn, mirr_lcn, serial;
	struct kj_ext ext[NGJ_MAXRUNS];
	int next;
	u64 lf_pages;
	u64 lf_size;		/* $LogFile's data size (what our clean restart pages name, kj_rstr_fill) */
	int rstr_ours;		/* ngj_recover: restart pages 0xff or our clean page, at least one ours (the log is empty to us) */
	struct block_device *bdev;
	u32 replayed;
	int torn, cleared_dirty;
	int keep;		/* the header carries KJ_FL_KEEP: the dirty flag with it was set on request */
	int pair_pending;	/* read-only view: the $Volume pair is shown repaired, the write pass must write it */
	int mark;		/* $LogFile holds our mark (KJ_MARK_PAGE): the write pass must run and clears it */
	int unmarked;		/* a header with KJ_FL_MARK was found without the mark: another system wrote after our session */
	int closed_clean;	/* the header page is retired with our clean-close stamp and $Volume still has its number: nothing
				   wrote the volume since this driver closed it cleanly */
	int geom_ok;		/* the boot sector's geometry checked out (set even when the $LogFile part of the probe fails) */
};

int ngj_probe(void *osdev, u64 size, unsigned int devsec, struct ngj_vol *jv);
int ngj_recover(struct ngj_vol *jv, struct block_device *b, int write, int repair, u64 *seq);
int ngj_clear_foreign_dirty(void *osdev, u64 size, unsigned int devsec, int no_log);
/* No journal of ours, $Volume and its mirror differ only by the dirty flag: make (write) or show the pair consistent. */
int ngj_foreign_pair(struct ngj_vol *jv, int write);
/* No journal of ours, $MFT record 0 differs from its mirror copy and maps all the copy maps: write or show it over the copy. */
int ngj_mft_pair(void *osdev, u64 size, unsigned int devsec, struct block_device *b, int write);
/* No journal of ours ($LogFile cannot hold it), $MFT records 1-3 differ from their mirror copies: write or show the primary over them. */
int ngj_foreign_mirror(struct ngj_vol *jv, int write);

#endif
