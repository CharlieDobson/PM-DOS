/*
 * MAIN.C - LABEL/32: command line, prompts and the label change.
 *
 *   LABEL [drive:][label]
 *
 * The sequence is that of the MS-DOS 4.0 LABEL (LABEL.ASM): find the
 * current label; take the new one from the command line, or, when the
 * command line has none or it holds an invalid character, show the
 * current label and serial number and prompt for one; if ENTER was
 * pressed and a label exists, ask whether to delete it; then delete
 * the old label and create the new one.
 *
 * Answers are read with DOS 0Ah, typed or redirected, so DOS echoes
 * them on standard output; each one is followed by CR CR LF, at once
 * on the screen and at the end into a file, as MS-DOS 6.22's LABEL has
 * it (measured 2026-12-24, SH61 m622L5, m622L6, m622LK5; AFTER-REVIEW
 * item 61 SD20).
 *
 * DOS does the last step with FCB delete and a create with the volume
 * attribute.  LABEL/32 edits the root directory itself, the same way:
 * every label entry is deleted and the new entry goes in the first
 * free slot, stamped with the current date and time.
 *
 * exFAT has a label entry of its own in the root, which LABEL rewrites
 * in place (FAT.C).  Its label keeps the case it was typed in, as
 * other systems keep it.
 */
#include "label.h"

static int     drive;
static int     locked;
static char    cmd_label[130];
static char    old_name[LABEL_LEN + 1];   /* the label found, as shown */
static ROOTDIR root;
static int     out_is_dev;                /* standard output not a file */
static int     ends_owed;                 /* answer ends not yet written */

/* characters DOS 5+ refuse in a label, besides control characters */
static const char bad_chars[] = "*?/\\|.,;:+=[]()&^<>\"";

/* FAT32 and exFAT volumes take the FAT32 form of the lock call */
static int big_volume( void )
{
    return vol.fattype == 32 || vol.exfat;
}

static void finish( int code )
{
    while ( ends_owed > 0 ) {
        out_text( H_OUT, M_ENDANSWER );
        ends_owed--;
    }
    out_flush();
    if ( locked ) {
        sys_reset_drive( drive );
        sys_unlock( drive, big_volume() );
        locked = 0;
    }
    sys_exit( code );
}

void out_of_memory( void )
{
    out_line( H_ERR, M_NOMEM );
    finish( 1 );
}

/* xalloc asks this before it gives up: LABEL keeps nothing it could
   give back */
int mem_reclaim( void )
{
    return 0;
}

static char *drive_letter( char *buf )
{
    buf[0] = (char)('A' + drive);
    buf[1] = 0;
    return buf;
}

void disk_error( int code, int writing )
{
    char drv_buf[4];

    out_msg( H_ERR, writing ? M_WRITING : M_READING, msg_disk_error( code ),
             drive_letter( drv_buf ) );
    finish( 1 );
}

/* ------------------------------------------------------------------ */
/* command line                                                        */
/* ------------------------------------------------------------------ */

/*
 * [drive:][label]: the label is the rest of the line, spaces included.
 * Blanks between the drive and the label are skipped (DOS 4.0 LABEL
 * prompted instead when the character after the colon was a blank).
 */
static void parse_cmdline( void )
{
    const char *cur = sys_cmdline(), *scan;
    int ch, len = 0;

    for ( scan = cur; *scan; scan++ ) {
        if ( scan[0] == '/' && scan[1] == '?' ) {
            out_text( H_OUT, M_HELP );
            finish( 0 );
        }
    }

    drive = sys_get_drive();
    while ( *cur == ' ' ) {
        cur++;
    }
    if ( cur[0] && cur[1] == ':' ) {
        ch = ch_upper( cur[0] );
        if ( ch < 'A' || ch > 'Z' ) {
            out_line( H_ERR, M_BADDRV );
            finish( 1 );
        }
        drive = ch - 'A';
        cur += 2;
        while ( *cur == ' ' ) {
            cur++;
        }
    }
    while ( *cur && *cur != '\r' && *cur != '\n' &&
            len < (int)sizeof( cmd_label ) - 1 ) {
        cmd_label[len++] = *cur++;
    }
    cmd_label[len] = 0;
}

static void check_drive( void )
{
    int type = sys_drive_type( drive ), real;

    if ( type == DRV_INVALID ) {
        out_line( H_ERR, M_BADDRV );
        finish( 1 );
    }
    if ( type == DRV_REMOTE ) {
        out_msg( H_ERR, M_NONET, "LABEL", NULL );
        finish( 1 );
    }
    real = sys_truename_drive( drive );
    if ( type == DRV_SUBST || (real >= 0 && real != drive) ) {
        out_msg( H_ERR, M_SUBST, "LABEL", NULL );
        finish( 1 );
    }
}

/* ------------------------------------------------------------------ */
/* labels                                                              */
/* ------------------------------------------------------------------ */

/*
 * The 11-byte directory form of a typed label: upper case (on exFAT the
 * case typed), blank padded.  As in DOS every character is checked, but
 * only the first 11 are kept.  Returns -1 for an invalid character, 0 for
 * an empty label (ENTER for none), LBL_NOENTRY for one that starts with a
 * blank, 1 otherwise.
 *
 * A LABEL THAT STARTS WITH A BLANK GETS NO DIRECTORY ENTRY ON FAT: MS-DOS
 * 6.22's LABEL deletes the old label and says "Cannot make directory
 * entry" for "  lower", " lower" and "  " typed at its question (measured
 * 2026-12-24, SH61 m622L7; AFTER-REVIEW item 61 SD37).  The blanks were
 * skipped until then, so "  lower" made LOWER, and "  " asked whether to
 * delete the label.  Blanks in front of a label on the command line are
 * skipped (parse_cmdline), as 6.22 skips them.  exFAT, which 6.22 never
 * had, skips them as before.
 */
#define LBL_NOENTRY 2

static int make_label( const char *src, uint8_t *out )
{
    const char *bad;
    int i, len = 0, ch;

    if ( vol.exfat ) {
        while ( *src == ' ' ) {
            src++;
        }
    }
    for ( i = 0; src[i]; i++ ) {
        ch = (uint8_t)src[i];
        if ( ch < ' ' ) {
            return -1;
        }
        for ( bad = bad_chars; *bad; bad++ ) {
            if ( ch == (uint8_t)*bad ) {
                return -1;
            }
        }
    }
    if ( src[0] == ' ' ) {
        return LBL_NOENTRY;
    }
    mem_set( out, ' ', LABEL_LEN );
    for ( i = 0; src[i] && len < LABEL_LEN; i++ ) {
        ch = (uint8_t)src[i];
        if ( !vol.exfat ) {
            ch = ch >= 0x80 ? sys_upcase( ch ) : ch_upper( ch );
        }
        out[len++] = (uint8_t)ch;
    }
    return len > 0;
}

/* the current label into old_name; 1 if there is one */
static int find_label( void )
{
    int idx;

    old_name[0] = 0;
    if ( vol.exfat ) {
        return xf_get_label( old_name );
    }
    root_load( &root );
    idx = root_next_label( &root, 0 );
    if ( idx < 0 ) {
        return 0;
    }
    mem_cpy( old_name, root.data + (unsigned int)idx * DE_LEN, LABEL_LEN );
    if ( (uint8_t)old_name[0] == E5_ALIAS ) {
        old_name[0] = (char)DEL_MARK;
    }
    old_name[LABEL_LEN] = 0;
    return 1;
}

/* "Volume in drive C is ..." and the serial number */
static void show_label( int have )
{
    char drv_buf[4], hi_buf[8], lo_buf[8];

    if ( have ) {
        out_msg( H_OUT, M_HASLABEL, drive_letter( drv_buf ), old_name );
    } else {
        out_msg( H_OUT, M_NOLABEL, drive_letter( drv_buf ), NULL );
    }
    if ( vol.has_serial ) {
        out_msg( H_OUT, M_SERIAL, fmt_hex4( vol.serial >> 16, hi_buf ),
                 fmt_hex4( vol.serial & 0xFFFF, lo_buf ) );
    }
}

/* the end of an answer: CR CR LF now on the screen, into a file when
   LABEL ends (finish) */
static void answer_end( void )
{
    if ( out_is_dev ) {
        out_text( H_OUT, M_ENDANSWER );
        out_flush();
    } else {
        ends_owed++;
    }
}

/* "Volume label (11 characters, ENTER for none)? " until it is valid.
   The prompt goes to standard error, so "LABEL A: < IN > OUT" leaves
   the prompt out of OUT and still shows it, as MS-DOS 6.22's LABEL
   writes it (measured 2026-12-23, SH61 m622LH; AFTER-REVIEW item 61
   SD6).  It went to standard output until 2026-12-23.  DOS takes 11
   characters and beeps at more; an invalid label is followed by a
   blank line (SD20). */
static int ask_label( uint8_t *label, int bad )
{
    char buf[LABEL_LEN + 1];
    int result;

    for ( ;; ) {
        if ( bad ) {
            out_line( H_ERR, M_BADCHR );
            out_text( H_ERR, M_CRLF );
        }
        out_text( H_ERR, M_NEWLABEL );
        out_flush();
        if ( sys_read_line( buf, LABEL_LEN ) < 0 ) {
            buf[0] = 0;                 /* end of input: ENTER */
        } else {
            answer_end();
        }
        result = make_label( buf, label );
        if ( result >= 0 ) {
            return result;
        }
        bad = 1;
    }
}

/* "Delete current volume label (Y/N)? " until the answer is Y or N; a
   new line comes before the first question only.  DOS takes one
   character and beeps at more, so "YES" is Y.  End of input answers N. */
static int ask_delete( void )
{
    char buf[2];
    int got, answer;

    out_text( H_OUT, M_CRLF );
    for ( ;; ) {
        out_text( H_OUT, M_DELLABEL );
        out_flush();
        got = sys_read_line( buf, 1 );
        if ( got < 0 ) {
            return 0;
        }
        answer_end();
        answer = got ? ch_upper( (uint8_t)buf[0] ) : 0;
        if ( answer == 'Y' ) {
            return 1;
        }
        if ( answer == 'N' ) {
            return 0;
        }
    }
}

/* "Cannot make directory entry", and LABEL ends.  On standard output,
   after a line end, as MS-DOS 6.22's LABEL says it (measured 2026-12-24,
   SH61 m622L7, m622LF7; AFTER-REVIEW item 61 SD37); it went to standard
   error until then. */
static void no_entry( void )
{
    out_text( H_OUT, M_CRLF );
    out_line( H_OUT, M_NOROOM );
    finish( 1 );
}

/* delete every label, then create the new one (label NULL: none) */
static void change_label( const uint8_t *label )
{
    char drv_buf[4];
    uint16_t date, time;
    uint8_t *ent;
    int idx, err;

    if ( sys_lock( drive, big_volume() ) != 0 ) {
        drv_buf[0] = (char)('A' + drive);
        drv_buf[1] = ':';
        drv_buf[2] = 0;
        out_msg( H_ERR, M_NOLOCK, drv_buf, NULL );
        finish( 1 );
    }
    locked = 1;

    /* the disk may have been changed at a prompt: like DOS, label the
       disk in the drive now, so read its layout and root afresh */
    sys_reset_drive( drive );
    err = drive_open( drive );
    if ( err != 0 ) {
        disk_error( err, 0 );
    }
    if ( vol.exfat ) {
        if ( xf_set_label( label ) != 0 ) {
            no_entry();
        }
        return;
    }
    root_free( &root );
    root_load( &root );

    for ( idx = root_next_label( &root, 0 ); idx >= 0;
          idx = root_next_label( &root, (unsigned int)idx + 1 ) ) {
        root.data[(unsigned int)idx * DE_LEN] = DEL_MARK;
        root_touch( &root, (unsigned int)idx );
    }
    if ( label ) {
        /* a slot is always free when a label was just deleted, so
           nothing has been written if there is no room */
        idx = root_free_slot( &root );
        if ( idx < 0 && root_grow( &root ) == 0 ) {
            idx = root_free_slot( &root );
        }
        if ( idx < 0 ) {
            no_entry();
        }
        ent = root.data + (unsigned int)idx * DE_LEN;
        mem_set( ent, 0, DE_LEN );
        mem_cpy( ent, label, LABEL_LEN );
        if ( ent[0] == DEL_MARK ) {
            ent[0] = E5_ALIAS;
        }
        /* the volume bit and the archive bit, 28h, as MS-DOS 6.22's
           LABEL and PM-DOS's FORMAT write the entry (SH61 m622MV,
           m622LB; AFTER-REVIEW item 61 SN12).  It was 08h until
           2026-12-23. */
        ent[DE_ATTR] = A_VOLID | A_ARCH;
        sys_get_datetime( &date, &time );
        WR16( ent + DE_TIME, time );
        WR16( ent + DE_DATE, date );
        root_touch( &root, (unsigned int)idx );
    }
    root_write( &root );
    boot_set_label( label ? label : (const uint8_t *)"NO NAME    " );
}

/* ------------------------------------------------------------------ */
/* main sequence                                                       */
/* ------------------------------------------------------------------ */

void label_main( void )
{
    uint8_t label[LABEL_LEN];
    int err, old, have = 0, bad = 0, del = 0;

    if ( sys_init() != 0 ) {
        sys_exit( 1 );
    }
    out_is_dev = sys_out_is_device();
    parse_cmdline();
    check_drive();

    sys_reset_drive( drive );
    err = drive_open( drive );
    if ( err != 0 ) {
        disk_error( err, 0 );
    }
    old = find_label();

    if ( cmd_label[0] ) {
        have = make_label( cmd_label, label );
        if ( have < 0 ) {
            have = 0;
            bad = 1;
        }
    }
    if ( !have ) {
        show_label( old );
        have = ask_label( label, bad );
    }
    if ( have == LBL_NOENTRY ) {
        if ( old ) {
            change_label( NULL );       /* the old label goes, as in DOS */
        }
        no_entry();
    }
    if ( old && !have ) {
        del = ask_delete();
    }

    if ( have || del ) {
        change_label( have ? label : NULL );
    }
    finish( 0 );
}
