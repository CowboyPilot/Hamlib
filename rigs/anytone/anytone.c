// ---------------------------------------------------------------------------
//    AnyTone D578 Hamlib Backend
// ---------------------------------------------------------------------------
//
//  anytone.c
//
//  Created by Michael Black W9MDB
//  Copyright © 2023 Michael Black W9MDB.
//
//  Protocol analysis and fixes based on jrobertfisher's AT-D578UV-software-mic
//  BT-01 Bluetooth microphone protocol capture.
//  https://github.com/jrobertfisher/AT-D578UV-software-mic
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

// ---------------------------------------------------------------------------
//    SYSTEM INCLUDES
// ---------------------------------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <strings.h>
#include <time.h>

// ---------------------------------------------------------------------------
//    HAMLIB INCLUDES
// ---------------------------------------------------------------------------

#include "hamlib/config.h"
#include "hamlib/rig.h"
#include "hamlib/port.h"
#include "hamlib/rig_state.h"
#include "serial.h"
#include "misc.h"
#include "register.h"
#include "riglist.h"

// ---------------------------------------------------------------------------
//    ANYTONE INCLUDES
// ---------------------------------------------------------------------------

#include "anytone.h"

static int anytone_transaction(RIG *rig, unsigned char *cmd, int cmd_len,
                        unsigned char *reply, int reply_len, int expected_len);
static int anytone_sync_clock(RIG *rig, int mode);

DECLARE_INITRIG_BACKEND(anytone)
{
    int retval = RIG_OK;

    rig_register(&anytone_d578_caps);

    return retval;
}

// ---------------------------------------------------------------------------
// proberig_anytone
// ---------------------------------------------------------------------------
DECLARE_PROBERIG_BACKEND(anytone)
{
    int retval = RIG_OK;

    if (!port)
    {
        return RIG_MODEL_NONE;
    }

    if (port->type.rig != RIG_PORT_SERIAL)
    {
        return RIG_MODEL_NONE;
    }

    port->write_delay = port->post_write_delay = 0;
    port->parm.serial.stop_bits = 1;
    port->retry = 1;

    retval = serial_open(port);

    if (retval != RIG_OK)
    {
        retval = -RIG_EIO;
    }

    return retval;
}

// ---------------------------------------------------------------------------
// Keep-alive thread — branches on commode flag
//
// commode=0: sends raw 0x06 byte every second
// commode=1: sends +ADATA:00,001\r\n a \r\n every second
// ---------------------------------------------------------------------------
static void *anytone_thread(void *vrig)
{
    RIG *rig = (RIG *)vrig;
    hamlib_port_t *rp = RIGPORT(rig);
    anytone_priv_data_t *p = STATE(rig)->priv;

    rig_debug(RIG_DEBUG_TRACE, "%s: anytone_thread started (commode=%d)\n",
              __func__, p->commode);
    p->runflag = 1;

    // ADATA heartbeat: +ADATA:00,001\r\na\r\n (18 bytes)
    unsigned char keepalive_adata[] = {
        0x2B, 0x41, 0x44, 0x41, 0x54, 0x41, 0x3A, 0x30,
        0x30, 0x2C, 0x30, 0x30, 0x31, 0x0D, 0x0A,
        0x61,
        0x0D, 0x0A
    };

    // Raw mic heartbeat: single 0x06 byte
    unsigned char keepalive_mic[] = { 0x06 };

    unsigned char *ka = p->commode ? keepalive_adata : keepalive_mic;
    int ka_len = p->commode ? (int)sizeof(keepalive_adata) : (int)sizeof(keepalive_mic);

    while (p->runflag)
    {
        // Skip keepalive if a raw command (rig_send_raw / rigctld 'w')
        // or a backend transaction is in progress
        if (STATE(rig)->transaction_active)
        {
            hl_usleep(1000 * 1000);
            continue;
        }

        if (pthread_mutex_trylock(&p->mutex) != 0)
        {
            hl_usleep(1000 * 1000);
            continue;
        }

        enum rig_debug_level_e debug_level_save;
        rig_get_debug(&debug_level_save);

        if (rig_need_debug(RIG_DEBUG_CACHE) == 0)
        {
            rig_set_debug(RIG_DEBUG_WARN);
        }

        write_block(rp, ka, ka_len);
        rig_flush(rp);

        if (rig_need_debug(RIG_DEBUG_CACHE) == 0)
        {
            rig_set_debug(debug_level_save);
        }

        MUTEX_UNLOCK(&p->mutex);
        hl_usleep(1000 * 1000);
    }

    return NULL;
}

// ---------------------------------------------------------------------------
// anytone_send
// ---------------------------------------------------------------------------
static int anytone_send(RIG *rig, unsigned char *cmd, int cmd_len)
{
    int retval = RIG_OK;
    hamlib_port_t *rp = RIGPORT(rig);

    ENTERFUNC;

    rig_flush(rp);

    retval = write_block(rp, cmd, cmd_len);

    RETURNFUNC(retval);
}

// ---------------------------------------------------------------------------
// anytone_receive
// ---------------------------------------------------------------------------
static int anytone_receive(RIG *rig, unsigned char *buf, int buf_len,
                           int expected)
{
    int retval = RIG_OK;
    hamlib_port_t *rp = RIGPORT(rig);

    ENTERFUNC;

    retval = read_block(rp, buf, expected);

    if (retval > 0)
    {
        rig_debug(RIG_DEBUG_VERBOSE, "%s: read %d bytes\n", __func__, retval);
        retval = RIG_OK;
    }

    RETURNFUNC(retval);
}

// ---------------------------------------------------------------------------
// anytone_transaction
// ---------------------------------------------------------------------------
static int anytone_transaction(RIG *rig, unsigned char *cmd, int cmd_len,
                        unsigned char *reply, int reply_len, int expected_len)
{
    int retval = RIG_OK;

    ENTERFUNC;

    retval = anytone_send(rig, cmd, cmd_len);

    if (retval == RIG_OK && expected_len != 0)
    {
        int len = anytone_receive(rig, reply, reply_len, expected_len);
        rig_debug(RIG_DEBUG_VERBOSE, "%s(%d): rx len=%d\n", __func__, __LINE__,
                  len);
    }

    RETURNFUNC(retval);
}

// ---------------------------------------------------------------------------
// ADATA helpers (commode=1). Caller must hold p->mutex.
//
// Frames are "+ADATA:00,NNN\r\n" + NNN payload bytes + "\r\n" in both
// directions. The radio ACKs our 1 s keepalive with payload 03 61 ..; such a
// late ACK can land in front of the reply we want, so it is skipped.
// ---------------------------------------------------------------------------
static int anytone_adata_read(RIG *rig, unsigned char *payload, int maxlen)
{
    hamlib_port_t *rp = RIGPORT(rig);
    int tries;

    for (tries = 0; tries < 4; tries++)
    {
        unsigned char hdr[15];
        unsigned char buf[300];
        int len, n;

        n = read_block(rp, hdr, sizeof(hdr));

        if (n != (int)sizeof(hdr))
        {
            return -RIG_ETIMEOUT;
        }

        if (memcmp(hdr, "+ADATA:", 7) != 0 || hdr[9] != ','
                || hdr[10] < '0' || hdr[10] > '9'
                || hdr[11] < '0' || hdr[11] > '9'
                || hdr[12] < '0' || hdr[12] > '9')
        {
            rig_debug(RIG_DEBUG_ERR, "%s: bad ADATA header\n", __func__);
            rig_flush(rp);
            return -RIG_EPROTO;
        }

        len = (hdr[10] - '0') * 100 + (hdr[11] - '0') * 10 + (hdr[12] - '0');

        if (len + 2 > (int)sizeof(buf))
        {
            rig_flush(rp);
            return -RIG_EPROTO;
        }

        n = read_block(rp, buf, len + 2);

        if (n != len + 2)
        {
            return -RIG_ETIMEOUT;
        }

        if (len >= 2 && buf[0] == 0x03 && buf[1] == 0x61)
        {
            continue;   // keepalive ACK
        }

        if (len > maxlen)
        {
            len = maxlen;
        }

        memcpy(payload, buf, len);
        return len;
    }

    return -RIG_EPROTO;
}

static int anytone_adata_xfer(RIG *rig, const unsigned char *payload, int len,
                              unsigned char *reply, int reply_max)
{
    hamlib_port_t *rp = RIGPORT(rig);
    unsigned char frame[17 + 160];   // header + largest payload (0x57: 145)
    int n;

    if (len + 17 > (int)sizeof(frame))
    {
        return -RIG_EINTERNAL;
    }

    n = snprintf((char *)frame, sizeof(frame), "+ADATA:00,%03d\r\n", len);
    memcpy(frame + n, payload, len);
    n += len;
    frame[n++] = '\r';
    frame[n++] = '\n';

    rig_flush(rp);
    n = write_block(rp, frame, n);

    if (n != RIG_OK || reply == NULL)
    {
        return n;
    }

    return anytone_adata_read(rig, reply, reply_max);
}

// Read radio data: 04 <sub> 00 00 00 00 -> reply starting 04 <sub>
static int anytone_read_sub(RIG *rig, unsigned char sub, unsigned char *reply,
                            int reply_max)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char cmd[6] = { 0x04, sub, 0x00, 0x00, 0x00, 0x00 };
    int n, tries;

    MUTEX_LOCK(&p->mutex);

    for (tries = 0; tries < 2; tries++)
    {
        n = anytone_adata_xfer(rig, cmd, sizeof(cmd), reply, reply_max);

        if (n >= 2 && reply[0] == 0x04 && reply[1] == sub)
        {
            break;
        }

        if (n >= 0)
        {
            n = -RIG_EPROTO;
        }
    }

    MUTEX_UNLOCK(&p->mutex);

    if (n < 0)
    {
        rig_debug(RIG_DEBUG_ERR, "%s: read 0x%02x failed: %s\n", __func__, sub,
                  rigerror(n));
    }

    return n;
}

// Change a radio setting the way the BT-01 menus do: 08 <id> <value> + 20 x 00.
// The radio drops commands sent back-to-back, so wait for the ACK each time.
static int anytone_set_setting(RIG *rig, unsigned char id, unsigned char value)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char cmd[23] = { 0x08, id, value };
    unsigned char reply[16];
    int n;

    rig_debug(RIG_DEBUG_VERBOSE, "%s: id=0x%02x value=%d\n", __func__, id,
              value);

    MUTEX_LOCK(&p->mutex);
    n = anytone_adata_xfer(rig, cmd, sizeof(cmd), reply, sizeof(reply));
    MUTEX_UNLOCK(&p->mutex);

    if (n < 2 || reply[0] != 0x03 || reply[1] != 0x08)
    {
        rig_debug(RIG_DEBUG_ERR, "%s: no ACK for setting 0x%02x\n", __func__, id);
        return n < 0 ? n : -RIG_EPROTO;
    }

    return RIG_OK;
}

static int anytone_read_settings(RIG *rig, unsigned char *sb, int sb_max)
{
    int n = anytone_read_sub(rig, ANYTONE_READ_SETTINGS, sb, sb_max);

    if (n < 0)
    {
        return n;
    }

    return n > ANYTONE_SB_MAXVOL ? RIG_OK : -RIG_EPROTO;
}

#define ANYTONE_REQUIRE_COMMODE(p) \
    do { \
        if (!(p)->commode) \
        { \
            rig_debug(RIG_DEBUG_ERR, "%s: requires -C commode=1\n", __func__); \
            RETURNFUNC(-RIG_ENAVAIL); \
        } \
    } while (0)

// ---------------------------------------------------------------------------
// Channel record helpers (commode=1)
//
// 04 2C|2D 07 00 00 00 reads the VFO A|B channel record (AnyTone codeplug
// channel layout). Record head, as used by the BT-01:
//   [0..3]  RX freq, BCD, 10 Hz units      [4..7] TX offset, BCD, 10 Hz units
//   [8]     b0-1 ch type, b2-3 power (L/M/H/T), b4 wide, b6-7 shift (0/+/-)
//   [9]     b2-3 TX tone type (0 off, 1 CTCSS, 2 DCS)
//   [9]     b0-1 RX tone type, b4 reverse, b5 TX prohibit, b7 talk around
//   [10]    TX CTCSS index     [11] RX CTCSS index
//   [12..13] TX DCS code, [14..15] RX DCS code (LE16, octal value, e.g. 023 = 19)
//   [0x19]  b4-7 squelch mode (radio sets it from the RX tone itself)
//   [0x18]  Radio ID list index   [0x1c] RX group list index
//   [0x1a]  b0-3 busy lock, b4-7 optional signal
//   [0x20]  color code   [0x21] b0 time slot (0 TS1, 1 TS2)
// Offset/shift are not taken from a head write; the radio derives them from
// an absolute TX frequency sent with field 0x04.
// Writes go through 2F <field> <value> <20 bytes>. Field 0x03 takes the whole
// 20-byte record head and the radio applies all of it, so it is always sent
// as read-modify-write. Channel writes apply to the main VFO.
// ---------------------------------------------------------------------------
#define ANYTONE_REC_HEAD 20
#define ANYTONE_REC_READ 0x48   // bytes of the record we read
#define ANYTONE_REC_CHPOS 69    // side's position in the current zone, 0-based
#define ANYTONE_CH_HEAD   0x03
#define ANYTONE_CH_TXTONE 0x02
#define ANYTONE_CH_TXFREQ 0x04  // data: TX freq, big-endian uint32, 10 Hz units
#define ANYTONE_CH_RXTONE 0x16  // like TXTONE, for decode
#define ANYTONE_CH_POWER  0x18
#define ANYTONE_CH_WIDE   0x1C

tone_t anytone_ctcss_list[] =
{
    625, 670, 693, 719, 744, 770, 797, 825, 854, 885, 915, 948, 974, 1000,
    1035, 1072, 1109, 1148, 1188, 1230, 1273, 1318, 1365, 1413, 1462, 1514,
    1567, 1598, 1622, 1655, 1679, 1713, 1738, 1773, 1799, 1835, 1862, 1899,
    1928, 1966, 1995, 2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503,
    2541, 0
};

static int anytone_read_record(RIG *rig, vfo_t vfo, unsigned char *rec)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char sub = (vfo == RIG_VFO_B) ? 0x2D : 0x2C;
    unsigned char cmd[6] = { 0x04, sub, 0x07, 0x00, 0x00, 0x00 };
    unsigned char r[300];
    int n = -RIG_EPROTO, tries;

    MUTEX_LOCK(&p->mutex);

    for (tries = 0; tries < 2; tries++)
    {
        n = anytone_adata_xfer(rig, cmd, sizeof(cmd), r, sizeof(r));

        if (n >= 2 + ANYTONE_REC_READ && r[0] == 0x04 && r[1] == sub)
        {
            break;
        }

        if (n >= 0) { n = -RIG_EPROTO; }
    }

    MUTEX_UNLOCK(&p->mutex);

    if (n < 0)
    {
        rig_debug(RIG_DEBUG_ERR, "%s: read %s record failed\n", __func__,
                  rig_strvfo(vfo));
        return n;
    }

    memcpy(rec, r + 2, ANYTONE_REC_READ);
    return RIG_OK;
}

// 2F <field> <value> <20 bytes data>, ACK 03 2F
static int anytone_chan_write(RIG *rig, unsigned char field, unsigned char value,
                              const unsigned char *data, int data_len)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char cmd[3 + ANYTONE_REC_HEAD] = { 0x2F, field, value };
    unsigned char reply[16];
    int n;

    if (data_len > ANYTONE_REC_HEAD) { data_len = ANYTONE_REC_HEAD; }

    if (data) { memcpy(cmd + 3, data, data_len); }

    MUTEX_LOCK(&p->mutex);
    n = anytone_adata_xfer(rig, cmd, sizeof(cmd), reply, sizeof(reply));
    MUTEX_UNLOCK(&p->mutex);

    if (n < 2 || reply[0] != 0x03 || reply[1] != 0x2F)
    {
        rig_debug(RIG_DEBUG_ERR, "%s: no ACK for field 0x%02x\n", __func__, field);
        return n < 0 ? n : -RIG_EPROTO;
    }

    return RIG_OK;
}

// What to change in a VFO's channel
enum anytone_chop { CHOP_FREQ, CHOP_SHIFT, CHOP_OFFS, CHOP_TONE, CHOP_POWER,
                    CHOP_WIDE, CHOP_RXTONE, CHOP_DCS, CHOP_RXDCS, CHOP_FIELD };

// Hamlib DCS codes are written with octal digits (23 means 023)
static int anytone_dcs_to_raw(unsigned int code)
{
    unsigned int raw = 0, mul = 1;

    while (code)
    {
        if (code % 10 > 7) { return -1; }

        raw += (code % 10) * mul;
        mul *= 8;
        code /= 10;
    }

    return (int)raw;
}

static tone_t anytone_raw_to_dcs(unsigned int raw)
{
    return (tone_t)((raw >> 6 & 7) * 100 + (raw >> 3 & 7) * 10 + (raw & 7));
}

static int anytone_chan_apply(RIG *rig, vfo_t vfo, enum anytone_chop op,
                              long long arg)
{
    unsigned char rec[ANYTONE_REC_READ];
    unsigned char data[2] = { 0, 0 };
    int retval, i;

    switch (op)
    {
    case CHOP_POWER:
        return anytone_chan_write(rig, ANYTONE_CH_POWER, (unsigned char)arg, NULL, 0);

    case CHOP_WIDE:
        return anytone_chan_write(rig, ANYTONE_CH_WIDE, arg ? 1 : 0, NULL, 0);

    case CHOP_FIELD:   // arg = field << 8 | value, no data
        return anytone_chan_write(rig, (arg >> 8) & 0xff, arg & 0xff, NULL, 0);

    case CHOP_TONE:
    case CHOP_RXTONE:
    {
        unsigned char field = op == CHOP_TONE ? ANYTONE_CH_TXTONE : ANYTONE_CH_RXTONE;

        if (arg == 0)
        {
            return anytone_chan_write(rig, field, 0, data, 2);
        }

        for (i = 0; anytone_ctcss_list[i] != 0; i++)
        {
            if (anytone_ctcss_list[i] == (tone_t)arg) { break; }
        }

        if (anytone_ctcss_list[i] == 0) { return -RIG_EINVAL; }

        data[0] = (unsigned char)i;
        return anytone_chan_write(rig, field, 1, data, 2);
    }

    case CHOP_DCS:
    case CHOP_RXDCS:
    {
        unsigned char field = op == CHOP_DCS ? ANYTONE_CH_TXTONE : ANYTONE_CH_RXTONE;
        int raw;

        if (arg == 0)
        {
            return anytone_chan_write(rig, field, 0, data, 2);
        }

        raw = anytone_dcs_to_raw((unsigned int)arg);

        if (raw <= 0 || raw > 0x1ff) { return -RIG_EINVAL; }

        data[0] = (raw >> 8) & 0xff;
        data[1] = raw & 0xff;
        return anytone_chan_write(rig, field, 2, data, 2);
    }

    default:
        break;
    }

    // record-head read-modify-write
    retval = anytone_read_record(rig, vfo, rec);

    if (retval != RIG_OK) { return retval; }

    switch (op)
    {
    case CHOP_FREQ:
        to_bcd_be(rec, (unsigned long long)(arg / 10), 8);
        break;

    case CHOP_SHIFT:
    case CHOP_OFFS:
    {
        anytone_priv_data_t *p = STATE(rig)->priv;
        long long rx = (long long)from_bcd_be(rec, 8);       // 10 Hz units
        long long offs = (long long)from_bcd_be(rec + 4, 8);
        int shift = rec[8] >> 6;
        long long tx;
        unsigned char d[4];

        if (op == CHOP_SHIFT)
        {
            shift = (int)arg;

            if (p->pending_offs > 0) { offs = p->pending_offs / 10; }
        }
        else
        {
            offs = arg / 10;

            if (shift == 0)
            {
                // simplex: nothing to send; keep it for the next shift change
                p->pending_offs = arg;
                return RIG_OK;
            }
        }

        p->pending_offs = 0;
        tx = shift == 1 ? rx + offs : shift == 2 ? rx - offs : rx;

        if (tx <= 0) { return -RIG_EINVAL; }

        d[0] = (tx >> 24) & 0xff;
        d[1] = (tx >> 16) & 0xff;
        d[2] = (tx >> 8) & 0xff;
        d[3] = tx & 0xff;
        return anytone_chan_write(rig, ANYTONE_CH_TXFREQ, 0, d, sizeof(d));
    }

    default:
        return -RIG_EINTERNAL;
    }

    return anytone_chan_write(rig, ANYTONE_CH_HEAD, 0, rec, ANYTONE_REC_HEAD);
}

// Apply a channel change to vfo, making it the main VFO for the write if
// needed (writing the non-main VFO lands garbage, e.g. 70 MHz).
static int anytone_chan_set(RIG *rig, vfo_t vfo, enum anytone_chop op,
                            long long arg)
{
    unsigned char sb[128];
    vfo_t main_vfo;
    int retval, r2;

    retval = anytone_read_settings(rig, sb, sizeof(sb));

    if (retval != RIG_OK) { return retval; }

    main_vfo = sb[ANYTONE_SB_MAINVFO] ? RIG_VFO_B : RIG_VFO_A;

    if (vfo == RIG_VFO_CURR || vfo == RIG_VFO_NONE) { vfo = main_vfo; }

    if (vfo != RIG_VFO_A && vfo != RIG_VFO_B) { return -RIG_EINVAL; }

    // In channel (memory) mode the record is a stored channel and the radio
    // saves the change, so only write it when explicitly allowed.
    if (!sb[vfo == RIG_VFO_B ? ANYTONE_SB_VFOMODE_B : ANYTONE_SB_VFOMODE_A]
            && !((anytone_priv_data_t *)STATE(rig)->priv)->chanwrite)
    {
        rig_debug(RIG_DEBUG_ERR, "%s: %s is in channel mode; a write would change "
                  "the stored channel (set chanwrite=1 to allow)\n", __func__,
                  rig_strvfo(vfo));
        return -RIG_ENAVAIL;
    }

    if (vfo == main_vfo)
    {
        return anytone_chan_apply(rig, vfo, op, arg);
    }

    retval = anytone_set_setting(rig, ANYTONE_SET_MAINVFO, vfo == RIG_VFO_B);

    if (retval == RIG_OK)
    {
        retval = anytone_chan_apply(rig, vfo, op, arg);
    }

    r2 = anytone_set_setting(rig, ANYTONE_SET_MAINVFO, main_vfo == RIG_VFO_B);
    return retval != RIG_OK ? retval : r2;
}

// Read a VFO's record; resolves RIG_VFO_CURR to the main VFO
static int anytone_chan_get(RIG *rig, vfo_t vfo, unsigned char *rec)
{
    if (vfo == RIG_VFO_CURR || vfo == RIG_VFO_NONE)
    {
        unsigned char sb[128];
        int retval = anytone_read_settings(rig, sb, sizeof(sb));

        if (retval != RIG_OK) { return retval; }

        vfo = sb[ANYTONE_SB_MAINVFO] ? RIG_VFO_B : RIG_VFO_A;
    }

    return anytone_read_record(rig, vfo, rec);
}

// Switch a side between channel (memory) mode and VFO mode, the way the
// BT-01 VFO/MR key does: 57 3D <mode> 00 00 + 140 data bytes (ignored),
// ACK 03 57. It acts on the main VFO, so the other side is made main for
// the switch and restored after. mode: 1=VFO 0=channel.
static int anytone_vfomode_send(RIG *rig, unsigned char mode)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char cmd[145] = { 0x57, 0x3D, mode, 0x00, 0x00 };
    unsigned char reply[16];
    int n;

    MUTEX_LOCK(&p->mutex);
    n = anytone_adata_xfer(rig, cmd, sizeof(cmd), reply, sizeof(reply));
    MUTEX_UNLOCK(&p->mutex);

    if (n < 2 || reply[0] != 0x03 || reply[1] != 0x57)
    {
        rig_debug(RIG_DEBUG_ERR, "%s: no ACK for VFO/channel switch\n", __func__);
        return n < 0 ? n : -RIG_EPROTO;
    }

    // the radio loads the channel/VFO record after the ACK; reads right
    // away still return the old one
    hl_usleep(1500 * 1000);
    return RIG_OK;
}

static int anytone_set_vfomode(RIG *rig, vfo_t vfo, int mode)
{
    unsigned char sb[128];
    vfo_t main_vfo;
    int retval, r2;

    retval = anytone_read_settings(rig, sb, sizeof(sb));

    if (retval != RIG_OK) { return retval; }

    main_vfo = sb[ANYTONE_SB_MAINVFO] ? RIG_VFO_B : RIG_VFO_A;

    if (vfo == RIG_VFO_CURR || vfo == RIG_VFO_NONE) { vfo = main_vfo; }

    if (vfo != RIG_VFO_A && vfo != RIG_VFO_B) { return -RIG_EINVAL; }

    if (sb[vfo == RIG_VFO_B ? ANYTONE_SB_VFOMODE_B : ANYTONE_SB_VFOMODE_A]
            == (mode ? 1 : 0))
    {
        return RIG_OK;
    }

    if (vfo == main_vfo) { return anytone_vfomode_send(rig, mode ? 1 : 0); }

    retval = anytone_set_setting(rig, ANYTONE_SET_MAINVFO, vfo == RIG_VFO_B);

    if (retval == RIG_OK) { retval = anytone_vfomode_send(rig, mode ? 1 : 0); }

    r2 = anytone_set_setting(rig, ANYTONE_SET_MAINVFO, main_vfo == RIG_VFO_B);
    return retval != RIG_OK ? retval : r2;
}

static int anytone_get_vfomode(RIG *rig, vfo_t vfo, int *mode)
{
    unsigned char sb[128];
    int retval = anytone_read_settings(rig, sb, sizeof(sb));

    if (retval != RIG_OK) { return retval; }

    if (vfo == RIG_VFO_CURR || vfo == RIG_VFO_NONE)
    {
        vfo = sb[ANYTONE_SB_MAINVFO] ? RIG_VFO_B : RIG_VFO_A;
    }

    *mode = sb[vfo == RIG_VFO_B ? ANYTONE_SB_VFOMODE_B : ANYTONE_SB_VFOMODE_A] ? 1 : 0;
    return RIG_OK;
}

// ---------------------------------------------------------------------------
// Channel select (commode=1), the way the BT-01 keypad does it:
//   lookup  04 26 66 <n-1 lo> <n-1 hi> 00 -> 04 26 66 <pos hi> <pos lo>,
//           pos = position in the current zone, FF FF = no such channel
//   jump    04 2C 01 55 <pos> 01 -> new channel record. It always moves the
//           main side, so the other side is made main for the jump.
// The record read back carries the side's zone position at ANYTONE_REC_CHPOS.
// Channel numbers here are 1-based.
// ---------------------------------------------------------------------------
static int anytone_chan_lookup(RIG *rig, int ch, int *pos)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char cmd[6] = { 0x04, 0x26, 0x66, (ch - 1) & 0xff,
                             ((ch - 1) >> 8) & 0xff, 0x00 };
    unsigned char reply[16];
    int n;

    MUTEX_LOCK(&p->mutex);
    n = anytone_adata_xfer(rig, cmd, sizeof(cmd), reply, sizeof(reply));
    MUTEX_UNLOCK(&p->mutex);

    if (n < 5 || reply[0] != 0x04 || reply[1] != 0x26 || reply[2] != 0x66)
    {
        rig_debug(RIG_DEBUG_ERR, "%s: bad lookup reply\n", __func__);
        return n < 0 ? n : -RIG_EPROTO;
    }

    *pos = (reply[3] << 8) | reply[4];
    return RIG_OK;
}

static int anytone_chan_jump(RIG *rig, vfo_t vfo, int pos)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char sub = (vfo == RIG_VFO_B) ? 0x2D : 0x2C;
    unsigned char cmd[6] = { 0x04, sub, 0x01, 0x55, pos & 0xff, 0x01 };
    unsigned char r[300];
    int n;

    MUTEX_LOCK(&p->mutex);
    n = anytone_adata_xfer(rig, cmd, sizeof(cmd), r, sizeof(r));
    MUTEX_UNLOCK(&p->mutex);

    if (n < 2 || r[0] != 0x04 || r[1] != sub)
    {
        rig_debug(RIG_DEBUG_ERR, "%s: no reply to channel jump\n", __func__);
        return n < 0 ? n : -RIG_EPROTO;
    }

    // let the radio finish loading the channel before the next command
    hl_usleep(1000 * 1000);
    return RIG_OK;
}

int anytone_set_mem(RIG *rig, vfo_t vfo, int ch)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char sb[128];
    vfo_t main_vfo;
    int retval, r2, pos;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    if (ch < 1 || ch > 4000) { RETURNFUNC(-RIG_EINVAL); }

    retval = anytone_read_settings(rig, sb, sizeof(sb));

    if (retval != RIG_OK) { RETURNFUNC(retval); }

    main_vfo = sb[ANYTONE_SB_MAINVFO] ? RIG_VFO_B : RIG_VFO_A;

    if (vfo == RIG_VFO_CURR || vfo == RIG_VFO_NONE || vfo == RIG_VFO_MEM)
    {
        vfo = main_vfo;
    }

    if (vfo != RIG_VFO_A && vfo != RIG_VFO_B) { RETURNFUNC(-RIG_EINVAL); }

    if (sb[vfo == RIG_VFO_B ? ANYTONE_SB_VFOMODE_B : ANYTONE_SB_VFOMODE_A])
    {
        rig_debug(RIG_DEBUG_ERR, "%s: %s is in VFO mode, set VFOMODE 0 first\n",
                  __func__, rig_strvfo(vfo));
        RETURNFUNC(-RIG_ENAVAIL);
    }

    retval = anytone_chan_lookup(rig, ch, &pos);

    if (retval != RIG_OK) { RETURNFUNC(retval); }

    if (pos == 0xffff || pos > 0xff)
    {
        rig_debug(RIG_DEBUG_WARN, "%s: no channel %d in the current zone\n",
                  __func__, ch);
        RETURNFUNC(-RIG_EINVAL);
    }

    if (vfo == main_vfo) { RETURNFUNC(anytone_chan_jump(rig, vfo, pos)); }

    retval = anytone_set_setting(rig, ANYTONE_SET_MAINVFO, vfo == RIG_VFO_B);

    if (retval == RIG_OK) { retval = anytone_chan_jump(rig, vfo, pos); }

    r2 = anytone_set_setting(rig, ANYTONE_SET_MAINVFO, main_vfo == RIG_VFO_B);
    RETURNFUNC(retval != RIG_OK ? retval : r2);
}

int anytone_get_mem(RIG *rig, vfo_t vfo, int *ch)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char rec[ANYTONE_REC_READ];
    int retval, vfomode;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    if (vfo == RIG_VFO_MEM) { vfo = RIG_VFO_CURR; }

    retval = anytone_get_vfomode(rig, vfo, &vfomode);

    if (retval != RIG_OK) { RETURNFUNC(retval); }

    if (vfomode) { RETURNFUNC(-RIG_ENAVAIL); }

    retval = anytone_chan_get(rig, vfo, rec);

    if (retval != RIG_OK) { RETURNFUNC(retval); }

    *ch = rec[ANYTONE_REC_CHPOS] + 1;
    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// anytone_init
// ---------------------------------------------------------------------------
int anytone_init(RIG *rig)
{
    int retval = RIG_OK;

    ENTERFUNC;

    if (rig != NULL)
    {
        anytone_priv_data_ptr p = calloc(1, sizeof(anytone_priv_data_t));

        if (p == NULL)
        {
            RETURNFUNC(-RIG_ENOMEM);
        }

        STATE(rig)->priv = p;
        p->vfo_curr = RIG_VFO_NONE;
        p->commode = 0;
        p->spkmode = -1;
        p->handspk = -1;
        pthread_mutex_init(&p->mutex, NULL);
    }

    RETURNFUNC(retval);
}

// ---------------------------------------------------------------------------
// anytone_cleanup
// ---------------------------------------------------------------------------
int anytone_cleanup(RIG *rig)
{
    if (rig == NULL)
    {
        return -RIG_EARG;
    }

    ENTERFUNC;

    free(STATE(rig)->priv);
    STATE(rig)->priv = NULL;

    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// anytone_set_conf / anytone_get_conf — backend configuration
// ---------------------------------------------------------------------------
int anytone_set_conf(RIG *rig, hamlib_token_t token, const char *val)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;

    switch (token)
    {
    case TOK_COMMODE:
        p->commode = atoi(val) ? 1 : 0;
        rig_debug(RIG_DEBUG_VERBOSE, "%s: commode=%d\n", __func__, p->commode);
        break;

    case TOK_CHANWRITE:
        p->chanwrite = atoi(val) ? 1 : 0;
        break;

    case TOK_CLOCKSYNC:
        if (strcasecmp(val, "local") == 0 || strcmp(val, "1") == 0) { p->clock_sync = 1; }
        else if (strcasecmp(val, "utc") == 0 || strcmp(val, "2") == 0) { p->clock_sync = 2; }
        else if (strcasecmp(val, "off") == 0 || strcmp(val, "0") == 0) { p->clock_sync = 0; }
        else { RETURNFUNC(-RIG_EINVAL); }

        break;

    default:
        RETURNFUNC(-RIG_EINVAL);
    }

    RETURNFUNC(RIG_OK);
}

int anytone_get_conf(RIG *rig, hamlib_token_t token, char *val)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;

    switch (token)
    {
    case TOK_COMMODE:
        SNPRINTF(val, 128, "%d", p->commode);
        break;

    case TOK_CHANWRITE:
        SNPRINTF(val, 128, "%d", p->chanwrite);
        break;

    case TOK_CLOCKSYNC:
        SNPRINTF(val, 128, "%s", p->clock_sync == 2 ? "utc" :
                 p->clock_sync == 1 ? "local" : "off");
        break;

    default:
        RETURNFUNC(-RIG_EINVAL);
    }

    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// anytone_open
//
// commode=0: no handshake, just start keepalive thread
// commode=1: BT-01 COM MODE handshake, then keepalive thread
// ---------------------------------------------------------------------------
int anytone_open(RIG *rig)
{
    hamlib_port_t *rp = RIGPORT(rig);
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;

    if (p->commode)
    {
        // --- Wake-up heartbeat ---
        unsigned char wakeup[18] = {
            0x2B, 0x41, 0x44, 0x41, 0x54, 0x41, 0x3A, 0x30,
            0x30, 0x2C, 0x30, 0x30, 0x31, 0x0D, 0x0A,
            0x61,
            0x0D, 0x0A
        };

        write_block(rp, wakeup, sizeof(wakeup));
        hl_usleep(500 * 1000);

        // --- Enter COM MODE ---
        unsigned char commode[33] = {
            0x2B, 0x41, 0x44, 0x41, 0x54, 0x41, 0x3A, 0x30,
            0x30, 0x2C, 0x30, 0x31, 0x36, 0x0D, 0x0A,
            0x01,
            'D', '5', '7', '8', 'U', 'V', ' ', 'C', 'O', 'M', ' ', 'M', 'O', 'D', 'E',
            0x0D, 0x0A
        };

        write_block(rp, commode, sizeof(commode));
        hl_usleep(500 * 1000);
        rig_flush(rp);
    }

    // Start keep-alive thread (both modes)
    int err = pthread_create(&p->thread_id, NULL, anytone_thread, (void *)rig);

    if (err)
    {
        rig_debug(RIG_DEBUG_ERR, "%s: pthread_create error: %s\n", __func__,
                  strerror(errno));
        RETURNFUNC(-RIG_EINTERNAL);
    }

    if (p->commode && p->clock_sync)
    {
        int r = anytone_sync_clock(rig, p->clock_sync);

        if (r != RIG_OK)
        {
            rig_debug(RIG_DEBUG_WARN, "%s: clock sync failed: %s\n", __func__,
                      rigerror(r));
        }
    }
    else if (p->clock_sync)
    {
        rig_debug(RIG_DEBUG_WARN, "%s: clock_sync needs commode=1, ignored\n",
                  __func__);
    }

    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// anytone_close
// ---------------------------------------------------------------------------
int anytone_close(RIG *rig)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;

    p->runflag = 0;
    pthread_join(p->thread_id, NULL);

    if (p->commode)
    {
        unsigned char release[17] = {
            0x2B, 0x41, 0x44, 0x41, 0x54, 0x41, 0x3A, 0x30,
            0x30, 0x2C, 0x30, 0x30, 0x30, 0x0D, 0x0A,
            0x0D, 0x0A
        };

        anytone_transaction(rig, release, sizeof(release), NULL, 0, 0);
    }

    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// anytone_get_vfo — requires commode=1
// ---------------------------------------------------------------------------
int anytone_get_vfo(RIG *rig, vfo_t *vfo)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char sb[128];
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    retval = anytone_read_settings(rig, sb, sizeof(sb));

    if (retval != RIG_OK)
    {
        RETURNFUNC(retval);
    }

    *vfo = sb[ANYTONE_SB_MAINVFO] ? RIG_VFO_B : RIG_VFO_A;
    p->vfo_curr = *vfo;

    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// anytone_set_vfo — select main VFO with set-setting 0x19, requires commode=1
// ---------------------------------------------------------------------------
int anytone_set_vfo(RIG *rig, vfo_t vfo)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    if (vfo == RIG_VFO_CURR)
    {
        RETURNFUNC(RIG_OK);
    }

    if (vfo != RIG_VFO_A && vfo != RIG_VFO_B)
    {
        RETURNFUNC(-RIG_EINVAL);
    }

    retval = anytone_set_setting(rig, ANYTONE_SET_MAINVFO, vfo == RIG_VFO_B);

    if (retval == RIG_OK)
    {
        p->vfo_curr = vfo;
    }

    RETURNFUNC(retval);
}

// ---------------------------------------------------------------------------
// anytone_set_level / anytone_get_level — requires commode=1
//
// RIG_LEVEL_AF : the radio's "Max Vol level" (Indoor, 1..8). In COM MODE the
//                volume knobs are ignored and this is what sets loudness.
// RIG_LEVEL_SQL: analog squelch level (Off, 1..5) per VFO. The radio only
//                sets squelch on the main VFO, so another VFO is briefly
//                selected and then restored.
// ---------------------------------------------------------------------------
int anytone_set_level(RIG *rig, vfo_t vfo, setting_t level, value_t val)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char sb[128];
    int retval, v;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    switch (level)
    {
    case RIG_LEVEL_RFPOWER:
        v = (int)(val.f * 3 + 0.5f);
        v = v < 0 ? 0 : v > 3 ? 3 : v;
        RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_POWER, v));

    case RIG_LEVEL_AF:
        v = (int)(val.f * ANYTONE_MAXVOL_MAX + 0.5f);
        v = v < 0 ? 0 : v > ANYTONE_MAXVOL_MAX ? ANYTONE_MAXVOL_MAX : v;
        RETURNFUNC(anytone_set_setting(rig, ANYTONE_SET_MAXVOL, v));

    case RIG_LEVEL_SQL:
    {
        vfo_t main_vfo;

        v = (int)(val.f * ANYTONE_SQL_MAX + 0.5f);
        v = v < 0 ? 0 : v > ANYTONE_SQL_MAX ? ANYTONE_SQL_MAX : v;

        retval = anytone_read_settings(rig, sb, sizeof(sb));

        if (retval != RIG_OK)
        {
            RETURNFUNC(retval);
        }

        main_vfo = sb[ANYTONE_SB_MAINVFO] ? RIG_VFO_B : RIG_VFO_A;

        if (vfo == RIG_VFO_CURR || vfo == RIG_VFO_NONE || vfo == main_vfo)
        {
            RETURNFUNC(anytone_set_setting(rig, ANYTONE_SET_ANASQL, v));
        }

        if (vfo != RIG_VFO_A && vfo != RIG_VFO_B)
        {
            RETURNFUNC(-RIG_EINVAL);
        }

        retval = anytone_set_setting(rig, ANYTONE_SET_MAINVFO, vfo == RIG_VFO_B);

        if (retval == RIG_OK)
        {
            retval = anytone_set_setting(rig, ANYTONE_SET_ANASQL, v);
        }

        // always try to put the main VFO back
        int r2 = anytone_set_setting(rig, ANYTONE_SET_MAINVFO,
                                     main_vfo == RIG_VFO_B);
        RETURNFUNC(retval != RIG_OK ? retval : r2);
    }

    default:
        RETURNFUNC(-RIG_EINVAL);
    }
}

int anytone_get_level(RIG *rig, vfo_t vfo, setting_t level, value_t *val)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char sb[128];
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    if (level == RIG_LEVEL_RFPOWER)
    {
        unsigned char rec[ANYTONE_REC_READ];

        retval = anytone_chan_get(rig, vfo, rec);

        if (retval == RIG_OK)
        {
            val->f = (float)((rec[8] >> 2) & 3) / 3;
        }

        RETURNFUNC(retval);
    }

    if (level != RIG_LEVEL_AF && level != RIG_LEVEL_SQL)
    {
        RETURNFUNC(-RIG_EINVAL);
    }

    retval = anytone_read_settings(rig, sb, sizeof(sb));

    if (retval != RIG_OK)
    {
        RETURNFUNC(retval);
    }

    if (level == RIG_LEVEL_AF)
    {
        val->f = (float)sb[ANYTONE_SB_MAXVOL] / ANYTONE_MAXVOL_MAX;
    }
    else
    {
        if (vfo == RIG_VFO_CURR || vfo == RIG_VFO_NONE)
        {
            vfo = sb[ANYTONE_SB_MAINVFO] ? RIG_VFO_B : RIG_VFO_A;
        }

        val->f = (float)sb[vfo == RIG_VFO_B ? ANYTONE_SB_SQL_B : ANYTONE_SB_SQL_A]
                 / ANYTONE_SQL_MAX;
    }

    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// anytone_set_ext_parm / anytone_get_ext_parm — speaker routing, commode=1
//
// SPKMODE: 0=mic speaker 1=radio speaker 2=both
// HANDSPK: band heard on the mic speaker, 0=main 1=sub
// The radio does not report these back, so get returns the last value set.
// ---------------------------------------------------------------------------
int anytone_set_ext_parm(RIG *rig, hamlib_token_t token, value_t val)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    switch (token)
    {
    case TOK_SPKMODE:
        if (val.i < 0 || val.i > 2) { RETURNFUNC(-RIG_EINVAL); }

        retval = anytone_set_setting(rig, ANYTONE_SET_SPKMODE, val.i);

        if (retval == RIG_OK) { p->spkmode = val.i; }

        RETURNFUNC(retval);

    case TOK_HANDSPK:
        if (val.i < 0 || val.i > 1) { RETURNFUNC(-RIG_EINVAL); }

        retval = anytone_set_setting(rig, ANYTONE_SET_HANDSPK, val.i);

        if (retval == RIG_OK) { p->handspk = val.i; }

        RETURNFUNC(retval);

    default:
        RETURNFUNC(-RIG_EINVAL);
    }
}

// Read from the radio: 04 09 returns the BT-01-side settings block
// (BT-01 RAM 0x20007170); speaker mode at reply[37], hand-mic band at [39].
#define ANYTONE_READ_SETTINGS2 0x09
#define ANYTONE_S2_SPKMODE     37
#define ANYTONE_S2_HANDSPK     39

int anytone_get_ext_parm(RIG *rig, hamlib_token_t token, value_t *val)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char r[200];
    int n, off;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    switch (token)
    {
    case TOK_SPKMODE: off = ANYTONE_S2_SPKMODE; break;

    case TOK_HANDSPK: off = ANYTONE_S2_HANDSPK; break;

    default: RETURNFUNC(-RIG_EINVAL);
    }

    n = anytone_read_sub(rig, ANYTONE_READ_SETTINGS2, r, sizeof(r));

    if (n < 0) { RETURNFUNC(n); }

    if (n <= off) { RETURNFUNC(-RIG_EPROTO); }

    val->i = r[off];

    if (token == TOK_SPKMODE) { p->spkmode = val->i; }
    else { p->handspk = val->i; }

    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// anytone_get_dcd — squelch open/busy from status read 0x5E, commode=1
// ---------------------------------------------------------------------------
int anytone_get_dcd(RIG *rig, vfo_t vfo, dcd_t *dcd)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char r[64];
    int n;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    n = anytone_read_sub(rig, ANYTONE_READ_STATUS, r, sizeof(r));

    if (n < 5)
    {
        RETURNFUNC(n < 0 ? n : -RIG_EPROTO);
    }

    *dcd = (r[4] & 0x20) ? RIG_DCD_ON : RIG_DCD_OFF;
    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// anytone_get_ptt
// ---------------------------------------------------------------------------
int anytone_get_ptt(RIG *rig, vfo_t vfo, ptt_t *ptt)
{
    ENTERFUNC;

    anytone_priv_data_t *p = STATE(rig)->priv;
    *ptt = p->ptt;

    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// anytone_set_ptt
//
// commode=0: raw 8-byte 0x41 button command, no ADATA framing
//   ON:  0x41 0x01 0x00 0x00 0x00 0x00 0x00 0x06
//   OFF: 0x41 0x00 0x00 0x00 0x00 0x00 0x00 0x06
//
// commode=1: ADATA-wrapped 0x56 command (40 bytes)
//   ON:  +ADATA:00,023\r\n 0x56 0x01 + 21 zeros \r\n
//   OFF: +ADATA:00,023\r\n 0x56 0x00 + 21 zeros \r\n
// ---------------------------------------------------------------------------
int anytone_set_ptt(RIG *rig, vfo_t vfo, ptt_t ptt)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;

    MUTEX_LOCK(&p->mutex);

    if (p->commode)
    {
        unsigned char ptton[40] = {
            0x2B, 0x41, 0x44, 0x41, 0x54, 0x41, 0x3A, 0x30,
            0x30, 0x2C, 0x30, 0x32, 0x33, 0x0D, 0x0A,
            0x56, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x0D, 0x0A
        };

        unsigned char pttoff[40] = {
            0x2B, 0x41, 0x44, 0x41, 0x54, 0x41, 0x3A, 0x30,
            0x30, 0x2C, 0x30, 0x32, 0x33, 0x0D, 0x0A,
            0x56, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x0D, 0x0A
        };

        unsigned char *cmd = ptt ? ptton : pttoff;
        anytone_transaction(rig, cmd, 40, NULL, 0, 0);
    }
    else
    {
        unsigned char ptton[8]  = { 0x41, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06 };
        unsigned char pttoff[8] = { 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06 };

        unsigned char *cmd = ptt ? ptton : pttoff;
        write_block(RIGPORT(rig), cmd, 8);
    }

    p->ptt = ptt;
    MUTEX_UNLOCK(&p->mutex);

    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// Frequency, repeater shift/offset, CTCSS, mode — require commode=1
// ---------------------------------------------------------------------------
int anytone_get_freq(RIG *rig, vfo_t vfo, freq_t *freq)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char rec[ANYTONE_REC_READ];
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    retval = anytone_chan_get(rig, vfo, rec);

    if (retval == RIG_OK)
    {
        *freq = (freq_t)from_bcd_be(rec, 8) * 10;
    }

    RETURNFUNC(retval);
}

int anytone_set_freq(RIG *rig, vfo_t vfo, freq_t freq)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_FREQ, (long long)freq));
}

int anytone_get_rptr_shift(RIG *rig, vfo_t vfo, rptr_shift_t *shift)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char rec[ANYTONE_REC_READ];
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    retval = anytone_chan_get(rig, vfo, rec);

    if (retval == RIG_OK)
    {
        switch (rec[8] >> 6)
        {
        case 1: *shift = RIG_RPT_SHIFT_PLUS; break;

        case 2: *shift = RIG_RPT_SHIFT_MINUS; break;

        default: *shift = RIG_RPT_SHIFT_NONE; break;
        }
    }

    RETURNFUNC(retval);
}

int anytone_set_rptr_shift(RIG *rig, vfo_t vfo, rptr_shift_t shift)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    int v;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    switch (shift)
    {
    case RIG_RPT_SHIFT_NONE: v = 0; break;

    case RIG_RPT_SHIFT_PLUS: v = 1; break;

    case RIG_RPT_SHIFT_MINUS: v = 2; break;

    default: RETURNFUNC(-RIG_EINVAL);
    }

    RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_SHIFT, v));
}

int anytone_get_rptr_offs(RIG *rig, vfo_t vfo, shortfreq_t *offs)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char rec[ANYTONE_REC_READ];
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    retval = anytone_chan_get(rig, vfo, rec);

    if (retval == RIG_OK)
    {
        *offs = (shortfreq_t)from_bcd_be(rec + 4, 8) * 10;
    }

    RETURNFUNC(retval);
}

int anytone_set_rptr_offs(RIG *rig, vfo_t vfo, shortfreq_t offs)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    if (offs < 0) { offs = -offs; }

    RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_OFFS, offs));
}

int anytone_get_ctcss_tone(RIG *rig, vfo_t vfo, tone_t *tone)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char rec[ANYTONE_REC_READ];
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    retval = anytone_chan_get(rig, vfo, rec);

    if (retval == RIG_OK)
    {
        int idx = rec[10];
        int n = (int)(sizeof(anytone_ctcss_list) / sizeof(anytone_ctcss_list[0])) - 1;

        *tone = (((rec[9] >> 2) & 3) == 1 && idx < n) ? anytone_ctcss_list[idx] : 0;
    }

    RETURNFUNC(retval);
}

int anytone_set_ctcss_tone(RIG *rig, vfo_t vfo, tone_t tone)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_TONE, tone));
}

// Tone getters: which = 0 TX CTCSS, 1 RX CTCSS, 2 TX DCS, 3 RX DCS
static int anytone_get_tone(RIG *rig, vfo_t vfo, int which, tone_t *tone)
{
    unsigned char rec[ANYTONE_REC_READ];
    int retval, type, n;

    retval = anytone_chan_get(rig, vfo, rec);

    if (retval != RIG_OK) { return retval; }

    type = (which & 1) ? (rec[9] & 3) : ((rec[9] >> 2) & 3);
    n = (int)(sizeof(anytone_ctcss_list) / sizeof(anytone_ctcss_list[0])) - 1;
    *tone = 0;

    if (which < 2 && type == 1)
    {
        int idx = rec[(which & 1) ? 11 : 10];

        if (idx < n) { *tone = anytone_ctcss_list[idx]; }
    }
    else if (which >= 2 && type == 2)
    {
        int o = (which & 1) ? 14 : 12;

        *tone = anytone_raw_to_dcs(rec[o] | (rec[o + 1] << 8));
    }

    return RIG_OK;
}

int anytone_get_ctcss_sql(RIG *rig, vfo_t vfo, tone_t *tone)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);
    RETURNFUNC(anytone_get_tone(rig, vfo, 1, tone));
}

int anytone_set_ctcss_sql(RIG *rig, vfo_t vfo, tone_t tone)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);
    RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_RXTONE, tone));
}

int anytone_get_dcs_code(RIG *rig, vfo_t vfo, tone_t *code)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);
    RETURNFUNC(anytone_get_tone(rig, vfo, 2, code));
}

int anytone_set_dcs_code(RIG *rig, vfo_t vfo, tone_t code)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);
    RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_DCS, code));
}

int anytone_get_dcs_sql(RIG *rig, vfo_t vfo, tone_t *code)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);
    RETURNFUNC(anytone_get_tone(rig, vfo, 3, code));
}

int anytone_set_dcs_sql(RIG *rig, vfo_t vfo, tone_t code)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);
    RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_RXDCS, code));
}

// Per-channel (per-VFO) extras: one 0x2F field each, value read back from a
// bit field of the channel record. Confirmed on a D578UV.
static const struct
{
    hamlib_token_t token;
    unsigned char field;    // 0x2F field id
    unsigned char rec_off;  // record byte
    unsigned char shift, mask;
    unsigned char max;
    unsigned char numeric;  // value passed as val.f (RIG_CONF_INT) instead of val.i
} anytone_chan_ext[] =
{
    { TOK_BCL,        0x1F, 0x1a, 0, 0x0f, 2 }, // Off, Different CDT, Channel free
    { TOK_TXPROHIBIT, 0x20, 0x09, 5, 0x01, 1 },
    { TOK_TALKAROUND, 0x1E, 0x09, 7, 0x01, 1 },
    { TOK_OPTSIG,     0x09, 0x1a, 4, 0x0f, 3 }, // Off, DTMF, 2Tone, 5Tone
    { TOK_SQLMODE,    0x1B, 0x19, 4, 0x0f, 4 }, // SQ, CDT, TON, C&T, C|T
    { TOK_CHTYPE,     0x01, 0x08, 0, 0x03, 3 }, // Analog, Digital, A+D TX A, A+D TX D
    { TOK_COLORCODE,  0x21, 0x20, 0, 0x0f, 15, 1 },
    { TOK_TIMESLOT,   0x15, 0x21, 0, 0x01, 1 }, // TS1, TS2
    { TOK_RADIOID,    0x2C, 0x18, 0, 0xff, 249, 1 }, // index into Radio ID list
    { TOK_RXGROUP,    0x00, 0x1c, 0, 0xff, 0, 1 },   // read only (no BT-01 write)
    // DMR encryption (radio with AES/ARC4 enabled). The key write goes to the
    // AES slot rec[0x22] or the ARC4 slot rec[0x3f] depending on the type bit;
    // 0 = encryption off. The radio picks the slot itself.
    { TOK_ENCTYPE,    0x1A, 0x3d, 6, 0x01, 1 },    // AES, ARC4
    { TOK_ENCRYPT,    0x19, 0x22, 0, 0xff, 255, 1 }, // key index, 0 = off
};

#define ANYTONE_N_CHAN_EXT (int)(sizeof(anytone_chan_ext) / sizeof(anytone_chan_ext[0]))

static int anytone_chan_ext_find(hamlib_token_t token)
{
    int i;

    for (i = 0; i < ANYTONE_N_CHAN_EXT; i++)
    {
        if (anytone_chan_ext[i].token == token) { return i; }
    }

    return -1;
}

int anytone_set_ext_level(RIG *rig, vfo_t vfo, hamlib_token_t token, value_t val)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    int i = anytone_chan_ext_find(token);

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    int v;

    if (token == TOK_CHNAME || token == TOK_TXOFFSET)
    {
        RETURNFUNC(-RIG_EINVAL);    // read only
    }

    if (token != TOK_VFOMODE && (i < 0 || anytone_chan_ext[i].field == 0))
    {
        RETURNFUNC(-RIG_EINVAL);
    }

    if (token == TOK_VFOMODE)
    {
        if (val.i < 0 || val.i > 1) { RETURNFUNC(-RIG_EINVAL); }

        RETURNFUNC(anytone_set_vfomode(rig, vfo, val.i));
    }

    v = anytone_chan_ext[i].numeric ? (int)(val.f + 0.5f) : val.i;

    if (v < 0 || v > anytone_chan_ext[i].max)
    {
        RETURNFUNC(-RIG_EINVAL);
    }

    RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_FIELD,
                                (anytone_chan_ext[i].field << 8) | v));
}

int anytone_get_ext_level(RIG *rig, vfo_t vfo, hamlib_token_t token, value_t *val)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char rec[ANYTONE_REC_READ];
    int i = anytone_chan_ext_find(token);
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    if (token == TOK_VFOMODE)
    {
        int m = 0;

        retval = anytone_get_vfomode(rig, vfo, &m);

        if (retval == RIG_OK) { val->i = m; }

        RETURNFUNC(retval);
    }

    if (token == TOK_TXOFFSET)
    {
        // Signed TX offset in Hz (0 = simplex). Same data as get_rptr_shift
        // and get_rptr_offs, but as a level it is VFO-targetable, so reading
        // the other side does not make the frontend switch the radio's VFO.
        rptr_shift_t shift;
        shortfreq_t offs;

        retval = anytone_get_rptr_shift(rig, vfo, &shift);

        if (retval == RIG_OK) { retval = anytone_get_rptr_offs(rig, vfo, &offs); }

        if (retval != RIG_OK) { RETURNFUNC(retval); }

        // RIG_CONF_INT ext levels travel in val.f (rigctl prints val.f)
        val->f = shift == RIG_RPT_SHIFT_PLUS ? (float)offs
                 : shift == RIG_RPT_SHIFT_MINUS ? -(float)offs : 0.0f;
        RETURNFUNC(RIG_OK);
    }

    if (token == TOK_CHNAME)
    {
        // channel name: 16 bytes at rec[0x23], NUL padded
        int k;

        retval = anytone_chan_get(rig, vfo, rec);

        if (retval != RIG_OK) { RETURNFUNC(retval); }

        for (k = 0; k < ANYTONE_CHNAME_LEN && rec[0x23 + k]; k++)
        {
            unsigned char c = rec[0x23 + k];
            p->chname[k] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
        }

        while (k > 0 && p->chname[k - 1] == ' ') { k--; }

        p->chname[k] = '\0';
        val->s = p->chname;
        RETURNFUNC(RIG_OK);
    }

    if (i < 0) { RETURNFUNC(-RIG_EINVAL); }

    retval = anytone_chan_get(rig, vfo, rec);

    if (retval == RIG_OK)
    {
        int off = anytone_chan_ext[i].rec_off;
        int v;

        // ARC4 keeps its key in a separate slot
        if (token == TOK_ENCRYPT && (rec[0x3d] & 0x40)) { off = 0x3f; }

        v = (rec[off] >> anytone_chan_ext[i].shift) & anytone_chan_ext[i].mask;

        if (anytone_chan_ext[i].numeric) { val->f = (float)v; }
        else { val->i = v; }
    }

    RETURNFUNC(retval);
}

// RIG_FUNC_REV: channel reverse, field 0x1D, rec[9] b4
int anytone_set_func(RIG *rig, vfo_t vfo, setting_t func, int status)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    if (func != RIG_FUNC_REV) { RETURNFUNC(-RIG_EINVAL); }

    RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_FIELD, (0x1D << 8) | (status ? 1 : 0)));
}

int anytone_get_func(RIG *rig, vfo_t vfo, setting_t func, int *status)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char rec[ANYTONE_REC_READ];
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    if (func != RIG_FUNC_REV) { RETURNFUNC(-RIG_EINVAL); }

    retval = anytone_chan_get(rig, vfo, rec);

    if (retval == RIG_OK) { *status = (rec[9] >> 4) & 1; }

    RETURNFUNC(retval);
}

// FM only; passband selects wide (25 kHz) or narrow (12.5 kHz)
int anytone_get_mode(RIG *rig, vfo_t vfo, rmode_t *mode, pbwidth_t *width)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char rec[ANYTONE_REC_READ];
    int retval;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    retval = anytone_chan_get(rig, vfo, rec);

    if (retval == RIG_OK)
    {
        *mode = RIG_MODE_FM;
        *width = (rec[8] & 0x10) ? kHz(25) : kHz(12.5);
    }

    RETURNFUNC(retval);
}

int anytone_set_mode(RIG *rig, vfo_t vfo, rmode_t mode, pbwidth_t width)
{
    anytone_priv_data_t *p = STATE(rig)->priv;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    if (mode != RIG_MODE_FM)
    {
        RETURNFUNC(-RIG_EINVAL);
    }

    if (width == RIG_PASSBAND_NOCHANGE)
    {
        RETURNFUNC(RIG_OK);
    }

    RETURNFUNC(anytone_chan_set(rig, vfo, CHOP_WIDE,
                                width == RIG_PASSBAND_NORMAL || width > kHz(15)));
}

// ---------------------------------------------------------------------------
// anytone_set_clock — requires commode=1
//
// BT-01 command 0x51 (fw 1.03, buffer 0x20007b70), same layout as the 0x51
// read reply, all binary:  51 HH MM SS 00 YYlo YYhi MM DD 00
// The radio has no timezone notion here; it shows whatever is sent.
// ---------------------------------------------------------------------------
int anytone_set_clock(RIG *rig, int year, int month, int day,
                      int hour, int min, int sec, double msec, int utc_offset)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char cmd[10];
    unsigned char reply[16];
    int n;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    if (year < 2000 || year > 2099 || month < 1 || month > 12 || day < 1
            || day > 31 || hour < 0 || hour > 23 || min < 0 || min > 59)
    {
        RETURNFUNC(-RIG_EINVAL);
    }

    if (sec < 0 || sec > 59) { sec = 0; }

    cmd[0] = 0x51;
    cmd[1] = hour;
    cmd[2] = min;
    cmd[3] = sec;
    cmd[4] = 0x00;
    cmd[5] = year & 0xff;
    cmd[6] = (year >> 8) & 0xff;
    cmd[7] = month;
    cmd[8] = day;
    cmd[9] = 0x00;

    rig_debug(RIG_DEBUG_VERBOSE, "%s: %04d-%02d-%02d %02d:%02d:%02d\n", __func__,
              year, month, day, hour, min, sec);

    MUTEX_LOCK(&p->mutex);
    n = anytone_adata_xfer(rig, cmd, sizeof(cmd), reply, sizeof(reply));
    MUTEX_UNLOCK(&p->mutex);

    if (n < 2 || reply[0] != 0x03 || reply[1] != 0x51)
    {
        rig_debug(RIG_DEBUG_WARN, "%s: no ACK (n=%d)\n", __func__, n);
        RETURNFUNC(n < 0 ? n : -RIG_EPROTO);
    }

    RETURNFUNC(RIG_OK);
}

// Set the radio clock from the host clock (clock_sync=1 local, 2 utc)
static int anytone_sync_clock(RIG *rig, int mode)
{
    int tries, retval = -RIG_EIO;

    // Right after the COM MODE handshake the radio drops commands for a
    // moment, so settle first and retry until it ACKs.
    for (tries = 0; tries < 3; tries++)
    {
        time_t now;
        const struct tm *tm;

        hl_usleep(700 * 1000);
        now = time(NULL);
        tm = (mode == 2) ? gmtime(&now) : localtime(&now);

        if (tm == NULL)
        {
            return -RIG_EINTERNAL;
        }

        retval = anytone_set_clock(rig, tm->tm_year + 1900, tm->tm_mon + 1,
                                   tm->tm_mday, tm->tm_hour, tm->tm_min,
                                   tm->tm_sec, 0, 0);

        if (retval == RIG_OK)
        {
            break;
        }
    }

    return retval;
}

// ---------------------------------------------------------------------------
// anytone_get_clock — read 0x51, requires commode=1
//
// Reply: 04 51 HH MM SS 00 YYlo YYhi MM DD .. (binary, year little-endian)
// ---------------------------------------------------------------------------
int anytone_get_clock(RIG *rig, int *year, int *month, int *day,
                      int *hour, int *min, int *sec, double *msec,
                      int *utc_offset)
{
    anytone_priv_data_t *p = STATE(rig)->priv;
    unsigned char r[64];
    int n;

    ENTERFUNC;
    ANYTONE_REQUIRE_COMMODE(p);

    n = anytone_read_sub(rig, ANYTONE_READ_CLOCK, r, sizeof(r));

    if (n < 10)
    {
        RETURNFUNC(n < 0 ? n : -RIG_EPROTO);
    }

    *hour = r[2];
    *min = r[3];
    *sec = r[4];
    *year = r[6] | (r[7] << 8);
    *month = r[8];
    *day = r[9];
    *msec = 0;
    *utc_offset = 0;

    RETURNFUNC(RIG_OK);
}

// ---------------------------------------------------------------------------
// END OF FILE
// ---------------------------------------------------------------------------
