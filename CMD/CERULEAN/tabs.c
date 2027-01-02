/*
 * TABS.C - the tabs, going from page to page, the page's part of the
 * screen, and the favorites (CER.H).
 *
 * A TAB HAS A PAGE THAT IS SHOWN AND, while the user is on the way
 * somewhere, ONE THAT IS COMING.  The page shown stays on the screen
 * until the one coming has been laid out, and is only then let go: a
 * link that leads nowhere, or a press of Esc, leaves the user where
 * they were.
 *
 * THE PAGES A TAB HAS BEEN TO are a list of addresses, with how far
 * down each was scrolled.  Back and Forward ask for the address again
 * with FF_HISTORY - the cache's copy will do, however old - so that
 * going back is a read from the disk.
 *
 * ONLY THE TAB IN FRONT IS DRAWN.  The others load all the same, and
 * share the six connections with it (FETCH.C).
 */
#include "cer.h"
#include "d32dir.h"
#include "forms.h"
#include "fileput.h"

#define LINE_STEP       40              /* an arrow key, in pixels */
#define WHEEL_STEP      48              /* a notch of the wheel */
#define PAINT_GAP       30              /* hundredths between two drawings of a page that is still arriving */

TAB      tabs[TABS_MOST];
int      ntabs, cur_tab;
int      full_screen;
FAVORITE favs[FAVS_MOST];
int      nfavs;

static int   view_x, view_y, view_w, view_h;    /* the page's pane, in pixels */
static int   pane_defined;
static char *hover;                     /* the address under the pointer (UTF-8), or NULL */
static char  hover_shown[160];          /* ...as the status bar shows it */

/* ------------------------------------------------------------------ */
/* the pages a tab has been to                                         */
/* ------------------------------------------------------------------ */
static void hist_cut( TAB *tab, int from )
{
    while ( tab->hist_count > from ) {
        tab->hist_count--;
        xfree( tab->hist[tab->hist_count].url );
        xfree( tab->hist[tab->hist_count].title );
    }
    if ( tab->hist_at >= tab->hist_count ) {
        tab->hist_at = tab->hist_count - 1;
    }
}

/* where the page shown is scrolled to, remembered with its address */
static void hist_leave( TAB *tab )
{
    if ( tab->page != NULL && tab->hist_at >= 0 && tab->hist_at < tab->hist_count ) {
        tab->hist[tab->hist_at].scroll_y = tab->page->scroll_y;
    }
}

static void hist_set( HISTENT *entry, const char *url, const char *title )
{
    char *copy = try_dup( url );

    if ( copy != NULL ) {
        xfree( entry->url );
        entry->url = copy;
    }
    xfree( entry->title );
    entry->title = title != NULL && title[0] != 0 ? try_dup( title ) : NULL;
}

static void hist_push( TAB *tab, const char *url, const char *title )
{
    int index;

    hist_cut( tab, tab->hist_at + 1 );
    if ( tab->hist_count == HIST_MOST ) {
        xfree( tab->hist[0].url );
        xfree( tab->hist[0].title );
        for ( index = 1; index < HIST_MOST; index++ ) {
            tab->hist[index - 1] = tab->hist[index];
        }
        tab->hist_count--;
        tab->hist_at--;                 /* the page shown moved down with the rest */
    }
    mem_set( &tab->hist[tab->hist_count], 0, sizeof( HISTENT ) );
    hist_set( &tab->hist[tab->hist_count], url, title );
    if ( tab->hist[tab->hist_count].url == NULL ) {
        xfree( tab->hist[tab->hist_count].title );
        tab->hist[tab->hist_count].title = NULL;
        return;                         /* no memory: the page is shown and not remembered */
    }
    tab->hist_at = tab->hist_count++;
}

/* ------------------------------------------------------------------ */
/* scrolling                                                           */
/* ------------------------------------------------------------------ */
static void view_size( int *width, int *height )
{
    *width = plan.page_cols * CELL_W;
    *height = plan.page_rows * CELL_H;
}

static void scroll_to( TAB *tab, int32_t x, int32_t y )
{
    PAGE   *page = tab->page;
    int32_t most_x, most_y, old_y;
    int     width, height;

    if ( page == NULL || page->state != PS_SHOWN ) {
        return;
    }
    view_size( &width, &height );
    most_x = page->lay.doc_w - width;
    most_y = page->lay.doc_h - height;
    x = x > most_x ? most_x : x;
    y = y > most_y ? most_y : y;
    x = x < 0 ? 0 : x;
    y = y < 0 ? 0 : y;
    old_y = page->scroll_y;
    if ( x != page->scroll_x ) {
        page->scroll_x = x;
        page->scroll_y = y;
        if ( tab == TAB_NOW ) {
            pane_damage_all( PANE_PAGE );
        }
    } else if ( y != old_y ) {
        page->scroll_y = y;
        if ( tab == TAB_NOW ) {
            pane_scroll( PANE_PAGE, (int)(old_y - y) );
        }
    }
}

static void hover_clear( void )
{
    xfree( hover );
    hover = NULL;
}

/* the pointer has left the page: no link is under the pointer now */
void page_unhover( void )
{
    hover_clear();
}

const char *page_hover( void )
{
    if ( hover == NULL ) {
        return NULL;
    }
    to_screen( hover, hover_shown, sizeof( hover_shown ) );
    return hover_shown;
}

/* ------------------------------------------------------------------ */
/* tabs                                                                */
/* ------------------------------------------------------------------ */
void tabs_init( void )
{
    mem_set( tabs, 0, sizeof( tabs ) );
    ntabs = 0;
    cur_tab = 0;
    tab_new();
}

static void tab_empty( TAB *tab )
{
    page_free( tab->next );
    page_free( tab->page );
    hist_cut( tab, 0 );
    mem_set( tab, 0, sizeof( TAB ) );
    tab->hist_at = -1;
}

void tabs_done( void )
{
    hover_clear();
    while ( ntabs > 0 ) {
        tab_empty( &tabs[--ntabs] );
    }
    while ( nfavs > 0 ) {
        nfavs--;
        xfree( favs[nfavs].title );
        xfree( favs[nfavs].url );
    }
}

int tab_new( void )
{
    if ( ntabs >= TABS_MOST ) {
        return -1;
    }
    mem_set( &tabs[ntabs], 0, sizeof( TAB ) );
    tabs[ntabs].hist_at = -1;
    return ntabs++;
}

void tab_show( int index )
{
    if ( index < 0 || index >= ntabs || index == cur_tab ) {
        return;
    }
    cur_tab = index;
    hover_clear();
    tabs[index].paint_due = 0;
    pane_damage_all( PANE_PAGE );
    address_show();
}

void tab_close( int index )
{
    int at;

    if ( index < 0 || index >= ntabs ) {
        return;
    }
    hover_clear();
    tab_empty( &tabs[index] );
    for ( at = index + 1; at < ntabs; at++ ) {
        tabs[at - 1] = tabs[at];
    }
    ntabs--;
    if ( ntabs == 0 ) {
        tab_new();                      /* the last one closed leaves an empty one */
    }
    if ( cur_tab > index || cur_tab >= ntabs ) {
        cur_tab--;
    }
    if ( cur_tab < 0 ) {
        cur_tab = 0;
    }
    pane_damage_all( PANE_PAGE );
    address_show();
}

const char *tab_address( const TAB *tab )
{
    const char *url = tab->next != NULL ? tab->next->url : tab->page != NULL ? tab->page->url : "";

    return url == NULL || str_icmp( url, "about:blank" ) == 0 ? "" : url;
}

void tab_title( const TAB *tab, char *out, unsigned int max )
{
    const char *title = tab->page != NULL ? page_title( tab->page ) : NULL;

    if ( title != NULL && title[0] != 0 ) {
        to_screen( title, out, max );
    } else if ( tab_address( tab )[0] != 0 ) {
        to_screen( tab_address( tab ), out, max );
    } else {
        str_cpyn( out, "New Tab", max );
    }
}

int tab_busy( const TAB *tab )
{
    return tab->next != NULL || (tab->page != NULL && page_busy( tab->page ));
}

int tabs_busy( void )
{
    int index;

    for ( index = 0; index < ntabs; index++ ) {
        if ( tab_busy( &tabs[index] ) ) {
            return 1;
        }
    }
    return 0;
}

int tab_can_back( const TAB *tab )
{
    return tab->hist_at > 0;
}

int tab_can_forward( const TAB *tab )
{
    return tab->hist_at >= 0 && tab->hist_at + 1 < tab->hist_count;
}

/* ------------------------------------------------------------------ */
/* going somewhere                                                     */
/* ------------------------------------------------------------------ */

/* a page is on its way to a tab: what the tab shows stops loading, and
   stays until the new one can be shown */
static void tab_coming( TAB *tab, PAGE *page, int kind, int at )
{
    if ( tab->page != NULL ) {
        page_stop( tab->page );
    }
    page_free( tab->next );
    tab->next = page;
    tab->next_kind = kind;
    tab->next_at = at;
    if ( tab == TAB_NOW ) {
        address_refresh();
    }
}

static void show_part( TAB *tab, const char *url )
{
    char    part[256];
    int32_t down = 0;

    if ( url_fragment( url, part, sizeof( part ) ) && page_anchor( tab->page, part, &down ) ) {
        scroll_to( tab, 0, down );
    }
}

void tab_go( TAB *tab, const char *url, int flags, int kind, int at, int linked )
{
    PAGE *page;
    int   width, height;

    hover_clear();
    if ( kind == NAV_NEW && flags == 0 && tab->page != NULL && tab->page->state == PS_SHOWN && tab->next == NULL &&
         tab->page->url != NULL && url_same_page( url, tab->page->url ) && str_chr( url, '#' ) != NULL ) {
        /* another part of the page that is shown */
        char *copy = try_dup( url );

        hist_leave( tab );
        hist_push( tab, url, page_title( tab->page ) );
        if ( copy != NULL ) {
            xfree( tab->page->url );
            tab->page->url = copy;
        }
        show_part( tab, url );
        if ( tab == TAB_NOW ) {
            address_refresh();
        }
        return;
    }
    view_size( &width, &height );
    page = page_open( url, linked && tab->page != NULL ? tab->page->url : NULL, flags, width, height );
    if ( page == NULL ) {
        no_memory();
        return;
    }
    tab_coming( tab, page, kind, at );
}

void tab_typed( TAB *tab, const char *text )
{
    char     path[PATH_LEN];
    uint16_t attr;
    char    *url = NULL;
    BUF      utf;

    while ( *text == ' ' ) {
        text++;
    }
    if ( text[0] == 0 ) {
        return;
    }
    /* a file that is there is that file, whatever else its name could mean */
    if ( str_len( text ) < PATH_LEN && url_scheme( text ) == US_NONE && sys_get_attr( text, &attr ) == 0 &&
         !(attr & ATTR_DIR) && sys_truename( text, path, 0 ) == 0 ) {
        url = url_from_path( path );
    }
    if ( url == NULL ) {
        buf_init( &utf );
        from_screen( text, &utf );
        if ( !utf.failed && buf_putc( &utf, 0 ) ) {
            url = url_typed( (const char *)utf.data );
        }
        buf_free( &utf );
    }
    if ( url == NULL ) {
        no_memory();
        return;
    }
    tab_go( tab, url, 0, NAV_NEW, 0, 0 );
    xfree( url );
}

void tab_back( TAB *tab, int steps )
{
    int at = tab->hist_at - steps;

    if ( tab->hist_at < 0 || at < 0 || at >= tab->hist_count || at == tab->hist_at ) {
        return;
    }
    tab_go( tab, tab->hist[at].url, FF_HISTORY, NAV_JUMP, at, 0 );
}

void tab_stop( TAB *tab )
{
    if ( tab->next != NULL ) {
        page_free( tab->next );
        tab->next = NULL;
        if ( tab == TAB_NOW ) {
            address_refresh();
        }
    } else if ( tab->page != NULL ) {
        page_stop( tab->page );
    }
}

void tab_reload( TAB *tab )
{
    const char *url = tab->next != NULL ? tab->next->url : tab->page != NULL ? tab->page->url : NULL;
    char       *copy = url != NULL ? try_dup( url ) : NULL;

    /* a page still on its way is fetched again as what it was going to
       be: a new page, or one of the history's */
    int         kind = tab->next != NULL ? tab->next_kind : NAV_RELOAD;
    int         at = tab->next != NULL ? tab->next_at : 0;

    if ( copy != NULL ) {
        tab_go( tab, copy, FF_RELOAD, kind, at, 0 );
        xfree( copy );
    }
}

/* the page that was coming is here: it takes the place of the one shown */
static void arrive( TAB *tab )
{
    PAGE   *page = tab->next;
    int32_t down = 0;
    int     width, height, placed = 0;

    hist_leave( tab );
    if ( tab->next_kind == NAV_RELOAD && tab->page != NULL ) {
        down = tab->page->scroll_y;
        placed = 1;
    }
    page_free( tab->page );
    tab->page = page;
    tab->next = NULL;
    view_size( &width, &height );
    page_resize( page, width, height );

    if ( tab->next_kind == NAV_JUMP && tab->next_at >= 0 && tab->next_at < tab->hist_count ) {
        tab->hist_at = tab->next_at;
        down = tab->hist[tab->hist_at].scroll_y;
        placed = 1;
        hist_set( &tab->hist[tab->hist_at], page->url, page_title( page ) );
    } else if ( tab->next_kind == NAV_RELOAD && tab->hist_at >= 0 ) {
        hist_set( &tab->hist[tab->hist_at], page->url, page_title( page ) );
    } else {
        hist_push( tab, page->url, page_title( page ) );
    }
    if ( placed ) {
        scroll_to( tab, 0, down );
    } else {
        show_part( tab, page->url );
    }
    tab->paint_due = 0;
    tab->painted = net_clock();
    if ( tab == TAB_NOW ) {
        hover_clear();
        pane_damage_all( PANE_PAGE );
        address_refresh();
    }
}

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */

/* a name for a file from the end of its address: "" when it has none */
static void name_from( const char *url, char *name, unsigned int max )
{
    URLPARTS     parts;
    unsigned int start, end, used = 0;

    name[0] = 0;
    if ( !url_split( url, &parts ) || parts.path == NULL ) {
        return;
    }
    end = parts.path_len;
    for ( start = end; start > 0 && parts.path[start - 1] != '/'; start-- ) {
    }
    for ( ; start < end && used + 1 < max; start++ ) {
        char ch = parts.path[start];

        /* what a name on a disk may hold; the rest is left out */
        if ( IS_ALNUM( ch ) || ch == '.' || ch == '-' || ch == '_' ) {
            name[used++] = ch;
        }
    }
    name[used] = 0;
}

static void save_bytes( const char *url, const uint8_t *data, unsigned int len )
{
    char path[PATH_LEN];
    int  rc;

    name_from( url, path, 64 );
    if ( path[0] == 0 ) {
        str_cpy( path, "PAGE.HTM" );
    }
    if ( !fbox_save( "Save As", path, NULL, 0, NULL ) ) {
        return;
    }
    rc = file_store( path, data, len );
    if ( rc != 0 ) {
        msg_error( "The file could not be saved.", rc );
    }
}

/* what came is not a page: it is saved, and the tab stays where it was */
static void arrive_file( TAB *tab )
{
    PAGE *page = tab->next;

    tab->next = NULL;
    if ( tab == TAB_NOW ) {
        address_refresh();
    }
    ui_redraw();
    scr_flush();
    save_bytes( page->url, page->fetch->body.data, page->fetch->body.len );
    page_free( page );
}

void tab_save( TAB *tab )
{
    FETCH *fetch;

    if ( tab->page == NULL || tab->page->url == NULL ) {
        return;
    }
    /* the page's own bytes again, as the cache has them */
    fetch = fetch_get( tab->page->url, NULL, FF_HISTORY, NULL );
    if ( fetch == NULL ) {
        no_memory();
        return;
    }
    busy_show( "Reading the page.", "Esc stops." );
    while ( fetch->state != FS_DONE && fetch->state != FS_FAILED ) {
        fetch_poll();
        if ( key_escape() ) {
            fetch_free( fetch );
            return;
        }
    }
    if ( fetch->state == FS_DONE ) {
        save_bytes( fetch->url, fetch->body.data, fetch->body.len );
    } else {
        char text[200];

        fetch_error_text( fetch, text, sizeof( text ) );
        msg_box( text, MB_OK );
    }
    fetch_free( fetch );
}

/* ------------------------------------------------------------------ */
/* every tab moved along                                               */
/* ------------------------------------------------------------------ */
int tabs_poll( void )
{
    int index, changed = 0;

    fetch_poll();
    for ( index = 0; index < ntabs; index++ ) {
        TAB *tab = &tabs[index];

        if ( tab->next != NULL ) {
            page_poll( tab->next );
            if ( tab->next->state == PS_SHOWN ) {
                arrive( tab );
                changed = 1;
            } else if ( tab->next->state == PS_FILE ) {
                arrive_file( tab );
                changed = 1;
            }
        }
        if ( tab->page != NULL ) {
            int changes = page_poll( tab->page );

            if ( changes & PG_LAYOUT ) {
                scroll_to( tab, tab->page->scroll_x, tab->page->scroll_y );     /* the page may be shorter now */
                tab->paint_due = 2;
            } else if ( (changes & PG_PAINT) && tab->paint_due == 0 ) {
                tab->paint_due = 1;
            }
            if ( changes ) {
                changed = 1;
            }
        }
        if ( index == cur_tab && tab->paint_due != 0 &&
             (tab->paint_due == 2 || !tab_busy( tab ) || net_since( tab->painted ) >= PAINT_GAP) ) {
            pane_damage_all( PANE_PAGE );
            tab->paint_due = 0;
            tab->painted = net_clock();
        }
    }
    return changed;
}

/* ------------------------------------------------------------------ */
/* the page's part of the screen                                       */
/* ------------------------------------------------------------------ */
static void pane_paint( int pane, int x0, int y0, int x1, int y1 )
{
    (void)pane;
    page_paint( TAB_NOW->page, view_x, view_y, x0, y0, x1, y1 );
}

void page_place( void )
{
    TAB  *tab = TAB_NOW;
    PAGE *page = tab->page;
    int   top = plan.page_top, bottom = plan.page_top + plan.page_rows - 1;
    int   first = 0, shown = plan.page_rows, total = plan.page_rows;

    if ( !pane_defined ) {
        pane_define( PANE_PAGE, pane_paint );
        pane_defined = 1;
    }
    pane_place( PANE_PAGE, top, 0, plan.page_rows, plan.page_cols );
    pane_rect( PANE_PAGE, &view_x, &view_y, &view_w, &view_h );
    if ( page != NULL && (page->view_w != view_w || page->view_h != view_h) ) {
        /* the screen changed, or a bar came or went: the page is laid
           out for the room there is now */
        mouse_shape( MP_WAIT );
        page_resize( page, view_w, view_h );
        mouse_shape( MP_ARROW );
        scroll_to( tab, page->scroll_x, page->scroll_y );
        pane_damage_all( PANE_PAGE );
    }
    if ( tab->next != NULL ) {
        page_resize( tab->next, view_w, view_h );
    }
    if ( page != NULL && page->state == PS_SHOWN ) {
        first = (int)(page->scroll_y / CELL_H);
        total = (int)((page->lay.doc_h + CELL_H - 1) / CELL_H);
        if ( total < shown ) {
            total = shown;
        }
    }
    sbar_draw( top, bottom, plan.page_cols, first, shown, total );
    caret_off();
    if ( page != NULL && page->state == PS_SHOWN && page->focus != NULL ) {
        int32_t x, y, high;

        /* the caret of the field the keys go to, where it is in view */
        if ( control_caret( &page->lay, page->focus, &x, &y, &high ) ) {
            x += view_x - page->scroll_x;
            y += view_y - page->scroll_y;
            if ( x >= view_x && x < view_x + view_w && y >= view_y && y + high <= view_y + view_h ) {
                caret_at( (int)x, (int)y, (int)high );
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* forms                                                               */
/* ------------------------------------------------------------------ */
#define OPTIONS_MOST    400             /* entries of a list that are offered */
#define OPTION_WIDE     48

int page_typing( void )
{
    const PAGE *page = TAB_NOW->page;

    return page != NULL && page->state == PS_SHOWN && page->focus != NULL;
}

void page_unfocus( void )
{
    PAGE *page = TAB_NOW->page;

    if ( page != NULL ) {
        page->focus = NULL;
    }
}

/* a control looks different: its box is drawn again */
static void control_damage( const PAGE *page, const NODE *node )
{
    int32_t x, y;

    if ( node->box == NULL ) {
        pane_damage_all( PANE_PAGE );
        return;
    }
    box_place( node->box, &x, &y );
    x += view_x - page->scroll_x;
    y += view_y - page->scroll_y;
    pane_damage( PANE_PAGE, (int)x, (int)y, (int)(x + node->box->w), (int)(y + node->box->h) );
}

/* the page moved so that the caret of the field with the keys is on the screen */
static void caret_show( TAB *tab )
{
    PAGE   *page = tab->page;
    int32_t x, y, high;

    if ( page->focus != NULL && control_caret( &page->lay, page->focus, &x, &y, &high ) &&
         (y < page->scroll_y || y + high > page->scroll_y + view_h) ) {
        scroll_to( tab, page->scroll_x, y - view_h / 3 );
    }
}

static void form_send( TAB *tab, NODE *form, NODE *button, int x, int y )
{
    PAGE *page = tab->page, *next;
    char *url = NULL;
    char  type[64];
    BUF   body;
    int   how, width, height;

    if ( form == NULL ) {
        return;
    }
    buf_init( &body );
    how = form_submit( form, button, page->doc->root, page->base, x, y, &url, &body, type, sizeof( type ) );
    if ( how == 1 ) {
        tab_go( tab, url, 0, NAV_NEW, 0, 1 );
    } else if ( how == 2 ) {
        view_size( &width, &height );
        next = page_post( url, page->url, type, body.data, body.len, width, height );
        if ( next == NULL ) {
            no_memory();
        } else {
            tab_coming( tab, next, NAV_NEW, 0 );
        }
    }
    xfree( url );
    buf_free( &body );
}

/* a list's entries offered, and the one picked made its entry */
static void select_open( PAGE *page, NODE *select )
{
    NODE       **options = (NODE **)try_alloc( OPTIONS_MOST * sizeof( NODE * ) );
    const char **names = (const char **)try_alloc( OPTIONS_MOST * sizeof( char * ) );
    char        *words = (char *)try_alloc( OPTIONS_MOST * OPTION_WIDE );
    const NODE  *now = form_chosen( select );
    NODE        *walk;
    BUF          label;
    int          count = 0, start = 0, picked;

    if ( options == NULL || names == NULL || words == NULL ) {
        no_memory();
    } else {
        for ( walk = node_after( select, select ); walk != NULL && count < OPTIONS_MOST; walk = node_after( walk, select ) ) {
            if ( walk->type != NODE_ELEMENT || walk->tag != A_option || form_disabled( walk ) ) {
                continue;
            }
            buf_init( &label );
            form_option_label( walk, &label );
            if ( !label.failed && buf_putc( &label, 0 ) ) {
                to_screen( (const char *)label.data, words + count * OPTION_WIDE, OPTION_WIDE );
            } else {
                words[count * OPTION_WIDE] = 0;
            }
            buf_free( &label );
            if ( walk == now ) {
                start = count;
            }
            options[count] = walk;
            names[count] = words + count * OPTION_WIDE;
            count++;
        }
        picked = list_pick( "List", names, count, start );
        if ( picked >= 0 && form_choose( &page->controls, select, options[picked] ) ) {
            control_damage( page, select );
        }
    }
    xfree( options );
    xfree( (void *)names );
    xfree( words );
}

/* a control pressed at px, py of the page */
static void control_press( TAB *tab, NODE *node, int32_t px, int32_t py )
{
    PAGE    *page = tab->page;
    CONTROL *ctl;
    int32_t  x = 0, y = 0;

    switch ( form_kind( node ) ) {
    case FK_FIELD:
    case FK_AREA:
        ctl = form_control( &page->controls, node );
        if ( ctl == NULL ) {
            no_memory();
            return;
        }
        if ( page->focus != NULL && page->focus != node ) {
            control_damage( page, page->focus );
        }
        page->focus = node;
        ctl->caret = control_point( &page->lay, node, px, py );
        control_damage( page, node );
        break;
    case FK_CHECK:
    case FK_RADIO:
        page->focus = NULL;
        if ( form_click( node, page->doc->root ) ) {
            pane_damage_all( PANE_PAGE );       /* an option button puts its fellows out */
        }
        break;
    case FK_SELECT:
        page->focus = NULL;
        select_open( page, node );
        break;
    case FK_SUBMIT:
    case FK_IMAGE:
        if ( node->box != NULL ) {
            box_place( node->box, &x, &y );
        }
        form_send( tab, node->form, node, (int)(px - x), (int)(py - y) );
        break;
    case FK_RESET:
        page->focus = NULL;
        form_reset( &page->controls, node->form, page->doc->root );
        pane_damage_all( PANE_PAGE );
        break;
    }
}

int page_field_key( int key )
{
    TAB     *tab = TAB_NOW;
    PAGE    *page = tab->page;
    NODE    *node, *other;
    CONTROL *ctl;
    char     one[2];
    BUF      utf;
    int32_t  x, y, high;
    int      area, changed = 0;

    if ( !page_typing() ) {
        return 0;
    }
    node = page->focus;
    ctl = form_control( &page->controls, node );
    if ( ctl == NULL ) {
        page->focus = NULL;
        return 0;
    }
    area = node->tag == A_textarea;
    if ( key >= 0x20 && key <= 0xFF ) {
        one[0] = (char)key;
        one[1] = 0;
        buf_init( &utf );
        from_screen( one, &utf );
        if ( !utf.failed && utf.len > 0 ) {
            changed = form_insert( ctl, (const char *)utf.data, utf.len );
        }
        buf_free( &utf );
    } else {
        switch ( key ) {
        case K_LEFT:    changed = form_move( ctl, FM_LEFT ); break;
        case K_RIGHT:   changed = form_move( ctl, FM_RIGHT ); break;
        case K_HOME:    changed = form_move( ctl, FM_HOME ); break;
        case K_END:     changed = form_move( ctl, FM_END ); break;
        case K_BS:      changed = form_move( ctl, FM_BACK ); break;
        case K_DEL:     changed = form_move( ctl, FM_DELETE ); break;
        case K_UP:
        case K_DOWN:
            /* in a text area, to the line above or below; in a field the page scrolls */
            if ( !area || !control_caret( &page->lay, node, &x, &y, &high ) ) {
                return 0;
            }
            changed = (int)ctl->caret;
            ctl->caret = control_point( &page->lay, node, x, key == K_UP ? y - 1 : y + high + 1 );
            changed = changed != (int)ctl->caret;
            break;
        case K_ENTER:
            if ( area ) {
                changed = form_insert( ctl, "\n", 1 );
            } else {
                form_send( tab, node->form, NULL, 0, 0 );
                return 1;
            }
            break;
        case K_TAB:
        case K_TAB | K_SHIFT:
            other = form_next_field( page->doc->root, node, key != K_TAB );
            if ( other != NULL && other != node && form_control( &page->controls, other ) != NULL ) {
                control_damage( page, node );
                page->focus = other;
                control_damage( page, other );
            }
            break;
        case K_ESC:
            page->focus = NULL;
            return 1;
        default:
            return 0;
        }
    }
    if ( changed ) {
        control_damage( page, node );
    }
    caret_show( tab );
    return 1;
}


int page_key( int key )
{
    TAB    *tab = TAB_NOW;
    PAGE   *page = tab->page;
    int32_t x, y, screenful;

    if ( page == NULL || page->state != PS_SHOWN ) {
        return 0;
    }
    x = page->scroll_x;
    y = page->scroll_y;
    screenful = view_h > 2 * CELL_H ? view_h - 2 * CELL_H : view_h;
    switch ( key ) {
    case K_UP:              y -= LINE_STEP; break;
    case K_DOWN:            y += LINE_STEP; break;
    case K_LEFT:            x -= LINE_STEP; break;
    case K_RIGHT:           x += LINE_STEP; break;
    case K_PGUP:
    case ' ' | K_SHIFT:     y -= screenful; break;
    case K_PGDN:
    case ' ':               y += screenful; break;
    case K_HOME:
    case K_HOME | K_CTRL:   y = 0; break;
    case K_END:
    case K_END | K_CTRL:    y = page->lay.doc_h; break;
    default:                return 0;
    }
    scroll_to( tab, x, y );
    return 1;
}

void page_wheel( int notches )
{
    PAGE *page = TAB_NOW->page;

    if ( page != NULL ) {
        scroll_to( TAB_NOW, page->scroll_x, page->scroll_y + (int32_t)notches * WHEEL_STEP );
    }
}

/* the mouse on the scroll bar */
static void bar_mouse( TAB *tab )
{
    PAGE *page = tab->page;
    int   top = plan.page_top, bottom = plan.page_top + plan.page_rows - 1;
    int   shown = plan.page_rows, total, first, key;
    int32_t screenful = view_h > 2 * CELL_H ? view_h - 2 * CELL_H : view_h;

    if ( page == NULL || page->state != PS_SHOWN || (mouse.kind != ME_DOWN && mouse.kind != ME_DOUBLE) ) {
        return;
    }
    first = (int)(page->scroll_y / CELL_H);
    total = (int)((page->lay.doc_h + CELL_H - 1) / CELL_H);
    if ( total < shown ) {
        total = shown;
    }
    switch ( sbar_hit( top, bottom, first, shown, total, mouse.row ) ) {
    case SB_UP:     scroll_to( tab, page->scroll_x, page->scroll_y - LINE_STEP ); break;
    case SB_DOWN:   scroll_to( tab, page->scroll_x, page->scroll_y + LINE_STEP ); break;
    case SB_PGUP:   scroll_to( tab, page->scroll_x, page->scroll_y - screenful ); break;
    case SB_PGDN:   scroll_to( tab, page->scroll_x, page->scroll_y + screenful ); break;
    case SB_THUMB:
        /* the box follows the pointer until the button is let go */
        for ( ;; ) {
            key = key_get();
            if ( key_service( key ) ) {
                continue;
            }
            if ( key != K_MOUSE || mouse.kind == ME_UP ) {
                break;
            }
            scroll_to( tab, page->scroll_x,
                       (int32_t)sbar_drag( top, bottom, shown, total, mouse.row ) * CELL_H );
            ui_redraw();
            scr_flush();
        }
        break;
    }
}

/* a link's page in a new tab, the tab that is shown staying shown;
   nothing when there are as many tabs as there may be */
static void link_aside( const char *link )
{
    int other = tab_new();

    if ( other >= 0 ) {
        tab_go( &tabs[other], link, 0, NAV_NEW, 0, 0 );
    }
}

void page_mouse( void )
{
    TAB  *tab = TAB_NOW;
    PAGE *page = tab->page;
    BOX  *box = NULL;
    NODE *control = NULL, *inside;
    char *link = NULL;

    if ( mouse.col == plan.page_cols && mouse.row >= plan.page_top && mouse.row < plan.page_top + plan.page_rows ) {
        hover_clear();
        bar_mouse( tab );
        return;
    }
    if ( mouse.x < view_x || mouse.y < view_y || mouse.x >= view_x + view_w || mouse.y >= view_y + view_h ) {
        hover_clear();
        return;
    }
    if ( page != NULL && page->state == PS_SHOWN ) {
        const BOX *named;

        box = layout_hit( &page->lay, mouse.x - view_x + page->scroll_x, mouse.y - view_y + page->scroll_y );
        link = box != NULL ? page_link( page, box ) : NULL;
        for ( named = box; named != NULL && named->node == NULL; named = named->parent ) {
        }
        if ( named != NULL ) {
            control = form_control_of( named->node, page->doc->root );
            /* a link inside a label is a link first */
            for ( inside = named->node; inside != NULL && inside != control; inside = inside->parent ) {
            }
            if ( link != NULL && inside == NULL ) {
                control = NULL;
            }
        }
    }
    if ( link != NULL && str_nicmp( link, "javascript:", 11 ) == 0 ) {
        xfree( link );                  /* a link that is a program, which nothing here runs */
        link = NULL;
    }
    switch ( mouse.kind ) {
    case ME_MOVE:
        hover_clear();
        hover = link;
        return;
    case ME_MIDDLE:
        /* the middle button on a link: the link's page in a tab of its
           own, behind this one, as Shift and the left button do */
        if ( link != NULL ) {
            link_aside( link );
        }
        break;
    case ME_DOWN:
    case ME_DOUBLE:
        if ( mouse.button == MBTN_RIGHT ) {
            link_menu( link, mouse.row, mouse.col );
        } else if ( control != NULL ) {
            control_press( tab, control, mouse.x - view_x + page->scroll_x, mouse.y - view_y + page->scroll_y );
        } else if ( link != NULL ) {
            if ( mouse.shift & (SH_CTRL | SH_SHIFT) ) {
                link_aside( link );
            } else {
                tab_go( tab, link, 0, NAV_NEW, 0, 1 );
            }
        } else if ( page != NULL ) {
            page->focus = NULL;         /* a press on nothing takes the keys from the field */
        }
        break;
    }
    xfree( link );
}

/* ------------------------------------------------------------------ */
/* favorites: CERULEAN.FAV beside the program, a line each - the       */
/* address, a tab, the title                                           */
/* ------------------------------------------------------------------ */
/* the most the file can hold: fav_add lets nothing longer in */
#define FAV_FILE_MOST   ( FAVS_MOST * ( ADDR_MAX + FAV_NAME_MOST + 4 ) )

static void favs_path( char *path )
{
    sfmt( path, PATH_LEN, "%sCERULEAN.FAV", sys_program_dir() );
}

static void favs_save( void )
{
    char path[PATH_LEN];
    BUF  out;
    int  index, rc = ERR_NOMEM;

    buf_init( &out );
    for ( index = 0; index < nfavs; index++ ) {
        buf_puts( &out, favs[index].url );
        buf_putc( &out, '\t' );
        buf_puts( &out, favs[index].title );
        buf_puts( &out, "\r\n" );
    }
    if ( !out.failed ) {
        favs_path( path );
        rc = file_replace( path, out.data, out.len );
    }
    buf_free( &out );
    if ( rc != 0 ) {
        msg_error( "The favorites could not be saved.", rc );
    }
}

void favs_load( void )
{
    char         path[PATH_LEN];
    uint32_t     handle, size = 0;
    unsigned int got = 0, pos = 0;
    char        *text;

    favs_path( path );
    if ( sys_open_read( path, &handle ) != 0 ) {
        return;
    }
    if ( sys_file_size( handle, &size ) != 0 || size == 0 || size > FAV_FILE_MOST ||
         (text = (char *)try_alloc( size + 1 )) == NULL ) {
        sys_close( handle );
        return;
    }
    if ( sys_read( handle, text, size, &got ) != 0 ) {
        got = 0;
    }
    sys_close( handle );
    text[got] = 0;
    while ( pos < got && nfavs < FAVS_MOST ) {
        unsigned int start = pos, tab_at = 0;

        while ( pos < got && text[pos] != '\r' && text[pos] != '\n' ) {
            if ( text[pos] == '\t' && tab_at == 0 ) {
                tab_at = pos;
            }
            pos++;
        }
        if ( tab_at > start && tab_at + 1 < pos ) {
            favs[nfavs].url = try_dupn( text + start, tab_at - start );
            favs[nfavs].title = try_dupn( text + tab_at + 1, pos - tab_at - 1 );
            if ( favs[nfavs].url != NULL && favs[nfavs].title != NULL ) {
                nfavs++;
            } else {
                xfree( favs[nfavs].url );
                xfree( favs[nfavs].title );
            }
        }
        while ( pos < got && (text[pos] == '\r' || text[pos] == '\n') ) {
            pos++;
        }
    }
    xfree( text );
}

int fav_fits( const char *url )
{
    const char *ch;

    for ( ch = url; *ch != 0; ch++ ) {
        if ( (uint8_t)*ch < 0x20 ) {
            return 0;                   /* the file's own marks */
        }
    }
    return ch != url && (unsigned int)( ch - url ) < ADDR_MAX;
}

int fav_add( const char *title, const char *url )
{
    const char *from = title[0] != 0 ? title : url;
    char       *name, *ch;

    if ( nfavs >= FAVS_MOST || !fav_fits( url ) ) {
        return 0;
    }
    name = try_dupn( from, utf8_fit( from, str_len( from ), FAV_NAME_MOST ) );
    favs[nfavs].url = try_dup( url );
    if ( name == NULL || favs[nfavs].url == NULL ) {
        xfree( name );
        xfree( favs[nfavs].url );
        return 0;
    }
    for ( ch = name; *ch != 0; ch++ ) {
        if ( *ch == '\t' || *ch == '\r' || *ch == '\n' ) {
            *ch = ' ';                  /* the file's own marks */
        }
    }
    favs[nfavs].title = name;
    nfavs++;
    favs_save();
    return 1;
}

void fav_delete( int index )
{
    if ( index < 0 || index >= nfavs ) {
        return;
    }
    xfree( favs[index].title );
    xfree( favs[index].url );
    for ( index++; index < nfavs; index++ ) {
        favs[index - 1] = favs[index];
    }
    nfavs--;
    favs_save();
}
