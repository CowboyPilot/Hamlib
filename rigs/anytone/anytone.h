// ---------------------------------------------------------------------------
//    AnyTone D578 Hamlib Backend
// ---------------------------------------------------------------------------
//
//  anytone.h
//
//  Created by Michael Black W9MDB
//  Copyright © 2023 Michael Black W9MDB.
//
//   This library is free software; you can redistribute it and/or
//   modify it under the terms of the GNU Lesser General Public
//   License as published by the Free Software Foundation; either
//   version 2.1 of the License, or (at your option) any later version.
//
//   This library is distributed in the hope that it will be useful,
//   but WITHOUT ANY WARRANTY; without even the implied warranty of
//   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
//   Lesser General Public License for more details.
//
//   You should have received a copy of the GNU Lesser General Public
//   License along with this library; if not, write to the Free Software
//   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA

#ifndef _ANYTONE_H
#define _ANYTONE_H 1

#include "hamlib/rig.h"
#include "token.h"

#define BACKEND_VER "20261207"

#define ANYTONE_RESPSZ 64

#define TOK_COMMODE TOKEN_BACKEND(1)
#define TOK_SPKMODE TOKEN_BACKEND(2)
#define TOK_HANDSPK TOKEN_BACKEND(3)
#define TOK_CLOCKSYNC TOKEN_BACKEND(4)
#define TOK_BCL TOKEN_BACKEND(5)
#define TOK_TXPROHIBIT TOKEN_BACKEND(6)
#define TOK_TALKAROUND TOKEN_BACKEND(7)
#define TOK_OPTSIG TOKEN_BACKEND(8)
#define TOK_SQLMODE TOKEN_BACKEND(9)
#define TOK_CHTYPE TOKEN_BACKEND(10)
#define TOK_COLORCODE TOKEN_BACKEND(11)
#define TOK_TIMESLOT TOKEN_BACKEND(12)
#define TOK_RADIOID TOKEN_BACKEND(13)
#define TOK_RXGROUP TOKEN_BACKEND(14)
#define TOK_ENCTYPE TOKEN_BACKEND(15)
#define TOK_ENCRYPT TOKEN_BACKEND(16)
#define TOK_CHANWRITE TOKEN_BACKEND(17)
#define TOK_VFOMODE TOKEN_BACKEND(18)
#define TOK_CHNAME TOKEN_BACKEND(19)
#define TOK_TXOFFSET TOKEN_BACKEND(20)

#define ANYTONE_CHNAME_LEN 16

// Generic "set setting" command (BT-01 cmd 0x08): 08 <id> <value> + 20 pad bytes.
// The radio ACKs with 03 08 00 00 0B. IDs below are confirmed on a D578UV
// (fw 1.22) with BT-01 fw 1.03.
#define ANYTONE_SET_SPKMODE   0x0A  // 0=mic speaker 1=radio speaker 2=both
#define ANYTONE_SET_HANDSPK   0x0B  // band on the mic speaker: 0=main 1=sub
#define ANYTONE_SET_MAXVOL    0x10  // 0=Indoor, 1..8=level 1..8
#define ANYTONE_SET_MAINVFO   0x19  // 0=A 1=B
#define ANYTONE_SET_ANASQL    0x1E  // analog squelch of the main VFO, 0=off 1..5

// Read sub-IDs (04 <sub> 00 00 00 00)
#define ANYTONE_READ_SETTINGS 0x05  // 99-byte settings block
#define ANYTONE_READ_CLOCK    0x51
#define ANYTONE_READ_STATUS   0x5E

// Byte offsets in the 0x05 settings block (payload index, incl. 04 05 header)
#define ANYTONE_SB_SQL_A      11
#define ANYTONE_SB_SQL_B      12
#define ANYTONE_SB_VFOMODE_A  15  // 1=VFO 0=channel (memory) mode
#define ANYTONE_SB_VFOMODE_B  16
#define ANYTONE_SB_MAINVFO    37
#define ANYTONE_SB_MAXVOL     49

#define ANYTONE_SQL_MAX       5
#define ANYTONE_MAXVOL_MAX    8

extern struct rig_caps anytone_d578_caps;
extern const struct confparams anytone_cfg_params[];
extern const struct confparams anytone_ext_parms[];
extern const struct confparams anytone_ext_levels[];

#include <pthread.h>
#define MUTEX(var) static pthread_mutex_t var = PTHREAD_MUTEX_INITIALIZER
#define MUTEX_LOCK(var) pthread_mutex_lock(var)
#define MUTEX_UNLOCK(var)  pthread_mutex_unlock(var)

// Button key codes from the direct serial / BT-01 mic protocol
#define ANYTONE_KEY_0     0x01
#define ANYTONE_KEY_1     0x02
#define ANYTONE_KEY_2     0x03
#define ANYTONE_KEY_3     0x04
#define ANYTONE_KEY_4     0x05
#define ANYTONE_KEY_5     0x06
#define ANYTONE_KEY_6     0x07
#define ANYTONE_KEY_7     0x08
#define ANYTONE_KEY_8     0x09
#define ANYTONE_KEY_9     0x0A
#define ANYTONE_KEY_STAR  0x0B
#define ANYTONE_KEY_HASH  0x0C
#define ANYTONE_KEY_SUBAB 0x0D
#define ANYTONE_KEY_UP    0x10
#define ANYTONE_KEY_DOWN  0x11

typedef struct _anytone_priv_data
{
    ptt_t         ptt;
    vfo_t         vfo_curr;
    volatile int  runflag;
    int           commode;
    int           spkmode;   // last value sent, -1 = unknown (radio can't report it)
    int           handspk;   // last value sent, -1 = unknown
    long          pending_offs; // Hz, offset set while simplex, 0 = none
    int           clock_sync; // 0=off 1=local 2=utc, applied in open
    int           chanwrite;  // allow writes to a side in channel mode
    char          chname[ANYTONE_CHNAME_LEN + 1]; // last name read (CHNAME)
    char          buf[64];
    pthread_mutex_t mutex;
    pthread_t     thread_id;
} anytone_priv_data_t,
* anytone_priv_data_ptr;


extern int anytone_init(RIG *rig);
extern int anytone_cleanup(RIG *rig);
extern int anytone_open(RIG *rig);
extern int anytone_close(RIG *rig);

extern int anytone_set_conf(RIG *rig, hamlib_token_t token, const char *val);
extern int anytone_get_conf(RIG *rig, hamlib_token_t token, char *val);

extern int anytone_set_ptt(RIG *rig, vfo_t vfo, ptt_t ptt);
extern int anytone_get_ptt(RIG *rig, vfo_t vfo, ptt_t *ptt);

extern int anytone_set_vfo(RIG *rig, vfo_t vfo);
extern int anytone_get_vfo(RIG *rig, vfo_t *vfo);

extern int anytone_set_freq(RIG *rig, vfo_t vfo, freq_t freq);
extern int anytone_get_freq(RIG *rig, vfo_t vfo, freq_t *freq);

extern int anytone_set_mode(RIG *rig, vfo_t vfo, rmode_t mode, pbwidth_t width);
extern int anytone_get_mode(RIG *rig, vfo_t vfo, rmode_t *mode, pbwidth_t *width);
extern int anytone_set_rptr_shift(RIG *rig, vfo_t vfo, rptr_shift_t shift);
extern int anytone_get_rptr_shift(RIG *rig, vfo_t vfo, rptr_shift_t *shift);
extern int anytone_set_rptr_offs(RIG *rig, vfo_t vfo, shortfreq_t offs);
extern int anytone_get_rptr_offs(RIG *rig, vfo_t vfo, shortfreq_t *offs);
extern int anytone_set_ctcss_tone(RIG *rig, vfo_t vfo, tone_t tone);
extern int anytone_get_ctcss_tone(RIG *rig, vfo_t vfo, tone_t *tone);
extern tone_t anytone_ctcss_list[];
extern int anytone_set_ctcss_sql(RIG *rig, vfo_t vfo, tone_t tone);
extern int anytone_get_ctcss_sql(RIG *rig, vfo_t vfo, tone_t *tone);
extern int anytone_set_dcs_code(RIG *rig, vfo_t vfo, tone_t code);
extern int anytone_get_dcs_code(RIG *rig, vfo_t vfo, tone_t *code);
extern int anytone_set_dcs_sql(RIG *rig, vfo_t vfo, tone_t code);
extern int anytone_get_dcs_sql(RIG *rig, vfo_t vfo, tone_t *code);
extern int anytone_set_func(RIG *rig, vfo_t vfo, setting_t func, int status);
extern int anytone_get_func(RIG *rig, vfo_t vfo, setting_t func, int *status);
extern int anytone_set_ext_level(RIG *rig, vfo_t vfo, hamlib_token_t token, value_t val);
extern int anytone_get_ext_level(RIG *rig, vfo_t vfo, hamlib_token_t token, value_t *val);

extern int anytone_set_level(RIG *rig, vfo_t vfo, setting_t level, value_t val);
extern int anytone_get_level(RIG *rig, vfo_t vfo, setting_t level, value_t *val);

extern int anytone_set_ext_parm(RIG *rig, hamlib_token_t token, value_t val);
extern int anytone_get_ext_parm(RIG *rig, hamlib_token_t token, value_t *val);

extern int anytone_get_dcd(RIG *rig, vfo_t vfo, dcd_t *dcd);

extern int anytone_set_mem(RIG *rig, vfo_t vfo, int ch);
extern int anytone_get_mem(RIG *rig, vfo_t vfo, int *ch);

extern int anytone_set_clock(RIG *rig, int year, int month, int day,
                             int hour, int min, int sec, double msec,
                             int utc_offset);
extern int anytone_get_clock(RIG *rig, int *year, int *month, int *day,
                             int *hour, int *min, int *sec, double *msec,
                             int *utc_offset);

#endif /* _ANYTONE_H */
