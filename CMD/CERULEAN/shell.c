/*
 * SHELL.C - everything round the page: the title, the menus, the
 * toolbar, the address line, the tab strip and the status bar, and the
 * commands they give (CER.H).
 *
 * THE TOOLBAR is a pane (DISP.H): flat buttons, a picture over a word,
 * which stand out when the pointer is on them and sink while they are
 * held.  At its right end is a ring with a gap in it that turns while
 * any tab is loading.
 *
 * THE ADDRESS LINE is a field of cells.  When the keys are in it
 * (Alt+D, F6, or a click) the whole address is offered, and the first
 * character typed replaces it; Enter goes there, Esc puts back the
 * address of the page shown.
 *
 * THE TABS are a pane, a row of cells high: each its page's title and
 * a box with a cross in it that closes the tab, and a + after the last
 * that opens another.  The box is drawn, not a letter of the font: an
 * "x" in a cell was not seen for a button.
 */
#include "cer.h"

#define TOOL_ROWS       3
#define BTN_H           44
#define ADDR_COL        10              /* where the address field starts */
#define TAB_WIDEST      24
#define RING            32              /* the moving picture, in pixels */
#define TICK            12              /* hundredths between two of its steps */

PLAN plan;

/* ------------------------------------------------------------------ */
/* the toolbar's pictures (DISP.H's gfx_icon)                          */
/* ------------------------------------------------------------------ */
static const char *const icon_back[16] = {
    "................", "................", ".......b........", "......bb........",
    ".....bBb........", "....bBBbbbbbbb..", "...bBBBBBBBBBb..", "..bBBBBBBBBBBb..",
    "...bBBBBBBBBBb..", "....bBBbbbbbbb..", ".....bBb........", "......bb........",
    ".......b........", "................", "................", "................" };
static const char *const icon_stop[16] = {
    "................", ".....rrrrrr.....", "...rrRRRRRRrr...", "..rRRRRRRRRRRr..",
    "..rRRWRRRRWRRr..", ".rRRWWWRRWWWRRr.", ".rRRRWWWWWWRRRr.", ".rRRRRWWWWRRRRr.",
    ".rRRRRWWWWRRRRr.", ".rRRRWWWWWWRRRr.", ".rRRWWWRRWWWRRr.", "..rRRWRRRRWRRr..",
    "..rRRRRRRRRRRr..", "...rrRRRRRRrr...", ".....rrrrrr.....", "................" };
static const char *const icon_refresh[16] = {
    "................", "......gggg..g...", "....ggGGGGgGg...", "...gGGgggGGGg...",
    "..gGGg...gGGg...", "..gGg...gGGGg...", ".gGGg...ggggg...", ".gGg............",
    ".gGg............", ".gGGg.......g...", "..gGg......gGg..", "..gGGg....gGGg..",
    "...gGGggggGGg...", "....ggGGGGgg....", "......gggg......", "................" };
static const char *const icon_home[16] = {
    "................", ".......kk.......", "......krrk..kk..", ".....krRRrk.kk..",
    "....krRRRRrkkk..", "...krRRRRRRrkk..", "..krRRRRRRRRrk..", ".kkkWWWWWWWWkkk.",
    "...kWWWWWWWWk...", "...kWnnWWBBWk...", "...kWnnWWBBWk...", "...kWnnWWWWWk...",
    "...kWnnWWWWWk...", "...kkkkkkkkkk...", "................", "................" };
static const char *const icon_newtab[16] = {
    "................", "..kkkkkkkk......", "..kWWWWWWkk.....", "..kWWWWWWkWk....",
    "..kWWWWWWkkkk...", "..kWWWWWWWWWk...", "..kWWWWWWWWWk...", "..kWWWWWWWWWk...",
    "..kWWWWWWWWWk...", "..kWWWWWWWgggg..", "..kWWWWWWWgGGg..", "..kWWWWWgggGGggg",
    "..kWWWWWgGGGGGGg", "..kkkkkkgggGGggg", "..........gGGg..", "..........gggg.." };
static const char *const icon_fav[16] = {
    "................", ".......kk.......", "......kyyk......", "......kyyk......",
    ".....kyyyyk.....", ".kkkkkyyyykkkkk.", ".kyyyyyyyyyyyyk.", "..kyyyyyyyyyyk..",
    "...kyyyyyyyyk...", "....kyyyyyyk....", "....kyyyyyyk....", "...kyyyykyyyk...",
    "...kyyykkkyyk...", "..kyykk...kkyyk.", "..kkk.......kkk.", "................" };
static const char *const icon_full[16] = {
    "................", ".kkkkkkkkkkkkkk.", ".kwwwwwwwwwwwwk.", ".kwBBBBBBBBBBwk.",
    ".kwBBBBBBBBBBwk.", ".kwBBBBBBBBBBwk.", ".kwBBBBBBBBBBwk.", ".kwBBBBBBBBBBwk.",
    ".kwBBBBBBBBBBwk.", ".kwwwwwwwwwwwwk.", ".kkkkkkkkkkkkkk.", "......kkkk......",
    "......kkkk......", "....kkkkkkkk....", "................", "................" };

static char        fwd_text[16][17];    /* Back's picture the other way round: shell_init */
static const char *icon_fwd[16];

typedef struct {
    const char *const *rows;
    const char        *label;
    int                cmd;
    int                gap;             /* a space before it */
} TOOLBTN;

static const TOOLBTN buttons[] = {
    { icon_back, "Back", CMD_BACK, 0 },
    { icon_fwd, "Forward", CMD_FORWARD, 0 },
    { icon_stop, "Stop", CMD_STOP, 0 },
    { icon_refresh, "Refresh", CMD_REFRESH, 0 },
    { icon_home, "Home", CMD_HOME, 0 },
    { icon_newtab, "New Tab", CMD_NEWTAB, 1 },
    { icon_fav, "Favorites", CMD_FAVMENU, 0 },
    { icon_full, "Full Screen", CMD_FULLSCREEN, 0 }
};
#define NBUTTONS        ((int)(sizeof( buttons ) / sizeof( buttons[0] )))

static int tool_x, tool_y, tool_w, tool_h;
static int held = -1, hot = -1;         /* the button held down, the one under the pointer */
static int phase;                       /* where the ring's gap is */
static uint32_t phase_at;
/* What the toolbar showed when it was last compared, and what it is
   painted from.  A pane is painted later in the turn than it is
   compared, and a page can start or finish in between: painted from
   the tabs as they are by then, a picture could be left that the next
   comparison takes for up to date. */
typedef struct {
    int held, hot, phase, back, forward, stop, page, newtab;
} TOOLBAR;

static TOOLBAR tool_seen;

static const char *hint;                /* app_status's */
static int menu_row_set = -1;

/* the address line */
static char addr[ADDR_MAX];
static int  addr_len, addr_caret, addr_left;
static int  addr_on;                    /* the keys are in it */
static int  addr_fresh;                 /* ...and what is there is offered: typing replaces it */

/* ------------------------------------------------------------------ */
/* menus                                                               */
/* ------------------------------------------------------------------ */
static const MENUITEM file_items[] = {
    { "&New Tab", "Ctrl+T", CMD_NEWTAB, "Opens a new tab" },
    { "&Open...", "Ctrl+O", CMD_OPEN, "Opens an address or a file in this tab" },
    { "Save &As...", "Ctrl+S", CMD_SAVEAS, "Saves this page in a file" },
    { NULL, NULL, 0, NULL },
    { "&Close Tab", "Ctrl+W", CMD_CLOSETAB, "Closes this tab" },
    { NULL, NULL, 0, NULL },
    { "E&xit", "Alt+F4", CMD_EXIT, "Leaves Cerulean" }
};
static const MENUITEM view_items[] = {
    { "&Toolbar", "", CMD_TOOLBAR, "Shows or hides the toolbar" },
    { "Status &Bar", "", CMD_STATUSBAR, "Shows or hides the status bar" },
    { NULL, NULL, 0, NULL },
    { "&Stop", "Esc", CMD_STOP, "Stops the page that is loading" },
    { "&Refresh", "F5", CMD_REFRESH, "Fetches this page again" },
    { NULL, NULL, 0, NULL },
    { "&Full Screen", "F11", CMD_FULLSCREEN, "Gives the whole screen to the page" },
    { "S&creen...", "", CMD_SCREEN, "Changes the size of the screen" },
    { NULL, NULL, 0, NULL },
    { "&Options...", "", CMD_OPTIONS, "Sets the home page and the cache" }
};
static MENUITEM go_items[4 + HIST_MENU] = {
    { "&Back", "Alt+Left", CMD_BACK, "Goes to the page before this one" },
    { "&Forward", "Alt+Right", CMD_FORWARD, "Goes to the page after this one" },
    { "&Home Page", "Alt+Home", CMD_HOME, "Goes to the home page" },
    { NULL, NULL, 0, NULL }
};
static MENUITEM fav_items[3 + FAVS_MENU] = {
    { "&Add to Favorites...", "Ctrl+D", CMD_ADDFAV, "Adds this page to the favorites" },
    { "&Organize Favorites...", "", CMD_ORGFAV, "Opens or deletes favorites" },
    { NULL, NULL, 0, NULL }
};
static const MENUITEM help_items[] = {
    { "&About Cerulean", "", CMD_ABOUT, "Says what this program is" }
};
static MENU menus[] = {
    { "&File", file_items, 7 },
    { "&View", view_items, 10 },
    { "&Go", go_items, 3 },
    { "F&avorites", fav_items, 2 },
    { "&Help", help_items, 1 }
};

static char go_text[HIST_MENU][48];
static int  go_at[HIST_MENU];           /* which of the tab's pages each line is */
static char fav_text[FAVS_MENU][48];

/* a title as a menu's line: cut, and with no '&', which a menu would
   take for an access key */
static void menu_line( char *out, unsigned int max, const char *utf8 )
{
    char *ch;

    to_screen( utf8, out, max );
    for ( ch = out; *ch != 0; ch++ ) {
        if ( *ch == '&' ) {
            *ch = '+';
        }
    }
}

void shell_menus( void )
{
    const TAB *tab = TAB_NOW;
    int        first, count = 0, index;

    first = tab->hist_at - HIST_MENU / 2;
    if ( first > tab->hist_count - HIST_MENU ) {
        first = tab->hist_count - HIST_MENU;
    }
    if ( first < 0 ) {
        first = 0;
    }
    for ( index = first; index < tab->hist_count && count < HIST_MENU; index++ ) {
        const HISTENT *entry = &tab->hist[index];
        MENUITEM      *item = &go_items[4 + count];

        go_text[count][0] = '&';
        go_text[count][1] = (char)('1' + count);
        go_text[count][2] = ' ';
        menu_line( go_text[count] + 3, sizeof( go_text[0] ) - 3, entry->title != NULL ? entry->title : entry->url );
        item->text = go_text[count];
        item->keys = "";
        item->cmd = CMD_HIST_FIRST + count;
        item->hint = "Goes to this page";
        go_at[count] = index;
        count++;
    }
    menus[2].count = count > 0 ? 4 + count : 3;

    count = nfavs < FAVS_MENU ? nfavs : FAVS_MENU;
    for ( index = 0; index < count; index++ ) {
        MENUITEM *item = &fav_items[3 + index];

        menu_line( fav_text[index], sizeof( fav_text[0] ), favs[index].title );
        item->text = fav_text[index];
        item->keys = "";
        item->cmd = CMD_FAV_FIRST + index;
        item->hint = "Goes to this page";
    }
    menus[3].count = count > 0 ? 3 + count : 2;
    menu_set( menus, 5, plan.menu_row );
    menu_row_set = plan.menu_row;
}

int app_can( int cmd )
{
    const TAB *tab = TAB_NOW;

    switch ( cmd ) {
    case CMD_BACK:      return tab_can_back( tab );
    case CMD_FORWARD:   return tab_can_forward( tab );
    case CMD_STOP:      return tab_busy( tab );
    case CMD_REFRESH:
    case CMD_SAVEAS:
    case CMD_ADDFAV:    return tab->page != NULL && tab_address( tab )[0] != 0;
    case CMD_NEWTAB:    return ntabs < TABS_MOST;
    }
    return 1;
}

int app_checked( int cmd )
{
    switch ( cmd ) {
    case CMD_TOOLBAR:       return set.show_toolbar;
    case CMD_STATUSBAR:     return set.show_status;
    case CMD_FULLSCREEN:    return full_screen;
    }
    if ( cmd >= CMD_HIST_FIRST && cmd < CMD_HIST_FIRST + HIST_MENU ) {
        return go_at[cmd - CMD_HIST_FIRST] == TAB_NOW->hist_at;
    }
    return 0;
}

void app_status( const char *text )
{
    hint = text;
}

/* ------------------------------------------------------------------ */
/* the address line                                                    */
/* ------------------------------------------------------------------ */
void address_show( void )
{
    to_screen( tab_address( TAB_NOW ), addr, sizeof( addr ) );
    addr_len = (int)str_len( addr );
    addr_caret = addr_left = 0;
    addr_on = 0;
    addr_fresh = 0;
}

/* The tab in front has gone somewhere, or what it shows has changed.
   An address half typed stays as it is and the keys stay in the line:
   a page that arrives while the user types takes nothing away. */
void address_refresh( void )
{
    int typing = addr_on;

    if ( typing && !addr_fresh ) {
        return;
    }
    address_show();
    if ( typing ) {
        address_focus();
    }
}

void address_focus( void )
{
    if ( full_screen ) {
        return;
    }
    page_unfocus();
    addr_on = 1;
    addr_fresh = 1;
    addr_caret = addr_len;
}

int address_focused( void )
{
    return addr_on;
}

static void address_draw( void )
{
    int row = plan.addr_row, width = scr_cols - ADDR_COL - 2;

    scr_fill( row, 0, scr_cols, ' ', pal.menu );
    scr_hot( row, 1, "A&ddress", pal.menu, pal.menu_hot );
    if ( width < 4 ) {
        return;
    }
    if ( !addr_on ) {
        addr_left = 0;
    } else if ( addr_caret < addr_left ) {
        addr_left = addr_caret;
    } else if ( addr_caret >= addr_left + width ) {
        addr_left = addr_caret - width + 1;
    }
    scr_putw( row, ADDR_COL, addr + addr_left, width, pal.field );
    if ( addr_on && addr_fresh && addr_len > addr_left ) {
        /* what typing would replace */
        scr_putn( row, ADDR_COL, addr + addr_left, MIN( addr_len - addr_left, width ), pal.field_sel );
    }
    scr_flag( row, ADDR_COL, width, CELLF_TOP | CELLF_BOTTOM | CELLF_SINK );
    scr_flag( row, ADDR_COL, 1, CELLF_LEFT );
    scr_flag( row, ADDR_COL + width - 1, 1, CELLF_RIGHT );
    if ( addr_on ) {
        scr_cursor( row, ADDR_COL + addr_caret - addr_left, CUR_LINE );
    }
}

static void address_insert( int ch )
{
    int index;

    if ( addr_fresh ) {
        addr_len = addr_caret = 0;
        addr[0] = 0;
        addr_fresh = 0;
    }
    if ( addr_len + 1 >= ADDR_MAX ) {
        return;
    }
    for ( index = addr_len; index >= addr_caret; index-- ) {
        addr[index + 1] = addr[index];  /* the NUL goes along */
    }
    addr[addr_caret++] = (char)ch;
    addr_len++;
}

static void address_delete( int at )
{
    if ( at < 0 || at >= addr_len ) {
        return;
    }
    for ( ; at < addr_len; at++ ) {
        addr[at] = addr[at + 1];        /* the NUL goes along */
    }
    addr_len--;
}

int shell_key( int key )
{
    if ( !addr_on ) {
        return 0;
    }
    if ( key >= 0x20 && key <= 0xFF ) {
        address_insert( key );
        return 1;
    }
    switch ( key ) {
    case K_ENTER:
        addr_on = 0;
        addr_fresh = 0;
        tab_typed( TAB_NOW, addr );
        return 1;
    case K_ESC:
        address_show();
        return 1;
    case K_TAB:
        addr_on = 0;
        addr_fresh = 0;
        return 1;
    case K_BS:
        if ( addr_fresh ) {
            addr_len = addr_caret = 0;
            addr[0] = 0;
        } else if ( addr_caret > 0 ) {
            address_delete( --addr_caret );
        }
        break;
    case K_DEL:
        if ( addr_fresh ) {
            addr_len = addr_caret = 0;
            addr[0] = 0;
        } else {
            address_delete( addr_caret );
        }
        break;
    case K_LEFT:    addr_caret = addr_caret > 0 ? addr_caret - 1 : 0; break;
    case K_RIGHT:   addr_caret = addr_caret < addr_len ? addr_caret + 1 : addr_len; break;
    case K_HOME:    addr_caret = 0; break;
    case K_END:     addr_caret = addr_len; break;
    default:
        return 0;                       /* a command's key, or one the page scrolls by */
    }
    addr_fresh = 0;
    return 1;
}

/* ------------------------------------------------------------------ */
/* the toolbar                                                         */
/* ------------------------------------------------------------------ */
static int button_w( int index )
{
    int width = (int)str_len( buttons[index].label ) * CELL_W + 12;

    return width < 44 ? 44 : width;
}

static int button_x( int index )
{
    int x = tool_x + 4, scan;

    for ( scan = 0; scan < index; scan++ ) {
        x += button_w( scan ) + 2;
    }
    for ( scan = 0; scan <= index; scan++ ) {
        if ( buttons[scan].gap ) {
            x += 10;
        }
    }
    return x;
}

/* the buttons that fit before the ring */
static int button_fits( int index )
{
    return button_x( index ) + button_w( index ) <= tool_x + tool_w - RING - 16;
}

static int button_at( int x, int y )
{
    int index, left, top = tool_y + (tool_h - BTN_H) / 2;

    if ( y < top || y >= top + BTN_H ) {
        return -1;
    }
    for ( index = 0; index < NBUTTONS; index++ ) {
        left = button_x( index );
        if ( x >= left && x < left + button_w( index ) && button_fits( index ) ) {
            return index;
        }
    }
    return -1;
}

/* which eighth of the circle a point is in, from its center: 0 is to
   the right, and they go round the way a clock's hands do */
static int eighth( int dx, int dy )
{
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;

    if ( ay * 12 <= ax * 5 ) {
        return dx >= 0 ? 0 : 4;
    }
    if ( ax * 12 <= ay * 5 ) {
        return dy >= 0 ? 2 : 6;
    }
    return dx >= 0 ? (dy >= 0 ? 1 : 7) : (dy >= 0 ? 3 : 5);
}

/* the ring: white on cerulean, with a gap where "gap" says */
static void ring_paint( int x, int y, int gap )
{
    static uint8_t pixels[RING * RING];
    int            blue = gfx_rgb( 0x007BA7UL ), white = gfx_rgb( 0xFFFFFFUL ), row, col;

    for ( row = 0; row < RING; row++ ) {
        for ( col = 0; col < RING; col++ ) {
            /* twice the distance from the middle, so that the middle
               is between four pixels */
            int dx = 2 * col - (RING - 1), dy = 2 * row - (RING - 1), far2 = dx * dx + dy * dy;

            pixels[row * RING + col] =
                (uint8_t)(far2 >= 18 * 18 && far2 <= 26 * 26 && eighth( dx, dy ) != (gap & 7) ? white : blue);
        }
    }
    gfx_frame( x - 2, y - 2, RING + 4, RING + 4, FR_SUNKEN );
    gfx_blit( x, y, RING, RING, pixels, RING );
}

/* whether a button was one that can be pressed, at the last comparison */
static int tool_shows( int cmd )
{
    switch ( cmd ) {
    case CMD_BACK:      return tool_seen.back;
    case CMD_FORWARD:   return tool_seen.forward;
    case CMD_STOP:      return tool_seen.stop;
    case CMD_REFRESH:   return tool_seen.page;
    case CMD_NEWTAB:    return tool_seen.newtab;
    }
    return 1;
}

static void tool_paint( int pane, int x0, int y0, int x1, int y1 )
{
    int index, x, y, width, down, len, can;

    (void)pane;
    gfx_rect( x0, y0, x1 - x0 + 1, y1 - y0 + 1, pal.px_face );
    gfx_hline( tool_x, tool_y, tool_w, pal.px_light );
    gfx_hline( tool_x, tool_y + tool_h - 1, tool_w, pal.px_shade );
    y = tool_y + (tool_h - BTN_H) / 2;
    for ( index = 0; index < NBUTTONS; index++ ) {
        if ( !button_fits( index ) ) {
            break;
        }
        x = button_x( index );
        width = button_w( index );
        down = index == tool_seen.held;
        can = tool_shows( buttons[index].cmd );
        if ( down ) {
            gfx_frame( x, y, width, BTN_H, FR_SUNKEN );
        } else if ( index == tool_seen.hot && can ) {
            gfx_frame( x, y, width, BTN_H, FR_RAISED );
        }
        len = (int)str_len( buttons[index].label );
        gfx_icon( x + (width - 16) / 2 + down, y + 5 + down, buttons[index].rows, pal.px_ink, !can );
        gfx_text( x + (width - len * CELL_W) / 2 + down, y + 24 + down, buttons[index].label, len,
                  can ? pal.px_ink : pal.px_shade, -1 );
    }
    ring_paint( tool_x + tool_w - RING - 8, tool_y + (tool_h - RING) / 2, tool_seen.phase );
}

static void tool_draw( void )
{
    static int defined;
    const TAB *tab = TAB_NOW;
    TOOLBAR    now;

    if ( !defined ) {
        pane_define( PANE_TOOLBAR, tool_paint );
        defined = 1;
    }
    if ( !pane_place( PANE_TOOLBAR, plan.tool_row, 0, plan.tool_rows, scr_cols ) ) {
        return;
    }
    pane_rect( PANE_TOOLBAR, &tool_x, &tool_y, &tool_w, &tool_h );
    /* painted again only when something on it would look different */
    now.held = held;
    now.hot = hot;
    now.phase = phase;
    now.back = tab_can_back( tab ) != 0;
    now.forward = tab_can_forward( tab ) != 0;
    now.stop = tab_busy( tab ) != 0;
    now.page = app_can( CMD_REFRESH ) != 0;
    now.newtab = app_can( CMD_NEWTAB ) != 0;
    if ( mem_cmp( &now, &tool_seen, sizeof( now ) ) != 0 ) {
        mem_cpy( &tool_seen, &now, sizeof( tool_seen ) );
        pane_damage_all( PANE_TOOLBAR );
    }
}

/* a button pressed: it stays down while the pointer is on it, and is
   the command when the mouse lets go there */
static int tool_press( void )
{
    int index = button_at( mouse.x, mouse.y ), key;

    if ( index < 0 || !app_can( buttons[index].cmd ) ) {
        return 0;
    }
    for ( ;; ) {
        held = button_at( mouse.x, mouse.y ) == index ? index : -1;
        ui_redraw();
        scr_flush();
        if ( key_testing() ) {
            break;                      /* a press in a key file is a whole click */
        }
        key = key_get();
        if ( key_service( key ) ) {
            continue;
        }
        if ( key != K_MOUSE || mouse.kind == ME_UP ) {
            break;
        }
    }
    key = held;
    held = -1;
    return key == index || key_testing() ? buttons[index].cmd : 0;
}

void shell_tick( void )
{
    if ( !tabs_busy() ) {
        phase = 0;
    } else if ( net_since( phase_at ) >= TICK ) {
        phase = (phase + 1) & 7;
        phase_at = net_clock();
    }
}

/* ------------------------------------------------------------------ */
/* the tab strip                                                       */
/* ------------------------------------------------------------------ */
static int tab_width( void )
{
    int width = (scr_cols - 4) / (ntabs > 0 ? ntabs : 1);

    return width > TAB_WIDEST ? TAB_WIDEST : width < 6 ? 6 : width;
}

/* the cross in a tab's close box: gfx_icon's sixteen rows */
static const char *const icon_close[16] = {
    "................", "................", "................", "................",
    "................", "....##....##....", ".....##..##.....", "......####......",
    ".......##.......", "......####......", ".....##..##.....", "....##....##....",
    "................", "................", "................", "................" };

/* what the strip showed when it was last compared, and what it is
   painted from (as the toolbar: tool_seen) */
typedef struct {
    int     count, front, width, phase;
    uint8_t busy[TABS_MOST];
    char    title[TABS_MOST][TAB_WIDEST + 1];
} TABSTRIP;

static TABSTRIP strip_seen;
static int      strip_x, strip_y, strip_w, strip_h;

/* the strip as it is now: the tabs, their titles, and which are busy */
static void strip_now( TABSTRIP *now )
{
    int index;

    mem_set( now, 0, sizeof( *now ) );
    now->count = ntabs;
    now->front = cur_tab;
    now->width = tab_width();
    for ( index = 0; index < ntabs; index++ ) {
        tab_title( &tabs[index], now->title[index], sizeof( now->title[index] ) );
        now->busy[index] = (uint8_t)(tab_busy( &tabs[index] ) != 0);
        if ( now->busy[index] ) {
            now->phase = phase & 3;     /* the mark that turns shows only on a busy tab */
        }
    }
}

static void tabs_paint( int pane, int x0, int y0, int x1, int y1 )
{
    static const char    spin[] = "|/-\\";
    const TABSTRIP *now = &strip_seen;
    int             index, x, width, len, room, box;

    (void)pane;
    width = now->width * CELL_W;
    gfx_rect( x0, y0, x1 - x0 + 1, y1 - y0 + 1, 8 );
    for ( index = 0; index < now->count; index++ ) {
        x = strip_x + index * width;
        if ( index == now->front ) {
            gfx_rect( x, strip_y, width, strip_h, 15 );
            gfx_hline( x, strip_y, width, 0 );
            gfx_vline( x, strip_y, strip_h, 0 );
            gfx_vline( x + width - 1, strip_y, strip_h, 0 );
        } else {
            gfx_rect( x, strip_y, width, strip_h, pal.px_face );
            gfx_hline( x, strip_y, width, pal.px_light );
            gfx_vline( x, strip_y, strip_h, pal.px_light );
            gfx_vline( x + width - 1, strip_y, strip_h, pal.px_shade );
        }
        if ( now->busy[index] ) {
            gfx_text( x, strip_y, &spin[now->phase], 1, pal.px_ink, -1 );
        }
        len = (int)str_len( now->title[index] );
        room = now->width - 3;
        gfx_text( x + CELL_W, strip_y, now->title[index], len > room ? room : len, pal.px_ink, -1 );
        /* the close box, in the tab's last two cells */
        box = x + width - 2 * CELL_W;
        gfx_rect( box, strip_y + 2, 14, 13, pal.px_face );
        gfx_frame( box, strip_y + 2, 14, 13, FR_RAISED );
        gfx_icon( box - 1, strip_y, icon_close, pal.px_ink, 0 );
    }
    if ( now->count < TABS_MOST ) {
        x = strip_x + now->count * width;
        gfx_rect( x, strip_y, 3 * CELL_W, strip_h, pal.px_face );
        gfx_hline( x, strip_y, 3 * CELL_W, pal.px_light );
        gfx_vline( x, strip_y, strip_h, pal.px_light );
        gfx_vline( x + 3 * CELL_W - 1, strip_y, strip_h, pal.px_shade );
        gfx_text( x + CELL_W, strip_y, "+", 1, pal.px_ink, -1 );
    }
}

/* the strip in cells, where there are no panes: a text screen */
static void tabs_cells( void )
{
    static const char spin[] = "|/-\\";
    int     row = plan.tabs_row, width = tab_width(), index, col;
    uint8_t strip = ATTR( 15, 8 ), front = ATTR( 0, 15 );
    char    title[TAB_WIDEST + 1];

    scr_fill( row, 0, scr_cols, ' ', strip );
    for ( index = 0; index < ntabs; index++ ) {
        uint8_t  attr = index == cur_tab ? front : pal.menu;
        uint32_t edge = index == cur_tab ? CELLF_FRAME : CELLF_RAISE;

        col = index * width;
        tab_title( &tabs[index], title, sizeof( title ) );
        scr_ch( row, col, tab_busy( &tabs[index] ) ? spin[phase & 3] : ' ', attr );
        scr_putw( row, col + 1, title, width - 3, attr );
        scr_ch( row, col + width - 2, 'x', attr );
        scr_ch( row, col + width - 1, ' ', attr );
        scr_flag( row, col, width, CELLF_TOP | edge );
        scr_flag( row, col, 1, CELLF_LEFT );
        scr_flag( row, col + width - 1, 1, CELLF_RIGHT );
    }
    if ( ntabs < TABS_MOST ) {
        col = ntabs * width;
        scr_put( row, col, " + ", pal.menu );
        scr_flag( row, col, 3, CELLF_TOP | CELLF_RAISE );
        scr_flag( row, col, 1, CELLF_LEFT );
        scr_flag( row, col + 2, 1, CELLF_RIGHT );
    }
}

static void tabs_draw( void )
{
    static int defined;
    TABSTRIP   now;

    if ( !defined ) {
        pane_define( PANE_TABS, tabs_paint );
        defined = 1;
    }
    if ( !pane_place( PANE_TABS, plan.tabs_row, 0, 1, scr_cols ) ) {
        tabs_cells();
        return;
    }
    pane_rect( PANE_TABS, &strip_x, &strip_y, &strip_w, &strip_h );
    /* painted again only when the strip would look different */
    strip_now( &now );
    if ( mem_cmp( &now, &strip_seen, sizeof( now ) ) != 0 ) {
        mem_cpy( &strip_seen, &now, sizeof( strip_seen ) );
        pane_damage_all( PANE_TABS );
    }
}

static int tabs_mouse( void )
{
    int width = tab_width(), index = mouse.col / width;

    if ( mouse.kind == ME_MIDDLE ) {
        /* the middle button on a tab shuts it, wherever on the tab */
        if ( index < ntabs ) {
            tab_close( index );
        }
        return 0;
    }
    if ( mouse.kind != ME_DOWN && mouse.kind != ME_DOUBLE ) {
        return 0;
    }
    if ( index < ntabs ) {
        if ( mouse.col >= index * width + width - 2 ) {
            tab_close( index );         /* the close box */
        } else {
            tab_show( index );
        }
    } else if ( ntabs < TABS_MOST && mouse.col < ntabs * width + 3 ) {
        return CMD_NEWTAB;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* the title and the status bar                                        */
/* ------------------------------------------------------------------ */
static void title_draw( void )
{
    char title[100], text[120];
    int  len;

    scr_fill( plan.title_row, 0, scr_cols, ' ', pal.title );
    tab_title( TAB_NOW, title, sizeof( title ) );
    sfmt( text, sizeof( text ), "%s - Cerulean", title );
    len = (int)str_len( text );
    if ( len > scr_cols - 2 ) {
        len = scr_cols - 2;
    }
    scr_putn( plan.title_row, (scr_cols - len) / 2, text, len, pal.title );
}

static void status_draw( void )
{
    const TAB  *tab = TAB_NOW;
    const char *url = tab->page != NULL ? tab->page->url : NULL;
    const char *text = hint != NULL ? hint : page_hover();
    const char *mark;
    char        doing[160];
    int         row = plan.status_row, secure;

    scr_fill( row, 0, scr_cols, ' ', pal.status );
    secure = url != NULL && url_scheme( url ) == US_HTTPS && !tab->page->failed;
    if ( text == NULL ) {
        doing[0] = 0;
        if ( tab->next != NULL ) {
            page_status( tab->next, doing, sizeof( doing ) );
        } else if ( tab->page != NULL ) {
            page_status( tab->page, doing, sizeof( doing ) );
        }
        text = doing;
    }
    /* "Secure" is a promise about who answered, which takes a list of
       whom to trust; without one the page came privately from a site
       nobody vouched for */
    mark = !secure ? NULL : net_checks() ? "Secure" : "Not checked";
    scr_putw( row, 1, text, scr_cols - (mark != NULL ? (int)str_len( mark ) + 5 : 2), pal.status );
    if ( mark != NULL ) {
        scr_put( row, scr_cols - 2 - (int)str_len( mark ), mark, pal.status_hot );
    }
}

/* ------------------------------------------------------------------ */
/* the whole of it                                                     */
/* ------------------------------------------------------------------ */
void shell_init( void )
{
    int row, col;

    for ( row = 0; row < 16; row++ ) {
        for ( col = 0; col < 16; col++ ) {
            fwd_text[row][col] = icon_back[row][15 - col];
        }
        fwd_text[row][16] = 0;
        icon_fwd[row] = fwd_text[row];
    }
    mem_set( &tool_seen, 0xFF, sizeof( tool_seen ) );
    phase_at = net_clock();
    address_show();
}

void shell_layout( void )
{
    int row = 0;

    if ( full_screen ) {
        plan.title_row = plan.menu_row = plan.addr_row = plan.status_row = -1;
        plan.tool_row = 0;
        plan.tool_rows = 0;
    } else {
        plan.title_row = row++;
        plan.menu_row = row++;
        plan.tool_row = row;
        plan.tool_rows = set.show_toolbar ? TOOL_ROWS : 0;
        row += plan.tool_rows;
        plan.addr_row = row++;
        plan.status_row = set.show_status ? scr_rows - 1 : -1;
    }
    plan.tabs_row = row++;
    plan.page_top = row;
    plan.page_rows = scr_rows - row - (plan.status_row >= 0 ? 1 : 0);
    if ( plan.page_rows < 1 ) {
        plan.page_rows = 1;
    }
    plan.page_cols = scr_cols - 1;
}

void shell_draw( void )
{
    if ( !tabs_busy() ) {
        phase = 0;                      /* the ring rests as a C */
    }
    scr_cursor( 0, 0, CUR_HIDE );
    scr_desk( 7 );
    if ( plan.title_row >= 0 ) {
        title_draw();
    }
    if ( plan.menu_row >= 0 ) {
        if ( plan.menu_row != menu_row_set ) {
            shell_menus();
        }
        menu_draw_bar( -1, 1 );
    }
    if ( plan.tool_rows > 0 ) {
        tool_draw();
    }
    if ( plan.addr_row >= 0 ) {
        address_draw();
    }
    tabs_draw();
    if ( plan.status_row >= 0 ) {
        status_draw();
    }
}

void app_draw( void )
{
    shell_layout();
    shell_draw();
    page_place();
}

int shell_mouse( void )
{
    int row = mouse.row, down = mouse.kind == ME_DOWN || mouse.kind == ME_DOUBLE;

    if ( plan.tool_rows > 0 && row >= plan.tool_row && row < plan.tool_row + plan.tool_rows ) {
        hot = button_at( mouse.x, mouse.y );
        return down && mouse.button == MBTN_LEFT ? tool_press() : 0;
    }
    hot = -1;
    if ( row == plan.addr_row ) {
        if ( down && mouse.col >= ADDR_COL - 1 ) {
            if ( !addr_on ) {
                address_focus();
            } else {
                addr_fresh = 0;
                addr_caret = addr_left + mouse.col - ADDR_COL;
                addr_caret = addr_caret < 0 ? 0 : addr_caret > addr_len ? addr_len : addr_caret;
            }
        }
        return 0;
    }
    if ( row == plan.tabs_row ) {
        return tabs_mouse();
    }
    if ( row == plan.title_row || row == plan.menu_row || row == plan.status_row ) {
        return 0;
    }
    if ( down && addr_on ) {
        address_show();                 /* a press on the page takes the keys back to it */
    }
    return -1;
}

void screen_apply( int mode_index )
{
    const DISPMODE *info;

    ui_set_mode( mode_index );
    info = disp_mode_info( disp_mode_now() );
    if ( info != NULL && info->width != 0 ) {
        set.mode_w = info->width;
        set.mode_h = info->height;
    }
    menu_row_set = -1;
    mem_set( &tool_seen, 0xFF, sizeof( tool_seen ) );
    mouse_moves( 1 );
}

/* ------------------------------------------------------------------ */
/* dialogs                                                             */
/* ------------------------------------------------------------------ */
int list_pick( const char *title, const char *const *names, int count, int start )
{
    CTL ctl[3];
    DLG dlg;
    int height = count < 12 ? count + 2 : 14;

    if ( count <= 0 ) {
        return -1;
    }
    dlg_start( &dlg, ctl, title, height + 5, 40 );
    ctl_list( &ctl[0], 1, 2, 36, height, NULL, names, count );
    ctl[0].sel = start >= 0 && start < count ? start : 0;
    dlg.nctl = 1 + dlg_ok_cancel( &ctl[1], height + 2, dlg.cols );
    return dlg_run( &dlg ) == ID_OK ? ctl[0].sel : -1;
}

static void screen_dialog( void )
{
    const char *names[24];
    int         modes[24], count = 0, total = disp_mode_count(), index, start = 0, chosen;

    for ( index = 0; index < total && count < 24; index++ ) {
        const DISPMODE *info = disp_mode_info( index );

        if ( info != NULL && info->width != 0 ) {       /* the graphics screens only */
            if ( index == disp_mode_now() ) {
                start = count;
            }
            names[count] = info->name;
            modes[count++] = index;
        }
    }
    chosen = list_pick( "Screen", names, count, start );
    if ( chosen >= 0 && modes[chosen] != disp_mode_now() ) {
        screen_apply( modes[chosen] );
        if ( !gfx_on ) {
            /* no graphics screen could be had at all, not even the one before */
            app_quit();
        }
    }
}

static int options_activate( DLG *dlg, int ctl )
{
    if ( dlg->ctl[ctl].type == CT_BUTTON && dlg->ctl[ctl].id == ID_USER ) {
        cache_clear();
        msg_box( "The cache is empty.", MB_OK );
        return 0;
    }
    if ( dlg->ctl[ctl].type == CT_BUTTON && dlg->ctl[ctl].id == ID_USER + 1 ) {
        cookies_clear();
        msg_box( "The cookies were deleted.", MB_OK );
        return 0;
    }
    return dlg_plain_activate( dlg, ctl );
}

static void options_dialog( void )
{
    static char home[ADDR_MAX];
    CTL  ctl[8];
    DLG  dlg;
    char size[12];
    int  ok, kbytes;

    str_cpy( home, set.home );
    sfmt( size, sizeof( size ), "%u", (unsigned int)set.cache_kb );
    dlg_start( &dlg, ctl, "Options", 12, 64 );
    ctl_label( &ctl[0], 2, 2, "&Home page:" );
    ctl_edit( &ctl[1], 2, 14, 46, home, sizeof( home ) );
    ctl_label( &ctl[2], 4, 2, "&Disk space for the cache, in kilobytes:" );
    ctl_edit( &ctl[3], 4, 43, 9, size, 9 );
    ctl_button( &ctl[4], 6, 2, "&Empty the Cache", ID_USER, 0 );
    ctl_button( &ctl[5], 6, 24, "Delete &Cookies", ID_USER + 1, 0 );
    dlg.sep = 8;
    dlg.nctl = 6 + dlg_ok_cancel( &ctl[6], 9, dlg.cols );
    dlg.activate = options_activate;
    if ( dlg_run( &dlg ) != ID_OK ) {
        return;
    }
    if ( home[0] != 0 ) {
        str_cpy( set.home, home );
    }
    kbytes = (int)dec_parse( size, &ok );
    if ( ok && kbytes >= 0 && kbytes <= 2000000 ) {
        set.cache_kb = kbytes;
        cache_limit( (unsigned int)kbytes );
    }
    settings_save();
}

static void open_dialog( void )
{
    static char text[ADDR_MAX];

    text[0] = 0;
    if ( input_box( "Open", "&Address or file:", text, sizeof( text ), 44 ) && text[0] != 0 ) {
        tab_typed( TAB_NOW, text );
    }
}

/* a page added to the favorites under a name the user may change */
static void favorite_add( const char *title, const char *url )
{
    char name[64];
    BUF  utf;

    if ( url == NULL || url[0] == 0 ) {
        return;
    }
    if ( nfavs >= FAVS_MOST ) {
        msg_box( "There is no room for more favorites.", MB_OK );
        return;
    }
    if ( !fav_fits( url ) ) {
        msg_box( "The address is too long to keep as a favorite.", MB_OK );
        return;
    }
    to_screen( title != NULL && title[0] != 0 ? title : url, name, sizeof( name ) );
    if ( !input_box( "Add to Favorites", "&Name:", name, sizeof( name ), 44 ) ) {
        return;
    }
    buf_init( &utf );
    from_screen( name, &utf );
    if ( utf.failed || !buf_putc( &utf, 0 ) || !fav_add( (const char *)utf.data, url ) ) {
        no_memory();
    }
    buf_free( &utf );
    menu_row_set = -1;
}

static void organize_dialog( void )
{
    static char        text[FAVS_MOST][48];
    static const char *names[FAVS_MOST];
    CTL ctl[4];
    DLG dlg;
    int index, answer, sel = 0;

    for ( ;; ) {
        if ( nfavs == 0 ) {
            msg_box( "There are no favorites.", MB_OK );
            return;
        }
        for ( index = 0; index < nfavs; index++ ) {
            to_screen( favs[index].title, text[index], sizeof( text[0] ) );
            names[index] = text[index];
        }
        dlg_start( &dlg, ctl, "Organize Favorites", 19, 56 );
        ctl_list( &ctl[0], 1, 2, 52, 14, NULL, names, nfavs );
        ctl[0].sel = sel < nfavs ? sel : nfavs - 1;
        ctl_button( &ctl[1], 16, 8, "&Open", ID_OK, 1 );
        ctl_button( &ctl[2], 16, 21, "&Delete", ID_USER, 0 );
        ctl_button( &ctl[3], 16, 36, "Close", ID_CANCEL, 0 );
        dlg.nctl = 4;
        answer = dlg_run( &dlg );
        sel = ctl[0].sel;
        if ( answer == ID_USER && sel >= 0 && sel < nfavs ) {
            fav_delete( sel );
            menu_row_set = -1;
            continue;
        }
        if ( answer == ID_OK && sel >= 0 && sel < nfavs ) {
            tab_go( TAB_NOW, favs[sel].url, 0, NAV_NEW, 0, 0 );
        }
        return;
    }
}

/* the favorites as a menu under the toolbar's button */
static int favorites_popup( void )
{
    int index;

    shell_menus();
    for ( index = 0; index < NBUTTONS; index++ ) {
        if ( buttons[index].cmd == CMD_FAVMENU ) {
            break;
        }
    }
    return menu_popup( fav_items, menus[3].count, plan.tool_row + plan.tool_rows,
                       (button_x( index ) - tool_x) / CELL_W );
}

void link_menu( const char *url, int row, int col )
{
    static const MENUITEM on_link[] = {
        { "&Open", "", CMD_LINK_OPEN, "Goes where the link leads" },
        { "Open in New &Tab", "", CMD_LINK_NEWTAB, "Opens the link's page in a tab of its own" },
        { NULL, NULL, 0, NULL },
        { "&Add to Favorites...", "", CMD_LINK_FAV, "Adds the link's page to the favorites" }
    };
    static const MENUITEM on_page[] = {
        { "&Back", "", CMD_BACK, "Goes to the page before this one" },
        { "&Forward", "", CMD_FORWARD, "Goes to the page after this one" },
        { "&Refresh", "", CMD_REFRESH, "Fetches this page again" },
        { NULL, NULL, 0, NULL },
        { "&Add to Favorites...", "", CMD_ADDFAV, "Adds this page to the favorites" }
    };
    int cmd, other;

    if ( url == NULL ) {
        cmd_do( menu_popup( on_page, 5, row, col ) );
        return;
    }
    cmd = menu_popup( on_link, 4, row, col );
    switch ( cmd ) {
    case CMD_LINK_OPEN:
        tab_go( TAB_NOW, url, 0, NAV_NEW, 0, 1 );
        break;
    case CMD_LINK_NEWTAB:
        other = tab_new();
        if ( other >= 0 ) {
            tab_go( &tabs[other], url, 0, NAV_NEW, 0, 0 );
        } else {
            msg_box( "No more tabs can be opened.", MB_OK );
        }
        break;
    case CMD_LINK_FAV:
        favorite_add( NULL, url );
        break;
    }
}

/* ------------------------------------------------------------------ */
/* commands                                                            */
/* ------------------------------------------------------------------ */
int cmd_of_key( int key )
{
    switch ( key ) {
    case K_C( 'T' ):            return CMD_NEWTAB;
    case K_C( 'O' ):            return CMD_OPEN;
    case K_C( 'S' ):            return CMD_SAVEAS;
    case K_C( 'W' ):
    case K_F4 | K_CTRL:         return CMD_CLOSETAB;
    case K_F4 | K_ALT:          return CMD_EXIT;
    case K_ESC:                 return CMD_STOP;
    case K_F5:
    case K_C( 'R' ):            return CMD_REFRESH;
    case K_F11:                 return CMD_FULLSCREEN;
    case K_LEFT | K_ALT:
    case K_BS:                  return CMD_BACK;
    case K_RIGHT | K_ALT:       return CMD_FORWARD;
    case K_HOME | K_ALT:        return CMD_HOME;
    case K_C( 'D' ):            return CMD_ADDFAV;
    case K_TAB | K_CTRL:        return CMD_NEXTTAB;
    case K_TAB | K_CTRL | K_SHIFT:  return CMD_PREVTAB;
    case K_A( 'D' ):
    case K_F6:
    case K_C( 'L' ):            return CMD_ADDRESS;
    }
    return CMD_NONE;
}

void cmd_do( int cmd )
{
    TAB *tab = TAB_NOW;
    int  index;

    if ( cmd == CMD_NONE || !app_can( cmd ) ) {
        return;
    }
    if ( cmd >= CMD_HIST_FIRST && cmd < CMD_HIST_FIRST + HIST_MENU ) {
        tab_back( tab, tab->hist_at - go_at[cmd - CMD_HIST_FIRST] );
        return;
    }
    if ( cmd >= CMD_FAV_FIRST && cmd < CMD_FAV_FIRST + FAVS_MOST ) {
        if ( cmd - CMD_FAV_FIRST < nfavs ) {
            tab_go( tab, favs[cmd - CMD_FAV_FIRST].url, 0, NAV_NEW, 0, 0 );
        }
        return;
    }
    switch ( cmd ) {
    case CMD_NEWTAB:
        index = tab_new();
        if ( index >= 0 ) {
            tab_show( index );
            address_focus();
        }
        break;
    case CMD_OPEN:          open_dialog(); break;
    case CMD_SAVEAS:        tab_save( tab ); break;
    case CMD_CLOSETAB:      tab_close( cur_tab ); break;
    case CMD_EXIT:          app_quit(); break;
    case CMD_TOOLBAR:       set.show_toolbar = !set.show_toolbar; break;
    case CMD_STATUSBAR:     set.show_status = !set.show_status; break;
    case CMD_STOP:          tab_stop( tab ); break;
    case CMD_REFRESH:       tab_reload( tab ); break;
    case CMD_FULLSCREEN:
        full_screen = !full_screen;
        address_show();
        menu_row_set = -1;
        break;
    case CMD_SCREEN:        screen_dialog(); break;
    case CMD_OPTIONS:       options_dialog(); break;
    case CMD_BACK:          tab_back( tab, 1 ); break;
    case CMD_FORWARD:       tab_back( tab, -1 ); break;
    case CMD_HOME:          tab_typed( tab, set.home ); break;
    case CMD_ADDFAV:
        favorite_add( tab->page != NULL ? page_title( tab->page ) : NULL, tab_address( tab ) );
        break;
    case CMD_ORGFAV:        organize_dialog(); break;
    case CMD_FAVMENU:       cmd_do( favorites_popup() ); break;
    case CMD_ABOUT:
        msg_text( "About Cerulean", "Cerulean 1.0\nA web browser for PM-DOS.", MB_OK );
        break;
    case CMD_NEXTTAB:       tab_show( (cur_tab + 1) % ntabs ); break;
    case CMD_PREVTAB:       tab_show( (cur_tab + ntabs - 1) % ntabs ); break;
    case CMD_ADDRESS:       address_focus(); break;
    }
    /* the Go menu lists where this tab has been, which a command may
       have changed: the menus are made again before they are next
       drawn */
    menu_row_set = -1;
}
