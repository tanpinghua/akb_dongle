#ifndef CONSOLE_H
#define CONSOLE_H

// Line-based command console on the USB CDC port (used by scripts/dongle_config.py).
//
//   get                     -> CFG fn=fn left_ctrl=ctrl left_option=alt left_cmd=win right_cmd=win
//                                  right_option=alt top_row=media eject=eject   (one line)
//   set <name> <value>      -> OK + CFG line, or ERR <reason>
//   reset                   -> OK + CFG line (all settings back to default)
//   status                  -> human-readable lines, "STA state=... keyboard=... battery=... connected=...
//                              caps=... drive=... uptime=... reset=... fw=...", "KBN <keyboard name>"
//                              (if known) and the CFG line
//   drive [on|off]          -> OK, then the dongle re-enumerates with/without its USB drive
//   pair | unpair | raw | boot | help
//
// One-letter shortcuts: s=status p=pair f=unpair r=raw b=boot h=help

void console_set_reset_reason(const char *reason);

#endif
