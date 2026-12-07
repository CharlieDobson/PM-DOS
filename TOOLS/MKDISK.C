/*=====================================================================
 * MKDISK.C - build PM-DOS disk images
 *
 *   mkdisk out.img boot.bin [opts] [files...]   1.44M FAT12 boot floppy
 *   mkdisk -hd16 <MB> out.img [opts] [files...] MBR + FAT16 hard disk
 *   mkdisk -hd32 <MB> out.img [opts] [files...] MBR + FAT32 hard disk
 *
 *   options for either kind:
 *     -label <name> the volume label - the root directory entry and
 *                   the BPB's copy of it both - PM-DOS unless given.
 *                   Eleven characters, upper-cased; quote a space.
 *                   The test disk is "PM-DOS TEST", so that a VOL
 *                   tells the two floppies apart
 *     -dir <name>   anywhere in the file list: everything after it
 *                   goes into this subdirectory of the root (one
 *                   level; a second -dir starts another directory
 *                   in the root, it does not nest)
 *
 *   floppy options:
 *     -nolfn        leave out the long-file-name test set that a
 *                   floppy otherwise carries in its root.  The boot
 *                   disk is built with it: those files are test
 *                   material and the test disk carries them
 *
 *   hard-disk options:
 *     -mbr <file>   install this 512-byte MBR bootstrap (its first
 *                   1BEh bytes; the partition table and signature are
 *                   ours) and mark the partition active
 *     -vbr <file>   install this 512-byte volume boot record (its
 *                   jump and its code from the end of the BPB up; the
 *                   BPB in between is ours) - stage 1 of the boot
 *     -s2 <file>    stage 2, written into the partition's reserved
 *                   sectors.  Required with -vbr: stage 1 does
 *                   nothing but load it.
 *     -frag         deliberately scatter every file across alternate
 *                   clusters, to prove the loader really walks the
 *                   FAT rather than reading straight through
 *     -geom H S     the disk's geometry, H heads of S sectors (16 and
 *                   63 unless given): the partition starts on track 1
 *                   of it, and the BPB and the table's CHS fields carry
 *                   it.  -geom 64 32 is what a BIOS makes of a Zip
 *                   disk
 *
 * Floppy images take their boot sector from boot.bin.  On floppies,
 * and on bootable hard disks, the first two files IN THE ROOT are
 * expected to be PMIO.SYS and PMDOS.SYS and get System+Hidden+ReadOnly;
 * RMDOS.SYS gets the same wherever in the root's list it comes, by
 * name.  A disk whose every file goes into a -dir has no
 * system files, which is what the test disk wants.  Disks use
 * 63 sectors/track, 16 heads (the matching DOSBox imgmount line is
 * printed on completion).
 *
 * Compiles with Open Watcom (wcl386 -bt=nt), MSVC, or anything sane.
 *===================================================================*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>

#define SECSIZE     512
/* The hard-disk geometry: 63 sectors a track and 16 heads unless -geom
   says otherwise (a Zip disk's BIOS calls it 64 heads of 32 sectors) */
static unsigned SPT = 63;
static unsigned HEADS = 16;
#define SECPERCYL   ((uint32_t)SPT * HEADS)

/* Stage 2 placement - must match S2_* in INC\PMDOS.INC */
#define S2_SECTORS  8
#define S2_START16  1                   /* FAT16: right after the VBR   */
#define S2_START32  9                   /* FAT32: past FSInfo + backup  */

static uint8_t *image;
static long img_secs;
static long held_secs;                  /* the front of it, in memory */

/* -spc: sectors per cluster, forced.  Zero means "pick it from the
   volume size", which is what FORMAT does and what every image built
   before v0.32 got by having no choice. */
static uint32_t opt_spc = 0;

/* -label: the volume label, as the root directory entry and the BPB's
   copy of it carry it - eleven characters, space-padded, upper case.
   PM-DOS unless the command line says otherwise; the test floppy says
   otherwise, so that a VOL tells the two disks apart. */
static uint8_t vol_label[12] = "PM-DOS     ";

static void set_label(const char *s)
{
    int i;
    memset(vol_label, ' ', 11);
    for (i = 0; i < 11 && s[i]; i++)
        vol_label[i] = (uint8_t)toupper(s[i]);
    if (s[i])
        fprintf(stderr, "-label: \"%s\" cut to eleven characters\n", s);
}

/* ------------------------------------------------------------------ */
static uint8_t *sec(long lba)
{
    if (lba < 0 || lba >= held_secs) {
        fprintf(stderr, "sector %ld is past the %ld held in memory\n", lba, held_secs);
        exit(1);
    }
    return image + lba * SECSIZE;
}

/* How many entries a "-dir" subdirectory is built to hold.  Generous
   on purpose: the test set passed 250 files in v0.60 and grows every
   release, and the failure mode of being too small is an image that
   is quietly missing whichever ones came last. */
#define SUBDIR_ENTS 384UL

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

/* ------------------------------------------------------------------ */
static void name83(const char *path, uint8_t *out)
{
    const char *base = path, *p;
    int i;

    for (p = path; *p; p++)
        if (*p == '\\' || *p == '/' || *p == ':')
            base = p + 1;

    memset(out, ' ', 11);
    for (i = 0; *base && *base != '.' && i < 8; base++, i++)
        out[i] = (uint8_t)toupper(*base);
    while (*base && *base != '.')
        base++;
    if (*base == '.') {
        base++;
        for (i = 8; *base && i < 11; base++, i++)
            out[i] = (uint8_t)toupper(*base);
    }
}

/* RMDOS.SYS is the kernel's as much as the first two are - the DOS it
   leaves in charge under Windows - and the kernel opens it by name in
   the root of the boot drive.  It is not one of the first two on any
   list, so it is known by name: de is a directory entry name83 has
   filled in.  RMCD.SYS was marked here too until it became an ordinary
   file, which SYS no longer carries. */
static int rm_sysfile( const uint8_t *de )
{
    return memcmp( de, "RMDOS   SYS", 11 ) == 0;
}

static void stamp(uint8_t *de)
{
    de[22] = 0x00; de[23] = 0x60;                   /* 12:00:00       */
    de[24] = (uint8_t)(6 | ((8 & 7) << 5));         /* 2026-08-06     */
    de[25] = (uint8_t)(((2026 - 1980) << 1) | (8 >> 3));
}

/*=====================================================================
 * VFAT long-file-name test entries (the v0.11 read side needs disks
 * that already CARRY long names before the kernel can write any).
 * This C code is also the reference for the Phase-2 assembly: the
 * checksum, the fragment layout, the FFFF padding, all of it.
 *===================================================================*/
static uint8_t lfn_cksum(const uint8_t *n)
{
    uint8_t s = 0;
    int i;
    for (i = 0; i < 11; i++)
        s = (uint8_t)(((s & 1) << 7) + (s >> 1) + n[i]);
    return s;
}

/* write the LFN chain for lname in front of the 8.3 entry to come.
   de = where the chain starts; returns the number of entries used.
   Fragments go last-part-first: sequence N|40h down to 1. */
static int lfn_chain(uint8_t *de, const char *lname,
                     const uint8_t *short11)
{
    static const int ofs[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
    int len = (int)strlen(lname), nfrag = (len + 12) / 13, f, i;
    uint8_t ck = lfn_cksum(short11);

    for (f = 0; f < nfrag; f++) {
        int seq = nfrag - f;
        uint8_t *e = de + f * 32;
        memset(e, 0, 32);
        for (i = 0; i < 13; i++) {          /* padding first: FFFF */
            e[ofs[i]] = 0xFF; e[ofs[i] + 1] = 0xFF;
        }
        e[0]  = (uint8_t)(seq | (f == 0 ? 0x40 : 0));
        e[11] = 0x0F;
        e[13] = ck;
        for (i = 0; i < 13; i++) {
            int pos = (seq - 1) * 13 + i;
            if (pos > len) break;           /* the rest stays FFFF */
            e[ofs[i]]     = (uint8_t)(pos == len ? 0 : lname[pos]);
            e[ofs[i] + 1] = 0;              /* 0000 terminates */
        }
    }
    return nfrag;
}

/* FAT12 entry write (the floppy planting needs two of its own) */
static void fat12_set(uint8_t *fat, int c, int v)
{
    int off = c + c / 2;
    if (c & 1) {
        fat[off]     = (uint8_t)((fat[off] & 0x0F) | ((v << 4) & 0xF0));
        fat[off + 1] = (uint8_t)((v >> 4) & 0xFF);
    } else {
        fat[off]     = (uint8_t)(v & 0xFF);
        fat[off + 1] = (uint8_t)((fat[off + 1] & 0xF0) | ((v >> 8) & 0x0F));
    }
}

/* A CHS triple for the partition table, from the disk's geometry.  Past
   cylinder 1023, which is as far as CHS reaches, it stays at 1023, the
   last head and the last sector, as MKMULTI's does and as every tool has
   since disks passed 8GB: the LBA fields are the real answer, and these
   are there so that something reading only CHS sees a legal value rather
   than a wrapped one. */
static void putchs( uint8_t *p, uint32_t lba )
{
    uint32_t cyl = lba / SECPERCYL;
    uint32_t head = ( lba / SPT ) % HEADS;
    uint32_t sector = lba % SPT + 1;

    if ( cyl > 1023 ) {
        cyl = 1023;
        head = HEADS - 1;
        sector = SPT;
    }
    p[0] = (uint8_t)head;
    p[1] = (uint8_t)( sector | ( ( cyl >> 2 ) & 0xC0 ) );
    p[2] = (uint8_t)( cyl & 0xFF );
}

/* the root entries a long name takes: its pieces and the short entry */
static int lfn_entries( const char *lname )
{
    return ( (int)strlen( lname ) + 12 ) / 13 + 1;
}

/* load a signed 512-byte boot sector file */
static int load_bootsec(const char *path, uint8_t *buf)
{
    FILE *f = fopen(path, "rb");
    long  n;
    if (!f) { perror(path); return 1; }
    n = fread(buf, 1, SECSIZE, f);
    fclose(f);
    if (n != SECSIZE || buf[510] != 0x55 || buf[511] != 0xAA) {
        fprintf(stderr, "%s: not a signed 512-byte boot sector\n", path);
        return 1;
    }
    return 0;
}

/*=====================================================================
 * The classic 1.44M floppy
 *===================================================================*/
static int build_floppy(int argc, char **argv)
{
    static uint8_t fat[9 * SECSIZE];
    FILE *f;
    long  n;
    int   arg, clus = 2, dirent;
    /* "-dir NAME" support, the same one build_hd has: subdir is the
       subdirectory's first cluster, or zero for the root.  A 1.44M
       floppy has one sector a cluster, so sixteen entries a cluster,
       and the clusters are allocated contiguously - which is what
       lets subent index straight across them. */
    int   subdir = 0, subent = 0, submax = 0;
    /* the system files are the first two in the ROOT (PMIO.SYS and
       PMDOS.SYS on a boot disk); -nolfn leaves the long-named test
       set out */
    int   rootfiles = 0, nolfn = 0;
    const int ROOTENT = 224;                /* a 1.44M root, exactly */
    const long ROOTLBA = 19, DATALBA = 33, NCLUS = (2880 - 33);

    img_secs = 2880;
    held_secs = img_secs;
    image = (uint8_t *)calloc(img_secs, SECSIZE);
    if (!image) { fprintf(stderr, "out of memory\n"); return 1; }

    memset(fat, 0, sizeof fat);
    fat[0] = 0xF0; fat[1] = 0xFF; fat[2] = 0xFF;

    /* volume label first */
    {
        uint8_t *de = sec(ROOTLBA);
        memcpy(de, vol_label, 11);
        de[11] = 0x08;
        stamp(de);
    }
    dirent = 1;

    f = fopen(argv[2], "rb");
    if (!f) { perror(argv[2]); return 1; }
    n = fread(image, 1, SECSIZE, f);
    fclose(f);
    if (n != SECSIZE || image[510] != 0x55 || image[511] != 0xAA) {
        fprintf(stderr, "%s: not a signed 512-byte boot sector\n", argv[2]);
        return 1;
    }

    for (arg = 3; arg < argc; arg++) {
        uint8_t *de;
        long size, left;
        int  first = 0, prev = 0;

        if (!strcmp(argv[arg], "-dir")) {
            int need = (int)((SUBDIR_ENTS + 15) / 16);
            int dfirst = clus, i;
            uint8_t *dd;

            if (arg + 1 >= argc) { fprintf(stderr, "-dir needs a name\n"); return 1; }
            if (dirent >= ROOTENT) { fprintf(stderr, "root full\n"); return 1; }
            for (i = 0; i < need; i++) {
                if (clus >= NCLUS + 2) { fprintf(stderr, "disk full\n"); return 1; }
                memset(sec(DATALBA + (long)(clus - 2)), 0, SECSIZE);
                fat12_set(fat, clus, (i + 1 < need) ? clus + 1 : 0xFFF);
                clus++;
            }

            de = sec(ROOTLBA) + dirent * 32;
            name83(argv[arg + 1], de);
            de[11] = 0x10;
            stamp(de);
            put16(de + 26, (uint16_t)dfirst);
            put32(de + 28, 0);
            dirent++;

            dd = sec(DATALBA + (long)(dfirst - 2));
            memcpy(dd, ".          ", 11);
            dd[11] = 0x10; stamp(dd);
            put16(dd + 26, (uint16_t)dfirst);
            memcpy(dd + 32, "..         ", 11);
            dd[32 + 11] = 0x10; stamp(dd + 32);
            put16(dd + 32 + 26, 0);      /* ".." to the root is zero */

            subdir = dfirst;
            subent = 2;
            submax = need * 16;
            printf("  [%s]%*s%d cluster(s), room for %d entries\n",
                   argv[arg + 1], 12 - (int)strlen(argv[arg + 1]), "",
                   need, submax);
            arg++;
            continue;
        }

        if (!strcmp(argv[arg], "-nolfn")) { nolfn = 1; continue; }
        if (!strcmp(argv[arg], "-label")) {
            if (arg + 1 >= argc) { fprintf(stderr, "-label needs a name\n"); return 1; }
            set_label(argv[arg + 1]);
            memcpy(sec(ROOTLBA), vol_label, 11);        /* the entry   */
            if (image[38] == 0x29)                      /* and the BPB */
                memcpy(image + 43, vol_label, 11);
            arg++;
            continue;
        }

        if (subdir) {
            if (subent >= submax) { fprintf(stderr, "subdirectory full\n"); return 1; }
        } else {
            if (dirent >= ROOTENT) { fprintf(stderr, "root full\n"); return 1; }
        }

        f = fopen(argv[arg], "rb");
        if (!f) { perror(argv[arg]); return 1; }
        fseek(f, 0, SEEK_END); size = ftell(f); fseek(f, 0, SEEK_SET);

        left = size;
        while (left > 0) {
            if (clus >= NCLUS + 2) { fprintf(stderr, "disk full\n"); fclose(f); return 1; }
            n = fread(sec(DATALBA + (long)(clus - 2)), 1, SECSIZE, f);
            if (n <= 0) break;
            if (prev) {                     /* FAT12 link prev -> clus */
                int off = prev + prev / 2;
                if (prev & 1) {
                    fat[off]   = (uint8_t)((fat[off] & 0x0F) | ((clus << 4) & 0xF0));
                    fat[off+1] = (uint8_t)((clus >> 4) & 0xFF);
                } else {
                    fat[off]   = (uint8_t)(clus & 0xFF);
                    fat[off+1] = (uint8_t)((fat[off+1] & 0xF0) | ((clus >> 8) & 0x0F));
                }
            } else
                first = clus;
            prev = clus++;
            left -= n;
        }
        fclose(f);
        if (prev) {                         /* terminate the chain */
            int off = prev + prev / 2;
            if (prev & 1) {
                fat[off]   = (uint8_t)((fat[off] & 0x0F) | 0xF0);
                fat[off+1] = 0xFF;
            } else {
                fat[off]   = 0xFF;
                fat[off+1] = (uint8_t)(fat[off+1] | 0x0F);
            }
        }

        de = subdir ? sec(DATALBA + (long)(subdir - 2)) + subent * 32
                    : sec(ROOTLBA) + dirent * 32;
        name83(argv[arg], de);
        /* on a boot disk PMIO.SYS and PMDOS.SYS, the first two files
           in the root, are system files, and so is RMDOS.SYS; a disk
           whose files all went into a -dir has none */
        de[11] = (uint8_t)( !subdir && ( rootfiles < 2 || rm_sysfile( de ) ) ? 0x07 : 0x20 );
        if (!subdir) rootfiles++;
        stamp(de);
        put16(de + 26, (uint16_t)first);
        put32(de + 28, (uint32_t)size);
        if (subdir) subent++; else dirent++;
        printf("  %s%-14s %7ld bytes, cluster %d..%d\n",
               subdir ? "  " : "", argv[arg], size, first, clus - 1);
    }

    /* ---- long-file-name test set (v0.11 read side) ----------------
       Two long-named files and a long-named directory holding
       NESTED.TXT, all three with the same content - each in a cluster
       of its own.  v0.11 had them share one, on the grounds that a
       read-only test disk can crosslink without a care; the disk is
       not read-only, CHKDSK reports the cross-links, and deleting one
       of the three would free the other two.  This is what
       LFNTEST.BAT chews on.  -nolfn leaves the set out: the boot disk
       is built that way, since these are test material and the test
       disk carries them. */
    if (!nolfn) {
        static const char content[] = "This file wears a long name.\r\n";
        static const char *const lnames[3] = {
            "Long File Name.txt", "MixedCaseName.txt", "Long Directory"
        };
        int csize = (int)sizeof content - 1;
        int cclus, mclus, nestclus, dclus;
        uint8_t *de, *dd;

        /* the set's room, asked for as the file loop asks: its root
           entries, and a cluster each for the three files and the
           directory.  Past entry 224 would be the first file's sector. */
        if ( dirent + lfn_entries( lnames[0] ) + lfn_entries( lnames[1] ) +
             lfn_entries( lnames[2] ) > ROOTENT ) {
            fprintf( stderr, "root full\n" );
            return 1;
        }
        if ( clus + 4 > NCLUS + 2 ) {
            fprintf( stderr, "disk full\n" );
            return 1;
        }
        cclus = clus++;
        mclus = clus++;
        nestclus = clus++;
        dclus = clus++;

        memcpy( sec( DATALBA + (long)( cclus - 2 ) ), content, csize );
        memcpy( sec( DATALBA + (long)( mclus - 2 ) ), content, csize );
        memcpy( sec( DATALBA + (long)( nestclus - 2 ) ), content, csize );
        fat12_set( fat, cclus, 0xFFF );
        fat12_set( fat, mclus, 0xFFF );
        fat12_set( fat, nestclus, 0xFFF );
        fat12_set(fat, dclus, 0xFFF);

        /* The long-named fixtures stay in the ROOT whatever -dir left
           set: LFNTEST.BAT looks for them there. */
        de = sec(ROOTLBA) + dirent * 32;
        dirent += lfn_chain(de, lnames[0],
                            (const uint8_t *)"LONGFI~1TXT");
        de = sec(ROOTLBA) + dirent * 32;
        memcpy(de, "LONGFI~1TXT", 11);
        de[11] = 0x20; stamp(de);
        put16(de + 26, (uint16_t)cclus);
        put32(de + 28, (uint32_t)csize);
        dirent++;

        de = sec(ROOTLBA) + dirent * 32;
        dirent += lfn_chain(de, lnames[1],
                            (const uint8_t *)"MIXEDC~1TXT");
        de = sec(ROOTLBA) + dirent * 32;
        memcpy(de, "MIXEDC~1TXT", 11);
        de[11] = 0x20; stamp(de);
        put16(de + 26, (uint16_t)mclus);
        put32(de + 28, (uint32_t)csize);
        dirent++;

        de = sec(ROOTLBA) + dirent * 32;
        dirent += lfn_chain(de, lnames[2],
                            (const uint8_t *)"LONGDI~1   ");
        de = sec(ROOTLBA) + dirent * 32;
        memcpy(de, "LONGDI~1   ", 11);
        de[11] = 0x10; stamp(de);
        put16(de + 26, (uint16_t)dclus);
        dirent++;

        dd = sec(DATALBA + (long)(dclus - 2));
        memset(dd, 0, SECSIZE);
        memcpy(dd, ".          ", 11);
        dd[11] = 0x10; stamp(dd);
        put16(dd + 26, (uint16_t)dclus);
        memcpy(dd + 32, "..         ", 11);
        dd[32 + 11] = 0x10; stamp(dd + 32);
        memcpy(dd + 64, "NESTED  TXT", 11);
        dd[64 + 11] = 0x20; stamp(dd + 64);
        put16(dd + 64 + 26, (uint16_t)nestclus);
        put32(dd + 64 + 28, (uint32_t)csize);

        printf("  + LFN test set: 2 long-named files, 1 long-named dir\n");
    }

    memcpy(sec(1),  fat, sizeof fat);
    memcpy(sec(10), fat, sizeof fat);
    return 0;
}

/*=====================================================================
 * FAT16 / FAT32 hard disks
 *===================================================================*/
static int build_hd(int fat32, long mb, int argc, char **argv, int firstfile,
                    const char *mbrfile, const char *vbrfile,
                    const char *s2file, int frag, int active)
{
    uint32_t cyls, total, plba, psec;
    uint32_t spc, rsvd, rootent, rootsecs, spf, nclus, datalba, rootlba;
    uint32_t clus;
    unsigned long dirent = 0, bpbsize;
    /* Where the next directory entry goes.  "-dir NAME" in the file
       list makes a subdirectory in the root and points subbase at it;
       everything after it lands there.  ONE LEVEL ONLY - a second
       -dir starts another directory in the ROOT rather than nesting,
       because nesting wants a stack and nothing here needs one. */
    uint8_t       *rootbase = NULL, *subbase = NULL;
    unsigned long  rootmax = 0, subent = 0, submax = 0;
    uint32_t lastfirst = 0;
    long lastsize = 0;
    /* FAT32: clusters of root dir.  8, not 4: at one sector per cluster
       four clusters is 64 entries, and the test image list went past it
       the day MCBTEST and MEM622 were added.  A FAT32 root is a cluster
       chain and could grow on demand; this is the smaller change, and
       the failure it prevents was at least loud - "root full" and a
       non-zero exit, rather than an image quietly missing files. */
    unsigned long rootclus = 8;
    uint8_t *vbr, *fatp;
    uint8_t code[SECSIZE];
    FILE *f;
    long  n;
    int   arg, sysfiles = 0;

    if (vbrfile && !s2file) {
        fprintf(stderr, "-vbr needs -s2: stage 1 only loads stage 2\n");
        return 1;
    }
    bpbsize = fat32 ? 0x5A : 0x3E;

    cyls  = (uint32_t)mb * 2048 / SECPERCYL;
    total = cyls * SECPERCYL;
    plba  = SPT;                        /* partition starts on track 1 */
    psec  = total - plba;

    img_secs = (long)total;

    if (fat32) {
        spc = 1; rsvd = 32; rootent = 0; rootsecs = 0;
        /* iterate spf until stable */
        spf = 1;
        for (n = 0; n < 8; n++) {
            nclus = (psec - rsvd - 2 * spf) / spc;
            spf   = ((nclus + 2) * 4 + SECSIZE - 1) / SECSIZE;
        }
        nclus = (psec - rsvd - 2 * spf) / spc;
        if (nclus < 65525) {
            fprintf(stderr, "image too small for FAT32 (%lu clusters)\n", nclus);
            return 1;
        }
    } else {
        /* stage 2 lives in the reserved area, so make room for it -
           and a -active (SYS-target) disk must have that room even
           though nothing is written there yet, or SYS would have to
           refuse it */
        rsvd = (s2file || active) ? 1 + S2_SECTORS : 1;
        rootent = 512; rootsecs = rootent * 32 / SECSIZE;

        /* CLUSTER SIZE BY VOLUME SIZE, the way FORMAT does it: the
           smallest power of two that brings the count inside FAT16's
           65524.  This was a flat spc = 2, which capped the tool at
           about 67MB - so every image it has ever built has 1K
           clusters, and the kernel's own ceiling on cluster size (8K
           until v0.32) could not be reached by any test disk here.
           The 850MB drive that found it needs 16K clusters, which is
           four times what the kernel would mount.  A limit no test can
           reach is not covered by having tests. */
        for (spc = opt_spc ? opt_spc : 2; ; spc *= 2) {
            spf = 1;
            for (n = 0; n < 8; n++) {
                nclus = (psec - rsvd - 2 * spf - rootsecs) / spc;
                spf   = ((nclus + 2) * 2 + SECSIZE - 1) / SECSIZE;
            }
            nclus = (psec - rsvd - 2 * spf - rootsecs) / spc;
            if (opt_spc || nclus <= 65524 || spc >= 64) break;
        }
        if (nclus < 4085 || nclus > 65524) {
            fprintf(stderr, "cluster count %lu out of FAT16 range\n", nclus);
            return 1;
        }
    }
    rootlba = plba + rsvd + 2 * spf;                /* FAT16 root area  */
    datalba = rootlba + rootsecs;                   /* first data LBA   */

    /*--- HOW MUCH OF IT IS HELD IN MEMORY ----------------------------
       Only the front: everything up to the data area, and as many
       clusters as the file list will fill - the files go in one after
       another from cluster 2, so nothing past that is ever written,
       and the rest of the image goes to the file as zeros.  The whole
       image used to be held, which a 32-bit process cannot do at
       2048MB: the size check allowed a FAT16 disk at FAT16's ceiling
       and calloc refused it.  Counted the way the loop below uses
       them: a -dir's clusters, every file's rounded up (doubled under
       -frag), the long-name copies of the last file, the FAT32 root;
       held_secs stops on a cluster boundary, so a cluster that starts
       inside it ends inside it, and sec() refuses anything past it. */
    {
        unsigned long cbytes = spc * SECSIZE, used, n, biggest = 0;
        int a;

        used = fat32 ? rootclus : 0;
        for (a = firstfile; a < argc; a++) {
            if (!strcmp(argv[a], "-dir")) {
                used += (SUBDIR_ENTS * 32 + cbytes - 1) / cbytes;
                a++;
                continue;
            }
            f = fopen(argv[a], "rb");       /* a missing file is reported */
            if (!f) continue;               /* when the loop gets to it   */
            fseek(f, 0, SEEK_END);
            n = ((unsigned long)ftell(f) + cbytes - 1) / cbytes;
            fclose(f);
            if (frag) n *= 2;
            if (n > biggest) biggest = n;
            used += n;
        }
        used += 2 * biggest + 2;
        held_secs = (long)(datalba + used * spc);
        if (held_secs > img_secs) held_secs = img_secs;
    }
    image = (uint8_t *)calloc(held_secs, SECSIZE);
    if (!image) { fprintf(stderr, "out of memory\n"); return 1; }

    /*--- MBR ---------------------------------------------------------*/
    {
        uint8_t *m = sec(0), *pe = m + 0x1BE;

        if (mbrfile) {                              /* real bootstrap  */
            if (load_bootsec(mbrfile, code)) return 1;
            memcpy(m, code, 0x1BE);                 /* code only       */
        }
        /* -active marks the partition bootable even without boot code:
           the SYS test target - a disk the MBR will chain into once
           SYS has put a real VBR there */
        pe[0] = (uint8_t)((vbrfile || active) ? 0x80 : 0x00);
        putchs( pe + 1, plba );                     /* CHS start: track 1 */
        pe[4] = (uint8_t)(fat32 ? 0x0B : 0x06);
        putchs( pe + 5, total - 1 );                /* CHS end         */
        put32(pe + 8,  plba);
        put32(pe + 12, psec);
        m[510] = 0x55; m[511] = 0xAA;
    }

    /*--- VBR ---------------------------------------------------------*/
    vbr = sec(plba);
    if (vbrfile) {                                  /* real boot code  */
        if (load_bootsec(vbrfile, code)) return 1;
        memcpy(vbr, code, 3);                       /* the jump ...    */
        memcpy(vbr + bpbsize, code + bpbsize,       /* ... and the     */
               SECSIZE - bpbsize);                  /* code past the BPB */
    } else {
        vbr[0] = 0xEB; vbr[1] = 0xFE; vbr[2] = 0x90;  /* jmp $         */
    }
    memcpy(vbr + 3, "PM-DOS  ", 8);
    put16(vbr + 11, SECSIZE);
    vbr[13] = (uint8_t)spc;
    put16(vbr + 14, (uint16_t)rsvd);
    vbr[16] = 2;                                    /* FAT copies      */
    put16(vbr + 17, (uint16_t)rootent);
    put16(vbr + 19, 0);                             /* 16-bit total: no */
    vbr[21] = 0xF8;                                 /* media           */
    put16(vbr + 22, fat32 ? 0 : (uint16_t)spf);
    put16(vbr + 24, SPT);
    put16(vbr + 26, HEADS);
    put32(vbr + 28, plba);                          /* hidden sectors  */
    put32(vbr + 32, psec);                          /* 32-bit total    */
    if (fat32) {
        put32(vbr + 36, spf);                       /* sectors per FAT */
        put32(vbr + 44, 2);                         /* root cluster    */
        put16(vbr + 48, 1);                         /* FSInfo sector   */
        put16(vbr + 50, 6);                         /* backup boot     */
        vbr[64] = 0x80; vbr[66] = 0x29;
        memcpy(vbr + 71, vol_label, 11);
        memcpy(vbr + 82, "FAT32   ", 8);
    } else {
        vbr[36] = 0x80; vbr[38] = 0x29;
        memcpy(vbr + 43, vol_label, 11);
        memcpy(vbr + 54, "FAT16   ", 8);
    }
    vbr[510] = 0x55; vbr[511] = 0xAA;

    if (fat32) {
        uint8_t *fs = sec(plba + 1);                /* FSInfo          */
        put32(fs + 0,   0x41615252UL);
        put32(fs + 484, 0x61417272UL);
        put32(fs + 488, 0xFFFFFFFFUL);              /* free: unknown   */
        put32(fs + 492, 0xFFFFFFFFUL);
        fs[510] = 0x55; fs[511] = 0xAA;
        memcpy(sec(plba + 6), vbr, SECSIZE);        /* backup boot     */
    }

    /*--- stage 2, into the reserved sectors --------------------------*/
    if (s2file) {
        long s2len;
        f = fopen(s2file, "rb");
        if (!f) { perror(s2file); return 1; }
        fseek(f, 0, SEEK_END); s2len = ftell(f); fseek(f, 0, SEEK_SET);
        if (s2len > S2_SECTORS * SECSIZE) {
            fprintf(stderr, "%s: %ld bytes, over the %d reserved sectors\n",
                    s2file, s2len, S2_SECTORS);
            fclose(f); return 1;
        }
        if (fread(sec(plba + (fat32 ? S2_START32 : S2_START16)), 1,
                  (size_t)s2len, f) != (size_t)s2len) {
            perror(s2file); fclose(f); return 1;
        }
        fclose(f);
        printf("  stage 2         %7ld bytes at reserved sector %d\n",
               s2len, fat32 ? S2_START32 : S2_START16);
    }

    /*--- FAT[0..1] and, on FAT32, the root directory chain ------------*/
    fatp = sec(plba + rsvd);
    if (fat32) {
        unsigned long i;
        put32(fatp + 0, 0x0FFFFFF8UL);
        put32(fatp + 4, 0x0FFFFFFFUL);
        /* A FAT32 root is a chain like any other directory, not a
           fixed area - one cluster of it holds only spc*16 entries,
           which a boot disk outgrows immediately.  Allocate it
           contiguously from cluster 2 so a dir entry's byte offset
           still maps straight onto datalba. */
        for (i = 0; i < rootclus - 1; i++)
            put32(fatp + (2 + i) * 4, 2 + i + 1);
        put32(fatp + (2 + rootclus - 1) * 4, 0x0FFFFFFFUL);
    } else {
        put16(fatp + 0, 0xFFF8);
        put16(fatp + 2, 0xFFFF);
    }

    /*--- volume label, then the files, into the root -----------------*/
    rootbase = fat32 ? sec(datalba) : sec(rootlba);
    rootmax  = fat32 ? rootclus * spc * 16 : rootent;
    {
        uint8_t *de = rootbase;
        memcpy(de, vol_label, 11);
        de[11] = 0x08;
        stamp(de);
        dirent = 1;
    }

    clus = fat32 ? 2 + rootclus : 2;                /* past the root   */
    lastfirst = 0; lastsize = 0;
    for (arg = firstfile; arg < argc; arg++) {
        uint8_t *de;
        uint32_t first = 0, prev = 0;
        long size, left;

        /* "-dir NAME": start a subdirectory and send what follows
           into it.  It is allocated CONTIGUOUSLY even under -frag,
           because -frag exists to make a loader that reads straight
           through instead of following the chain produce garbage,
           and a directory is not what that test is about. */
        if (!strcmp(argv[arg], "-dir")) {
            unsigned long entper = spc * 16;
            unsigned long need;
            uint32_t dfirst;
            unsigned long i;
            uint8_t *dd, *de;

            if (arg + 1 >= argc) { fprintf(stderr, "-dir needs a name\n"); return 1; }
            if (dirent >= rootmax) { fprintf(stderr, "root full\n"); return 1; }

            need   = (SUBDIR_ENTS + entper - 1) / entper;
            dfirst = clus;
            for (i = 0; i < need; i++) {
                if (clus >= nclus + 2) { fprintf(stderr, "disk full\n"); return 1; }
                memset(sec(datalba + (clus - 2) * spc), 0, (size_t)(spc * SECSIZE));
                if (i + 1 < need) {
                    if (fat32) put32(fatp + clus * 4, clus + 1);
                    else       put16(fatp + clus * 2, (uint16_t)(clus + 1));
                } else {
                    if (fat32) put32(fatp + clus * 4, 0x0FFFFFFFUL);
                    else       put16(fatp + clus * 2, 0xFFFF);
                }
                clus++;
            }

            de = rootbase + dirent * 32;
            name83(argv[arg + 1], de);
            de[11] = 0x10;
            stamp(de);
            put16(de + 26, (uint16_t)(dfirst & 0xFFFF));
            put16(de + 20, (uint16_t)(dfirst >> 16));
            put32(de + 28, 0);          /* a directory's size field is 0 */
            dirent++;

            subbase = sec(datalba + (dfirst - 2) * spc);
            submax  = need * entper;

            dd = subbase;
            memcpy(dd, ".          ", 11);
            dd[11] = 0x10; stamp(dd);
            put16(dd + 26, (uint16_t)(dfirst & 0xFFFF));
            put16(dd + 20, (uint16_t)(dfirst >> 16));
            memcpy(dd + 32, "..         ", 11);
            dd[32 + 11] = 0x10; stamp(dd + 32);
            /* ".." pointing at the ROOT is cluster ZERO, on FAT32 as
               well as on FAT16: the root is not a numbered cluster as
               far as a parent pointer is concerned, even when it is
               physically a chain like any other directory. */
            put16(dd + 32 + 26, 0);
            put16(dd + 32 + 20, 0);
            subent = 2;

            printf("  [%s]%*s%lu cluster(s), room for %lu entries\n",
                   argv[arg + 1], 12 - (int)strlen(argv[arg + 1]), "",
                   need, submax);
            arg++;
            continue;
        }

        if (subbase) {
            if (subent >= submax) { fprintf(stderr, "subdirectory full\n"); return 1; }
        } else {
            if (dirent >= rootmax) { fprintf(stderr, "root full\n"); return 1; }
        }

        f = fopen(argv[arg], "rb");
        if (!f) { perror(argv[arg]); return 1; }
        fseek(f, 0, SEEK_END); size = ftell(f); fseek(f, 0, SEEK_SET);

        left = size;
        while (left > 0) {
            unsigned long s;
            if (clus >= nclus + 2) { fprintf(stderr, "disk full\n"); fclose(f); return 1; }
            for (s = 0; s < spc && left > 0; s++) {
                n = fread(sec(datalba + (clus - 2) * spc + s), 1, SECSIZE, f);
                if (n <= 0) break;
                left -= n;
            }
            if (prev) {
                if (fat32) put32(fatp + prev * 4, clus);
                else       put16(fatp + prev * 2, (uint16_t)clus);
            } else
                first = clus;
            prev = clus;
            /* -frag leaves every other cluster free, so a loader that
               reads straight through instead of following the chain
               gets garbage and says so */
            clus += frag ? 2 : 1;
        }
        fclose(f);
        if (prev) {
            if (fat32) put32(fatp + prev * 4, 0x0FFFFFFFUL);
            else       put16(fatp + prev * 2, 0xFFFF);
        }

        de = subbase ? subbase + subent * 32 : rootbase + dirent * 32;
        name83(argv[arg], de);
        /* on a bootable image PMIO.SYS and PMDOS.SYS - the first two
           files in the root - are system files, and so is RMDOS.SYS */
        de[11] = (uint8_t)( vbrfile && !subbase && ( sysfiles < 2 || rm_sysfile( de ) ) ? 0x07 : 0x20 );
        if (!subbase) sysfiles++;
        stamp(de);
        put16(de + 26, (uint16_t)(first & 0xFFFF));
        put16(de + 20, (uint16_t)(first >> 16));
        put32(de + 28, (uint32_t)size);
        if (subbase) subent++; else dirent++;
        printf("  %s%-14s %7ld bytes, cluster %lu..%lu\n",
               subbase ? "  " : "", argv[arg], size, first, clus - 1);
        lastfirst = first; lastsize = size;
    }

    /* ---- long-file-name test files (v0.11 read side) --------------
       Same two names as the floppy, each holding a copy of the LAST
       file's data in clusters of its own.  v0.11 pointed both entries
       at the last file's chain to save the space, which made every
       disk this tool built one CHKDSK reports three cross-links on -
       and one where deleting a test fixture frees a real file's
       clusters, which FATREPL.PL had to learn to step around. */
    /* The long-named test files stay in the ROOT even when a -dir was
       the last thing on the command line: LFNTEST.BAT looks for them
       there, and they are read-side fixtures for the kernel rather
       than programs. */
    if (lastfirst) {
        unsigned long maxent = rootmax;
        if (dirent + 6 <= maxent) {
            uint8_t *rb = rootbase;
            uint8_t *de;
            uint32_t copyfirst[2];
            int k;

            for ( k = 0; k < 2; k++ ) {
                uint32_t from = lastfirst, prevcopy = 0, next;

                copyfirst[k] = clus;
                for ( ;; ) {
                    if ( clus >= nclus + 2 ) {
                        fprintf( stderr, "disk full\n" );
                        return 1;
                    }
                    memcpy( sec( datalba + ( clus - 2 ) * spc ),
                            sec( datalba + ( from - 2 ) * spc ),
                            (size_t)( spc * SECSIZE ) );
                    if ( prevcopy && fat32 ) put32( fatp + prevcopy * 4, clus );
                    if ( prevcopy && !fat32 ) put16( fatp + prevcopy * 2, (uint16_t)clus );
                    prevcopy = clus++;
                    if ( fat32 ) {
                        next = ( fatp[from * 4] | ( (uint32_t)fatp[from * 4 + 1] << 8 )
                               | ( (uint32_t)fatp[from * 4 + 2] << 16 )
                               | ( (uint32_t)fatp[from * 4 + 3] << 24 ) ) & 0x0FFFFFFFUL;
                        if ( next >= 0x0FFFFFF8UL ) break;
                    } else {
                        next = fatp[from * 2] | ( (unsigned)fatp[from * 2 + 1] << 8 );
                        if ( next >= 0xFFF8 ) break;
                    }
                    from = next;
                }
                if ( fat32 ) {
                    put32( fatp + prevcopy * 4, 0x0FFFFFFFUL );
                } else {
                    put16( fatp + prevcopy * 2, 0xFFFF );
                }
            }

            de = rb + dirent * 32;
            dirent += lfn_chain(de, "Long File Name.txt",
                                (const uint8_t *)"LONGFI~1TXT");
            de = rb + dirent * 32;
            memcpy(de, "LONGFI~1TXT", 11);
            de[11] = 0x20; stamp(de);
            put16(de + 26, (uint16_t)(copyfirst[0] & 0xFFFF));
            put16(de + 20, (uint16_t)(copyfirst[0] >> 16));
            put32(de + 28, (uint32_t)lastsize);
            dirent++;

            de = rb + dirent * 32;
            dirent += lfn_chain(de, "MixedCaseName.txt",
                                (const uint8_t *)"MIXEDC~1TXT");
            de = rb + dirent * 32;
            memcpy(de, "MIXEDC~1TXT", 11);
            de[11] = 0x20; stamp(de);
            put16(de + 26, (uint16_t)(copyfirst[1] & 0xFFFF));
            put16(de + 20, (uint16_t)(copyfirst[1] >> 16));
            put32(de + 28, (uint32_t)lastsize);
            dirent++;

            printf("  + LFN test set: 2 long-named files\n");
        }
    }

    /* second FAT copy */
    memcpy(sec(plba + rsvd + spf), fatp, spf * SECSIZE);

    printf("FAT%d: %lu sectors, %lu clusters, %lu sectors/FAT, %lu reserved%s\n",
           fat32 ? 32 : 16, total, nclus, spf, rsvd,
           frag ? ", FRAGMENTED" : "");
    printf("DOSBox: imgmount 2 <img> -size 512,%d,%d,%lu -t hdd -fs none%s\n",
           SPT, HEADS, cyls, vbrfile ? " (then: boot -l c)" : "");
    if (vbrfile) printf("  bootable: MBR + FAT%d VBR + stage 2\n", fat32 ? 32 : 16);
    return 0;
}

/* ------------------------------------------------------------------ */
int main(int argc, char **argv)
{
    const char *out;
    FILE *f;
    int r;

    if (argc >= 4 && (!strcmp(argv[1], "-hd16") || !strcmp(argv[1], "-hd32"))) {
        long mb = atol(argv[2]);
        const char *mbrfile = NULL, *vbrfile = NULL, *s2file = NULL;
        int first = 4, frag = 0, active = 0;

        /* 2048MB is FAT16's own ceiling with 32K clusters.  The old cap
           was 500, which is below the 512MB line where FORMAT stops
           being able to use 8K clusters - so the tool could not build
           a disk that reaches the kernel's cluster-size limit even
           after build_hd learned to scale spc.  Only the image's front
           is held in memory (build_hd says how much), so 2048MB is
           not a memory question. */
        if (mb < 4 || mb > 2048) { fprintf(stderr, "size out of range\n"); return 1; }
        out = argv[3];
        while (first < argc && argv[first][0] == '-') {
            if (!strcmp(argv[first], "-frag"))   { frag = 1; first++; continue; }
            if (!strcmp(argv[first], "-active")) { active = 1; first++; continue; }
            if (!strcmp(argv[first], "-geom") && first + 2 < argc) {
                HEADS = (unsigned)atoi(argv[first + 1]);
                SPT = (unsigned)atoi(argv[first + 2]);
                if (HEADS < 1 || HEADS > 255 || SPT < 1 || SPT > 63) {
                    fprintf(stderr, "-geom wants heads 1-255 and sectors 1-63\n");
                    return 1;
                }
                first += 3;
                continue;
            }
            if (first + 1 >= argc) break;
            if (!strcmp(argv[first], "-mbr"))      mbrfile = argv[first + 1];
            else if (!strcmp(argv[first], "-vbr")) vbrfile = argv[first + 1];
            else if (!strcmp(argv[first], "-s2"))  s2file  = argv[first + 1];
            else if (!strcmp(argv[first], "-spc")) opt_spc = atol(argv[first + 1]);
            else if (!strcmp(argv[first], "-label")) set_label(argv[first + 1]);
            else break;
            first += 2;
        }
        r = build_hd(argv[1][3] == '3', mb, argc, argv, first,
                     mbrfile, vbrfile, s2file, frag, active);
    } else if (argc >= 3) {
        out = argv[1];
        r = build_floppy(argc, argv);
    } else {
        fprintf(stderr,
            "usage: mkdisk out.img boot.bin [opts] [files...]\n"
            "       mkdisk -hd16 <MB> out.img [opts] [files...]\n"
            "       mkdisk -hd32 <MB> out.img [opts] [files...]\n"
            "opts:  -label <name>  volume label (PM-DOS if not given)\n"
            "       -dir <name>    in the file list: what follows goes\n"
            "                      into that subdirectory of the root\n"
            "       -nolfn         floppy: no long-file-name test set\n"
            "       -mbr <file> -vbr <file> -s2 <file> -frag -spc <n>\n"
            "       -geom <heads> <spt>\n"
            "                      (hard disks)\n"
            "\n"
            "-spc forces sectors per cluster instead of letting the size\n"
            "pick it.  It exists so the kernel's cluster-size ceiling can\n"
            "be tested WITHOUT an 800MB image: FAT16 needs only 4085\n"
            "clusters, so -hd16 80 -spc 32 gives 16K clusters in 80MB.\n");
        return 1;
    }
    if (r) return r;

    f = fopen(out, "wb");
    if (!f) { perror(out); return 1; }
    if (fwrite(image, SECSIZE, held_secs, f) != (size_t)held_secs) {
        perror(out); fclose(f); return 1;
    }
    /* the rest is zeros: a byte at the very end, and the file system
       fills the gap (2048MB is still inside a signed long) */
    if (held_secs < img_secs) {
        if (fseek(f, img_secs * SECSIZE - 1, SEEK_SET) || fputc(0, f) == EOF) {
            perror(out); fclose(f); return 1;
        }
    }
    if (fclose(f)) { perror(out); return 1; }
    printf("%s: %ld sectors\n", out, img_secs);
    return 0;
}
