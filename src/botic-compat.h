/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Small helpers so the Botic sources build on the kernels shipped by
 * BeagleBoard.org Debian images (5.10-ti, 6.1-ti, 6.6-ti, 6.12-ti).
 */
#ifndef __BOTIC_COMPAT_H
#define __BOTIC_COMPAT_H

#include <linux/version.h>
#include <sound/soc.h>

/* asoc_*() helpers were renamed to snd_soc_*() in 6.7 */
#ifndef snd_soc_rtd_to_codec
#define snd_soc_rtd_to_codec(rtd, n)	asoc_rtd_to_codec(rtd, n)
#define snd_soc_rtd_to_cpu(rtd, n)	asoc_rtd_to_cpu(rtd, n)
#define snd_soc_substream_to_rtd(ss)	asoc_substream_to_rtd(ss)
#endif

/* platform_driver.remove() returns void since 6.11 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 0)
#define BOTIC_REMOVE_RET		void
#define BOTIC_REMOVE_RETURN(x)		do { (void)(x); return; } while (0)
#else
#define BOTIC_REMOVE_RET		int
#define BOTIC_REMOVE_RETURN(x)		return (x)
#endif

/*
 * Botic 7 selects S/PDIF output by passing this DAI format. The botic7
 * kernel defined it in soc-dai.h; mainline never had it, so it is
 * private to the Botic modules (value must match mcasp/apply-botic7.py).
 */
#ifndef SND_SOC_DAIFMT_DIT
#define SND_SOC_DAIFMT_DIT	8
#endif

#endif /* __BOTIC_COMPAT_H */
