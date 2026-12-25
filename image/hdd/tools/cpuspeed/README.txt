CPUSPEED - CPU AND CHIP RAM SPEED FROM THE SHELL (v1.66)
========================================================

Pi4000 can run the Amiga's CPU at full speed or like a real 68000 to
68060: F11 -> System -> CPU speed. CPUSpeed does the same from a Shell
or a script - handy for games and demos that need a slower CPU, while
Workbench keeps running at full speed.

  CPUSpeed              shows CPU and Chip RAM speeds
  CPUSpeed A1200        sets one: FULL, A4000, A3000, A1200, A500 ...
  CPUSpeed CHIP=REAL    use 7 MHz Chip RAM timing (also CHIP=7MHz)
  CPUSpeed CHIP=FAST    remove the CPU's Chip RAM speed limit
  CPUSpeed A1200 CHIP=REAL    change both with one command
  CPUSpeed LIST         lists them all
  CPUSpeed RESTORE      back to the speed before the first change

CHIP= needs Pi4000 v1.66 or newer, and this version of CPUSpeed in C:
- copy it there again after the update. RESTORE returns each setting
to its first saved value.
Changing one in F11 cancels only its own restore point.

The speed holds until power-off or until it is changed in the F11 menu.
It is not saved on the card (the menu's "Save" does that).

INSTALL
-------
Copy CPUSpeed to C: once, in a Shell, in this folder:
  copy CPUSpeed C:
(Make the folder "tools" a drive first: F11 -> Drives -> a free DH ->
[tools], then Save.)

WITH WHDLOAD
------------
In a game's tooltypes (or WHDLoad.prefs for all games):
  ExecuteStartup=CPUSpeed A1200
  ExecuteCleanup=CPUSpeed RESTORE
The game then runs like on an A1200, and the speed goes back afterwards.
CHIP=REAL or CHIP=FAST can be added to the first line.

A few programs need it earlier. For 9 Fingers by Spaceballs, run this in
the Shell BEFORE starting WHDLoad (tested on a Raspberry Pi 400; in
ExecuteStartup it did not help there):
  CPUSpeed A1200 CHIP=REAL
and CPUSpeed RESTORE when you are done.

Return codes are 0 for success, 10 for invalid arguments and 20 for
a device error or a kernel without the requested CHIP support.
