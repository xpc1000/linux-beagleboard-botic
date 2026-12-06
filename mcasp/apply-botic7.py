#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""
Forward-port the Botic 7 McASP changes (miero/botic-dev, branch master-v48,
kernel 4.8) onto the stock McASP / EDMA PCM drivers of a current kernel.

The original botic7 code shipped a full copy of the 4.8 davinci-mcasp.c.
Here the botic7 changes are re-applied as anchored edits so they land on
the McASP driver that matches the running BeagleBoard kernel (6.12):

  * DSD playback: one slot per serializer, burst frame sync, FSX pin held
    low as GPIO while DSD plays (dsd_mode per stream)
  * S/PDIF (DIT) on the I2S DAI, selected at run time by the card
    (serconfig 'S'), BCLK/FSX pins held low while S/PDIF plays
  * set_channel_map(): run-time serializer routing (serconfig)
  * mute_stream(): "autogpio" - drive spare AXR pins as mute GPIOs
    (DT: autogpio-mask / autogpio-muted / autogpio-playing)
  * BCLK divider range check, halved divider in DIT mode
  * rates up to 384 kHz (+ continuous), DSD formats
  * edma-pcm: 24x larger DMA buffers (200 ms of DSD512)

Upstream changes since 4.8 already cover the botic7 right-justified
rotation fix and the DIT channel-size handling, so those hunks are not
re-applied.

Usage:
  apply-botic7.py mcasp <in davinci-mcasp.c> <out davinci-mcasp.c>
  apply-botic7.py edma  <in edma-pcm.c>      <out edma-pcm.c>
"""
import re
import sys


def sub_once(src, pattern, repl, what, flags=0):
    new, n = re.subn(pattern, repl, src, count=1, flags=flags)
    if n != 1:
        sys.exit(f"apply-botic7: could not find anchor for: {what}")
    return new


def sub_first(src, alternatives, what):
    """Apply the first (pattern, repl) pair that matches exactly once."""
    for pattern, repl in alternatives:
        new, n = re.subn(pattern, repl, src, count=1)
        if n == 1:
            return new
    sys.exit(f"apply-botic7: could not find anchor for: {what}")


def func_span(s, header):
    start = s.index(header)
    end = s.index("\n}\n", start) + 3
    return start, end


def patch_mcasp(s):
    if "BOTIC7" in s:
        sys.exit("apply-botic7: file is already patched")

    # ---- header -------------------------------------------------------
    s = sub_once(s,
        r'(#include "davinci-mcasp.h"\n)',
        r'\1\n/* BOTIC7: format value used by the Botic card to select S/PDIF */\n'
        r'#ifndef SND_SOC_DAIFMT_DIT\n#define SND_SOC_DAIFMT_DIT\t8\n#endif\n\n'
        r'#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 0)\n'
        r'#define BOTIC_CMAP_CONST const\n#else\n#define BOTIC_CMAP_CONST\n#endif\n',
        "includes")
    if "#include <linux/version.h>" not in s:
        s = s.replace("#include <linux/module.h>\n",
                      "#include <linux/module.h>\n#include <linux/version.h>\n", 1)

    # ---- struct davinci_mcasp ------------------------------------------
    s = sub_once(s,
        r"(\tu32\tirq_request\[2\];\n)",
        r"\1\tbool\tdsd_mode[2];\t/* BOTIC7 */\n",
        "struct: irq_request")
    s = sub_once(s,
        r"(\tstruct snd_pcm_hw_constraint_list chconstr\[2\];\n)(\};\n)",
        r"\1\n\t/* BOTIC7: AXR pins used as mute GPIOs */\n"
        r"\tu32 autogpio_mask;\n\tu32 autogpio_muted;\n\tu32 autogpio_playing;\n\2"
        "\nstatic int davinci_mcasp_mute_stream(struct snd_soc_dai *cpu_dai,\n"
        "\t\t\t\t     int mute, int stream);\n",
        "struct end")

    # ---- set_dai_fmt(): run-time switch to DIT ---------------------------
    s = sub_once(s,
        r"(\tif \(!fmt\)\n\t\treturn 0;\n\n\tpm_runtime_get_sync\(mcasp->dev\);\n)",
        r"\1"
        "\tif ((fmt & SND_SOC_DAIFMT_FORMAT_MASK) == SND_SOC_DAIFMT_DIT) {\n"
        "\t\tif (mcasp->dsd_mode[SNDRV_PCM_STREAM_PLAYBACK]) {\n"
        "\t\t\tret = -EINVAL;\n\t\t\tgoto out;\n\t\t}\n"
        "\t\tmcasp->op_mode = DAVINCI_MCASP_DIT_MODE;\n"
        "\t\t/* remember DIT, hw_params() re-applies dai_fmt */\n"
        "\t\tmcasp->dai_fmt = fmt;\n"
        "\t\tgoto out;\n\t}\n"
        "\tmcasp->op_mode = DAVINCI_MCASP_IIS_MODE;\n",
        "set_dai_fmt() start")

    # ---- set_clkdiv(): BCLK divider ------------------------------------
    st, en = func_span(s, "static int __davinci_mcasp_set_clkdiv(")
    body = s[st:en]
    body = sub_once(body,
        r"(\tcase MCASP_CLKDIV_BCLK:\t\t\t/\* BCLK divider \*/\n)",
        r"\1\t\tif (mcasp->op_mode == DAVINCI_MCASP_DIT_MODE)\n\t\t\tdiv /= 2;\n"
        "\t\tif (div < 1 || div > 32) {\n"
        "\t\t\tpm_runtime_put(mcasp->dev);\n\t\t\treturn -EINVAL;\n\t\t}\n",
        "set_clkdiv BCLK")
    # fixed upstream in later kernels
    if not re.search(r"\tdefault:\n\t\tpm_runtime_put\(mcasp->dev\);\n\t\treturn -EINVAL;", body):
        body = sub_once(body,
            r"\tdefault:\n\t\treturn -EINVAL;\n\t\}",
            "\tdefault:\n\t\tpm_runtime_put(mcasp->dev);\n\t\treturn -EINVAL;\n\t}",
            "set_clkdiv default (pm_runtime leak)")
    s = s[:st] + body + s[en:]

    # ---- mcasp_common_hw_param() ----------------------------------------
    st, en = func_span(s, "static int mcasp_common_hw_param(")
    body = s[st:en]
    body = sub_first(body, [
        (r"u8 slots = mcasp->tdm_slots;",
         "u8 slots = mcasp->dsd_mode[stream] ? 1 : mcasp->tdm_slots; /* BOTIC7 */"),
        # 6.19+: separate TX/RX slot counts
        (r"\tslots = mcasp_get_tdm_slots\(mcasp, stream\);",
         "\tslots = mcasp->dsd_mode[stream] ? 1 :\n"
         "\t\tmcasp_get_tdm_slots(mcasp, stream); /* BOTIC7 */"),
        ], "slots")
    body = sub_once(body, r"(\tu32 reg;\n)",
        r"\1\tu32 disable_pins, disable_pins_mask;\n", "locals")
    body = sub_once(body,
        r"(\tif \(stream == SNDRV_PCM_STREAM_PLAYBACK\) \{\n\t\tmcasp_set_reg\(mcasp, DAVINCI_MCASP_TXSTAT_REG)",
        "\t/*\n\t * BOTIC7: hold unused clock pins low as GPIO:\n"
        "\t * S/PDIF needs neither BCLK nor LRCLK, DSD needs no LRCLK.\n\t */\n"
        "\tif (stream != SNDRV_PCM_STREAM_PLAYBACK) {\n"
        "\t\tdisable_pins = 0;\n\t\tdisable_pins_mask = 0;\n"
        "\t} else if (mcasp->op_mode == DAVINCI_MCASP_DIT_MODE) {\n"
        "\t\tdisable_pins = BIT(PIN_BIT_AFSX) | BIT(PIN_BIT_ACLKX);\n\t\tdisable_pins_mask = BIT(PIN_BIT_AFSX) | BIT(PIN_BIT_ACLKX);\n"
        "\t} else if (mcasp->dsd_mode[stream]) {\n"
        "\t\tdisable_pins = BIT(PIN_BIT_AFSX);\n\t\tdisable_pins_mask = BIT(PIN_BIT_AFSX) | BIT(PIN_BIT_ACLKX);\n"
        "\t} else {\n"
        "\t\tdisable_pins = 0;\n\t\tdisable_pins_mask = BIT(PIN_BIT_AFSX) | BIT(PIN_BIT_ACLKX);\n"
        "\t}\n"
        "\tmcasp_mod_bits(mcasp, DAVINCI_MCASP_PFUNC_REG, disable_pins,\n"
        "\t\t       disable_pins_mask);\n"
        "\tmcasp_clr_bits(mcasp, DAVINCI_MCASP_PDOUT_REG, disable_pins);\n"
        "\tmcasp_set_bits(mcasp, DAVINCI_MCASP_PDIR_REG, disable_pins);\n\n"
        r"\1",
        "pin disabling")
    # active serializers are McASP pins again (autogpio may have taken them)
    body = sub_once(body,
        r"(\t\tif \(mcasp->serial_dir\[i\] == TX_MODE &&\n\t\t\t\t\ttx_ser < max_tx_serializers\) \{\n)",
        r"\1\t\t\tmcasp_clr_bits(mcasp, DAVINCI_MCASP_PFUNC_REG, BIT(PIN_BIT_AXR(i)));\n",
        "TX serializer PFUNC")
    body = sub_once(body,
        r"(\t\t\} else if \(mcasp->serial_dir\[i\] == RX_MODE &&\n\t\t\t\t\trx_ser < max_rx_serializers\) \{\n)",
        r"\1\t\t\tmcasp_clr_bits(mcasp, DAVINCI_MCASP_PFUNC_REG, BIT(PIN_BIT_AXR(i)));\n",
        "RX serializer PFUNC")
    s = s[:st] + body + s[en:]

    # ---- mcasp_i2s_hw_param() ---------------------------------------------
    st, en = func_span(s, "static int mcasp_i2s_hw_param(")
    body = s[st:en]
    body = sub_once(body, r"(\tu32 busel = 0;\n)", r"\1\tu32 mod;\n", "i2s locals")
    body = sub_once(body,
        r"(\tif \(!mcasp->dat_port\)\n\t\tbusel = TXSEL;\n)",
        r"\1\n\tif (mcasp->dsd_mode[stream]) {\t/* BOTIC7 */\n"
        "\t\tmask = 1;\n\t\tbusel = 0;\n\t\tmod = 0;\n"
        "\t} else {\n\t\tmod = total_slots;\n\t}\n",
        "i2s dsd block")
    body, n1 = re.subn(r"FSXMOD\(total_slots\)", "FSXMOD(mod)", body)
    body, n2 = re.subn(r"FSRMOD\(total_slots\)", "FSRMOD(mod)", body)
    if n1 < 1 or n2 < 1:
        sys.exit("apply-botic7: FSXMOD/FSRMOD anchors not found")
    body = sub_once(body, r"\n\treturn 0;\n\}\n$",
        "\n\t/* Disable the DIT (BOTIC7: DIT may have been used before) */\n"
        "\tmcasp_clr_bits(mcasp, DAVINCI_MCASP_TXDITCTL_REG, DITEN);\n\n"
        "\treturn 0;\n}\n",
        "i2s end")
    s = s[:st] + body + s[en:]

    # ---- mcasp_dit_hw_param(): undo I2S framing ----------------------------
    s = sub_once(s,
        r"(static int mcasp_dit_hw_param\(struct davinci_mcasp \*mcasp,\n\s*unsigned int rate\)\n\{\n\tu8 \*cs_bytes = \(u8 \*\)&mcasp->iec958_status;\n)",
        r"\1\n\t/* BOTIC7: the I2S DAI may have set data delay and MSB first */\n"
        "\tmcasp_mod_bits(mcasp, DAVINCI_MCASP_TXFMT_REG, FSXDLY(0),\n"
        "\t\t       TXORD | FSXDLY(3));\n",
        "dit_hw_param start")

    # ---- hw_params() ------------------------------------------------------
    s = sub_once(s,
        r"(static int davinci_mcasp_hw_params\(struct snd_pcm_substream \*substream,)",
        "static int is_dsd(snd_pcm_format_t format)\n{\n"
        "\tswitch (format) {\n"
        "\tcase SNDRV_PCM_FORMAT_DSD_U8:\n"
        "\tcase SNDRV_PCM_FORMAT_DSD_U16_LE:\n"
        "\tcase SNDRV_PCM_FORMAT_DSD_U16_BE:\n"
        "\tcase SNDRV_PCM_FORMAT_DSD_U32_LE:\n"
        "\tcase SNDRV_PCM_FORMAT_DSD_U32_BE:\n"
        "\t\treturn 1;\n"
        "\tdefault:\n\t\treturn 0;\n\t}\n}\n\n"
        r"\1",
        "hw_params")
    st, en = func_span(s, "static int davinci_mcasp_hw_params(")
    body = s[st:en]
    body = sub_once(body,
        r"(\tint ret;\n(?:\tunsigned int sysclk_freq = [^\n]*\n)?\n)(\tswitch \(params_format\(params\)\) \{)",
        r"\1\tmcasp->dsd_mode[substream->stream] = is_dsd(params_format(params));\n\n"
        "\t/* BOTIC7: mute the autogpio outputs during reconfiguration */\n"
        "\tret = davinci_mcasp_mute_stream(cpu_dai, 1, substream->stream);\n"
        "\tif (ret)\n\t\treturn ret;\n\n"
        r"\2",
        "hw_params dsd_mode")
    body = sub_once(body,
        r"(\tcase SNDRV_PCM_FORMAT_S8:\n)(\t\tword_length = 8;)",
        r"\1\tcase SNDRV_PCM_FORMAT_DSD_U8:\n\2", "8 bit")
    body = sub_once(body,
        r"(\tcase SNDRV_PCM_FORMAT_S16_LE:\n)(\t\tword_length = 16;)",
        r"\1\tcase SNDRV_PCM_FORMAT_DSD_U16_LE:\n\tcase SNDRV_PCM_FORMAT_DSD_U16_BE:\n\2",
        "16 bit")
    body = sub_once(body,
        r"(\tcase SNDRV_PCM_FORMAT_S32_LE:\n)(\t\tword_length = 32;)",
        r"\1\tcase SNDRV_PCM_FORMAT_DSD_U32_LE:\n\tcase SNDRV_PCM_FORMAT_DSD_U32_BE:\n\2",
        "32 bit")
    body = sub_once(body,
        r"(\t\tif \(!mcasp->max_format_width)\)",
        r"\1 && !mcasp->dsd_mode[substream->stream])", "max_format_width")
    s = s[:st] + body + s[en:]

    # ---- rates --------------------------------------------------------------
    s = sub_once(s,
        r"(static const unsigned int davinci_mcasp_dai_rates\[\] = \{\n\s*8000, 11025, 16000, 22050, 32000, 44100, 48000, 64000,\n\s*88200, 96000, 176400, 192000),",
        r"\1, 352800, 384000,", "rate list")
    s = sub_once(s,
        r"#define DAVINCI_MCASP_RATES\tSNDRV_PCM_RATE_8000_192000",
        "#define DAVINCI_MCASP_RATES\t(SNDRV_PCM_RATE_8000_384000 | \\\n"
        "\t\t\t\t SNDRV_PCM_RATE_CONTINUOUS) /* BOTIC7 */",
        "DAVINCI_MCASP_RATES")
    s = sub_once(s,
        r"(#define DAVINCI_MCASP_PCM_FMTS \(.*?SNDRV_PCM_FMTBIT_U32_LE)\)",
        r"\1 | \\\n\t\t\t\tSNDRV_PCM_FMTBIT_DSD_U8 | \\\n"
        r"\t\t\t\tSNDRV_PCM_FMTBIT_DSD_U16_LE | \\\n"
        r"\t\t\t\tSNDRV_PCM_FMTBIT_DSD_U32_LE)",
        "PCM_FMTS", flags=re.S)

    # ---- new DAI ops: set_channel_map, mute_stream --------------------------
    new_ops = r'''
/* BOTIC7: run-time serializer routing, used by the Botic "serconfig" */
static int davinci_mcasp_set_channel_map(struct snd_soc_dai *cpu_dai,
		unsigned int tx_num, BOTIC_CMAP_CONST unsigned int *tx_slot,
		unsigned int rx_num, BOTIC_CMAP_CONST unsigned int *rx_slot)
{
	struct davinci_mcasp *mcasp = snd_soc_dai_get_drvdata(cpu_dai);
	unsigned int chan;
	unsigned int slot;

	/*
	 * Notice: This sets serializer map.
	 *         There might be multiple channels on each serializer.
	 */
	for (chan = 0; chan < tx_num; chan++)
		if (tx_slot[chan] >= mcasp->num_serializer)
			return -EINVAL;

	for (chan = 0; chan < rx_num; chan++)
		if (rx_slot[chan] >= mcasp->num_serializer)
			return -EINVAL;

	for (slot = 0; slot < mcasp->num_serializer; slot++)
		mcasp->serial_dir[slot] = INACTIVE_MODE;

	for (chan = 0; chan < tx_num; chan++)
		mcasp->serial_dir[tx_slot[chan]] = TX_MODE;

	for (chan = 0; chan < rx_num; chan++)
		mcasp->serial_dir[rx_slot[chan]] = RX_MODE;

	return 0;
}

/* BOTIC7: drive the "autogpio" AXR pins as mute outputs */
static int davinci_mcasp_mute_stream(struct snd_soc_dai *cpu_dai,
				     int mute, int stream)
{
	struct davinci_mcasp *mcasp = snd_soc_dai_get_drvdata(cpu_dai);
	u32 mask;
	u32 val;

	mask = mcasp->autogpio_mask;
	if (!mask)
		return 0;

	val = mute ? mcasp->autogpio_muted : mcasp->autogpio_playing;
	if (mcasp->dsd_mode[stream]) {
		mask = (mask & 0xffff0000U) >> 16;
		val = (val & 0xffff0000U) >> 16;
	} else {
		mask &= 0xffffU;
		val &= 0xffffU;
	}

	pm_runtime_get_sync(mcasp->dev);
	mcasp_set_bits(mcasp, DAVINCI_MCASP_PFUNC_REG, mask);
	mcasp_mod_bits(mcasp, DAVINCI_MCASP_PDOUT_REG, val, mask);
	mcasp_set_bits(mcasp, DAVINCI_MCASP_PDIR_REG, mask);
	pm_runtime_put(mcasp->dev);

	return 0;
}

static const struct snd_soc_dai_ops davinci_mcasp_dai_ops = {'''
    s = sub_once(s, r"\nstatic const struct snd_soc_dai_ops davinci_mcasp_dai_ops = \{",
                 lambda m: new_ops, "dai_ops")
    s = sub_once(s,
        r"(\t\.set_tdm_slot\t= davinci_mcasp_set_tdm_slot,\n)",
        r"\1\t.set_channel_map = davinci_mcasp_set_channel_map,\t/* BOTIC7 */\n"
        r"\t.mute_stream\t= davinci_mcasp_mute_stream,\t/* BOTIC7 */\n",
        "dai_ops members")

    # ---- DIT channel status is needed even on the I2S DAI -------------------
    s = sub_once(s,
        r"(\tif \(mcasp->op_mode == DAVINCI_MCASP_DIT_MODE\) \{\n\t\tdavinci_mcasp_init_iec958_status\(mcasp\);\n)",
        "\t/* BOTIC7: S/PDIF can be selected at run time on the I2S DAI */\n"
        "\tif (mcasp->op_mode != DAVINCI_MCASP_DIT_MODE)\n"
        "\t\tdavinci_mcasp_init_iec958_status(mcasp);\n\n"
        r"\1",
        "dai_probe iec958")

    # ---- DT: autogpio-* -------------------------------------------------------
    s = sub_once(s,
        r"(\n)(\tif \(of_property_read_u32\(np, \"auxclk-fs-ratio\", &val\) == 0\))",
        r"\1\t/* BOTIC7 */\n"
        "\tif (of_property_read_u32(np, \"autogpio-mask\", &val) == 0)\n"
        "\t\tmcasp->autogpio_mask = val;\n"
        "\tif (of_property_read_u32(np, \"autogpio-muted\", &val) == 0)\n"
        "\t\tmcasp->autogpio_muted = val;\n"
        "\tif (of_property_read_u32(np, \"autogpio-playing\", &val) == 0)\n"
        "\t\tmcasp->autogpio_playing = val;\n\n\\2",
        "get_config autogpio")

    s = s.replace('MODULE_DESCRIPTION("TI DAVINCI McASP SoC Interface");',
                  'MODULE_DESCRIPTION("TI DAVINCI McASP SoC Interface (Botic 7)");')
    return s


def patch_edma(s):
    if "BOTIC7" in s:
        sys.exit("apply-botic7: edma file is already patched")
    s = sub_once(s, r"\.buffer_bytes_max\t= 128 \* 1024,",
                 ".buffer_bytes_max\t= 24 * 128 * 1024, /* BOTIC7: DSD512 */",
                 "buffer_bytes_max")
    s = sub_once(s, r"\.period_bytes_max\t= 64 \* 1024,",
                 ".period_bytes_max\t= 24 * 64 * 1024, /* BOTIC7 */",
                 "period_bytes_max")
    s = sub_once(s, r"\.prealloc_buffer_size = 128 \* 1024,",
                 ".prealloc_buffer_size = 24 * 128 * 1024, /* BOTIC7 */",
                 "prealloc_buffer_size")
    return s


def main():
    if len(sys.argv) != 4 or sys.argv[1] not in ("mcasp", "edma"):
        sys.exit(__doc__)
    s = open(sys.argv[2]).read()
    s = patch_mcasp(s) if sys.argv[1] == "mcasp" else patch_edma(s)
    open(sys.argv[3], "w").write(s)


if __name__ == "__main__":
    main()
