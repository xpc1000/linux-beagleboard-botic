// SPDX-License-Identifier: GPL-2.0-only
/*
 * ASoC Botic sound card (Botic 7) for BeagleBone Black
 *
 * Miroslav Rudisin <miero@seznam.cz>
 * Source: https://github.com/miero/botic-dev (branch master-v48, kernel 4.8)
 * Port to 6.x kernels (gpiod, dai_link components, devm card): 2026
 *
 * Module parameters are unchanged from botic7:
 *   pinconfig, ext_masterclk, dsd_format_switch, serconfig, dai_format,
 *   clk_44k1, clk_48k, blr_ratio
 */
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/pinctrl/consumer.h>
#include <sound/core.h>
#include <sound/pcm.h>
#include <sound/soc.h>
#include <sound/pcm_params.h>

#include "botic-compat.h"

#define ENABLE_EXT_MASTERCLK_44K1 1
#define ENABLE_EXT_MASTERCLK_48K 2
#define ENABLE_EXT_MASTERCLK_SWITCH_INVERT 4
#define ENABLE_EXT_MASTERCLK_SINGLE 8

#define ENABLE_DSD_FORMAT_SWITCH 1
#define ENABLE_DSD_FORMAT_SWITCH_INVERT 2

/* McASP set_clkdiv() ids, see sound/soc/ti/davinci-mcasp.h */
#define BOTIC_MCASP_CLKDIV_AUXCLK	0
#define BOTIC_MCASP_CLKDIV_BCLK		1
#define BOTIC_MCASP_CLKDIV_BCLK_FS_RATIO 2

static char *pinconfig = "default";
/* I (I2S only), D (DSD only), M (I2S and DSD), S (SPDIF), R (Record/Capture) */
static char *serconfig = "MMMM";

static int ext_masterclk = ENABLE_EXT_MASTERCLK_44K1 | ENABLE_EXT_MASTERCLK_48K;
static int dsd_format_switch = ENABLE_DSD_FORMAT_SWITCH;
static int dai_format = SND_SOC_DAIFMT_CBS_CFS | SND_SOC_DAIFMT_NB_NF |
			SND_SOC_DAIFMT_I2S;

static int clk_44k1 = 22579200;
static int clk_48k = 24576000;
static int blr_ratio = 64;

struct botic_priv {
	struct gpio_desc *int_masterclk_enable;
	struct gpio_desc *ext_masterclk_switch;
	struct gpio_desc *dsd_format_switch;
	struct gpio_desc *card_power_switch;
};

static int is_dsd(snd_pcm_format_t format)
{
	switch (format) {
	case SNDRV_PCM_FORMAT_DSD_U8:
	case SNDRV_PCM_FORMAT_DSD_U16_LE:
	case SNDRV_PCM_FORMAT_DSD_U16_BE:
	case SNDRV_PCM_FORMAT_DSD_U32_LE:
	case SNDRV_PCM_FORMAT_DSD_U32_BE:
		return 1;
	default:
		return 0;
	}
}

/* gpiod_set_value() that tolerates a missing (optional) GPIO */
static void botic_gpio_set(struct gpio_desc *gpio, int value)
{
	if (gpio)
		gpiod_set_value_cansleep(gpio, value);
}

struct botic_ser_setup {
	int dai_fmt;
	unsigned int nch_tx;
	unsigned int tx_slots[4];
	unsigned int nch_rx;
	unsigned int rx_slots[4];
};

static int botic_setup_serializers(struct device *dev,
				   struct snd_soc_dai *cpu_dai,
				   snd_pcm_format_t format,
				   struct botic_ser_setup *ser_setup)
{
	int n_i2s = 0;
	int n_dsd = 0;
	int n_spdif = 0;
	int i;
	int ret;

	/* clear serializer setup */
	memset(ser_setup, 0, sizeof(*ser_setup));

	if (!serconfig || strnlen(serconfig, 4) < 4) {
		dev_err(dev, "serconfig must have 4 characters\n");
		return -EINVAL;
	}

	for (i = 0; i < 4; i++) {
		switch (serconfig[i]) {
		case 'I':
			if (is_dsd(format))
				continue;
			n_i2s++;
			break;
		case 'D':
			if (!is_dsd(format))
				continue;
			n_dsd++;
			break;
		case 'M':
			n_i2s++;
			n_dsd++;
			break;
		case 'S':
			n_spdif++;
			break;
		case 'R':
			ser_setup->rx_slots[ser_setup->nch_rx++] = i;
			continue;
		case '-':
			continue;
		default:
			dev_err(dev, "invalid character '%c' in serconfig\n",
				serconfig[i]);
			return -EINVAL;
		}
		ser_setup->tx_slots[ser_setup->nch_tx++] = i;
	}

	if (n_spdif > 0 && (n_i2s + n_dsd) != 0) {
		dev_err(dev, "SPDIF cannot be combined with other formats\n");
		return -EINVAL;
	}

	if (n_dsd == 0 && is_dsd(format)) {
		dev_err(dev, "no pins for DSD playback\n");
		return -EINVAL;
	}

	ret = snd_soc_dai_set_channel_map(cpu_dai, ser_setup->nch_tx,
			ser_setup->tx_slots, ser_setup->nch_rx, ser_setup->rx_slots);
	if (ret < 0)
		return ret;

	ser_setup->dai_fmt = dai_format;
	if (n_spdif > 0)
		ser_setup->dai_fmt = SND_SOC_DAIFMT_DIT;

	return 0;
}

static int botic_hw_params(struct snd_pcm_substream *substream,
			   struct snd_pcm_hw_params *params)
{
	struct snd_soc_pcm_runtime *rtd = snd_soc_substream_to_rtd(substream);
	struct snd_soc_dai *codec_dai = snd_soc_rtd_to_codec(rtd, 0);
	struct snd_soc_dai *cpu_dai = snd_soc_rtd_to_cpu(rtd, 0);
	struct botic_priv *priv = snd_soc_card_get_drvdata(rtd->card);
	struct device *dev = rtd->card->dev;
	unsigned int sysclk, bclk, divisor;
	struct botic_ser_setup ser_setup;
	snd_pcm_format_t format = params_format(params);
	unsigned int rate = params_rate(params);
	int ret;

	/* setup CPU serializers */
	ret = botic_setup_serializers(dev, cpu_dai, format, &ser_setup);
	if (ret < 0)
		return ret;

	/* set codec DAI configuration */
	ret = snd_soc_dai_set_fmt(codec_dai, ser_setup.dai_fmt);
	if ((ret < 0) && (ret != -ENOTSUPP))
		return ret;

	/* set cpu DAI configuration */
	ret = snd_soc_dai_set_fmt(cpu_dai, botic_cpu_dai_fmt(ser_setup.dai_fmt));
	if (ret < 0)
		return ret;

	/* select correct clock for requested sample rate */
	if ((clk_44k1 != 0) && (clk_44k1 % rate == 0)) {
		sysclk = clk_44k1;
		botic_gpio_set(priv->int_masterclk_enable, 0);
		/* set level to LOW for 44k1 sampling rates */
		botic_gpio_set(priv->ext_masterclk_switch,
			       !!(ext_masterclk & ENABLE_EXT_MASTERCLK_SWITCH_INVERT));
	} else if ((clk_48k != 0) && (clk_48k % rate == 0)) {
		sysclk = clk_48k;
		/* set level to HIGH for 48k sampling rates */
		botic_gpio_set(priv->ext_masterclk_switch,
			       !(ext_masterclk & ENABLE_EXT_MASTERCLK_SWITCH_INVERT));
		if (!(ext_masterclk & ENABLE_EXT_MASTERCLK_48K)) {
			/* 44k1 clock is disabled now, we can enable onboard clock */
			botic_gpio_set(priv->int_masterclk_enable, 1);
		}
	} else if ((dai_format & SND_SOC_DAIFMT_CBM_CFM) == 0) {
		dev_err(dev, "unsupported rate %u\n", rate);
		return -EINVAL;
	} else {
		dev_dbg(dev, "slave rate %u\n", rate);
		sysclk = 0;
	}

	/* setup DSD format switch */
	if (!(dsd_format_switch & ENABLE_DSD_FORMAT_SWITCH)) {
		/* DSD format switch is disabled */
	} else if (is_dsd(format)) {
		/* set level to HIGH for DSD playback */
		botic_gpio_set(priv->dsd_format_switch,
			       !(dsd_format_switch & ENABLE_DSD_FORMAT_SWITCH_INVERT));
	} else {
		/* set level to LOW for PCM playback */
		botic_gpio_set(priv->dsd_format_switch,
			       !!(dsd_format_switch & ENABLE_DSD_FORMAT_SWITCH_INVERT));
	}

	/* set the codec system clock */
	ret = snd_soc_dai_set_sysclk(codec_dai, 0, sysclk, SND_SOC_CLOCK_IN);
	if ((ret < 0) && (ret != -ENOTSUPP))
		return ret;

	/* use the external clock (AHCLKX pin is an input, clk_id 0) */
	ret = snd_soc_dai_set_sysclk(cpu_dai, 0, sysclk, SND_SOC_CLOCK_IN);
	if (ret < 0) {
		dev_warn(dev, "unable to set clock to CPU; ret=%d\n", ret);
		return ret;
	}

	ret = snd_soc_dai_set_clkdiv(cpu_dai, BOTIC_MCASP_CLKDIV_AUXCLK, 1);
	if (ret < 0) {
		dev_warn(dev, "unsupported set_clkdiv0\n");
		return ret;
	}

	if ((dai_format & SND_SOC_DAIFMT_CBM_CFM) != 0) {
		dev_dbg(dev, "slave mode...\n");
		return 0;
	}

	switch (format) {
	case SNDRV_PCM_FORMAT_DSD_U8:
		/* Clock rate for DSD matches bitrate */
		ret = snd_soc_dai_set_clkdiv(cpu_dai,
					     BOTIC_MCASP_CLKDIV_BCLK_FS_RATIO, 0);
		bclk = 8 * rate;
		break;

	case SNDRV_PCM_FORMAT_DSD_U16_LE:
	case SNDRV_PCM_FORMAT_DSD_U16_BE:
		ret = snd_soc_dai_set_clkdiv(cpu_dai,
					     BOTIC_MCASP_CLKDIV_BCLK_FS_RATIO, 0);
		bclk = 16 * rate;
		break;

	case SNDRV_PCM_FORMAT_DSD_U32_LE:
	case SNDRV_PCM_FORMAT_DSD_U32_BE:
		ret = snd_soc_dai_set_clkdiv(cpu_dai,
					     BOTIC_MCASP_CLKDIV_BCLK_FS_RATIO, 0);
		bclk = 32 * rate;
		break;

	default:
		/* PCM */
		ret = snd_soc_dai_set_clkdiv(cpu_dai,
					     BOTIC_MCASP_CLKDIV_BCLK_FS_RATIO,
					     blr_ratio);
		if (blr_ratio != 0)
			bclk = blr_ratio * rate;
		else
			bclk = snd_soc_params_to_bclk(params);
		break;
	}
	if (ret < 0) {
		dev_warn(dev, "unsupported BCLK/LRCLK ratio\n");
		return ret;
	}
	if (!bclk) {
		dev_err(dev, "unable to compute BCLK\n");
		return -EINVAL;
	}

	divisor = (sysclk + (bclk / 2)) / bclk;
	ret = snd_soc_dai_set_clkdiv(cpu_dai, BOTIC_MCASP_CLKDIV_BCLK, divisor);
	if (ret < 0) {
		dev_warn(dev, "unsupported set_clkdiv1 (divisor %u)\n", divisor);
		return ret;
	}

	/* Insert delay needed for enabled clocks. */
	udelay(50);

	return 0;
}

static const struct snd_soc_ops botic_ops = {
	.hw_params = botic_hw_params,
};

SND_SOC_DAILINK_DEFS(botic,
	DAILINK_COMP_ARRAY(COMP_EMPTY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

/* digital audio interface glue - connects codec <--> CPU */
static struct snd_soc_dai_link botic_dai = {
	.name = "ExtDAC",
	.stream_name = "external",
	.ops = &botic_ops,
	SND_SOC_DAILINK_REG(botic),
};

static struct snd_soc_card botic_card = {
	.name = "Botic",
	.owner = THIS_MODULE,
	.dai_link = &botic_dai,
	.num_links = 1,
};

static int botic_get_gpio(struct device *dev, const char *name, int value,
			  struct gpio_desc **out)
{
	struct gpio_desc *gpio;

	gpio = devm_gpiod_get_optional(dev, name,
				       value ? GPIOD_OUT_HIGH : GPIOD_OUT_LOW);
	if (IS_ERR(gpio))
		return dev_err_probe(dev, PTR_ERR(gpio),
				     "failed to get '%s' GPIO\n", name);
	if (!gpio)
		dev_info(dev, "no '%s' GPIO configured\n", name);

	*out = gpio;
	return 0;
}

static int botic_select_pinconfig(struct device *dev)
{
	struct pinctrl *pctl;
	struct pinctrl_state *pctl_state;
	int ret;

	pctl = devm_pinctrl_get(dev);
	if (IS_ERR(pctl))
		return dev_err_probe(dev, PTR_ERR(pctl), "no pinctrl\n");

	pctl_state = pinctrl_lookup_state(pctl, pinconfig);
	if (IS_ERR(pctl_state)) {
		dev_err(dev, "unable to lookup pinconfig %s\n", pinconfig);
		return PTR_ERR(pctl_state);
	}
	ret = pinctrl_select_state(pctl, pctl_state);
	if (ret < 0) {
		dev_err(dev, "unable to set pinconfig %s\n", pinconfig);
		return ret;
	}
	dev_info(dev, "using '%s' pinconfig\n", pinconfig);

	return 0;
}

static int asoc_botic_card_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;
	struct snd_soc_dai_link *dai = &botic_dai;
	struct botic_priv *priv;
	int ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	/* load selected pinconfig ("default" or "compat") */
	ret = botic_select_pinconfig(dev);
	if (ret)
		return ret;

	/* GPIO to control internal 24.576MHz oscillator */
	ret = botic_get_gpio(dev, "int-masterclk-enable", 0,
			     &priv->int_masterclk_enable);
	if (ret)
		return ret;

	/* GPIO for the card power switch */
	ret = botic_get_gpio(dev, "card-power-switch", 0,
			     &priv->card_power_switch);
	if (ret)
		return ret;

	if (ext_masterclk & (ENABLE_EXT_MASTERCLK_44K1 | ENABLE_EXT_MASTERCLK_48K)) {
		/* GPIO to switch between external 22.5792MHz and 24.576MHz oscillators */
		ret = botic_get_gpio(dev, "ext-masterclk-switch", 1,
				     &priv->ext_masterclk_switch);
		if (ret)
			return ret;

		switch (ext_masterclk & (ENABLE_EXT_MASTERCLK_44K1 |
					 ENABLE_EXT_MASTERCLK_48K)) {
		case ENABLE_EXT_MASTERCLK_44K1:
			if (ext_masterclk & ENABLE_EXT_MASTERCLK_SINGLE)
				clk_48k = 0;
			/* else: fallback to internal oscillator for 48k */
			break;
		case ENABLE_EXT_MASTERCLK_48K:
			clk_44k1 = 0;
			break;
		default:
			/* use both oscillators */
			break;
		}
	} else {
		ext_masterclk = 0;
		/* only the onboard 24.576MHz oscillator is available */
		clk_44k1 = 0;
	}

	if (dsd_format_switch & ENABLE_DSD_FORMAT_SWITCH) {
		ret = botic_get_gpio(dev, "dsd-format-switch", 1,
				     &priv->dsd_format_switch);
		if (ret)
			return ret;
	} else {
		dsd_format_switch = 0;
	}

	dai->codecs->of_node = of_parse_phandle(np, "audio-codec", 0);
	if (!dai->codecs->of_node) {
		dev_err(dev, "missing 'audio-codec' phandle\n");
		return -ENOENT;
	}
	ret = of_property_read_string_index(np, "audio-codec-dai", 0,
					    &dai->codecs->dai_name);
	if (ret < 0) {
		dev_err(dev, "missing 'audio-codec-dai' name\n");
		goto err_put_codec;
	}

	dai->cpus->of_node = of_parse_phandle(np, "audio-port", 0);
	if (!dai->cpus->of_node) {
		dev_err(dev, "missing 'audio-port' phandle\n");
		ret = -ENOENT;
		goto err_put_codec;
	}
	dai->platforms->of_node = dai->cpus->of_node;

	botic_card.dev = dev;
	snd_soc_card_set_drvdata(&botic_card, priv);

	ret = devm_snd_soc_register_card(dev, &botic_card);
	if (ret) {
		dev_err_probe(dev, ret, "snd_soc_register_card failed\n");
		goto err_put_cpu;
	}

	dev_info(dev, "48k %s, 44k1 %s, %s format switch\n",
		 (ext_masterclk & ENABLE_EXT_MASTERCLK_48K) ? "ext" :
			(clk_48k != 0 ? "int" : "none"),
		 (ext_masterclk & ENABLE_EXT_MASTERCLK_44K1) ? "ext" : "none",
		 (dsd_format_switch & ENABLE_DSD_FORMAT_SWITCH) ? "use" : "do not use");

	/* switch the card on */
	botic_gpio_set(priv->card_power_switch, 1);

	return 0;

err_put_cpu:
	of_node_put(dai->cpus->of_node);
	dai->cpus->of_node = NULL;
	dai->platforms->of_node = NULL;
err_put_codec:
	of_node_put(dai->codecs->of_node);
	dai->codecs->of_node = NULL;
	return ret;
}

static BOTIC_REMOVE_RET asoc_botic_card_remove(struct platform_device *pdev)
{
	struct snd_soc_card *card = platform_get_drvdata(pdev);
	struct botic_priv *priv = snd_soc_card_get_drvdata(card);

	/* switch the oscillator and the card off; card is unregistered by devm */
	botic_gpio_set(priv->int_masterclk_enable, 0);
	botic_gpio_set(priv->card_power_switch, 0);

	of_node_put(botic_dai.cpus->of_node);
	of_node_put(botic_dai.codecs->of_node);

	BOTIC_REMOVE_RETURN(0);
}

static void asoc_botic_card_shutdown(struct platform_device *pdev)
{
	struct snd_soc_card *card = platform_get_drvdata(pdev);
	struct botic_priv *priv;

	if (!card)
		return;
	priv = snd_soc_card_get_drvdata(card);
	if (priv && priv->card_power_switch) {
		/* switch the card off first */
		gpiod_set_value_cansleep(priv->card_power_switch, 0);
		/* sleep until card will be powered down safely */
		mdelay(1000);
	}
}

#ifdef CONFIG_PM_SLEEP
static int asoc_botic_card_suspend(struct device *dev)
{
	struct snd_soc_card *card = dev_get_drvdata(dev);
	struct botic_priv *priv = snd_soc_card_get_drvdata(card);
	int ret;

	ret = snd_soc_suspend(dev);
	/* switch the card off before going suspend */
	botic_gpio_set(priv->card_power_switch, 0);
	return ret;
}

static int asoc_botic_card_resume(struct device *dev)
{
	struct snd_soc_card *card = dev_get_drvdata(dev);
	struct botic_priv *priv = snd_soc_card_get_drvdata(card);

	/* switch the card on after resuming from suspend */
	botic_gpio_set(priv->card_power_switch, 1);
	return snd_soc_resume(dev);
}
#endif

static const struct dev_pm_ops asoc_botic_card_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(asoc_botic_card_suspend, asoc_botic_card_resume)
};

static const struct of_device_id asoc_botic_card_dt_ids[] = {
	{ .compatible = "botic-audio-card" },
	{ },
};
MODULE_DEVICE_TABLE(of, asoc_botic_card_dt_ids);

static struct platform_driver asoc_botic_card_driver = {
	.probe = asoc_botic_card_probe,
	.remove = asoc_botic_card_remove,
	.shutdown = asoc_botic_card_shutdown,
	.driver = {
		.name = "asoc-botic-card",
		.of_match_table = asoc_botic_card_dt_ids,
		.pm = &asoc_botic_card_pm_ops,
	},
};

module_platform_driver(asoc_botic_card_driver);

module_param(pinconfig, charp, 0444);
MODULE_PARM_DESC(pinconfig, "selected pin configuration");

module_param(ext_masterclk, int, 0444);
MODULE_PARM_DESC(ext_masterclk, "available external masterclocks");

module_param(dsd_format_switch, int, 0444);
MODULE_PARM_DESC(dsd_format_switch, "mode of dsd format switch");

module_param(serconfig, charp, 0644);
MODULE_PARM_DESC(serconfig, "serializer configuration");

module_param(dai_format, int, 0644);
MODULE_PARM_DESC(dai_format, "output format and clock sources configuration");

module_param(clk_44k1, int, 0644);
MODULE_PARM_DESC(clk_44k1, "frequency of crystal for 44k1 modes");

module_param(clk_48k, int, 0644);
MODULE_PARM_DESC(clk_48k, "frequency of crystal for 48k modes");

module_param(blr_ratio, int, 0644);
MODULE_PARM_DESC(blr_ratio, "force BCLK/LRCLK ratio");

MODULE_AUTHOR("Miroslav Rudisin");
MODULE_DESCRIPTION("ASoC Botic sound card");
MODULE_LICENSE("GPL");
MODULE_ALIAS("platform:asoc-botic-card");
