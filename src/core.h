#ifndef CORE_H
#define CORE_H
/*
 * Portable patch logic for the Rhapsody-on-MDD patcher. All disk access goes
 * through the Disk interface, so the same code runs against a real ATA disk
 * (Mac OS 9 front end) and against an image file (test harness).
 */
typedef unsigned char u8;
typedef unsigned int  u32;
typedef unsigned long long u64;

typedef struct Disk {
    int (*read)(struct Disk *d, u32 lba, u32 count, u8 *buf);          /* 0 = ok; 512-byte sectors */
    int (*write)(struct Disk *d, u32 lba, u32 count, const u8 *buf);   /* 0 = ok */
    void *ctx;
} Disk;

/* ST_OLDPATCH_STUCK: an earlier patched version that cannot be updated because
 * the original needed to make the update is not available (boot loader only). */
enum { ST_ERROR = -1, ST_UNKNOWN = 0, ST_ORIGINAL = 1, ST_PATCHED = 2, ST_OLDPATCH = 3, ST_OLDPATCH_STUCK = 4 };

enum {
    E_OK = 0, E_IO = 1, E_UNEXPECTED = 2, E_VERIFY = 3, E_NOBACKUP = 4, E_BADSOURCE = 5
};

#define RAGE_FILE_SIZE   69328U     /* ATYRage_ndrv on the Rhapsody volume */
#define RAGE_DRIVER_SIZE 62783U     /* ATY,Rage128y driver inside "ATI Driver Update" */
#define ATI_FILE_SIZE    3010576U   /* expected size of "ATI Driver Update" */
#define ATI_DRIVER_OFFSET 1173392U  /* where the ATY,Rage128y driver starts in that file */

/* Byte ranges of the disk, read or written as whole sectors (writes: read-modify-write,
 * then read back and compared). disk_sectors_read and disk_sectors_written count the
 * sectors read and written through core (at most 32 per call of Disk.read or .write). */
int  disk_read_range(Disk *d, u64 off, u32 len, u8 *out);
int  disk_write_range(Disk *d, u64 off, u32 len, const u8 *data);
extern u32 disk_sectors_read, disk_sectors_written;
/* Optional: called after every Disk.read and Disk.write that core makes, after the
 * counters above have been updated (the Mac app uses it to keep its window live and
 * to show progress). NULL, the default, calls nothing. It must not call into core. */
extern void (*disk_progress)(void);

/*
 * Locating the patch targets on a disk holding an installed Rhapsody 5.6 (Mac OS X
 * Server 1.2v3) system: Apple partition map -> Apple_Boot (HFS) and Apple_Rhapsody_UFS
 * partitions; NeXT disk label and UFS superblock in the latter; /mach_kernel and
 * /private/Drivers/ppc/IONDRV.config/ATYRage_ndrv by path; BootX (file of type 'tbxi'
 * in the blessed folder) in the HFS volume. Files are read and written through their
 * block maps, so they may lie anywhere and need not be contiguous.
 */
typedef struct {                /* a located file */
    int kind;                   /* 0 = none, 1 = UFS inode, 2 = HFS data fork */
    u32 size;
    u32 ino;                    /* UFS inode number or HFS file ID */
    u32 db[12], ib[3];          /* UFS: direct and indirect block addresses (fragments) */
    u32 ext[3][2];              /* HFS: data fork extents (first allocation block, count) */
} RFile;

#define RHAP_NINFO 8
typedef struct Rhap {
    Disk *d;
    /* partitions, in 512-byte blocks */
    u32 bootStart, bootBlocks, ufsStart, ufsBlocks;
    /* UFS */
    u64 ufsBase;                                /* byte offset of the file system on the disk */
    u32 bsize, fsize, fsFrags, nindir, inopb, ipg, fpg, ncg, iblkno, cgoffset, cgmask;
    /* HFS */
    u64 hfsAlloc;                               /* byte offset of allocation block 0 */
    u32 hfsAbSize, hfsAbCount;
    /* targets: located and identified (E_OK), else the reason in info[] */
    RFile kernel, rage, bootx;
    int kernelErr, rageErr, bootxErr;
    char msg[160];                              /* why rhap_locate refused the disk */
    char info[RHAP_NINFO][160];                 /* what was found, one line each, for the log */
} Rhap;

/* E_OK: the disk has the Rhapsody partitions and a readable UFS (each target may still be
 * missing or unrecognised: see kernelErr, rageErr, bootxErr and info[]). Otherwise r->msg. */
int  rhap_locate(Rhap *r, Disk *d);
/* UFS path -> file. With mode == NULL only a regular file is accepted; otherwise any
 * type is, and its mode (st_mode bits) is stored. Symbolic links are not followed. */
int  rhap_lookup(Rhap *r, const char *path, RFile *f, u32 *mode);
int  rfile_read(Rhap *r, const RFile *f, u32 off, u32 len, u8 *out);
int  rfile_write(Rhap *r, const RFile *f, u32 off, u32 len, const u8 *data);
int  rfile_extents(Rhap *r, const RFile *f, u32 *count);    /* number of contiguous runs */
int  rhap_open_hfs(Rhap *r, Disk *d, u32 blocks);           /* HFS volume at block 0 of d: BootX only */

#define KERNEL_SIZE 2983828U       /* /mach_kernel of Rhapsody 1.2v3 */
int  clock_state(Rhap *r);
int  clock_apply(Rhap *r, int undo);

int  mode1080_state(Rhap *r);              /* kernel monitor-timing table: 1920x1080 60 Hz */
int  mode1080_apply(Rhap *r, int undo);

int  nvram_state(Rhap *r);                 /* kernel: find the NVRAM partitions early in ppc_init */
int  nvram_apply(Rhap *r, int undo);

/* Boot loader header. The patch is made at run time from the original on the disk.
 * backup: Apple's original header saved by the front end before the patch was
 * applied, or NULL; it is used (after an MD5 check) for undo and for updating an
 * earlier patched header when the build has no built-in original. */
#define BOOTX_HEADER_SIZE 10429U
/* Header versions: Apple's original, the current patched header (v4: like v3, but the
 * boot script no longer touches boot-args), and the earlier patched headers v3 (deletes
 * the display card's "Sime" property, adds srv=1 to boot-args), v2 and v1. */
enum { BOOTX_V_UNKNOWN = 0, BOOTX_V_ORIGINAL, BOOTX_V_CURRENT, BOOTX_V_V2, BOOTX_V_V1, BOOTX_V_V3 };
enum { BOOTX_UNDO_NONE = 0, BOOTX_UNDO_ORIGINAL, BOOTX_UNDO_PREVIOUS };
/* previous: the v2 or v3 header saved by the front end before updating it, or NULL. */
int  bootx_state(Rhap *r, const u8 *backup);             /* v2, v3: ST_OLDPATCH (always updatable) */
int  bootx_apply(Rhap *r, int undo, const u8 *backup, const u8 *previous);  /* E_NOBACKUP: nothing to write */
int  bootx_version(Rhap *r);                             /* BOOTX_V_* of the header on the disk */
int  bootx_undo_source(const u8 *backup, const u8 *previous);   /* BOOTX_UNDO_*: what Undo would write */
int  bootx_read_header(Rhap *r, u8 *out);               /* reads BOOTX_HEADER_SIZE bytes */
int  bootx_is_original(const u8 *header);               /* 1 if header is Apple's original */
int  bootx_is_v2(const u8 *header);                     /* 1 if header is the earlier patched header v2 */
int  bootx_is_v3(const u8 *header);                     /* 1 if header is the earlier patched header v3 */
int  bootx_earlier_version(const u8 *header);           /* BOOTX_V_V2 or BOOTX_V_V3 (updatable without an original), else BOOTX_V_UNKNOWN */
int  bootx_derive(const u8 *orig, u8 *out);             /* patched header from the original; E_OK if it has the known MD5 */
int  bootx_derive_earlier(const u8 *old, u8 *out);      /* patched header from v2 or v3; same check */
int  bootx_has_embedded(void);                          /* 1 if this build has Apple's original built in */

int  rage_state(Rhap *r);
int  rage_read_file(Rhap *r, u8 *out);                  /* reads RAGE_FILE_SIZE bytes */
int  rage_is_original(const u8 *file);                   /* 1 if buffer is the original ATYRage_ndrv */
int  rage_prepare(u8 *driver);                           /* in/out RAGE_DRIVER_SIZE bytes from ATI Driver Update */
int  rage_install(Rhap *r, const u8 *driver);            /* driver must have passed rage_prepare */
int  rage_restore(Rhap *r, const u8 *origFile);          /* origFile must satisfy rage_is_original */

/* The 1920x1080 timing bytes inside Mac OS 9's "ATI Driver Update" file. */
#define ATI_NSITES 8
extern const u32 kAtiSiteOffset[ATI_NSITES];
extern const u8  kAtiSiteOrig[ATI_NSITES];
extern const u8  kAtiSiteNew[ATI_NSITES];
int  ati_state(const u8 bytes[ATI_NSITES]);

/* The four Rage 128 drivers in that file that carry the timing entry. */
#define ATI_NDRIVERS 4
typedef struct { const char *name; u32 firstSite; } AtiDriver;
extern const AtiDriver kAtiDriver[ATI_NDRIVERS];
u32  ati_site_offset(int driver, int site);    /* file offset of one timing byte of one driver */

const char *state_name(int st);
const char *error_name(int err);
#endif
