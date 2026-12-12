/*
 * UI.C - PMD's menus and its ui_look, and the window a page is shown
 * in.  The menu bar, the menus, dialog boxes and message boxes are
 * CMD\LIB\UI.C's (UI.H), EDIT's machinery shared with EDIT, HELP and
 * DOSSHELL.  PMD's way: the File menu is built when it opens, with the
 * files there are to look at in its middle; and there is no help to ask
 * for.  The keys in a dialog are MSD's, measured on MS-DOS 6.22's: the
 * arrows, Home and End do nothing on a button or a check box, option
 * buttons go round their group; and a command's menu title stays lit
 * while the command runs.  A dialog's CT_CUSTOM control - the memory
 * map - draws itself.
 *
 * A PAGE'S WINDOW (text_window) is sized to the text it is given, and
 * scrolls when the text is longer or wider than the screen allows.
 */
#include "pmd.h"

/* ------------------------------------------------------------------ */
/* the menus                                                           */
/* ------------------------------------------------------------------ */

static const MITEM file_head[] = {
    { "&Find File...",    "", CMD_FIND,   "Looks for a file, and shows what is in it" },
    { "&Print Report...", "", CMD_REPORT, "Writes what PMD found to a printer or a file" }
};

static const MITEM file_tail[] = {
    { NULL,    NULL, 0,        NULL },
    { "E&xit", "F3", CMD_EXIT, "Leaves PMD" }
};

static const MITEM utility_items[] = {
    { "&Memory Block Display...", "", CMD_BLOCKS,  "Shows where each program and driver is in memory" },
    { "Memory &Browser...",       "", CMD_BROWSE,  "Looks through the ROMs for text" },
    { "&Insert Command...",       "", CMD_INSERT,  "Puts a line into CONFIG.SYS or AUTOEXEC.BAT" },
    { "&Test Printer...",         "", CMD_PRINTER, "Sends a test page to a printer" }
};

static const MITEM help_items[] = {
    { "&About...", "", CMD_ABOUT, "PMD's version" }
};

static const MENU menus[] = {
    { "&File",      file_head,     sizeof( file_head ) / sizeof( MITEM ) },
    { "&Utilities", utility_items, sizeof( utility_items ) / sizeof( MITEM ) },
    { "&Help",      help_items,    sizeof( help_items ) / sizeof( MITEM ) }
};
#define NMENUS  (int)(sizeof( menus ) / sizeof( MENU ))

/* the File menu has the files there are to look at in its middle:
   "&1 AUTOEXEC.BAT" */
static char   view_texts[MAX_VIEWS][20];
static MITEM  items_buf[16];

/* the items of menu "menu", the File menu's files to view included */
static int menu_items( int menu, const MITEM **items )
{
    int count = menus[menu].count, index;

    if ( menu != 0 ) {
        *items = menus[menu].items;
        return count;
    }
    mem_cpy( items_buf, file_head, sizeof( file_head ) );
    if ( view_count ) {
        items_buf[count].text = NULL;
        count++;
    }
    for ( index = 0; index < view_count; index++ ) {
        view_texts[index][0] = '&';
        view_texts[index][1] = (char)('1' + index);
        view_texts[index][2] = ' ';
        str_cpyn( view_texts[index] + 3, view_names[index], sizeof( view_texts[index] ) - 3 );
        items_buf[count].text = view_texts[index];
        items_buf[count].keys = "";
        items_buf[count].cmd = CMD_VIEW1 + index;
        items_buf[count].hint = "Shows what is in this file";
        count++;
    }
    mem_cpy( items_buf + count, file_tail, sizeof( file_tail ) );
    count += sizeof( file_tail ) / sizeof( MITEM );
    *items = items_buf;
    return count;
}

const UISTYLE ui_look = {
    UI_BUTTON_STILL | UI_RADIO_ROUND | UI_BAR_HOLD,
    menus, NMENUS, 0,
    "Enter=Execute   Esc=Cancel   Tab=Next Field   Arrow=Next Item",
    { &pal.menu, &pal.menu_hot, &pal.menu_sel, &pal.menu_sel_hot, &pal.menu_off,
      &pal.dlg, &pal.dlg_hot, &pal.field, &pal.field_sel, &pal.button, &pal.button_focus,
      &pal.menu_sel, &pal.shadow },
    NULL,                               /* bar */
    menu_items
};

/* ------------------------------------------------------------------ */
/* message boxes                                                       */
/* ------------------------------------------------------------------ */

int msg_box2( const char *line1, const char *line2, int buttons )
{
    return ui_msg( line1, line2, buttons, 0, NULL );
}

int msg_box( const char *text, int buttons )
{
    return msg_box2( text, NULL, buttons );
}

/* ------------------------------------------------------------------ */
/* a window of text                                                    */
/*                                                                     */
/* As wide and as tall as what it is given, up to what the screen has  */
/* room for; past that it scrolls, with arrows on its right edge when  */
/* there is more above or below and the arrow keys for more to either  */
/* side.  Enter, Esc or the OK button closes it.                       */
/* ------------------------------------------------------------------ */

void text_window( const char *title, const TEXT *text, const TEXTMARK *mark )
{
    int wide = tx_width( text ), title_len = (int)str_len( title );
    int cols, rows, top, left, bottom, right, first = 0, shift = 0, key, row, len, armed = 0;
    int button_row, button_col, index, max_first, max_shift;
    const char *line;

    cols = wide < title_len + 2 ? title_len + 2 : wide;
    if ( cols < 24 ) {
        cols = 24;
    }
    if ( cols > scr_cols - 6 ) {
        cols = scr_cols - 6;
    }
    rows = text->count ? text->count : 1;
    if ( rows > scr_rows - 7 ) {
        rows = scr_rows - 7;
    }
    top = 1 + (scr_rows - 2 - (rows + 4)) / 2;
    left = (scr_cols - (cols + 4)) / 2;
    bottom = top + rows + 3;
    right = left + cols + 3;
    button_row = bottom - 1;
    button_col = left + (cols + 4 - 6) / 2;
    max_first = text->count > rows ? text->count - rows : 0;
    max_shift = wide > cols ? wide - cols : 0;

    app_status( max_first || max_shift ? "Arrows, PgUp and PgDn scroll   Enter=OK"
                : "Enter=OK" );
    for ( ;; ) {
        ui_redraw();
        scr_box( top, left, bottom, right, pal.dlg );
        scr_shadow( top, left, bottom, right, pal.shadow );
        scr_ch( top, left + (cols + 4 - title_len - 2) / 2, ' ', pal.dlg );
        scr_put( top, left + (cols + 4 - title_len - 2) / 2 + 1, title, pal.dlg );
        scr_ch( top, left + (cols + 4 - title_len - 2) / 2 + 1 + title_len, ' ', pal.dlg );
        for ( row = 0; row < rows; row++ ) {
            index = first + row;
            if ( index >= text->count ) {
                break;
            }
            line = text->line[index];
            len = (int)str_len( line ) - shift;
            if ( len > cols ) {
                len = cols;
            }
            if ( len > 0 ) {
                scr_putn( top + 1 + row, left + 2, line + shift, len, pal.dlg );
            }
            if ( mark && index >= mark->first && index < mark->first + mark->lines ) {
                /* the marked columns, as far as they are on the screen */
                int from = mark->col - shift, to = from + mark->width;

                if ( from < 0 ) {
                    from = 0;
                }
                if ( to > cols ) {
                    to = cols;
                }
                if ( to > from ) {
                    scr_recolor( top + 1 + row, left + 2 + from, to - from, mark->attr );
                }
            }
        }
        if ( max_first ) {
            scr_ch( top + 1, right, first > 0 ? 0x18 : 0xB3, pal.dlg );
            scr_ch( top + rows, right, first < max_first ? 0x19 : 0xB3, pal.dlg );
        }
        scr_put( button_row, button_col, "<  OK  >", armed ? pal.push_focus : pal.button_focus );
        scr_cursor( button_row, button_col + 3, CUR_LINE );
        scr_flush();

        key = key_get();
        if ( key_service( key ) ) {
            continue;
        }
        if ( key == K_MOUSE ) {
            if ( mouse.kind == ME_UP ) {
                if ( armed && mouse.row == button_row && mouse.col >= button_col
                     && mouse.col < button_col + 8 ) {
                    break;
                }
                armed = 0;
                continue;
            }
            if ( mouse.kind == ME_DRAG ) {
                continue;
            }
            if ( mouse.row == button_row && mouse.col >= button_col && mouse.col < button_col + 8 ) {
                armed = 1;
            } else if ( max_first && mouse.col == right && mouse.row == top + 1 && first > 0 ) {
                first--;
            } else if ( max_first && mouse.col == right && mouse.row == top + rows
                        && first < max_first ) {
                first++;
            }
            continue;
        }
        switch ( key ) {
        case K_UP:    first--;              break;
        case K_DOWN:  first++;              break;
        case K_PGUP:  first -= rows - 1;    break;
        case K_PGDN:  first += rows - 1;    break;
        case K_HOME:
        case K_CHOME: first = 0; shift = 0; break;
        case K_END:
        case K_CEND:  first = max_first;    break;
        case K_LEFT:  shift -= 8;           break;
        case K_RIGHT: shift += 8;           break;
        }
        if ( first > max_first ) {
            first = max_first;
        }
        if ( first < 0 ) {
            first = 0;
        }
        if ( shift > max_shift ) {
            shift = max_shift;
        }
        if ( shift < 0 ) {
            shift = 0;
        }
        if ( key == K_ENTER || key == K_ESC || key == ' ' ) {
            break;
        }
    }
    app_status( NULL );
}
