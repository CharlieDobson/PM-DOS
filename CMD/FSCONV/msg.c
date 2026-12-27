/*
 * MSG.C - message text and console output for FSCONV.
 *
 * Information and the question go to standard output, errors to
 * standard error.
 */
#include "msg.h"
#include "rt.h"
#include "rt64.h"

const char M_HELP[] =
    "Converts a FAT16 drive to FAT32.  Files and directories are kept.\n"
    "\n"
    "FSCONV drive:\n"
    "\n"
    "The drive must be 512MB or larger.  The conversion cannot be undone.\n";

/* the command line and the drive */
const char M_NOPARM[]     = "Required parameter missing";
const char M_BADPARM[]    = "Invalid parameter - %1";
const char M_BADDRV[]     = "Invalid drive specification";
const char M_NONET[]      = "Cannot convert a network drive";
const char M_NOCD[]       = "Cannot convert a CD-ROM drive";
const char M_SUBST[]      = "Cannot convert a SUBSTed or ASSIGNed drive";
const char M_NOTFAT16[]   = "Drive %1 is not a FAT16 drive";
const char M_ISFAT32[]    = "Drive %1 is already FAT32";
const char M_SMALL[]      = "Drive %1 must be 512MB or larger to be converted";
const char M_SECSIZE[]    = "Drive %1 does not have 512-byte sectors";
const char M_ODD[]        = "Drive %1 has a layout FSCONV cannot convert";
const char M_REDIR[]      = "Input or output is redirected to a file on drive %1";
const char M_IMAGE[]      = "Drive %2 is mounted from a file on drive %1.  Run MOUNT /U %2 first.";
const char M_OPEN[]       = "Drive %1 has open files.  Close the programs using drive %1 and try again.";
const char M_NOLOCK[]     = "Cannot lock drive %1";
const char M_NOMEM[]      = "Insufficient memory";

/* what the drive holds */
const char M_READ[]       = "Reading drive %1...";
const char M_NOTCLEAN[]   = "Drive %1 was not shut down cleanly.  Run SCANDISK first.";
const char M_ERRORS[]     = "Drive %1 has errors.  Run SCANDISK first.";
const char M_FATSDIFFER[] = "The FAT copies on drive %1 differ.  Run SCANDISK first.";
const char M_BADZONE[]    = "Drive %1 has bad sectors where the FAT32 tables go";
const char M_NOROOM[]     = "Not enough free space on drive %1.  Free %2 more bytes and try again.";

/* the plan and the question; M_ASK does not end the line */
const char M_OLDFS[]      = "Drive %1 is FAT16, with %2-byte clusters and %3 bytes free.";
const char M_NEWFS[]      = "As FAT32, drive %1 will have %2-byte clusters and %3 bytes free.";
const char M_NOUNDO[]     = "The conversion cannot be undone.";
const char M_ASK[]        = "Convert drive %1 to FAT32 (Y/N)? ";

/* the work */
const char M_CONVERTING[] = "Converting drive %1...";
const char M_PERCENT[]    = "%1 percent completed.";
const char M_DONE[]       = "Drive %1 is now FAT32.";

/* when it goes wrong.  %1 is the error, %2 the drive. */
const char M_READING[]    = "%1 reading drive %2";
const char M_WRITING[]    = "%1 writing drive %2";
const char M_STILL16[]    = "Drive %1 is still FAT16.";
const char M_CHANGED[]    = "Drive %1 changed during the conversion.";
const char M_VERIFY[]     = "Sectors written to drive %1 did not read back the same.";
const char M_REFUSED[]    = "PM-DOS did not accept drive %1 as FAT32.";
const char M_LATE[]       = "Drive %1 is now FAT32, but the last steps did not finish.  Run SCANDISK.";
const char M_CRLF[]       = "\n";

static const char *const disk_err[DE_LAST - DE_FIRST + 1] = {
    "Write protect error",              /* 19 */
    "Invalid unit",
    "Not ready",
    "Invalid device request",
    "Data error",
    "Invalid device request parameters",
    "Seek error",
    "Invalid media type",
    "Sector not found",
    "Printer out of paper error",
    "Write fault error",
    "Read fault error",
    "General failure"                   /* 31 */
};

const char *msg_disk_error( int code )
{
    if ( code < DE_FIRST || code > DE_LAST ) {
        code = DE_GENERAL;
    }
    return disk_err[code - DE_FIRST];
}

/* ------------------------------------------------------------------ */
/* buffered console output                                             */
/* ------------------------------------------------------------------ */

static char         obuf[1024];
static unsigned int olen;
static int          ohandle = H_OUT;

void out_flush( void )
{
    if ( olen ) {
        sys_put( ohandle, obuf, olen );
        olen = 0;
    }
}

static void raw( int handle, const char *src, unsigned int len )
{
    if ( handle != ohandle ) {
        out_flush();
        ohandle = handle;
    }
    while ( len-- ) {
        if ( olen == sizeof( obuf ) ) {
            out_flush();
        }
        obuf[olen++] = *src++;
    }
}

void out_text( int handle, const char *str )
{
    for ( ; *str; str++ ) {
        if ( *str == '\n' ) {
            raw( handle, "\r\n", 2 );
        } else {
            raw( handle, str, 1 );
        }
    }
}

void out_line( int handle, const char *str )
{
    out_text( handle, str );
    out_text( handle, "\n" );
}

void out_msg( int handle, const char *tmpl, const char *a1, const char *a2 )
{
    out_msg3( handle, tmpl, a1, a2, NULL );
}

void out_msg3( int handle, const char *tmpl, const char *a1, const char *a2, const char *a3 )
{
    out_fill( handle, tmpl, a1, a2, a3 );
    out_text( handle, "\n" );
}

/* a message with no line end after it: a question, a progress line */
void out_fill( int handle, const char *tmpl, const char *a1, const char *a2, const char *a3 )
{
    const char *arg;

    for ( ; *tmpl; tmpl++ ) {
        if ( tmpl[0] == '%' && tmpl[1] >= '1' && tmpl[1] <= '3' ) {
            arg = tmpl[1] == '1' ? a1 : (tmpl[1] == '2' ? a2 : a3);
            if ( arg ) {
                raw( handle, arg, str_len( arg ) );
            }
            tmpl++;
            continue;
        }
        if ( *tmpl == '\n' ) {
            raw( handle, "\r\n", 2 );
        } else {
            raw( handle, tmpl, 1 );
        }
    }
}

/* At most 20 digits and 6 separators: 32 bytes is room enough */
char *fmt_bytes( uint64_t val, char *buf )
{
    char tmp[32];
    int len = 0, digits = 0, sep = fmt_group_get();
    char *cur = buf;

    do {
        if ( digits && digits % 3 == 0 && sep ) {
            tmp[len++] = (char)sep;
        }
        tmp[len++] = (char)('0' + div64( &val, 10 ));
        digits++;
    } while ( val != 0 );
    while ( len ) {
        *cur++ = tmp[--len];
    }
    *cur = 0;
    return buf;
}
