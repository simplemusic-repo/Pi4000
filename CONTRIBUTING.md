# Contributing to Pi4000

Thank you for wanting to improve Pi4000!

## Reporting problems

Please use the issue templates so that a problem can be reproduced.
Especially helpful are:

- image name or commit;
- Raspberry Pi model, monitor/TV;
- the `.uae` file used;
- connected USB devices (for controllers with USB VID:PID, if known);
- exact steps to reproduce;
- what you expected and what actually happened;
- photos, videos or logs (an empty file `amiga/sys/log.txt` switches the log on).

## Pull requests

Pull requests are welcome – but what counts is the behaviour on real hardware.
A successful build or a test on a PC does not prove that a change works on the
Raspberry Pi. Changes to USB, timing, reset, HDMI/picture, SD card or chipset
emulation should be tested on real hardware where possible.

Please keep pull requests small and to one topic, and state:

- the base commit;
- what was changed and why;
- test results on the PC and on the Pi;
- known limitations.

## USB and controllers

Please document USB/HID changes with VID:PID, report length, axis/button
mapping and whether several controllers or hubs were tested.

## Compatibility reports

Reports on whether a game, demo or program runs help even without a code
change. Please give how it was started, the WHDLoad slave/version if any, and
the behaviour of picture, sound and input.

## Licences

Contributions to files of the original projects are under their licence (see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)). Please do not check in
Kickstart ROMs, AmigaOS files or commercial software.
