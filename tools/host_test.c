/* Test harness: runs the portable patch logic against a disk image file. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core.h"
#include "md5.h"

typedef struct { FILE *f; long writes; } FileDisk;
static int fd_read(Disk *d, u32 lba, u32 count, u8 *buf)
{
    FileDisk *fd = (FileDisk *)d->ctx;
    if (!fd->f) return 1;
    if (fseeko(fd->f, (off_t)lba * 512, SEEK_SET)) return 1;
    return fread(buf, 512, count, fd->f) == count ? 0 : 1;
}
static int fd_write(Disk *d, u32 lba, u32 count, const u8 *buf)
{
    FileDisk *fd = (FileDisk *)d->ctx;
    if (fseeko(fd->f, (off_t)lba * 512, SEEK_SET)) return 1;
    fd->writes++;
    return fwrite(buf, 512, count, fd->f) == count ? 0 : 1;
}
static int fails;
#define CHECK(cond, what) do { if (cond) printf("  ok   %s\n", what); else { printf("  FAIL %s\n", what); fails++; } } while (0)

static u8 *slurp(const char *path, long *len)
{
    FILE *f = fopen(path, "rb"); u8 *b; long n;
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    b = malloc(n); if (fread(b, 1, n, f) != (size_t)n) exit(2);
    fclose(f); *len = n; return b;
}

int main(int argc, char **argv)
{
    static Rhap r;
    FileDisk fd; Disk d; long n; u8 *ati, *driver, *orig, *cur;
    int i;
    char hex[33];
    if (argc < 4) { fprintf(stderr, "usage: host_test <rhapsody.img> <other.img> <ATI Driver Update> [v1 BootX header [v2 BootX header [v3 BootX header]]]\n"); return 2; }

    printf("wrong disk:\n");
    fd.f = fopen(argv[2], "r+b"); fd.writes = 0; d.read = fd_read; d.write = fd_write; d.ctx = &fd;
    memset(&r, 0, sizeof(r));
    CHECK(rhap_locate(&r, &d) == E_UNEXPECTED, "a non-Rhapsody disk is refused");
    printf("       (%s)\n", r.msg);
    CHECK(clock_apply(&r, 0) == E_UNEXPECTED, "clock fix refuses");
    CHECK(bootx_apply(&r, 0, NULL, NULL) == E_UNEXPECTED, "boot loader patch refuses");
    CHECK(fd.writes == 0, "no writes were issued");
    fclose(fd.f);

    fd.f = fopen(argv[1], "r+b"); fd.writes = 0;
    printf("locating:\n");
    disk_sectors_read = 0;
    CHECK(rhap_locate(&r, &d) == E_OK, "Rhapsody partitions and UFS found");
    for (i = 0; i < RHAP_NINFO; i++) if (r.info[i][0]) printf("       %s\n", r.info[i]);
    printf("       (%lu sectors read)\n", (unsigned long)disk_sectors_read);
    CHECK(r.kernelErr == E_OK, "/mach_kernel located and identified");
    CHECK(r.rageErr == E_OK, "ATYRage_ndrv located");
    CHECK(r.bootxErr == E_OK, "BootX located");
    CHECK(fd.writes == 0, "locating wrote nothing");

    printf("clock fix:\n");
    CHECK(clock_state(&r) == ST_ORIGINAL, "starts original");
    CHECK(clock_apply(&r, 0) == E_OK && clock_state(&r) == ST_PATCHED, "apply");
    CHECK(clock_apply(&r, 0) == E_OK, "apply again is a no-op");
    CHECK(clock_apply(&r, 1) == E_OK && clock_state(&r) == ST_ORIGINAL, "undo");

    printf("1920x1080 in the kernel's monitor timing table:\n");
    CHECK(mode1080_state(&r) == ST_ORIGINAL, "starts original");
    CHECK(mode1080_apply(&r, 0) == E_OK && mode1080_state(&r) == ST_PATCHED, "apply");
    { u8 e[8]; rfile_read(&r, &r.kernel, 2285972U, 8, e);
      CHECK(memcmp(e, "\x00\x00\x01\xFE\xD1\xC0\x05\x00", 8) == 0, "entry on disk equals the Perl script's result"); }
    CHECK(mode1080_apply(&r, 0) == E_OK, "apply again is a no-op");
    CHECK(mode1080_apply(&r, 1) == E_OK && mode1080_state(&r) == ST_ORIGINAL, "undo");

    printf("kernel: find the NVRAM partitions early:\n");
    CHECK(nvram_state(&r) == ST_ORIGINAL, "starts original");
    CHECK(nvram_apply(&r, 0) == E_OK && nvram_state(&r) == ST_PATCHED, "apply");
    { u8 e[4]; rfile_read(&r, &r.kernel, 2232204U, 4, e);
      CHECK(memcmp(e, "\x4B\xFF\xF6\x89", 4) == 0, "word at the mapped location is 4BFFF689"); }
    CHECK(nvram_apply(&r, 0) == E_OK, "apply again is a no-op");
    CHECK(nvram_apply(&r, 1) == E_OK && nvram_state(&r) == ST_ORIGINAL, "undo");
    CHECK(clock_apply(&r, 0) == E_OK && mode1080_apply(&r, 0) == E_OK && nvram_apply(&r, 0) == E_OK &&
          rhap_locate(&r, &d) == E_OK && r.kernelErr == E_OK, "kernel with all three kernel patches is still identified");
    CHECK(clock_apply(&r, 1) == E_OK && mode1080_apply(&r, 1) == E_OK && nvram_apply(&r, 1) == E_OK, "all three undone");

    printf("boot loader header (%s):\n", bootx_has_embedded() ? "original built in" : "no built-in original");
    { static u8 h[BOOTX_HEADER_SIZE], backup[BOOTX_HEADER_SIZE], derived[BOOTX_HEADER_SIZE], bad[BOOTX_HEADER_SIZE],
                d2[BOOTX_HEADER_SIZE], bade[BOOTX_HEADER_SIZE];
      static const char kV4[] = "fc29bfff1cb6ea1a0d2007d3a081dbc6", kV3[] = "5388633d06639c53083924a33cb071ce",
                        kV2[] = "c4ef4ddecc968378a9622c8b3d304e9f";
      long w, hl, h2l, h3l; int emb = bootx_has_embedded(), k;
      char what[160];
      u8 *v1 = slurp(argc > 4 ? argv[4] : "/dev/null", &hl);
      u8 *v2 = slurp(argc > 5 ? argv[5] : "/dev/null", &h2l);
      u8 *v3 = slurp(argc > 6 ? argv[6] : "/dev/null", &h3l);
#define DISK_MD5_IS(m) (bootx_read_header(&r, h) == E_OK && (md5_hex(h, BOOTX_HEADER_SIZE, hex), strcmp(hex, m) == 0))
#define CHECKF(cond, ...) do { sprintf(what, __VA_ARGS__); CHECK(cond, what); } while (0)
      CHECK(bootx_state(&r, NULL) == ST_ORIGINAL && bootx_version(&r) == BOOTX_V_ORIGINAL, "starts original");
      CHECK(bootx_read_header(&r, backup) == E_OK && bootx_is_original(backup), "original read from the disk (the app's backup)");
      CHECK(bootx_derive(backup, derived) == E_OK, "patched header (v4) derived at run time");
      md5_hex(derived, BOOTX_HEADER_SIZE, hex);
      CHECK(strcmp(hex, kV4) == 0, "derived header has the v4 MD5");
      CHECK(bootx_earlier_version(derived) == BOOTX_V_UNKNOWN && !bootx_is_original(derived), "v4 is neither an earlier version nor the original");
      memcpy(bad, backup, BOOTX_HEADER_SIZE); bad[5000] ^= 1;
      CHECK(bootx_derive(bad, d2) == E_BADSOURCE, "derive refuses a damaged original");
      CHECK(bootx_apply(&r, 0, NULL, NULL) == E_OK && bootx_state(&r, NULL) == ST_PATCHED, "apply without a backup");
      CHECK(DISK_MD5_IS(kV4) && bootx_version(&r) == BOOTX_V_CURRENT, "header on disk is v4");
      CHECK(bootx_apply(&r, 0, NULL, NULL) == E_OK, "apply again is a no-op");
      w = fd.writes;
      if (emb) {
        CHECK(bootx_undo_source(NULL, NULL) == BOOTX_UNDO_ORIGINAL, "undo source: the built-in original");
        CHECK(bootx_apply(&r, 1, NULL, NULL) == E_OK && bootx_state(&r, NULL) == ST_ORIGINAL, "undo from the built-in original");
        CHECK(bootx_apply(&r, 0, NULL, NULL) == E_OK && bootx_state(&r, NULL) == ST_PATCHED, "apply again");
      } else {
        CHECK(bootx_undo_source(NULL, NULL) == BOOTX_UNDO_NONE, "undo source: none");
        CHECK(bootx_apply(&r, 1, NULL, NULL) == E_NOBACKUP && fd.writes == w, "undo without a backup refused, nothing written");
        CHECK(bootx_apply(&r, 1, bad, NULL) == E_NOBACKUP && fd.writes == w, "undo with a damaged backup refused, nothing written");
        CHECK(bootx_state(&r, NULL) == ST_PATCHED, "disk still patched");
      }
      CHECK(bootx_undo_source(backup, NULL) == BOOTX_UNDO_ORIGINAL, "undo source with the backup: the original");
      CHECK(bootx_apply(&r, 1, backup, NULL) == E_OK && bootx_state(&r, NULL) == ST_ORIGINAL, "undo with the backup");
      bootx_read_header(&r, h);
      CHECK(memcmp(h, backup, BOOTX_HEADER_SIZE) == 0, "disk holds the original again");

      /* v2 (0.2-0.6) and v3 (0.7) share the additions region with v4: both are updated in
       * every build, and either can be the "previous" file that Undo puts back. */
      for (k = 0; k < 2; k++) {
        const u8 *e = k ? v3 : v2; long el = k ? h3l : h2l;
        const char *nm = k ? "v3" : "v2", *em = k ? kV3 : kV2;
        int ev = k ? BOOTX_V_V3 : BOOTX_V_V2;
        if (el != 10429) { printf("  (no %s header given; %s tests skipped)\n", nm, nm); continue; }
        printf("  -- earlier patched header %s --\n", nm);
        md5_hex(e, BOOTX_HEADER_SIZE, hex);
        CHECKF(strcmp(hex, em) == 0 && bootx_earlier_version(e) == ev, "given %s header has the %s MD5 and is recognised as %s", nm, nm, nm);
        CHECKF(bootx_derive_earlier(e, d2) == E_OK && memcmp(d2, derived, BOOTX_HEADER_SIZE) == 0,
               "%s -> v4 equals original -> v4, byte for byte", nm);
        CHECK(bootx_derive(e, d2) == E_BADSOURCE && bootx_derive_earlier(backup, d2) == E_BADSOURCE &&
              bootx_derive_earlier(derived, d2) == E_BADSOURCE, "each derivation refuses the other's input, and v4 as input");
        memcpy(bade, e, BOOTX_HEADER_SIZE); bade[3000] ^= 1;
        CHECKF(bootx_derive_earlier(bade, d2) == E_BADSOURCE, "derivation refuses a damaged %s", nm);
        rfile_write(&r, &r.bootx, 0, 10429U, e);
        CHECKF(bootx_version(&r) == ev && bootx_state(&r, NULL) == ST_OLDPATCH, "%s detected; updatable without any original", nm);
        CHECKF(bootx_apply(&r, 0, NULL, NULL) == E_OK && bootx_state(&r, NULL) == ST_PATCHED && DISK_MD5_IS(kV4),
               "%s updated to v4 with no backup and no previous file", nm);
        if (emb) {
          CHECK(bootx_undo_source(NULL, e) == BOOTX_UNDO_ORIGINAL, "undo source with a previous file: still the built-in original");
          CHECK(bootx_apply(&r, 1, NULL, e) == E_OK && bootx_version(&r) == BOOTX_V_ORIGINAL, "undo of v4 writes the original");
          rfile_write(&r, &r.bootx, 0, 10429U, e);
          CHECKF(bootx_apply(&r, 0, NULL, NULL) == E_OK && DISK_MD5_IS(kV4), "%s updated again", nm);
        } else {
          CHECKF(bootx_undo_source(NULL, e) == BOOTX_UNDO_PREVIOUS, "undo source without an original: the previous %s", nm);
          w = fd.writes;
          CHECK(bootx_apply(&r, 1, NULL, bade) == E_NOBACKUP && fd.writes == w, "undo with a damaged previous file refused, nothing written");
          CHECK(bootx_apply(&r, 1, NULL, derived) == E_NOBACKUP && fd.writes == w, "a v4 header is not accepted as the previous file");
          CHECKF(bootx_apply(&r, 1, NULL, e) == E_OK && bootx_version(&r) == ev && DISK_MD5_IS(em),
                 "undo of v4 puts back the previous %s header", nm);
          w = fd.writes;
          CHECKF(bootx_apply(&r, 1, NULL, e) == E_NOBACKUP && fd.writes == w, "from %s, undo without an original refused, nothing written", nm);
          CHECKF(bootx_apply(&r, 0, NULL, NULL) == E_OK && DISK_MD5_IS(kV4), "%s updated again", nm);
        }
        CHECK(bootx_apply(&r, 1, backup, e) == E_OK && bootx_version(&r) == BOOTX_V_ORIGINAL,
              "with backup and previous file, undo of v4 writes the original");
        rfile_write(&r, &r.bootx, 0, 10429U, e);
        CHECKF(bootx_apply(&r, 1, backup, NULL) == E_OK && bootx_version(&r) == BOOTX_V_ORIGINAL, "undo straight from %s with the backup", nm);
      }

      if (hl == 10429) {
        printf("  -- first patched header v1 --\n");
        rfile_write(&r, &r.bootx, 0, 10429U, v1);
        CHECK(bootx_version(&r) == BOOTX_V_V1 && bootx_state(&r, backup) == ST_OLDPATCH, "v1 detected (with backup)");
        if (emb) {
          CHECK(bootx_state(&r, NULL) == ST_OLDPATCH, "v1 can be updated without a backup");
          CHECK(bootx_apply(&r, 0, NULL, NULL) == E_OK && bootx_state(&r, NULL) == ST_PATCHED, "v1 updated from the built-in original");
          CHECK(bootx_apply(&r, 1, NULL, NULL) == E_OK && bootx_state(&r, NULL) == ST_ORIGINAL, "undo after update");
          rfile_write(&r, &r.bootx, 0, 10429U, v1);
        } else {
          w = fd.writes;
          CHECK(bootx_state(&r, NULL) == ST_OLDPATCH_STUCK, "without a backup: v1 that cannot be updated");
          CHECK(bootx_apply(&r, 0, NULL, NULL) == E_NOBACKUP && fd.writes == w, "update of v1 without a backup refused, nothing written");
          CHECK(bootx_apply(&r, 0, bad, NULL) == E_NOBACKUP && fd.writes == w, "update of v1 with a damaged backup refused, nothing written");
          CHECK(h2l != 10429 || (bootx_apply(&r, 0, NULL, v2) == E_NOBACKUP && fd.writes == w),
                "a previous (v2) file does not make v1 updatable");
          CHECK(h3l != 10429 || (bootx_apply(&r, 0, NULL, v3) == E_NOBACKUP && fd.writes == w),
                "a previous (v3) file does not make v1 updatable");
          CHECK(h3l != 10429 || (bootx_apply(&r, 1, NULL, v3) == E_NOBACKUP && fd.writes == w),
                "undo of v1 with only a previous (v3) file refused, nothing written");
        }
        CHECK(bootx_apply(&r, 0, backup, NULL) == E_OK && bootx_state(&r, NULL) == ST_PATCHED && DISK_MD5_IS(kV4),
              "v1 updated with the backup; equals a fresh apply");
        CHECK(bootx_apply(&r, 1, backup, NULL) == E_OK && bootx_state(&r, NULL) == ST_ORIGINAL, "undo after update");
        rfile_write(&r, &r.bootx, 0, 10429U, v1);
        CHECK(bootx_apply(&r, 1, backup, NULL) == E_OK && bootx_state(&r, NULL) == ST_ORIGINAL, "undo straight from v1");
        CHECK(bootx_derive(v1, d2) == E_BADSOURCE && bootx_derive_earlier(v1, d2) == E_BADSOURCE, "derivations refuse v1 as input");
      } else printf("  (no v1 header given; v1 tests skipped)\n");

      memcpy(h, backup, BOOTX_HEADER_SIZE); h[0] = 'X';
      rfile_write(&r, &r.bootx, 0, 10429U, h);
      w = fd.writes;
      CHECK(bootx_state(&r, backup) == ST_UNKNOWN && bootx_apply(&r, 0, backup, v2) == E_UNEXPECTED
            && bootx_apply(&r, 1, backup, v2) == E_UNEXPECTED && fd.writes == w, "unrecognised header refused, nothing written");
      rfile_write(&r, &r.bootx, 0, 10429U, backup);
      CHECK(bootx_state(&r, NULL) == ST_ORIGINAL, "original restored for the following tests");
      free(v1); free(v2); free(v3); }

    printf("Rage 128 driver:\n");
    ati = slurp(argv[3], &n);
    CHECK(n == (long)ATI_FILE_SIZE, "ATI Driver Update has the expected size");
    driver = malloc(RAGE_DRIVER_SIZE); memcpy(driver, ati + ATI_DRIVER_OFFSET, RAGE_DRIVER_SIZE);
    CHECK(rage_prepare(driver) == E_OK, "driver prepared from the unpatched ATI file");
    { u8 *d2 = malloc(RAGE_DRIVER_SIZE); int i; memcpy(d2, ati + ATI_DRIVER_OFFSET, RAGE_DRIVER_SIZE);
      for (i = 0; i < ATI_NSITES; i++) d2[kAtiSiteOffset[i] - ATI_DRIVER_OFFSET] = kAtiSiteNew[i];
      CHECK(rage_prepare(d2) == E_OK && memcmp(d2, driver, RAGE_DRIVER_SIZE) == 0, "same result from the timing-patched ATI file");
      memcpy(d2, ati + ATI_DRIVER_OFFSET, RAGE_DRIVER_SIZE); d2[55745] = 0x09;
      memcpy(d2 + 0x1358, "\x48\x00\x00\x44", 4); memcpy(d2 + 0x1380, "\x48\x00\x00\x1c", 4);
      CHECK(rage_prepare(d2) == E_OK && memcmp(d2, driver, RAGE_DRIVER_SIZE) == 0, "same result from an already-prepared driver");
      md5_hex(driver, RAGE_DRIVER_SIZE, hex);
      CHECK(strcmp(hex, "a3d408330b326ef32a4e2e71662e52e0") == 0, "prepared driver equals ATYRage128y_ndrv v3");
      memcpy(d2, ati + ATI_DRIVER_OFFSET, RAGE_DRIVER_SIZE); d2[0x1381] = 0x86;
      CHECK(rage_prepare(d2) == E_BADSOURCE, "an unexpected init-code word is rejected");
      memcpy(d2, driver, RAGE_DRIVER_SIZE);
      d2[100] ^= 1; CHECK(rage_prepare(d2) == E_BADSOURCE, "a damaged driver is rejected"); free(d2); }
    orig = malloc(RAGE_FILE_SIZE); cur = malloc(RAGE_FILE_SIZE);
    CHECK(rage_state(&r) == ST_ORIGINAL, "starts original");
    CHECK(rage_read_file(&r, orig) == E_OK && rage_is_original(orig), "backup of the original taken");
    CHECK(rage_install(&r, driver) == E_OK && rage_state(&r) == ST_PATCHED, "install");
    rage_read_file(&r, cur); md5_hex(cur, RAGE_FILE_SIZE, hex);
    CHECK(strcmp(hex, "ded3c71b249a4ec627f6bd1d349c979c") == 0, "file on disk equals the Perl installer's result");
    CHECK(rage_install(&r, driver) == E_OK && rage_state(&r) == ST_PATCHED, "install again is a no-op");
    CHECK(rage_restore(&r, cur) == E_NOBACKUP, "restore refuses a backup that is not the original");
    CHECK(rage_restore(&r, orig) == E_OK && rage_state(&r) == ST_ORIGINAL, "restore");
    { /* earlier installs: v2 lacks the two init-code words, v1 also has the lower version byte */
      u8 *old = malloc(RAGE_FILE_SIZE); int v;
      memcpy(old, driver, RAGE_DRIVER_SIZE); memset(old + RAGE_DRIVER_SIZE, 0, RAGE_FILE_SIZE - RAGE_DRIVER_SIZE);
      memcpy(old + 0x1358, "\x41\x82\x00\x44", 4); memcpy(old + 0x1380, "\x41\x82\x00\x1c", 4);
      for (v = 2; v >= 1; v--) {
        char what[80];
        if (v == 1) old[55745] = 0x01;
        md5_hex(old, RAGE_FILE_SIZE, hex);
        sprintf(what, "installed v%d contents built (MD5 %s)", v, hex);
        CHECK(strcmp(hex, v == 2 ? "670a9de0722095a8f954d4841d284b1c" : "7a2128ad5eaae2a2354c476e43132683") == 0, what);
        CHECK(rfile_write(&r, &r.rage, 0, RAGE_FILE_SIZE, old) == E_OK && rage_read_file(&r, cur) == E_OK && memcmp(cur, old, RAGE_FILE_SIZE) == 0, "earlier version written to the disk");
        sprintf(what, "installed v%d detected as earlier version", v); CHECK(rage_state(&r) == ST_OLDPATCH, what);
        sprintf(what, "installed v%d upgraded", v); CHECK(rage_install(&r, driver) == E_OK && rage_state(&r) == ST_PATCHED, what);
        rage_read_file(&r, cur); md5_hex(cur, RAGE_FILE_SIZE, hex);
        CHECK(strcmp(hex, "ded3c71b249a4ec627f6bd1d349c979c") == 0, "upgraded file equals a fresh install");
        sprintf(what, "undo after upgrade from v%d restores the original", v);
        CHECK(rage_restore(&r, orig) == E_OK && rage_state(&r) == ST_ORIGINAL, what);
        rage_read_file(&r, cur); CHECK(memcmp(cur, orig, RAGE_FILE_SIZE) == 0, "file on disk equals the backup");
      }
      CHECK(rfile_write(&r, &r.rage, 0, RAGE_FILE_SIZE, old) == E_OK && rage_restore(&r, orig) == E_OK && rage_state(&r) == ST_ORIGINAL, "undo straight from installed v1");
      free(old); }

    printf("damaged or different disks (each change is undone afterwards):\n");
    {   /* Each case changes the disk, locates again and checks that the affected patch
         * refuses without writing; the unaffected ones must still be recognised. */
        static u8 save[1024], buf[1024];
        RFile dir; u32 mode, o; long w; u64 ioff;
        u32 cg, frag;
        const u8 *bk = NULL;

        /* a different kernel: one byte changed outside the patch sites */
        rfile_read(&r, &r.kernel, 1000, 1, save); buf[0] = save[0] ^ 0xFF;
        rfile_write(&r, &r.kernel, 1000, 1, buf);
        w = fd.writes;
        CHECK(rhap_locate(&r, &d) == E_OK && r.kernelErr != E_OK && r.rageErr == E_OK && r.bootxErr == E_OK,
              "different kernel: not identified, other targets still found");
        printf("       (%s)\n", r.info[2]);
        CHECK(clock_state(&r) == ST_UNKNOWN && clock_apply(&r, 0) == E_UNEXPECTED && clock_apply(&r, 1) == E_UNEXPECTED &&
              mode1080_apply(&r, 0) == E_UNEXPECTED && nvram_apply(&r, 0) == E_UNEXPECTED && fd.writes == w, "different kernel: kernel patches refuse, nothing written");
        r.kernelErr = E_OK; rfile_write(&r, &r.kernel, 1000, 1, save);

        /* one clock-fix site holds an unexpected word */
        rhap_locate(&r, &d);
        rfile_read(&r, &r.kernel, 2236168U, 4, save); memcpy(buf, "\x12\x34\x56\x78", 4);
        rfile_write(&r, &r.kernel, 2236168U, 4, buf);
        w = fd.writes;
        CHECK(rhap_locate(&r, &d) == E_OK && r.kernelErr == E_OK, "corrupt clock site: kernel still identified (sites are masked)");
        CHECK(clock_state(&r) == ST_UNKNOWN && clock_apply(&r, 0) == E_UNEXPECTED && clock_apply(&r, 1) == E_UNEXPECTED &&
              fd.writes == w, "corrupt clock site: clock fix refuses, nothing written");
        CHECK(mode1080_state(&r) == ST_ORIGINAL, "corrupt clock site: 1080 patch still recognised");
        rfile_write(&r, &r.kernel, 2236168U, 4, save);

        /* damaged directory entry in IONDRV.config */
        rhap_locate(&r, &d);
        CHECK(rhap_lookup(&r, "/private/Drivers/ppc/IONDRV.config", &dir, &mode) == E_OK && (mode & 0170000U) == 0040000U,
              "IONDRV.config found as a directory");
        rfile_read(&r, &dir, 0, 1024, save); memcpy(buf, save, 1024);
        buf[4] = 0; buf[5] = 3;                         /* first entry's d_reclen = 3 */
        rfile_write(&r, &dir, 0, 1024, buf);
        w = fd.writes;
        CHECK(rhap_locate(&r, &d) == E_OK && r.rageErr != E_OK && r.kernelErr == E_OK, "damaged directory: driver file not located");
        printf("       (%s)\n", r.info[3]);
        CHECK(rage_state(&r) == ST_UNKNOWN && rage_install(&r, driver) == E_UNEXPECTED && rage_restore(&r, orig) == E_UNEXPECTED &&
              fd.writes == w, "damaged directory: driver patch refuses, nothing written");
        r.rageErr = E_OK; rfile_write(&r, &dir, 0, 1024, save);

        /* absent file: its name changed in the directory */
        rhap_locate(&r, &d);
        rfile_read(&r, &dir, 0, 1024, save); memcpy(buf, save, 1024);
        for (o = 8; o + 12 <= 1024; o++) if (!memcmp(buf + o, "ATYRage_ndrv", 12) && buf[o - 1] == 12) { buf[o] = 'Q'; break; }
        rfile_write(&r, &dir, 0, 1024, buf);
        w = fd.writes;
        CHECK(rhap_locate(&r, &d) == E_OK && r.rageErr != E_OK, "absent file: driver file not located");
        printf("       (%s)\n", r.info[3]);
        CHECK(rage_install(&r, driver) == E_UNEXPECTED && fd.writes == w, "absent file: driver patch refuses, nothing written");
        r.rageErr = E_OK; rfile_write(&r, &dir, 0, 1024, save);

        /* truncated kernel (inode size) and damaged inode (block address outside the fs) */
        rhap_locate(&r, &d);
        cg = r.kernel.ino / r.ipg;
        frag = r.fpg * cg + r.cgoffset * (cg & ~r.cgmask) + r.iblkno + ((r.kernel.ino % r.ipg) / r.inopb) * (r.bsize / r.fsize);
        ioff = r.ufsBase + (u64)frag * r.fsize + (r.kernel.ino % r.inopb) * 128;
        disk_read_range(&d, ioff, 128, save); memcpy(buf, save, 128);
        buf[15] -= 4;                                   /* size - 4 */
        disk_write_range(&d, ioff, 128, buf);
        w = fd.writes;
        CHECK(rhap_locate(&r, &d) == E_OK && r.kernelErr != E_OK, "truncated kernel: not identified");
        printf("       (%s)\n", r.info[2]);
        CHECK(clock_apply(&r, 0) == E_UNEXPECTED && mode1080_apply(&r, 0) == E_UNEXPECTED && fd.writes == w,
              "truncated kernel: kernel patches refuse, nothing written");
        memcpy(buf, save, 128); buf[88] = 0x7F;          /* single-indirect block address far outside */
        disk_write_range(&d, ioff, 128, buf);
        w = fd.writes;
        CHECK(rhap_locate(&r, &d) == E_OK && r.kernelErr != E_OK && clock_apply(&r, 0) == E_UNEXPECTED && fd.writes == w,
              "damaged kernel inode: refused, nothing written");
        printf("       (%s)\n", r.info[2]);
        disk_write_range(&d, ioff, 128, save);

        /* damaged UFS superblock: the whole disk is refused */
        rhap_locate(&r, &d);
        ioff = r.ufsBase + 8192 + 1024;
        disk_read_range(&d, ioff, 512, save); memcpy(buf, save, 512); buf[1372 - 1024] ^= 0xFF;
        disk_write_range(&d, ioff, 512, buf);
        w = fd.writes;
        CHECK(rhap_locate(&r, &d) == E_UNEXPECTED && clock_apply(&r, 0) == E_UNEXPECTED && bootx_apply(&r, 0, bk, NULL) == E_UNEXPECTED &&
              rage_install(&r, driver) == E_UNEXPECTED && fd.writes == w, "damaged superblock: disk refused, nothing written");
        printf("       (%s)\n", r.msg);
        disk_write_range(&d, ioff, 512, save);

        CHECK(rhap_locate(&r, &d) == E_OK && r.kernelErr == E_OK && r.rageErr == E_OK && r.bootxErr == E_OK &&
              clock_state(&r) == ST_ORIGINAL && mode1080_state(&r) == ST_ORIGINAL && nvram_state(&r) == ST_ORIGINAL &&
              rage_state(&r) == ST_ORIGINAL &&
              bootx_state(&r, NULL) == ST_ORIGINAL, "everything back to the original state");
    }

    printf("ATI timing states:\n");
    { u8 b[ATI_NSITES]; int i; for (i = 0; i < ATI_NSITES; i++) b[i] = ati[kAtiSiteOffset[i]];
      CHECK(ati_state(b) == ST_ORIGINAL, "unpatched file reads as original");
      for (i = 0; i < ATI_NSITES; i++) b[i] = kAtiSiteNew[i];
      CHECK(ati_state(b) == ST_PATCHED, "patched bytes read as applied");
      b[3] = 0; CHECK(ati_state(b) == ST_UNKNOWN, "mixed bytes read as unrecognised");
      { int k, ok = 1; for (k = 0; k < ATI_NDRIVERS; k++) { for (i = 0; i < ATI_NSITES; i++) b[i] = ati[ati_site_offset(k, i)]; if (ati_state(b) != ST_ORIGINAL) ok = 0; }
        CHECK(ok, "all four Rage 128 drivers found unpatched at their offsets"); }
      CHECK(ati_site_offset(0, 7) == kAtiSiteOffset[7], "first driver's offsets equal the original list"); }

    fclose(fd.f);
    printf("%s (%d failures, %ld sector writes)\n", fails ? "FAILED" : "ALL PASSED", fails, fd.writes);
    return fails ? 1 : 0;
}
