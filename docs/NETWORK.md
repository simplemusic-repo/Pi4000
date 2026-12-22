# Network for the Amiga (v1.43)

Pi4000 gives the Amiga a network card: **`uaenet.device`, unit 0** – a
SANA-II driver with the same name as WinUAE's. It goes out through the
Pi's WLAN. Pi4000 is the router in between, like WinUAE's "slirp". On the
Pi 500 WLAN works, but the Amiga's network is not tested there yet
([details](PI500.md#stage-5-wlan)).

| | |
|---|---|
| Amiga | `10.0.2.15` (by DHCP) |
| Gateway | `10.0.2.2` |
| Name server | `10.0.2.3` (Pi4000 passes the questions on to the WLAN's name server) |
| Netmask | `255.255.255.0` |

With it the Amiga reaches the internet and the home network: web
browsers, FTP, mail, IRC, NTP, `ping`. It cannot be reached from outside
(as behind a router without port forwarding), so an FTP or web *server*
on the Amiga is not reachable from the PC. The Pi's own services – the
file page, the network share – keep working at the Pi's own address.

## Own address in the home network (v1.47)

F11 → WLAN → **Amiga in network**:

| | |
|---|---|
| **Behind the Pi** (default) | as above: `10.0.2.15`, Pi4000 is the router |
| **Own address** | the Amiga is a machine of its own in the home network, like a real Amiga with a network card: your router gives it an address (`192.168.x.x`), shown in the menu as e.g. `Own 192.168.1.77` |

With its own address the PC and other machines reach the Amiga: ApolloExplorer,
FTP or web servers on the Amiga, network games, and broadcasts and multicasts
(printer and share discovery) get through in both directions.

- Save the setting, then restart the Amiga (or its network), so its stack
  asks the router for the new address. The stack must use DHCP
  (`configure=dhcp`, as the installer sets it up) – or a fixed address of your
  home network with your router as gateway and name server.
- A WLAN device may only send with its own hardware address, so the Amiga's
  frames go out with the Pi's; the router tells the two apart by the address
  inside DHCP and gives each its own lease. Most routers do; if yours gives
  the Amiga nothing, switch back to "Behind the Pi".
- In this mode the Amiga cannot reach the Pi's own file page and share (it can
  everything else). IPv6 is not passed on.

Behind the Pi, connections from the Amiga keep their source port if it is
below 1024 (v1.47): printers that take LPD jobs only from such ports work.

## First: WLAN

F11 → WLAN → pick the network, enter the password. The status must say
**connected**. Without WLAN the Amiga still gets its address, but nothing
gets out.

## On the Amiga: the installer

The Amiga needs a TCP/IP stack and an interface entry for `uaenet.device`.
Pi4000 does not write onto your Amiga disks by itself, so this is done once
by you – with a double-click.

A new card has the folder **`amiga/hdd/tools/wifi`** (in this repository
under [`image/hdd/tools`](../image/hdd/tools) – copy the folder `tools`
into `amiga/hdd` on older cards):

1. F11 → Drives → a free DH (e.g. DH1) → `[tools]`, then Save (restarts).
2. On the Workbench open the drive `tools`, in it `wifi`, and double-click
   **WiFi-Install**.
3. Test in a Shell: `ping aminet.net`

Afterwards the DH drive can go back to "Off".

What the installer does:

- **OS 3.2** (comes with Roadshow) or an AmiTCP_NG that is already there:
  only the interface is set up.
- **No TCP/IP stack yet** (OS 3.0, 3.1, or 3.5/3.9 without Genesis set up):
  it installs **AmiTCP_NG** 4.1.8 – a free TCP/IP stack without time limit
  (GPL-2, by Andy Taylor, based on AmiTCP/IP 3.0b2; shipped unchanged, with
  its source). It goes to `LIBS:` (bsdsocket.library, usergroup.library), `C:`
  (AddNetInterface, ping, ShowNetStatus, nslookup, ftp, …) and `SYS:AmiTCP`
  (its settings). An existing `bsdsocket.library` in `SYS:Libs` is kept as
  `bsdsocket.library.vor-Pi4000`.
- **Another stack** (Genesis, Miami, …): it says so and asks whether to add
  AmiTCP_NG; otherwise set up your own stack by hand (below).
- writes `DEVS:NetInterfaces/uaenet`:
  ```
  device=uaenet.device
  unit=0
  configure=dhcp
  requiresinitdelay=no
  ```
- appends a block to `S:User-Startup`, so the network starts by itself at
  every start (once only – it looks for its own block first):
  ```
  ;BEGIN Pi4000-WiFi
  If EXISTS SYS:AmiTCP/db
    Assign >NIL: AmiTCP: SYS:AmiTCP
  EndIf
  If EXISTS DEVS:NetInterfaces/uaenet
    If EXISTS C:AddNetInterface
      Run >NIL: <NIL: C:AddNetInterface DEVS:NetInterfaces/uaenet
    EndIf
  EndIf
  ;END Pi4000-WiFi
  ```
- starts the network right away and shows `ShowNetStatus`.

To undo: delete that block from `S:User-Startup` and
`DEVS:NetInterfaces/uaenet`.

## Waiting for the WLAN at the start: WaitNet (v1.54)

The Amiga is at the Workbench after a few seconds; the Pi's WLAN needs 5 to
15 seconds to connect. Whatever needs the network right at the start – an
SMB share mounted in `S:User-Startup`, a time server – can come too early and
fail. `WaitNet` waits until the WLAN is connected (30 seconds at most, and not
at all when it already is). Copy it once from `amiga/hdd/tools/waitnet` to
`C:`, then in `S:User-Startup`, after the network block and before the mount:

```
WaitNet
If NOT WARN
  ; ... mount the SMB share here ...
EndIf
```

`WaitNet 60` waits up to 60 seconds. It returns 0 when the network is there,
5 (WARN) when it did not come in time or the Pi's WLAN is off. With **Own
address in the home network** the Amiga asks the router for its address only
once the WLAN is up, which can take a few seconds more.

## By hand

**Roadshow (OS 3.2) or AmiTCP_NG:**

```
copy tools:wifi/NetInterfaces/uaenet DEVS:NetInterfaces/
AddNetInterface DEVS:NetInterfaces/uaenet
```

and the `AddNetInterface` line into `S:User-Startup`. The drawer
`AmiTCP_NG` holds the unchanged release with its own installer
(`Install-AmiTCP_NG`, needs the Installer program).

**Genesis (OS 3.5/3.9):** in the Genesis wizard pick the SANA-II driver
`uaenet.device`, unit 0, and DHCP.

**Any other stack** (Miami, AmiTCP 3/4, …): SANA-II device `uaenet.device`,
unit 0, Ethernet, DHCP – or fixed: address `10.0.2.15`, netmask
`255.255.255.0`, gateway `10.0.2.2`, name server `10.0.2.3`.

## The driver

`uaenet.device` is built into Pi4000 (in the ROM board, next to
`bmhd.device` and `uaegfx`); nothing has to be copied to `DEVS:Networks`.
It is a SANA-II 2 Ethernet device: MTU 1500, its own MAC address (`02:50:…`
from the Pi's), `CMD_READ`/`CMD_WRITE`, broadcast, `S2_READORPHAN`,
`S2_ONEVENT`, online/offline, statistics and `NSCMD_DEVICEQUERY`.
Multicast requests are accepted; only the router's traffic arrives anyway.

The router (`machine/arm/bm_anet.c`) answers DHCP and ARP itself, answers a
ping to the gateway, sends the name server's questions to the WLAN's name
server and translates the Amiga's TCP, UDP and ICMP (ping) connections to
the Pi's address (NAPT, ports 20000–29999, up to 512 at a time; TCP is
forgotten 2 hours after the last packet, UDP after 3 minutes). IPv6 is not
passed on. Speed: as fast as the WLAN and the Amiga's stack allow; the
rings between the Pi and the Amiga hold 32 packets in and 16 out.

## When it does not work

- F11 → WLAN must say **connected**.
- In a Shell: `ShowNetStatus` (or `GetNetStatus`) should show `uaenet` with
  address 10.0.2.15. `ping 10.0.2.2` tests the way to Pi4000, `ping 8.8.8.8`
  the way out, `ping aminet.net` the name server too.
- Make an empty file `log.txt` in `amiga/sys`, start again, try – the log
  shows `[UAENET]` (the Amiga's side) and `[ANET]` (the router) lines. Please
  add it to an issue.
