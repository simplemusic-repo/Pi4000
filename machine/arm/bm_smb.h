/* bm_smb.h — Pi4000: the SMB2 file server (bm_smb.c). SPDX-License-Identifier: MIT */
#ifndef BM_SMB_H
#define BM_SMB_H
#include <stdint.h>
typedef struct smb_conn smb_conn_t;
smb_conn_t *bm_smb_new(void);
void bm_smb_free(smb_conn_t *c);
/* one NetBIOS session message (without its 4 length bytes) -> the answer,
   with them, into out; 0 = no answer */
uint32_t bm_smb_process(smb_conn_t *c, const uint8_t *m, uint32_t n, uint8_t *out, uint32_t cap);
#define BM_SMB_OUTCAP (136 * 1024)
#endif
