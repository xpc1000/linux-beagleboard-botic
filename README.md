# Botic 7 for current BeagleBoard Debian (kernel 6.12)

Out-of-tree build of the **Botic 7** ALSA driver for the BeagleBone Black
(McASP0 I2S / DSD / S/PDIF output, external master clocks), for use with
Twisted Pear **Hermes-BBB + Cronus** and an I2S DAC such as the
**Buffalo 9028 (ES9028)** or the older **Buffalo IIIse (ES9018)**.

No kernel recompile is needed. You build five modules against the headers
of the running kernel, plus one device tree overlay.

| Module | Source | Purpose |
|---|---|---|
| `snd-soc-botic` | `src/botic-card.c` | Machine driver: serconfig routing, clock switching (44k1/48k), DSD switch, card power |
| `snd-soc-sabre32` | `src/sabre32.c` | ES9018 (Buffalo II/III) control over I2C (volume, filters, DPLL, SPDIF input, ...). **ES9018 only.** |
| `snd-soc-botic-codec` | `src/botic-codec.c` | Plain codec for DACs that run on their own controller (Buffalo 9028/9038, ...) or without I2C |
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
sudo apt install build-essential device-tree-compiler python3 wget alsa-utils \
                 linux-headers-$(uname -r)
```

## 2. Build and install

```sh
git clone --depth 1 -b botic7-6.12 https://github.com/xpc1000/linux-beagleboard-botic botic
cd botic
make                 # downloads McASP/EDMA sources for your exact kernel and applies Botic 7
sudo make install    # modules go to /lib/modules/$(uname -r)/updates/
make dtbo
sudo cp dts/BOTIC-SABRE32-00A0.dtbo /lib/firmware/
```

`make` needs internet once, to fetch `sound/soc/ti/` sources for your kernel
version: from github.com/beagleboard/linux for the TI kernels (`-ti-arm32-`),
or from the mainline stable tree for the `-bone` kernels (for example
`6.12.45-bone34`, which the current images ship). Without network it falls back
to the bundled 6.12.34 copy and prints a warning. For 6.12 kernels that copy is
identical to the 6.12.45 sources.

`sudo make install` may print `missing 'System.map' file. Skipping depmod`.
That is harmless: the Makefile runs `depmod` itself right after.

Check that the Botic McASP module replaces the stock one:

```sh
/sbin/modinfo snd-soc-davinci-mcasp | grep -E 'filename|description'
# filename: /lib/modules/.../updates/snd-soc-davinci-mcasp.ko
# description: TI DAVINCI McASP SoC Interface (Botic 7)
```

## 3. Enable the overlay

Pick the overlay for your DAC:

| DAC | Overlay |
|---|---|
| Buffalo 9028 / 9038, or any DAC with its own controller or no I2C | `BOTIC-00A0.dtbo` |
| Buffalo II / IIIse (ES9018) driven by the BeagleBone over I2C | `BOTIC-SABRE32-00A0.dtbo` |

`BOTIC-00A0` is what the old Botic 7 images used with `am335x-boneblack-botic.dtb`.
Do **not** use the SABRE32 overlay with an ES9028/ES9038: the sabre32 driver
writes ES9018 register values, and the ES9028 has a different register map.

Edit `/boot/uEnv.txt` (example for the Buffalo 9028). Keep the image's own
`uname_r=`, `console=` and `cmdline=` lines, and set:

```ini
enable_uboot_overlays=1
dtb=am335x-boneblack-uboot.dtb
uboot_overlay_addr0=/lib/firmware/BOTIC-00A0.dtbo

# HDMI audio/video use McASP0 and the onboard 24.576 MHz oscillator
disable_uboot_overlay_video=1
disable_uboot_overlay_audio=1

# the -bone kernels have no am335x-boneblack-uboot-univ.dtb: leave this off
#enable_uboot_cape_universal=1
#uboot_overlay_pru=AM335X-PRU-UIO-00A0.dtbo
```

`enable_uboot_overlays=1` is required: without it U-Boot ignores every
`uboot_overlay_*` line. `dtb=am335x-boneblack-uboot.dtb` is the BBB device
tree without HDMI, so nothing else claims McASP0. Check which device tree
was booted with `cat /proc/device-tree/chosen/base_dtb`.
On the `-ti-arm32` kernels, `am335x-boneblack-uboot-univ.dtb` with
`enable_uboot_cape_universal=1` works too; the overlay frees the pins it needs.

Remove the old `uname_r=...-botic7...` and `dtb=am335x-boneblack-botic.dtb`
lines if you copy settings from an old Botic image: the stock kernel and
device tree are used now, plus the overlay.

The defaults match a stock Botic 7 setup (22.5792 / 24.576 MHz clocks, both
external, serconfig `MMMM`), so most setups need no options at all.
Otherwise, module options go in `/etc/modprobe.d/botic.conf`. Copy the values your old
Botic system used (`cat /sys/module/snd_soc_botic/parameters/*` on the old
system). For a Cronus with 45.1584 / 49.152 MHz clocks, for example:

```
options snd_soc_botic clk_44k1=45158400 clk_48k=49152000 serconfig=MMMM
```

Reboot, then check:

```sh
ls /proc/device-tree/chosen/overlays/      # BOTIC-00A0.kernel (or BOTIC-SABRE32-00A0.kernel)
dmesg | grep -iE 'botic|sabre|mcasp'       # "using 'default' pinconfig", "48k ext, 44k1 ext, use format switch"
aplay -l                                    # card "Botic"
amixer -c Botic                             # Sabre32 controls (SABRE32 overlay only)
speaker-test -D hw:Botic,0 -c 2 -r 44100 -F S16_LE
speaker-test -D hw:Botic,0 -c 2 -r 44100 -F S32_LE
speaker-test -D hw:Botic,0 -c 2 -r 48000 -F S32_LE   # clock switch to 48k
```

## 4. MPD (bit-perfect)

Debian 12 ships MPD 0.23, Debian 13 ships MPD 0.24. Both work.

```
audio_output {
    type            "alsa"
    name            "Botic"
    device          "hw:Botic,0"
    mixer_type      "none"       # bit-perfect: set the volume on the DAC or preamp
    dop             "no"         # native DSD (DSD_U32_LE) via the format switch
    auto_resample   "no"
    auto_channels   "no"
    auto_format     "no"
}
replaygain          "off"
```

* **Volume.** With `mixer_type "software"`, every volume setting below 100%
  recalculates the samples. MPD before 0.22 also adds dither noise at the
  16-bit level when it does this to 16-bit files, which can be heard as a
  hiss behind quiet 16-bit recordings (24-bit files are not affected).
  `"none"` keeps the data untouched, if the volume is set on the DAC or a
  preamp. If you control the volume from a UPnP app such as BubbleUPnP, use
  `"software"` on MPD 0.22 or later. It turns 16-bit samples into 24-bit
  before scaling them, so the dither sits near -144 dB instead of -96 dB.
  That output is not bit-perfect below 100%, but the change is inaudible.
  With the SABRE32 overlay (ES9018) you can use `mixer_type "hardware"`
  and `mixer_control "Master"`: the DAC changes the volume, and the data stays bit-perfect.
* **No `format` line.** The driver accepts 16, 24 and 32 bit as they are. A
  line like `format "*:32:2"` is harmless for PCM (16 bit gets zero padding),
  but on current MPD it also turns DSD into PCM.
* **Drop old options** from the Botic 7 images: `dsd_usb`, `dsd_native`,
  `dsd_native_type`, `priority` and `period_time`. Current MPD handles native
  DSD with `dop "no"`, and `period_time "1"` asks for the smallest possible
  period, which only adds interrupt load.

With upmpdcli and BubbleUPnP, the volume slider has no effect when
`mixer_type` is `"none"`. Also check that BubbleUPnP does not transcode
or apply its own ReplayGain to Tidal streams.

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
