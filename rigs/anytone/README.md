# AnyTone AT-D578UVIII Hamlib Backend

Driver for the AnyTone AT-D578UVIII (and AT-D578UV Pro) dual-band mobile radio, Hamlib model **37001**.
The radio talks 115200 8N1 on the hand-mic/programming cable (for example a Digirig).

## Two modes

One model supports two protocols, chosen with `-C commode=`:

**Default (`commode=0`): direct mic protocol**
- PTT only (VARA, fldigi, Direwolf, ...). No handshake, and the radio's front panel stays usable.
- PTT keys whichever side is selected, exactly like the mic's PTT.

**COM mode (`commode=1`): the BT-01 head-unit protocol**
- Full control, listed below.
- The radio shows "EXTERNAL CABLE MODE" and its front panel is locked while connected.

```bash
# PTT only
rigctl -m 37001 -r /dev/ttyUSB0

# Full control
rigctl -m 37001 -C commode=1 -r /dev/ttyUSB0

# Shared by several programs, both sides addressable
rigctld -m 37001 -C commode=1 -r /dev/ttyUSB0 --vfo
```

## What COM mode controls

The radio has two sides, A and B (`VFOA` / `VFOB`); one of them is the main side.
Unless noted, a command acts on the side given with `--vfo`, otherwise on the main side.

| rigctl | What it does |
|---|---|
| `V VFOA` / `v` | Select the main side / read it |
| `F` / `f` | Frequency (side must be in VFO mode, see below) |
| `M FM 25000` / `m` | Bandwidth: 25000 = wide, 12500 = narrow |
| `R` / `r`, `O` / `o` | Repeater shift (+ / - / none) and offset. The radio stores the offset as a TX frequency, so in simplex `O` is held and applied by the next `R +` / `R -`: send `O` first, then `R` |
| `C` / `c`, `D` / `d` | CTCSS / DCS encode |
| `\set_ctcss_sql` / `\set_dcs_sql` | CTCSS / DCS decode |
| `U REV 1` | Reverse |
| `L RFPOWER x` | TX power: 0, 0.33, 0.67, 1 = Low, Mid, High, Turbo |
| `L SQL x` | Squelch: 0 = off, steps of 0.2 for levels 1-5 |
| `L AF x` | Volume (radio "Max Vol"): 0 = Indoor, steps of 0.125 for levels 1-8; both sides |
| `E n` / `e` | Jump to channel n / read the current channel (side must be in channel mode) |
| `\get_dcd` | Squelch open (busy) |
| `\set_clock` / `\get_clock` | Radio clock |
| `T 1` / `t` | PTT |

Extended levels (`L VFOA NAME value`, `l VFOA NAME`):

| Name | Values |
|---|---|
| `VFOMODE` | 0 = channel (memory) mode, 1 = VFO mode |
| `CHNAME` | Channel name (read only) |
| `TXOFFSET` | Signed TX offset in Hz, 0 = simplex (read only). Unlike `r`/`o`, it can read the other side without Hamlib switching the radio's main VFO |
| `CHTYPE` | 0 analog, 1 digital, 2 A+D TX analog, 3 A+D TX digital |
| `COLORCODE`, `TIMESLOT`, `RADIOID`, `RXGROUP` | DMR color code 0-15, slot 0/1, Radio ID list index, RX group list (read only) |
| `ENCTYPE`, `ENCRYPT` | DMR encryption type (0 AES, 1 ARC4) and key index (0 = off) |
| `SQLMODE` | 0 SQ, 1 CDT, 2 TON, 3 C&T, 4 C or T |
| `BCL` | Busy lock: 0 off, 1 different CDT, 2 channel free |
| `TXPROHIBIT`, `TALKAROUND` | 0/1 |
| `OPTSIG` | 0 off, 1 DTMF, 2 2-Tone, 3 5-Tone |

Extended parameters (`P NAME value`, `p NAME`):

| Name | Values |
|---|---|
| `SPKMODE` | Speaker output: 0 hand mic, 1 radio (internal), 2 both |
| `HANDSPK` | Band on the hand-mic speaker: 0 main, 1 sub |

Configuration (`-C name=value`):

| Name | Meaning |
|---|---|
| `commode` | 1 = COM mode (above) |
| `clock_sync` | `local` or `utc`: set the radio clock when opening |
| `chanwrite` | 1 = allow channel-field writes (frequency, tones, power, ...) to a side in channel mode. They change the stored channel in the codeplug, so this is off by default |

### Channel mode vs VFO mode

- **VFO mode:** frequency, tones, power and the other channel fields can be changed freely.
- **Channel mode:** those writes are refused with `RPRT -11` unless `chanwrite=1`, because they would rewrite the stored channel.
  - `E n` jumps to channel n of the current zone. A number that isn't programmed there gets `RPRT -1`, and the side stays where it was.
  - `e` returns the side's position in the current zone (+1), which equals the channel number when the zone lists channels in order.
- Switch with `L VFOA VFOMODE 1` (VFO) or `0` (channel); allow about 1.5 s.

## Raw command passthrough

In COM mode, `rigctld`'s `w` (send_cmd) can send any ADATA command. The keepalive thread yields to raw commands, so other software can use protocol features this backend doesn't implement.
Never send `57 23 ...`: it deletes a channel from the codeplug.

## Protocol notes

- **Direct mic:** raw 0x06 keepalive, 0x41 PTT. No init, no lockout.
- **BT-01 ADATA:** `+ADATA:00,NNN\r\n` + payload + `\r\n`, after the `D578UV COM MODE` handshake.
  - `04 <sub>`: reads. `05` settings, `09` head-unit settings, `2C`/`2D` side A/B records, `5E` status.
  - `08 <id> <val>`: settings.
  - `2F <field> <val>`: channel fields.
  - `57 <sub> ...`: bulk and special commands.
  - `51`: clock.

Based on [jrobertfisher/AT-D578UV-software-mic](https://github.com/jrobertfisher/AT-D578UV-software-mic) and reverse engineering of the D578UV v1.21/v1.22 and BT-01 v1.02/v1.03 firmware.
