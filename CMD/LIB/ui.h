/*
 * UI.H - the menu bar, its menus, dialog boxes and message boxes
 * (CMD\LIB\UI.C), on SCR.C's screen: EDIT, HELP, PMD and DOSSHELL.
 * The engine is EDIT's; what a program does its own way is in its
 * UISTYLE, ui_look, which the program defines (its UI.C) beside its
 * menus.  One ui.obj serves scr.obj and scrg.obj alike: what a dialog
 * looks like on a graphics screen is the program's (UISTYLE's hooks).
 *
 * The program also gives the engine app_draw (the screen under the
 * dialogs), app_status (a hint in the status bar, NULL for none) and
 * app_can (a command can be chosen now).
 */
#ifndef UI_H
#define UI_H

#include "types.h"
#include "scr.h"

/* ------------------------------------------------------------------ */
/* menus                                                               */
/* ------------------------------------------------------------------ */
typedef struct {
    const char *text;           /* NULL: a separator */
    const char *keys;
    int         cmd;
    const char *hint;
    const char *help;           /* what F1 shows (UISTYLE's menu_help) */
} MITEM;

typedef struct {
    const char  *title;
    const MITEM *items;
    int          count;
    const char  *help;          /* what F1 shows (UISTYLE's menu_help) */
    int          width;         /* the pull-down's columns, frame and all,
                                   when more than its items need; 0: as
                                   many as they need */
} MENU;

void  menu_draw_bar( int selected, int show_hot );
int   menu_run( int key );          /* F10, Alt, Alt+letter -> a command or 0 */
void  menu_release( void );         /* UI_BAR_HOLD: the command is done */

/* ------------------------------------------------------------------ */
/* dialogs                                                             */
/* ------------------------------------------------------------------ */
enum { CT_LABEL, CT_EDIT, CT_CHECK, CT_RADIO, CT_LIST, CT_BUTTON, CT_TEXT,
       CT_RULE,                 /* a line right across the box */
       CT_BOX,                  /* a single-line frame inside it */
       CT_CUSTOM };             /* drawn by the control's "draw" */

struct DLG;
typedef struct CTL {
    int   type;
    int   row, col, width, height;  /* a button's width: 0 for its label and a
                                       blank each side between the < >, or
                                       the < > that far apart, the label in
                                       the middle */
    const char *text;       /* with '&' before the access key */
    int   id;               /* a button's answer, or a control's name */
    char *buf;              /* CT_EDIT */
    int   max, caret, scroll, fresh;
    int  *value;            /* CT_CHECK and CT_RADIO: *value, CT_RADIO: == id;
                               CT_EDIT, when set: the field is the own field
                               of the option of this group with its id - the
                               group's stop while that option is chosen, its
                               label greyed while the option is not */
    int   count;            /* CT_LIST */
    const char *(*item)( struct DLG *dlg, int index );
    int   sel, top;         /* sel -1: no entry chosen yet */
    int   is_default;       /* CT_BUTTON: Enter presses it */
    /* CT_LIST: what a typed letter looks at, when not what "item" shows */
    const char *(*match)( struct DLG *dlg, int index );
    void (*draw)( struct DLG *dlg, struct CTL *ctl );   /* CT_CUSTOM */
    int   off;              /* greyed: shown, not reached */
    int   hidden;           /* CT_EDIT: a password, shown as stars */
} CTL;

typedef struct DLG {
    const char *title;
    int   rows, cols;
    int   top, left;        /* 0: centered */
    CTL  *ctl;
    int   nctl;
    int   focus;
    int   help;             /* the help topic F1 and the Help button show */
    const char *context;    /* ...or the context, by name (UISTYLE's help) */
    void *data;
    /* changed: a control's value moved; activate: Enter on a list, or a
       button - return an id to close the dialog, 0 to stay.  Enter (or a
       double click) on a list calls activate for the list and, when that
       answers 0 and the dialog has a default button, again for the
       button: what the button does belongs in the button's call alone */
    void (*changed)( struct DLG *dlg, int ctl );
    int  (*activate)( struct DLG *dlg, int ctl );
    int   lit;              /* UI_HOT_ALT: the letters are lit (dlg_run's) */
    int   entered;          /* Enter's press is being answered (dlg_run's) */
} DLG;

int   dlg_run( DLG *dlg );
/* an "activate" for a box that looks for a text (DLG.data, a string):
   Cancel closes the box, and another button only once the text is not
   empty */
int   dlg_need_text( DLG *dlg, int ctl );
/* a dialog made ready: everything 0 but these */
void  dlg_start( DLG *dlg, CTL *ctl, int nctl, const char *title, int rows, int cols );
void  dlg_draw( DLG *dlg );
void  ui_push( DLG *dlg );          /* dialogs drawn over the program's screen */
void  ui_pop( void );
void  ui_redraw( void );            /* the whole screen, dialogs and all */
int   ui_depth( void );             /* dialogs open now */

/* ------------------------------------------------------------------ */
/* message boxes                                                       */
/* ------------------------------------------------------------------ */
#define MB_OK           1
#define MB_YESNO        2
#define MB_YESNOCANCEL  3
#define MB_OKCANCEL     4
#define MB_OKHELP       5
#define MB_PATH1        0x100   /* added to the buttons: the first line is a path, */
#define MB_PATH2        0x200   /* or the second - one too wide is shown by its end */
#define ID_OK           1
#define ID_CANCEL       2
#define ID_YES          3
#define ID_NO           4
#define ID_HELP         5

/* one or two lines and a row of buttons (MB_*): the button's ID_*;
   "help" and "context" go to the box's DLG */
int   ui_msg( const char *line1, const char *line2, int buttons, int help,
              const char *context );

/* ------------------------------------------------------------------ */
/* how a program's menus and dialogs differ from EDIT's                */
/* ------------------------------------------------------------------ */
#define UI_HELP_RIGHT    0x001  /* the last menu at the right end of the bar */
#define UI_PULL_AT_TITLE 0x002  /* a pull-down starts a column left of its title,
                                   not two */
#define UI_BAR_HOT_OFF   0x004  /* the bar's access keys unlit while a menu is
                                   pulled down */
#define UI_FRAME2        0x008  /* a dialog's frame is a double line */
#define UI_BUTTON_ENDS   0x010  /* the button Enter presses (the one with the
                                   focus, or the default) shows it in its
                                   < > alone - and under a box that Enter
                                   opened, the default does, as in 6.22 */
#define UI_MSG_RULE      0x020  /* a line across a message box, over its buttons */
#define UI_ARROWS_CHECKS 0x040  /* the arrows walk check boxes, as Tab does */
#define UI_SPACE_PICKS   0x080  /* Space on a list is the list's activate */
#define UI_LIST_SKIP     0x100  /* a letter typed in a list passes over blanks
                                   and '[' at an entry's start */
/* QBasic 1.1's dialog keys, which MS-DOS 6's HELP has (QBASIC /QHELP),
   each its own: */
#define UI_BUTTON_STILL  0x200  /* the arrows, Home and End do nothing on a
                                   button */
#define UI_ARROWS_MARK   0x400  /* Up or Left puts a check box's X in, Down
                                   or Right takes it out */
#define UI_RADIO_ROUND   0x800  /* option buttons go round their group */
#define UI_LIST_SIDEWAYS 0x1000 /* Left and Right are Up and Down in a list */
#define UI_FIELD_PAST    0x2000 /* Right goes past the end of a field's text,
                                   a letter typed there comes after blanks,
                                   and Backspace there moves back (to the
                                   start in an empty field); Home goes to
                                   the first character not a blank */
#define UI_HOT_ALT       0x4000 /* a dialog's letters show from when Alt goes
                                   down in it (SCR_ALT_TICK), or from an
                                   Alt+letter that opened it, until it
                                   closes; the bar's not at all while a
                                   dialog is up */
/* DOS 7's EDIT's dialog keys: */
#define UI_ARROWS_PLACE  0x8000 /* the arrows go by where the controls are:
                                   Up and Down to the nearest control above
                                   or below that shares a column, Left and
                                   Right along a row of buttons or option
                                   buttons and between lists side by side;
                                   a list keeps Up and Down, a field Left
                                   and Right, and Home and End do nothing
                                   elsewhere */
/* MS-DOS 6.22's HELP's look, and DOS 7's EDIT's: */
#define UI_BAR_INSET     0x10000    /* the first title a column further in */
#define UI_BAR_HOLD      0x20000    /* a command's title stays lit until
                                       menu_release, while its boxes are up */
#define UI_BAR_HOME      0x40000    /* the hidden cursor at 0,0 while the bar
                                       is active */
#define UI_BAR_CARET     0x80000    /* ...or on the title lit, or the item */
#define UI_FIELD_BOX     0x100000   /* a frame round each entry field */
#define UI_MSG_WIDE      0x200000   /* a message box's buttons 8 wide or more,
                                       3 apart, 2 in from the sides */
/* Ins: typing over or inserting (scr_overtype), one state with the
   program's own text; a field types over while it is on */
#define UI_INS_FIELD     0x400000   /* Ins in a field (6.22's HELP) */
#define UI_INS_ANY       0x800000   /* Ins on any part of a dialog (DOS 7's
                                       EDIT) */

/* a scroll bar's parts (UISTYLE's sbar_hit) */
enum { SB_NONE, SB_UP, SB_DOWN, SB_PGUP, SB_PGDN, SB_THUMB };

/* the program's colors that the engine draws with: where they are */
typedef struct {
    const uint8_t *menu, *menu_hot, *menu_sel, *menu_sel_hot, *menu_off;
    const uint8_t *dlg, *dlg_hot;
    const uint8_t *field, *field_sel;
    const uint8_t *button, *button_focus;
    const uint8_t *list_sel;        /* a list's chosen entry */
    const uint8_t *shadow;
} UICOLORS;

/* Each hook is NULL for EDIT's way. */
typedef struct {
    int            options;         /* UI_* */
    const MENU    *menus;           /* the menu bar, when "bar" is NULL */
    int            nmenus;
    int            menu_row;        /* the bar's line; a dialog is kept below
                                       it when it is not 0 */
    const char    *dlg_hint;        /* the status bar while a dialog is up */
    UICOLORS       colors;
    /* the menu bar, asked for afresh each time it is drawn or run */
    const MENU *(*bar)( int *count );
    /* a menu built at run time: its items and how many */
    int         (*items)( int menu, const MITEM **items );
    /* the status bar's hint while the menus are up, dressed */
    const char *(*menu_hint)( const char *hint );
    /* F1 in the menus: the item lit, or NULL and the menu */
    void        (*menu_help)( const MENU *menu, const MITEM *item );
    /* a mark before a menu item */
    int         (*checked)( int cmd );
    /* F1 in a dialog, and its Help button; NULL: no help */
    void        (*help)( DLG *dlg );
    /* a dialog's frame and title; a button; a check box or an option
       button, its mark and its label; what an entry field gets once its
       text is in; a list's scroll bar */
    void        (*frame)( int top, int left, int rows, int cols, const char *title );
    void        (*button)( int row, int col, const char *text, int focus );
    void        (*check)( int row, int col, int on, int radio, const char *text, int focus );
    void        (*field)( int row, int col, int width );
    void        (*sbar_draw)( int top, int bottom, int col, int first, int shown, int total );
    int         (*sbar_hit)( int top, int bottom, int col, int first, int shown, int total,
                             int row );     /* SB_* */
} UISTYLE;

extern const UISTYLE ui_look;       /* the program's */

/* the program's */
void  app_draw( void );
void  app_status( const char *text );
int   app_can( int cmd );

#endif
