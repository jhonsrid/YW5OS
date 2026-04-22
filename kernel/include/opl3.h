#pragma once

void opl3_init(void);
void opl3_write(int reg, int val);
int  opl3_is_initted(void);
void opl3_silence(void);   /* key-off all voices; called from exit() */
