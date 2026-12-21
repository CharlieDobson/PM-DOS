/*
 * TEXT.C - every word SETUP shows.
 *
 * The screens are laid out as MS-DOS 6.22 Setup's are, and the keys in
 * the status line are named as 6.22 named them, because people know
 * those.  The sentences are PM-DOS's own.
 *
 * In a help page a blank line ("\n\n") separates paragraphs and "* "
 * starts a bullet.  In a box '\n' ends a paragraph.
 */
#include "text.h"

/* ------------------------------------------------------------------ */
/* lines printed before the screen opens                               */
/* ------------------------------------------------------------------ */

#if !HALF32
const char TXFAR tx_need386[] = "PM-DOS needs an 80386 processor or newer.";
const char TXFAR tx_inwin[] =
    "Setup can't run while Windows is running. Quit Windows, and then run Setup again.";
const char TXFAR tx_onrmdos[] =
    "Setup can't run in a DOS window. Quit Windows, and then run Setup at the PM-DOS prompt.";
#endif
const char TXFAR tx_noinf[] =
    "Setup can't find SETUP.INF. Run Setup from the PM-DOS Setup disk.";
const char TXFAR tx_badinf[] = "SETUP.INF is damaged and can't be used.";
const char TXFAR tx_nomem[] = "There is not enough memory for Setup.";
const char TXFAR tx_badswitch[] = "Invalid switch - %s";
const char TXFAR tx_usage[] =
    "Installs PM-DOS on your computer.\r\n\r\n"
    "SETUP [/F] [/G]\r\n"
    "SETUP /W\r\n\r\n"
    "  /F  Puts PM-DOS on a floppy disk you can start the computer from.\r\n"
    "  /G  Does not make an Uninstall disk when Setup replaces another DOS.\r\n"
    "  /W  Adds the Windows support to PM-DOS, after Windows is installed.\r\n";

/* ------------------------------------------------------------------ */
/* the frame                                                           */
/* ------------------------------------------------------------------ */

const char TXFAR tx_title[] = "%s %s Setup";
const char TXFAR tx_title_floppy[] = "%s %s Setup for Floppy Disk";
#if !HALF32
const char TXFAR tx_title_uninst[] = "%s Uninstall";
#endif
const char TXFAR tx_help_title[] = "Setup Help";
const char TXFAR tx_complete[] = "% complete";

const char TXFAR tx_keys_welcome[] = "ENTER=Continue  F1=Help  F3=Exit  F7=Install to a Floppy Disk";
const char TXFAR tx_keys_ehx[] = "ENTER=Continue  F1=Help  F3=Exit";
const char TXFAR tx_keys_ehxp[] = "ENTER=Continue  F1=Help  F3=Exit  ESC=Previous Screen";
const char TXFAR tx_keys_ex[] = "ENTER=Continue  F3=Exit";
const char TXFAR tx_keys_e[] = "ENTER=Continue";
const char TXFAR tx_keys_retry[] = "ENTER=Retry  ESC=Skip  F3=Exit";
const char TXFAR tx_keys_help[] = "F3=Exit  ESC=Previous Screen";
const char TXFAR tx_keys_commit[] = "Y=Install PM-DOS  F3=Exit";

const char TXFAR tx_list_accept[] = "To accept the selection, press ENTER.";
const char TXFAR tx_list_change[] =
    "To change the selection, press the UP or DOWN ARROW key, and then press ENTER.";

const char TXFAR tx_exit_title[] = "Exiting Setup";
const char TXFAR tx_exit_text[] =
    "PM-DOS is not completely installed. If you exit Setup now, you will have "
    "to run Setup again to install PM-DOS.";
const char TXFAR tx_exit_f3[] = "To exit Setup, press F3.";
const char TXFAR tx_exit_esc[] = "To go back to Setup, press ESC.";

const char TXFAR tx_cannot_title[] = "Setup Cannot Continue";
const char TXFAR tx_leave_enter[] = "To exit Setup, press ENTER.";
const char TXFAR tx_checking[] = "Setup is checking your system configuration.";

/* ------------------------------------------------------------------ */
/* welcome                                                             */
/* ------------------------------------------------------------------ */

const char TXFAR tx_wel_1[] = "Welcome to Setup.";
const char TXFAR tx_wel_2[] = "Setup installs PM-DOS %s on this computer and gets it ready to run.";
const char TXFAR tx_wel_enter[] = "To install PM-DOS now, press ENTER.";
const char TXFAR tx_wel_f1[] = "To read about Setup before you go on, press F1.";
const char TXFAR tx_wel_f3[] = "To exit Setup without installing PM-DOS, press F3.";
const char TXFAR tx_note[] = "Note:";
const char TXFAR tx_wel_note[] =
    "If your files have not been backed up lately, back them up before you "
    "install. To do that, press F3 to exit Setup now, and then run your "
    "backup program.";
const char TXFAR tx_wel_last[] = "To continue Setup, press ENTER.";

const char TXFAR tx_h_using[] = "Using Setup";
const char TXFAR tx_h_using_text[] =
    "Setup does these things:\n\n"
    "* Looks at your computer's disks and settings.\n\n"
    "* Gets the hard disk ready for PM-DOS, if it needs to: sets up the free "
    "space and formats it.\n\n"
    "* Copies the PM-DOS files to the hard disk and writes CONFIG.SYS and "
    "AUTOEXEC.BAT.\n\n"
    "* Makes drive C: start PM-DOS.\n\n"
    "Where Setup shows a list, the highlighted line is the one ENTER takes. "
    "Press the UP or DOWN ARROW key to move the highlight.";

const char TXFAR tx_fl_confirm_title[] = "Install to Floppy Disk";
const char TXFAR tx_fl_confirm[] =
    "You have chosen to put PM-DOS on a floppy disk. To install PM-DOS on the "
    "hard disk instead, go back to the previous screen.";
const char TXFAR tx_fl_confirm_enter[] = "To put PM-DOS on a floppy disk, press ENTER.";
const char TXFAR tx_fl_confirm_esc[] = "To go back to the previous screen, press ESC.";
const char TXFAR tx_h_flconfirm[] = "Installing to a Floppy Disk";
const char TXFAR tx_h_flconfirm_text[] =
    "Setup can make a floppy disk that starts the computer and runs PM-DOS. "
    "Use it on a computer you don't want to install PM-DOS on, or to try "
    "PM-DOS out first.\n\n"
    "The disk holds PM-DOS itself and the commands that fit on it. The disk "
    "can be formatted or not; everything on it is erased.";

/* ------------------------------------------------------------------ */
/* the hard disk: the partitioning and the format are the 32-bit       */
/* half's alone                                                        */
/* ------------------------------------------------------------------ */

const char TXFAR tx_item_exit[] = "Exit Setup.";
#if HALF32
const char TXFAR tx_unal_1[] =
    "Setup needs to set up the unallocated space on your hard disk for "
    "PM-DOS. None of the files on the disk will be changed.";
const char TXFAR tx_unal_2[] = "To have Setup do this, choose the recommended option.";
const char TXFAR tx_unal_item[] = "Set up unallocated disk space (recommended).";
const char TXFAR tx_item_fdisk[] = "Exit Setup, to change the partitions with FDISK.";
const char TXFAR tx_h_unal[] = "Setting Up Unallocated Disk Space";
const char TXFAR tx_h_unal_text[] =
    "Space on a hard disk has to belong to a partition before DOS can use it. "
    "Setup makes one partition of the largest free area on the first hard disk "
    "and formats it. Partitions that are there already are left alone.\n\n"
    "To divide the disk some other way, choose the second option and run "
    "FDISK. When you are done, restart the computer from the Setup disk.";

const char TXFAR tx_restart_1[] = "Setup will now restart your computer.";
const char TXFAR tx_restart_2[] = "Leave Setup Disk 1 in drive A:.";
const char TXFAR tx_restart_2x[] = "Leave the Setup disk in its drive.";
const char TXFAR tx_restart_go[] = "To continue, press ENTER.";

const char TXFAR tx_fmt_head[] = "Formatting the Hard Disk";
const char TXFAR tx_fmt_text[] =
    "Setup is formatting the space set aside for PM-DOS. This can take a few "
    "minutes on a large disk.";
const char TXFAR tx_fmt_drive[] = "Formatting drive %c:";
const char TXFAR tx_fmt_pct[] = "%3d%% of the drive formatted";

const char TXFAR tx_raw_1[] =
    "Drive %c: is not formatted, so PM-DOS can't use it yet. Setup can format "
    "the drive, or you can exit Setup and format the drive yourself.";
const char TXFAR tx_raw_item[] = "Format drive %c: (recommended).";
const char TXFAR tx_h_raw[] = "Formatting the Drive";
const char TXFAR tx_h_raw_text[] =
    "A drive has to be formatted before files can be put on it. Formatting "
    "erases the drive. Setup formats the drive with the FAT file system that "
    "suits its size.";

const char TXFAR tx_inst_1[] =
    "Setup will install PM-DOS on drive %c:, which has %s free.";
const char TXFAR tx_inst_2[] =
    "To make room for PM-DOS, exit Setup and run the FDISK "
    "utility to change the partitions, and then start Setup again.";
const char TXFAR tx_inst_item[] = "Install PM-DOS on drive %c: (recommended).";
const char TXFAR tx_h_inst[] = "Choosing Where to Install";
const char TXFAR tx_h_inst_text[] =
    "PM-DOS installs on the first partition of the first hard disk, which is "
    "drive C: when PM-DOS starts.\n\n"
    "To give PM-DOS a partition of its own, or to make the partition bigger "
    "or smaller, choose the second option. At the prompt, run FDISK to change "
    "the partitions, and then restart the computer from the Setup disk.";
#endif

const char TXFAR tx_upg_1[] =
    "Setup has found %s on drive %c:. Setup will replace it with PM-DOS and "
    "keep your files.";
const char TXFAR tx_upg_2[] =
    "The old DOS files are moved to the %s directory. If you need the old DOS "
    "back, the Uninstall disk Setup makes puts those files back.";
const char TXFAR tx_upg_2g[] =
    "The old DOS files are moved to the %s directory.";
const char TXFAR tx_upg_item[] = "Replace %s with PM-DOS (recommended).";
const char TXFAR tx_h_upg[] = "Replacing Your DOS";
const char TXFAR tx_h_upg_text[] =
    "Setup moves the DOS commands that PM-DOS replaces into the OLD_DOS "
    "directory, and copies PM-DOS in their place. Commands PM-DOS has no "
    "version of stay where they are.\n\n"
    "Setup keeps your CONFIG.SYS and AUTOEXEC.BAT. Lines that load programs "
    "PM-DOS does the work of, such as HIMEM.SYS, EMM386.EXE and SMARTDRV, "
    "are turned into REM lines. The files as they were are saved in OLD_DOS.";

/* tx_re_1, tx_re_newer, tx_up_1 and tx_up_old are followed by tx_re_keep,
   or by tx_re_nocmd when Setup found no CMD.EXE to copy over (MAIN.C
   prepare_disk) */
const char TXFAR tx_re_1[] =
    "PM-DOS is already installed on drive %c:. Setup will copy this version's "
    "files over it.";
const char TXFAR tx_re_newer[] =
    "PM-DOS %s, a newer version than this one, is installed on drive %c:. "
    "Setup will copy this version's files over it.";
const char TXFAR tx_re_keep[] = "Your CONFIG.SYS and AUTOEXEC.BAT stay as they are.";
const char TXFAR tx_re_nocmd[] =
    "Setup can't find CMD.EXE on drive %c:, so Setup will put the PM-DOS "
    "commands in %s and name that directory in CONFIG.SYS and AUTOEXEC.BAT.";
const char TXFAR tx_re_item[] = "Reinstall PM-DOS (recommended).";
const char TXFAR tx_re_newer_item[] = "Reinstall PM-DOS.";
const char TXFAR tx_h_re[] = "Reinstalling PM-DOS";
const char TXFAR tx_h_re_text[] =
    "Setup replaces the PM-DOS files with the ones on the Setup disks and "
    "makes drive C: start PM-DOS again. Nothing else on the disk is changed.";

const char TXFAR tx_up_1[] =
    "PM-DOS %s is installed on drive %c:. Setup will upgrade it to PM-DOS "
    "%s.";
const char TXFAR tx_up_old[] =
    "An older version of PM-DOS is installed on drive %c:. Setup will upgrade "
    "it to PM-DOS %s.";
const char TXFAR tx_up_item[] = "Upgrade PM-DOS (recommended).";
const char TXFAR tx_h_up[] = "Upgrading PM-DOS";
const char TXFAR tx_h_up_text[] =
    "Setup replaces the PM-DOS files with the newer ones on the Setup disks "
    "and makes drive C: start PM-DOS again. Nothing else on the disk is "
    "changed.";

#if HALF32
const char TXFAR tx_cant_nodisk[] =
    "Setup can't find a hard disk in this computer. To put PM-DOS on a floppy "
    "disk, start Setup again and press F7 on the first screen.";
const char TXFAR tx_cant_full[] =
    "The first hard disk has no DOS partition and no free space for one. Run "
    "FDISK to make room, and then start Setup again.";
const char TXFAR tx_cant_part[] =
    "Setup could not write the partition table of the hard disk.";
const char TXFAR tx_cant_format[] =
    "Setup could not format drive %c:. The disk may be damaged.";
#else
const char TXFAR tx_cant_nodos[] =
    "Drive C: isn't ready for PM-DOS. To set up a new hard disk, start the "
    "computer from Setup Disk 1, and Setup will start by itself.";
#endif
const char TXFAR tx_cant_win9x[] =
    "Drive %c: has the MS-DOS that Windows 95 or Windows 98 starts from. "
    "Replacing that MS-DOS would stop Windows from starting, so Setup won't.";
const char TXFAR tx_cant_foreign[] =
    "Drive %c: is not a hard disk Setup can install on. A network drive or a "
    "CD-ROM drive can't be used.";
const char TXFAR tx_cant_space[] =
    "Drive %c: has %s free, and PM-DOS needs %s. Delete some files to make "
    "room, and then run Setup again.";
const char TXFAR tx_cant_boot[] =
    "Setup could not make drive %c: start PM-DOS.";

/* ------------------------------------------------------------------ */
/* disk compression (MAIN.C packed_page): the drive it was found on,   */
/* the program's name for the named ones, and drive C:                 */
/* ------------------------------------------------------------------ */

const char TXFAR tx_pk_named[] =
    "Drive %c: is compressed with %s, or holds a compressed drive. PM-DOS "
    "can't read compressed drives, so Setup won't install PM-DOS over the "
    "system on drive %c:.";
const char TXFAR tx_pk_named_x[] =
    "Drive %c: is compressed with %s, or holds a compressed drive. PM-DOS "
    "can't read compressed drives, so the files on that drive could not be "
    "used after an upgrade, and Setup won't upgrade the system on drive %c:.";
const char TXFAR tx_pk_other[] =
    "Drive %c: holds a compressed drive, or is run by a driver Setup doesn't "
    "know. PM-DOS can't read compressed drives, so Setup won't install PM-DOS "
    "over the system on drive %c:.";
const char TXFAR tx_pk_other_x[] =
    "Drive %c: holds a compressed drive, or is run by a driver Setup doesn't "
    "know. PM-DOS can't read compressed drives, so the files on that drive "
    "could not be used after an upgrade, and Setup won't upgrade the system "
    "on drive %c:.";
#if !HALF32
const char TXFAR tx_pk_16[] =
    "To format drive C: and install PM-DOS on the empty drive, start the "
    "computer from the PM-DOS Setup disk or CD, and Setup will offer to.";
#else
const char TXFAR tx_pk_2[] =
    "Setup can format drive %c: and install PM-DOS on the empty drive. "
    "Formatting erases every file on drive %c:, with any compressed drive "
    "kept there. To keep the files, exit Setup and copy the files to another "
    "disk first, or remove the compression with the program that made the "
    "compressed drive.";
const char TXFAR tx_pk_item[] = "Format drive %c: and install PM-DOS.";
const char TXFAR tx_pk_sure_title[] = "Format the Drive";
const char TXFAR tx_pk_sure[] =
    "Formatting erases every file on drive %c:. The files can't be brought "
    "back afterward.";
const char TXFAR tx_pk_sure_y[] = "To format drive %c:, press Y.";
const char TXFAR tx_pk_sure_esc[] = "To go back without formatting, press ESC.";
const char TXFAR tx_keys_pk_sure[] = "Y=Format  ESC=Previous Screen  F3=Exit";
const char TXFAR tx_h_pk[] = "Compressed Drives";
const char TXFAR tx_h_pk_text[] =
    "DoubleSpace, DriveSpace, Stacker, SuperStor and programs like them keep "
    "a compressed drive in one large file on another drive, and a driver of "
    "their own makes the compressed drive from that file. PM-DOS has no such "
    "drivers, so after an upgrade the files in a compressed drive could not "
    "be used.\n\n"
    "To keep those files, exit Setup and copy the files to another disk, or "
    "remove the compression with the program that made the compressed drive "
    "(DRVSPACE /UNCOMPRESS, for example). Then run Setup again.\n\n"
    "To start over on an empty drive, choose the first option. Setup formats "
    "drive C: and installs PM-DOS, and everything that was on drive C: is "
    "gone.";
#endif

/* ------------------------------------------------------------------ */
/* settings                                                            */
/* ------------------------------------------------------------------ */

const char TXFAR tx_set_1[] = "Setup will use the following system settings:";
const char TXFAR tx_set_date[] = "Date/Time:";
const char TXFAR tx_set_country[] = "Country:";
const char TXFAR tx_set_keyb[] = "Keyboard Layout:";
const char TXFAR tx_set_to[] = "Install To:";
const char TXFAR tx_set_ok[] = "The settings are correct.";
const char TXFAR tx_set_2[] = "If all the settings are correct, press ENTER.";
const char TXFAR tx_set_3[] =
    "To change a setting, press the UP or DOWN ARROW key to select it, and "
    "then press ENTER to see the choices.";
const char TXFAR tx_h_set[] = "Choosing System Settings";
const char TXFAR tx_h_set_text[] =
    "* Date/Time sets the computer's clock.\n\n"
    "* Country sets how PM-DOS writes dates, times and numbers, and the "
    "character set (code page) it uses.\n\n"
    "* Keyboard Layout sets which character each key types. The layout and the "
    "country have to share a code page.\n\n"
    "Setup writes the country and the keyboard layout into CONFIG.SYS and "
    "AUTOEXEC.BAT, so PM-DOS uses them every time it starts.";

const char TXFAR tx_ctry_1[] =
    "PM-DOS can use the date, time and number formats of many countries. "
    "Choose the country you want:";
const char TXFAR tx_h_ctry[] = "Choosing a Country";
const char TXFAR tx_h_ctry_text[] =
    "The country decides how dates, times and numbers look, and how names "
    "are sorted. It also chooses the code page, the set of characters "
    "PM-DOS uses.\n\n"
    "Setup adds a COUNTRY= line to CONFIG.SYS for any country but the United "
    "States. When the country's code page is not 437, the screen's own, "
    "Setup also adds DISPLAY.SYS to CONFIG.SYS and two MODE lines to "
    "AUTOEXEC.BAT, so the screen shows that code page's characters.";
const char TXFAR tx_kb_1[] =
    "PM-DOS supports the keyboard layouts of many countries. Choose the "
    "keyboard layout you want:";
const char TXFAR tx_h_kb[] = "Choosing a Keyboard Layout";
const char TXFAR tx_h_kb_text[] =
    "The layout decides which character each key types. Setup adds a KEYB "
    "line to AUTOEXEC.BAT for any layout but the United States one.\n\n"
    "With a layout loaded, CTRL+ALT+F1 switches to the United States layout "
    "and CTRL+ALT+F2 switches back.";
const char TXFAR tx_cp_title[] = "Code Page Incompatibility Error";
const char TXFAR tx_cp_kb[] =
    "The keyboard layout you chose can't be used with the country's code "
    "page. Choose a different keyboard layout.";
const char TXFAR tx_cp_ctry[] =
    "The country you chose can't be used with the keyboard layout's code "
    "page. Choose a different country, or change the keyboard layout first.";

const char TXFAR tx_dt_1[] = "Setup uses this date and time to set your computer's clock.";
const char TXFAR tx_dt_date[] = "System date:";
const char TXFAR tx_dt_time[] = "System time:";
const char TXFAR tx_dt_2[] = "If the date and time are correct, press ESC.";
const char TXFAR tx_dt_3[] =
    "If one of them is wrong, press the UP or DOWN ARROW key to reach it, type "
    "the correct value, and then press ENTER.";
const char TXFAR tx_h_date[] = "Setting the Date";
const char TXFAR tx_h_date_text[] =
    "Type the date in the form the country uses: %s. Use two digits for the "
    "year; 80 to 99 are 1980 to 1999, and 00 to 79 are 2000 to 2079.";
const char TXFAR tx_h_time[] = "Setting the Time";
const char TXFAR tx_h_time_text[] =
    "Type the time as hours and minutes on a 24-hour clock, with the "
    "separator the country uses: %s. For 2:30 in the afternoon, type 14%c30.";
const char TXFAR tx_baddate_title[] = "Invalid Date";
const char TXFAR tx_baddate[] = "Type the date in the form %s.";
const char TXFAR tx_badtime_title[] = "Invalid Time";
const char TXFAR tx_badtime[] = "Type the time in the form %s, on a 24-hour clock.";

const char TXFAR tx_dir_1[] = "Setup will put the PM-DOS files in the following directory:";
const char TXFAR tx_dir_2[] = "To put the files in this directory, press ENTER.";
const char TXFAR tx_dir_3[] =
    "To put them in another directory, type its path, and then press ENTER.";
const char TXFAR tx_h_dir[] = "Choosing the PM-DOS Directory";
const char TXFAR tx_h_dir_text[] =
    "The PM-DOS commands go in this directory on drive C:. Only the files "
    "PM-DOS starts from go in the root, so the directory can't be the root "
    "itself.\n\n"
    "Press the LEFT or RIGHT ARROW key to move in the path, BACKSPACE or DEL to "
    "remove a character, and type to add one.";
const char TXFAR tx_baddir_title[] = "ERROR";
const char TXFAR tx_baddir_1[] = "That is not a valid directory path.";
const char TXFAR tx_baddir_2[] = "Type a valid path, such as C:\\DOS.";
const char TXFAR tx_baddir_3[] = "Press ENTER to continue.";
const char TXFAR tx_mkdir_title[] = "Directory Creation Error";
const char TXFAR tx_mkdir[] =
    "Setup could not make the directory %s. Type a different path.";

/* ------------------------------------------------------------------ */
/* the optional parts (MAIN.C components_page)                         */
/* ------------------------------------------------------------------ */

const char TXFAR tx_comp_1[] = "Setup can install the following optional parts of PM-DOS:";
const char TXFAR tx_comp_net[] = "Networking:";
const char TXFAR tx_comp_win[] = "Windows support:";
const char TXFAR tx_comp_yes[] = "Install";
const char TXFAR tx_comp_no[] = "Don't install";
const char TXFAR tx_comp_ok[] = "Install the parts as listed.";
const char TXFAR tx_comp_2[] = "To install the parts as listed, press ENTER.";
const char TXFAR tx_comp_3[] =
    "To change a part, press the UP ARROW or DOWN ARROW key to select the "
    "part, and then press ENTER.";
const char TXFAR tx_h_comp[] = "Optional Parts";
const char TXFAR tx_h_comp_text[] =
    "Networking: TCP/IP and NetBEUI, network drives on Windows shares (NET "
    "USE), file sharing (SMBSRV), FTP, TELNET, WGET, SNTP and PING, and the "
    "network card drivers. Setup adds lines for the NE2000 card driver, TCP/IP "
    "and network drives to CONFIG.SYS. For another card, change the NE2000.SYS "
    "line; HELP TCPIP.SYS lists the card drivers.\n\n"
    "Windows support: PMDOS.386, which gives Windows PM-DOS's network drives "
    "and USB disks; UNDELETE.386, which keeps the files Windows deletes; and "
    "LRGDISK.386 with LRGSTAT.EXE, for IDE disks over 504MB. With Networking "
    "it also has PMNET.DRV, which shows share names in File Manager, and "
    "WINSOCK.DLL, which gives Windows programs PM-DOS's TCP/IP.\n\n"
    "The Windows support is listed only when Windows is on drive C:. To add "
    "the Windows support after Windows is installed, run SETUP /W.";

/* ------------------------------------------------------------------ */
/* Windows' settings (MAIN.C windows_page, WINCFG.C)                   */
/* ------------------------------------------------------------------ */

const char TXFAR tx_ws_1[] =
    "Setup can change the Windows settings in %s so that Windows works with "
    "PM-DOS:";
const char TXFAR tx_ws_2[] =
    "Setup keeps a copy of each file it changes, with the extension .PMD.";
const char TXFAR tx_ws_yes[] = "Change the Windows settings (recommended).";
const char TXFAR tx_ws_no[] = "Leave the Windows settings as they are.";
const char TXFAR tx_ws_only_yes[] = "Install the Windows support and change the settings.";
const char TXFAR tx_ws_only_no[] = "Install the Windows support, and leave the settings.";
const char TXFAR tx_ws_only_go[] = "Install the Windows support.";
const char TXFAR tx_ws_none[] =
    "The Windows settings in %s need no changes. Setup will copy the Windows "
    "support to %s.";
const char TXFAR tx_h_ws[] = "Windows Settings";
const char TXFAR tx_h_ws_text[] =
    "SYSTEM.INI gets device= lines for PMDOS.386 and UNDELETE.386.\n\n"
    "With Networking, the Windows for Workgroups network gets PMDOS.386 as its "
    "network card in place of the card's own driver, which can't share the "
    "card with PM-DOS. PROTOCOL.INI names the new card, and a NET START line "
    "in AUTOEXEC.BAT becomes a REM line. Microsoft TCP/IP-32 is removed: "
    "TCP/IP-32 can't share the card either, and Windows programs get TCP/IP "
    "from PM-DOS's WINSOCK.DLL. PMNET.DRV becomes Windows' network driver, or "
    "the second network beside the Windows for Workgroups network.\n\n"
    "Each file Setup changes is kept first with the extension .PMD, such as "
    "SYSTEM.PMD. To undo the changes, copy the .PMD files back.";
/* the changes, one line each: no longer than 56 */
const char TXFAR tx_wc_pmdos[] = "Load PMDOS.386, for network drives and USB disks.";
const char TXFAR tx_wc_undel[] = "Load UNDELETE.386, to keep the files Windows deletes.";
const char TXFAR tx_wc_card[] = "Make PMDOS.386 the network card of Windows.";
const char TXFAR tx_wc_card_no[] = "Leave the network cards: Windows names more than one.";
const char TXFAR tx_wc_tcpip[] = "Remove Microsoft TCP/IP-32; PM-DOS takes its place.";
const char TXFAR tx_wc_pmnet[] = "Load PMNET.DRV, to show share names in File Manager.";
const char TXFAR tx_wc_pmnet_no[] = "Leave out PMNET.DRV: another network has its place.";
const char TXFAR tx_wc_winsock[] = "Replace the WINSOCK.DLL in the Windows directory.";
const char TXFAR tx_wc_winsock_new[] = "Put PM-DOS's WINSOCK.DLL in the Windows directory.";
const char TXFAR tx_wc_sysbad[] = "Leave SYSTEM.INI: Setup can't read the whole file.";

/* SETUP /W: run by the 32-bit half, refused by the 16-bit half */
const char TXFAR tx_w_cant[] =
    "Setup could not make every change to the Windows settings. The files as "
    "they were are kept with the extension .PMD in the Windows directory.";
#if !HALF32
const char TXFAR tx_w_16[] =
    "SETUP /W adds the Windows support to PM-DOS. Start PM-DOS, and then run "
    "SETUP /W at the PM-DOS prompt.";
#else
const char TXFAR tx_w_nopm[] =
    "PM-DOS isn't installed on drive %c:. SETUP /W adds the Windows support "
    "to a PM-DOS that is installed. To install PM-DOS, run Setup without /W.";
const char TXFAR tx_w_nocmd[] =
    "Setup can't find CMD.EXE on drive %c:. To reinstall PM-DOS, run Setup "
    "without /W, and then run SETUP /W again.";
const char TXFAR tx_w_nowin[] =
    "Setup can't find Windows on drive %c:. Install Windows 3.1 or Windows "
    "for Workgroups 3.11 first, and then run SETUP /W again.";
const char TXFAR tx_w_again[] =
    "The Windows settings were not changed. To try again, run SETUP /W.";
const char TXFAR tx_w_done_title[] = "Windows Support Installed";
const char TXFAR tx_w_done[] = "The PM-DOS support for Windows is installed in %s.";
const char TXFAR tx_w_done_root[] =
    "The PM-DOS support for Windows is installed in the root of drive %c:.";
const char TXFAR tx_w_done_enter[] =
    "To go back to the prompt, press ENTER. Windows uses the changes the next "
    "time Windows starts.";
#endif

/* ------------------------------------------------------------------ */
/* the Uninstall disk and the last question                            */
/* ------------------------------------------------------------------ */

const char TXFAR tx_ud_1[] =
    "Setup will now make an Uninstall disk. If PM-DOS doesn't work out on "
    "this computer, starting the computer from the Uninstall disk puts your "
    "old DOS back.";
const char TXFAR tx_ud_label[] = "Label a floppy disk as follows:";
const char TXFAR tx_ud_name[] = "UNINSTALL";
const char TXFAR tx_ud_2[] =
    "The disk can be formatted or not. Everything on the disk will be erased.";
const char TXFAR tx_ud_3[] = "When the disk is labeled, press ENTER.";
const char TXFAR tx_ud_insert[] = "Put the disk labeled %s in drive %c:.";
const char TXFAR tx_ud_erase[] = "Everything on the disk will be erased.";
const char TXFAR tx_ud_ready[] = "When you are ready, press ENTER.";
const char TXFAR tx_ud_write[] = "Setup is making the Uninstall disk.";
const char TXFAR tx_ud_skip[] = "To go on without an Uninstall disk, press ESC.";
const char TXFAR tx_h_ud[] = "The Uninstall Disk";
const char TXFAR tx_h_ud_text[] =
    "The Uninstall disk starts your old DOS from the floppy and puts it back "
    "on drive C:: the DOS commands from OLD_DOS, the old CONFIG.SYS and "
    "AUTOEXEC.BAT, and the old boot sector. PM-DOS is removed.\n\n"
    "Keep the disk until you are sure PM-DOS works on this computer. To skip "
    "the disk, run SETUP /G.";
const char TXFAR tx_bad_setupdisk[] = "This is a Setup disk. Please use another disk.";
const char TXFAR tx_bad_disk[] = "This disk can't be used. Please use another disk.";
const char TXFAR tx_bad_room[] = "There isn't enough space on this disk.";
const char TXFAR tx_bad_wp[] = "The disk in drive %c: is write-protected. Use one that isn't.";
const char TXFAR tx_error_title[] = "ERROR";

const char TXFAR tx_commit_title[] = "Ready to Install";
const char TXFAR tx_commit[] =
    "Setup is ready to install PM-DOS. From here on, Setup changes the files "
    "on drive %c:.";
const char TXFAR tx_commit_y[] = "To install PM-DOS, press Y.";
const char TXFAR tx_commit_f3[] = "To exit Setup without changing anything, press F3.";

/* ------------------------------------------------------------------ */
/* copying                                                             */
/* ------------------------------------------------------------------ */

const char TXFAR tx_copying[] = "Setup is copying the PM-DOS files.";
const char TXFAR tx_copying_fl[] = "Please wait while Setup copies the files.";
const char TXFAR tx_reading[] = "Reading  ";
const char TXFAR tx_writing[] = "Writing  ";
const char TXFAR tx_insert_1[] = "Please put the following disk in drive %c:";
const char TXFAR tx_insert_3[] = "When you are ready to continue, press ENTER.";
const char TXFAR tx_cperr_title[] = "SETUP ERROR DETECTED";
const char TXFAR tx_cperr_read[] = "Setup could not read the file %s.";
const char TXFAR tx_cperr_write[] = "Setup could not write the file %s.";
const char TXFAR tx_cperr_retry[] = "To try again, press ENTER.";
const char TXFAR tx_cperr_skip[] = "To skip this file, press ESC.";
const char TXFAR tx_cperr_need[] = "PM-DOS can't start without this file.";
const char TXFAR tx_keys_retry_x[] = "ENTER=Retry  F3=Exit";
const char TXFAR tx_copy_part[] = "Setup could not copy all of the PM-DOS files.";
const char TXFAR tx_copy_names[] = "Files not copied: %s.";
const char TXFAR tx_more[] = "%d more";
const char TXFAR tx_copy_again[] =
    "Once PM-DOS starts, run Setup again to copy the missing files.";
const char TXFAR tx_wp_title[] = "DISK WRITE ERROR";
const char TXFAR tx_remove[] = "Remove any disks from your floppy disk drives, and then press ENTER.";
const char TXFAR tx_formatting_fl[] = "Formatting the disk. Please wait.";

/* ------------------------------------------------------------------ */
/* the end                                                             */
/* ------------------------------------------------------------------ */

const char TXFAR tx_done_title[] = "PM-DOS Setup Complete";
const char TXFAR tx_done_1[] = "PM-DOS %s is installed on your computer.";
const char TXFAR tx_done_part[] = "PM-DOS %s is not completely installed.";
const char TXFAR tx_done_steps[] =
    "Once PM-DOS starts, finish the install as the notes before this one said.";
const char TXFAR tx_done_undo[] =
    "If PM-DOS does not start properly, start the computer from the Uninstall "
    "disk to put your old DOS back.";
const char TXFAR tx_cant_cfg[] = "Setup could not write %s.";
/* what to do about a file Setup could not write: the PM-DOS directory,
   the drive, and the line or lines the file needs */
const char TXFAR tx_fix_cfg[] =
    "Once PM-DOS starts, type %s\\EDIT %c:\\CONFIG.SYS and make "
    "SHELL=%s\\CMD.EXE /P the only SHELL= line in the file.";
const char TXFAR tx_fix_net[] = "For Networking, add the lines %s as well.";
const char TXFAR tx_fix_net_only[] =
    "Once PM-DOS starts, type %s\\EDIT %c:\\CONFIG.SYS and add the lines %s, "
    "which Networking needs.";
const char TXFAR tx_fix_path[] =
    "Once PM-DOS starts, type %s\\EDIT %c:\\AUTOEXEC.BAT and add %s to the "
    "PATH line.";
const char TXFAR tx_fix_path_new[] =
    "Once PM-DOS starts, type %s\\EDIT %c:\\AUTOEXEC.BAT and add the line "
    "PATH %s.";
const char TXFAR tx_fix_nls[] =
    "Once PM-DOS starts, run Setup again to change the country or keyboard "
    "layout.";
/* ...and when Setup could save the lines in the PM-DOS directory: the
   file saved, twice, and the file it belongs in */
const char TXFAR tx_fix_saved[] =
    "Setup saved the lines it meant to write in %s. Once PM-DOS starts, "
    "type COPY %s %s.";
const char TXFAR tx_done_old[] =
    "Your old CONFIG.SYS and AUTOEXEC.BAT are saved in %s as CONFIG.DAT "
    "and AUTOEXEC.DAT.";
const char TXFAR tx_done_win[] =
    "Setup changed the Windows settings. The files as they were are kept as "
    "%s.";
const char TXFAR tx_and[] = " and ";
const char TXFAR tx_done_enter[] = "To restart your computer with PM-DOS, press ENTER.";
const char TXFAR tx_done_help[] = "To read about the PM-DOS commands, type HELP at the prompt.";
const char TXFAR tx_fl_done[] = "Setup has finished making the PM-DOS startup disk.";
const char TXFAR tx_fl_part[] =
    "The PM-DOS startup disk is not complete. To make the disk again, run "
    "SETUP /F.";
const char TXFAR tx_fl_again[] =
    "To make the startup disk again, run SETUP /F, with another floppy disk "
    "if this one has errors.";
const char TXFAR tx_fl_drive_1[] = "Choose the floppy disk drive to put PM-DOS on:";
const char TXFAR tx_fl_drive_item[] = "Drive %c";
const char TXFAR tx_h_fldrive[] = "Choosing a Floppy Disk Drive";
const char TXFAR tx_h_fldrive_text[] =
    "To start a computer from the disk, use the drive the computer starts "
    "from, which is nearly always drive A:.";
const char TXFAR tx_fl_label_1[] =
    "Setup will make a floppy disk you can start the computer from and run "
    "PM-DOS on. The disk can be formatted or not.";
const char TXFAR tx_fl_label_name[] = "STARTUP";
const char TXFAR tx_h_flset[] = "Settings for a Floppy Disk";
const char TXFAR tx_h_flset_text[] =
    "* Date/Time sets the computer's clock.\n\n"
    "* Install To is the drive the startup disk is made in.";

/* ------------------------------------------------------------------ */
/* UNINSTAL: the 16-bit half's alone                                   */
/* ------------------------------------------------------------------ */

#if !HALF32
const char TXFAR tx_un_1[] =
    "Uninstall puts back the DOS that was on drive %c: before PM-DOS was "
    "installed. PM-DOS is removed from the drive, and your old CONFIG.SYS and "
    "AUTOEXEC.BAT come back.";
const char TXFAR tx_un_enter[] = "To put back your old DOS, press ENTER.";
const char TXFAR tx_un_f3[] = "To exit without changing anything, press F3.";
const char TXFAR tx_un_working[] = "Uninstall is putting back your old DOS.";
const char TXFAR tx_un_done[] =
    "Your old DOS is back on drive %c:. Remove the Uninstall disk, and then "
    "press ENTER to restart the computer.";
const char TXFAR tx_un_nodata[] =
    "This Uninstall disk does not belong to the PM-DOS on drive %c:, or "
    "%s is missing, so the old DOS can't be put back.";
const char TXFAR tx_un_failed[] =
    "Uninstall could not finish. %s";
const char TXFAR tx_h_un[] = "Uninstalling PM-DOS";
const char TXFAR tx_h_un_text[] =
    "Uninstall deletes the PM-DOS files from drive C:, moves the old DOS "
    "commands back from OLD_DOS into their directory, puts back the old "
    "CONFIG.SYS and AUTOEXEC.BAT, and writes the old boot sector.\n\n"
    "Files you made or changed since PM-DOS was installed are not touched.";
#endif
