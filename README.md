# AnyTone AT-D578UVIII Hamlib Fork

This is a fork of [Hamlib](https://github.com/Hamlib/Hamlib) with an extended backend for the AnyTone AT-D578UVIII (and AT-D578UV Pro), Hamlib model **37001**. Everything outside `rigs/anytone/` follows upstream Hamlib.

- **Default (`commode=0`):** PTT over the hand-mic protocol. The radio stays usable.
- **COM mode (`-C commode=1`):** the BT-01 head-unit protocol. This covers frequency, VFO/channel mode, channel select and names, power, bandwidth, squelch, volume, tones, repeater shift, DMR fields and encryption, speaker routing, busy/DCD and the clock. The radio shows "EXTERNAL CABLE MODE" while connected.

The full command list and caveats are in [rigs/anytone/README.md](rigs/anytone/README.md).

## Usage

```bash
# PTT only (default, no radio lockout)
rigctl -m 37001 -r /dev/ttyUSB0

# Full control (locks the radio's front panel)
rigctl -m 37001 -C commode=1 -r /dev/ttyUSB0

# Shared by several programs, both sides addressable
rigctld -m 37001 -C commode=1 -r /dev/ttyUSB0 --vfo
```

On macOS the serial device is typically `/dev/cu.usbserial-*` or `/dev/cu.SLAB_USBtoUART`.

## Prebuilt static binaries

Pushing an `atd578-*` tag runs `.github/workflows/atd578-static-release.yml`. It publishes self-contained `rigctld`/`rigctl` builds for Raspberry Pi OS (armhf) and Ubuntu 22.04 (x86-64) as a GitHub release.

## Build from source

### Prerequisites

```bash
# Debian/Ubuntu
sudo apt install git build-essential automake autoconf libtool pkg-config libusb-1.0-0-dev

# macOS (Homebrew)
brew install automake autoconf libtool pkg-config libusb
```

### Fresh clone and build

```bash
git clone https://github.com/CowboyPilot/Hamlib.git
cd Hamlib
./bootstrap
./configure --prefix=/usr/local
make -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu)"
sudo make install
sudo ldconfig 2>/dev/null   # Linux only
```

### Pull updates and rebuild

```bash
cd Hamlib
git pull
make -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu)"
sudo make install
sudo ldconfig 2>/dev/null   # Linux only
```

If `make` fails after a pull (new files or changed build config), do a full reconfigure:

```bash
./bootstrap
./configure --prefix=/usr/local
make -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu)"
sudo make install
sudo ldconfig 2>/dev/null   # Linux only
```

## Verify installation

```bash
rigctl -l | grep -i anytone
# Should show:
#  37001  AnyTone  AT-D578UVIII  ...  Beta  RIG_MODEL_ATD578UVIII
```

---

For general Hamlib documentation, API reference, and supported radios, see the [upstream project](https://github.com/Hamlib/Hamlib).
