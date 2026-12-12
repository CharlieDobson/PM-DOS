/*
 * D32CORE.C - the system calls every native C program makes: INT 21h
 * itself, the answer it gives, the PSP and the command line, the
 * environment, the end, memory, a write to a handle.  See D32SYS.H for
 * how a native program calls the kernel.
 *
 * psp is set by sys_psp_init, which the program's sys_init calls first
 * thing; lfn_ok is cleared by the first 7100h answer, and every
 * long-name call of the shared layer reads it.
 */
#include "d32sys.h"
#include "d32core.h"

uint8_t *psp;
int      lfn_ok = 1;

static char *tail;              /* the caller's buffer, from sys_psp_init */

/* The flags go in as the caller left them: clear() makes them 0, and a
   caller that wants the carry set going in sets bit 0 - a 71xxh or
   73xxh call on a DOS that does not have it comes back as it went, so
   the carry must already be there to say "not done". */
void call21( REGS *regs, uint32_t eax )
{
    regs->eax = eax;
    int21( regs );
}

/* CF with AX = 7100h: the long-name call is not there */
int lfn_missing( REGS *regs )
{
    if ( CF( *regs ) && AX( *regs ) == 0x7100 ) {
        lfn_ok = 0;
        return 1;
    }
    return 0;
}

/* The DOS error, or 0.  A carry with AX = 0 is a failure all the same,
   and is answered as "general failure" (31), never as success. */
int result( REGS *regs )
{
    if ( !CF( *regs ) ) {
        return 0;
    }
    return AX( *regs ) ? (int)AX( *regs ) : 31;
}

/* 62h, and the command tail out of the PSP into "buf", "max" bytes with
   the NUL.  A command line longer than the PSP holds: Windows 95's
   convention is a length of 7Fh and the whole line in CMDLINE, program
   name first.  The name is skipped and the rest taken, as much of it as
   fits. */
void sys_psp_init( char *buf, unsigned int max )
{
    REGS regs;
    const char *full;
    unsigned int len;
    int quoted;

    clear( &regs );
    call21( &regs, 0x6200 );
    psp = (uint8_t *)regs.ebx;
    tail = buf;
    if ( max == 0 ) {
        return;
    }
    len = psp[0x80];
    if ( len > 126 ) {
        len = 126;
    }
    if ( len > max - 1 ) {
        len = max - 1;
    }
    mem_cpy( tail, psp + 0x81, len );
    tail[len] = 0;
    if ( psp[0x80] == 0x7F && (full = sys_getenv( "CMDLINE" )) != NULL ) {
        quoted = 0;
        while ( *full == ' ' || *full == '\t' ) {
            full++;
        }
        while ( *full && (quoted || (*full != ' ' && *full != '\t' && *full != '/')) ) {
            if ( *full == '"' ) {
                quoted = !quoted;
            }
            full++;
        }
        str_cpyn( tail, full, max );
    }
}

const char *sys_cmdline( void )
{
    return tail;
}

const char *sys_getenv( const char *name )
{
    const char *env;
    unsigned int len = str_len( name );

    env = (const char *)*(uint32_t *)(psp + 0x2C);
    if ( env == NULL ) {
        return NULL;
    }
    while ( *env ) {
        if ( str_nicmp( env, name, len ) == 0 && env[len] == '=' ) {
            return env + len + 1;
        }
        env += str_len( env ) + 1;
    }
    return NULL;
}

void sys_exit( int code )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0x4C00 | ((uint32_t)code & 0xFF) );
}

/* 19h: the current drive, 0 = A: */
int sys_get_drive( void )
{
    REGS regs;

    clear( &regs );
    call21( &regs, 0x1900 );
    return (int)(regs.eax & 0xFF);
}

void *sys_mem_alloc( unsigned int size )
{
    REGS regs;

    clear( &regs );
    regs.ebx = size;                        /* bytes, on PM-DOS */
    call21( &regs, 0x4800 );
    return CF( regs ) ? NULL : (void *)regs.eax;
}

void sys_put( int handle, const char *buf, unsigned int len )
{
    REGS regs;

    clear( &regs );
    regs.ebx = (uint32_t)handle;
    regs.ecx = len;
    regs.edx = (uint32_t)buf;
    call21( &regs, 0x4000 );
}

/* 4400h: a device (bit 7), and the console's input (bit 0) */
int sys_stdin_is_console( void )
{
    REGS regs;

    clear( &regs );
    regs.ebx = 0;
    call21( &regs, 0x4400 );
    return !CF( regs ) && (regs.edx & 0x81) == 0x81;
}
