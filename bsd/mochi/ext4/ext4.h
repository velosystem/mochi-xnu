/*
 * Mochi: ext4 for XNU. On-disk layout and in-core structures.
 *
 * Written from the published ext4 layout; it shares no code with Linux.
 * Everything on disk is little-endian, as is the only CPU this is built for.
 */
#ifndef _MOCHI_EXT4_H_
#define _MOCHI_EXT4_H_

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/queue.h>
#include <sys/buf.h>
#include <sys/mount.h>
#include <sys/vnode.h>
#include <kern/locks.h>
#include <kern/kalloc.h>

#define E4_MAGIC           0xEF53
#define E4_ROOT_INO        2

#define E4_STATE_VALID     1

/* s_feature_compat */
#define E4_COMPAT_HAS_JOURNAL    0x0004
/* s_feature_incompat */
#define E4_INCOMPAT_FILETYPE     0x0002
#define E4_INCOMPAT_RECOVER      0x0004
#define E4_INCOMPAT_EXTENTS      0x0040
#define E4_INCOMPAT_64BIT        0x0080
#define E4_INCOMPAT_FLEX_BG      0x0200
#define E4_INCOMPAT_CSUM_SEED    0x2000
#define E4_INCOMPAT_SUPPORTED    (E4_INCOMPAT_FILETYPE | E4_INCOMPAT_RECOVER | \
	E4_INCOMPAT_EXTENTS | E4_INCOMPAT_64BIT | E4_INCOMPAT_FLEX_BG | E4_INCOMPAT_CSUM_SEED)
/* s_feature_ro_compat */
#define E4_RO_SPARSE_SUPER       0x0001
#define E4_RO_LARGE_FILE         0x0002
#define E4_RO_HUGE_FILE          0x0008
#define E4_RO_DIR_NLINK          0x0020
#define E4_RO_EXTRA_ISIZE        0x0040
#define E4_RO_METADATA_CSUM      0x0400
#define E4_RO_SUPPORTED          (E4_RO_SPARSE_SUPER | E4_RO_LARGE_FILE | \
	E4_RO_HUGE_FILE | E4_RO_DIR_NLINK | E4_RO_EXTRA_ISIZE | E4_RO_METADATA_CSUM)

struct e4_super {
	uint32_t s_inodes_count, s_blocks_lo, s_r_blocks_lo, s_free_blocks_lo;
	uint32_t s_free_inodes, s_first_data_block, s_log_block_size, s_log_cluster_size;
	uint32_t s_blocks_per_group, s_clusters_per_group, s_inodes_per_group;
	uint32_t s_mtime, s_wtime;
	uint16_t s_mnt_count, s_max_mnt_count, s_magic, s_state, s_errors, s_minor_rev;
	uint32_t s_lastcheck, s_checkinterval, s_creator_os, s_rev_level;
	uint16_t s_def_resuid, s_def_resgid;
	uint32_t s_first_ino;
	uint16_t s_inode_size, s_block_group_nr;
	uint32_t s_feature_compat, s_feature_incompat, s_feature_ro_compat;
	uint8_t  s_uuid[16];
	char     s_volume_name[16], s_last_mounted[64];
	uint32_t s_algorithm_bitmap;
	uint8_t  s_prealloc_blocks, s_prealloc_dir_blocks;
	uint16_t s_reserved_gdt_blocks;
	uint8_t  s_journal_uuid[16];
	uint32_t s_journal_inum, s_journal_dev, s_last_orphan, s_hash_seed[4];
	uint8_t  s_def_hash_version, s_jnl_backup_type;
	uint16_t s_desc_size;
	uint32_t s_default_mount_opts, s_first_meta_bg, s_mkfs_time, s_jnl_blocks[17];
	uint32_t s_blocks_hi, s_r_blocks_hi, s_free_blocks_hi;
	uint16_t s_min_extra_isize, s_want_extra_isize;
	uint8_t  s_pad1[0x270 - 0x160];
	uint32_t s_checksum_seed;
	uint8_t  s_pad2[0x3FC - 0x274];
	uint32_t s_checksum;
} __attribute__((packed));
_Static_assert(offsetof(struct e4_super, s_uuid) == 0x68, "e4_super");
_Static_assert(offsetof(struct e4_super, s_desc_size) == 0xFE, "e4_super");
_Static_assert(offsetof(struct e4_super, s_free_blocks_hi) == 0x158, "e4_super");
_Static_assert(sizeof(struct e4_super) == 1024, "e4_super");

struct e4_gd {
	uint32_t bg_block_bitmap_lo, bg_inode_bitmap_lo, bg_inode_table_lo;
	uint16_t bg_free_blocks_lo, bg_free_inodes_lo, bg_used_dirs_lo, bg_flags;
	uint32_t bg_exclude_bitmap_lo;
	uint16_t bg_block_csum_lo, bg_inode_csum_lo, bg_itable_unused_lo, bg_checksum;
	/* the rest is there only with a 64-byte descriptor */
	uint32_t bg_block_bitmap_hi, bg_inode_bitmap_hi, bg_inode_table_hi;
	uint16_t bg_free_blocks_hi, bg_free_inodes_hi, bg_used_dirs_hi, bg_itable_unused_hi;
	uint32_t bg_exclude_bitmap_hi;
	uint16_t bg_block_csum_hi, bg_inode_csum_hi;
	uint32_t bg_reserved;
};
_Static_assert(sizeof(struct e4_gd) == 64, "e4_gd");
#define E4_BG_INODE_UNINIT 1
#define E4_BG_BLOCK_UNINIT 2

struct e4_inode {
	uint16_t i_mode, i_uid;
	uint32_t i_size_lo, i_atime, i_ctime, i_mtime, i_dtime;
	uint16_t i_gid, i_links;
	uint32_t i_blocks_lo, i_flags, i_version;
	uint32_t i_block[15];
	uint32_t i_generation, i_file_acl_lo, i_size_hi, i_faddr;
	uint16_t i_blocks_hi, i_file_acl_hi, i_uid_hi, i_gid_hi, i_csum_lo, i_pad;
	/* the rest is there only with inodes larger than 128 bytes */
	uint16_t i_extra_isize, i_csum_hi;
	uint32_t i_ctime_extra, i_mtime_extra, i_atime_extra, i_crtime, i_crtime_extra;
	uint32_t i_version_hi, i_projid;
};
_Static_assert(sizeof(struct e4_inode) == 160, "e4_inode");

#define E4_FL_IMMUTABLE    0x00000010
#define E4_FL_APPEND       0x00000020
#define E4_FL_ENCRYPT      0x00000800
#define E4_FL_INDEX        0x00001000
#define E4_FL_HUGE_FILE    0x00040000
#define E4_FL_EXTENTS      0x00080000
#define E4_FL_INLINE_DATA  0x10000000

/* Extent tree */
#define E4_EXT_MAGIC       0xF30A
#define E4_EXT_MAX_DEPTH   5
#define E4_EXT_MAX_LEN     32768u       /* longer means "unwritten" */
struct e4_ehdr { uint16_t eh_magic, eh_entries, eh_max, eh_depth; uint32_t eh_generation; };
struct e4_ext { uint32_t ee_block; uint16_t ee_len, ee_start_hi; uint32_t ee_start_lo; };
struct e4_idx { uint32_t ei_block, ei_leaf_lo; uint16_t ei_leaf_hi, ei_unused; };

/* Directory entries */
struct e4_dirent { uint32_t inode; uint16_t rec_len; uint8_t name_len, file_type; char name[]; };
#define E4_DIRENT_LEN(n)   (((n) + 8 + 3) & ~3u)
#define E4_TAIL_LEN        12
#define E4_TAIL_FT         0xDE
#define E4_NAME_MAX        255
#define E4_LINK_MAX        65000

/* ---- In core ---------------------------------------------------------- */

struct e4_node;
LIST_HEAD(e4_hashhead, e4_node);
#define E4_HASH_SIZE       256

struct e4_mount {
	mount_t         mp;
	vnode_t         devvp;
	dev_t           dev;
	struct e4_super sb;
	uint32_t        bs;                     /* block size */
	uint32_t        dbpb;                   /* 512-byte blocks per block */
	uint64_t        nblocks;
	uint32_t        ngroups;
	uint32_t        isize;                  /* on-disk inode size */
	uint32_t        dsize;                  /* on-disk descriptor size */
	bool            csum;                   /* metadata_csum */
	bool            ro;
	bool            was_clean;              /* before it was mounted to write */
	bool            sb_dirty;
	uint32_t        seed;
	struct e4_gd    *gd;                    /* [ngroups] */
	lck_rw_t        ns;                     /* names and link counts */
	lck_mtx_t       alloc;                  /* bitmaps, gd, sb */
	lck_mtx_t       hashlock;
	struct e4_hashhead hash[E4_HASH_SIZE];
};

#define N_CREATING  0x01        /* being read in; hashlock */
#define N_WANTED    0x02        /* someone sleeps on it; hashlock */

/*
 * Lock order: ns, rw, map, alloc. The hash lock is a leaf. Page-in, page-out
 * and block mapping take only `map` and `alloc`, because the VM system calls
 * them while this file system already holds the others.
 */
struct e4_node {
	LIST_ENTRY(e4_node) link;
	struct e4_mount *m;
	vnode_t         vp;
	uint32_t        ino;
	uint32_t        flags;
	uint32_t        seed;                   /* checksum seed of this inode */
	uint64_t        size;                   /* current file size */
	uint64_t        newsize;                /* size once a write in progress is done */
	lck_rw_t        rw;                     /* file contents and size */
	lck_mtx_t       map;                    /* extent tree and `di` */
	union {
		struct e4_inode di;             /* the whole on-disk inode */
		uint8_t raw[1024];
	};
};

#define VTOE4N(vp)  ((struct e4_node *)vnode_fsnode(vp))
#define VFSTOE4(mp) ((struct e4_mount *)vfs_fsprivate(mp))

/* ext4_core.c */
uint32_t e4_crc32c(uint32_t crc, const void *buf, size_t len);
int  e4_bread(struct e4_mount *m, uint64_t blk, buf_t *bpp);
buf_t e4_getblk(struct e4_mount *m, uint64_t blk);
int  e4_load(struct e4_mount *m);
int  e4_write_super(struct e4_mount *m, bool wait);
int  e4_inode_read(struct e4_node *n);
int  e4_inode_write(struct e4_node *n, bool wait);
void e4_set_size(struct e4_node *n, uint64_t size);
void e4_touch(struct e4_node *n, bool a, bool m, bool c);
uint64_t e4_blocks(struct e4_node *n);
int  e4_bmap(struct e4_node *n, uint32_t lblk, uint64_t *pblk, uint32_t *run, bool *unwritten);
int  e4_alloc_range(struct e4_node *n, uint64_t off, uint64_t end, bool zero_all);
int  e4_truncate_blocks(struct e4_node *n, uint64_t newsize);
int  e4_ialloc(struct e4_mount *m, uint32_t parent, bool dir, uint32_t *ino);
int  e4_ifree(struct e4_mount *m, uint32_t ino, bool dir);
int  e4_xattr_release(struct e4_node *n);

int  e4_dir_lookup(struct e4_node *d, const char *name, size_t len, uint32_t *ino, uint8_t *ft);
int  e4_dir_add(struct e4_node *d, const char *name, size_t len, uint32_t ino, uint8_t ft);
int  e4_dir_remove(struct e4_node *d, const char *name, size_t len);
int  e4_dir_replace(struct e4_node *d, const char *name, size_t len, uint32_t ino, uint8_t ft);
int  e4_dir_isempty(struct e4_node *d, bool *empty);
int  e4_dir_init(struct e4_node *d, uint32_t parent);
int  e4_dir_bread(struct e4_node *d, uint32_t lblk, buf_t *bpp);

/* ext4_vnops.c */
int  e4_vget(struct e4_mount *m, uint32_t ino, vnode_t dvp, struct componentname *cnp, vnode_t *vpp);
int  e4_sync_node(struct e4_node *n, bool wait);

KALLOC_TYPE_DECLARE(e4_node_kt);

#endif /* _MOCHI_EXT4_H_ */
