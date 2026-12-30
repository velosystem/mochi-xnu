/*
 * Mochi: ext4 for XNU. Blocks, inodes, extents and directories.
 *
 * Metadata goes through the device vnode's buffer cache as delayed writes.
 * There is no journaling: like ext2, a crash while mounted for writing needs
 * e2fsck. A volume whose journal needs replay is only mounted read-only.
 */
#include <sys/errno.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/malloc.h>
#include <libkern/libkern.h>
#include "ext4.h"

/* ---- CRC-32C ------------------------------------------------------------ */

uint32_t
e4_crc32c(uint32_t crc, const void *buf, size_t len)
{
	static uint32_t table[256];
	static bool ready;
	const uint8_t *p = buf;

	if (!ready) {           /* any racing caller computes the same table */
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++) {
				c = (c >> 1) ^ (0x82F63B78u & -(c & 1));
			}
			table[i] = c;
		}
		__asm__ volatile ("" ::: "memory");
		ready = true;
	}
	while (len--) {
		crc = table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
	}
	return crc;
}

/* ---- Buffers -------------------------------------------------------------- */

static daddr64_t
devblk(struct e4_mount *m, uint64_t blk)
{
	return (daddr64_t)(blk * m->dbpb);
}

int
e4_bread(struct e4_mount *m, uint64_t blk, buf_t *bpp)
{
	int error;

	*bpp = NULL;
	if (blk == 0 || blk >= m->nblocks) {
		/* Block 0 never holds anything but the superblock. */
		printf("ext4: bad block number %llu\n", blk);
		return EIO;
	}
	error = (int)buf_meta_bread(m->devvp, devblk(m, blk), m->bs, NOCRED, bpp);
	if (error) {
		if (*bpp) {
			buf_brelse(*bpp);
		}
		*bpp = NULL;
	}
	return error;
}

/* A zeroed buffer for a block that is about to be written for the first time. */
buf_t
e4_getblk(struct e4_mount *m, uint64_t blk)
{
	buf_t bp = buf_getblk(m->devvp, devblk(m, blk), m->bs, 0, 0, BLK_META);
	buf_clear(bp);
	return bp;
}

/* Drops a cached metadata block, so that it cannot be written over new data. */
static void
forget_block(struct e4_mount *m, uint64_t blk)
{
	buf_t bp = buf_getblk(m->devvp, devblk(m, blk), m->bs, 0, 0, BLK_META | BLK_ONLYVALID);
	if (bp) {
		buf_markinvalid(bp);
		buf_brelse(bp);
	}
}

/* Zeroes a data block on disk, and leaves nothing about it in the cache. */
static int
zero_block(struct e4_mount *m, uint64_t blk)
{
	buf_t bp = e4_getblk(m, blk);
	buf_markinvalid(bp);
	return (int)buf_bwrite(bp);
}

/* ---- Superblock and group descriptors -------------------------------------- */

#define GD64(m) ((m)->dsize >= 64)
#define GD_GET(m, g, f, shift) \
	((uint64_t)(g)->f##_lo | (GD64(m) ? (uint64_t)(g)->f##_hi << (shift) : 0))
#define GD_SET(m, g, f, v, type) do {                                          \
	uint64_t v_ = (v);                                                     \
	(g)->f##_lo = (type)v_;                                                \
	if (GD64(m)) (g)->f##_hi = (type)(v_ >> (8 * sizeof(type)));           \
} while (0)

static uint16_t
gd_csum(struct e4_mount *m, uint32_t group)
{
	struct e4_gd g = m->gd[group];
	g.bg_checksum = 0;
	uint32_t c = e4_crc32c(m->seed, &group, 4);
	return (uint16_t)e4_crc32c(c, &g, m->dsize);
}

/* Writes one descriptor back to its block. Call with `alloc` held. */
static int
gd_write(struct e4_mount *m, uint32_t group)
{
	uint32_t per = m->bs / m->dsize;
	buf_t bp;
	int error;

	if (m->csum) {
		m->gd[group].bg_checksum = gd_csum(m, group);
	}
	error = e4_bread(m, m->sb.s_first_data_block + 1 + group / per, &bp);
	if (error) {
		return error;
	}
	memcpy((void *)(buf_dataptr(bp) + (group % per) * m->dsize), &m->gd[group], m->dsize);
	buf_bdwrite(bp);
	m->sb_dirty = true;
	return 0;
}

int
e4_write_super(struct e4_mount *m, bool wait)
{
	struct timeval tv;
	buf_t bp;
	int error;

	/* The superblock is at byte 1024: in block 0, or it is block 1. */
	uint32_t blk = m->bs == 1024 ? 1 : 0;
	uint32_t off = m->bs == 1024 ? 0 : 1024;

	lck_mtx_lock(&m->alloc);
	microtime(&tv);
	m->sb.s_wtime = (uint32_t)tv.tv_sec;
	if (m->csum) {
		m->sb.s_checksum = e4_crc32c(~0u, &m->sb, offsetof(struct e4_super, s_checksum));
	}
	error = (int)buf_meta_bread(m->devvp, devblk(m, blk), m->bs, NOCRED, &bp);
	if (error) {
		buf_brelse(bp);
	} else {
		memcpy((void *)(buf_dataptr(bp) + off), &m->sb, sizeof(m->sb));
		m->sb_dirty = false;
		if (wait) {
			error = (int)buf_bwrite(bp);
		} else {
			buf_bdwrite(bp);
		}
	}
	lck_mtx_unlock(&m->alloc);
	return error;
}

/* Reads and checks the superblock and descriptors. The caller sets devvp. */
int
e4_load(struct e4_mount *m)
{
	struct e4_super *sb = &m->sb;
	buf_t bp = NULL;
	int error;

	m->bs = 4096;           /* any size that covers byte 1024 to 2048 */
	m->dbpb = 8;
	error = (int)buf_meta_bread(m->devvp, 0, 4096, NOCRED, &bp);
	if (error == 0) {
		memcpy(sb, (void *)(buf_dataptr(bp) + 1024), sizeof(*sb));
	}
	if (bp) {
		buf_markinvalid(bp);
		buf_brelse(bp);
	}
	if (error) {
		return error;
	}

	if (sb->s_magic != E4_MAGIC) {
		return EINVAL;
	}
	if (sb->s_rev_level < 1 || sb->s_log_block_size > 2 ||
	    !(sb->s_feature_incompat & E4_INCOMPAT_FILETYPE) ||
	    !(sb->s_feature_incompat & E4_INCOMPAT_EXTENTS) ||
	    (sb->s_feature_incompat & ~E4_INCOMPAT_SUPPORTED)) {
		printf("ext4: unsupported features (incompat 0x%x, block size %u)\n",
		    sb->s_feature_incompat, 1024u << (sb->s_log_block_size & 7));
		return EINVAL;
	}
	m->bs = 1024u << sb->s_log_block_size;
	m->dbpb = m->bs / 512;
	m->isize = sb->s_inode_size;
	m->dsize = (sb->s_feature_incompat & E4_INCOMPAT_64BIT) ? sb->s_desc_size : 32;
	m->csum = sb->s_feature_ro_compat & E4_RO_METADATA_CSUM;
	m->nblocks = sb->s_blocks_lo;
	if (sb->s_feature_incompat & E4_INCOMPAT_64BIT) {
		m->nblocks |= (uint64_t)sb->s_blocks_hi << 32;
	}
	if (m->isize < 128 || m->isize > 1024 || m->isize > m->bs || !powerof2(m->isize) ||
	    (m->dsize != 32 && m->dsize != 64) ||
	    sb->s_blocks_per_group == 0 || sb->s_blocks_per_group > m->bs * 8 ||
	    sb->s_inodes_per_group == 0 || sb->s_inodes_per_group > m->bs * 8 ||
	    sb->s_first_data_block != (m->bs == 1024) ||
	    m->nblocks <= sb->s_first_data_block || m->nblocks > (1ull << 48)) {
		printf("ext4: bad superblock\n");
		return EINVAL;
	}
	if (m->csum && sb->s_checksum != e4_crc32c(~0u, sb, offsetof(struct e4_super, s_checksum))) {
		printf("ext4: bad superblock checksum\n");
		return EINVAL;
	}
	m->seed = (sb->s_feature_incompat & E4_INCOMPAT_CSUM_SEED) ?
	    sb->s_checksum_seed : e4_crc32c(~0u, sb->s_uuid, 16);

	uint64_t ngroups = howmany(m->nblocks - sb->s_first_data_block, sb->s_blocks_per_group);
	if (ngroups > 65536 ||
	    (uint64_t)sb->s_inodes_count != ngroups * sb->s_inodes_per_group) {
		printf("ext4: %llu groups is not supported\n", ngroups);
		return EINVAL;
	}
	m->ngroups = (uint32_t)ngroups;
	m->gd = kalloc_data(m->ngroups * sizeof(struct e4_gd), Z_WAITOK | Z_ZERO);

	uint32_t per = m->bs / m->dsize;
	for (uint32_t g = 0; g < m->ngroups; g++) {
		if (g % per == 0) {
			if (bp && g) {
				buf_brelse(bp);
			}
			error = e4_bread(m, sb->s_first_data_block + 1 + g / per, &bp);
			if (error) {
				return error;
			}
		}
		memcpy(&m->gd[g], (void *)(buf_dataptr(bp) + (g % per) * m->dsize), m->dsize);
		if (m->csum && m->gd[g].bg_checksum != gd_csum(m, g)) {
			printf("ext4: bad checksum on group %u\n", g);
			error = EINVAL;
			break;
		}
	}
	buf_brelse(bp);
	return error;
}

/* ---- Bitmaps --------------------------------------------------------------- */

static uint64_t
group_first(struct e4_mount *m, uint32_t g)
{
	return m->sb.s_first_data_block + (uint64_t)g * m->sb.s_blocks_per_group;
}

static uint32_t
group_nblocks(struct e4_mount *m, uint32_t g)
{
	return (uint32_t)MIN(m->nblocks - group_first(m, g), m->sb.s_blocks_per_group);
}

static bool
group_has_super(struct e4_mount *m, uint32_t g)
{
	if (g <= 1 || !(m->sb.s_feature_ro_compat & E4_RO_SPARSE_SUPER)) {
		return true;
	}
	static const uint32_t bases[3] = { 3, 5, 7 };
	for (int i = 0; i < 3; i++) {
		for (uint64_t p = bases[i]; p <= g; p *= bases[i]) {
			if (p == g) {
				return true;
			}
		}
	}
	return false;
}

static void
mark_range(struct e4_mount *m, uint8_t *map, uint32_t g, uint64_t blk, uint64_t count)
{
	uint64_t first = group_first(m, g), n = group_nblocks(m, g);
	for (; count; count--, blk++) {
		if (blk >= first && blk < first + n) {
			setbit(map, blk - first);
		}
	}
}

/* Builds the bitmap of a group that mke2fs left uninitialized. */
static void
init_block_bitmap(struct e4_mount *m, uint32_t g, uint8_t *map)
{
	uint32_t itable = (uint32_t)howmany((uint64_t)m->sb.s_inodes_per_group * m->isize, m->bs);

	memset(map, 0, m->bs);
	if (group_has_super(m, g)) {
		uint32_t gdt = howmany(m->ngroups, m->bs / m->dsize) + m->sb.s_reserved_gdt_blocks;
		mark_range(m, map, g, group_first(m, g), 1 + gdt);
	}
	/* With flex_bg, any group's tables may be in this one. */
	for (uint32_t i = 0; i < m->ngroups; i++) {
		struct e4_gd *gd = &m->gd[i];
		mark_range(m, map, g, GD_GET(m, gd, bg_block_bitmap, 32), 1);
		mark_range(m, map, g, GD_GET(m, gd, bg_inode_bitmap, 32), 1);
		mark_range(m, map, g, GD_GET(m, gd, bg_inode_table, 32), itable);
	}
	for (uint32_t i = group_nblocks(m, g); i < m->bs * 8; i++) {
		setbit(map, i);
	}
}

/* Reads a group's block or inode bitmap. Call with `alloc` held. */
static int
bitmap_read(struct e4_mount *m, uint32_t g, bool inodes, buf_t *bpp)
{
	struct e4_gd *gd = &m->gd[g];
	uint64_t blk = inodes ? GD_GET(m, gd, bg_inode_bitmap, 32) : GD_GET(m, gd, bg_block_bitmap, 32);
	uint16_t uninit = inodes ? E4_BG_INODE_UNINIT : E4_BG_BLOCK_UNINIT;
	uint32_t nbytes = (inodes ? m->sb.s_inodes_per_group : m->sb.s_blocks_per_group) / 8;

	if (gd->bg_flags & uninit) {
		if (blk == 0 || blk >= m->nblocks) {
			return EIO;
		}
		buf_t bp = e4_getblk(m, blk);
		uint8_t *map = (uint8_t *)buf_dataptr(bp);
		if (inodes) {
			memset(map + nbytes, 0xff, m->bs - nbytes);
		} else {
			init_block_bitmap(m, g, map);
		}
		*bpp = bp;
		return 0;
	}

	int error = e4_bread(m, blk, bpp);
	if (error == 0 && m->csum) {
		uint32_t c = e4_crc32c(m->seed, (void *)buf_dataptr(*bpp), nbytes);
		uint32_t want = inodes ?
		    gd->bg_inode_csum_lo | (GD64(m) ? (uint32_t)gd->bg_inode_csum_hi << 16 : 0) :
		    gd->bg_block_csum_lo | (GD64(m) ? (uint32_t)gd->bg_block_csum_hi << 16 : 0);
		if (want != (GD64(m) ? c : (c & 0xffff))) {
			printf("ext4: bad %s bitmap checksum in group %u\n", inodes ? "inode" : "block", g);
			buf_brelse(*bpp);
			*bpp = NULL;
			error = EIO;
		}
	}
	return error;
}

/* Releases a changed bitmap and updates the group's checksums and flags. */
static int
bitmap_write(struct e4_mount *m, uint32_t g, bool inodes, buf_t bp)
{
	struct e4_gd *gd = &m->gd[g];
	uint32_t nbytes = (inodes ? m->sb.s_inodes_per_group : m->sb.s_blocks_per_group) / 8;

	if (m->csum) {
		uint32_t c = e4_crc32c(m->seed, (void *)buf_dataptr(bp), nbytes);
		if (inodes) {
			gd->bg_inode_csum_lo = (uint16_t)c;
			gd->bg_inode_csum_hi = GD64(m) ? (uint16_t)(c >> 16) : 0;
		} else {
			gd->bg_block_csum_lo = (uint16_t)c;
			gd->bg_block_csum_hi = GD64(m) ? (uint16_t)(c >> 16) : 0;
		}
	}
	gd->bg_flags &= ~(inodes ? E4_BG_INODE_UNINIT : E4_BG_BLOCK_UNINIT);
	buf_bdwrite(bp);
	return gd_write(m, g);
}

static void
sb_add_free_blocks(struct e4_mount *m, int64_t delta)
{
	uint64_t f = m->sb.s_free_blocks_lo | (uint64_t)m->sb.s_free_blocks_hi << 32;
	f += delta;
	m->sb.s_free_blocks_lo = (uint32_t)f;
	m->sb.s_free_blocks_hi = (uint32_t)(f >> 32);
}

/* Allocates 1 to `want` contiguous blocks, as near after `goal` as possible. */
static int
balloc(struct e4_mount *m, uint64_t goal, uint32_t want, uint64_t *blk, uint32_t *got)
{
	int error = ENOSPC;

	if (goal < m->sb.s_first_data_block || goal >= m->nblocks) {
		goal = m->sb.s_first_data_block;
	}
	uint32_t g0 = (uint32_t)((goal - m->sb.s_first_data_block) / m->sb.s_blocks_per_group);
	uint32_t start = (uint32_t)((goal - m->sb.s_first_data_block) % m->sb.s_blocks_per_group);

	lck_mtx_lock(&m->alloc);
	/* One extra pass, for the part of the first group before the goal. */
	for (uint32_t i = 0; i <= m->ngroups; i++, start = 0) {
		uint32_t g = (g0 + i) % m->ngroups;
		struct e4_gd *gd = &m->gd[g];
		uint32_t nfree = (uint32_t)GD_GET(m, gd, bg_free_blocks, 16);
		uint32_t n = group_nblocks(m, g), bit, len = 0;
		buf_t bp;

		if (nfree == 0) {
			continue;
		}
		if ((error = bitmap_read(m, g, false, &bp)) != 0) {
			break;
		}
		uint8_t *map = (uint8_t *)buf_dataptr(bp);
		for (bit = start; bit < n; bit++) {
			if ((bit & 7) == 0 && map[bit / 8] == 0xff) {
				bit += 7;
				continue;
			}
			if (isclr(map, bit)) {
				break;
			}
		}
		if (bit >= n) {
			/*
			 * Nothing here after the goal. The release is safe even
			 * for a bitmap just made up: it is still marked uninit.
			 */
			if (gd->bg_flags & E4_BG_BLOCK_UNINIT) {
				buf_markinvalid(bp);
			}
			buf_brelse(bp);
			error = ENOSPC;
			continue;
		}
		while (len < want && len < nfree && bit + len < n && isclr(map, bit + len)) {
			setbit(map, bit + len);
			len++;
		}
		GD_SET(m, gd, bg_free_blocks, nfree - len, uint16_t);
		sb_add_free_blocks(m, -(int64_t)len);
		error = bitmap_write(m, g, false, bp);
		*blk = group_first(m, g) + bit;
		*got = len;
		break;
	}
	lck_mtx_unlock(&m->alloc);
	return error;
}

static int
bfree(struct e4_mount *m, uint64_t blk, uint32_t count)
{
	int error = 0;

	if (blk <= m->sb.s_first_data_block || blk + count > m->nblocks) {
		printf("ext4: freeing bad blocks %llu+%u\n", blk, count);
		return EIO;
	}
	lck_mtx_lock(&m->alloc);
	while (count > 0 && error == 0) {
		uint32_t g = (uint32_t)((blk - m->sb.s_first_data_block) / m->sb.s_blocks_per_group);
		uint32_t bit = (uint32_t)((blk - m->sb.s_first_data_block) % m->sb.s_blocks_per_group);
		uint32_t n = MIN(count, m->sb.s_blocks_per_group - bit), freed = 0;
		struct e4_gd *gd = &m->gd[g];
		buf_t bp;

		if ((error = bitmap_read(m, g, false, &bp)) != 0) {
			break;
		}
		uint8_t *map = (uint8_t *)buf_dataptr(bp);
		for (uint32_t i = 0; i < n; i++) {
			if (isset(map, bit + i)) {
				clrbit(map, bit + i);
				freed++;
			}
		}
		if (freed != n) {
			printf("ext4: %u of blocks %llu+%u were already free\n", n - freed, blk, n);
		}
		GD_SET(m, gd, bg_free_blocks, GD_GET(m, gd, bg_free_blocks, 16) + freed, uint16_t);
		sb_add_free_blocks(m, freed);
		error = bitmap_write(m, g, false, bp);
		blk += n;
		count -= n;
	}
	lck_mtx_unlock(&m->alloc);
	return error;
}

int
e4_ialloc(struct e4_mount *m, uint32_t parent, bool dir, uint32_t *ino)
{
	const uint32_t ipg = m->sb.s_inodes_per_group;
	uint32_t g0 = (parent - 1) / ipg;
	int error = ENOSPC;

	lck_mtx_lock(&m->alloc);
	for (uint32_t i = 0; i < m->ngroups; i++) {
		uint32_t g = (g0 + i) % m->ngroups;
		struct e4_gd *gd = &m->gd[g];
		uint32_t nfree = (uint32_t)GD_GET(m, gd, bg_free_inodes, 16);
		/* The first inodes of the volume are reserved. */
		uint32_t bit = g == 0 ? m->sb.s_first_ino - 1 : 0;
		buf_t bp;

		if (nfree == 0) {
			continue;
		}
		if ((error = bitmap_read(m, g, true, &bp)) != 0) {
			break;
		}
		uint8_t *map = (uint8_t *)buf_dataptr(bp);
		while (bit < ipg && isset(map, bit)) {
			bit++;
		}
		if (bit >= ipg) {
			buf_brelse(bp);
			error = ENOSPC;
			continue;
		}
		setbit(map, bit);
		GD_SET(m, gd, bg_free_inodes, nfree - 1, uint16_t);
		if (dir) {
			GD_SET(m, gd, bg_used_dirs, GD_GET(m, gd, bg_used_dirs, 16) + 1, uint16_t);
		}
		/* itable_unused counts never-used inodes at the end of the table. */
		if (gd->bg_flags & E4_BG_INODE_UNINIT) {
			GD_SET(m, gd, bg_itable_unused, ipg, uint16_t);
		}
		if (ipg - (uint32_t)GD_GET(m, gd, bg_itable_unused, 16) <= bit) {
			GD_SET(m, gd, bg_itable_unused, ipg - bit - 1, uint16_t);
		}
		m->sb.s_free_inodes--;
		error = bitmap_write(m, g, true, bp);
		*ino = g * ipg + bit + 1;
		break;
	}
	lck_mtx_unlock(&m->alloc);
	return error;
}

int
e4_ifree(struct e4_mount *m, uint32_t ino, bool dir)
{
	uint32_t g = (ino - 1) / m->sb.s_inodes_per_group;
	uint32_t bit = (ino - 1) % m->sb.s_inodes_per_group;
	struct e4_gd *gd = &m->gd[g];
	buf_t bp;
	int error;

	lck_mtx_lock(&m->alloc);
	error = bitmap_read(m, g, true, &bp);
	if (error == 0) {
		uint8_t *map = (uint8_t *)buf_dataptr(bp);
		if (isset(map, bit)) {
			clrbit(map, bit);
			GD_SET(m, gd, bg_free_inodes, GD_GET(m, gd, bg_free_inodes, 16) + 1, uint16_t);
			if (dir) {
				GD_SET(m, gd, bg_used_dirs, GD_GET(m, gd, bg_used_dirs, 16) - 1, uint16_t);
			}
			m->sb.s_free_inodes++;
		} else {
			printf("ext4: inode %u was already free\n", ino);
		}
		error = bitmap_write(m, g, true, bp);
	}
	lck_mtx_unlock(&m->alloc);
	return error;
}

/* ---- Inodes ------------------------------------------------------------------ */

static uint32_t
inode_csum(struct e4_node *n)
{
	struct e4_mount *m = n->m;
	uint16_t lo = n->di.i_csum_lo, hi = 0;
	bool has_hi = m->isize > 128 && n->di.i_extra_isize >= 4;

	n->di.i_csum_lo = 0;
	if (has_hi) {
		hi = n->di.i_csum_hi;
		n->di.i_csum_hi = 0;
	}
	uint32_t c = e4_crc32c(n->seed, n->raw, m->isize);
	n->di.i_csum_lo = lo;
	if (has_hi) {
		n->di.i_csum_hi = hi;
	}
	return has_hi ? c : (c & 0xffff);
}

static void
inode_set_seed(struct e4_node *n)
{
	uint32_t c = e4_crc32c(n->m->seed, &n->ino, 4);
	n->seed = e4_crc32c(c, &n->di.i_generation, 4);
}

static int
inode_bread(struct e4_node *n, buf_t *bpp, uint32_t *off)
{
	struct e4_mount *m = n->m;

	if (n->ino == 0 || n->ino > m->sb.s_inodes_count) {
		return EIO;
	}
	uint32_t g = (n->ino - 1) / m->sb.s_inodes_per_group;
	uint64_t byte = (uint64_t)((n->ino - 1) % m->sb.s_inodes_per_group) * m->isize;
	*off = (uint32_t)(byte % m->bs);
	return e4_bread(m, GD_GET(m, &m->gd[g], bg_inode_table, 32) + byte / m->bs, bpp);
}

int
e4_inode_read(struct e4_node *n)
{
	struct e4_mount *m = n->m;
	uint32_t off;
	buf_t bp;
	int error = inode_bread(n, &bp, &off);

	if (error) {
		return error;
	}
	memcpy(n->raw, (void *)(buf_dataptr(bp) + off), m->isize);
	buf_brelse(bp);
	if (n->di.i_links == 0 || n->di.i_mode == 0) {
		return ENOENT;
	}
	inode_set_seed(n);
	if (m->csum) {
		uint32_t want = n->di.i_csum_lo;
		if (m->isize > 128 && n->di.i_extra_isize >= 4) {
			want |= (uint32_t)n->di.i_csum_hi << 16;
		}
		if (want != inode_csum(n)) {
			printf("ext4: bad checksum on inode %u\n", n->ino);
			return EIO;
		}
	}
	n->size = n->di.i_size_lo | (uint64_t)n->di.i_size_hi << 32;
	return 0;
}

int
e4_inode_write(struct e4_node *n, bool wait)
{
	struct e4_mount *m = n->m;
	uint32_t off;
	buf_t bp;
	int error;

	if (m->ro) {
		return 0;
	}
	if ((error = inode_bread(n, &bp, &off)) != 0) {
		return error;
	}
	inode_set_seed(n);
	if (m->csum) {
		uint32_t c = inode_csum(n);
		n->di.i_csum_lo = (uint16_t)c;
		if (m->isize > 128 && n->di.i_extra_isize >= 4) {
			n->di.i_csum_hi = (uint16_t)(c >> 16);
		}
	}
	memcpy((void *)(buf_dataptr(bp) + off), n->raw, m->isize);
	if (wait) {
		return (int)buf_bwrite(bp);
	}
	buf_bdwrite(bp);
	return 0;
}

void
e4_set_size(struct e4_node *n, uint64_t size)
{
	n->size = size;
	n->di.i_size_lo = (uint32_t)size;
	n->di.i_size_hi = (uint32_t)(size >> 32);
}

void
e4_touch(struct e4_node *n, bool a, bool mod, bool c)
{
	bool big = n->m->isize > 128 && n->di.i_extra_isize >= 16;
	struct timespec ts;

	nanotime(&ts);
	uint32_t extra = (uint32_t)ts.tv_nsec << 2 | (uint32_t)((ts.tv_sec >> 32) & 3);
	if (a) {
		n->di.i_atime = (uint32_t)ts.tv_sec;
		if (big) {
			n->di.i_atime_extra = extra;
		}
	}
	if (mod) {
		n->di.i_mtime = (uint32_t)ts.tv_sec;
		if (big) {
			n->di.i_mtime_extra = extra;
		}
	}
	if (c) {
		n->di.i_ctime = (uint32_t)ts.tv_sec;
		if (big) {
			n->di.i_ctime_extra = extra;
		}
	}
}

/* Size on disk, in 512-byte units. */
uint64_t
e4_blocks(struct e4_node *n)
{
	uint64_t b = n->di.i_blocks_lo;
	if (n->m->sb.s_feature_ro_compat & E4_RO_HUGE_FILE) {
		b |= (uint64_t)n->di.i_blocks_hi << 32;
		if (n->di.i_flags & E4_FL_HUGE_FILE) {
			b *= n->m->dbpb;
		}
	}
	return b;
}

static void
add_blocks(struct e4_node *n, int64_t fsblocks)
{
	struct e4_mount *m = n->m;
	uint64_t b = e4_blocks(n) + fsblocks * m->dbpb;

	n->di.i_flags &= ~E4_FL_HUGE_FILE;
	n->di.i_blocks_lo = (uint32_t)b;
	n->di.i_blocks_hi = (uint16_t)(b >> 32);
}

/* Drops the inode's reference to its shared block of extended attributes. */
int
e4_xattr_release(struct e4_node *n)
{
	struct e4_mount *m = n->m;
	uint64_t blk = n->di.i_file_acl_lo | (uint64_t)n->di.i_file_acl_hi << 32;
	buf_t bp;
	int error;

	if (blk == 0) {
		return 0;
	}
	if ((error = e4_bread(m, blk, &bp)) != 0) {
		return error;
	}
	/* h_magic, h_refcount, h_blocks, h_hash, h_checksum */
	uint32_t *h = (uint32_t *)buf_dataptr(bp);
	if (h[0] != 0xEA020000) {
		buf_brelse(bp);
		return EIO;
	}
	if (h[1] > 1) {
		h[1]--;
		if (m->csum) {
			h[4] = 0;
			uint32_t c = e4_crc32c(m->seed, &blk, 8);
			h[4] = e4_crc32c(c, h, m->bs);
		}
		buf_bdwrite(bp);
	} else {
		buf_markinvalid(bp);
		buf_brelse(bp);
		error = bfree(m, blk, 1);
	}
	n->di.i_file_acl_lo = 0;
	n->di.i_file_acl_hi = 0;
	add_blocks(n, -1);
	return error;
}

/* ---- Extents ------------------------------------------------------------------- */

#define EH_FIRST_EXT(eh) ((struct e4_ext *)((eh) + 1))
#define EH_FIRST_IDX(eh) ((struct e4_idx *)((eh) + 1))
#define EXT_START(e)     ((uint64_t)(e)->ee_start_lo | (uint64_t)(e)->ee_start_hi << 32)
#define IDX_LEAF(i)      ((uint64_t)(i)->ei_leaf_lo | (uint64_t)(i)->ei_leaf_hi << 32)

static inline uint32_t
ext_len(const struct e4_ext *e)
{
	return e->ee_len > E4_EXT_MAX_LEN ? e->ee_len - E4_EXT_MAX_LEN : e->ee_len;
}
static inline bool
ext_unwritten(const struct e4_ext *e)
{
	return e->ee_len > E4_EXT_MAX_LEN;
}
static inline void
ext_set_start(struct e4_ext *e, uint64_t p)
{
	e->ee_start_lo = (uint32_t)p;
	e->ee_start_hi = (uint16_t)(p >> 32);
}
static inline void
idx_set_leaf(struct e4_idx *i, uint64_t p)
{
	i->ei_leaf_lo = (uint32_t)p;
	i->ei_leaf_hi = (uint16_t)(p >> 32);
	i->ei_unused = 0;
}

/* A path from the root in the inode to a leaf. Level 0 has no buffer. */
struct e4_path {
	buf_t           bp;
	struct e4_ehdr  *eh;
	int             slot;           /* -1: before the first entry */
};

static struct e4_ehdr *
root_eh(struct e4_node *n)
{
	return (struct e4_ehdr *)n->di.i_block;
}

static uint32_t *
ext_tail(struct e4_ehdr *eh)
{
	return (uint32_t *)(EH_FIRST_EXT(eh) + eh->eh_max);
}

static uint32_t
ext_csum(struct e4_node *n, struct e4_ehdr *eh)
{
	return e4_crc32c(n->seed, eh, (uintptr_t)ext_tail(eh) - (uintptr_t)eh);
}

static uint16_t
ext_block_max(struct e4_mount *m)
{
	return (uint16_t)((m->bs - sizeof(struct e4_ehdr) - (m->csum ? 4 : 0)) / sizeof(struct e4_ext));
}

static int
ext_read_node(struct e4_node *n, uint64_t blk, int depth, buf_t *bpp)
{
	int error = e4_bread(n->m, blk, bpp);
	if (error) {
		return error;
	}
	struct e4_ehdr *eh = (struct e4_ehdr *)buf_dataptr(*bpp);
	if (eh->eh_magic != E4_EXT_MAGIC || eh->eh_depth != depth ||
	    eh->eh_max > (n->m->bs - sizeof(*eh)) / sizeof(struct e4_ext) ||
	    eh->eh_entries > eh->eh_max ||
	    (n->m->csum && (eh->eh_max > ext_block_max(n->m) || *ext_tail(eh) != ext_csum(n, eh)))) {
		printf("ext4: bad extent block %llu in inode %u\n", blk, n->ino);
		buf_brelse(*bpp);
		*bpp = NULL;
		return EIO;
	}
	return 0;
}

/* Releases a node of the tree. A changed root is written with the inode. */
static void
ext_release(struct e4_node *n, buf_t bp, bool dirty)
{
	if (bp == NULL) {
		return;
	}
	if (dirty) {
		struct e4_ehdr *eh = (struct e4_ehdr *)buf_dataptr(bp);
		if (n->m->csum) {
			*ext_tail(eh) = ext_csum(n, eh);
		}
		buf_bdwrite(bp);
	} else {
		buf_brelse(bp);
	}
}

static void
ext_drop(struct e4_node *n, struct e4_path *path, int depth, bool dirty)
{
	for (int i = depth; i >= 0; i--) {
		ext_release(n, path[i].bp, dirty);
		path[i].bp = NULL;
	}
}

static int
ext_check(struct e4_node *n)
{
	struct e4_ehdr *eh = root_eh(n);
	if (!(n->di.i_flags & E4_FL_EXTENTS)) {
		return ENOTSUP;         /* old block maps, or inline data */
	}
	if (eh->eh_magic != E4_EXT_MAGIC || eh->eh_depth > E4_EXT_MAX_DEPTH ||
	    eh->eh_max > 4 || eh->eh_entries > eh->eh_max) {
		printf("ext4: bad extent root in inode %u\n", n->ino);
		return EIO;
	}
	return 0;
}

/* Finds the last entry at or before `lblk` at every level. */
static int
ext_find(struct e4_node *n, uint32_t lblk, struct e4_path *path, int *depthp)
{
	int error = ext_check(n);
	if (error) {
		return error;
	}
	int depth = root_eh(n)->eh_depth;
	path[0].bp = NULL;
	path[0].eh = root_eh(n);
	for (int i = 0;; i++) {
		struct e4_ehdr *eh = path[i].eh;
		/* Extents and index entries both begin with their first block. */
		struct e4_ext *e = EH_FIRST_EXT(eh);
		int lo = 0, hi = eh->eh_entries;
		while (lo < hi) {
			int mid = (lo + hi) / 2;
			if (e[mid].ee_block <= lblk) {
				lo = mid + 1;
			} else {
				hi = mid;
			}
		}
		path[i].slot = lo - 1;
		if (i == depth) {
			break;
		}
		if (eh->eh_entries == 0) {
			ext_drop(n, path, i, false);
			return EIO;
		}
		path[i].slot = MAX(path[i].slot, 0);
		error = ext_read_node(n, IDX_LEAF(&EH_FIRST_IDX(eh)[path[i].slot]),
		    depth - i - 1, &path[i + 1].bp);
		if (error) {
			ext_drop(n, path, i, false);
			return error;
		}
		path[i + 1].eh = (struct e4_ehdr *)buf_dataptr(path[i + 1].bp);
	}
	*depthp = depth;
	return 0;
}

/*
 * Maps a file block. *pblk is 0 for a hole. *run is how many blocks from
 * `lblk` on are mapped, or not mapped, in the same way. Call with `map` held.
 */
int
e4_bmap(struct e4_node *n, uint32_t lblk, uint64_t *pblk, uint32_t *run, bool *unwritten)
{
	struct e4_path path[E4_EXT_MAX_DEPTH + 1];
	int depth, error;

	*pblk = 0;
	*run = 1;
	if (unwritten) {
		*unwritten = false;
	}
	if ((error = ext_find(n, lblk, path, &depth)) != 0) {
		return error;
	}
	struct e4_ehdr *eh = path[depth].eh;
	struct e4_ext *e = EH_FIRST_EXT(eh) + path[depth].slot;

	if (path[depth].slot >= 0 && lblk - e->ee_block < ext_len(e)) {
		uint32_t skip = lblk - e->ee_block;
		*run = ext_len(e) - skip;
		if (ext_unwritten(e)) {
			if (unwritten) {
				*unwritten = true;
			}
		} else {
			*pblk = EXT_START(e) + skip;
			if (*pblk + *run > n->m->nblocks) {
				error = EIO;
			}
		}
	} else {
		/* A hole, up to the next extent in this leaf or the next one. */
		uint32_t next = 0xffffffffu;
		if (path[depth].slot + 1 < eh->eh_entries) {
			next = e[1].ee_block;
		} else {
			for (int i = depth - 1; i >= 0; i--) {
				if (path[i].slot + 1 < path[i].eh->eh_entries) {
					next = EH_FIRST_IDX(path[i].eh)[path[i].slot + 1].ei_block;
					break;
				}
			}
		}
		*run = next > lblk ? next - lblk : 1;
	}
	ext_drop(n, path, depth, false);
	return error;
}

/* Moves the root's entries to a new block, so that the tree gets one deeper. */
static int
ext_grow(struct e4_node *n, uint64_t goal)
{
	struct e4_mount *m = n->m;
	struct e4_ehdr *root = root_eh(n);
	uint64_t blk;
	uint32_t got;
	int error;

	if (root->eh_depth >= E4_EXT_MAX_DEPTH) {
		return EFBIG;
	}
	if ((error = balloc(m, goal, 1, &blk, &got)) != 0) {
		return error;
	}
	add_blocks(n, 1);
	buf_t bp = e4_getblk(m, blk);
	struct e4_ehdr *eh = (struct e4_ehdr *)buf_dataptr(bp);
	memcpy(eh, root, sizeof(*eh) + root->eh_entries * sizeof(struct e4_ext));
	eh->eh_max = ext_block_max(m);
	uint32_t first = EH_FIRST_EXT(eh)[0].ee_block;
	ext_release(n, bp, true);

	root->eh_depth++;
	root->eh_entries = 1;
	EH_FIRST_IDX(root)[0].ei_block = first;
	idx_set_leaf(&EH_FIRST_IDX(root)[0], blk);
	return 0;
}

/* Splits path[level] in two. Its parent has room for the new entry. */
static int
ext_split(struct e4_node *n, struct e4_path *path, int level, uint64_t goal)
{
	struct e4_mount *m = n->m;
	struct e4_ehdr *eh = path[level].eh, *up = path[level - 1].eh;
	uint64_t blk;
	uint32_t got;
	int error;

	if ((error = balloc(m, goal, 1, &blk, &got)) != 0) {
		return error;
	}
	add_blocks(n, 1);

	/* When appending, keep the left side full: files mostly grow. */
	int keep = path[level].slot == eh->eh_entries - 1 ? eh->eh_entries - 1 : eh->eh_entries / 2;
	int moved = eh->eh_entries - keep;
	buf_t bp = e4_getblk(m, blk);
	struct e4_ehdr *neh = (struct e4_ehdr *)buf_dataptr(bp);
	*neh = *eh;
	neh->eh_max = ext_block_max(m);
	neh->eh_entries = (uint16_t)moved;
	memcpy(EH_FIRST_EXT(neh), EH_FIRST_EXT(eh) + keep, moved * sizeof(struct e4_ext));
	eh->eh_entries = (uint16_t)keep;
	uint32_t first = EH_FIRST_EXT(neh)[0].ee_block;
	ext_release(n, bp, true);

	struct e4_idx *at = EH_FIRST_IDX(up) + path[level - 1].slot + 1;
	int after = up->eh_entries - (path[level - 1].slot + 1);
	memmove(at + 1, at, after * sizeof(*at));
	at->ei_block = first;
	idx_set_leaf(at, blk);
	up->eh_entries++;
	return 0;
}

/* Adds a written extent where there is a hole. Call with `map` held. */
static int
ext_insert(struct e4_node *n, uint32_t lblk, uint64_t pblk, uint32_t len)
{
	struct e4_path path[E4_EXT_MAX_DEPTH + 1];
	int depth, error;

	for (;;) {
		if ((error = ext_find(n, lblk, path, &depth)) != 0) {
			return error;
		}
		struct e4_ehdr *eh = path[depth].eh;
		int slot = path[depth].slot;
		struct e4_ext *e = EH_FIRST_EXT(eh) + slot;

		if (slot >= 0 && !ext_unwritten(e) && e->ee_block + ext_len(e) == lblk &&
		    EXT_START(e) + ext_len(e) == pblk && ext_len(e) + len <= E4_EXT_MAX_LEN) {
			e->ee_len += len;
			ext_drop(n, path, depth, true);
			return 0;
		}
		if (eh->eh_entries < eh->eh_max) {
			e++;
			slot++;
			memmove(e + 1, e, (eh->eh_entries - slot) * sizeof(*e));
			e->ee_block = lblk;
			e->ee_len = (uint16_t)len;
			ext_set_start(e, pblk);
			eh->eh_entries++;
			/* A new first entry lowers the keys that lead to it. */
			for (int i = depth - 1; i >= 0 && slot == 0; i--) {
				struct e4_idx *ix = EH_FIRST_IDX(path[i].eh) + path[i].slot;
				if (ix->ei_block > lblk) {
					ix->ei_block = lblk;
				}
				slot = path[i].slot;
			}
			ext_drop(n, path, depth, true);
			return 0;
		}

		/* Full. Split below the deepest ancestor that has room. */
		int level = depth - 1;
		while (level >= 0 && path[level].eh->eh_entries >= path[level].eh->eh_max) {
			level--;
		}
		if (level < 0) {
			ext_drop(n, path, depth, false);
			error = ext_grow(n, pblk + len);
		} else {
			error = ext_split(n, path, level + 1, pblk + len);
			ext_drop(n, path, depth, true);
		}
		if (error) {
			return error;
		}
	}
}

/* Turns a preallocated extent into an ordinary one full of zeros. */
static int
ext_make_written(struct e4_node *n, uint32_t lblk)
{
	struct e4_path path[E4_EXT_MAX_DEPTH + 1];
	int depth, error;

	if ((error = ext_find(n, lblk, path, &depth)) != 0) {
		return error;
	}
	struct e4_ext *e = EH_FIRST_EXT(path[depth].eh) + path[depth].slot;
	for (uint32_t i = 0; i < ext_len(e) && error == 0; i++) {
		error = zero_block(n->m, EXT_START(e) + i);
	}
	if (error == 0) {
		e->ee_len = (uint16_t)ext_len(e);
	}
	ext_drop(n, path, depth, error == 0);
	return error;
}

/*
 * Makes sure that every block of the byte range [off, end) is allocated. New
 * blocks that the range covers only in part, or all of them with `zero_all`,
 * are zeroed on disk first. Call with `map` held; writes the inode if needed.
 */
int
e4_alloc_range(struct e4_node *n, uint64_t off, uint64_t end, bool zero_all)
{
	struct e4_mount *m = n->m;
	bool changed = false;
	int error = 0;

	if (end <= off) {
		return 0;
	}
	if ((end - 1) / m->bs >= 0xffffffffull) {
		return EFBIG;
	}
	uint32_t lblk = (uint32_t)(off / m->bs), last = (uint32_t)((end - 1) / m->bs);
	/* Near the end of the file so far, or else near the inode. */
	uint64_t goal = group_first(m, (n->ino - 1) / m->sb.s_inodes_per_group);

	if (lblk > 0) {
		uint64_t p;
		uint32_t run;
		if ((error = e4_bmap(n, lblk - 1, &p, &run, NULL)) != 0) {
			return error;
		}
		if (p) {
			goal = p + 1;
		}
	}
	while (error == 0 && lblk <= last) {
		uint64_t p;
		uint32_t run, got;
		bool unwritten;

		if ((error = e4_bmap(n, lblk, &p, &run, &unwritten)) != 0) {
			break;
		}
		run = MIN(run, last - lblk + 1);
		if (p) {
			goal = p + run;
		} else if (unwritten) {
			error = ext_make_written(n, lblk);
			changed = true;
			continue;
		} else {
			if ((error = balloc(m, goal, MIN(run, E4_EXT_MAX_LEN), &p, &got)) != 0) {
				break;
			}
			changed = true;
			for (uint32_t i = 0; i < got && error == 0; i++) {
				uint64_t b = (uint64_t)(lblk + i) * m->bs;
				if (zero_all || b < off || b + m->bs > end) {
					error = zero_block(m, p + i);
				}
			}
			if (error == 0) {
				error = ext_insert(n, lblk, p, got);
			}
			if (error) {
				bfree(m, p, got);
				break;
			}
			add_blocks(n, got);
			goal = p + got;
			run = got;
		}
		if (run > last - lblk) {
			break;
		}
		lblk += run;
	}
	if (changed) {
		int e2 = e4_inode_write(n, false);
		error = error ? error : e2;
	}
	return error;
}

/* Frees everything from `from` on below one node. */
static int
ext_trunc_node(struct e4_node *n, struct e4_ehdr *eh, uint32_t from)
{
	struct e4_mount *m = n->m;
	const bool meta = S_ISDIR(n->di.i_mode);
	int error = 0;

	while (error == 0 && eh->eh_entries > 0) {
		if (eh->eh_depth == 0) {
			struct e4_ext *e = EH_FIRST_EXT(eh) + eh->eh_entries - 1;
			uint32_t len = ext_len(e), keep = 0;
			if (e->ee_block + len <= from) {
				break;
			}
			if (e->ee_block < from) {
				keep = from - e->ee_block;
			}
			for (uint32_t i = keep; meta && i < len; i++) {
				forget_block(m, EXT_START(e) + i);
			}
			error = bfree(m, EXT_START(e) + keep, len - keep);
			add_blocks(n, -(int64_t)(len - keep));
			if (keep) {
				e->ee_len = (uint16_t)(ext_unwritten(e) ? keep + E4_EXT_MAX_LEN : keep);
				break;
			}
			eh->eh_entries--;
		} else {
			struct e4_idx *ix = EH_FIRST_IDX(eh) + eh->eh_entries - 1;
			uint64_t blk = IDX_LEAF(ix);
			buf_t bp;
			if ((error = ext_read_node(n, blk, eh->eh_depth - 1, &bp)) != 0) {
				break;
			}
			struct e4_ehdr *child = (struct e4_ehdr *)buf_dataptr(bp);
			error = ext_trunc_node(n, child, from);
			if (error || child->eh_entries > 0) {
				ext_release(n, bp, true);
				break;
			}
			buf_markinvalid(bp);
			buf_brelse(bp);
			error = bfree(m, blk, 1);
			add_blocks(n, -1);
			eh->eh_entries--;
		}
	}
	return error;
}

/*
 * Frees the blocks past `newsize`. Call with `map` held. The caller writes the
 * inode, and has made sure that nothing is still being written to them.
 */
int
e4_truncate_blocks(struct e4_node *n, uint64_t newsize)
{
	struct e4_mount *m = n->m;
	int error = ext_check(n);

	if (error) {
		return error;
	}
	struct e4_ehdr *root = root_eh(n);
	uint64_t from = howmany(newsize, m->bs);
	if (from <= 0xffffffffull) {
		error = ext_trunc_node(n, root, (uint32_t)from);
	}
	if (root->eh_entries == 0) {
		root->eh_depth = 0;
	}
	return error;
}

/* ---- Directories ------------------------------------------------------------------ */

static uint32_t
dir_usable(struct e4_mount *m)
{
	return m->bs - (m->csum ? E4_TAIL_LEN : 0);
}

static void
dir_set_tail(struct e4_node *d, void *block)
{
	struct e4_mount *m = d->m;
	if (m->csum) {
		uint32_t *t = (uint32_t *)((uint8_t *)block + m->bs - E4_TAIL_LEN);
		t[0] = 0;
		t[1] = E4_TAIL_LEN | (uint32_t)E4_TAIL_FT << 24;
		t[2] = e4_crc32c(d->seed, block, m->bs - E4_TAIL_LEN);
	}
}

static bool
dir_tail_ok(struct e4_node *d, const void *block)
{
	const uint32_t *t = (const uint32_t *)((const uint8_t *)block + d->m->bs - E4_TAIL_LEN);
	return t[0] == 0 && t[1] == (E4_TAIL_LEN | (uint32_t)E4_TAIL_FT << 24) &&
	       t[2] == e4_crc32c(d->seed, block, d->m->bs - E4_TAIL_LEN);
}

int
e4_dir_bread(struct e4_node *d, uint32_t lblk, buf_t *bpp)
{
	uint64_t p;
	uint32_t run;
	int error;

	lck_mtx_lock(&d->map);
	error = e4_bmap(d, lblk, &p, &run, NULL);
	lck_mtx_unlock(&d->map);
	if (error) {
		return error;
	}
	if (p == 0) {
		printf("ext4: hole in directory %u\n", d->ino);
		return EIO;
	}
	if ((error = e4_bread(d->m, p, bpp)) != 0) {
		return error;
	}

	/* Hash index blocks have another kind of checksum, not checked here. */
	uint8_t *b = (uint8_t *)buf_dataptr(*bpp);
	if (d->m->csum && !(d->di.i_flags & E4_FL_INDEX) && !dir_tail_ok(d, b)) {
		printf("ext4: bad checksum in directory %u, block %u\n", d->ino, lblk);
		error = EIO;
	}
	/* Check the chain once here, so that no one else needs to. */
	for (uint32_t off = 0; error == 0 && off < d->m->bs;) {
		struct e4_dirent *de = (struct e4_dirent *)(b + off);
		if (off + 8 > d->m->bs || de->rec_len < 8 || (de->rec_len & 3) ||
		    de->rec_len > d->m->bs - off ||
		    (de->inode && E4_DIRENT_LEN(de->name_len) > de->rec_len)) {
			printf("ext4: bad entry in directory %u, block %u\n", d->ino, lblk);
			error = EIO;
			break;
		}
		off += de->rec_len;
	}
	if (error) {
		buf_brelse(*bpp);
		*bpp = NULL;
	}
	return error;
}

static void
dir_bwrite(struct e4_node *d, buf_t bp)
{
	dir_set_tail(d, (void *)buf_dataptr(bp));
	buf_bdwrite(bp);
}

static uint32_t
dir_nblocks(struct e4_node *d)
{
	return (uint32_t)(d->size / d->m->bs);
}

/* Finds a name. On success the buffer is held and *dep, *prevp are in it. */
static int
dir_find(struct e4_node *d, const char *name, size_t len, buf_t *bpp,
    struct e4_dirent **dep, struct e4_dirent **prevp)
{
	/* `..` or `.` may be looked up here too: both are ordinary entries. */
	for (uint32_t l = 0; l < dir_nblocks(d); l++) {
		int error = e4_dir_bread(d, l, bpp);
		if (error) {
			return error;
		}
		uint8_t *b = (uint8_t *)buf_dataptr(*bpp);
		struct e4_dirent *prev = NULL, *de;
		for (uint32_t off = 0; off < d->m->bs; off += de->rec_len) {
			de = (struct e4_dirent *)(b + off);
			if (de->inode && de->name_len == len && memcmp(de->name, name, len) == 0) {
				*dep = de;
				if (prevp) {
					*prevp = prev;
				}
				return 0;
			}
			prev = de;
		}
		buf_brelse(*bpp);
	}
	*bpp = NULL;
	return ENOENT;
}

int
e4_dir_lookup(struct e4_node *d, const char *name, size_t len, uint32_t *ino, uint8_t *ft)
{
	struct e4_dirent *de;
	buf_t bp;
	int error = dir_find(d, name, len, &bp, &de, NULL);

	if (error == 0) {
		*ino = de->inode;
		if (ft) {
			*ft = de->file_type;
		}
		buf_brelse(bp);
	}
	return error;
}

/*
 * Turns a hashed directory into a plain one. Its index blocks already look
 * like empty space to a linear search, and only lack the usual tail. Linux
 * and e2fsck accept the result, and `e2fsck -D` can build the index again.
 */
static int
dir_unindex(struct e4_node *d)
{
	struct e4_mount *m = d->m;
	int error = 0;

	if (!(d->di.i_flags & E4_FL_INDEX)) {
		return 0;
	}
	for (uint32_t l = 0; m->csum && l < dir_nblocks(d) && error == 0; l++) {
		buf_t bp;
		if ((error = e4_dir_bread(d, l, &bp)) != 0) {
			return error;
		}
		uint8_t *b = (uint8_t *)buf_dataptr(bp);
		if (dir_tail_ok(d, b)) {
			buf_brelse(bp);
			continue;
		}
		/* The root's `..` entry, or an inner node's only entry. */
		uint32_t off = l == 0 ? 12 : 0;
		struct e4_dirent *de = (struct e4_dirent *)(b + off);
		if (de->rec_len != m->bs - off) {
			printf("ext4: bad index block %u in directory %u\n", l, d->ino);
			buf_brelse(bp);
			return EIO;
		}
		de->rec_len -= E4_TAIL_LEN;
		dir_bwrite(d, bp);
	}
	d->di.i_flags &= ~E4_FL_INDEX;
	return error;
}

static void
dirent_fill(struct e4_dirent *de, const char *name, size_t len, uint32_t ino, uint8_t ft)
{
	de->inode = ino;
	de->name_len = (uint8_t)len;
	de->file_type = ft;
	memcpy(de->name, name, len);
}

/* The functions that change a directory are called with `ns` held exclusive. */
int
e4_dir_add(struct e4_node *d, const char *name, size_t len, uint32_t ino, uint8_t ft)
{
	struct e4_mount *m = d->m;
	const uint32_t need = E4_DIRENT_LEN(len);
	uint32_t nblk = dir_nblocks(d);
	buf_t bp;
	int error;

	if ((error = dir_unindex(d)) != 0) {
		return error;
	}
	for (uint32_t l = 0; l < nblk; l++) {
		if ((error = e4_dir_bread(d, l, &bp)) != 0) {
			return error;
		}
		uint8_t *b = (uint8_t *)buf_dataptr(bp);
		struct e4_dirent *de;
		for (uint32_t off = 0; off < dir_usable(m); off += de->rec_len) {
			de = (struct e4_dirent *)(b + off);
			uint32_t used = de->inode ? E4_DIRENT_LEN(de->name_len) : 0;
			if (de->rec_len - used < need) {
				continue;
			}
			if (used) {
				struct e4_dirent *nde = (struct e4_dirent *)(b + off + used);
				nde->rec_len = (uint16_t)(de->rec_len - used);
				de->rec_len = (uint16_t)used;
				de = nde;
			}
			dirent_fill(de, name, len, ino, ft);
			dir_bwrite(d, bp);
			goto done;
		}
		buf_brelse(bp);
	}

	/* No room: add a block. */
	uint64_t p;
	uint32_t run;
	lck_mtx_lock(&d->map);
	error = e4_alloc_range(d, d->size, d->size + m->bs, false);
	if (error == 0) {
		error = e4_bmap(d, nblk, &p, &run, NULL);
	}
	lck_mtx_unlock(&d->map);
	if (error) {
		return error;
	}
	bp = e4_getblk(m, p);
	struct e4_dirent *de = (struct e4_dirent *)buf_dataptr(bp);
	de->rec_len = (uint16_t)dir_usable(m);
	dirent_fill(de, name, len, ino, ft);
	dir_bwrite(d, bp);
	e4_set_size(d, d->size + m->bs);
done:
	lck_mtx_lock(&d->map);
	e4_touch(d, false, true, true);
	error = e4_inode_write(d, false);
	lck_mtx_unlock(&d->map);
	return error;
}

int
e4_dir_remove(struct e4_node *d, const char *name, size_t len)
{
	struct e4_dirent *de, *prev;
	buf_t bp;
	int error;

	if ((error = dir_unindex(d)) != 0 ||
	    (error = dir_find(d, name, len, &bp, &de, &prev)) != 0) {
		return error;
	}
	if (prev) {
		prev->rec_len += de->rec_len;
	}
	de->inode = 0;
	dir_bwrite(d, bp);
	lck_mtx_lock(&d->map);
	e4_touch(d, false, true, true);
	error = e4_inode_write(d, false);
	lck_mtx_unlock(&d->map);
	return error;
}

/* Points an existing name at another inode. */
int
e4_dir_replace(struct e4_node *d, const char *name, size_t len, uint32_t ino, uint8_t ft)
{
	struct e4_dirent *de;
	buf_t bp;
	int error;

	if ((error = dir_unindex(d)) != 0 ||
	    (error = dir_find(d, name, len, &bp, &de, NULL)) != 0) {
		return error;
	}
	de->inode = ino;
	de->file_type = ft;
	dir_bwrite(d, bp);
	lck_mtx_lock(&d->map);
	e4_touch(d, false, true, true);
	error = e4_inode_write(d, false);
	lck_mtx_unlock(&d->map);
	return error;
}

int
e4_dir_isempty(struct e4_node *d, bool *empty)
{
	*empty = true;
	for (uint32_t l = 0; l < dir_nblocks(d) && *empty; l++) {
		buf_t bp;
		int error = e4_dir_bread(d, l, &bp);
		if (error) {
			return error;
		}
		uint8_t *b = (uint8_t *)buf_dataptr(bp);
		struct e4_dirent *de;
		for (uint32_t off = 0; off < d->m->bs; off += de->rec_len) {
			de = (struct e4_dirent *)(b + off);
			if (de->inode && !(de->name_len == 1 && de->name[0] == '.') &&
			    !(de->name_len == 2 && de->name[0] == '.' && de->name[1] == '.')) {
				*empty = false;
				break;
			}
		}
		buf_brelse(bp);
	}
	return 0;
}

/* Gives a new directory its first block, with `.` and `..`. */
int
e4_dir_init(struct e4_node *d, uint32_t parent)
{
	struct e4_mount *m = d->m;
	uint64_t p;
	uint32_t run;
	int error;

	lck_mtx_lock(&d->map);
	error = e4_alloc_range(d, 0, m->bs, false);
	if (error == 0) {
		error = e4_bmap(d, 0, &p, &run, NULL);
	}
	if (error == 0) {
		buf_t bp = e4_getblk(m, p);
		uint8_t *b = (uint8_t *)buf_dataptr(bp);
		struct e4_dirent *de = (struct e4_dirent *)b;
		de->rec_len = 12;
		dirent_fill(de, ".", 1, d->ino, 2);
		de = (struct e4_dirent *)(b + 12);
		de->rec_len = (uint16_t)(dir_usable(m) - 12);
		dirent_fill(de, "..", 2, parent, 2);
		dir_bwrite(d, bp);
		e4_set_size(d, m->bs);
		error = e4_inode_write(d, false);
	}
	lck_mtx_unlock(&d->map);
	return error;
}
