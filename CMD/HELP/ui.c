/*
 * UI.C - HELP's menus and its ui_look.  The menu bar, the menus,
 * dialog boxes and message boxes are CMD\LIB\UI.C's (UI.H), EDIT's
 * machinery shared with EDIT, PMD and DOSSHELL.  HELP's way, as the
 * original has it: the Help menu at the right-hand end of the bar, the
 * bar's access keys unlit while a menu is pulled down, a pull-down a
 * column nearer its title, "F1=Help" before each menu hint, dialogs with
 * double-line frames, the button Enter presses showing it in its < >
 * alone, a rule above a message box's buttons, and F1 on a menu item or
 * in a dialog
 * showing that item's or dialog's help topic in a box (help_show).
 * The keys in a dialog are the original's, which are QBasic 1.1's (MS-DOS
 * 6's HELP is QBASIC /QHELP), measured on 6.22: the arrows, Home and End
 * do nothing on a button; Up or Left puts a check box's X in, Down or
 * Right takes it out; option buttons go round their group; Right goes
 * past the end of a field's text; a box's letters come on when Alt goes
 * down in it, or with the Alt+letter that opened it, and stay on until
 * the box closes.
 */
#include "help.h"

/* ------------------------------------------------------------------ */
/* the menus                                                           */
/* ------------------------------------------------------------------ */

static const MITEM file_items[] = {
    { "&Print...",   "",   CMD_PRINT,  "Prints the topic shown",            CTX_PRINT_CMD },
    { "E&xit",       "",   CMD_EXIT,   "Leaves PM-DOS Help",                CTX_EXIT_CMD }
};

static const MITEM search_items[] = {
    { "&Find...",          "",   CMD_FIND,   "Looks for some text in every topic", CTX_FIND_CMD },
    { "&Repeat Last Find", "F3", CMD_REPEAT, "Looks for the same text again",      CTX_REPEAT_CMD }
};

static const MITEM help_items[] = {
    { "&How to Use PM-DOS Help", "", CMD_HOWTO, "How to find your way round PM-DOS Help", CTX_HOWTO_CMD },
    { "&About...",               "", CMD_ABOUT, "The version of PM-DOS Help",             CTX_ABOUT_CMD }
};

static const MENU menus[] = {
    { "&File",   file_items,   sizeof( file_items ) / sizeof( MITEM ),   CTX_MENU_FILE },
    { "&Search", search_items, sizeof( search_items ) / sizeof( MITEM ), CTX_MENU_SEARCH },
    { "&Help",   help_items,   sizeof( help_items ) / sizeof( MITEM ),   CTX_MENU_HELP }
};
#define NMENUS  (int)(sizeof( menus ) / sizeof( MENU ))

/* "F1=Help | hint" on the status bar while a menu is open */
static const char *menu_hint( const char *hint )
{
    static char text[100];

    str_cpy( text, "F1=Help \xB3 " );
    str_catn( text, hint, sizeof( text ) );
    return text;
}

/* F1 in the menus: the item's topic, or the menu's */
static void menu_help( const MENU *menu, const MITEM *item )
{
    help_show( item ? item->help : menu->help );
}

/* F1 in a dialog, and its Help button */
static void dialog_help( DLG *dlg )
{
    help_show( dlg->context );
}

const UISTYLE ui_look = {
    UI_HELP_RIGHT | UI_PULL_AT_TITLE | UI_BAR_HOT_OFF | UI_FRAME2 | UI_BUTTON_ENDS | UI_MSG_RULE
    | UI_BUTTON_STILL | UI_ARROWS_MARK | UI_RADIO_ROUND | UI_LIST_SIDEWAYS | UI_FIELD_PAST | UI_HOT_ALT,
    menus, NMENUS, 0,
    "F1=Help   Enter=Execute   Esc=Cancel   Tab=Next Field   Arrow=Next Item",
    { &pal.menu, &pal.menu_hot, &pal.menu_sel, &pal.menu_sel_hot, &pal.menu_off,
      &pal.dlg, &pal.dlg_hot, &pal.field, &pal.field_sel, &pal.button, &pal.button_focus,
      &pal.menu_sel, &pal.shadow },
    NULL,                               /* bar */
    NULL,                               /* items */
    menu_hint,
    menu_help,
    NULL,                               /* checked */
    dialog_help
};

/* ------------------------------------------------------------------ */
/* message boxes                                                       */
/* ------------------------------------------------------------------ */

int msg_box2( const char *line1, const char *line2, int buttons, const char *help )
{
    return ui_msg( line1, line2, buttons, 0, help );
}

int msg_box( const char *text, int buttons, const char *help )
{
    return msg_box2( text, NULL, buttons, help );
}
