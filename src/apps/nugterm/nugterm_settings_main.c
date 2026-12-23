/*
 * nugterm_settings_main.c: Standalone NugTerm Settings helper app
 * (uses nugsettings.h, launched by built-in NugTerm -> Settings...).
 */
#include "nugterm.h"

int main(void)
{
	struct nug_event e;

	if (nug_init() < 0)
		return 1;
	nt_cfg_load(&nt_cfg);
	nug_about("NugTerm Settings\nConfigure NugTerm appearance, .profile, PS1 prompt, and cache.");
	nt_settings_open();
	if (nt_settings_win() < 0)
		return 1;
	while (nt_settings_win() >= 0) {
		if (nug_event(&e, -1) <= 0)
			break;
		nt_settings_event(&e);
	}
	return 0;
}
