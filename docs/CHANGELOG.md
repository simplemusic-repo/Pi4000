# Pi4000 – Changelog

Newest version at the top. Each section can be copied as it is into the text of a release.

## v1.31

- **The mouse keeps moving while copying:** Every hard disk request (HDF or folder) used to stop all of AmigaOS until the Pi had read the data from the card – with large copies the mouse kept freezing. Once AmigaOS is up, only the program that uses the drive waits now; mouse, keyboard and other programs keep running. Requests are also split into pieces of at most 32 KB, so no single wait lasts long. During the boot everything stays as before.

## v1.30

- **English by default:** Menus, messages, the first-start progress, the boot picture and the starter files are now in English; German can be chosen in F11 → Menu → Language. Cards set up earlier keep their saved language. Your own start picture now goes into `amiga/splash` (`amiga/startbild` still works); `amiga/sys/wlan.txt` uses English keys (`on=`, `password=`, `smb_password=`; the German ones are still read).
- **The Amiga no longer gets slow:** v1.28 still made the diagnostic log `amiga/sys/log.txt` by itself and rewrote the whole file every 5 seconds. With a growing log this held the Pi for seconds: the mouse froze every 5 seconds, the Amiga got slower, Bluetooth lost reports and in the end it could crash. Now Pi4000 makes no log by itself anymore, and the log is only extended instead of rewritten.
- **The log only with log.txt:** Pi4000 collects and writes its diagnostic log only while `amiga/sys/log.txt` exists; without the file nothing is collected, made or written. Make an empty `log.txt` to switch it on, delete it to switch it off (also while running).
- **Documentation in English:** README, known issues, contributing guide, changelog and the GitHub templates are now in English; the pictures show the English menus.

## v1.28

- **WLAN:** New area F11 → WLAN. Pi4000 starts the Pi's radio chip itself (its own SDIO and chip driver, firmware from `amiga/wlan`), shows the networks in range as a list, and Enter brings up the password entry (US or German keyboard, following the menu language). WPA2-Personal and open networks. Pi4000 does the WPA2 key exchange with the router itself. The switch "WLAN on/off" and the chosen network are remembered in `amiga/sys/wlan.txt`; on the next start Pi4000 connects by itself. If several access points send the same network name (router and repeater), Pi4000 picks the strongest one.
- **Files in the browser:** Once WLAN is connected, a page is ready at `http://pi4000.local` (Windows also `http://pi4000`, otherwise the IP from the menu): upload files (also by drag and drop), download, delete and make folders – only in `amiga/rom`, `adf`, `hdf`, `hdd` and `config`. An HDF the Amiga has mounted and an inserted floppy cannot be overwritten or deleted.
- **Network share (SMB):** The Pi appears as **PI4000** under "Network" in Windows Explorer (WS-Discovery) and the Mac Finder (Bonjour). Share `\\PI4000\amiga` or `smb://pi4000.local/amiga` with the folders `rom`, `adf`, `hdf`, `hdd` and `config` (settings such as `A4000.uae`); any user name, password `amiga` (changeable in `amiga/sys/wlan.txt`). Pi4000's own SMB 2.1 server with NTLMv2 sign-in and signing (Windows 11 demands both). Copy, rename, move, delete, make folders; mounted HDFs and inserted floppies stay locked. What is not allowed (files at the very top of the share, deleting or renaming the five folders themselves) is reported as write-protected, so the Mac Finder no longer pointlessly asks for the Mac's own administrator password. F11 → WLAN shows the share and the password.
- **Names with umlauts** on the file page are now shown and uploaded correctly.
- **Time from the internet:** With WLAN, Pi4000 sets the A4000's battery clock from the internet time (German time, with daylight saving). AmigaOS takes it over on the next start (or at once with `SetClock LOAD`).
- **Keys # and <:** The keys `#` and `<` of a German USB keyboard now reach the Amiga (no signal before).

## v1.27

- **USB sound card also on monitors without HDMI sound:** The USB sound used to depend on HDMI sound. On a monitor that takes no sound over HDMI (a DVI monitor like the Dell P190S, HDMI-DVI adapters), the USB sound card therefore stayed silent too. Now it gets the sound in that case as well.

## v1.26

- **No more flicker with the menu open (Pi 4/400):** When the Amiga picture and the HDMI picture were running slightly against each other (allowed since v1.25), a frame was dropped now and then. The Pi 4 then drew the next one into exactly the page that was still on the screen – without the menu. Now it waits for the frame change in that case (one frame at most) instead of dropping. Menu and picture stay steady.
- **Key help corrected:** The line "Ctrl+Shift+F12 at start: Early Startup" is gone from F11 → Help → Keys – that combination never existed like that.
- **Memory in the menu complete:** F11 → Memory now shows two rows: **Fast RAM** is the Zorro III card (128 MB), **Emu68 RAM** the Pi's RAM that Emu68 gives AmigaOS directly on top (about 880 MB). Both as "… free / … MB", as AmigaOS sees them right now. Before, AmigaOS's memory list could not be read by the menu, which always showed just "128 MB".

## v1.25

- **No more short black picture:** The HDMI lockstep (v1.13 to v1.23) is off again. It kept changing the length of the HDMI frames minimally to match the Amiga's clock. Some monitors (e.g. Dell P190S) go black briefly on every such change – when opening the menu, with size "Auto" or when the Pi had to skip frames. Now the HDMI timing always stays the same. In return, with PAL a frame is shown twice about every 12 seconds, as up to v1.12.
- **No log out of the box:** On the first start Pi4000 no longer makes an `amiga/sys/log.txt`. Anyone who needs a log for troubleshooting makes an empty `log.txt` there themselves.
- **Mouse pointer on the Pi 3:** The hardware mouse pointer from v1.21 was a black square on the Pi 3. On the Pi 3 Picasso96 draws the mouse pointer itself again, as before v1.21, which always worked fine there. The hardware mouse pointer stays on Pi 4 and Pi 400, where it is shown correctly.

## v1.24

- **Mouse pointer on the Pi 3:** Attempt to make the black edge of the hardware mouse pointer on the Pi 3 transparent (replaced in v1.25 by Picasso96's own pointer).

## v1.23

- **Smaller power-off window:** Shorter texts ("Saving drives ...") and less margin. The window is about a third narrower and one line lower.
- **RTG again without waiting for the picture:** The vertical sync from v1.22 is removed again. "WaitVerticalSync" returns at once, as with WinUAE's uaegfx, as close as possible to the familiar Amiga feel.

## v1.22

- **USB sound card (Pi 4/400):** A plugged-in USB sound card (USB Audio Class 1, 16 bit stereo, 48 or 44.1 kHz) is found. Only then does the F11 menu offer "USB" under Sound → Sound output as well. When chosen it gets the same mix as HDMI (with volume and effects), HDMI stays silent meanwhile. The choice is saved; if the card is missing at the next start, the sound comes over HDMI again.
- **RTG with vertical sync:** The graphics card uaegfx now really waits for the blanking of the HDMI picture on "WaitVerticalSync" and reports it through "GetVSyncState". Programs that follow the picture build-up thus draw and flip in step with the screen.

## v1.21

- **Hardware mouse pointer for RTG (Picasso96):** The built-in graphics card uaegfx now reports a hardware sprite. Picasso96 no longer draws the mouse pointer into screen memory itself and no longer has to restore anything when moving. The pointer lies as a picture layer of its own above the RTG picture, below the menu, with up to 64×64 pixels and three colours, on Pi 3 and Pi 4/400. "Big mouse pointer" and "high-resolution mouse pointer" from the Picasso96 settings are honoured.

## v1.20

- **Automatic at most 720p:** "Automatic" now picks 720p at 50 Hz (NTSC 60 Hz) if the monitor offers it, else 576p. The monitor's own default is also limited to at most 720p size. 1080p can be set fixed in the F11 menu under Display → HDMI output.
- **Menus undistorted on every screen:** Up to now the aspect ratio of the menu, welcome window, help and power-off window followed the Amiga picture. If the picture was stretched (fill, 16:9 shape or an unusual monitor format), the menu was stretched with it. Now the menu always has the shape it has on a PAL screen. Monitors that squeeze the signal to their own format are taken into account (by the screen size from the EDID).

## v1.19

- **Every monitor shows a picture, also over DVI:** Pi4000 always forced an HDMI TV mode at 50 Hz. Older PC monitors and monitors on an HDMI-DVI adapter often cannot do that and stayed black. Now the first start takes what the monitor itself reports as its default, like the Pi without a card. After that "Automatic" picks a 50 Hz mode (NTSC 60 Hz) only if the monitor offers it itself: 1080p from 1920×1080, else 720p, else 576p. Otherwise its default stays, and the menu shows "Automatic (monitor)". 4K monitors get 1080p at most.
- `hdmi_drive=2` is no longer fixed in `config.txt`. The Pi itself recognises whether HDMI (with sound) or DVI (without sound) is connected.

## v1.18

- **Picture width as in v1.16:** The whole-number picture width from v1.17 is removed again. It did not fix the stutter on the 4K monitor.

## v1.17

- **Even sideways scrolling:** With 1080p the Amiga picture was enlarged 1.96 times in width (800 Amiga columns onto 1570 screen columns). Most columns were 2 pixels wide, every 27th only 1 pixel. When scrolling sideways the picture runs over these fixed places and catches there, not up or down. If the width is at most 4 % off a whole-number factor, Pi4000 now takes exactly that factor, i.e. 1600 instead of 1570 pixels at 1080p. The picture gets about 2 % wider. With "Fill" everything stays as before.

## v1.16

- **Sideways scrolling on Pi 4 and Pi 400 without stutter:** The Pi 4 swapped the Amiga picture while HDMI was drawing it. The old picture was still visible at the top, the new one already at the bottom. With a still picture or scrolling up it hardly shows, when scrolling sideways the picture stutters (e.g. in Turrican). Now the picture changes only at the start of an HDMI frame, as on the Pi 3, without tearing.
- **HDMI sound on Pi 4 and Pi 400 more stable:** The Pi 4 wrote the sound only 21 ms ahead. A short pause of the chipset was enough for a dropout. Now it is 48 ms ahead, as on the Pi 3.
- **Log:** The per-second line now shows "frame change dropped" and "HDMI sound dropout" when there were any in that second.

## v1.15

- **HDMI output automatic:** 576p is no longer the default and no longer in the menu. New is "Automatic" (default): at the start Pi4000 reads the monitor's resolution (EDID). From 1920×1080, also with 4K and larger, there is 1080p. From 1280×720 there is 720p. Only smaller monitors get 576p (NTSC 480p). If the choice changes, the Pi restarts once. If the EDID cannot be read, the previous resolution stays. In the F11 menu under Display → HDMI output there are Automatic, 720p, 1080p and monitor resolution; with Automatic the chosen resolution is shown in brackets after it.

## v1.14

- **576p as default:** Pi4000 now outputs 576p at 50 Hz (720×576), the PAL TV standard, with NTSC 480p at 60 Hz. A PAL Amiga has 288 lines, each becomes exactly two HDMI lines. In the F11 menu under Display → HDMI output 576p, 720p, 1080p or the monitor's resolution can be chosen (restart). If a monitor shows no 576p, `config.txt` holds the alternative `hdmi_mode=19` (720p).
- **PAL/NTSC with 576p:** 576p and 480p have different line counts, so the video standard only changes here after a restart. The menu then shows "(restart)" after PAL or NTSC. With 720p and 1080p it changes at once as before.
- **Menu aspect ratio at 720p:** The F11 menu, the welcome window, the help and the power-off window looked narrow and tall at 720p. The enlargement was rounded separately for width and height. At 720p that gave 1:3 instead of about 1:2. Now Pi4000 picks the enlargement for both directions together, so that the menu has the same proportions as the Amiga picture. That applies to 720p, 1080p and the monitor resolution.

## v1.13

- **720p as default:** Pi4000 now outputs 720p, PAL at 50 Hz and NTSC at 60 Hz. Every monitor and TV can do 720p. In the F11 menu under Display → HDMI output 720p, 1080p or the monitor's resolution can be chosen.
- **HDMI in lockstep with the Amiga:** A PAL Amiga shows exactly 49.92 frames per second, HDMI runs at 50.00 Hz. So a frame was shown twice about every 12.5 seconds. The logs then show "frames 49" now and then. Now Pi4000 lengthens each HDMI frame by one or two invisible lines, so that HDMI runs exactly with the Amiga. In return there are no more doubled frames. The function was already in the code but switched off.

## v1.12

- **Pairing Bluetooth controllers anew:** If the controller had been paired before and meanwhile has a different key (paired with another device or reset), it refused the saved key ("pairing failed 05"). It then stayed half connected and kept blinking. Now Pi4000 deletes the old key and pairs anew at once, as with a new controller. If that fails too, Pi4000 disconnects cleanly. If the controller is still connected when pairing, Pi4000 pairs directly instead of connecting again (before: "status 0b").

## v1.11

- **Progress strip on the very first start visible again:** The chipset showed its still empty frames before the data partition was ready, replacing the boot picture and the strip. Now the boot picture stays until the card is prepared and "done" has been visible for a second.

## v1.10

- **Menu:** Values that cannot be changed are greyed out and have no arrows `< >`. That concerns temperature, measured clock, CPU, Fast RAM, controller info, driver and keyboard info and the Bluetooth status.
- **PAL/NTSC without a restart on the Pi 4 / Pi 400:** The Pi 4's HDMI encoder keeps the blanking in other registers than the Pi 3's. Pi4000 now reads them there. Before, it reported "restart needed".
- **Bluetooth "no version":** On a new attempt Pi4000 no longer switches the radio module off. After such a power cut it no longer answered the version query. As before, only the lines are set up anew and the reset is sent again.

## v1.09

- **Switch PAL/NTSC at once:** In the F11 menu (System → Video standard) the HDMI picture now changes between 50 Hz (PAL) and 60 Hz (NTSC) without a restart. 1080p50 and 1080p60 (and 720p too) run with the same pixel clock. Pi4000 only changes the horizontal blanking in the video output and the picture number the monitor is told. The Amiga then restarts in the new standard. Before writing, Pi4000 checks every value against the standard. If something does not fit, for instance with "monitor resolution", the change only applies after a restart.
- **PAL always means 50 Hz:** Also with "monitor resolution" the monitor gets 50 Hz with PAL and 60 Hz with NTSC, not the rate it prefers itself.

## v1.08

- **Bluetooth on the Pi 4 / Pi 400:** "no version" fixed. Since the firmware calls work (v1.04), Pi4000 switched the radio module off and on for 50 ms at the start. That interrupted the module in the middle of booting. Now the radio module stays on as the firmware switched it on. Only if it does not answer does Pi4000 switch it off properly (0.5 s), on again and give it a second to boot. After "no version" there are now up to three more attempts too.

## v1.07

- **"Monitor resolution" starts again:** Pi4000 used to leave the choice of resolution entirely to the firmware (`hdmi_group=0`). On a 4K monitor it then took 3840x2160, and the Pi no longer started. Now Pi4000 reads the monitor's data (EDID) itself and takes its own resolution only up to 1920x1200. If it is larger (4K, 1440p), Pi4000 picks the largest fitting resolution, else 1080p. Cards that still say `hdmi_group=0` are changed by Pi4000 itself on the next start.

## v1.06

- **Welcome window only on the very first start:** It now only appears on the start that makes the data partition. On every later start it stays away, also if it was closed with Power off instead of Continue.

## v1.05

- **Firmware calls right after the start:** The firmware is briefly busy in the first seconds. Queries like the clock rate or switching on Bluetooth now get up to a second instead of 100 ms. Bluetooth thus starts on the very first attempt. The log only reports calls that really get no answer.
- Tested on the Pi 400: USB keyboard and mouse, Ctrl+Esc, Fn+F10 to power off.

## v1.04

- **Pi 4 / Pi 400: mailbox the proven way of Emu68.** All of Pi4000's requests to the firmware now go through the same buffer and the same sequence as Emu68's built-in requests. The firmware always answered those, also on the Pi 4. Old answers left lying around are thrown away beforehand. The log shows at `[MBOX]` how long the firmware took.

## v1.03

- **Pi 4 / Pi 400: keyboard reliable.** In v0.99 the keyboard only worked by luck. Several parts of Pi4000 asked the firmware through the mailbox at the same time, one part even without coordination, and read each other's answers. So the message to the USB chip sometimes got lost, and it did not get its code. Now there is one shared lock for all mailbox calls. The buffers lie in the lowest memory, where the firmware surely sees them. If the USB chip still does not load its code, Pi4000 tries up to three times.

## v1.02

- **Power off, safer:** After the power-off command the Amiga keeps running briefly and writes its last data to the hard disks. Keyboard, mouse and joysticks no longer reach it from that moment. The window in the middle of the picture first says "Saving drives – please wait", then "You can switch off now". Only when the drives are quiet does the Amiga stop.

## v1.01

- **Power off:** The Amiga stops at once. A small window "Pi4000 is powering off" appears in the middle of the picture, below it first "Saving drives – please wait", then "You can switch off now". That applies to Fn+F10 / Ctrl+F10, to "Power off" in the F11 menu and to the button in the welcome window.

## v1.00

- **Pi 4 / Pi 400: USB keyboard and mouse work.** Pi4000 has its own driver for the USB chip VL805 of the Pi 4 and Pi 400. With it, the Pi 400's built-in keyboard, the menus and the welcome window work too.
- **Power off by key:** **Fn+F10** on the Pi 400 (the same key also switches it on), **Ctrl+F10** on other keyboards. Like "Power off" in the F11 menu: the drives are saved first, the menu shows when the power may be pulled. Also listed in F11 > Help > Keys.

## v0.99

- **Pi 4 / Pi 400: mailbox, third attempt.** Pi4000 now hands over the buffer with the bus address in the VideoCore's uncached area (0xC0000000 + address), as Linux does. Through the plain address the firmware's answer probably stuck in its own cache and never arrived in memory. The log now also shows at `[MBOX]` whether the firmware did not answer at all (timeout) or refused (refused).

## v0.98

- **Pi 4 / Pi 400: mailbox, second attempt.** The detour buffer from v0.97 is now written through the kernel's mapping of the real memory. Before, it went through a mapping where it was not certain the data really arrived where the firmware reads it. The first calls write into the log whether the firmware answers (`[MBOX]`).

## v0.97

- **Pi 4 / Pi 400: calls to the firmware (mailbox).** The Pi's graphics unit (VideoCore) can only read the first GB of memory. On the Pi 4, Pi4000's calls lie at about 3.7 GB though. The firmware therefore never saw them and never answered. That is why it never loaded the code of the USB chip VL805 either: the USB controller did not come up, and keyboard and mouse did not work. The calls now go through a buffer in low memory. That also concerns switching on Bluetooth.

## v0.96

- **Pi 4 / Pi 400 USB:** The PCIe link and the USB chip VL805 are now found. At the start the firmware loads the VL805's code and resets the chip doing so. The driver did not wait long enough for that and set the chip up too early. Now it waits for the firmware's answer and only sets up the chip after that.

## v0.95

- **Progress display on the first start:** now a narrow strip at the very top with small lettering and a thin bar. The boot picture stays clear.
- **Pi 4 / Pi 400 USB:** The driver read the addresses of the PCIe registers wrongly from the device tree (byte order) and therefore never started at all.

## v0.94

- **Pi 4 / Pi 400: keyboard, menus and welcome window.** A start marker was missing on the Pi 4: the Amiga was never considered "ready". That is why keys were never taken, the welcome window never opened, and the new USB driver waited endlessly for its start.

## v0.93

- **Log on the first start:** `amiga/sys/log.txt` stayed empty after the first start. The log wanted to write before the data partition was ready and then switched itself off entirely. Now it waits for the data partition.
- **Pi 4 / Pi 400 USB:** An error when addressing PCIe can no longer paralyse the USB core together with the log.

## v0.92

- **First attempt: USB on the Raspberry Pi 4 and Pi 400.** Keyboard and mouse hang there on the USB 3 chip VL805, which is attached over PCIe. There was no driver for it, which is also why the Pi 400's built-in keyboard did not work. Pi4000 now brings up the PCIe link itself, wakes the VL805 and drives it as an xHCI controller:
  - USB keyboards and mice directly on the Pi or behind the USB 2 hub of the Pi 4 or Pi 400
  - devices plugged in after the start are so far only found on free ports directly on the controller
- **Pi 4:** Menus and windows now also appear over an RTG picture, on a picture layer of their own as on the Pi 3.

## v0.91

- **First start with a progress display:** Pi4000 now only makes the data partition once the boot picture is visible. At the very top there is a blue-and-white box in the style of the menus. It shows what is happening (checking the card, making the partition, formatting, copying the starter files) and a bar with a percentage.
- **`amiga/` holds only folders now.** Pi4000's own files (`bm-amiga.ini`, `uhr.txt`, `log.txt`, `monitor.txt`, `bluetooth.txt`) now live in `amiga/sys`. On cards from older versions Pi4000 moves them there itself on the next start.

## v0.90

- **Raspberry Pi 4 / Pi 400: RTG picture on HDMI.** Up to now it only appeared on the Pi 3. On the Pi 400 the boot picture with the dots therefore stayed, because the AROS ROM opens its screen on the RTG card.
- **Keys for keyboards without F11/F12** (e.g. Pi 400). F11 and F12 keep working:
  - **Ctrl + Esc** = F11 (settings)
  - **Ctrl + Shift + Esc** = Shift+F11 (pause / resume the Amiga)
  - **Ctrl + Tab** = F12 (floppies)
  - **Ctrl + left Shift + Backspace** = restart the Pi
- The page F11 > Help > Keys, the welcome window and the README are adjusted accordingly.

## v0.89

- **Screenshots with the Print key:** Pi4000 saves the picture currently on HDMI (Amiga or RTG) as `ShotNNN.png` in the folder `amiga/scr`. Menus and messages are not in the picture.
- The key is also listed in F11 > Help > Keys.

## v0.88

- **F11 menu: new item "Help" (at the very bottom)** with three pages, switched with Left/Right:
  - **Files:** how large the data partition is and which files go into which folders under `amiga/`
  - **Keys:** all shortcuts, the handling of the menus and the keyboard joystick
  - **RTG:** Picasso96 with the built-in card "uaegfx" in three steps (only with your own Kickstart 3.x)

## v0.87

- **The AROS system is no longer in the image.** Without your own ROM only the free AROS Kickstart starts. You put your own Kickstart ROMs, HDFs, hard disk folders and ADFs into the folders under `amiga/` yourself.
- **The data partition PI4000 takes the whole SD card.** Pi4000 makes it on the first start. The image is thus only a few MB in size.
- **Welcome window at the start** (as large as the F11 menu). It shows the size of the data partition and which files go into which folders:
  - **Continue** closes the window for good (`willkommen=aus` in `amiga/bm-amiga.ini`)
  - **Power off** shuts Pi4000 down as in the F11 menu
- Note in the welcome window: RTG with Picasso96 does not work with AROS, only with your own Kickstart 3.x.
- The folder `amiga/hdd/RTG` is gone. The graphics card "uaegfx" is built in, and the Picasso96 installer sets it up itself.

## v0.86

- **Folder drives:** A second drive could block Wanderer, and then no drive was visible at all. That is fixed: the driver no longer waits for AmigaDOS's volume list.

## v0.85

- Second folder drive (removed again later in v0.87).

## v0.84

- **Faster RTG:** The built-in graphics card "uaegfx" now draws itself. It fills and inverts rectangles, copies blocks (moving windows, scrolling) and draws text and patterns. Before, the operating system did this work pixel by pixel.

## v0.83

- **AROS crash after starting Wanderer fixed:** Wanderer's stack (8 KB) overflowed and overwrote the saved state of another process. Wanderer now gets 128 KB before it starts.

## v0.77 – v0.82

- Folder drives accept change notifications (ADD/REMOVE_NOTIFY).
- Diagnostics in the log (`amiga/log.txt`) for crashes: registers, stack, code, task frame and stack limits of the tasks.

## v0.70 – v0.76

- AROS as the start system (AROS ROM of 7 Dec 2026). The folder drive can be opened as the boot drive.
- Loading animation: three round dots below the boot picture.
