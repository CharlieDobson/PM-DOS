/*
 * UI.C - the shell's menus, its message boxes, and what a dialog looks
 * like on a graphics screen.  The menu bar, the menus and the dialogs
 * are CMD\LIB\UI.C's (UI.H): EDIT's machinery, shared with EDIT, HELP
 * and PMD.  The shell's way is in ui_look: the bar on the line under
 * the title, a mark beside a menu item that is on, the arrows walking
 * check boxes as well as buttons, Space on a list as Enter is, a
 * letter typed in a list passing over blanks and brackets, and a list's
 * scroll bar SCR.C's.
 *
 * THE MENU BAR HAS TWO SETS OF MENUS, as the MS-DOS Shell's has: one
 * for when the keys are among files and directories (File, Options,
 * View, Tree, Help) and one for when they are in the list of programs,
 * where File means something else and there is no Tree.
 *
 * ON A GRAPHICS SCREEN the same tables are drawn with a little more:
 * a title bar, a button is a box and not a pair of angle brackets, a
 * check box and an option button are icons, an entry field has a line
 * round it, and an access key is underlined.
 */
#include "shell.h"

/* ------------------------------------------------------------------ */
/* the menus                                                           */
/* ------------------------------------------------------------------ */

static const MITEM file_items[] = {
    { "&Open",               "Enter",  CMD_OPEN,      "Starts a program, or opens a file with its program" },
    { "&Run...",             "",       CMD_RUN,       "Runs a command you type" },
    { "&Print",              "",       CMD_PRINT,     "Sends the selected files to the printer" },
    { "Associ&ate...",       "",       CMD_ASSOCIATE, "Ties a kind of file to the program that opens it" },
    { "Searc&h...",          "",       CMD_SEARCH,    "Looks for files by name" },
    { "&View File Contents", "F9",     CMD_VIEWFILE,  "Shows what is in the file" },
    { NULL,                  NULL,     0,             NULL },
    { "&Move...",            "F7",     CMD_MOVE,      "Moves the selected files to another directory" },
    { "&Copy...",            "F8",     CMD_COPY,      "Copies the selected files" },
    { "&Delete...",          "Del",    CMD_DELETE,    "Deletes the selected files, or an empty directory" },
    { "Re&name...",          "",       CMD_RENAME,    "Gives a file or a directory another name" },
    { "Chan&ge Attributes...", "",     CMD_ATTRIB,    "Sets the hidden, system, archive and read-only marks" },
    { NULL,                  NULL,     0,             NULL },
    { "Cr&eate Directory...", "",      CMD_MKDIR,     "Makes a directory inside the selected one" },
    { NULL,                  NULL,     0,             NULL },
    { "&Select All",         "Ctrl+/", CMD_SELALL,    "Selects every file in the list" },
    { "Dese&lect All",       "Ctrl+\\", CMD_DESELALL, "Selects none of them" },
    { NULL,                  NULL,     0,             NULL },
    { "E&xit",               "Alt+F4", CMD_EXIT,      "Leaves the shell" }
};

static const MITEM pfile_items[] = {
    { "&New...",        "",       CMD_PNEW,     "Adds a program or a group to this group" },
    { "&Open",          "Enter",  CMD_POPEN,    "Starts the program, or opens the group" },
    { "&Copy",          "",       CMD_PCOPY,    "Copies the program into another group" },
    { "&Delete...",     "Del",    CMD_PDELETE,  "Takes the program or the empty group off the list" },
    { "&Properties...", "",       CMD_PPROPS,   "The title, the commands and the rest" },
    { "&Reorder",       "",       CMD_PREORDER, "Moves the entry to another place in the list" },
    { NULL,             NULL,     0,            NULL },
    { "R&un...",        "",       CMD_RUN,      "Runs a command you type" },
    { NULL,             NULL,     0,            NULL },
    { "E&xit",          "Alt+F4", CMD_EXIT,     "Leaves the shell" }
};

static const MITEM options_items[] = {
    { "&Confirmation...",          "", CMD_CONFIRM,  "What the shell asks about before it acts" },
    { "&File Display Options...",  "", CMD_FILEOPTS, "Which files are listed, and in what order" },
    { "&Select Across Directories", "", CMD_ACROSS,  "Keeps files selected when another directory is shown" },
    { "Show &Information...",      "", CMD_INFO,     "The file, the selection, the directory and the disk" },
    { NULL,                        NULL, 0,          NULL },
    { "&Display...",               "", CMD_DISPLAY,  "Text or graphics, and how many lines" },
    { "C&olors...",                "", CMD_COLORS,   "The color scheme" }
};

static const MITEM view_items[] = {
    { "&Single File List",   "",         CMD_VSINGLE,   "One drive's directories and files" },
    { "&Dual File Lists",    "",         CMD_VDUAL,     "Two of them, one above the other" },
    { "&All Files",          "",         CMD_VALL,      "Every file on the drive in one list" },
    { "Program/&File Lists", "",         CMD_VPROGFILE, "Files above, programs below" },
    { "&Program List",       "",         CMD_VPROGS,    "The programs alone" },
    { NULL,                  NULL,       0,             NULL },
    { "&Repaint Screen",     "Shift+F5", CMD_REPAINT,   "Draws the screen again" },
    { "R&efresh",            "F5",       CMD_REFRESH,   "Reads the disk again" }
};

static const MITEM tree_items[] = {
    { "E&xpand One Level", "+",      CMD_EXPAND1,   "Shows the directories inside the selected one" },
    { "Expand &Branch",    "*",      CMD_EXPANDBR,  "Shows every directory below the selected one" },
    { "Expand &All",       "Ctrl+*", CMD_EXPANDALL, "Shows every directory on the drive" },
    { "&Collapse Branch",  "-",      CMD_COLLAPSE,  "Hides the directories inside the selected one" }
};

static const MITEM help_items[] = {
    { "&Index",        "", CMD_HINDEX,    "The list of help subjects" },
    { "&Keyboard",     "", CMD_HKEYS,     "What the keys do" },
    { "S&hell Basics", "", CMD_HBASICS,   "The parts of the screen and how to move among them" },
    { "&Commands",     "", CMD_HCOMMANDS, "What each menu command does" },
    { "&Procedures",   "", CMD_HPROCS,    "How to do the usual things" },
    { "&Using Help",   "", CMD_HUSING,    "How help itself works" },
    { NULL,            NULL, 0,           NULL },
    { "&About Shell",  "", CMD_ABOUT,     "The shell's version" }
};

#define COUNT( table )  (int)(sizeof( table ) / sizeof( MITEM ))

static const MENU file_menus[] = {
    { "&File",    file_items,    COUNT( file_items ) },
    { "&Options", options_items, COUNT( options_items ) },
    { "&View",    view_items,    COUNT( view_items ) },
    { "&Tree",    tree_items,    COUNT( tree_items ) },
    { "&Help",    help_items,    COUNT( help_items ) }
};

static const MENU prog_menus[] = {
    { "&File",    pfile_items,   COUNT( pfile_items ) },
    { "&Options", options_items, COUNT( options_items ) },
    { "&View",    view_items,    COUNT( view_items ) },
    { "&Help",    help_items,    COUNT( help_items ) }
};

/* the bar for where the keys are: among files, or in the programs */
static const MENU *menu_bar( int *count )
{
    if ( app_files_menu() ) {
        *count = (int)(sizeof( file_menus ) / sizeof( MENU ));
        return file_menus;
    }
    *count = (int)(sizeof( prog_menus ) / sizeof( MENU ));
    return prog_menus;
}

/* ------------------------------------------------------------------ */
/* the look of a dialog                                                */
/* ------------------------------------------------------------------ */

/* a box with its title in a bar across the top, and its shadow */
void dlg_frame( int top, int left, int rows, int cols, const char *title )
{
    int right = left + cols - 1, len;

    scr_box( top, left, top + rows - 1, right, pal.dlg );
    scr_shadow( top, left, top + rows - 1, right, pal.shadow );
    if ( title ) {
        len = (int)str_len( title );
        scr_fill( top, left, cols, ' ', pal.dlg_title );
        scr_put( top, left + (cols - len) / 2, title, pal.dlg_title );
        scr_flag( top, left, cols, CF_GRAD | scr_bar_edges() );
        scr_flag( top, left, 1, CF_LEFT );
        scr_flag( top, right, 1, CF_RIGHT );
    }
}

static void draw_button( int row, int col, const char *text, int focus )
{
    uint8_t attr = focus ? pal.button_focus : pal.button;
    int len = scr_hotlen( text );

    scr_ch( row, col, gfx_on ? ' ' : '<', attr );
    scr_ch( row, col + 1, ' ', attr );
    scr_hot( row, col + 2, text, attr, focus ? attr : pal.dlg_hot );
    scr_ch( row, col + 2 + len, ' ', attr );
    scr_ch( row, col + 3 + len, gfx_on ? ' ' : '>', attr );
    scr_flag( row, col, len + 4, CF_TOP | CF_BOTTOM );
    scr_flag( row, col, 1, CF_LEFT );
    scr_flag( row, col + 3 + len, 1, CF_RIGHT );
    if ( focus ) {
        scr_cursor( row, col + 2, gfx_on ? CUR_HIDE : CUR_LINE );
    }
}

/* a check box or an option button: three characters and a blank, or an
   icon as wide, then its label - underlined, on a graphics screen,
   while it has the focus */
static void draw_check( int row, int col, int on, int radio, const char *text, int focus )
{
    if ( gfx_on ) {
        scr_icon( row, col, radio ? (on ? IC_RADIO_ON : IC_RADIO_OFF)
                                  : (on ? IC_CHECK_ON : IC_CHECK_OFF), pal.dlg );
        scr_fill( row, col + 2, 2, ' ', pal.dlg );
    } else {
        scr_put( row, col, radio ? (on ? "(\x07)" : "( )") : (on ? "[X]" : "[ ]"), pal.dlg );
    }
    if ( focus ) {
        scr_cursor( row, col + 1, gfx_on ? CUR_HIDE : CUR_LINE );
    }
    scr_hot( row, col + 4, text, pal.dlg, pal.dlg_hot );
    if ( focus && gfx_on ) {
        scr_flag( row, col + 4, scr_hotlen( text ), CF_BOTTOM );
    }
}

/* an entry field: a line round it on a graphics screen */
static void draw_field( int row, int col, int width )
{
    scr_flag( row, col, width, CF_TOP | CF_BOTTOM );
    scr_flag( row, col, 1, CF_LEFT );
    scr_flag( row, col + width - 1, 1, CF_RIGHT );
}

/* F1 in a dialog, and its Help button */
static void dialog_help( DLG *dlg )
{
    help_show( dlg->help );
}

const UISTYLE ui_look = {
    UI_ARROWS_CHECKS | UI_SPACE_PICKS | UI_LIST_SKIP,
    NULL, 0,                            /* menu_bar says */
    MENU_ROW,
    "F1=Help   Enter=OK   Esc=Cancel   Tab=Next Field",
    { &pal.menu, &pal.menu_hot, &pal.menu_sel, &pal.menu_sel_hot, &pal.menu_off,
      &pal.dlg, &pal.dlg_hot, &pal.field, &pal.field_sel, &pal.button, &pal.button_focus,
      &pal.select, &pal.shadow },
    menu_bar,
    NULL,                               /* items */
    NULL,                               /* menu_hint */
    NULL,                               /* menu_help */
    app_checked,
    dialog_help,
    dlg_frame,
    draw_button,
    draw_check,
    draw_field,
    sbar_draw,
    sbar_hit
};

/* ------------------------------------------------------------------ */
/* controls, filled in a line at a time                                */
/* ------------------------------------------------------------------ */

static void ctl_at_cell( CTL *ctl, int type, int row, int col, const char *text )
{
    mem_set( ctl, 0, sizeof( *ctl ) );
    ctl->type = type;
    ctl->row = row;
    ctl->col = col;
    ctl->text = text;
}

void ctl_label( CTL *ctl, int row, int col, const char *text )
{
    ctl_at_cell( ctl, CT_LABEL, row, col, text );
}

void ctl_text( CTL *ctl, int row, int col, int width, const char *text )
{
    ctl_at_cell( ctl, CT_TEXT, row, col, text );
    ctl->width = width;
}

void ctl_edit( CTL *ctl, int row, int col, int width, char *buf, int max )
{
    ctl_at_cell( ctl, CT_EDIT, row, col, NULL );
    ctl->width = width;
    ctl->buf = buf;
    ctl->max = max;
}

void ctl_check( CTL *ctl, int row, int col, const char *text, int *value )
{
    ctl_at_cell( ctl, CT_CHECK, row, col, text );
    ctl->value = value;
}

void ctl_radio( CTL *ctl, int row, int col, const char *text, int *value, int id )
{
    ctl_at_cell( ctl, CT_RADIO, row, col, text );
    ctl->value = value;
    ctl->id = id;
}

void ctl_button( CTL *ctl, int row, int col, const char *text, int id, int is_default )
{
    ctl_at_cell( ctl, CT_BUTTON, row, col, text );
    ctl->id = id;
    ctl->is_default = is_default;
}

/* ------------------------------------------------------------------ */
/* message boxes                                                       */
/* ------------------------------------------------------------------ */

/* lines of text, a "\n" between them, over a row of buttons */
int msg_text( const char *title, const char *text, int buttons, int help )
{
    CTL ctl[4];
    DLG dlg;
    int width = 0, len, nbtn = 0, index, col, total = 0, lines = 0;
    const char *labels[3], *cur, *end;
    int ids[3];

    for ( cur = text; *cur; cur += len + (end ? 1 : 0) ) {
        end = str_chr( cur, '\n' );
        len = end ? (int)(end - cur) : (int)str_len( cur );
        if ( len > width ) {
            width = len;
        }
        lines++;
    }
    switch ( buttons ) {
    case MB_YESNO:
        labels[0] = "&Yes"; ids[0] = ID_YES;
        labels[1] = "&No";  ids[1] = ID_NO;
        nbtn = 2;
        break;
    case MB_YESNOCANCEL:
        labels[0] = "&Yes";   ids[0] = ID_YES;
        labels[1] = "&No";    ids[1] = ID_NO;
        labels[2] = "Cancel"; ids[2] = ID_CANCEL;
        nbtn = 3;
        break;
    case MB_OKCANCEL:
        labels[0] = "OK";     ids[0] = ID_OK;
        labels[1] = "Cancel"; ids[1] = ID_CANCEL;
        nbtn = 2;
        break;
    default:
        labels[0] = "OK";     ids[0] = ID_OK;
        nbtn = 1;
        break;
    }
    for ( index = 0; index < nbtn; index++ ) {
        total += scr_hotlen( labels[index] ) + 6;
    }
    if ( total > width ) {
        width = total;
    }
    width += 6;
    if ( width > scr_cols - 4 ) {
        width = scr_cols - 4;
    }
    mem_set( &dlg, 0, sizeof( dlg ) );
    ctl_text( &ctl[0], 2, 1, width - 2, text );
    col = (width - total) / 2 + 1;
    for ( index = 0; index < nbtn; index++ ) {
        ctl_button( &ctl[1 + index], lines + 3, col, labels[index], ids[index], index == 0 );
        col += scr_hotlen( labels[index] ) + 6;
    }
    dlg.title = title;
    dlg.rows = lines + 5;
    dlg.cols = width;
    dlg.ctl = ctl;
    dlg.nctl = 1 + nbtn;
    dlg.focus = 1;
    dlg.help = help;
    return dlg_run( &dlg );
}

int msg_box2( const char *line1, const char *line2, int buttons )
{
    char text[240];

    str_cpyn( text, line1, sizeof( text ) );
    if ( line2 && *line2 ) {
        str_catn( text, "\n", sizeof( text ) );
        str_catn( text, line2, sizeof( text ) );
    }
    return msg_text( "PM-DOS Shell", text, buttons, HELP_DIALOGS );
}

int msg_box( const char *text, int buttons )
{
    return msg_box2( text, NULL, buttons );
}

void msg_error( const char *what, int rc )
{
    msg_box2( what, err_text( rc ), MB_OK );
}

/* ------------------------------------------------------------------ */
/* a box that says what is going on                                    */
/* ------------------------------------------------------------------ */

/* THE BOX FOLLOWS THE CLOCK, not the count: five times a second at
   most, however many files or directories that was.  Each box is the
   whole screen drawn again: once a file, that slowed a copy of many
   small files by a seventh in text and a quarter in graphics, and every
   sixteenth directory left a number standing still on a slow drive. */
#define BUSY_EVERY  20u                 /* hundredths of a second */

static uint32_t    busy_when;           /* when the box was drawn */
static int         busy_up;             /* 1: it is on the screen still */
static int         busy_held;           /* 1: busy_tick kept these back */
static const char *busy_line1;
static char        busy_line2[PATH_MAX + 32];

void busy_show( const char *line1, const char *line2 )
{
    int width, len, top, left;

    busy_held = 0;
    busy_up = 0;
    if ( line1 == NULL ) {
        return;                         /* the next redraw leaves it out */
    }
    busy_when = sys_hundredths();
    width = (int)str_len( line1 );
    len = line2 ? (int)str_len( line2 ) : 0;
    if ( len > width ) {
        width = len;
    }
    width += 6;
    if ( width < 40 ) {
        width = 40;
    }
    if ( width > scr_cols - 4 ) {
        width = scr_cols - 4;
    }
    top = (scr_rows - 6) / 2;
    left = (scr_cols - width) / 2;
    ui_redraw();
    dlg_frame( top, left, 6, width, "PM-DOS Shell" );
    scr_putw( top + 2, left + 3, line1, width - 6, pal.dlg );
    if ( line2 ) {
        scr_putw( top + 3, left + 3, line2, width - 6, pal.dlg );
    }
    scr_cursor( 0, 0, CUR_HIDE );
    scr_flush();
    busy_up = 1;
}

/* the screen drawn again without the box (app_draw) */
void busy_gone( void )
{
    busy_up = 0;
}

/* 1 when the box may be drawn again: a fifth of a second after the last
   one, or at once when the box is not on the screen.  Past midnight the
   difference is huge, and the box is drawn. */
int busy_due( void )
{
    return !busy_up || sys_hundredths() - busy_when >= BUSY_EVERY;
}

/* busy_show when it is due; otherwise the lines are kept for busy_poll
   or busy_flush.  "line1" is kept by its address: a constant. */
void busy_tick( const char *line1, const char *line2 )
{
    busy_line1 = line1;
    str_cpyn( busy_line2, line2, sizeof( busy_line2 ) );
    busy_held = 1;
    busy_poll();
}

/* the lines kept back, shown when they are due */
void busy_poll( void )
{
    if ( busy_held && busy_due() ) {
        busy_show( busy_line1, busy_line2 );
    }
}

/* the lines kept back, shown now if the box is still on the screen:
   the last count is the one left standing */
void busy_flush( void )
{
    if ( busy_held && busy_up ) {
        busy_show( busy_line1, busy_line2 );
    }
    busy_held = 0;
}
