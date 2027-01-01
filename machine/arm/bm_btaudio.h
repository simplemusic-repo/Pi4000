/* Bluetooth audio pairing status shared by the radio service and OSD.
 * SPDX-License-Identifier: GPL-2.0-only */
#ifndef BM_BTAUDIO_H
#define BM_BTAUDIO_H
enum { BT_AUDIO_IDLE, BT_AUDIO_BUSY, BT_AUDIO_SAVED, BT_AUDIO_FAILED, BT_AUDIO_UNSAVED };
int bm_bt_found_audio(int i);
int bm_bt_found_audio_state(int i);
void bm_bt_pair_audio(int i);
enum { BT_LINK_IDLE, BT_LINK_OFF, BT_LINK_NO_BOND, BT_LINK_CONNECTING,
       BT_LINK_SDP, BT_LINK_AVDTP, BT_LINK_READY, BT_LINK_FAILED, BT_LINK_CLOSING };
int bm_bt_audio_link_state(void);
void bm_bt_audio_toggle(void);
#endif
