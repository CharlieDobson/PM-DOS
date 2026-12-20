/*
 * FATFIT.H - the FAT of a new volume, for the C programs that make one:
 * Setup (CMD\SETUP\DISK.C), MKDISK and MKMULTI (TOOLS).  FDISK, FORMAT
 * and RAMDISK.SYS do the same sum in assembly.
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

#endif
