AKB Dongle
==========

CHANGE SETTINGS
  (what fn, control, option, command and Eject send; top row F1-F12;
   also shows battery level and keyboard status)

  Easiest: open "AKB Dongle Settings.html" in Google Chrome or Microsoft Edge,
           click "Connect to dongle" and choose "AKB Dongle", then click a
           key with a blue outline on the keyboard picture.

  Same page online (no need to show this drive):
           https://tanpinghua.github.io/akb_dongle/

  Or with Python 3:
           Windows:  py dongle_config.py
           Linux:    python3 dongle_config.py

  The files also work after copying them to your computer.
  Settings are saved in the dongle and work on any computer.

BUTTON ON THE DONGLE (BOOTSEL)
  Hold 8 s or more, LED blinks fast, release .... unpair the keyboard;
                                                  the dongle then looks
                                                  for a new one

  This drive is shown when the dongle starts while no keyboard is
  paired. Eject it to hide it. Later, use the online page above.

PAIR A KEYBOARD
  Easiest: in "AKB Dongle Settings.html", section 2, click "Pair keyboard"
  and follow the page. Or without the page:
  1. Turn the keyboard off, then hold its power button until its
     light blinks.
  2. When the dongle LED is on with a short blink every second,
     type 0000 then Enter on the keyboard.
  3. Dongle LED on = connected. Afterwards just press a key on the
     keyboard to wake it up and it reconnects.

  To use the keyboard with another computer: click "Unpair keyboard"
  in the settings page (or hold the dongle button 8 s), then unplug
  the dongle before pairing the keyboard elsewhere.

DONGLE LED
  fast blink ....................... searching for a keyboard
  on, short blink every second ..... type 0000 + Enter on the keyboard
  on ............................... keyboard connected
                                     (blinks off briefly on each key press)
  short flash every 3 s ............ keyboard asleep, press a key on it
  two quick flashes every 2 s ...... this drive is shown
  three quick flashes every 2 s .... a settings tool is connected
                                     (AKB Dongle Settings page, dongle_config.py)

LINUX
  To change settings your user must be in the "dialout" group:
    sudo usermod -aG dialout $USER      (then log out and in again)
