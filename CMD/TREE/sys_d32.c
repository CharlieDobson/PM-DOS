/*
 * SYS_D32.C - TREE's system calls, PM-DOS native: what only TREE has.
 * The calls the native programs share are CMD\LIB's D32*.C (D32SYS.H
 * says how a native program calls the kernel), and long names go first
 * there as here.  Where PM-DOS differs from DOS for TREE:
 *
 *   - 4Eh gives a volume label back whole and right-trimmed, with no
 *     dot after the eighth character; DOS splits it like a file name.
 *     Both are read here.
 */
#include "d32sys.h"
#include "sys.h"
#include "tree.h"

extern uint8_t break_hit;

#define TAIL_MAX    300
#define LDTA_MAX    128

/* The buffers are one block from the heap, bought by sys_init(), so
   that they are not zeroes in the file (TREE.EXE goes on the full boot
   diskette). */
static uint8_t *label_dta;      /* LDTA_MAX: the volume label's search */

void __cdecl dos_entry( void )
{
    tree_main();
}

/* ------------------------------------------------------------------ */
/* the program, its command line and its environment                   */
/* ------------------------------------------------------------------ */

int sys_init( void )
{
    char *block = (char *)xalloc( TAIL_MAX + LDTA_MAX );

    label_dta = (uint8_t *)block + TAIL_MAX;
    sys_psp_init( block, TAIL_MAX );    /* the command line: more than any path TREE can be given */

    /* does this DOS have the long-name calls?  Ask for the current
       directory the long way and see. */
    {
        char probe[PATH_MAX];
        sys_get_cwd( sys_get_drive(), probe, sizeof( probe ) );
    }
    return 0;
}

int sys_break_hit( void )
{
    return break_hit != 0;
}

/* ------------------------------------------------------------------ */
/* drives, directories and names                                       */
/* ------------------------------------------------------------------ */

/* The label as the directory holds it: eleven characters, padded with
   blanks, which is how 6.22's TREE printed it (it read the label with
   an FCB search).  The search is the classic one with attribute 08h,
   which finds the label and nothing else. */
int sys_volume_label( int drv, char *label )
{
    REGS regs;
    char spec[8];
    const char *name;
    unsigned int pos, got = 0;

    spec[0] = (char)('A' + drv);
    spec[1] = ':';
    spec[2] = '\\';
    spec[3] = '*';
    spec[4] = '.';
    spec[5] = '*';
    spec[6] = 0;
    clear( &regs );
    regs.edx = (uint32_t)label_dta;
    call21( &regs, 0x1A00 );
    clear( &regs );
    regs.ecx = ATTR_VOLUME;
    regs.edx = (uint32_t)spec;
    call21( &regs, 0x4E00 );
    if ( CF( regs ) ) {
        return (int)AX( regs );
    }
    if ( !(label_dta[0x15] & ATTR_VOLUME) ) {
        return ERR_NOFILE;
    }
    name = (const char *)label_dta + 0x1E;  /* 13 bytes, 8.3 and a NUL */
    for ( pos = 0; pos < 13 && name[pos] && got < LABEL_LEN; pos++ ) {
        if ( name[pos] == '.' && got == 8 ) {
            continue;                       /* DOS's split, not the label's */
        }
        label[got++] = name[pos];
    }
    while ( got < LABEL_LEN ) {
        label[got++] = ' ';
    }
    label[LABEL_LEN] = 0;
    return 0;
}

/* 69h: the serial number in the boot sector's extended BPB.  A disk
   formatted before DOS 4, a CD and a network drive have none. */
int sys_volume_serial( int drv, uint32_t *serial )
{
    REGS regs;
    uint8_t info[32];           /* info level, serial, label, FS name: 25 */

    mem_set( info, 0, sizeof( info ) );
    clear( &regs );
    regs.ebx = (uint32_t)drv + 1;
    regs.edx = (uint32_t)info;
    call21( &regs, 0x6900 );
    if ( CF( regs ) ) {
        return (int)AX( regs );
    }
    *serial = *(uint32_t *)(info + 2);
    return 0;
}

/* 6521h: "len" bytes in capitals, the country's way; a-z if refused */
void sys_upper( char *str, unsigned int len )
{
    REGS regs;
    unsigned int pos;

    if ( len == 0 ) {
        return;
    }
    clear( &regs );
    regs.ecx = len;
    regs.edx = (uint32_t)str;
    call21( &regs, 0x6521 );
    if ( CF( regs ) ) {
        for ( pos = 0; pos < len; pos++ ) {
            str[pos] = (char)ch_upper( str[pos] );
        }
    }
}
