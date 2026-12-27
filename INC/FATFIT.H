/*
 * FATFIT.H - the FAT of a new volume, for the C programs that make one:
 * Setup (CMD\SETUP\DISK.C), MKDISK and MKMULTI (TOOLS).  FDISK and
 * FORMAT do the same sums in assembly (fnw_spf and fnw_spf12 in
 * INC\FATNEW.INC); RAMDISK.SYS has its own.
 *
 * THE RULE: MS-DOS 6.22's FAT, or where that would not give every
 * cluster an entry, the least FAT that does.  For FAT16 and FAT32 that
 * is always the least FAT (fat_fit): measured at 36 FAT16 sizes, 6.22's
 * FORMAT makes the FAT ceil( (sectors - 33) / (256 * spc + 2) ), the
 * least FAT at all but 0.41% of FAT16 sizes, where it is one sector
 * short and 6.22 leaves the last cluster or two unused.  For FAT12,
 * 6.22's FAT is often a sector more than the least (fat12_fit).
 *
 * The FAT and the clusters take room from each other.  Working the two
 * out in turns gets close, but for some volume sizes they never settle:
 * one sector more for the FAT and there are too few clusters to need
 * that sector, one less and the last cluster has no entry.  The larger
 * FAT is the right one.
 */
#ifndef FATFIT_H
#define FATFIT_H

#define FF_FAT12        3               /* half bytes to a FAT entry       */
#define FF_FAT16        4
#define FF_FAT32        8

/* "room" is the sectors of the volume less the reserved ones and the
   root directory's: what two FATs and the clusters share.  Returns the
   clusters, with the sectors of one FAT in *spf. */
static uint32_t fat_fit( uint32_t room, uint32_t spc, int entry, uint32_t *spf )
{
    uint32_t nclus, need = 1;
    int tries = 0;

    do {
        *spf = need;
        nclus = (room - 2 * *spf) / spc;
        need = ((nclus + 2) * entry + 1023) / 1024;
    } while ( tries++ < 8 ? need != *spf : need > *spf );
    return nclus;
}

/* A FAT12 FAT as MS-DOS 6.22's FORMAT sizes a hard disk's, measured:
   the whole volume of "total" sectors counted as clusters, three bytes
   to each pair, rounded up.  With clusters of 64 sectors that can come
   out short, and fat_fit's FAT is taken instead.  "room" and the return
   are as fat_fit's.  A program that never makes a FAT12 FAT (FSCONV)
   defines FATFIT_NO_FAT12, so that no unused static is left to warn
   about. */
#ifndef FATFIT_NO_FAT12
static uint32_t fat12_fit( uint32_t total, uint32_t room, uint32_t spc, uint32_t *spf )
{
    uint32_t pairs = (total + 2 * spc - 1) / (2 * spc);
    uint32_t dos = (pairs * 3 + 511) / 512;
    uint32_t nclus = fat_fit( room, spc, FF_FAT12, spf );

    if ( dos > *spf ) {
        *spf = dos;
        nclus = room > 2 * dos ? (room - 2 * dos) / spc : 0;
    }
    return nclus;
}
#endif

#endif
