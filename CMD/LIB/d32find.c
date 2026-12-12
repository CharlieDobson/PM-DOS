/*
 * D32FIND.C - searching a directory (D32FIND.H): 714Eh and 714Fh into
 * the record below, or - once the long-name calls are gone - 4Eh and
 * 4Fh with the same record as the DTA.
 */
#include "d32sys.h"
#include "d32find.h"

static uint8_t  find_rec[320];  /* 714Eh's record (318 bytes), or the DTA of 4Eh */

/* The classic search cannot ask for a REQUIRED attribute, so the
   directory-only searches filter here, as 714Eh would have. */
static uint8_t  dta_required;

/* The names are copied cut to fit; the record is the kernel's, but its
   terminators are never trusted: each field gets a NUL at its end. */
static void rec_from_lfn( FINDREC *rec )
{
    find_rec[0x2C + PATH_MAX - 1] = 0;
    find_rec[0x130 + 13] = 0;
    rec->attr = find_rec[0];
    rec->time = *(uint16_t *)(find_rec + 0x14); /* last written, DOS's form */
    rec->date = *(uint16_t *)(find_rec + 0x16);
    rec->size = *(uint32_t *)(find_rec + 0x20);
    str_cpyn( rec->name, (const char *)find_rec + 0x2C, sizeof( rec->name ) );
    str_cpyn( rec->alias, (const char *)find_rec + 0x130, sizeof( rec->alias ) );
    if ( rec->alias[0] == 0 ) {             /* Windows: the name IS 8.3 */
        str_cpyn( rec->alias, rec->name, sizeof( rec->alias ) );
    }
}

static void rec_from_dta( FINDREC *rec )
{
    find_rec[0x1E + 12] = 0;
    rec->attr = find_rec[0x15];
    rec->time = *(uint16_t *)(find_rec + 0x16);
    rec->date = *(uint16_t *)(find_rec + 0x18);
    rec->size = *(uint32_t *)(find_rec + 0x1A);
    str_cpyn( rec->name, (const char *)find_rec + 0x1E, 13 );
    str_cpyn( rec->alias, rec->name, sizeof( rec->alias ) );
}

static int dta_skip( void )
{
    return (find_rec[0x15] & dta_required) != dta_required;
}

/* "attrs": the attributes a name may have in the low byte, and the
   ones it must have in the high byte.  SI = 1 asks for DOS's dates. */
int sys_find_first( const char *pattern, uint16_t attrs, FINDREC *rec, uint32_t *handle )
{
    REGS regs;

    if ( lfn_ok ) {
        clear( &regs );
        regs.ecx = attrs;
        regs.edx = (uint32_t)pattern;
        regs.edi = (uint32_t)find_rec;
        regs.esi = 1;
        call21( &regs, 0x714E );
        if ( !lfn_missing( &regs ) ) {
            if ( CF( regs ) ) {
                return result( &regs );
            }
            *handle = AX( regs );
            rec_from_lfn( rec );
            return 0;
        }
    }
    clear( &regs );
    regs.edx = (uint32_t)find_rec;
    call21( &regs, 0x1A00 );
    dta_required = (uint8_t)(attrs >> 8);
    clear( &regs );
    regs.ecx = attrs & 0xFF;
    regs.edx = (uint32_t)pattern;
    call21( &regs, 0x4E00 );
    if ( CF( regs ) ) {
        return result( &regs );
    }
    *handle = 0;
    if ( dta_skip() ) {
        return sys_find_next( 0, rec );
    }
    rec_from_dta( rec );
    return 0;
}

int sys_find_next( uint32_t handle, FINDREC *rec )
{
    REGS regs;

    if ( lfn_ok ) {
        clear( &regs );
        regs.ebx = handle;
        regs.edi = (uint32_t)find_rec;
        regs.esi = 1;
        call21( &regs, 0x714F );
        if ( CF( regs ) ) {
            return result( &regs );
        }
        rec_from_lfn( rec );
        return 0;
    }
    do {
        clear( &regs );
        call21( &regs, 0x4F00 );
        if ( CF( regs ) ) {
            return result( &regs );
        }
    } while ( dta_skip() );
    rec_from_dta( rec );
    return 0;
}

void sys_find_close( uint32_t handle )
{
    REGS regs;

    if ( lfn_ok ) {
        clear( &regs );
        regs.ebx = handle;
        call21( &regs, 0x71A1 );
    }
}
