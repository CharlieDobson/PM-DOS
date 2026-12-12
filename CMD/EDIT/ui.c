/*
 * UI.C - EDIT's menus and its ui_look.  The menu bar, the menus,
 * dialog boxes and message boxes are CMD\LIB\UI.C's (UI.H), which
 * began as this file and is shared with HELP, PMD and DOSSHELL.  The
 * model is DOS 7's EDIT, measured there: the bar's first title in
 * column 3, its letters unlit while a menu is pulled down and the
 * hidden cursor on the title or item lit; in a dialog the arrows go by
 * where the controls are (UI_ARROWS_PLACE), and Ins anywhere in it
 * switches typing over, the editor's state (UI_INS_ANY).  ui_look also
 * builds the View menu's list of open files.
 */
#include "edit.h"

/* ------------------------------------------------------------------ */
/* the menus                                                           */
/* ------------------------------------------------------------------ */

static const MITEM file_items[] = {
    { "&New",        "",        CMD_NEW,    "Starts a new, empty file" },
    { "&Open...",    "",        CMD_OPEN,   "Opens a file from a disk" },
    { "&Save",       "",        CMD_SAVE,   "Saves the file under its own name" },
    { "Save &As...", "",        CMD_SAVEAS, "Saves the file under a name you choose" },
    { "&Close",      "",        CMD_CLOSE,  "Closes the file" },
    { NULL,          NULL,      0,          NULL },
    { "&Print...",   "",        CMD_PRINT,  "Prints the file, or the selected text" },
    { NULL,          NULL,      0,          NULL },
    { "E&xit",       "",        CMD_EXIT,   "Leaves the editor" }
};

static const MITEM edit_items[] = {
    { "Cu&t",        "Shift+Del", CMD_CUT,   "Moves the selected text to the clipboard" },
    { "&Copy",       "Ctrl+Ins",  CMD_COPY,  "Copies the selected text to the clipboard" },
    { "&Paste",      "Shift+Ins", CMD_PASTE, "Puts the clipboard's text in at the cursor" },
    { "Cl&ear",      "Del",       CMD_CLEAR, "Deletes the selected text" }
};

static const MITEM search_items[] = {
    { "&Find...",          "",   CMD_FIND,    "Looks for some text" },
    { "Repeat &Last Find", "F3", CMD_REPEAT,  "Looks for the same text again" },
    { "&Replace...",       "",   CMD_REPLACE, "Looks for some text and changes it" }
};

static const MITEM view_items[] = {
    { "&Split Window",  "Ctrl+F6", CMD_SPLIT,    "Shows two windows, or goes back to one" },
    { "Si&ze Window",   "Ctrl+F8", CMD_SIZE,     "Moves the line between the two windows" },
    { "&Close Window",  "Ctrl+F4", CMD_CLOSEWIN, "Closes the window" },
    { "&Output Screen", "F4",      CMD_OUTPUT,   "Shows the screen from before the editor" }
};

static const MITEM options_items[] = {
    { "&Settings...", "", CMD_SETTINGS, "Tab stops and the printer port" },
    { "&Colors...",   "", CMD_COLORS,   "The colors of the text and the screen" }
};

static const MITEM help_items[] = {
    { "&Commands...", "F1", CMD_HELPCMDS, "How to use the editor" },
    { "&About...",    "",   CMD_ABOUT,    "The editor's version" }
};

static const MENU menus[] = {
    { "&File",    file_items,    sizeof( file_items ) / sizeof( MITEM ) },
    { "&Edit",    edit_items,    sizeof( edit_items ) / sizeof( MITEM ) },
    { "&Search",  search_items,  sizeof( search_items ) / sizeof( MITEM ) },
    { "&View",    view_items,    sizeof( view_items ) / sizeof( MITEM ) },
    { "&Options", options_items, sizeof( options_items ) / sizeof( MITEM ) },
    { "&Help",    help_items,    sizeof( help_items ) / sizeof( MITEM ) }
};
#define NMENUS  (int)(sizeof( menus ) / sizeof( MENU ))

/* the View menu ends with the open files: "&1 NAME" */
static char   doc_texts[MAX_DOCS][40];
static MITEM  items_buf[24];

/* the items of menu "menu", the View menu's open files included */
static int menu_items( int menu, const MITEM **items )
{
    int count = menus[menu].count, index;

    if ( menu != 3 ) {
        *items = menus[menu].items;
        return count;
    }
    mem_cpy( items_buf, view_items, sizeof( view_items ) );
    if ( ndocs ) {
        items_buf[count].text = NULL;
        count++;
    }
    for ( index = 0; index < ndocs; index++ ) {
        doc_texts[index][0] = '&';
        doc_texts[index][1] = (char)('1' + index);
        doc_texts[index][2] = ' ';
        str_cpyn( doc_texts[index] + 3, docs[index]->name, sizeof( doc_texts[index] ) - 3 );
        items_buf[count].text = doc_texts[index];
        items_buf[count].keys = "";
        items_buf[count].cmd = CMD_DOC1 + index;
        items_buf[count].hint = "Brings this file to the front";
        count++;
    }
    *items = items_buf;
    return count;
}

/* F1 in a dialog, and its Help button */
static void dialog_help( DLG *dlg )
{
    help_show( dlg->help );
}

const UISTYLE ui_look = {
    UI_BAR_INSET | UI_BAR_HOT_OFF | UI_BAR_CARET | UI_ARROWS_PLACE | UI_INS_ANY,
    menus, NMENUS, 0,
    "F1=Help   Enter=Execute   Esc=Cancel   Tab=Next Field   Arrow=Next Item",
    { &pal.menu, &pal.menu_hot, &pal.menu_sel, &pal.menu_sel_hot, &pal.menu_off,
      &pal.dlg, &pal.dlg_hot, &pal.field, &pal.field_sel, &pal.button, &pal.button_focus,
      &pal.menu_sel, &pal.shadow },
    NULL,                               /* bar */
    menu_items,
    NULL,                               /* menu_hint */
    NULL,                               /* menu_help */
    NULL,                               /* checked */
    dialog_help
};

/* ------------------------------------------------------------------ */
/* message boxes                                                       */
/* ------------------------------------------------------------------ */

int msg_box2( const char *line1, const char *line2, int buttons )
{
    return ui_msg( line1, line2, buttons, HELP_INDEX, NULL );
}

int msg_box( const char *text, int buttons )
{
    return msg_box2( text, NULL, buttons );
}
