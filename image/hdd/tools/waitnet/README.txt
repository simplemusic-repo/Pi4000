WAITNET - WAIT FOR PI4000'S WLAN (v1.54)
=======================================

The Amiga is at the Workbench after a few seconds; the Pi's WLAN needs 5
to 15 seconds to connect. Whatever needs the network right at the start -
an SMB share mounted in S:User-Startup, a time server - can come too
early and fail. WaitNet waits until the WLAN is connected.

  WaitNet        waits up to 30 seconds (not at all if it is already there)
  WaitNet 60     waits up to 60 seconds

INSTALL
-------
Copy WaitNet to C: once, in a Shell, in this folder:
  copy WaitNet C:
(Make the folder "tools" a drive first: F11 -> Drives -> a free DH ->
[tools], then Save.)

IN S:USER-STARTUP
-----------------
After the network block, before the mount:
  WaitNet
  If NOT WARN
    ; ... mount the SMB share here ...
  EndIf

Return codes: 0 the network is there, 5 (WARN) not in time / the Pi's WLAN
is off / Ctrl-C, 20 not Pi4000 (needs v1.54 or newer).
