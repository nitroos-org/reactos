// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * ngjrec.c - mount-time side of the metadata journal: finds $LogFile on the raw volume (boot
 * sector, $MFT record 0 and record 2, decoded from the documented on-disk format, before the core
 * mounts), writes a committed transaction in place again and clears the dirty flag of a volume
 * whose journal shows it consistent.
 */
#include <kshim.h>
#include <kshim_jnl.h>
#include "ngjrec.h"

#define REC_FILE 0x454c4946u		/* "FILE" */
#define AT_DATA_T 0x80
#define AT_BITMAP_T 0xb0
#define AT_VOLINFO_T 0x70
#define AT_END_T 0xffffffffu
#define VOL_DIRTY 0x0001

static u16 g16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 g32(const u8 *p) { return g16(p) | (u32)g16(p + 2) << 16; }
static u64 g64(const u8 *p) { return g32(p) | (u64)g32(p + 4) << 32; }

/* Every raw access stays inside the volume and on device-sector boundaries (malformed volumes too). */
static int inside(struct ngj_vol *jv, u64 off, u64 len)
{
	return off < jv->size && len <= jv->size - off && !((off | len) & (jv->devsec - 1));
}

static int dread(struct ngj_vol *jv, u64 off, void *buf, unsigned int len)
{
	return inside(jv, off, len) && !ngos_dev_read(jv->osdev, off, buf, len) ? 0 : -EIO;
}

static int dwrite(struct ngj_vol *jv, u64 off, void *buf, unsigned int len)
{
	return inside(jv, off, len) && !ngos_dev_write(jv->osdev, off, buf, len) ? 0 : -EIO;
}

/* Multi-sector protection: check and undo the update sequence (stride 512). */
static int unfix(u8 *r, u32 size)
{
	u16 uo = g16(r + 4), uc = g16(r + 6);
	if (g32(r) != REC_FILE || uc != size / 512 + 1 || uo + 2u * uc > size || (uo & 1))
		return -EIO;
	for (u16 i = 1; i < uc; i++) {
		u8 *e = r + i * 512 - 2;
		if (e[0] != r[uo] || e[1] != r[uo + 1])
			return -EIO;
		e[0] = r[uo + 2 * i];
		e[1] = r[uo + 2 * i + 1];
	}
	return 0;
}

static void refix(u8 *r, u32 size)
{
	u16 uo = g16(r + 4), uc = g16(r + 6), usn = g16(r + uo) + 1;
	if (usn == 0 || usn == 0xffff)
		usn = 1;
	r[uo] = (u8)usn;
	r[uo + 1] = (u8)(usn >> 8);
	for (u16 i = 1; i < uc; i++) {
		u8 *e = r + i * 512 - 2;
		r[uo + 2 * i] = e[0];
		r[uo + 2 * i + 1] = e[1];
		e[0] = (u8)usn;
		e[1] = (u8)(usn >> 8);
	}
}

/* The first attribute of @type (unnamed for $DATA) in an unfixed record, or NULL. */
static u8 *find_attr(u8 *r, u32 size, u32 type)
{
	u32 off = g16(r + 0x14);
	while (off + 16 <= size) {
		u8 *a = r + off;
		u32 t = g32(a), len = g32(a + 4);
		/* off + 16 <= size here, so the subtraction cannot wrap (off + len can, in 32 bits). */
		if (t == AT_END_T || len < 16 || len > size - off)
			return NULL;
		if (t == type && a[9] == 0)
			return len >= (a[8] ? 0x40u : 0x18u) ? a : NULL;
		off += len;
	}
	return NULL;
}

/* Mapping pairs of a non-resident attribute into runs (vcn, lcn, len); lcn -1 for a hole. */
static int decode_runs(const u8 *a, u32 alen, struct ngj_run *runs, int max)
{
	const u8 *p, *end = a + alen;
	s64 vcn = (s64)g64(a + 0x10), lcn = 0;
	int n = 0;
	if (g16(a + 0x20) >= alen)
		return -EIO;
	p = a + g16(a + 0x20);
	while (p < end && *p) {
		int lb = *p & 0xf, ob = *p >> 4;
		u64 ulen = 0, ud = 0;
		s64 len, d;
		if (!lb || lb > 8 || ob > 8 || p + 1 + lb + ob > end || n >= max)
			return -EIO;
		for (int i = lb - 1; i >= 0; i--)
			ulen = ulen << 8 | p[1 + i];
		len = (s64)ulen;
		if (ob) {
			for (int i = ob - 1; i >= 0; i--)
				ud = ud << 8 | p[1 + lb + i];
			/* Sign extension in unsigned arithmetic: an 8-byte offset is already full width. */
			if (ob < 8 && (p[lb + ob] & 0x80))
				ud |= ~(u64)0 << (8 * ob);
			d = (s64)ud;
			if (d > ((s64)1 << 41) || d < -((s64)1 << 41))
				return -EIO;	/* the result would be out of range anyway; no overflow in the sum */
			lcn += d;
		}
		if (len <= 0 || len > (s64)1 << 40 || vcn > (s64)1 << 40 || lcn < 0 || lcn > (s64)1 << 40)
			return -EIO;
		runs[n].vcn = vcn;
		runs[n].lcn = ob ? lcn : -1;
		runs[n].len = len;
		n++;
		vcn += len;
		p += 1 + lb + ob;
	}
	return n;
}

/*
 * The first $MFT records are contiguous at mft_lcn and mirrored at mirr_lcn, so records 2 and 3
 * are read there; $MFT record 0 is not used (a half-applied transaction may have changed it).
 * A record that fails its update sequence check is taken from $MFTMirr.
 */
static int read_rec(struct ngj_vol *jv, u64 no, u8 *r)
{
	if (!dread(jv, jv->mft_lcn * jv->cluster + no * jv->recsz, r, jv->recsz) && !unfix(r, jv->recsz))
		return 0;
	if (!dread(jv, jv->mirr_lcn * jv->cluster + no * jv->recsz, r, jv->recsz) && !unfix(r, jv->recsz))
		return 0;
	return -EIO;
}

static int pow2(u64 x) { return x && !(x & (x - 1)); }

/* Clusters [@lcn, @lcn + @len) and [@l2, @l2 + @n2) share one. */
static int overlap(u64 lcn, u64 len, u64 l2, u64 n2)
{
	return lcn < l2 + n2 && l2 < lcn + len;
}

/*
 * Every run of $LogFile (where the session writes its slots, header and mark on every commit) lies inside the volume
 * (which lies inside the device: checked before) and not over the boot sectors, the first records of $MFT, the runs
 * record 0 gives $MFT (when it can be read) or $MFTMirr.  -ERANGE when one does not: the journal is refused and the
 * volume stays read-only (ngc_mount_pass), as a run that points elsewhere would have every commit overwrite it.
 */
static int lf_runs_safe(struct ngj_vol *jv, const struct ngj_run *lr, int n, u64 vol_clusters, u8 *r)
{
	struct ngj_run *mr = kmalloc(NGJ_MAXRUNS * sizeof(*mr), GFP_KERNEL);
	u64 boot = (8192 + jv->cluster - 1) / jv->cluster;
	u64 first = (16ULL * jv->recsz + jv->cluster - 1) / jv->cluster;
	u64 mirr = (4ULL * jv->recsz + jv->cluster - 1) / jv->cluster;
	int nm = 0, err = 0;
	u8 *a;

	if (!mr)
		return -ENOMEM;
	if (!read_rec(jv, 0, r) && (a = find_attr(r, jv->recsz, AT_DATA_T)) && a[8])
		nm = decode_runs(a, g32(a + 4), mr, NGJ_MAXRUNS);
	for (int i = 0; i < n && !err; i++) {
		u64 lcn = (u64)lr[i].lcn, len = (u64)lr[i].len;
		if (lr[i].lcn < 0)
			continue;
		if (lcn > vol_clusters || len > vol_clusters - lcn) {
			printk(KERN_ERR "journal: $LogFile run at cluster %llu (%llu clusters) is past the end of the volume (%llu clusters)\n",
			       lcn, len, vol_clusters);
			err = -ERANGE;
		} else if (overlap(lcn, len, 0, boot) || overlap(lcn, len, jv->mft_lcn, first) ||
			   overlap(lcn, len, jv->mirr_lcn, mirr)) {
			printk(KERN_ERR "journal: $LogFile run at cluster %llu (%llu clusters) lies over the boot sectors, $MFT or $MFTMirr\n",
			       lcn, len);
			err = -ERANGE;
		}
		for (int j = 0; j < nm && !err; j++)
			if (mr[j].lcn >= 0 && overlap(lcn, len, (u64)mr[j].lcn, (u64)mr[j].len)) {
				printk(KERN_ERR "journal: $LogFile run at cluster %llu (%llu clusters) lies over $MFT (cluster %llu)\n",
				       lcn, len, (u64)mr[j].lcn);
				err = -ERANGE;
			}
	}
	kfree(mr);
	return err;
}

int ngj_probe(void *osdev, u64 size, unsigned int devsec, struct ngj_vol *jv)
{
	u8 *bs = kmalloc(4096, GFP_KERNEL), *r = NULL, *a;
	int err = -EINVAL, spc;
	u64 vol_clusters;
	s8 cpr;
	memset(jv, 0, sizeof(*jv));
	jv->osdev = osdev;
	jv->size = size;
	jv->devsec = devsec;
	if (!bs)
		return -ENOMEM;
	if (!pow2(devsec) || devsec < 512 || devsec > 4096)
		goto out;
	if (dread(jv, 0, bs, devsec)) {
		err = -EIO;
		goto out;
	}
	if (memcmp(bs + 3, "NTFS    ", 8))
		goto out;
	jv->bps = g16(bs + 0x0b);
	spc = bs[0x0d];
	if (spc > 0x80)
		spc = spc >= 0xec ? 1 << (256 - spc) : 0;
	jv->cluster = jv->bps * spc;
	jv->mft_lcn = g64(bs + 0x30);
	jv->mirr_lcn = g64(bs + 0x38);
	cpr = (s8)bs[0x40];
	if (cpr > 0 && cpr <= 4)
		jv->recsz = cpr * jv->cluster;
	else if (cpr >= -12 && cpr <= -10)
		jv->recsz = 1u << -cpr;
	jv->serial = g64(bs + 0x48);
	if (!pow2(jv->bps) || jv->bps < devsec || jv->bps > 4096 || !pow2(jv->cluster) || jv->cluster > 2u << 20 ||
	    jv->recsz < 1024 || jv->recsz > 4096 || jv->recsz % devsec ||
	    jv->mft_lcn >= size / jv->cluster || jv->mirr_lcn >= size / jv->cluster)
		goto out;
	/* A volume that claims more sectors than its device has: nothing of it is written (ngc_mount_pass keeps it read-only). */
	if (g64(bs + 0x28) > size / jv->bps) {
		printk(KERN_ERR "journal: the boot sector says %llu sectors, the device has %llu: the volume is larger than its partition\n",
		       g64(bs + 0x28), size / jv->bps);
		err = -ERANGE;
		goto out;
	}
	jv->geom_ok = 1;
	vol_clusters = g64(bs + 0x28) * jv->bps / jv->cluster;
	r = kmalloc(jv->recsz, GFP_KERNEL);
	if (!r) {
		err = -ENOMEM;
		goto out;
	}
	if (read_rec(jv, 2, r)) {
		err = -EIO;
		goto out;
	}
	if (!(a = find_attr(r, jv->recsz, AT_DATA_T)) || !a[8])
		goto out;
	{
		struct ngj_run lr[NGJ_MAXRUNS];
		int n = decode_runs(a, g32(a + 4), lr, NGJ_MAXRUNS);
		u64 lfsize = g64(a + 0x30);
		if (n <= 0 || (jv->cluster > KJ_PAGE && jv->cluster % KJ_PAGE) || (jv->cluster < KJ_PAGE && KJ_PAGE % jv->cluster))
			goto out;
		/* @a points into @r, which the check reads record 0 into: the size is taken first. */
		err = lf_runs_safe(jv, lr, n, vol_clusters, r);
		if (err)
			goto out;
		err = -EINVAL;
		jv->lf_pages = lfsize / KJ_PAGE;
		jv->lf_size = lfsize;
		/*
		 * Runs in whole pages: a page must not straddle two runs (clusters below 4 KiB need contiguous runs).  With clusters
		 * below 4 KiB a run can end inside a page (format of 2026.12-1 and earlier sized $LogFile in clusters): the whole
		 * pages before that point are the journal's, the rest of $LogFile is not used.  The boot loader takes the same prefix
		 * (boot/freeldr/freeldr/lib/fs/ntfs.c).
		 */
		for (int i = 0; i < n && jv->next < NGJ_MAXRUNS; i++) {
			u64 vb = (u64)lr[i].vcn * jv->cluster, len = (u64)lr[i].len * jv->cluster;
			if (lr[i].lcn < 0)
				goto out;
			if (vb % KJ_PAGE)
				break;
			if (len >= KJ_PAGE) {
				jv->ext[jv->next].page = vb / KJ_PAGE;
				jv->ext[jv->next].npages = len / KJ_PAGE;
				jv->ext[jv->next].dev = (u64)lr[i].lcn * jv->cluster;
				jv->next++;
			}
			if (len % KJ_PAGE)
				break;
		}
		/* Only pages that are mapped from page 0 on, and at most 256 MiB of them. */
		{
			u64 covered = 0;
			for (int i = 0; i < jv->next && jv->ext[i].page == covered; i++)
				covered += jv->ext[i].npages;
			if (jv->lf_pages > covered)
				jv->lf_pages = covered;
			if (jv->lf_pages > 65536)
				jv->lf_pages = 65536;
		}
	}
	err = 0;
out:
	kfree(r);
	kfree(bs);
	return err;
}

static int lf_read(struct ngj_vol *jv, u64 page, void *buf)
{
	u64 dev;
	return kj_page_dev(jv->ext, jv->next, page, &dev) || dread(jv, dev, buf, KJ_PAGE) ? -EIO : 0;
}

static int lf_write(struct ngj_vol *jv, u64 page, void *buf)
{
	u64 dev;
	return kj_page_dev(jv->ext, jv->next, page, &dev) || dwrite(jv, dev, buf, KJ_PAGE) ? -EIO : 0;
}

/*
 * $Volume (record 3) and its $MFTMirr copy, read once for the write pass.  Everything that pass
 * does with the pair (the protective header's numbers and the bytes it writes) comes from this one
 * reading, so a read that fails in between cannot make the header and the writes disagree.
 */
struct vol_pair {
	u8 *r, *rp, *rm;	/* the rewritten primary (complete, fixed up), the primary and the mirror as read */
	int primary, mirror;	/* which copies to write */
	u16 usn_old, usn_new;	/* the primary's number on disk now, and the one r carries */
	int pok, dirty;		/* the primary checked out as read; the dirty flag was set in the copy used */
};

static void pair_free(struct vol_pair *p)
{
	kfree(p->r);
	kfree(p->rp);
	kfree(p->rm);
}

/*
 * Decides how to clear VOLUME_IS_DIRTY and make the two copies the same: a dirty primary is
 * rewritten clean, a primary whose update sequence does not check out is rebuilt from the mirror,
 * and a mirror that differs from the (new) primary is rewritten.  A primary that cannot be read is
 * not taken for a torn one: rebuilding it from the mirror could replace newer content, so that
 * returns -EIO (unknown, as a failed journal read) instead.  -EINVAL: no copy checks out, no
 * volume information, or no number in the primary's first sector.
 */
static int pair_read(struct ngj_vol *jv, struct vol_pair *p)
{
	u32 rs = jv->recsz;
	u64 po = jv->mft_lcn * jv->cluster + 3 * rs, mo = jv->mirr_lcn * jv->cluster + 3 * rs;
	int pok, mok, dirty;
	u8 *a;
	memset(p, 0, sizeof(*p));
	p->r = kmalloc(rs, GFP_KERNEL);
	p->rp = kmalloc(rs, GFP_KERNEL);
	p->rm = kmalloc(rs, GFP_KERNEL);
	if (!p->r || !p->rp || !p->rm)
		return -ENOMEM;
	if (dread(jv, po, p->rp, rs))
		return -EIO;
	memcpy(p->r, p->rp, rs);
	pok = !unfix(p->r, rs);
	mok = !dread(jv, mo, p->rm, rs);
	if (!pok) {
		if (!mok)
			return -EIO;
		memcpy(p->r, p->rm, rs);
		if (unfix(p->r, rs))
			return -EINVAL;
	}
	/* The primary's first sector, as the ownership check reads it. */
	if (kj_rec_usn(p->rp, jv->devsec, &p->usn_old))
		return -EINVAL;
	if (!(a = find_attr(p->r, rs, AT_VOLINFO_T)) || a[8] || g32(a + 0x10) < 12 || g16(a + 0x14) + 12u > g32(a + 4))
		return -EINVAL;
	a += g16(a + 0x14);
	dirty = (g16(a + 10) & VOL_DIRTY) != 0;
	p->pok = pok;
	p->dirty = dirty;
	p->primary = dirty || !pok;
	p->mirror = p->primary || !mok || memcmp(p->rp, p->rm, rs);
	p->usn_new = p->usn_old;
	if (p->primary) {
		a[10] &= ~VOL_DIRTY;
		refix(p->r, rs);
		p->usn_new = g16(p->r + g16(p->r + 4));
	}
	return 0;
}

/* Writes what pair_read() decided: the primary first and flushed, so a crash leaves at most one copy behind. */
static int pair_write(struct ngj_vol *jv, const struct vol_pair *p)
{
	u32 rs = jv->recsz;
	u64 po = jv->mft_lcn * jv->cluster + 3 * rs, mo = jv->mirr_lcn * jv->cluster + 3 * rs;
	if (p->primary && (dwrite(jv, po, p->r, rs) || ngos_dev_flush(jv->osdev)))
		return -EIO;
	if (p->mirror && (dwrite(jv, mo, p->primary ? p->r : p->rp, rs) || ngos_dev_flush(jv->osdev)))
		return -EIO;
	return 0;
}

/* Shows @len bytes at device offset @off (sector-aligned) through the read-only overlay. */
static int show_bytes(struct ngj_vol *jv, u64 off, const u8 *buf, u32 len)
{
	u8 *pg = kmalloc(KJ_PAGE, GFP_KERNEL);
	int err = pg ? 0 : -ENOMEM;
	while (!err && len) {
		u32 in = (u32)(off % KJ_PAGE), n = min_t(u32, len, KJ_PAGE - in);
		u8 mask = 0;
		memcpy(pg + in, buf, n);
		for (u32 s = in / 512; s < (in + n) / 512; s++)
			mask |= 1u << s;
		err = kshim_jnl_ro_page(jv->bdev, off / KJ_PAGE, mask, pg);
		off += n;
		buf += n;
		len -= n;
	}
	kfree(pg);
	return err;
}

/*
 * Read-only and check mounts: a recovery that stopped between the $Volume primary and its mirror
 * (clear_dirty) left two different copies, or one torn by the crash.  The core's $MFTMirr check
 * would then find errors before the write pass that finishes the job could run, on every mount.
 * Show the pair as that pass makes it consistent (the primary in both places, or the mirror when
 * the primary does not check out) and report it pending in jv->pair_pending.
 */
static int show_volume_pair(struct ngj_vol *jv)
{
	u32 rs = jv->recsz;
	u64 po = jv->mft_lcn * jv->cluster + 3 * rs, mo = jv->mirr_lcn * jv->cluster + 3 * rs;
	u8 *rp = kmalloc(rs, GFP_KERNEL), *rm = kmalloc(rs, GFP_KERNEL), *r = kmalloc(rs, GFP_KERNEL);
	int err = -ENOMEM, pok, mok;
	if (!rp || !rm || !r)
		goto out;
	err = -EIO;
	if (dread(jv, po, rp, rs) || dread(jv, mo, rm, rs))
		goto out;
	memcpy(r, rp, rs);
	pok = !unfix(r, rs);
	memcpy(r, rm, rs);
	mok = !unfix(r, rs);
	err = 0;
	if ((pok && mok && !memcmp(rp, rm, rs)) || (!pok && !mok))
		goto out;	/* consistent, or nothing to repair from (left to the core) */
	err = pok ? show_bytes(jv, mo, rp, rs) : show_bytes(jv, po, rm, rs);
	if (!err)
		jv->pair_pending = 1;
out:
	kfree(rp);
	kfree(rm);
	kfree(r);
	return err;
}

/* The update sequence number of $MFT record 3 ($Volume) as it is on disk (no fixup check: one sector is enough). */
static int vol_usn(struct ngj_vol *jv, u8 *buf, u16 *usn)
{
	u64 off = jv->mft_lcn * jv->cluster + 3 * jv->recsz, base = off & ~(u64)(jv->devsec - 1);
	if (dread(jv, base, buf, jv->devsec))
		return -EIO;
	return kj_rec_usn(buf + (off - base), jv->devsec - (size_t)(off - base), usn) ? -EINVAL : 0;
}

/*
 * Where $MFT:$BITMAP (record 0) and $Bitmap (record 6) are on the device, as ngc_jnl_bitmaps gives them to the in-place pass:
 * from the transaction's copy of the record when it holds the whole record, else from the volume.  -1 when not known (a
 * resident bitmap, runs in an extent record, too many runs): the replay then keeps no order around the bitmaps.
 */
static int replay_bitmaps(struct ngj_vol *jv, struct kj_rp *rp, struct kj_brange *bm)
{
	static const u32 rec[2] = { 0, 6 }, type[2] = { AT_BITMAP_T, AT_DATA_T };
	u8 *r = kmalloc(jv->recsz, GFP_KERNEL);
	struct ngj_run *runs = kmalloc_array(KJ_BM_MAX, sizeof(*runs), GFP_KERNEL);
	int n = 0;
	if (!r || !runs) {
		n = -1;
		goto out;
	}
	for (int k = 0; k < 2 && n >= 0; k++) {
		u64 off = jv->mft_lcn * jv->cluster + rec[k] * jv->recsz;
		u32 in = (u32)(off % KJ_PAGE), sm = ((1u << (jv->recsz / 512)) - 1) << (in / 512);
		u8 mask = 0;
		const u8 *pg = kshim_jnl_rp_page(rp, off / KJ_PAGE, &mask);
		u8 *a;
		int nr;
		if (pg && in + jv->recsz <= KJ_PAGE && (mask & sm) == sm) {
			memcpy(r, pg + in, jv->recsz);
			if (unfix(r, jv->recsz)) {
				n = -1;
				break;
			}
		} else if (read_rec(jv, rec[k], r)) {
			n = -1;
			break;
		}
		a = find_attr(r, jv->recsz, type[k]);
		if (!a || !a[8]) {
			n = -1;
			break;
		}
		nr = decode_runs(a, g32(a + 4), runs, KJ_BM_MAX);
		if (nr < 0 || n + nr > KJ_BM_MAX) {
			n = -1;
			break;
		}
		for (int i = 0; i < nr; i++) {
			if (runs[i].lcn < 0)
				continue;
			bm[n].off = (u64)runs[i].lcn * jv->cluster;
			bm[n].len = (u64)runs[i].len * jv->cluster;
			n++;
		}
	}
out:
	kfree(r);
	kfree(runs);
	return n;
}

/* The COMMITTED header being replayed and its stage extension (struct kj_hdrx), to record the rounds the replay completes. */
struct ngj_rounds {
	struct ngj_vol *jv;
	struct kj_hdr h;
	struct kj_hdrx hx;
};

/*
 * The stages of the transaction being replayed (struct kj_hdrx, after its own slots): when the extension belongs to this header
 * and every stage page checks out, the pages of the rounds the in-place pass had not completed go to @rp, in their order.
 * Returns how many; 0 when there are none or anything does not check out (the final pages are replayed alone, as before).
 */
static int replay_stages(struct ngj_vol *jv, const struct kj_hdr *h, const struct kj_hdrx *hx, struct kj_rp *rp, u8 *pg, u8 *dp)
{
	u64 first = (u64)h->ndesc + h->npages;
	u32 crc = 0, total, i;
	int n = 0;
	if (memcmp(hx->magic, KJ_HDRX_MAGIC, 8) || hx->seq != h->seq || hx->xcrc != kj_crc32(0, hx, offsetof(struct kj_hdrx, xcrc)) ||
	    !hx->nspages || hx->nspages >= (1u << 24) || hx->nsdesc != (hx->nspages + KJ_SDESC_PER_PAGE - 1) / KJ_SDESC_PER_PAGE ||
	    hx->done >= hx->nrounds)
		return 0;
	total = hx->nsdesc + hx->nspages;
	if (kj_slot_page(first + total - 1) >= jv->lf_pages)
		return 0;
	for (i = 0; i < total; i++) {
		if (lf_read(jv, kj_slot_page(first + i), pg))
			return 0;
		crc = kj_crc32(crc, pg, KJ_PAGE);
	}
	if (crc != hx->scrc) {
		printk(KERN_WARNING "journal: the stages of seq %llu do not check out: the final pages are replayed alone\n",
		       (unsigned long long)h->seq);
		return 0;
	}
	for (i = 0; i < hx->nspages; i++) {
		const struct kj_sdesc *sd = (const struct kj_sdesc *)dp + i % KJ_SDESC_PER_PAGE;
		if ((i % KJ_SDESC_PER_PAGE == 0 && lf_read(jv, kj_slot_page(first + i / KJ_SDESC_PER_PAGE), dp)) ||
		    lf_read(jv, kj_slot_page(first + hx->nsdesc + i), pg) || kj_crc32(0, pg, KJ_PAGE) != sd->crc || sd->blk >= jv->size / KJ_PAGE)
			return -1;
		if (sd->round <= hx->done)
			continue;
		if (kshim_jnl_rp_add_stage(rp, sd, pg))
			return -1;
		n++;
	}
	return n;
}

/* kshim_jnl_rp_apply: stage round @round is on the medium: the header says so (a replay cut after this resumes after it). */
static int replay_round_done(void *ctx, u32 round)
{
	struct ngj_rounds *rd = ctx;
	u8 *p = kzalloc(KJ_PAGE, GFP_KERNEL);
	int e;
	if (!p)
		return -ENOMEM;
	rd->hx.done = round;
	rd->hx.xcrc = kj_crc32(0, &rd->hx, offsetof(struct kj_hdrx, xcrc));
	memcpy(p, &rd->h, sizeof(rd->h));
	memcpy(p + KJ_HDRX_OFF, &rd->hx, sizeof(rd->hx));
	e = lf_write(rd->jv, KJ_HDR_PAGE, p);
	kfree(p);
	return e ? -EIO : 0;
}

/*
 * A volume whose dirty flag no journal of ours explains (another system's tool or driver set it:
 * ntfsresize, a check scheduled by chkdsk or FSCTL_MARK_VOLUME_DIRTY, an ntfs-3g session that did not end
 * cleanly).  The caller has decided it may be cleared (clean $LogFile, no other flags, consistency check
 * passed on the read-only view); this rewrites $Volume without the flag and its $MFTMirr copy the same, the
 * primary first.  Nothing is written unless the primary reads and checks out and has the flag set: a torn
 * primary is not rebuilt for a volume that never ran our journal.  Returns 0 or -errno (-EINVAL: nothing
 * to clear here).  A crash between the two writes leaves the copies different; the next mount's $MFTMirr
 * check then keeps the volume read-only until a checker repairs it.
 * @no_log: the volume's $LogFile cannot hold our journal (the probe refuses it); only $Volume is written here,
 * so the boot sector's geometry is all that is needed.
 */
int ngj_clear_foreign_dirty(void *osdev, u64 size, unsigned int devsec, int no_log)
{
	struct ngj_vol *jv = kmalloc(sizeof(*jv), GFP_KERNEL);
	struct vol_pair vp;
	int err;
	if (!jv)
		return -ENOMEM;
	err = ngj_probe(osdev, size, devsec, jv);
	if (err == -EINVAL && no_log && jv->geom_ok)
		err = 0;
	if (!err) {
		err = pair_read(jv, &vp);
		if (!err && (!vp.pok || !vp.dirty))
			err = -EINVAL;
		if (!err)
			err = pair_write(jv, &vp);
		pair_free(&vp);
	}
	kfree(jv);
	return err;
}

/*
 * A volume without a journal of ours whose $Volume copies differ only by VOLUME_IS_DIRTY and the update sequence number: what a
 * crash between the two writes of ngj_clear_foreign_dirty leaves (the primary cleared and flushed, the mirror not).  The core's
 * $MFTMirr check would keep such a volume read-only for good: nothing of ours repairs a mirror mismatch.  When the primary
 * checks out and both copies are the same record apart from that flag and the update sequence, the primary is the one to keep:
 * with @write it is written over the mirror (and flushed), otherwise it is shown in the mirror's place through the read-only
 * overlay (the caller's check pass then sees a consistent pair and goes on to the write pass).  Any other difference is left to
 * the core (read-only, as before).  1 when the pair was made (or shown) consistent, 0 when there was nothing to do or it is
 * not this case, -errno on a failed read or write.
 */
int ngj_foreign_pair(struct ngj_vol *jv, int write)
{
	u32 rs = jv->recsz;
	u64 po = jv->mft_lcn * jv->cluster + 3 * rs, mo = jv->mirr_lcn * jv->cluster + 3 * rs;
	u8 *rp = kmalloc(rs, GFP_KERNEL), *rm = kmalloc(rs, GFP_KERNEL), *a = kmalloc(rs, GFP_KERNEL), *b = kmalloc(rs, GFP_KERNEL);
	u8 *va, *vb;
	int err = -ENOMEM;
	u16 uo, uc;
	if (!rp || !rm || !a || !b)
		goto out;
	err = -EIO;
	if (dread(jv, po, rp, rs) || dread(jv, mo, rm, rs))
		goto out;
	err = 0;
	if (!memcmp(rp, rm, rs))
		goto out;
	memcpy(a, rp, rs);
	memcpy(b, rm, rs);
	if (unfix(a, rs) || unfix(b, rs))
		goto out;		/* a torn copy: not this case */
	uo = g16(a + 4);
	uc = g16(a + 6);
	if (uo != g16(b + 4) || uc != g16(b + 6))
		goto out;
	memset(a + uo, 0, 2u * uc);	/* the update sequence arrays differ by construction */
	memset(b + uo, 0, 2u * uc);
	va = find_attr(a, rs, AT_VOLINFO_T);
	vb = find_attr(b, rs, AT_VOLINFO_T);
	if (!va || !vb || va - a != vb - b || va[8] || g32(va + 0x10) < 12 || g16(va + 0x14) + 12u > g32(va + 4))
		goto out;
	va[g16(va + 0x14) + 10] &= ~VOL_DIRTY;
	vb[g16(vb + 0x14) + 10] &= ~VOL_DIRTY;
	if (memcmp(a, b, rs))
		goto out;		/* another difference: left to the core */
	if (write)
		err = dwrite(jv, mo, rp, rs) || ngos_dev_flush(jv->osdev) ? -EIO : 1;
	else
		err = show_bytes(jv, mo, rp, rs) ? -EIO : 1;
out:
	kfree(rp);
	kfree(rm);
	kfree(a);
	kfree(b);
	return err;
}

/* Runs one $MFT record 0 attribute can hold (a 4 KiB record of two-byte runs), for ngj_mft_pair. */
#define NGJ_MFT_RUNS 2048

/*
 * Attribute @type of the unfixed record @p maps every cluster the same attribute of @m maps, to the same place, and none of
 * its sizes is smaller: @p is @m grown (or the same).  For $DATA, *@lcn0 gets where @p's first run starts.  0 when not, or
 * when either does not decode.
 */
static int mft_attr_covers(u32 rs, u8 *p, u8 *m, u32 type, struct ngj_run *rp, struct ngj_run *rm, s64 *lcn0)
{
	u8 *a = find_attr(p, rs, type), *b = find_attr(m, rs, type);
	int np, nm, i = 0;
	if (!a || !b)
		return !a && !b && type != AT_DATA_T;
	if (a[8] != b[8])
		return 0;
	if (!a[8])
		return g32(a + 0x10) >= g32(b + 0x10);
	if (g64(a + 0x10) || g64(b + 0x10) || g64(a + 0x28) < g64(b + 0x28) || g64(a + 0x30) < g64(b + 0x30) ||
	    g64(a + 0x38) < g64(b + 0x38))
		return 0;
	np = decode_runs(a, g32(a + 4), rp, NGJ_MFT_RUNS);
	nm = decode_runs(b, g32(b + 4), rm, NGJ_MFT_RUNS);
	if (np <= 0 || nm < 0)
		return 0;
	if (lcn0)
		*lcn0 = rp[0].lcn;
	for (int k = 0; k < nm; k++) {
		s64 v = rm[k].vcn, end = rm[k].vcn + rm[k].len;
		if (rm[k].lcn < 0)
			return 0;
		while (v < end) {
			while (i < np && rp[i].vcn + rp[i].len <= v)
				i++;
			if (i == np || rp[i].vcn > v || rp[i].lcn < 0 || rp[i].lcn + (v - rp[i].vcn) != rm[k].lcn + (v - rm[k].vcn))
				return 0;
			v = min_t(s64, end, rp[i].vcn + rp[i].len);
		}
	}
	return 1;
}

/*
 * A volume without a journal of ours whose $MFT record 0 differs from its $MFTMirr copy.  Without a journal, record 0 is
 * written in place when $MFT grows, the record first and flushed, then the copy (ntfs_mirror_after_primary): a cut between
 * the two leaves the copy older, and the core's $MFTMirr check keeps the volume read-only for good.  Windows writes $MFT
 * over an unequal mirror when it mounts such a volume (measured: no message, the mirror equal afterwards).  Here the record
 * is kept only when both copies check out, both are in use, the record's $DATA and $BITMAP map everything the copy's map
 * (to the same clusters, sizes not smaller) and $DATA starts where the boot sector puts $MFT: the copy is then the same
 * record before a growth.  A copy that maps something the record does not (the record would lose records), a torn copy or
 * anything else is left to the core (read-only, as before).  With @write the record is written over the copy and flushed;
 * otherwise it is shown in the copy's place through the read-only overlay of @b, and the caller's consistency check decides
 * on that view.  1 when made (or shown) equal, 0 when there was nothing to do or it is not this case, -errno on a failed
 * read or write.
 */
int ngj_mft_pair(void *osdev, u64 size, unsigned int devsec, struct block_device *b, int write)
{
	struct ngj_vol *jv = kmalloc(sizeof(*jv), GFP_KERNEL);
	struct ngj_run *rp = NULL, *rm = NULL;
	u8 *p = NULL, *m = NULL, *a = NULL, *c = NULL;
	u64 po, mo;
	s64 lcn0 = -1;
	u32 rs;
	int err;
	if (!jv)
		return -ENOMEM;
	err = ngj_probe(osdev, size, devsec, jv);
	if (err == -ENOMEM)
		goto out;
	/*
	 * Only the boot sector's geometry is needed, checked again here: whatever the probe says about $LogFile (a $LogFile our
	 * journal cannot use is the case this is for).  A volume larger than its device or a $LogFile over its metadata (-ERANGE)
	 * stays read-only anyway; unreadable records (-EIO) are left alone.
	 */
	if (err == -ERANGE || err == -EIO || !pow2(jv->bps) || jv->bps < devsec || !pow2(jv->cluster) || jv->cluster > 2u << 20 ||
	    jv->recsz < 1024 || jv->recsz > 4096 || jv->recsz % devsec || jv->mft_lcn >= size / jv->cluster ||
	    jv->mirr_lcn >= size / jv->cluster) {
		err = 0;
		goto out;
	}
	rs = jv->recsz;
	po = jv->mft_lcn * jv->cluster;
	mo = jv->mirr_lcn * jv->cluster;
	err = -ENOMEM;
	p = kmalloc(rs, GFP_KERNEL);
	m = kmalloc(rs, GFP_KERNEL);
	a = kmalloc(rs, GFP_KERNEL);
	c = kmalloc(rs, GFP_KERNEL);
	rp = kmalloc_array(NGJ_MFT_RUNS, sizeof(*rp), GFP_KERNEL);
	rm = kmalloc_array(NGJ_MFT_RUNS, sizeof(*rm), GFP_KERNEL);
	if (!p || !m || !a || !c || !rp || !rm)
		goto out;
	err = -EIO;
	if (dread(jv, po, p, rs) || dread(jv, mo, m, rs))
		goto out;
	err = 0;
	if (!memcmp(p, m, rs))
		goto out;
	memcpy(a, p, rs);
	memcpy(c, m, rs);
	if (unfix(a, rs) || unfix(c, rs) || !(g16(a + 0x16) & 1) || !(g16(c + 0x16) & 1))
		goto out;
	if (!mft_attr_covers(rs, a, c, AT_DATA_T, rp, rm, &lcn0) || lcn0 != (s64)jv->mft_lcn ||
	    !mft_attr_covers(rs, a, c, AT_BITMAP_T, rp, rm, NULL))
		goto out;
	if (write) {
		err = dwrite(jv, mo, p, rs) || ngos_dev_flush(jv->osdev) ? -EIO : 1;
	} else {
		jv->bdev = b;
		err = show_bytes(jv, mo, p, rs) ? -EIO : 1;
	}
out:
	kfree(rp);
	kfree(rm);
	kfree(p);
	kfree(m);
	kfree(a);
	kfree(c);
	kfree(jv);
	return err;
}

/*
 * A volume without a journal of ours because its $LogFile cannot hold one (mkntfs makes it so with 512-byte clusters): records
 * 1-3 of $MFT ($MFTMirr, $LogFile, $Volume) and their $MFTMirr copies are two in-place writes each, so a power cut between them
 * leaves a pair unequal, and the core's $MFTMirr check then keeps the volume read-only on every mount.  Windows writes $MFT over
 * an unequal mirror when it mounts such a volume.  Here the primary is the copy the core reads and the consistency check sees:
 * when it is an intact record in use (update sequence checks out), it is written over its mirror copy (and flushed) with @write,
 * otherwise shown in the mirror's place through the read-only overlay of jv->bdev; the caller's check pass then checks the
 * volume as the primary has it, and only a volume that passes reaches the write pass.  A torn or unused primary is left to the
 * core (read-only, as before), also when its mirror copy is intact.
 * One writer per mirror sector at mount: record 0 is ngj_mft_pair's (on every volume without a journal of ours), records 1-3 of
 * a volume whose $LogFile cannot hold our journal are this function's; on a volume whose $LogFile can, record 3 is
 * ngj_foreign_pair's and this function is not called.  Returns the number of records made (or shown) equal, or -errno.
 */
int ngj_foreign_mirror(struct ngj_vol *jv, int write)
{
	u32 rs = jv->recsz;
	u8 *rp = kmalloc(rs, GFP_KERNEL), *rm = kmalloc(rs, GFP_KERNEL), *a = kmalloc(rs, GFP_KERNEL);
	int err = rp && rm && a ? 0 : -ENOMEM, n = 0;
	for (u32 no = 1; !err && no <= 3; no++) {
		u64 po = jv->mft_lcn * jv->cluster + (u64)no * rs, mo = jv->mirr_lcn * jv->cluster + (u64)no * rs;
		if (dread(jv, po, rp, rs) || dread(jv, mo, rm, rs)) {
			err = -EIO;
			break;
		}
		if (!memcmp(rp, rm, rs))
			continue;
		memcpy(a, rp, rs);
		if (unfix(a, rs) || !(g16(a + 0x16) & 1))
			continue;	/* a torn or unused primary: left to the core */
		if (write)
			err = dwrite(jv, mo, rp, rs) ? -EIO : 0;
		else
			err = show_bytes(jv, mo, rp, rs);
		if (!err)
			n++;
	}
	if (!err && n && write && ngos_dev_flush(jv->osdev))
		err = -EIO;
	kfree(rp);
	kfree(rm);
	kfree(a);
	return err ? err : n;
}

/*
 * Returns NGJ_NONE (no journal of ours: the caller's usual dirty-volume policy applies), NGJ_UNREAD
 * (the log or $Volume could not be read, or no memory: whether a journal is pending is unknown),
 * NGJ_CLEAN (consistent after an optional replay; dirty flag cleared when @write) or
 * NGJ_REPAIR (metadata went in place without the journal: needs a repair).
 * @repair: a repair was asked for (chkdsk /f): a header that says "needs repair" because of errors or in-place writes, and
 * holds no transaction left to replay, is recovered like a clean one (the caller checks the volume before it writes it).
 */
int ngj_recover(struct ngj_vol *jv, struct block_device *b, int write, int repair, u64 *seq)
{
	u8 *pg = kmalloc(KJ_PAGE, GFP_KERNEL), *dp = kmalloc(KJ_PAGE, GFP_KERNEL);
	struct kj_hdr h;
	struct ngj_rounds rd;
	/* What cannot be read is not "no journal": a transient failure must not let a mount go read-write. */
	int res = NGJ_UNREAD, was = 0, mark_done = 0;
	*seq = 0;
	jv->bdev = b;
	if (!pg || !dp)
		goto out;
	/*
	 * Restart pages in use (Windows, or anything else that wrote a log): not ours.  Two forms are ours: 0xff (the first 4 bytes),
	 * and OUR clean page (kj_rstr_fill: this volume's serial and $LogFile size), compared byte for byte - the one place where a
	 * page that is not 0xff counts as ours.  The journal writes such a page only while its header page is retired and its mark
	 * gone, and makes both pages 0xff again (flushed) before the mark or any header (the invariant at kj_rstr_dev in
	 * kshim_jnl.c): with our clean page there, there is nothing to replay, and the header page read below is retired.  Taking
	 * it as ours only lets the clean-close stamp below count, and that still needs $Volume's update sequence number to match
	 * (another system that wrote the volume changed it).  Any other content, a torn page included: NGJ_NONE, as before.
	 */
	for (u64 p = 0; p < 2; p++) {
		if (lf_read(jv, p, pg))
			goto out;
		if (g32(pg) != 0xffffffffu) {
			kj_rstr_fill(dp, jv->serial, jv->lf_size);
			if (memcmp(pg, dp, KJ_PAGE)) {
				jv->rstr_ours = 0;
				res = NGJ_NONE;
				goto out;
			}
			jv->rstr_ours = 1;
		}
	}
	/* The mark page: retired (0xff) or our mark; anything else is another system's log. */
	if (lf_read(jv, KJ_MARK_PAGE, pg))
		goto out;
	if (g32(pg) != 0xffffffffu) {
		if (!kj_mark_valid(pg, jv->serial)) {
			res = NGJ_NONE;
			goto out;
		}
		jv->mark = 1;
	}
	if (lf_read(jv, KJ_HDR_PAGE, pg))
		goto out;
	res = NGJ_NONE;
	memcpy(&h, pg, sizeof(h));
	memcpy(&rd.hx, pg + KJ_HDRX_OFF, sizeof(rd.hx));
	if (memcmp(h.magic, KJ_MAGIC, 8) && !jv->mark) {
		/* Retired: our clean-close stamp, and $Volume still carrying its number, says nothing wrote the volume since. */
		u16 susn, usn;
		if (kj_clean_valid(pg, jv->serial, &susn) && !vol_usn(jv, pg, &usn) && usn == susn) {
			jv->closed_clean = 1;
			printk(KERN_WARNING "journal: closed cleanly by this driver, nothing written since ($Volume usn %u)\n", usn);
		}
		goto out;
	}
	if (memcmp(h.magic, KJ_MAGIC, 8) || (h.version != KJ_VERSION && h.version != KJ_VERSION_AREA) ||
	    h.hdr_crc != kj_crc32(0, &h, offsetof(struct kj_hdr, hdr_crc)) ||
	    ((u64)h.serial_hi << 32 | h.serial_lo) != jv->serial || h.page_size != KJ_PAGE)
		goto out;
	*seq = h.seq;
	if (h.state == KJ_ST_UNJOURNALED || h.state == KJ_ST_ERRORS) {
		res = NGJ_REPAIR;
		printk(KERN_ERR "journal: %s (seq %llu): needs repair\n", h.state == KJ_ST_ERRORS ?
		       "the core reported errors in the last session" : "metadata was written in place without the journal",
		       (unsigned long long)h.seq);
		/*
		 * A repair asked for (chkdsk /f): such a header holds no transaction (kshim_jnl_mark_errors never writes it over
		 * one that is still to be replayed, and it is written without pages), so what is on the medium is all there is.
		 * Go on as for an active header with nothing to replay; the caller's consistency check of the volume decides
		 * whether the write pass may retire the header and clear the dirty flag.
		 */
		if (!repair || h.npages)
			goto out;
		printk(KERN_WARNING "journal: repair asked for: the header goes once the volume checks out\n");
		h.state = KJ_ST_ACTIVE;
		h.flags &= ~KJ_FL_ERRORS;
	}
	if (h.state != KJ_ST_ACTIVE && h.state != KJ_ST_COMMITTED)
		goto out;
	/*
	 * Written while the log was marked, and the mark is gone: another system reset or rewrote the log after our session, and
	 * may have written the volume.  Neither replay the header nor trust it for the dirty flag: the foreign-dirty path checks
	 * the volume as it is.
	 */
	if ((h.flags & KJ_FL_MARK) && !jv->mark) {
		jv->unmarked = 1;
		printk(KERN_WARNING "journal: header seq %llu state %u was written with the log marked and the mark is gone (another system wrote the log): ignored\n",
		       (unsigned long long)h.seq, h.state);
		goto out;
	}
	/*
	 * Ours only while $Volume still carries the number this header recorded (either side of the
	 * transaction's in-place pass).  Otherwise another driver wrote the volume after this header
	 * (the Linux core, for one, leaves an empty-looking $LogFile alone): neither replay the old
	 * transaction over its changes nor clear the dirty flag it may have set.
	 */
	{
		u16 usn;
		int e = vol_usn(jv, pg, &usn);
		if (e == -EIO) {
			res = NGJ_UNREAD;
			goto out;
		}
		if (e || (usn != h.vol_usn_new && usn != h.vol_usn_old)) {
			printk(KERN_WARNING "journal: header seq %llu state %u is older than the volume ($Volume usn %u, header %u/%u): ignored\n",
			       (unsigned long long)h.seq, h.state, usn, h.vol_usn_old, h.vol_usn_new);
			goto out;
		}
	}
	res = NGJ_CLEAN;
	jv->keep = !!(h.flags & KJ_FL_KEEP);
	if (h.state == KJ_ST_COMMITTED) {
		/* A retained transaction sits in the second slot area (version 3 only: an older driver would read the first). */
		u64 base = h.version == KJ_VERSION_AREA ? KJ_AREA_BASE + ((h.flags & KJ_FL_AREA1) ? KJ_AREA_SLOTS : 0) : 0;
		u32 crc = 0, total = h.ndesc + h.npages, i;
		int ok = h.npages && h.npages < (1u << 24) &&
			 h.ndesc == (h.npages + KJ_DESC_PER_PAGE - 1) / KJ_DESC_PER_PAGE &&
			 kj_slot_page(base + total - 1) < jv->lf_pages;
		for (i = 0; ok && i < total; i++) {
			if (lf_read(jv, kj_slot_page(base + i), pg)) {
				/* Unreadable, not torn: the transaction may be half in place, keep the evidence. */
				res = NGJ_REPAIR;
				goto out;
			}
			crc = kj_crc32(crc, pg, KJ_PAGE);
		}
		if (ok && crc == h.payload_crc) {
			/*
			 * Written: the pages are collected and go in place through the in-place pass's own order (bits set first, the
			 * groups the descriptors name, freed records, bits cleared last, a flush between), so that a power cut inside the
			 * replay leaves what a cut inside the pass could have left.  Without the memory for that the write pass does not
			 * replay at all (NGJ_UNREAD: nothing is written, the transaction stays for a later mount): a replay page after
			 * page would give up that order.
			 */
			struct kj_rp *rp = write ? kshim_jnl_rp_begin(h.npages) : NULL;
			if (write && !rp) {
				res = NGJ_UNREAD;
				goto out;
			}
			for (i = 0; i < h.npages; i++) {
				const struct kj_desc *d = (const struct kj_desc *)dp + i % KJ_DESC_PER_PAGE;
				if ((i % KJ_DESC_PER_PAGE == 0 && lf_read(jv, kj_slot_page(base + i / KJ_DESC_PER_PAGE), dp)) ||
				    lf_read(jv, kj_slot_page(base + h.ndesc + i), pg) || kj_crc32(0, pg, KJ_PAGE) != d->crc) {
					res = NGJ_REPAIR;
					goto out;
				}
				if (!write) {
					if (kshim_jnl_ro_page(jv->bdev, d->blk, d->mask, pg)) {
						res = NGJ_REPAIR;
						goto out;
					}
					continue;
				}
				if (rp) {
					int beyond = d->blk > jv->size / KJ_PAGE;
					for (int s = 0; s < 8 && !beyond; s++)
						beyond = (d->mask & (1u << s)) && d->blk * KJ_PAGE + (s + 1) * 512 > jv->size;
					if (beyond) {
						kshim_jnl_rp_free(rp);
						res = NGJ_REPAIR;
						goto out;
					}
					if (!kshim_jnl_rp_add(rp, d, pg))
						continue;
					kshim_jnl_rp_free(rp);
					res = NGJ_UNREAD;	/* no memory: as above */
					goto out;
				}
			}
			if (rp) {
				struct kj_brange *bm = kmalloc_array(KJ_BM_MAX, sizeof(*bm), GFP_KERNEL);
				int nbm = bm ? replay_bitmaps(jv, rp, bm) : -1, e, ns;
				rd.jv = jv;
				rd.h = h;
				ns = h.version == KJ_VERSION ? replay_stages(jv, &h, &rd.hx, rp, pg, dp) : 0;
				if (ns < 0) {
					kshim_jnl_rp_drop_stages(rp);	/* a stage page unreadable after all: the final pages alone */
					ns = 0;
				}
				if (ns)
					printk(KERN_WARNING "journal: the in-place pass had %u of %u rounds done: %d stage pages of the others replayed first\n",
					       rd.hx.done, rd.hx.nrounds, ns);
				e = kshim_jnl_rp_apply(jv->bdev, rp, bm, nbm, replay_round_done, &rd, ns ? rd.hx.done : 0);
				kfree(bm);
				kshim_jnl_rp_free(rp);
				if (e == -EINVAL) {
					/* not in ascending order: no driver's commit wrote it this way; not replayed unordered either */
					printk(KERN_ERR "journal: the committed transaction seq %llu is not in block order: needs repair\n",
					       (unsigned long long)h.seq);
					res = NGJ_REPAIR;
					goto out;
				}
				if (e) {
					res = NGJ_REPAIR;
					goto out;
				}
				printk(KERN_WARNING "journal: replayed in the in-place order (%s)\n",
				       nbm < 0 ? "bitmap places unknown: no order around them" : "bits set first, cleared last");
			}
			if (write && ngos_dev_flush(jv->osdev)) {
				res = NGJ_REPAIR;
				goto out;
			}
			jv->replayed = h.npages;
		} else {
			jv->torn = 1;
		}
	}
	if (h.flags & KJ_FL_ERRORS) {
		/* The transaction is in place (or shown), but the core found errors in that session. */
		res = NGJ_REPAIR;
		printk(KERN_ERR "journal: seq %llu: the core reported errors in the last session: needs repair\n",
		       (unsigned long long)h.seq);
		/* A repair asked for: as above, the consistency check of the volume (with the transaction shown) decides. */
		if (!repair)
			goto out;
		res = NGJ_CLEAN;
	}
	if (!write && !jv->replayed) {
		/* With a transaction shown the overlay holds its $Volume pages: the write pass repairs the pair. */
		int e = show_volume_pair(jv);
		if (e) {
			res = NGJ_UNREAD;
			goto out;
		}
	}
	if (write) {
		/*
		 * Clearing the dirty flag rewrites $Volume, which moves its update sequence number on, before
		 * the header is retired.  So that a crash in between does not leave a header that no longer
		 * matches (and a dirty volume nobody recovers), the header first says ACTIVE for the number
		 * on disk now and the one the prepared rewrite carries (for a torn primary rebuilt from the
		 * mirror, the mirror's successor, not the torn sector's).  Only when the primary is rewritten:
		 * a header naming a number nothing writes would match the first write of another driver.
		 */
		struct vol_pair vp;
		int e = pair_read(jv, &vp);
		if (e) {
			res = e == -EIO || e == -ENOMEM ? NGJ_UNREAD : NGJ_REPAIR;
			pair_free(&vp);
			goto out;
		}
		was = vp.primary;
		if (was) {
			struct kj_hdr a = h;
			a.state = KJ_ST_ACTIVE;
			a.version = KJ_VERSION;
			a.flags &= ~KJ_FL_AREA1;
			a.npages = a.ndesc = a.payload_crc = 0;
			a.vol_usn_old = vp.usn_old;
			a.vol_usn_new = vp.usn_new;
			a.hdr_crc = kj_crc32(0, &a, offsetof(struct kj_hdr, hdr_crc));
			memset(pg, 0, KJ_PAGE);
			memcpy(pg, &a, sizeof(a));
			if (lf_write(jv, KJ_HDR_PAGE, pg) || ngos_dev_flush(jv->osdev)) {
				res = NGJ_REPAIR;
				pair_free(&vp);
				goto out;
			}
		}
		e = pair_write(jv, &vp);
		pair_free(&vp);
		if (e) {
			res = NGJ_REPAIR;
			goto out;
		}
		jv->cleared_dirty = was;
		/* The header and the mark retired in one window: everything above is durable, either one left behind means nothing to replay. */
		memset(pg, 0xff, KJ_PAGE);
		if (lf_write(jv, KJ_HDR_PAGE, pg) || (jv->mark && lf_write(jv, KJ_MARK_PAGE, pg)) || ngos_dev_flush(jv->osdev))
			res = NGJ_REPAIR;
		mark_done = 1;
	}
	if (jv->pair_pending)
		printk(KERN_WARNING "journal: $Volume and its $MFTMirr copy differ (recovery interrupted): shown repaired until a read-write mount writes it\n");
	printk(KERN_WARNING "journal: found seq %llu state %u: %s%s, dirty flag %s\n",
	       (unsigned long long)h.seq, h.state,
	       jv->replayed ? "replayed a committed transaction" : jv->torn ? "transaction not committed (ignored)" : "nothing to replay",
	       write ? "" : " (read-only mount: shown through the overlay, not written)", was ? "cleared" : write ? "was clear" : "not touched");
	if (jv->replayed)
		printk(KERN_WARNING "journal: replayed %u pages\n", jv->replayed);
out:
	/*
	 * Our mark with nothing (more) to act on (no header, a torn or ignored one, nothing to replay): a read-only view shows the
	 * page retired, so the core's own $LogFile check finds the log empty, and the caller runs the write pass, which clears it
	 * here.  A volume that needs a repair keeps it: it is not written at all.
	 */
	if (jv->mark && !mark_done && pg && (res == NGJ_NONE || res == NGJ_CLEAN)) {
		u64 dev;
		memset(pg, 0xff, KJ_PAGE);
		if (write ? lf_write(jv, KJ_MARK_PAGE, pg) || ngos_dev_flush(jv->osdev) :
		    kj_page_dev(jv->ext, jv->next, KJ_MARK_PAGE, &dev) || show_bytes(jv, dev, pg, KJ_PAGE))
			res = NGJ_UNREAD;
		else if (write)
			printk(KERN_WARNING "journal: the log mark of a session with nothing to replay was cleared\n");
	}
	kfree(pg);
	kfree(dp);
	return res;
}
