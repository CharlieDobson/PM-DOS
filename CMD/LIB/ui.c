/*
 * UI.C - the menu bar, its menus, dialog boxes and message boxes
 * (UI.H): EDIT's, shared with HELP, PMD and DOSSHELL.  What a program
 * does its own way - its menus, its colors, help, the look of a
 * dialog on a graphics screen - is in its UISTYLE, ui_look.
 *
 * NOTHING HERE REMEMBERS WHAT IT COVERED.  A dialog is drawn over the
 * whole screen as the rest of the program draws it (app_draw), with any
 * dialogs under it drawn first - ui_push keeps that stack - and the
 * screen layer sends only what changed.  A message box over the Replace
 * dialog over a window is three paints and one short flush.
 *
 * A DIALOG IS A TABLE OF CONTROLS: labels, entry fields, check boxes,
 * option buttons, lists and buttons, each at a row and column inside
 * the box.  Tab and Shift+Tab walk them; Alt and a letter (or just the
 * letter, when the focus is not somewhere that takes letters) jumps to
 * the one whose label has that access key; Enter presses the default
 * button; Esc is Cancel; F1 is help.  The mouse presses what it lands
 * on - a button when it is let go over it, as buttons are pressed - and
 * a double click in a list is Enter.  Two hooks let a dialog react:
 * "changed" when a control's value moves, and "activate" for Enter on a
 * list and for a button - which returns the dialog's answer, or 0 to
 * stay open.
 */
#include "rt.h"
#include "d32sys.h"             /* PATH_MAX */
#include "ui.h"

#define COLOR( name )   (*ui_look.colors.name)

/* ------------------------------------------------------------------ */
/* the menus                                                           */
/* ------------------------------------------------------------------ */

static const MENU *menus;       /* the bar as it is now */
static int         nmenus;
static int         held = -1;   /* UI_BAR_HOLD: the menu of the command running */

/* the bar: ui_look's, or what its "bar" hook says it is now */
static void bar_pick( void )
{
    if ( ui_look.bar ) {
        menus = ui_look.bar( &nmenus );
    } else {
        menus = ui_look.menus;
        nmenus = ui_look.nmenus;
    }
}

static int menu_col( int menu )
{
    int col = (ui_look.options & UI_BAR_INSET) ? 3 : 2, index;

    if ( (ui_look.options & UI_HELP_RIGHT) && menu == nmenus - 1 ) {
        return scr_cols - 6;
    }
    for ( index = 0; index < menu; index++ ) {
        col += scr_hotlen( menus[index].title ) + 2;
    }
    return col;
}

/* The bar, "selected" lit.  A command's title held (UI_BAR_HOLD) is lit
   while nothing else is, its letter not. */
void menu_draw_bar( int selected, int show_hot )
{
    int index, col, row = ui_look.menu_row, letter;

    bar_pick();
    scr_fill( row, 0, scr_cols, ' ', COLOR( menu ) );
    for ( index = 0; index < nmenus; index++ ) {
        col = menu_col( index );
        if ( index == selected || (selected < 0 && index == held) ) {
            letter = show_hot && index == selected;
            scr_fill( row, col - 1, scr_hotlen( menus[index].title ) + 2, ' ', COLOR( menu_sel ) );
            scr_hot( row, col, menus[index].title, COLOR( menu_sel ),
                     letter ? COLOR( menu_sel_hot ) : COLOR( menu_sel ) );
        } else {
            scr_hot( row, col, menus[index].title, COLOR( menu ),
                     show_hot ? COLOR( menu_hot ) : COLOR( menu ) );
        }
    }
}

/* the items of a menu: the table's, or the ones the program builds */
static int menu_items( int menu, const MITEM **items )
{
    if ( ui_look.items ) {
        return ui_look.items( menu, items );
    }
    *items = menus[menu].items;
    return menus[menu].count;
}

/* a menu's pull-down, frame and all: as wide as its items need, or the
   menu's own width when that is more */
static int menu_width( int menu, const MITEM *items, int count )
{
    int index, width = 0, text, keys;

    for ( index = 0; index < count; index++ ) {
        if ( items[index].text ) {
            text = scr_hotlen( items[index].text );
            keys = (int)str_len( items[index].keys );
            if ( text + (keys ? keys + 3 : 0) > width ) {
                width = text + (keys ? keys + 3 : 0);
            }
        }
    }
    width += ui_look.checked ? 6 : 4;           /* room for a mark */
    return menus[menu].width > width ? menus[menu].width : width;
}

/* where a menu's pull-down goes: kept on the screen, shadow and all */
static int menu_left( int menu, int width )
{
    int left = menu_col( menu ) - ((ui_look.options & UI_PULL_AT_TITLE) ? 1 : 2);

    if ( left + width + 2 > scr_cols ) {
        left = scr_cols - width - 2;
    }
    return left;
}

/* the menu whose title is at "col" on the bar, or -1 */
static int menu_at( int col )
{
    int index, start;

    for ( index = 0; index < nmenus; index++ ) {
        start = menu_col( index );
        if ( col >= start - 1 && col <= start + scr_hotlen( menus[index].title ) ) {
            return index;
        }
    }
    return -1;
}

/* the item of an open menu at a cell, or -1 - a separator is not one */
static int menu_item_at( int menu, int row, int col )
{
    const MITEM *items;
    int count = menu_items( menu, &items );
    int width = menu_width( menu, items, count );
    int left = menu_left( menu, width ), first = ui_look.menu_row + 2;

    if ( row < first || row >= first + count || col <= left || col >= left + width - 1 ) {
        return -1;
    }
    return items[row - first].text ? row - first : -1;
}

static void menu_draw_pull( int menu, int sel )
{
    const MITEM *items;
    int count = menu_items( menu, &items );
    int width = menu_width( menu, items, count );
    int left = menu_left( menu, width ), index, row, top = ui_look.menu_row + 1, text;
    uint8_t attr, hot;

    scr_box( top, left, top + count + 1, left + width - 1, COLOR( menu ) );
    for ( index = 0; index < count; index++ ) {
        row = top + 1 + index;
        if ( items[index].text == NULL ) {
            scr_ch( row, left, 0xC3, COLOR( menu ) );
            scr_fill( row, left + 1, width - 2, 0xC4, COLOR( menu ) );
            scr_ch( row, left + width - 1, 0xB4, COLOR( menu ) );
            continue;
        }
        if ( index == sel ) {
            attr = COLOR( menu_sel );
            hot = COLOR( menu_sel_hot );
        } else if ( !app_can( items[index].cmd ) ) {
            attr = COLOR( menu_off );
            hot = COLOR( menu_off );
        } else {
            attr = COLOR( menu );
            hot = COLOR( menu_hot );
        }
        scr_fill( row, left + 1, width - 2, ' ', attr );
        text = left + 2;
        if ( ui_look.checked ) {
            if ( ui_look.checked( items[index].cmd ) ) {
                scr_ch( row, left + 2, 0x07, attr );
            }
            text = left + 4;
        }
        scr_hot( row, text, items[index].text, attr, hot );
        if ( items[index].keys[0] ) {
            scr_put( row, left + width - 2 - (int)str_len( items[index].keys ),
                     items[index].keys, attr );
        }
    }
    scr_shadow( top, left, top + count + 1, left + width - 1, COLOR( shadow ) );
}

static int menu_by_letter( int letter )
{
    int index;

    for ( index = 0; index < nmenus; index++ ) {
        if ( scr_hotkey( menus[index].title ) == letter ) {
            return index;
        }
    }
    return -1;
}

/* the cursor, hidden, while the bar is active: at 0,0 (UI_BAR_HOME), on
   the title lit or the item lit (UI_BAR_CARET), or left where it was */
static void bar_cursor( int menu, int open, int sel )
{
    const MITEM *items;
    int count, col;

    if ( ui_look.options & UI_BAR_CARET ) {
        if ( open && sel >= 0 ) {
            count = menu_items( menu, &items );
            col = menu_left( menu, menu_width( menu, items, count ) ) + (ui_look.checked ? 4 : 2);
            scr_cursor_park( ui_look.menu_row + 2 + sel, col );
        } else {
            scr_cursor_park( ui_look.menu_row, menu_col( menu ) );
        }
    } else if ( ui_look.options & UI_BAR_HOME ) {
        scr_cursor_park( 0, 0 );
    } else {
        scr_cursor( 0, 0, CUR_HIDE );
    }
}

/* a command chosen: its title held lit, where the program says so */
static int chosen( int menu, int cmd )
{
    app_status( NULL );
    if ( ui_look.options & UI_BAR_HOLD ) {
        held = menu;
    }
    return cmd;
}

void menu_release( void )
{
    held = -1;
}

static int first_item( const MITEM *items, int count, int from, int step )
{
    int index = from, tries;

    for ( tries = 0; tries < count; tries++ ) {
        index = (index + step + count) % count;
        if ( items[index].text ) {
            return index;
        }
    }
    return from;
}

/*
 * F10 or a tap of Alt: the bar, with the first title lit.  Alt+letter:
 * that menu, open.  K_MOUSE, pressed on the bar: the menu under the
 * pointer, open, following the pointer while the button is held - let
 * go on an item and that is the command; let go on the title and the
 * menu stays open for a click or a key.  Returns the command, or 0.
 *
 * "sel" is -1 while the mouse has opened a menu without pointing at an
 * item: nothing is lit until it does, or a key moves.
 */
int menu_run( int key )
{
    const MITEM *items;
    int menu = 0, open = 0, sel = 0, count, letter, index, tracking = 0;
    const char *hint;

    bar_pick();
    held = -1;
    letter = key_alt_letter( key );
    if ( letter ) {
        menu = menu_by_letter( letter );
        if ( menu < 0 ) {
            return 0;
        }
        open = 1;
    }
    count = menu_items( menu, &items );
    sel = first_item( items, count, -1 + count, 1 );
    if ( key == K_MOUSE ) {
        menu = menu_at( mouse.col );
        if ( menu < 0 ) {
            return 0;
        }
        open = 1;
        sel = -1;
        tracking = 1;
    }
    for ( ;; ) {
        count = menu_items( menu, &items );
        hint = !open ? "Choose a menu: Enter opens it, Esc leaves"
               : sel >= 0 ? items[sel].hint : "Choose a command";
        app_status( ui_look.menu_hint ? ui_look.menu_hint( hint ) : hint );
        app_draw();
        menu_draw_bar( menu, !open || !(ui_look.options & UI_BAR_HOT_OFF) );
        if ( open ) {
            menu_draw_pull( menu, sel );
        }
        bar_cursor( menu, open, sel );
        scr_flush();
        key = key_get();
        if ( key_service( key ) ) {
            continue;
        }
        if ( key == K_F1 && ui_look.menu_help ) {
            ui_look.menu_help( &menus[menu], open && sel >= 0 ? &items[sel] : NULL );
            continue;
        }
        if ( key == K_MOUSE ) {
            if ( mouse.kind == ME_WHEEL ) {
                continue;                       /* the wheel turns nothing here */
            }
            index = mouse.row == ui_look.menu_row ? menu_at( mouse.col ) : -1;
            if ( index >= 0 ) {                 /* on a title */
                if ( mouse.kind == ME_DOWN || mouse.kind == ME_DOUBLE ) {
                    if ( open && index == menu && !tracking ) {
                        app_status( NULL );     /* its own title again: shut */
                        return 0;
                    }
                    menu = index;
                    open = 1;
                    sel = -1;
                    tracking = 1;
                } else if ( mouse.kind == ME_DRAG && tracking ) {
                    if ( index != menu ) {
                        menu = index;
                        sel = -1;
                    }
                } else if ( mouse.kind == ME_UP ) {
                    tracking = 0;               /* it stays open */
                }
                continue;
            }
            index = open ? menu_item_at( menu, mouse.row, mouse.col ) : -1;
            if ( index >= 0 ) {                 /* on an item */
                sel = index;
                if ( mouse.kind == ME_UP ) {
                    tracking = 0;
                    if ( app_can( items[sel].cmd ) ) {
                        return chosen( menu, items[sel].cmd );
                    }
                } else if ( mouse.kind != ME_DRAG ) {
                    tracking = 1;
                }
                continue;
            }
            /* anywhere else: a press there, or letting go there after a
               drag, is leaving the menus */
            if ( mouse.kind == ME_DOWN || mouse.kind == ME_DOUBLE
                 || (mouse.kind == ME_UP && tracking) ) {
                app_status( NULL );
                return 0;
            }
            if ( mouse.kind == ME_DRAG && tracking ) {
                sel = -1;
            }
            continue;
        }
        switch ( key ) {
        case K_ESC:
        case K_ALTTAP:
        case K_F10:
            app_status( NULL );
            return 0;
        case K_LEFT:
            menu = (menu + nmenus - 1) % nmenus;
            count = menu_items( menu, &items );
            sel = first_item( items, count, count - 1, 1 );
            continue;
        case K_RIGHT:
            menu = (menu + 1) % nmenus;
            count = menu_items( menu, &items );
            sel = first_item( items, count, count - 1, 1 );
            continue;
        case K_UP:
            if ( open ) {
                sel = first_item( items, count, sel >= 0 ? sel : 0, -1 );
            }
            open = 1;
            continue;
        case K_DOWN:
            if ( open ) {
                sel = first_item( items, count, sel >= 0 ? sel : count - 1, 1 );
            }
            open = 1;
            continue;
        case K_ENTER:
            if ( !open ) {
                open = 1;
                continue;
            }
            if ( sel < 0 ) {
                sel = first_item( items, count, count - 1, 1 );
                continue;
            }
            if ( app_can( items[sel].cmd ) ) {
                return chosen( menu, items[sel].cmd );
            }
            continue;
        }
        letter = key_alt_letter( key );
        if ( letter == 0 && key < 0x100 ) {
            letter = ch_upper( key );
        }
        if ( letter == 0 ) {
            continue;
        }
        if ( !open || key_alt_letter( key ) ) {
            index = menu_by_letter( letter );
            if ( index >= 0 ) {
                menu = index;
                open = 1;
                count = menu_items( menu, &items );
                sel = first_item( items, count, count - 1, 1 );
            }
            continue;
        }
        for ( index = 0; index < count; index++ ) {
            if ( items[index].text && scr_hotkey( items[index].text ) == letter ) {
                if ( app_can( items[index].cmd ) ) {
                    return chosen( menu, items[index].cmd );
                }
                sel = index;
                break;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* the dialog stack                                                    */
/* ------------------------------------------------------------------ */

#define UI_DEPTH    8           /* dialogs the stack keeps for redrawing */

static DLG *stack[UI_DEPTH];
static int  depth;              /* dialogs open; those past UI_DEPTH are not kept */

/* every push is counted, kept or not, so that each pop takes off its own */
void ui_push( DLG *dlg )
{
    if ( depth < UI_DEPTH ) {
        stack[depth] = dlg;
    }
    depth++;
}

void ui_pop( void )
{
    if ( depth ) {
        depth--;
    }
}

void ui_redraw( void )
{
    int index;

    app_draw();
    for ( index = 0; index < depth && index < UI_DEPTH; index++ ) {
        dlg_draw( stack[index] );
    }
}

int ui_depth( void )
{
    return depth;
}

/* ------------------------------------------------------------------ */
/* drawing a dialog                                                    */
/* ------------------------------------------------------------------ */

/* a kind of control the focus goes to */
static int takes_focus( const CTL *ctl )
{
    return ctl->type == CT_EDIT || ctl->type == CT_CHECK || ctl->type == CT_RADIO
           || ctl->type == CT_LIST || ctl->type == CT_BUTTON;
}

static int focusable( CTL *ctl )
{
    return !ctl->off && takes_focus( ctl );
}

/* what a label names: the first control after it of a kind the focus
   goes to, or -1 when there is none or that one is greyed - a greyed
   field's label does not hand its letter on to the button after it */
static int label_target( DLG *dlg, int index )
{
    for ( index++; index < dlg->nctl; index++ ) {
        if ( takes_focus( &dlg->ctl[index] ) ) {
            return dlg->ctl[index].off ? -1 : index;
        }
    }
    return -1;
}

/* a dialog's letter: lit, or - UI_HOT_ALT - lit once the dialog's "lit"
   is set and in the colors of the rest before */
static uint8_t hot_color( const DLG *dlg, uint8_t plain )
{
    return (ui_look.options & UI_HOT_ALT) && !dlg->lit ? plain : COLOR( dlg_hot );
}

/* how far a field's caret goes: the end of the text "len" long, or -
   UI_FIELD_PAST - the field's last place */
static int caret_last( const CTL *ctl, int len )
{
    return (ui_look.options & UI_FIELD_PAST) && ctl->max > 0 ? ctl->max - 1 : len;
}

static void draw_edit( DLG *dlg, CTL *ctl, int focus )
{
    int row = dlg->top + ctl->row, col = dlg->left + ctl->col;
    int len = (int)str_len( ctl->buf ), shown, pos;
    int last = caret_last( ctl, len );
    uint8_t attr;

    /* the caret may stand past the end of the text (UI_FIELD_PAST) */
    if ( ctl->caret > last ) {
        ctl->caret = last;
    }
    if ( ctl->caret < ctl->scroll ) {
        ctl->scroll = ctl->caret;
    }
    if ( ctl->caret >= ctl->scroll + ctl->width ) {
        ctl->scroll = ctl->caret - ctl->width + 1;
    }
    if ( ui_look.options & UI_FIELD_BOX ) {
        scr_box( row - 1, col - 1, row + 1, col + ctl->width, COLOR( dlg ) );
    }
    scr_fill( row, col, ctl->width, ' ', ctl->off ? COLOR( menu_off ) : COLOR( field ) );
    if ( ctl->off ) {
        return;
    }
    if ( len > ctl->scroll ) {
        shown = len - ctl->scroll < ctl->width ? len - ctl->scroll : ctl->width;
        attr = focus && ctl->fresh && len ? COLOR( field_sel ) : COLOR( field );
        if ( ctl->hidden ) {
            for ( pos = 0; pos < shown; pos++ ) {
                scr_ch( row, col + pos, '*', attr );
            }
        } else {
            scr_putn( row, col, ctl->buf + ctl->scroll, shown, attr );
        }
    }
    if ( ui_look.field ) {
        ui_look.field( row, col, ctl->width );
    }
    if ( focus ) {
        scr_cursor( row, col + ctl->caret - ctl->scroll, CUR_LINE );
    }
}

static void draw_list( DLG *dlg, CTL *ctl, int focus )
{
    int top = dlg->top + ctl->row, left = dlg->left + ctl->col;
    int rows = ctl->height - 2, index, item;
    const char *text;

    scr_box( top, left, top + ctl->height - 1, left + ctl->width - 1, COLOR( dlg ) );
    if ( ctl->sel >= ctl->count ) {
        ctl->sel = ctl->count ? ctl->count - 1 : 0;
    }
    if ( ctl->sel >= 0 && ctl->sel < ctl->top ) {
        ctl->top = ctl->sel;
    }
    if ( ctl->sel >= ctl->top + rows ) {
        ctl->top = ctl->sel - rows + 1;
    }
    /* a list sits on the dialog's own color, its chosen entry in the
       list_sel color; with none chosen yet the cursor is on its top line */
    if ( focus && ctl->sel < 0 ) {
        scr_cursor( top + 1, left + 2, CUR_LINE );
    }
    for ( index = 0; index < rows; index++ ) {
        item = ctl->top + index;
        scr_fill( top + 1 + index, left + 1, ctl->width - 2, ' ', COLOR( dlg ) );
        if ( item < ctl->count ) {
            text = ctl->item( dlg, item );
            scr_putn( top + 1 + index, left + 2, text,
                      (int)str_len( text ) < ctl->width - 3 ? (int)str_len( text ) : ctl->width - 3,
                      item == ctl->sel ? COLOR( list_sel ) : COLOR( dlg ) );
            if ( item == ctl->sel ) {
                scr_recolor( top + 1 + index, left + 1, ctl->width - 2, COLOR( list_sel ) );
                if ( focus ) {
                    scr_cursor( top + 1 + index, left + 2, CUR_LINE );
                }
            }
        }
    }
    if ( ctl->count > rows ) {
        if ( ui_look.sbar_draw ) {
            ui_look.sbar_draw( top + 1, top + rows, left + ctl->width - 1, ctl->top, rows,
                               ctl->count );
        } else {
            scr_ch( top + 1, left + ctl->width - 1, 0x18, COLOR( dlg ) );
            scr_ch( top + rows, left + ctl->width - 1, 0x19, COLOR( dlg ) );
        }
    }
    if ( ctl->text ) {
        scr_hot( top, left + 2, ctl->text, COLOR( dlg ), hot_color( dlg, COLOR( dlg ) ) );
    }
}

/* a check box or an option button: its mark, a blank and its label */
static void draw_check( const DLG *dlg, int row, int col, CTL *ctl, int focus )
{
    int radio = ctl->type == CT_RADIO;
    int on = radio ? *ctl->value == ctl->id : *ctl->value != 0;

    if ( ui_look.check ) {
        ui_look.check( row, col, on, radio, ctl->text, focus );
        return;
    }
    scr_put( row, col, radio ? (on ? "(\x07)" : "( )") : (on ? "[X]" : "[ ]"), COLOR( dlg ) );
    scr_hot( row, col + 4, ctl->text, COLOR( dlg ), hot_color( dlg, COLOR( dlg ) ) );
    if ( focus ) {
        scr_cursor( row, col + 1, CUR_LINE );
    }
}

/* a button's columns, < to > */
static int button_width( const CTL *ctl )
{
    return ctl->width ? ctl->width : scr_hotlen( ctl->text ) + 4;
}

/* a button: its label between < and >.  With UI_BUTTON_ENDS the < >
   are lit on the button Enter presses: the one with the focus, or the
   default one while the focus is on no button - and while a box that
   Enter opened is up, the default one, as 6.22's HELP has it. */
static void draw_button( const DLG *dlg, int row, int col, const CTL *ctl, int focus )
{
    int ends = focus || ((ui_look.options & UI_BUTTON_ENDS) && ctl->is_default
                         && dlg->ctl[dlg->focus].type != CT_BUTTON);
    uint8_t attr, inside, hot;
    const char *text = ctl->text;
    int width = button_width( ctl ), at;

    if ( ui_look.button ) {
        ui_look.button( row, col, text, focus );
        return;
    }
    if ( dlg->entered && (ui_look.options & UI_BUTTON_ENDS) ) {
        ends = ctl->is_default;
    }
    attr = ends ? COLOR( button_focus ) : COLOR( button );
    inside = attr;
    hot = focus ? attr : hot_color( dlg, attr );
    if ( ui_look.options & UI_BUTTON_ENDS ) {
        inside = COLOR( button );
        hot = hot_color( dlg, inside );
    }
    at = col + 1 + (width - 2 - scr_hotlen( text )) / 2;
    scr_ch( row, col, '<', attr );
    scr_fill( row, col + 1, width - 2, ' ', inside );
    scr_hot( row, at, text, inside, hot );
    scr_ch( row, col + width - 1, '>', attr );
    if ( focus ) {
        scr_cursor( row, at, CUR_LINE );
    }
}

/* a label greyed: one greyed itself, or the label of an option's own
   field while that option is not chosen, as 6.22's HELP has Print's
   "Filename:" */
static int label_off( DLG *dlg, int index )
{
    const CTL *field;
    int target;

    if ( dlg->ctl[index].off ) {
        return 1;
    }
    target = label_target( dlg, index );
    if ( target < 0 ) {
        return 0;
    }
    field = &dlg->ctl[target];
    return field->type == CT_EDIT && field->value != NULL && *field->value != field->id;
}

void dlg_draw( DLG *dlg )
{
    int index, row, col, len, shown, focus, off;
    int bottom = dlg->top + dlg->rows - 1, right = dlg->left + dlg->cols - 1;
    CTL *ctl;
    const char *text, *end;

    if ( ui_look.frame ) {
        ui_look.frame( dlg->top, dlg->left, dlg->rows, dlg->cols, dlg->title );
    } else {
        if ( ui_look.options & UI_FRAME2 ) {
            scr_box2( dlg->top, dlg->left, bottom, right, COLOR( dlg ) );
        } else {
            scr_box( dlg->top, dlg->left, bottom, right, COLOR( dlg ) );
        }
        scr_shadow( dlg->top, dlg->left, bottom, right, COLOR( shadow ) );
        if ( dlg->title ) {
            len = (int)str_len( dlg->title );
            col = dlg->left + (dlg->cols - len - 2) / 2;
            scr_ch( dlg->top, col, ' ', COLOR( dlg ) );
            scr_put( dlg->top, col + 1, dlg->title, COLOR( dlg ) );
            scr_ch( dlg->top, col + 1 + len, ' ', COLOR( dlg ) );
        }
    }
    for ( index = 0; index < dlg->nctl; index++ ) {
        ctl = &dlg->ctl[index];
        row = dlg->top + ctl->row;
        col = dlg->left + ctl->col;
        focus = index == dlg->focus;
        switch ( ctl->type ) {
        case CT_LABEL:
            off = label_off( dlg, index );
            scr_hot( row, col, ctl->text, off ? COLOR( menu_off ) : COLOR( dlg ),
                     off ? COLOR( menu_off ) : hot_color( dlg, COLOR( dlg ) ) );
            break;
        case CT_RULE:
            scr_ch( row, dlg->left, 0xC7, COLOR( dlg ) );
            scr_fill( row, dlg->left + 1, dlg->cols - 2, 0xC4, COLOR( dlg ) );
            scr_ch( row, right, 0xB6, COLOR( dlg ) );
            break;
        case CT_BOX:
            scr_box( row, col, row + ctl->height - 1, col + ctl->width - 1, COLOR( dlg ) );
            break;
        case CT_TEXT:                           /* lines, as they are */
            text = ctl->text;
            while ( *text ) {
                end = str_chr( text, '\n' );
                len = end ? (int)(end - text) : (int)str_len( text );
                /* a line wider than its room - a long path - is cut at
                   the edge, not drawn over the frame */
                shown = ctl->width ? ctl->width : dlg->cols - 1 - ctl->col;
                if ( shown > len ) {
                    shown = len;
                }
                scr_putn( row++, ctl->width ? col + (ctl->width - shown) / 2 : col, text, shown,
                          COLOR( dlg ) );
                text += len + (end ? 1 : 0);
            }
            break;
        case CT_EDIT:
            draw_edit( dlg, ctl, focus );
            break;
        case CT_CHECK:
        case CT_RADIO:
            draw_check( dlg, row, col, ctl, focus );
            break;
        case CT_LIST:
            draw_list( dlg, ctl, focus );
            break;
        case CT_BUTTON:
            draw_button( dlg, row, col, ctl, focus );
            break;
        case CT_CUSTOM:
            ctl->draw( dlg, ctl );
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* running a dialog                                                    */
/* ------------------------------------------------------------------ */

/* the arrows move the focus off a button as Tab does - unless the program
   says they do nothing there (UI_BUTTON_STILL) - and off a check box,
   where the program says so */
static int walks( const CTL *ctl )
{
    return (ctl->type == CT_BUTTON && !(ui_look.options & UI_BUTTON_STILL))
           || (ctl->type == CT_CHECK && (ui_look.options & UI_ARROWS_CHECKS));
}

/* the focus to a control; a field gets it with its text offered whole,
   the caret at the end, so that typing replaces it */
static void focus_to( DLG *dlg, int index )
{
    CTL *ctl = &dlg->ctl[index];

    dlg->focus = index;
    if ( ctl->type == CT_EDIT ) {
        ctl->fresh = 1;
        ctl->caret = (int)str_len( ctl->buf );
    }
}

/* a check box's X put in (1) or taken out (0), and the dialog told */
static void check_set( DLG *dlg, int index, int on )
{
    *dlg->ctl[index].value = on;
    if ( dlg->changed ) {
        dlg->changed( dlg, index );
    }
}

/* An option's own field: a field with a "value" belongs to the option
   button of that group with its id (6.22 HELP's Print: File and its
   file name).  While the option is chosen the field is the group's
   stop, in the option's place: the focus goes there when the option is
   chosen, and Up and Down in it go through the group as on the option.
   The option of a field, or the field of an option: the index, or -1. */
static int option_pair( DLG *dlg, int index )
{
    CTL *ctl = &dlg->ctl[index], *other;
    int at, want = ctl->type == CT_RADIO ? CT_EDIT : CT_RADIO;

    if ( ctl->value == NULL || (ctl->type != CT_RADIO && ctl->type != CT_EDIT) ) {
        return -1;
    }
    for ( at = 0; at < dlg->nctl; at++ ) {
        other = &dlg->ctl[at];
        if ( other->type == want && other->value == ctl->value && other->id == ctl->id ) {
            return at;
        }
    }
    return -1;
}

/* an option chosen, the focus going to it - or to its own field - and
   the dialog told */
static void radio_set( DLG *dlg, int index )
{
    int field = option_pair( dlg, index );

    *dlg->ctl[index].value = dlg->ctl[index].id;
    focus_to( dlg, field >= 0 ? field : index );
    if ( dlg->changed ) {
        dlg->changed( dlg, index );
    }
}

static int default_button( DLG *dlg )
{
    int index;

    if ( dlg->ctl[dlg->focus].type == CT_BUTTON ) {
        return dlg->focus;
    }
    for ( index = 0; index < dlg->nctl; index++ ) {
        if ( dlg->ctl[index].type == CT_BUTTON && dlg->ctl[index].is_default ) {
            return index;
        }
    }
    return -1;
}

static void move_focus( DLG *dlg, int step )
{
    int index = dlg->focus, tries;
    CTL *ctl;

    for ( tries = 0; tries < dlg->nctl; tries++ ) {
        index = (index + step + dlg->nctl) % dlg->nctl;
        ctl = &dlg->ctl[index];
        if ( !focusable( ctl ) ) {
            continue;
        }
        /* an option-button group is one stop: the one that is set, or
           its own field in its place */
        if ( ctl->type == CT_RADIO && (*ctl->value != ctl->id || option_pair( dlg, index ) >= 0) ) {
            continue;
        }
        if ( ctl->type == CT_EDIT && option_pair( dlg, index ) >= 0 && *ctl->value != ctl->id ) {
            continue;
        }
        focus_to( dlg, index );
        return;
    }
}

/* Where the focus stops for control "index": for an option button its
   group's chosen option, or that option's own field; for anything else
   the control itself.  A dialog opened with its focus on an option that
   is not chosen starts at the chosen one. */
static int group_stop( DLG *dlg, int index )
{
    CTL *ctl = &dlg->ctl[index], *other;
    int at, field;

    if ( ctl->type != CT_RADIO ) {
        return index;
    }
    for ( at = 0; at < dlg->nctl; at++ ) {
        other = &dlg->ctl[at];
        if ( other->type == CT_RADIO && other->value == ctl->value && other->id == *ctl->value
             && !other->off ) {
            field = option_pair( dlg, at );
            return field >= 0 ? field : at;
        }
    }
    return index;
}

/* Alt+letter, or the letter: the control whose label has it */
static int hot_jump( DLG *dlg, int letter )
{
    int index, target;
    CTL *ctl;

    for ( index = 0; index < dlg->nctl; index++ ) {
        ctl = &dlg->ctl[index];
        if ( ctl->text == NULL || ctl->type == CT_TEXT || scr_hotkey( ctl->text ) != letter ) {
            continue;
        }
        target = ctl->type == CT_LABEL ? label_target( dlg, index ) : index;
        if ( target < 0 || dlg->ctl[target].off ) {
            return 0;
        }
        ctl = &dlg->ctl[target];
        if ( ctl->type == CT_RADIO ) {
            radio_set( dlg, target );
            return 0;
        }
        if ( ctl->type == CT_EDIT && option_pair( dlg, target ) >= 0 ) {
            radio_set( dlg, option_pair( dlg, target ) );   /* an option's field: the option */
            return 0;
        }
        focus_to( dlg, target );
        if ( ctl->type == CT_CHECK ) {
            check_set( dlg, target, !*ctl->value );
        } else if ( ctl->type == CT_BUTTON ) {
            return target + 1;                  /* pressed */
        }
        return 0;
    }
    return 0;
}

/* where Home puts a field's caret: the start, or - UI_FIELD_PAST - the
   first character that is not a blank (the start when there is none) */
static int field_home( const char *text )
{
    int pos = 0;

    if ( ui_look.options & UI_FIELD_PAST ) {
        while ( text[pos] == ' ' ) {
            pos++;
        }
        if ( text[pos] == 0 ) {
            pos = 0;
        }
    }
    return pos;
}

/* a key in a field: 1 when the field took it.  With UI_FIELD_PAST the
   caret goes on past the end of the text, as far as a full field's
   would; out there Backspace only moves it back (a blank taken out, as
   6.22's HELP has it), to the start in an empty field, Del does
   nothing, and a letter typed comes after blanks up to it.  While
   typing over (scr_overtype) a letter takes the place of the one at
   the caret. */
static int edit_key( DLG *dlg, CTL *ctl, int key )
{
    int len = (int)str_len( ctl->buf ), before;
    int last = caret_last( ctl, len );

    switch ( key ) {
    case K_LEFT:
        ctl->fresh = 0;
        if ( ctl->caret > 0 ) {
            ctl->caret--;
        }
        return 1;
    case K_RIGHT:
        ctl->fresh = 0;
        if ( ctl->caret < last ) {
            ctl->caret++;
        }
        return 1;
    case K_HOME:
        ctl->fresh = 0;
        ctl->caret = field_home( ctl->buf );
        return 1;
    case K_END:
        ctl->fresh = 0;
        ctl->caret = len;
        return 1;
    case K_BS:
        if ( ctl->fresh ) {
            ctl->buf[0] = 0;
            ctl->caret = 0;
        } else if ( ctl->caret > len ) {
            ctl->caret = len == 0 ? 0 : ctl->caret - 1;
        } else if ( ctl->caret > 0 ) {
            mem_cpy( ctl->buf + ctl->caret - 1, ctl->buf + ctl->caret, (unsigned int)(len - ctl->caret + 1) );
            ctl->caret--;
        }
        ctl->fresh = 0;
        if ( dlg->changed ) {
            dlg->changed( dlg, (int)(ctl - dlg->ctl) );
        }
        return 1;
    case K_DEL:
        if ( ctl->fresh ) {
            ctl->buf[0] = 0;
            ctl->caret = 0;
        } else if ( ctl->caret < len ) {
            mem_cpy( ctl->buf + ctl->caret, ctl->buf + ctl->caret + 1, (unsigned int)(len - ctl->caret) );
        }
        ctl->fresh = 0;
        if ( dlg->changed ) {
            dlg->changed( dlg, (int)(ctl - dlg->ctl) );
        }
        return 1;
    }
    if ( key >= ' ' && key < 0x100 ) {
        if ( ctl->fresh ) {                     /* typing replaces what was offered */
            ctl->buf[0] = 0;
            ctl->caret = 0;
            len = 0;
        }
        ctl->fresh = 0;
        before = len > ctl->caret ? len : ctl->caret;   /* the text's length, blanks put up to the caret */
        if ( scr_overtyping() && ctl->caret < len ) {   /* typing over (Ins) */
            ctl->buf[ctl->caret++] = (char)key;
        } else if ( before < ctl->max - 1 ) {
            if ( ctl->caret > len ) {
                mem_set( ctl->buf + len, ' ', (unsigned int)(ctl->caret - len) );
                ctl->buf[ctl->caret] = 0;
                len = ctl->caret;
            }
            mem_cpy( ctl->buf + ctl->caret + 1, ctl->buf + ctl->caret, (unsigned int)(len - ctl->caret + 1) );
            ctl->buf[ctl->caret++] = (char)key;
        }
        if ( dlg->changed ) {
            dlg->changed( dlg, (int)(ctl - dlg->ctl) );
        }
        return 1;
    }
    return 0;
}

static int list_key( DLG *dlg, CTL *ctl, int key )
{
    int rows = ctl->height - 2, old = ctl->sel, index, letter;

    switch ( key ) {
    case K_UP:   ctl->sel--;         break;
    case K_DOWN: ctl->sel++;         break;
    case K_PGUP: ctl->sel -= rows - 1; break;
    case K_PGDN: ctl->sel += rows - 1; break;
    case K_HOME: ctl->sel = 0;       break;
    case K_END:  ctl->sel = ctl->count - 1; break;
    case K_LEFT:
    case K_RIGHT:
        if ( !(ui_look.options & UI_LIST_SIDEWAYS) ) {
            return 0;
        }
        ctl->sel += key == K_LEFT ? -1 : 1;
        break;
    default:
        if ( key < ' ' || key >= 0x100 || ctl->count == 0 ) {
            return 0;
        }
        /* a letter: the next entry that starts with it */
        letter = ch_upper( key );
        for ( index = 1; index <= ctl->count; index++ ) {
            int at = (ctl->sel + index) % ctl->count;
            const char *text = ctl->match ? ctl->match( dlg, at ) : ctl->item( dlg, at );
            if ( ui_look.options & UI_LIST_SKIP ) {
                while ( *text == ' ' || *text == '[' ) {
                    text++;
                }
            }
            if ( ch_upper( text[0] ) == letter
                 || (text[0] == '[' && ch_upper( text[1] ) == letter) ) {
                ctl->sel = at;
                break;
            }
        }
        break;
    }
    if ( ctl->sel >= ctl->count ) {
        ctl->sel = ctl->count - 1;
    }
    if ( ctl->sel < 0 ) {
        ctl->sel = 0;
    }
    if ( ctl->sel != old && dlg->changed ) {
        dlg->changed( dlg, (int)(ctl - dlg->ctl) );
    }
    return 1;
}

static int same_group( DLG *dlg, int index, CTL *ctl )
{
    return index >= 0 && index < dlg->nctl && dlg->ctl[index].type == CT_RADIO
           && dlg->ctl[index].value == ctl->value;
}

/* the next option button of the group, or the one before, chosen as the
   focus goes to it; past an end of the group it stops, or - with
   UI_RADIO_ROUND - it is the other end.  "from" is the option with the
   focus, or its own field. */
static void radio_step( DLG *dlg, int from, int step )
{
    CTL *ctl;
    int index;

    if ( dlg->ctl[from].type == CT_EDIT ) {
        from = option_pair( dlg, from );
    }
    ctl = &dlg->ctl[from];
    index = from + step;
    if ( !same_group( dlg, index, ctl ) ) {
        if ( !(ui_look.options & UI_RADIO_ROUND) ) {
            return;
        }
        index = from;
        while ( same_group( dlg, index - step, ctl ) ) {
            index -= step;
        }
    }
    radio_set( dlg, index );
}

/* ------------------------------------------------------------------ */
/* the arrows by where the controls are (UI_ARROWS_PLACE)              */
/* ------------------------------------------------------------------ */

/* a control the arrows weigh: one the focus goes to, or a picture
   (CT_CUSTOM), which stops them; a greyed one is passed over */
static int placed( const CTL *ctl )
{
    return !ctl->off && (takes_focus( ctl ) || ctl->type == CT_CUSTOM);
}

/* the rows a control covers: a list or a picture its height, the rest
   their row */
static int place_rows( const CTL *ctl )
{
    return (ctl->type == CT_LIST || ctl->type == CT_CUSTOM) && ctl->height > 1 ? ctl->height : 1;
}

/* The columns of the box a control covers for the arrows, as DOS 7's
   EDIT has them: a field, a list or a picture its width, a button its
   < >, a check box or an option button from its mark to the next
   control on its row (a list beside it, too) or the frame; and a label
   before the control on its row is the control's too. */
static void place_cols( DLG *dlg, int index, int *left, int *right )
{
    CTL *ctl = &dlg->ctl[index], *other;
    int at;

    *left = ctl->col;
    switch ( ctl->type ) {
    case CT_BUTTON:
        *right = ctl->col + button_width( ctl ) - 1;
        break;
    case CT_CHECK:
    case CT_RADIO:
        *right = dlg->cols - 2;
        for ( at = 0; at < dlg->nctl; at++ ) {
            other = &dlg->ctl[at];
            if ( at != index && placed( other ) && ctl->row >= other->row
                 && ctl->row < other->row + place_rows( other ) && other->col > ctl->col
                 && other->col <= *right ) {
                *right = other->col - 1;
            }
        }
        break;
    default:
        *right = ctl->col + ctl->width - 1;
        break;
    }
    for ( at = 0; at < index; at++ ) {
        other = &dlg->ctl[at];
        if ( other->type == CT_LABEL && other->row == ctl->row && other->col < *left
             && label_target( dlg, at ) == index ) {
            *left = other->col;
        }
    }
}

/* Up or Down: the nearest control above or below, by its top row, of
   those that share a column with this one - the first in the box's
   order on a tie.  An option group is not gone into from outside, nor a
   picture: there the focus stays. */
static void place_upright( DLG *dlg, int down )
{
    CTL *ctl;
    int index, left, right, from_left, from_right, dist, best = -1, best_dist = 0;
    int row = dlg->ctl[dlg->focus].row;

    place_cols( dlg, dlg->focus, &from_left, &from_right );
    for ( index = 0; index < dlg->nctl; index++ ) {
        ctl = &dlg->ctl[index];
        if ( index == dlg->focus || !placed( ctl ) ) {
            continue;
        }
        dist = down ? ctl->row - row : row - ctl->row;
        if ( dist <= 0 || (best >= 0 && dist >= best_dist) ) {
            continue;
        }
        place_cols( dlg, index, &left, &right );
        if ( right >= from_left && left <= from_right ) {
            best = index;
            best_dist = dist;
        }
    }
    if ( best >= 0 && dlg->ctl[best].type != CT_RADIO && dlg->ctl[best].type != CT_CUSTOM ) {
        focus_to( dlg, best );
    }
}

/* Left or Right: a button to the nearest button on its row, a list to
   the nearest list beside it.  An option button: to the nearest one of
   its group on its row, or - Up and Down - in its column, chosen. */
static void place_across( DLG *dlg, int key )
{
    CTL *from = &dlg->ctl[dlg->focus], *ctl;
    int index, dist, best = -1, best_dist = 0;
    int sign = key == K_RIGHT || key == K_DOWN ? 1 : -1, upright = key == K_UP || key == K_DOWN;

    for ( index = 0; index < dlg->nctl; index++ ) {
        ctl = &dlg->ctl[index];
        if ( index == dlg->focus || ctl->off || ctl->type != from->type ) {
            continue;
        }
        if ( from->type == CT_RADIO ) {
            if ( ctl->value != from->value || (upright ? ctl->col != from->col : ctl->row != from->row) ) {
                continue;
            }
        } else if ( from->type == CT_LIST ) {
            if ( ctl->row >= from->row + place_rows( from ) || from->row >= ctl->row + place_rows( ctl ) ) {
                continue;
            }
        } else if ( from->type != CT_BUTTON || ctl->row != from->row ) {
            continue;
        }
        dist = sign * (upright ? ctl->row - from->row : ctl->col - from->col);
        if ( dist > 0 && (best < 0 || dist < best_dist) ) {
            best = index;
            best_dist = dist;
        }
    }
    if ( best < 0 ) {
        return;
    }
    if ( from->type == CT_RADIO ) {
        radio_set( dlg, best );
    } else {
        focus_to( dlg, best );
    }
}

/* An arrow, Home or End that the focus's control has not taken: 1 when
   the rule answers it, moving the focus or not.  A field has taken Left,
   Right, Home and End, and a list all but Left and Right.  An option's
   own field keeps its group's keys. */
static int place_key( DLG *dlg, CTL *ctl, int key )
{
    int upright = key == K_UP || key == K_DOWN, across = key == K_LEFT || key == K_RIGHT;

    if ( !upright && !across && key != K_HOME && key != K_END ) {
        return 0;
    }
    if ( ctl->type == CT_EDIT && option_pair( dlg, dlg->focus ) >= 0 ) {
        return 0;
    }
    if ( ctl->type == CT_RADIO ) {
        if ( upright || across ) {
            place_across( dlg, key );
        }
    } else if ( upright ) {
        place_upright( dlg, key == K_DOWN );
    } else if ( across && (ctl->type == CT_BUTTON || ctl->type == CT_LIST) ) {
        place_across( dlg, key );
    }
    return 1;
}

/* a button pressed: what the dialog answers, or 0 to stay open */
static int press( DLG *dlg, int index )
{
    int answer;

    if ( dlg->ctl[index].id == ID_HELP && ui_look.help ) {
        ui_look.help( dlg );
        return 0;
    }
    if ( dlg->activate ) {
        answer = dlg->activate( dlg, index );
        if ( answer ) {
            return answer;
        }
        if ( dlg->ctl[index].id != ID_CANCEL ) {
            return 0;
        }
    }
    return dlg->ctl[index].id;
}

/* Enter: the list's own answer first, then the default button's */
static int enter_key( DLG *dlg )
{
    int answer, index;

    if ( dlg->ctl[dlg->focus].type == CT_LIST && dlg->activate ) {
        answer = dlg->activate( dlg, dlg->focus );
        if ( answer || default_button( dlg ) < 0 ) {
            return answer;
        }
    }
    index = default_button( dlg );
    return index >= 0 ? press( dlg, index ) : 0;
}

/* the control at a cell of the screen, or -1 */
static int ctl_at( DLG *dlg, int row, int col )
{
    int index, top, left, width;
    CTL *ctl;

    for ( index = 0; index < dlg->nctl; index++ ) {
        ctl = &dlg->ctl[index];
        top = dlg->top + ctl->row;
        left = dlg->left + ctl->col;
        switch ( ctl->type ) {
        case CT_LIST:
            if ( row >= top && row < top + ctl->height && col >= left && col < left + ctl->width ) {
                return index;
            }
            continue;
        case CT_EDIT:
            width = ctl->width;
            break;
        case CT_LABEL:
            width = scr_hotlen( ctl->text );
            break;
        case CT_CHECK:
        case CT_RADIO:
            width = scr_hotlen( ctl->text ) + 4;
            break;
        case CT_BUTTON:
            width = button_width( ctl );
            break;
        default:
            continue;
        }
        if ( row == top && col >= left && col < left + width ) {
            return index;
        }
    }
    return -1;
}

/* a press on a list: its arrows scroll it, an entry is chosen, and a
   double press on one is Enter */
static int list_mouse( DLG *dlg, CTL *ctl, int dbl )
{
    int top = dlg->top + ctl->row, left = dlg->left + ctl->col;
    int rows = ctl->height - 2, item;

    if ( mouse.col == left + ctl->width - 1 && ctl->count > rows ) {
        if ( ui_look.sbar_hit ) {
            switch ( ui_look.sbar_hit( top + 1, top + rows, mouse.col, ctl->top, rows, ctl->count,
                                       mouse.row ) ) {
            case SB_UP:   list_key( dlg, ctl, K_UP );   break;
            case SB_DOWN: list_key( dlg, ctl, K_DOWN ); break;
            case SB_PGUP: list_key( dlg, ctl, K_PGUP ); break;
            case SB_PGDN: list_key( dlg, ctl, K_PGDN ); break;
            }
        } else if ( mouse.row == top + 1 ) {
            list_key( dlg, ctl, K_UP );
        } else if ( mouse.row == top + rows ) {
            list_key( dlg, ctl, K_DOWN );
        }
        return 0;
    }
    if ( mouse.row <= top || mouse.row > top + rows ) {
        return 0;
    }
    item = ctl->top + (mouse.row - top - 1);
    if ( item >= ctl->count ) {
        return 0;
    }
    ctl->sel = item;
    /* told even when it was chosen already: a click is a choice, and an
       Open dialog, for one, answers it by filling in the name */
    if ( dlg->changed ) {
        dlg->changed( dlg, (int)(ctl - dlg->ctl) );
    }
    return dbl ? enter_key( dlg ) : 0;
}

/* the wheel in a dialog: the list under the pointer - or, the pointer on
   no list, the list that has the focus - moves its bar, WHEEL_LINES
   entries a notch */
static void dlg_wheel( DLG *dlg, int index )
{
    CTL *ctl;
    int steps = mouse.wheel * WHEEL_LINES, key = steps < 0 ? K_UP : K_DOWN;

    if ( index < 0 || dlg->ctl[index].type != CT_LIST ) {
        index = dlg->focus;
    }
    ctl = &dlg->ctl[index];
    if ( ctl->type != CT_LIST || ctl->off ) {
        return;
    }
    if ( steps < 0 ) {
        steps = -steps;
    }
    if ( steps > ctl->count ) {
        steps = ctl->count;                     /* more than that moves nothing more */
    }
    while ( steps-- > 0 ) {
        list_key( dlg, ctl, key );
    }
}

/* the mouse in a dialog: the answer, when it has one.  "armed" is the
   button a press went down on - it is pressed when the button is let go
   over it, as a button is */
static int dlg_mouse( DLG *dlg, int *armed )
{
    int index = ctl_at( dlg, mouse.row, mouse.col ), target, was;
    CTL *ctl;

    if ( mouse.kind == ME_WHEEL ) {
        dlg_wheel( dlg, index );
        return 0;
    }
    if ( mouse.kind == ME_UP ) {
        was = *armed;
        *armed = -1;
        return was >= 0 && index == was ? press( dlg, was ) : 0;
    }
    if ( mouse.kind == ME_DRAG || index < 0 ) {
        return 0;
    }
    ctl = &dlg->ctl[index];
    if ( ctl->type == CT_LABEL ) {              /* a label names what follows it */
        target = label_target( dlg, index );
        if ( target >= 0 && dlg->ctl[target].type == CT_EDIT && option_pair( dlg, target ) >= 0 ) {
            radio_set( dlg, option_pair( dlg, target ) );   /* an option's field: the option */
        } else if ( target >= 0 ) {
            focus_to( dlg, target );
        }
        return 0;
    }
    if ( ctl->off ) {                           /* greyed: not reached */
        return 0;
    }
    if ( ctl->type == CT_EDIT && option_pair( dlg, index ) >= 0 && *ctl->value != ctl->id ) {
        return 0;                               /* an option's field, the option not chosen */
    }
    dlg->focus = index;
    switch ( ctl->type ) {
    case CT_EDIT:
        ctl->fresh = 0;
        ctl->caret = ctl->scroll + mouse.col - (dlg->left + ctl->col);
        if ( ctl->caret > (int)str_len( ctl->buf ) ) {
            ctl->caret = (int)str_len( ctl->buf );
        }
        break;
    case CT_CHECK:
        check_set( dlg, index, !*ctl->value );
        break;
    case CT_RADIO:
        radio_set( dlg, index );
        break;
    case CT_LIST:
        return list_mouse( dlg, ctl, mouse.kind == ME_DOUBLE );
    case CT_BUTTON:
        *armed = index;
        break;
    }
    return 0;
}

int dlg_need_text( DLG *dlg, int ctl )
{
    int id = dlg->ctl[ctl].id;

    if ( id == ID_CANCEL ) {
        return ID_CANCEL;
    }
    if ( ((const char *)dlg->data)[0] == 0 ) {
        return 0;                               /* nothing to look for: stays open */
    }
    return id;
}

void dlg_start( DLG *dlg, CTL *ctl, int nctl, const char *title, int rows, int cols )
{
    mem_set( dlg, 0, sizeof( *dlg ) );
    dlg->title = title;
    dlg->rows = rows;
    dlg->cols = cols;
    dlg->ctl = ctl;
    dlg->nctl = nctl;
}

/* an Alt+letter is being answered: a box it opens - Alt still down - has
   its letters lit from the start (UI_HOT_ALT) */
static int alt_opens;

/* a dialog until it is answered: the button's id, or what "activate"
   says; Esc presses Cancel, or is ID_CANCEL in a box without one */
int dlg_run( DLG *dlg )
{
    int key, answer = 0, index, letter, armed = -1, on;
    CTL *ctl;

    if ( dlg->top == 0 ) {
        dlg->top = (scr_rows - dlg->rows) / 2;
        /* kept off the line above the menu bar, where there is one */
        if ( ui_look.menu_row && dlg->top <= ui_look.menu_row ) {
            dlg->top = scr_rows > dlg->rows ? 1 : 0;
        }
    }
    if ( dlg->left == 0 ) {
        dlg->left = (scr_cols - dlg->cols) / 2;
    }
    if ( !focusable( &dlg->ctl[dlg->focus] ) ) {
        dlg->focus = dlg->nctl - 1;
        move_focus( dlg, 1 );
    }
    focus_to( dlg, group_stop( dlg, dlg->focus ) );
    dlg->lit = alt_opens;
    dlg->entered = 0;
    alt_opens = 0;
    ui_push( dlg );
    while ( answer == 0 ) {
        /* said on every pass: a box opened from this dialog clears the
           hint as it closes */
        app_status( ui_look.dlg_hint );
        scr_cursor( 0, 0, CUR_HIDE );
        ui_redraw();
        if ( depth > UI_DEPTH ) {               /* not kept: drawn in front */
            dlg_draw( dlg );
        }
        scr_flush();
        key = key_get();
        if ( key_service( key ) ) {
            continue;
        }
        if ( key == K_MOUSE ) {
            answer = dlg_mouse( dlg, &armed );
            continue;
        }
        /* Ins (Shift+Ins is not it): typing over or inserting, where the
           program says Ins does so */
        if ( key == K_INS && ((ui_look.options & UI_INS_ANY)
                              || ((ui_look.options & UI_INS_FIELD)
                                  && dlg->ctl[dlg->focus].type == CT_EDIT)) ) {
            scr_overtype( !scr_overtyping() );
            continue;
        }
        /* Shift selects only in the program's own text: in a field, a
           list, a radio group or a row of buttons a moving key with
           Shift is the key alone */
        key &= ~K_SHIFT;
        /* Alt down in the box, by itself or with a letter: the box's
           letters are lit until it closes, as in 6.22's HELP */
        if ( key_alt_letter( key ) || (key == K_TICK && key_alt_held()) ) {
            dlg->lit = 1;
        }
        ctl = &dlg->ctl[dlg->focus];
        switch ( key ) {
        case K_ESC:
            for ( index = 0; index < dlg->nctl; index++ ) {
                if ( dlg->ctl[index].type == CT_BUTTON && dlg->ctl[index].id == ID_CANCEL ) {
                    answer = press( dlg, index );
                    break;
                }
            }
            if ( index == dlg->nctl ) {
                answer = ID_CANCEL;
            }
            continue;
        case K_F1:
            if ( ui_look.help ) {
                ui_look.help( dlg );
                continue;
            }
            break;
        case K_TAB:
            move_focus( dlg, 1 );
            continue;
        case K_SHTAB:
            move_focus( dlg, -1 );
            continue;
        case K_ENTER:
            dlg->entered = 1;                   /* for a box it opens */
            answer = enter_key( dlg );
            dlg->entered = 0;
            continue;
        case K_TICK:                            /* Alt down or up (SCR_ALT_TICK): */
        case K_ALTTAP:                          /* the letters drawn again */
            continue;
        }
        if ( ctl->type == CT_EDIT && edit_key( dlg, ctl, key ) ) {
            continue;
        }
        if ( ctl->type == CT_LIST && key != ' ' && list_key( dlg, ctl, key ) ) {
            continue;
        }
        if ( (ui_look.options & UI_ARROWS_PLACE) && place_key( dlg, ctl, key ) ) {
            continue;
        }
        /* an option's own field has taken Left and Right already */
        if ( ctl->type == CT_RADIO
             || (ctl->type == CT_EDIT && option_pair( dlg, dlg->focus ) >= 0) ) {
            if ( key == K_UP || key == K_LEFT ) {
                radio_step( dlg, dlg->focus, -1 );
                continue;
            }
            if ( key == K_DOWN || key == K_RIGHT ) {
                radio_step( dlg, dlg->focus, 1 );
                continue;
            }
        }
        if ( key == ' ' ) {
            if ( ctl->type == CT_CHECK ) {
                check_set( dlg, dlg->focus, !*ctl->value );
            } else if ( ctl->type == CT_BUTTON ) {
                answer = press( dlg, dlg->focus );
            } else if ( ctl->type == CT_LIST && dlg->activate && (ui_look.options & UI_SPACE_PICKS) ) {
                answer = dlg->activate( dlg, dlg->focus );
            }
            continue;
        }
        if ( ctl->type == CT_CHECK && (ui_look.options & UI_ARROWS_MARK)
             && (key == K_UP || key == K_LEFT || key == K_DOWN || key == K_RIGHT) ) {
            on = key == K_UP || key == K_LEFT;
            if ( (*ctl->value != 0) != on ) {
                check_set( dlg, dlg->focus, on );
            }
            continue;
        }
        if ( walks( ctl ) && (key == K_LEFT || key == K_UP) ) {
            move_focus( dlg, -1 );
            continue;
        }
        if ( walks( ctl ) && (key == K_RIGHT || key == K_DOWN) ) {
            move_focus( dlg, 1 );
            continue;
        }
        letter = key_alt_letter( key );
        if ( letter == 0 && key < 0x100 && ctl->type != CT_EDIT && ctl->type != CT_LIST ) {
            letter = ch_upper( key );
        }
        if ( letter ) {
            alt_opens = key_alt_letter( key ) != 0;
            index = hot_jump( dlg, letter );
            if ( index ) {
                answer = press( dlg, index - 1 );
            }
            alt_opens = 0;
        }
    }
    ui_pop();
    app_status( NULL );
    return answer;
}

/* ------------------------------------------------------------------ */
/* message boxes                                                       */
/* ------------------------------------------------------------------ */

/* a message box's button, UI_MSG_WIDE: its < > 8 apart, or further for
   a longer label */
static int msg_button( const char *label )
{
    int width = scr_hotlen( label ) + 4;

    return width < 8 ? 8 : width;
}

int ui_msg( const char *line1, const char *line2, int buttons, int help, const char *context )
{
    static char text[200];
    char fit[PATH_MAX];
    CTL ctl[5];
    DLG dlg;
    int width, len, nbtn = 0, index, col, total = 0, two, rule;
    int wide = (ui_look.options & UI_MSG_WIDE) != 0;
    unsigned int room = sizeof( text ), show;
    static const char *labels[4];
    static int ids[4];

    /* a path wider than the box's line, a blank short of each side, is
       shown by its end, the file's name, after "..." */
    show = (unsigned int)(scr_cols - 8) + 1;
    if ( show > sizeof( fit ) ) {
        show = sizeof( fit );
    }
    if ( (buttons & MB_PATH1) && line1 ) {
        str_cpy_tail( fit, line1, show );
        line1 = fit;
    } else if ( (buttons & MB_PATH2) && line2 ) {
        str_cpy_tail( fit, line2, show );
        line2 = fit;
    }
    buttons &= ~(MB_PATH1 | MB_PATH2);
    /* a first line too long for both is cut, and a short second line -
       the reason, or the question - is kept whole */
    if ( line2 && *line2 && str_len( line2 ) < sizeof( text ) / 2 ) {
        room -= str_len( line2 ) + 1;
    }
    str_cpyn( text, line1, room );
    if ( line2 && *line2 ) {
        str_catn( text, "\n", sizeof( text ) );
        str_catn( text, line2, sizeof( text ) );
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
    case MB_OKHELP:
        labels[0] = "OK";     ids[0] = ID_OK;
        labels[1] = "&Help";  ids[1] = ID_HELP;
        nbtn = 2;
        break;
    default:
        labels[0] = "OK";     ids[0] = ID_OK;
        nbtn = 1;
        break;
    }
    width = (int)str_len( line1 );
    len = line2 ? (int)str_len( line2 ) : 0;
    if ( len > width ) {
        width = len;
    }
    /* each button and two blanks beside it - or, UI_MSG_WIDE, the
       buttons 8 wide at least and 3 apart, 2 in from the sides */
    for ( index = 0; index < nbtn; index++ ) {
        total += wide ? msg_button( labels[index] ) + (index ? 3 : 0) : scr_hotlen( labels[index] ) + 6;
    }
    if ( total > width ) {
        width = total;
    }
    width += 6;
    if ( width > scr_cols - 4 ) {
        width = scr_cols - 4;
    }
    two = line2 && *line2;
    rule = (ui_look.options & UI_MSG_RULE) != 0;
    mem_set( ctl, 0, sizeof( ctl ) );
    mem_set( &dlg, 0, sizeof( dlg ) );
    ctl[0].type = CT_TEXT;
    ctl[0].row = 2;
    ctl[0].col = 1;
    ctl[0].width = width - 2;
    ctl[0].text = text;
    if ( rule ) {           /* after the buttons: the first is still control 1 */
        ctl[1 + nbtn].type = CT_RULE;
        ctl[1 + nbtn].row = two ? 5 : 4;
    }
    col = wide ? (width - total) / 2 : (width - total) / 2 + 1;
    for ( index = 0; index < nbtn; index++ ) {
        ctl[1 + index].type = CT_BUTTON;
        ctl[1 + index].row = (two ? 5 : 4) + rule;
        ctl[1 + index].col = col;
        ctl[1 + index].text = labels[index];
        ctl[1 + index].id = ids[index];
        ctl[1 + index].is_default = index == 0;
        if ( wide ) {
            ctl[1 + index].width = msg_button( labels[index] );
            col += ctl[1 + index].width + 3;
        } else {
            col += scr_hotlen( labels[index] ) + 6;
        }
    }
    dlg.rows = (two ? 7 : 6) + rule;
    dlg.cols = width;
    dlg.ctl = ctl;
    dlg.nctl = 1 + nbtn + rule;
    dlg.focus = 1;
    dlg.help = help;
    dlg.context = context;
    return dlg_run( &dlg );
}
