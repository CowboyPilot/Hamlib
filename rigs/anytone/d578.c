// ---------------------------------------------------------------------------
//   Anytone D578UVIII
// ---------------------------------------------------------------------------
//
//  d578.c
//
//  Created by Michael Black W9MDB
//  Copyright © 2023, Michael Black W9MDB.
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

#include "anytone.h"
#include "idx_builtin.h"
#include "tones.h"

#define D578_VFO (RIG_VFO_A|RIG_VFO_B)
#define D578_MODES (RIG_MODE_FM|RIG_MODE_AM)

// ---------------------------------------------------------------------------
// Backend configuration parameters
//
// commode=0 (default): direct serial mic protocol — PTT only, no lockout
// commode=1: BT-01 ADATA/COM MODE — adds freq, VFO, clock control but
//            locks the radio display to "EXTERNAL CABLE MODE"
//
// Usage: rigctl -m 37001 -C commode=1 -s 115200 -r /dev/ttyUSB0
//        add -C clock_sync=local (or utc) to set the radio clock on open
// ---------------------------------------------------------------------------
const struct confparams anytone_cfg_params[] =
{
    {
        TOK_COMMODE, "commode", "COM Mode",
        "Enable ADATA/COM MODE for freq/vfo/clock (locks radio display)",
        "0", RIG_CONF_CHECKBUTTON, { }
    },
    {
        TOK_CLOCKSYNC, "clock_sync", "Clock sync",
        "Set radio clock from host on open: off, local or utc (needs commode=1)",
        "off", RIG_CONF_STRING, { }
    },
    {
        TOK_CHANWRITE, "chanwrite", "Write channels",
        "Allow channel writes to a side in channel (memory) mode; they change the stored channel",
        "0", RIG_CONF_CHECKBUTTON, { }
    },
    { RIG_CONF_END, NULL, }
};

// Speaker routing (commode=1). rigctl: P SPKMODE 2 / P HANDSPK 0
const struct confparams anytone_ext_parms[] =
{
    {
        TOK_SPKMODE, "SPKMODE", "Speaker mode", "Speaker: 0=Mic 1=Radio 2=Both",
        NULL, RIG_CONF_COMBO, { .c = { .combostr = { "Mic", "Radio", "Both", NULL } } }
    },
    {
        TOK_HANDSPK, "HANDSPK", "Mic speaker band", "Band on mic speaker: 0=Main 1=Sub",
        NULL, RIG_CONF_COMBO, { .c = { .combostr = { "Main", "Sub", NULL } } }
    },
    { RIG_CONF_END, NULL, }
};

// Per-channel (per-VFO) extras, commode=1. rigctl: L VFOA BCL 2, L VFOA SQLMODE 1
const struct confparams anytone_ext_levels[] =
{
    {
        TOK_BCL, "BCL", "Busy lock", "Busy lock: 0=Off 1=Different CDT 2=Channel free",
        NULL, RIG_CONF_COMBO, { .c = { .combostr = { "Off", "DiffCDT", "ChanFree", NULL } } }
    },
    {
        TOK_TXPROHIBIT, "TXPROHIBIT", "TX prohibit", "Block transmit on this channel",
        NULL, RIG_CONF_CHECKBUTTON, { }
    },
    {
        TOK_TALKAROUND, "TALKAROUND", "Talk around", "Transmit on the RX frequency",
        NULL, RIG_CONF_CHECKBUTTON, { }
    },
    {
        TOK_OPTSIG, "OPTSIG", "Optional signal", "0=Off 1=DTMF 2=2Tone 3=5Tone",
        NULL, RIG_CONF_COMBO, { .c = { .combostr = { "Off", "DTMF", "2Tone", "5Tone", NULL } } }
    },
    {
        TOK_SQLMODE, "SQLMODE", "Squelch mode", "0=SQ 1=CDT 2=TON 3=C&T 4=C|T",
        NULL, RIG_CONF_COMBO, { .c = { .combostr = { "SQ", "CDT", "TON", "C&T", "C|T", NULL } } }
    },
    {
        TOK_CHTYPE, "CHTYPE", "Channel type", "0=Analog 1=Digital 2=A+D TX A 3=A+D TX D",
        NULL, RIG_CONF_COMBO, { .c = { .combostr = { "Analog", "Digital", "A+D_TXA", "A+D_TXD", NULL } } }
    },
    {
        TOK_COLORCODE, "COLORCODE", "Color code", "DMR color code 0-15",
        NULL, RIG_CONF_INT, { .n = { 0, 15, 1 } }
    },
    {
        TOK_TIMESLOT, "TIMESLOT", "Time slot", "0=TS1 1=TS2",
        NULL, RIG_CONF_COMBO, { .c = { .combostr = { "TS1", "TS2", NULL } } }
    },
    {
        TOK_RADIOID, "RADIOID", "Radio ID", "Index into the radio's Radio ID list (0 = first)",
        NULL, RIG_CONF_INT, { .n = { 0, 249, 1 } }
    },
    {
        TOK_RXGROUP, "RXGROUP", "RX group list", "Index of the RX group list (read only)",
        NULL, RIG_CONF_INT, { .n = { 0, 255, 1 } }
    },
    {
        TOK_CHNAME, "CHNAME", "Channel name", "Name of the channel shown on the side (read only)",
        NULL, RIG_CONF_STRING, { }
    },
    {
        TOK_TXOFFSET, "TXOFFSET", "TX offset", "Signed repeater offset in Hz, 0 = simplex (read only)",
        NULL, RIG_CONF_INT, { .n = { -500000000, 500000000, 10 } }
    },
    {
        TOK_VFOMODE, "VFOMODE", "VFO/channel mode", "Side mode: 0=Channel (memory) 1=VFO",
        NULL, RIG_CONF_COMBO, { .c = { .combostr = { "Channel", "VFO", NULL } } }
    },
    {
        TOK_ENCTYPE, "ENCTYPE", "Encrypt type", "DMR encryption type: 0=AES 1=ARC4",
        NULL, RIG_CONF_COMBO, { .c = { .combostr = { "AES", "ARC4", NULL } } }
    },
    {
        TOK_ENCRYPT, "ENCRYPT", "Digi encrypt", "DMR encryption key index for the current type, 0=off",
        NULL, RIG_CONF_INT, { .n = { 0, 255, 1 } }
    },
    { RIG_CONF_END, NULL, }
};

// ---------------------------------------------------------------------------
// Rig 37001 — AT-D578UVIII
//
// Default: direct serial mic protocol with PTT only.
// With -C commode=1: enters BT-01 COM MODE for freq/vfo/clock control.
// ---------------------------------------------------------------------------
struct rig_caps anytone_d578_caps =
{
    RIG_MODEL(RIG_MODEL_ATD578UVIII),
    .model_name         =  "AT-D578UVIII",
    .mfg_name           =  "AnyTone",
    .version            =  BACKEND_VER ".0",
    .copyright          =  "Michael Black W9MDB: GNU LGPL",
    .status             =  RIG_STATUS_BETA,
    .rig_type           =  RIG_TYPE_TRANSCEIVER,
    .ptt_type           =  RIG_PTT_RIG,
    .dcd_type           =  RIG_DCD_RIG,
    .port_type          =  RIG_PORT_SERIAL,
    .serial_rate_min    =  115200,
    .serial_rate_max    =  115200,
    .serial_data_bits   =  8,
    .serial_stop_bits   =  1,
    .serial_parity      =  RIG_PARITY_NONE,
    .serial_handshake   =  RIG_HANDSHAKE_NONE,
    .write_delay        =  0,
    .post_write_delay   =  0,
    .timeout            =  1000,
    .retry              =  3,

    .has_get_func       =  RIG_FUNC_REV,
    .has_set_func       =  RIG_FUNC_REV,
    .has_get_level      =  RIG_LEVEL_AF | RIG_LEVEL_SQL | RIG_LEVEL_RFPOWER,
    .has_set_level      =  RIG_LEVEL_AF | RIG_LEVEL_SQL | RIG_LEVEL_RFPOWER,
    .level_gran         =
    {
        [LVL_AF]  = { .min = { .f = 0 }, .max = { .f = 1 }, .step = { .f = 1.0f / 8 } },
        [LVL_SQL] = { .min = { .f = 0 }, .max = { .f = 1 }, .step = { .f = 1.0f / 5 } },
        [LVL_RFPOWER] = { .min = { .f = 0 }, .max = { .f = 1 }, .step = { .f = 1.0f / 3 } },
    },
    .extparms           =  anytone_ext_parms,
    .extlevels          =  anytone_ext_levels,
    .parm_gran          =  {},
    .ctcss_list         =  anytone_ctcss_list,
    .dcs_list           =  common_dcs_list,
    // The backend addresses VFO A/B itself (record reads per side; writes
    // that need the main side switch it internally), so the frontend must
    // not swap the radio's main VFO around these calls.
    .targetable_vfo     =  RIG_TARGETABLE_FREQ | RIG_TARGETABLE_MODE |
                           RIG_TARGETABLE_TONE | RIG_TARGETABLE_FUNC |
                           RIG_TARGETABLE_LEVEL | RIG_TARGETABLE_MEM,
    .transceive         =  0,

    .rx_range_list1 =
    {
        { MHz(108), MHz(174), D578_MODES, -1, -1, D578_VFO },
        { MHz(222), MHz(225), D578_MODES, -1, -1, D578_VFO },
        { MHz(420), MHz(450), D578_MODES, -1, -1, D578_VFO },
        RIG_FRNG_END,
    },

    .filters =
    {
        { RIG_MODE_FM, kHz(25) },
        { RIG_MODE_FM, kHz(12.5) },
        RIG_FLT_END,
    },

    .tx_range_list1 =
    {
        { MHz(144), MHz(148), D578_MODES, W(1), W(55), D578_VFO },
        { MHz(222), MHz(225), D578_MODES, W(1), W(40), D578_VFO },
        { MHz(420), MHz(450), D578_MODES, W(1), W(25), D578_VFO },
        RIG_FRNG_END,
    },

    .cfgparams          =  anytone_cfg_params,
    .set_conf           =  anytone_set_conf,
    .get_conf           =  anytone_get_conf,

    .rig_init           =  anytone_init,
    .rig_cleanup        =  anytone_cleanup,
    .rig_open           =  anytone_open,
    .rig_close          =  anytone_close,

    .get_vfo            =  anytone_get_vfo,
    .set_vfo            =  anytone_set_vfo,

    .get_ptt            =  anytone_get_ptt,
    .set_ptt            =  anytone_set_ptt,

    .set_freq           =  anytone_set_freq,
    .get_freq           =  anytone_get_freq,

    .set_mode           =  anytone_set_mode,
    .get_mode           =  anytone_get_mode,
    .set_rptr_shift     =  anytone_set_rptr_shift,
    .get_rptr_shift     =  anytone_get_rptr_shift,
    .set_rptr_offs      =  anytone_set_rptr_offs,
    .get_rptr_offs      =  anytone_get_rptr_offs,
    .set_ctcss_tone     =  anytone_set_ctcss_tone,
    .get_ctcss_tone     =  anytone_get_ctcss_tone,

    .set_ctcss_sql      =  anytone_set_ctcss_sql,
    .get_ctcss_sql      =  anytone_get_ctcss_sql,
    .set_dcs_code       =  anytone_set_dcs_code,
    .get_dcs_code       =  anytone_get_dcs_code,
    .set_dcs_sql        =  anytone_set_dcs_sql,
    .get_dcs_sql        =  anytone_get_dcs_sql,
    .set_func           =  anytone_set_func,
    .get_func           =  anytone_get_func,
    .set_ext_level      =  anytone_set_ext_level,
    .get_ext_level      =  anytone_get_ext_level,

    .set_level          =  anytone_set_level,
    .get_level          =  anytone_get_level,
    .set_ext_parm       =  anytone_set_ext_parm,
    .get_ext_parm       =  anytone_get_ext_parm,
    .get_dcd            =  anytone_get_dcd,

    .set_mem            =  anytone_set_mem,
    .get_mem            =  anytone_get_mem,

    .set_clock          =  anytone_set_clock,
    .get_clock          =  anytone_get_clock,

    .hamlib_check_rig_caps = HAMLIB_CHECK_RIG_CAPS
};

// ---------------------------------------------------------------------------
//    END OF FILE
// ---------------------------------------------------------------------------
