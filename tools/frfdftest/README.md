# FRFDFTEST – diagnostics for trackdisk.device

An Amiga program (68k) that only reads. Copy FRFDFTEST to C: on the Workbench
and start it in the Shell:

    FRFDFTEST
    FRFDFTEST 1

The first call queries all four drives, the second only DF1.

The cached ID from disk.resource is a hint, not proof of the current state.
Expected: DD ID = $00000000, no drive = $FFFFFFFF.
OpenDevice(trackdisk.device,1) = 0 means the system knows drive 1.
TD_GETDRIVETYPE and TD_GETNUMTRACKS show the emulated drive type;
TD_CHANGESTATE = 0 means "disk inserted", non-zero "empty".
TD_CHANGENUM counts disk changes.

If a Workbench-formatted ADF is in DF1 and the queries above are right, it can
also read:

    FRFDFTEST 1 READ

This reads sector 0 by CMD_READ into Chip RAM and prints the first eight bytes.
Only use READ once OpenDevice and TD_CHANGESTATE succeeded – a DMA error could
leave the read hanging.

The floppy icon on the Workbench is independent of the drive detection: game
disks without an AmigaDOS file system often show no icon although the drive
works.
