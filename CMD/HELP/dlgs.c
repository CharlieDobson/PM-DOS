/*
 * DLGS.C - Find, Print, Printer Setup and About.
 *
 * FIND looks through every topic for a piece of text, from the cursor
 * on and round again to it, and shows the topic it is in with the
 * cursor on the match; F3 looks for the next one.  Match Upper/
 * Lowercase and Whole Word are the original's two options.
 *
 * PRINT writes the topic shown, as plain text, to a printer port or a
 * file; Printer Setup chooses the port.
 */
#include "help.h"

/* ------------------------------------------------------------------ */
/* Find                                                                */
/* ------------------------------------------------------------------ */

static char find_text[128];
static int  match_case, whole_word, have_find;

static int word_ch( int ch )
{
    return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')
           || ch == '_' || ch >= 128;
}

/* what search() works out once: the text's length, and its first
   character as it may be written (twice the same with Match
   Upper/Lowercase) */
static int find_len, find_one, find_two;

/* "find_text" in "line" at "at" or after: the column, or -1.  The first
   character is compared in the loop before anything is called. */
static int match_in( const char *line, int at )
{
    int len = (int)str_len( line ), need = find_len, col, ch;

    for ( col = at; col + need <= len; col++ ) {
        ch = (uint8_t)line[col];
        if ( ch != find_one && ch != find_two ) {
            continue;
        }
        if ( match_case ? mem_cmp( line + col, find_text, (unsigned int)need ) != 0
                        : str_nicmp( line + col, find_text, (unsigned int)need ) != 0 ) {
            continue;
        }
        if ( whole_word ) {
            if ( col > 0 && word_ch( line[col - 1] ) ) {
                continue;
            }
            if ( col + need < len && word_ch( line[col + need] ) ) {
                continue;
            }
        }
        return col;
    }
    return -1;
}

#define LOOK_LINES  256         /* a look at the keyboard after this many */

/* Is Esc pressed while search() runs?  Any other key is dropped, as in
   MS-DOS 6.22's HELP.  In test mode the key file's keys are for what
   comes after the search, unless HLPPOLL is set. */
static int stop_asked( void )
{
    int key;

    if ( key_testing() && sys_getenv( "HLPPOLL" ) == NULL ) {
        return 0;
    }
    key = key_wait_for( 0 );
    return !key_service( key ) && (key & ~K_SHIFT) == K_ESC;
}

/* from just after the cursor, through every topic and round: 1 = where,
   0 = nowhere, -1 = Esc stopped the search */
static int search( int *topic, unsigned int *line, int *col )
{
    static char text[RL_MAX + 1];
    int at_topic = view.topic < 0 ? 0 : view.topic, first = 1, found;
    unsigned int at_line = view.topic < 0 ? 0 : view.line, start_topic, start_line, count;
    int start_col = view.topic < 0 ? -1 : (int)view.col, begin;
    unsigned int visited = 0;

    if ( ntopics == 0 || nhlines == 0 || find_text[0] == 0 ) {
        return 0;                       /* no text: the loop below would not end */
    }
    find_len = (int)str_len( find_text );
    find_one = find_two = (uint8_t)find_text[0];
    if ( !match_case ) {
        find_one = ch_upper( find_one );
        find_two = ch_lower( find_one );
    }
    start_topic = (unsigned int)at_topic;
    start_line = at_line;
    for ( ;; ) {
        count = topics[at_topic].count;
        for ( ; at_line < count; at_line++ ) {
            hlp_plain( topics[at_topic].first + at_line, text, sizeof( text ) );
            begin = first ? start_col + 1 : 0;
            first = 0;
            found = match_in( text, begin );
            if ( found >= 0 ) {
                *topic = at_topic;
                *line = at_line;
                *col = found;
                return 1;
            }
            if ( (unsigned int)at_topic == start_topic && at_line == start_line && visited ) {
                return 0;                       /* all the way round */
            }
            visited++;
            if ( visited % LOOK_LINES == 0 && stop_asked() ) {
                return -1;
            }
        }
        at_topic = (at_topic + 1) % ntopics;
        at_line = 0;
        if ( (unsigned int)at_topic == start_topic && visited > nhlines ) {
            return 0;
        }
        if ( visited > nhlines + 1 ) {
            return 0;
        }
    }
}

static void find_and_show( void )
{
    int topic, col, found;
    unsigned int line;

    app_status( "Searching - press Esc to cancel" );
    app_draw();
    scr_flush();
    found = search( &topic, &line, &col );
    app_status( NULL );
    if ( found == 0 ) {
        msg_box( "Match not found", MB_OKHELP, CTX_NOTFOUND );
    } else if ( found > 0 ) {
        if ( topic != view.topic ) {
            app_show( topic );
        }
        view_goto( line, (unsigned int)col );
    }                                           /* (stopped: all as before) */
}

/* the word the cursor is on, or the one to its left */
static void word_at_cursor( char *out, unsigned int max )
{
    static char text[RL_MAX + 1];
    int at, start, end;

    out[0] = 0;
    if ( view.topic < 0 ) {
        return;
    }
    hlp_plain( topics[view.topic].first + view.line, text, sizeof( text ) );
    at = (int)view.col;
    if ( at > (int)str_len( text ) ) {
        at = (int)str_len( text );
    }
    if ( !(at < (int)str_len( text ) && word_ch( text[at] )) ) {
        while ( at > 0 && !word_ch( text[at - 1] ) ) {
            at--;
        }
        if ( at == 0 ) {
            return;
        }
        at--;
    }
    start = at;
    while ( start > 0 && word_ch( text[start - 1] ) ) {
        start--;
    }
    end = at;
    while ( text[end] && word_ch( text[end] ) ) {
        end++;
    }
    if ( (unsigned int)(end - start) >= max ) {
        end = start + (int)max - 1;
    }
    mem_cpy( out, text + start, (unsigned int)(end - start) );
    out[end - start] = 0;
}

/* The box works on copies, put back by OK: Esc keeps nothing that was
   typed or ticked, as in MS-DOS 6.22's HELP, whose layout this is. */
int dlg_find( void )
{
    CTL ctl[8];
    DLG dlg;
    char text[sizeof( find_text )];
    int count = 0, use_case = match_case, use_word = whole_word;

    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    word_at_cursor( text, sizeof( text ) );
    if ( text[0] == 0 ) {
        str_cpy( text, find_text );
    }
    ctl[count].type = CT_LABEL; ctl[count].row = 2; ctl[count].col = 2;
    ctl[count++].text = "&Find What:";
    ctl[count].type = CT_EDIT; ctl[count].row = 2; ctl[count].col = 14; ctl[count].width = 42;
    ctl[count].buf = text; ctl[count++].max = sizeof( text );
    ctl[count].type = CT_CHECK; ctl[count].row = 6; ctl[count].col = 5;
    ctl[count].text = "&Match Upper/Lowercase"; ctl[count++].value = &use_case;
    ctl[count].type = CT_CHECK; ctl[count].row = 6; ctl[count].col = 38;
    ctl[count].text = "&Whole Word"; ctl[count++].value = &use_word;
    ctl[count].type = CT_RULE; ctl[count++].row = 8;
    ctl[count].type = CT_BUTTON; ctl[count].row = 9; ctl[count].col = 9;
    ctl[count].text = "OK"; ctl[count].id = ID_OK; ctl[count++].is_default = 1;
    ctl[count].type = CT_BUTTON; ctl[count].row = 9; ctl[count].col = 24;
    ctl[count].text = "Cancel"; ctl[count++].id = ID_CANCEL;
    ctl[count].type = CT_BUTTON; ctl[count].row = 9; ctl[count].col = 42;
    ctl[count].text = "&Help"; ctl[count++].id = ID_HELP;
    dlg.title = "Find";
    dlg.rows = 11;
    dlg.cols = 59;
    dlg.ctl = ctl;
    dlg.nctl = count;
    dlg.focus = 1;
    dlg.context = CTX_FIND_DLG;
    dlg.data = text;                    /* the text typed, for dlg_need_text */
    dlg.activate = dlg_need_text;
    if ( dlg_run( &dlg ) != ID_OK || text[0] == 0 ) {
        return 0;
    }
    str_cpy( find_text, text );
    match_case = use_case;
    whole_word = use_word;
    have_find = 1;
    find_and_show();
    return 1;
}

/* F3: the last text again; with none yet, the word under the cursor */
void find_again( void )
{
    char offer[128];

    if ( !have_find ) {
        word_at_cursor( offer, sizeof( offer ) );
        if ( offer[0] == 0 ) {
            dlg_find();
            return;
        }
        str_cpy( find_text, offer );
        have_find = 1;
    }
    find_and_show();
}

/* ------------------------------------------------------------------ */
/* Print                                                               */
/* ------------------------------------------------------------------ */

char print_port[8] = "LPT1";

static int  print_where = 1;            /* 1 printer, 2 file */
static char print_file[PATH_MAX];

static const char *const ports[] = { "LPT1", "LPT2", "LPT3", "COM1", "COM2" };
static const char *const port_labels[] = { "LPT&1", "LPT&2", "LPT&3", "&COM1", "C&OM2" };

/* Printer Setup: the port, by its own letter; Esc keeps nothing.  The
   box is not centered: it sits two rows down and six columns in from
   the Print box's corner, as in 6.22. */
static void dlg_printer_setup( const DLG *print )
{
    CTL ctl[10];                        /* a label, five ports, a rule, three buttons */
    DLG dlg;
    int count = 0, index, choice = 0;

    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    for ( index = 0; index < 5; index++ ) {
        if ( str_icmp( ports[index], print_port ) == 0 ) {
            choice = index;
        }
    }
    ctl[count].type = CT_LABEL; ctl[count].row = 2; ctl[count].col = 4;
    ctl[count++].text = "Use the printer connected to:";
    for ( index = 0; index < 5; index++ ) {
        ctl[count].type = CT_RADIO;
        ctl[count].row = 4 + (index < 3 ? index : index - 3);
        ctl[count].col = index < 3 ? 6 : 22;
        ctl[count].text = port_labels[index];
        ctl[count].value = &choice;
        ctl[count++].id = index;
    }
    ctl[count].type = CT_RULE; ctl[count++].row = 8;
    ctl[count].type = CT_BUTTON; ctl[count].row = 9; ctl[count].col = 2;
    ctl[count].text = "OK"; ctl[count].id = ID_OK; ctl[count++].is_default = 1;
    ctl[count].type = CT_BUTTON; ctl[count].row = 9; ctl[count].col = 14; ctl[count].width = 8;
    ctl[count].text = "Cancel"; ctl[count++].id = ID_CANCEL;
    ctl[count].type = CT_BUTTON; ctl[count].row = 9; ctl[count].col = 29;
    ctl[count].text = "&Help"; ctl[count++].id = ID_HELP;
    dlg.title = "Printer Setup";
    dlg.rows = 11;
    dlg.cols = 40;
    dlg.top = print->top + 2;
    dlg.left = print->left + 6;
    dlg.ctl = ctl;
    dlg.nctl = count;
    dlg.focus = 1 + choice;
    dlg.context = CTX_SETUP_DLG;
    if ( dlg_run( &dlg ) == ID_OK ) {
        str_cpy( print_port, ports[choice] );
    }
}

/* what the Print box works on, put back by OK: Esc keeps nothing */
typedef struct {
    int  where;
    char file[PATH_MAX];
    char label[24];                     /* "&Printer on " and the port */
} PRINTBOX;

static void print_label( PRINTBOX *box )
{
    str_cpy( box->label, "&Printer on " );
    str_catn( box->label, print_port, sizeof( box->label ) );
}

static int print_press( DLG *dlg, int ctl )
{
    PRINTBOX *box = (PRINTBOX *)dlg->data;
    int id = dlg->ctl[ctl].id;

    if ( id == ID_YES ) {                       /* Printer Setup... */
        dlg_printer_setup( dlg );
        print_label( box );                     /* the port it chose */
        return 0;
    }
    if ( id == ID_OK && box->where == 2 && box->file[0] == 0 ) {
        return 0;
    }
    return id;
}

static int print_topic( const char *where, int is_file )
{
    static char text[RL_MAX + 3];
    uint32_t handle;
    unsigned int done, line, count, len;
    int rc;

    rc = is_file ? sys_create( where, &handle ) : sys_open_write( where, &handle );
    if ( rc ) {
        return rc;
    }
    count = topics[view.topic].count;
    for ( line = 0; line < count && rc == 0; line++ ) {
        hlp_plain( topics[view.topic].first + line, text, RL_MAX + 1 );
        len = str_len( text );
        text[len++] = '\r';
        text[len++] = '\n';
        rc = sys_write( handle, text, len, &done );
    }
    if ( rc == 0 ) {
        rc = sys_write( handle, "\f", 1, &done );
    }
    sys_close( handle );
    return rc;
}

/* File's field is File's own (UI.H): the group's stop while File is
   chosen, as in MS-DOS 6.22's HELP */
int dlg_print( void )
{
    CTL ctl[10];
    DLG dlg;
    static PRINTBOX box;
    int count = 0, rc, field;

    if ( view.topic < 0 ) {
        return 0;
    }
    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    box.where = print_where;
    str_cpy( box.file, print_file );
    print_label( &box );
    ctl[count].type = CT_LABEL; ctl[count].row = 2; ctl[count].col = 5;
    ctl[count++].text = "Print the current topic to:";
    ctl[count].type = CT_RADIO; ctl[count].row = 4; ctl[count].col = 6;
    ctl[count].text = box.label; ctl[count].value = &box.where; ctl[count++].id = 1;
    ctl[count].type = CT_RADIO; ctl[count].row = 5; ctl[count].col = 6;
    ctl[count].text = "&File"; ctl[count].value = &box.where; ctl[count++].id = 2;
    ctl[count].type = CT_LABEL; ctl[count].row = 7; ctl[count].col = 5;
    ctl[count++].text = "Filename:";
    field = count;
    ctl[count].type = CT_EDIT; ctl[count].row = 7; ctl[count].col = 16; ctl[count].width = 31;
    ctl[count].buf = box.file; ctl[count].max = sizeof( box.file );
    ctl[count].value = &box.where; ctl[count++].id = 2;
    ctl[count].type = CT_RULE; ctl[count++].row = 9;
    ctl[count].type = CT_BUTTON; ctl[count].row = 10; ctl[count].col = 2;
    ctl[count].text = "OK"; ctl[count].id = ID_OK; ctl[count++].is_default = 1;
    ctl[count].type = CT_BUTTON; ctl[count].row = 10; ctl[count].col = 11; ctl[count].width = 8;
    ctl[count].text = "Cancel"; ctl[count++].id = ID_CANCEL;
    ctl[count].type = CT_BUTTON; ctl[count].row = 10; ctl[count].col = 22; ctl[count].width = 18;
    ctl[count].text = "Printer &Setup..."; ctl[count++].id = ID_YES;
    ctl[count].type = CT_BUTTON; ctl[count].row = 10; ctl[count].col = 43;
    ctl[count].text = "&Help"; ctl[count++].id = ID_HELP;
    dlg.title = "Print";
    dlg.rows = 12;
    dlg.cols = 53;
    dlg.ctl = ctl;
    dlg.nctl = count;
    dlg.focus = box.where == 2 ? field : 1;
    dlg.context = CTX_PRINT_DLG;
    dlg.data = &box;
    dlg.activate = print_press;
    if ( dlg_run( &dlg ) != ID_OK ) {
        return 0;
    }
    print_where = box.where;
    str_cpy( print_file, box.file );
    rc = print_topic( print_where == 2 ? print_file : print_port, print_where == 2 );
    if ( rc ) {
        msg_box2( print_where == 2 ? "The file could not be written." : "The printer could not be written to.",
                  err_text( rc ), MB_OK, NULL );
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* About                                                               */
/* ------------------------------------------------------------------ */

void dlg_about( void )
{
    msg_box2( "PM-DOS Help", "Version 1.0", MB_OK, NULL );
}
