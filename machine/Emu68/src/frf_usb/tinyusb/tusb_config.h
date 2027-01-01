/* SPDX-License-Identifier: GPL-2.0-only
 * EMU68AGA native USB TinyUSB host configuration.
 * Separate experimental firmware backend. NO public release until hardware tests.
 */
#pragma once
#define CFG_TUSB_MCU OPT_MCU_BCM2837
#define CFG_TUSB_OS OPT_OS_NONE
#define CFG_TUSB_RHPORT0_MODE (OPT_MODE_HOST | OPT_MODE_HIGH_SPEED)
#define CFG_TUH_ENABLED 1
#define CFG_TUH_MAX_SPEED OPT_MODE_HIGH_SPEED
#define CFG_TUH_HUB 4
#define CFG_TUH_DEVICE_MAX 16
/* R12 only provided 256 bytes by default. Several modern controller
 * HID configurations/reports are larger; otherwise the class won't mount
 * and the device appears invisible even after successful USB enumeration. */
#define CFG_TUH_ENUMERATION_BUFSIZE 1024
#define CFG_TUH_HID 8
#define CFG_TUH_MSC 4
#define CFG_TUH_MIDI 4
#define CFG_TUH_MIDI_STREAM_API 0
#define CFG_TUH_MSC_MAXLUN 1
/* Pi4000: transfers with a callback, for the Amiga's devices (frf_usb_relay.c) */
#define CFG_TUH_API_EDPT_XFER 1
/* 2W_Amiga: a USB sound card (frf_tinyusb_audio.c). One device, UAC 1 and 2.
 * The stream FIFO holds ~11 ms at 44.1 kHz 16-bit stereo. */
#define CFG_TUH_AUDIO 1
#define CFG_TUH_AUDIO_MAX 1
#define CFG_TUH_AUDIO_PROTOCOLS 3
#define CFG_TUH_AUDIO_STREAM_BUFSIZE 2048
/* Pi4000: a real floppy drive (frf_tinyusb_floppy.c): a Greaseweazle (CDC ACM)
 * or a DrawBridge (FTDI). The serial settings are sent by frf_tinyusb_floppy.c
 * itself (no CFG_TUH_CDC_LINE_*_ON_ENUM). 16 KB in: ~80 ms of a 2 Mbaud stream. */
#define CFG_TUH_CDC 2
#define CFG_TUH_CDC_FTDI 1
#define CFG_TUH_CDC_RX_BUFSIZE 16384
#define CFG_TUH_CDC_TX_BUFSIZE 1024
/* 2W_Amiga: hub + keyboard + stick + pad + sound card (with its own HID)
 * came close to hcd_dwc2's default 16 open endpoints (EP0s included) */
#define CFG_TUH_DWC2_ENDPOINT_MAX 32u
#define CFG_TUSB_MEM_ALIGN __attribute__((aligned(64)))
#define CFG_TUSB_DEBUG 0
#define CFG_TUH_DWC2_DMA_ENABLE 1
#define CFG_TUH_DWC2_SLAVE_ENABLE 0

#define CFG_TUSB_FIFO_HWFIFO_CUSTOM_WRITE 1
#define CFG_TUSB_FIFO_HWFIFO_CUSTOM_READ 1

/* BCM2837 A53 D-cache uses 64-byte lines. GPU bus uses 0xC0000000 alias. */
#define CFG_TUH_MEM_DCACHE_ENABLE 1
#define CFG_TUSB_MEM_DCACHE_LINE_SIZE 64
