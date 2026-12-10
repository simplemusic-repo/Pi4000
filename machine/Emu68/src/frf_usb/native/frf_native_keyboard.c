/* SPDX-License-Identifier: GPL-2.0-only
 * Independent HID boot keyboard to classic Amiga keyboard translator.
 */
#include "frf_native_keyboard.h"
#include <string.h>
static uint8_t usage_to_amiga(uint8_t h)
{
    static const uint8_t letters[] = {
        0x20,0x35,0x33,0x22,0x12,0x23,0x24,0x25,0x17,
        0x26,0x27,0x28,0x37,0x36,0x18,0x19,0x10,0x13,
        0x21,0x14,0x16,0x34,0x11,0x32,0x15,0x31
    };
    if (h >= 4 && h <= 0x1d) return letters[h-4];
    if (h >= 0x1e && h <= 0x26) return h - 0x1d;
    switch (h) {
    case 0x27: return 0x0a; /* zero */
    case 0x28: return 0x44; /* enter */
    case 0x29: return 0x45; /* escape */
    case 0x2a: return 0x41; /* backspace */
    case 0x2b: return 0x42; /* tab */
    case 0x2c: return 0x40; /* space */
    case 0x2d: return 0x0b; case 0x2e: return 0x0c;
    case 0x2f: return 0x1a; case 0x30: return 0x1b;
    case 0x31: return 0x0d;
    case 0x32: return 0x2b; /* Pi4000 v1.28: ISO '#' key (German keyboards) */
    case 0x64: return 0x30; /* Pi4000 v1.28: ISO '<>' key (German keyboards) */
    case 0x33: return 0x29; case 0x34: return 0x2a;
    case 0x35: return 0x00; case 0x36: return 0x38;
    case 0x37: return 0x39; case 0x38: return 0x3a;
    case 0x39: return 0x62; /* caps lock */
    case 0x49: return 0x5f; /* Insert -> Amiga Help, but not an OSD trigger */
    case 0x44: return 0x7f; /* F11 -> private FRF OSD settings event, not Amiga key */
    case 0x45: return 0x7e; /* F12 -> private FRF OSD event, not Amiga key */
    case 0x4c: return 0x46; /* delete */
    case 0x4f: return 0x4e; case 0x50: return 0x4f;
    case 0x51: return 0x4d; case 0x52: return 0x4c;
    case 0x54: return 0x5c; case 0x55: return 0x5d;
    case 0x56: return 0x4a; case 0x57: return 0x5e;
    case 0x58: return 0x43;
    case 0x59: return 0x1d; case 0x5a: return 0x1e;
    case 0x5b: return 0x1f; case 0x5c: return 0x2d;
    case 0x5d: return 0x2e; case 0x5e: return 0x2f;
    case 0x5f: return 0x3d; case 0x60: return 0x3e;
    case 0x61: return 0x3f; case 0x62: return 0x0f;
    case 0x63: return 0x3c;
    default:
        if (h >= 0x3a && h <= 0x43) return 0x50 + (h - 0x3a);
        return 0xff;
    }
}
/* This event goes to core 0 via an atomic request flag; USB core 1
 * must not manipulate the AGA HVS or its OSD state directly. */
extern void frf_vcia_osd_hotkey(void);
/* Guest 68k reset request is consumed by the emulator execution loop,
 * never executed by the TinyUSB worker. Weak allows host-only key tests. */
extern void frf_vcia_guest_soft_reset_request(void) __attribute__((weak));
static int contains(const uint8_t *keys, uint8_t key)
{
    for (unsigned i=0; i<6; ++i) if (keys[i] == key) return 1;
    return 0;
}
static void output(struct frf_native_keyboard *state, frf_key_emit_fn emit,
                   void *ctx, uint8_t raw, int release)
{
    if (raw != 0xff) {
        emit(ctx, raw | (release ? 0x80u : 0u));
        state->transitions++;
#if defined(__aarch64__)
        {   extern void bm_log_ev(int, int, int, uint32_t) __attribute__((weak));
            if (bm_log_ev) bm_log_ev(1, raw, release, 0); }
#endif
#if defined(__aarch64__)
        extern volatile uint32_t bm_kbd_hold_max_us __attribute__((weak));
        if (raw >= 0x4C && raw <= 0x4F && &bm_kbd_hold_max_us) {
            /* Pi4000 diagnosis: how long a cursor key stayed down in the
               keyboard's own reports (a short tap held for long = the
               key-up came late from USB) */
            static uint64_t down_at[4];
            uint64_t t, f;
            __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t));
            __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
            if (!release) down_at[raw - 0x4C] = t;
            else if (down_at[raw - 0x4C]) {
                uint32_t us = (uint32_t)((t - down_at[raw - 0x4C]) * 1000000u / f);
                if (us > bm_kbd_hold_max_us) bm_kbd_hold_max_us = us;
                down_at[raw - 0x4C] = 0;
            }
        }
#endif
    }
}
int frf_native_keyboard_take_reboot(struct frf_native_keyboard *s)
{
    if (!s || !s->host_reboot_pending) return 0;
    s->host_reboot_pending=0;
    return 1;
}
void frf_native_keyboard_report(struct frf_native_keyboard *s,
                                const uint8_t report[8],
                                frf_key_emit_fn emit, void *ctx)
{
    if (!s || !report || !emit) return;
#if defined(__aarch64__)
    {   extern void bm_log_ev(int, int, int, uint32_t) __attribute__((weak));
        if (bm_log_ev) bm_log_ev(4, report[0], 0, ((uint32_t)report[2] << 24) | ((uint32_t)report[3] << 16) |
                                                  ((uint32_t)report[4] << 8) | report[5]); }
#endif
    const uint8_t modifiers = report[0];
    const uint8_t *keys = report + 2;
    static const uint8_t mod_map[8] = {
        0x63,0x60,0x64,0x66,0x7d,0x61,0x65,0x67
    };
    /* HID error rollover: do not release all keys on a corrupt report. */
    for (unsigned i=0; i<6; ++i)
        if (keys[i] >= 1 && keys[i] <= 3) return;
    /* Host-only Pi reboot: CTRL (either side) + LEFT SHIFT + F11.
       USB HID modifier bits: LCTRL=0x01, LSHIFT=0x02, RCTRL=0x10;
       F11 usage=0x44. Edge-triggered: holding the chord cannot
       repeatedly reboot the Pi. Do not send F11 to Amiga guest. */
    const uint8_t chord=(uint8_t)(((modifiers & 0x11u)!=0u) &&
                           ((modifiers & 0x02u)!=0u) &&
                           ((modifiers & 0x04u)==0u) &&
                           (contains(keys,0x44u) || contains(keys,0x2Au)));   /* F11, or Backspace (Pi 400) */
    if(chord && !s->host_reboot_held) s->host_reboot_pending=1u;
    s->host_reboot_held=chord;
    /* Pi4000: switch off - Fn+F10 on the Pi 400 (its power key, HID Power
       0x66), Ctrl+F10 elsewhere. Edge triggered; the menu's "Ausschalten"
       does the rest (drives written back first). */
    {
        static uint8_t power_held;
        const uint8_t power = (uint8_t)(contains(keys, 0x66u) ||
                              (((modifiers & 0x11u) != 0u) && contains(keys, 0x43u)));
        extern void bm_power_key_request(void) __attribute__((weak));
        if (power && !power_held && bm_power_key_request) bm_power_key_request();
        power_held = power;
    }
    /* Detect chord directly from the REAL TinyUSB HID boot report.
     * LCtrl=bit0, LAlt=bit2, LShift=bit1, F12=usage 0x45.
     * Do not depend on the Amiga raw-key translation order. */
    const uint8_t osd_chord=(uint8_t)((modifiers & 0x01u) &&
                     (modifiers & 0x06u) && contains(keys,0x45u));
    if(osd_chord && !s->osd_hotkey_held) frf_vcia_osd_hotkey();
    s->osd_hotkey_held=osd_chord;
    /* Amiga soft reset: Ctrl+both Windows (Amiga) modifiers, or
     * Ctrl+LEFT Alt+F11. USB HID: Ctrl 0x11; LGUI 0x08;
     * RGUI 0x80; LAlt 0x04; F11 0x44. Distinct from Pi reboot:
     * Ctrl+LEFT Shift+F11. Edge triggered; no host restart. */
    const uint8_t soft_reset=(uint8_t)(((modifiers & 0x11u)!=0u) &&
        (((modifiers & 0x88u)==0x88u) ||
        ((modifiers & 0x04u) && contains(keys,0x44u))));
    if(soft_reset && !s->guest_soft_reset_held &&
       frf_vcia_guest_soft_reset_request)
        frf_vcia_guest_soft_reset_request();
    s->guest_soft_reset_held=soft_reset;
    /* Pi4000: the keyboard joystick's fire key (left Ctrl, left Alt) is
       fire, not a key: alone it never reaches the Amiga - games paused on
       it. Only with another key (Ctrl+C in a Shell) does the Amiga get it,
       just before that key. Keypad 0/5 (keypad layout) stay out entirely. */
    extern volatile int bm_kbjoy_layout;
    static uint8_t fire_mod_sent;
    const int kl = bm_kbjoy_layout;
    const uint8_t fire_mod = kl == 1 ? 0x01u : kl == 3 ? 0x04u : 0u;
    for (unsigned i=0; i<8; ++i) {
        uint8_t bit = (uint8_t)(1u << i);
        if ((s->modifiers ^ modifiers) & bit) {
            int up = !(modifiers & bit);
            if (bit & fire_mod) {
                if (!up || !(fire_mod_sent & bit)) continue;   /* fire: kept back */
            }
            if (up) fire_mod_sent &= (uint8_t)~bit;
            output(s, emit, ctx, mod_map[i], up);
        }
    }
    for (unsigned i=0; i<6; ++i) {
        uint8_t k = s->keys[i];
        if (kl == 2 && (k == 0x62 || k == 0x5D)) continue;   /* keypad fire */
        if (k == 0x46) continue;                                /* Print: never an Amiga key */
        if (k>=4 && !contains(keys,k) && k!=0x53 && k!=0x47) {
            if(k==0x45 && (s->modifiers & 0x01u) && (s->modifiers & 0x06u)) continue;
            if(k==0x44 && ((s->modifiers & 0x11u)!=0u) &&
                 ((s->modifiers & 0x06u)!=0u)) continue;
            if(k==0x2A && ((s->modifiers & 0x11u)!=0u) && (s->modifiers & 0x02u)) continue;   /* Pi restart chord */
            if(k==0x43 && ((s->modifiers & 0x11u)!=0u)) continue;   /* Ctrl+F10: switch off */
            output(s,emit,ctx,usage_to_amiga(k),1);
        }
    }
    for (unsigned i=0; i<6; ++i) {
        uint8_t k=keys[i];
        if (k == 0x46 && !contains(s->keys,k)) {              /* Pi4000: Print (Druck) = screenshot */
            extern void bm_shot_request(void) __attribute__((weak));
            if (bm_shot_request) bm_shot_request();
            continue;
        }
        if (k == 0x46) continue;
        if (kl == 2 && (k == 0x62 || k == 0x5D)) continue;   /* keypad fire */
        if (k>=4 && !contains(s->keys,k) && k!=0x53 && k!=0x47) {
            if(k==0x45 && osd_chord)continue;
            if(k==0x44 && ((modifiers & 0x11u)!=0u) &&
                 ((modifiers & 0x06u)!=0u))continue;
            if(k==0x2A && ((modifiers & 0x11u)!=0u) && (modifiers & 0x02u))continue;   /* Pi restart chord */
            if(k==0x43 && ((modifiers & 0x11u)!=0u))continue;   /* Ctrl+F10: switch off */
            /* a key with the fire modifier held that is not a direction:
               now the Amiga gets the modifier, first */
            if (fire_mod && (modifiers & fire_mod) && !(fire_mod_sent & fire_mod)) {
                int dir = kl == 1 ? (k >= 0x4F && k <= 0x52)
                                  : (k == 0x1A || k == 0x16 || k == 0x04 || k == 0x07);
                if (!dir) {
                    output(s, emit, ctx, mod_map[fire_mod == 0x01u ? 0 : 2], 0);
                    fire_mod_sent |= fire_mod;
                }
            }
            output(s,emit,ctx,usage_to_amiga(k),0);
        }
    }
    s->modifiers=modifiers;
    memcpy(s->keys,keys,6);
    s->reports++;
    {   /* BM-Amiga: keyboard joystick on port 2, as in Amiberry / BMCA. The
           keys still reach the Amiga as keys (pinball games need them). */
        extern volatile int bm_kbjoy_layout;
        extern void aga_virtual_kbjoy_set(unsigned dirs, unsigned fire) __attribute__((weak));
        unsigned d = 0, f = 0;
        switch (bm_kbjoy_layout) {
        case 1:                                  /* arrows + left Ctrl */
            d = (contains(keys,0x52u) ? 1u : 0u) | (contains(keys,0x51u) ? 2u : 0u) |
                (contains(keys,0x50u) ? 4u : 0u) | (contains(keys,0x4Fu) ? 8u : 0u);
            f = (modifiers & 0x01u) ? 1u : 0u;
            break;
        case 2:                                  /* keypad 8 2 4 6, fire 0 or 5 */
            d = (contains(keys,0x60u) ? 1u : 0u) | (contains(keys,0x5Au) ? 2u : 0u) |
                (contains(keys,0x5Cu) ? 4u : 0u) | (contains(keys,0x5Eu) ? 8u : 0u);
            f = (contains(keys,0x62u) || contains(keys,0x5Du)) ? 1u : 0u;
            break;
        case 3:                                  /* W S A D, fire left Alt */
            d = (contains(keys,0x1Au) ? 1u : 0u) | (contains(keys,0x16u) ? 2u : 0u) |
                (contains(keys,0x04u) ? 4u : 0u) | (contains(keys,0x07u) ? 8u : 0u);
            f = (modifiers & 0x04u) ? 1u : 0u;
            break;
        }
        if (aga_virtual_kbjoy_set) aga_virtual_kbjoy_set(d, f);
    }
}
