#ifndef NUGTERM_H
#define NUGTERM_H

#include "nugapp.h"
#include "nugsettings.h"
#include "nugtabs.h"
#include "nugui.h"

#define NT_FW		6
#define NT_FH		13
#define NT_SBW		12
#define NT_TAB_H	NUG_TAB_H_DEF
#define NT_MAX_C	104
#define NT_MAX_R	32
#define NT_HIST		128
#define NT_MAX_TABS	4

#define NT_CFG_DIR	"/root/.config/nugterm"
#define NT_CFG_PATH	"/root/.config/nugterm/settings"
#define NT_PROFILE_PATH	"/root/.nugterm_profile"
#define NT_CACHE_PROC	"/proc/nugget_text_cache"

#define NT_PS1_MAX	160
#define NT_DIR_MAX	96
#define NT_PATH_MAX	128
#define NT_INIT_MAX	160

struct nt_cfg {
	int dark_mode;		/* 1: white on black, 0: black on white */
	int show_bold;		/* 1: render bold attribute */
	int under_cursor;	/* 1: underline cursor, 0: block cursor */
	int bell_on;		/* 1: beep on BEL */
	int jump_on_key;	/* 1: scroll to bottom on keypress */
	int def_size;		/* 0: 64x18, 1: 76x18, 2: 80x20 */
	int cache_on_quit;	/* 1: keep BusyBox cached in RAM on quit */
	int use_profile;	/* 1: write & source /root/.nugterm_profile */
	char ps1[NT_PS1_MAX];
	char start_dir[NT_DIR_MAX];
	char extra_path[NT_PATH_MAX];
	char init_cmd[NT_INIT_MAX];
};

extern struct nt_cfg nt_cfg;

void nt_cfg_defaults(struct nt_cfg *c);
void nt_cfg_load(struct nt_cfg *c);
void nt_cfg_save(const struct nt_cfg *c);
void nt_cache_apply(int enabled);
void nt_cache_clear(void);
int  nt_cache_status(int *enabled_out, int *kb_out);

/* Settings window lifecycle (nt_settings.c) */
void nt_settings_open(void);
int  nt_settings_win(void);
void nt_settings_close(void);
/* Returns 1 if settings were saved (OK), 0 otherwise. */
int  nt_settings_event(const struct nug_event *e);

#endif
