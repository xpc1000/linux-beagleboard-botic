# Botic 7 for current BeagleBoard Debian (kernel 6.12)

Out-of-tree build of the **Botic 7** ALSA driver for the BeagleBone Black
(McASP0 I2S / DSD / S/PDIF output, external master clocks), for use with
Twisted Pear **Hermes-BBB + Cronus** and an I2C-controlled
**Buffalo IIIse (ES9018)** DAC.

No kernel recompile is needed. You build five modules against the headers
of the running kernel, plus one device tree overlay.

| Module | Source | Purpose |
|---|---|---|
| `snd-soc-botic` | `src/botic-card.c` | Machine driver: serconfig routing, clock switching (44k1/48k), DSD switch, card power |
| `snd-soc-sabre32` | `src/sabre32.c` | ES9018 control over I2C (volume, filters, DPLL, SPDIF input, ...) |
| `snd-soc-botic-codec` | `src/botic-codec.c` | Dummy codec for DACs without I2C control |
| `snd-soc-davinci-mcasp` | stock McASP driver + `mcasp/apply-botic7.py` | Replaces the kernel's McASP module: DSD, S/PDIF on the I2S port, run-time serializer map, autogpio mute |
| `snd-soc-ti-edma` | stock EDMA PCM + `mcasp/apply-botic7.py` | Replaces the kernel's module: 24x larger DMA buffers (DSD512) |

## Where this comes from

* **Botic 7** by Miroslav Rudisin (miero): https://github.com/miero/botic-dev,
  branch `master-v48` (kernel 4.8, December 2016). Its first commit is
  "initial import from botic7pre1". This is the base of this port.
* The 6.x API conversion of the codec drivers follows Christian Kröner's
  (coroner21) 4.19 port: https://github.com/coroner21/linux-am33xbot.
* Botic 7 shipped a full copy of the 4.8 McASP driver. Here its changes are
  re-applied by `mcasp/apply-botic7.py` onto the McASP driver of *your*
  kernel, so upstream fixes since 4.8 are kept. Two botic7 hunks are not
  re-applied because 6.12 already does the same thing upstream (right-justified
  TX rotation and DIT slot size/rotation).

### Changes compared to botic-dev master-v48

* 6.x ASoC API: component codecs, dai_link components, `snd_soc_rtd_to_*()`,
  devm card registration, void `remove()`.
* GPIOs use the descriptor API, so the DT properties are now named
  `int-masterclk-enable-gpios`, `ext-masterclk-switch-gpios`,
  `dsd-format-switch-gpios`, `card-power-switch-gpios`.
* `SND_SOC_DAIFMT_DIT` came from a patched botic kernel header. It is now a
  private define (value 8) shared by the Botic modules.
* Fix: in botic7 the McASP driver forgot the DIT format between the card's
  `set_fmt()` and its own `hw_params()`, so S/PDIF only worked if nothing had
  been played as I2S before. The DIT format is now remembered.
* Fix: two `pm_runtime` reference leaks on McASP `set_clkdiv()` error paths.
* The autogpio DT values move from platform data (another botic kernel patch)
  into the McASP driver itself; the DT property names are unchanged.
* Overlays rewritten with `AM33XX_PADCONF()` for current BeagleBoard device
  trees, and they free the cape-universal pin helpers. The pin values are
  identical to the botic7 overlays.

## What was tested

* Cross-compiled with no warnings (`W=1`) against BeagleBoard kernel
  `v6.12.34-ti-arm32-r12` (`bb.org_defconfig`), linked against the full kernel
  `Module.symvers` (no unresolved symbols).
* Both overlays apply to `am335x-boneblack-uboot-univ.dtb` with `fdtoverlay`.
* **Not tested on hardware.** Please report what `dmesg` says.

## 1. Prepare the BeagleBone

Works on every BeagleBone Black revision (A5, B, C): they all use the same AM335x.

Flash the current official image **"BeagleBone Black Debian 12.11 IoT (v6.12.x)"**
from https://www.beagleboard.org/distros. It already runs the 6.12 kernel this
port was built against. Then:

```sh
uname -r                       # e.g. 6.12.34-ti-arm32-r12
sudo apt update
sudo apt install build-essential device-tree-compiler python3 wget \
                 linux-headers-$(uname -r)
```

## 2. Build and install

```sh
git clone -b botic7-6.12 https://github.com/xpc1000/linux-beagleboard-botic botic
cd botic
make                 # downloads McASP/EDMA sources for your exact kernel and applies Botic 7
sudo make install    # modules go to /lib/modules/$(uname -r)/updates/
make dtbo
sudo cp dts/BOTIC-SABRE32-00A0.dtbo /lib/firmware/
```

`make` needs internet once, to fetch `sound/soc/ti/` sources for your kernel
version from github.com/beagleboard/linux. Without network it falls back to
the bundled 6.12.34 copy and prints a warning.

Check that the Botic McASP module replaces the stock one:

```sh
modinfo snd-soc-davinci-mcasp | grep -E 'filename|description'
# filename: /lib/modules/.../updates/snd-soc-davinci-mcasp.ko
# description: TI DAVINCI McASP SoC Interface (Botic 7)
```

## 3. Enable the overlay

Edit `/boot/uEnv.txt`:

```ini
uboot_overlay_addr0=/lib/firmware/BOTIC-SABRE32-00A0.dtbo

# HDMI audio/video use McASP0 and the onboard 24.576 MHz oscillator
disable_uboot_overlay_video=1
disable_uboot_overlay_audio=1

# keep cape universal enabled (the overlay frees the pins it needs)
enable_uboot_cape_universal=1
```

Use `BOTIC-00A0.dtbo` instead if your DAC is not controlled over I2C.

Module options go in `/etc/modprobe.d/botic.conf`. For a Cronus with
45.1584 / 49.152 MHz clocks, for example:

```
options snd_soc_botic clk_44k1=45158400 clk_48k=49152000 serconfig=MMMM
```

Reboot, then check:

```sh
ls /proc/device-tree/chosen/overlays/      # BOTIC-SABRE32-00A0.kernel
dmesg | grep -iE 'botic|sabre|mcasp'       # "using 'default' pinconfig", "48k ext, 44k1 ext, use format switch"
aplay -l                                    # card "Botic"
amixer -c Botic                             # Sabre32 controls
speaker-test -D hw:Botic,0 -c 2 -r 44100 -F S32_LE
speaker-test -D hw:Botic,0 -c 2 -r 48000 -F S32_LE   # clock switch to 48k
```

## 4. MPD

```
audio_output {
    type            "alsa"
    name            "Botic"
    device          "hw:Botic,0"
    mixer_type      "hardware"
    mixer_control   "Master"
    dop             "no"         # native DSD (DSD_U32_LE) via the format switch
}
```

## Module options (`snd_soc_botic`, unchanged from Botic 7)

| Option | Default | Meaning |
|---|---|---|
| `serconfig` | `MMMM` | One letter per data pin AXR0..AXR3: `I` I2S only, `D` DSD only, `M` I2S and DSD, `S` S/PDIF, `R` record, `-` unused. S/PDIF cannot be mixed with I2S/DSD. Takes effect at the next playback. |
| `pinconfig` | `default` | `default`: AXR2 on P9_42. `compat`: AXR2 on P9_28 (original BBB wiring, also goes to the HDMI chip). |
| `ext_masterclk` | 3 | 0 onboard only, 1 ext 44k1 + onboard 48k, 2 ext 48k only, 3 both ext, +4 invert clock switch (P9_24), 9 ext 44k1 only |
| `dsd_format_switch` | 1 | 0 off, 1 on, +2 invert polarity (P9_26) |
| `dai_format` | 16385 | I2S + NB_NF + CBS_CFS |
| `clk_44k1` | 22579200 | Masterclock for 44.1k rates in Hz |
| `clk_48k` | 24576000 | Masterclock for 48k rates in Hz |
| `blr_ratio` | 64 | BCLK/LRCLK ratio (32, 48, 64) |

### McASP device tree options (overlay, `&mcasp0`)

`autogpio-mask`, `autogpio-muted`, `autogpio-playing` (default 0, off): use
spare AXR pins as mute GPIOs. Low 16 bits apply to PCM playback, high 16 bits
to DSD playback, one bit per AXR pin.

## After a kernel upgrade

Re-run `make distclean && make && sudo make install` so the modules and the
McASP/EDMA copies match the new kernel.
