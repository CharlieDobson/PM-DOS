/*
 * TEXT.H - the words SETUP shows (TEXT.C).  Made from TEXT.C: every
 * "const char TXFAR tx_name[]" there has its line here.
 *
 * THE WORDS ARE FAR DATA IN THE 16-BIT HALF.  A large-model program has
 * one near data segment, DGROUP, of 64K: the stack, every static and
 * the C library's own data.  The words in it left Setup 192 bytes in
 * 0.72.  As far data they are a segment of their own (TEXT.C's, which
 * it can fill to 64K), and new words never take room from DGROUP.  Every
 * pointer of a large-model program is far already, so nothing that
 * uses a word changes.  In the 32-bit half TXFAR is nothing.
 *
 * THE WORDS ONLY ONE HALF SHOWS are in that half alone (HALF32, PLAT.H):
 * the partitioning, the format and SETUP /W in the 32-bit half, the
 * Uninstall program and the MS-DOS-only refusals in the 16-bit half.
 * A word used in the half that lacks it does not compile.
 */
#ifndef TEXT_H
#define TEXT_H

#include "plat.h"                       /* HALF32 */

#ifdef __386__
#define TXFAR
#else
#define TXFAR   __far
#endif

#if !HALF32
extern const char TXFAR tx_need386[];
extern const char TXFAR tx_inwin[];
extern const char TXFAR tx_onrmdos[];
extern const char TXFAR tx_title_uninst[];
extern const char TXFAR tx_cant_nodos[];
extern const char TXFAR tx_pk_16[];
extern const char TXFAR tx_w_16[];
extern const char TXFAR tx_un_1[];
extern const char TXFAR tx_un_enter[];
extern const char TXFAR tx_un_f3[];
extern const char TXFAR tx_un_working[];
extern const char TXFAR tx_un_done[];
extern const char TXFAR tx_un_nodata[];
extern const char TXFAR tx_un_failed[];
extern const char TXFAR tx_h_un[];
extern const char TXFAR tx_h_un_text[];
#else
extern const char TXFAR tx_unal_1[];
extern const char TXFAR tx_unal_2[];
extern const char TXFAR tx_unal_item[];
extern const char TXFAR tx_item_fdisk[];
extern const char TXFAR tx_h_unal[];
extern const char TXFAR tx_h_unal_text[];
extern const char TXFAR tx_restart_1[];
extern const char TXFAR tx_restart_2[];
extern const char TXFAR tx_restart_2x[];
extern const char TXFAR tx_restart_go[];
extern const char TXFAR tx_fmt_head[];
extern const char TXFAR tx_fmt_text[];
extern const char TXFAR tx_fmt_drive[];
extern const char TXFAR tx_fmt_pct[];
extern const char TXFAR tx_raw_1[];
extern const char TXFAR tx_raw_item[];
extern const char TXFAR tx_h_raw[];
extern const char TXFAR tx_h_raw_text[];
extern const char TXFAR tx_inst_1[];
extern const char TXFAR tx_inst_2[];
extern const char TXFAR tx_inst_item[];
extern const char TXFAR tx_h_inst[];
extern const char TXFAR tx_h_inst_text[];
extern const char TXFAR tx_cant_nodisk[];
extern const char TXFAR tx_cant_full[];
extern const char TXFAR tx_cant_part[];
extern const char TXFAR tx_cant_format[];
extern const char TXFAR tx_pk_2[];
extern const char TXFAR tx_pk_item[];
extern const char TXFAR tx_pk_sure_title[];
extern const char TXFAR tx_pk_sure[];
extern const char TXFAR tx_pk_sure_y[];
extern const char TXFAR tx_pk_sure_esc[];
extern const char TXFAR tx_keys_pk_sure[];
extern const char TXFAR tx_h_pk[];
extern const char TXFAR tx_h_pk_text[];
extern const char TXFAR tx_w_nopm[];
extern const char TXFAR tx_w_nowin[];
extern const char TXFAR tx_w_again[];
extern const char TXFAR tx_w_done_title[];
extern const char TXFAR tx_w_done[];
extern const char TXFAR tx_w_done_enter[];
#endif

extern const char TXFAR tx_noinf[];
extern const char TXFAR tx_badinf[];
extern const char TXFAR tx_nomem[];
extern const char TXFAR tx_badswitch[];
extern const char TXFAR tx_usage[];
extern const char TXFAR tx_title[];
extern const char TXFAR tx_title_floppy[];
extern const char TXFAR tx_help_title[];
extern const char TXFAR tx_complete[];
extern const char TXFAR tx_keys_welcome[];
extern const char TXFAR tx_keys_ehx[];
extern const char TXFAR tx_keys_ehxp[];
extern const char TXFAR tx_keys_ex[];
extern const char TXFAR tx_keys_e[];
extern const char TXFAR tx_keys_retry[];
extern const char TXFAR tx_keys_help[];
extern const char TXFAR tx_keys_commit[];
extern const char TXFAR tx_list_accept[];
extern const char TXFAR tx_list_change[];
extern const char TXFAR tx_exit_title[];
extern const char TXFAR tx_exit_text[];
extern const char TXFAR tx_exit_f3[];
extern const char TXFAR tx_exit_esc[];
extern const char TXFAR tx_cannot_title[];
extern const char TXFAR tx_leave_enter[];
extern const char TXFAR tx_checking[];
extern const char TXFAR tx_wel_1[];
extern const char TXFAR tx_wel_2[];
extern const char TXFAR tx_wel_enter[];
extern const char TXFAR tx_wel_f1[];
extern const char TXFAR tx_wel_f3[];
extern const char TXFAR tx_note[];
extern const char TXFAR tx_wel_note[];
extern const char TXFAR tx_wel_last[];
extern const char TXFAR tx_h_using[];
extern const char TXFAR tx_h_using_text[];
extern const char TXFAR tx_fl_confirm_title[];
extern const char TXFAR tx_fl_confirm[];
extern const char TXFAR tx_fl_confirm_enter[];
extern const char TXFAR tx_fl_confirm_esc[];
extern const char TXFAR tx_h_flconfirm[];
extern const char TXFAR tx_h_flconfirm_text[];
extern const char TXFAR tx_item_exit[];
extern const char TXFAR tx_upg_1[];
extern const char TXFAR tx_upg_2[];
extern const char TXFAR tx_upg_2g[];
extern const char TXFAR tx_upg_item[];
extern const char TXFAR tx_h_upg[];
extern const char TXFAR tx_h_upg_text[];
extern const char TXFAR tx_re_1[];
extern const char TXFAR tx_re_item[];
extern const char TXFAR tx_h_re[];
extern const char TXFAR tx_h_re_text[];
extern const char TXFAR tx_re_newer[];
extern const char TXFAR tx_re_newer_item[];
extern const char TXFAR tx_up_1[];
extern const char TXFAR tx_up_old[];
extern const char TXFAR tx_up_item[];
extern const char TXFAR tx_h_up[];
extern const char TXFAR tx_h_up_text[];
extern const char TXFAR tx_cant_win9x[];
extern const char TXFAR tx_cant_foreign[];
extern const char TXFAR tx_cant_space[];
extern const char TXFAR tx_cant_boot[];
extern const char TXFAR tx_set_1[];
extern const char TXFAR tx_set_date[];
extern const char TXFAR tx_set_country[];
extern const char TXFAR tx_set_keyb[];
extern const char TXFAR tx_set_to[];
extern const char TXFAR tx_set_ok[];
extern const char TXFAR tx_set_2[];
extern const char TXFAR tx_set_3[];
extern const char TXFAR tx_h_set[];
extern const char TXFAR tx_h_set_text[];
extern const char TXFAR tx_ctry_1[];
extern const char TXFAR tx_h_ctry[];
extern const char TXFAR tx_h_ctry_text[];
extern const char TXFAR tx_kb_1[];
extern const char TXFAR tx_h_kb[];
extern const char TXFAR tx_h_kb_text[];
extern const char TXFAR tx_cp_title[];
extern const char TXFAR tx_cp_kb[];
extern const char TXFAR tx_cp_ctry[];
extern const char TXFAR tx_dt_1[];
extern const char TXFAR tx_dt_date[];
extern const char TXFAR tx_dt_time[];
extern const char TXFAR tx_dt_2[];
extern const char TXFAR tx_dt_3[];
extern const char TXFAR tx_h_date[];
extern const char TXFAR tx_h_date_text[];
extern const char TXFAR tx_h_time[];
extern const char TXFAR tx_h_time_text[];
extern const char TXFAR tx_baddate_title[];
extern const char TXFAR tx_baddate[];
extern const char TXFAR tx_badtime_title[];
extern const char TXFAR tx_badtime[];
extern const char TXFAR tx_dir_1[];
extern const char TXFAR tx_dir_2[];
extern const char TXFAR tx_dir_3[];
extern const char TXFAR tx_h_dir[];
extern const char TXFAR tx_h_dir_text[];
extern const char TXFAR tx_baddir_title[];
extern const char TXFAR tx_baddir_1[];
extern const char TXFAR tx_baddir_2[];
extern const char TXFAR tx_baddir_3[];
extern const char TXFAR tx_mkdir_title[];
extern const char TXFAR tx_mkdir[];
extern const char TXFAR tx_ud_1[];
extern const char TXFAR tx_ud_label[];
extern const char TXFAR tx_ud_name[];
extern const char TXFAR tx_ud_2[];
extern const char TXFAR tx_ud_3[];
extern const char TXFAR tx_ud_insert[];
extern const char TXFAR tx_ud_erase[];
extern const char TXFAR tx_ud_ready[];
extern const char TXFAR tx_ud_write[];
extern const char TXFAR tx_ud_skip[];
extern const char TXFAR tx_h_ud[];
extern const char TXFAR tx_h_ud_text[];
extern const char TXFAR tx_bad_setupdisk[];
extern const char TXFAR tx_bad_disk[];
extern const char TXFAR tx_bad_room[];
extern const char TXFAR tx_bad_wp[];
extern const char TXFAR tx_error_title[];
extern const char TXFAR tx_commit_title[];
extern const char TXFAR tx_commit[];
extern const char TXFAR tx_commit_y[];
extern const char TXFAR tx_commit_f3[];
extern const char TXFAR tx_copying[];
extern const char TXFAR tx_copying_fl[];
extern const char TXFAR tx_reading[];
extern const char TXFAR tx_writing[];
extern const char TXFAR tx_creating[];
extern const char TXFAR tx_insert_1[];
extern const char TXFAR tx_insert_3[];
extern const char TXFAR tx_cperr_title[];
extern const char TXFAR tx_cperr_read[];
extern const char TXFAR tx_cperr_write[];
extern const char TXFAR tx_cperr_retry[];
extern const char TXFAR tx_cperr_skip[];
extern const char TXFAR tx_cperr_need[];
extern const char TXFAR tx_keys_retry_x[];
extern const char TXFAR tx_copy_part[];
extern const char TXFAR tx_copy_names[];
extern const char TXFAR tx_more[];
extern const char TXFAR tx_copy_again[];
extern const char TXFAR tx_wp_title[];
extern const char TXFAR tx_remove[];
extern const char TXFAR tx_formatting_fl[];
extern const char TXFAR tx_cap_1[];
extern const char TXFAR tx_cap_720[];
extern const char TXFAR tx_cap_1440[];
extern const char TXFAR tx_cap_1200[];
extern const char TXFAR tx_cap_2880[];
extern const char TXFAR tx_done_title[];
extern const char TXFAR tx_done_1[];
extern const char TXFAR tx_done_part[];
extern const char TXFAR tx_done_steps[];
extern const char TXFAR tx_done_undo[];
extern const char TXFAR tx_cant_cfg[];
extern const char TXFAR tx_fix_cfg[];
extern const char TXFAR tx_fix_net[];
extern const char TXFAR tx_fix_net_only[];
extern const char TXFAR tx_fix_path[];
extern const char TXFAR tx_fix_path_new[];
extern const char TXFAR tx_fix_nls[];
extern const char TXFAR tx_fix_saved[];
extern const char TXFAR tx_done_old[];
extern const char TXFAR tx_done_enter[];
extern const char TXFAR tx_done_help[];
extern const char TXFAR tx_fl_done[];
extern const char TXFAR tx_fl_part[];
extern const char TXFAR tx_fl_again[];
extern const char TXFAR tx_fl_drive_1[];
extern const char TXFAR tx_fl_drive_item[];
extern const char TXFAR tx_h_fldrive[];
extern const char TXFAR tx_h_fldrive_text[];
extern const char TXFAR tx_fl_label_1[];
extern const char TXFAR tx_fl_label_name[];
extern const char TXFAR tx_h_flset[];
extern const char TXFAR tx_h_flset_text[];
extern const char TXFAR tx_h_list[];

extern char fmt_thousands;

extern const char TXFAR tx_pk_named[];
extern const char TXFAR tx_pk_named_x[];
extern const char TXFAR tx_pk_other[];
extern const char TXFAR tx_pk_other_x[];
extern const char TXFAR tx_comp_1[];
extern const char TXFAR tx_comp_net[];
extern const char TXFAR tx_comp_win[];
extern const char TXFAR tx_comp_yes[];
extern const char TXFAR tx_comp_no[];
extern const char TXFAR tx_comp_ok[];
extern const char TXFAR tx_comp_2[];
extern const char TXFAR tx_comp_3[];
extern const char TXFAR tx_h_comp[];
extern const char TXFAR tx_h_comp_text[];
extern const char TXFAR tx_ws_1[];
extern const char TXFAR tx_ws_2[];
extern const char TXFAR tx_ws_yes[];
extern const char TXFAR tx_ws_no[];
extern const char TXFAR tx_ws_only_yes[];
extern const char TXFAR tx_ws_only_no[];
extern const char TXFAR tx_ws_only_go[];
extern const char TXFAR tx_ws_none[];
extern const char TXFAR tx_h_ws[];
extern const char TXFAR tx_h_ws_text[];
extern const char TXFAR tx_wc_pmdos[];
extern const char TXFAR tx_wc_undel[];
extern const char TXFAR tx_wc_card[];
extern const char TXFAR tx_wc_card_no[];
extern const char TXFAR tx_wc_tcpip[];
extern const char TXFAR tx_wc_pmnet[];
extern const char TXFAR tx_wc_pmnet_no[];
extern const char TXFAR tx_wc_winsock[];
extern const char TXFAR tx_wc_winsock_new[];
extern const char TXFAR tx_wc_sysbad[];
extern const char TXFAR tx_w_cant[];
extern const char TXFAR tx_done_win[];
extern const char TXFAR tx_and[];

#endif
