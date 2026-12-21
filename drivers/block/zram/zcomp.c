// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (C) 2014 Sergey Senozhatsky.
 */

#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/err.h>
#include <linux/slab.h>
#include <linux/wait.h>
#include <linux/sched.h>
#include <linux/cpu.h>
#include <linux/crypto.h>
#include <linux/mm.h>
#include <linux/moduleparam.h>
#include <linux/vmalloc.h>
#if IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS)
#include <linux/zstd.h>
#endif

#include "zcomp.h"

#if IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS)
static int zstd_level = 3;
module_param(zstd_level, int, 0644);
MODULE_PARM_DESC(zstd_level,
		 "Default Zstd compression level for zram native backend (1-22, default: 3)");

struct zcomp_zstd_ctx {
	zstd_cctx *cctx;
	zstd_dctx *dctx;
	void *cwksp;
	void *dwksp;
	zstd_parameters params;
};

static void zcomp_zstd_ctx_free(struct zcomp_zstd_ctx *zctx)
{
	if (!zctx)
		return;
	kvfree(zctx->cwksp);
	kvfree(zctx->dwksp);
	kfree(zctx);
}

static struct zcomp_zstd_ctx *zcomp_zstd_ctx_alloc(int level)
{
	struct zcomp_zstd_ctx *zctx;
	size_t cwksp_size;
	size_t dwksp_size;

	zctx = kzalloc(sizeof(*zctx), GFP_KERNEL);
	if (!zctx)
		return NULL;

	/* Fix srcSize to PAGE_SIZE so zstd shrinks window/hash/chain tables cleanly. */
	zctx->params = zstd_get_params(level, PAGE_SIZE);
	cwksp_size = zstd_cctx_workspace_bound(&zctx->params.cParams);
	dwksp_size = zstd_dctx_workspace_bound();

	zctx->cwksp = kvzalloc(cwksp_size, GFP_KERNEL);
	if (!zctx->cwksp)
		goto err;
	zctx->cctx = zstd_init_cctx(zctx->cwksp, cwksp_size);
	if (!zctx->cctx)
		goto err;

	zctx->dwksp = kvzalloc(dwksp_size, GFP_KERNEL);
	if (!zctx->dwksp)
		goto err;
	zctx->dctx = zstd_init_dctx(zctx->dwksp, dwksp_size);
	if (!zctx->dctx)
		goto err;

	return zctx;
err:
	zcomp_zstd_ctx_free(zctx);
	return NULL;
}

static int zcomp_zstd_compress(struct zcomp_zstd_ctx *zctx,
			       const void *src, void *dst,
			       unsigned int *dst_len)
{
	size_t out_len;

	out_len = zstd_compress_cctx(zctx->cctx, dst, *dst_len,
				     src, PAGE_SIZE, &zctx->params);
	if (zstd_is_error(out_len))
		return -EINVAL;
	*dst_len = out_len;
	return 0;
}

static int zcomp_zstd_decompress(struct zcomp_zstd_ctx *zctx,
				 const void *src, unsigned int src_len,
				 void *dst)
{
	size_t out_len;

	out_len = zstd_decompress_dctx(zctx->dctx, dst, PAGE_SIZE, src, src_len);
	if (zstd_is_error(out_len) || out_len != PAGE_SIZE)
		return -EINVAL;
	return 0;
}
#endif

static const char * const backends[] = {
	"lzo",
	"lzo-rle",
#if IS_ENABLED(CONFIG_CRYPTO_LZ4)
	"lz4",
#endif
#if IS_ENABLED(CONFIG_CRYPTO_LZ4HC)
	"lz4hc",
#endif
#if IS_ENABLED(CONFIG_CRYPTO_842)
	"842",
#endif
#if IS_ENABLED(CONFIG_CRYPTO_ZSTD) || \
	(IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS))
	"zstd",
#endif
};

static void zcomp_strm_free(struct zcomp_strm *zstrm)
{
#if IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS)
	zcomp_zstd_ctx_free(zstrm->zstd);
	zstrm->zstd = NULL;
#endif
	if (!IS_ERR_OR_NULL(zstrm->tfm))
		crypto_free_comp(zstrm->tfm);
	vfree(zstrm->buffer);
	zstrm->tfm = NULL;
	zstrm->buffer = NULL;
}

/*
 * Initialize zcomp_strm structure with ->tfm or native zstd backend,
 * and ->buffer. Return a negative value on error.
 */
static int zcomp_strm_init(struct zcomp_strm *zstrm, struct zcomp *comp)
{
	zstrm->tfm = NULL;
#if IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS)
	zstrm->zstd = NULL;
	if (comp->use_native_zstd) {
		zstrm->zstd = zcomp_zstd_ctx_alloc(comp->zstd_level);
		if (!zstrm->zstd)
			return -ENOMEM;
	} else
#endif
	{
		zstrm->tfm = crypto_alloc_comp(comp->name, 0, 0);
	}
	/*
	 * allocate 2 pages. 1 for compressed data, plus 1 extra for the
	 * case when compressed size is larger than the original one
	 */
	zstrm->buffer = vzalloc(2 * PAGE_SIZE);
	if (
#if IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS)
	    (!comp->use_native_zstd && IS_ERR_OR_NULL(zstrm->tfm)) ||
#else
	    IS_ERR_OR_NULL(zstrm->tfm) ||
#endif
	    !zstrm->buffer) {
		zcomp_strm_free(zstrm);
		return -ENOMEM;
	}
	return 0;
}

bool zcomp_available_algorithm(const char *comp)
{
#if IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS)
	if (!strcmp(comp, "zstd"))
		return true;
#endif
	/*
	 * Crypto does not ignore a trailing new line symbol,
	 * so make sure you don't supply a string containing
	 * one.
	 * This also means that we permit zcomp initialisation
	 * with any compressing algorithm known to crypto api.
	 */
	return crypto_has_comp(comp, 0, 0) == 1;
}

/* show available compressors */
ssize_t zcomp_available_show(const char *comp, char *buf)
{
	bool known_algorithm = false;
	ssize_t sz = 0;
	int i;

	for (i = 0; i < ARRAY_SIZE(backends); i++) {
		if (!strcmp(comp, backends[i])) {
			known_algorithm = true;
			sz += scnprintf(buf + sz, PAGE_SIZE - sz - 2,
					"[%s] ", backends[i]);
		} else {
			sz += scnprintf(buf + sz, PAGE_SIZE - sz - 2,
					"%s ", backends[i]);
		}
	}

	/*
	 * Out-of-tree module known to crypto api or a missing
	 * entry in `backends'.
	 */
	if (!known_algorithm && crypto_has_comp(comp, 0, 0) == 1)
		sz += scnprintf(buf + sz, PAGE_SIZE - sz - 2,
				"[%s] ", comp);

	sz += scnprintf(buf + sz, PAGE_SIZE - sz, "\n");
	return sz;
}

struct zcomp_strm *zcomp_stream_get(struct zcomp *comp)
{
	local_lock(&comp->stream->lock);
	return this_cpu_ptr(comp->stream);
}

void zcomp_stream_put(struct zcomp *comp)
{
	local_unlock(&comp->stream->lock);
}

int zcomp_compress(struct zcomp_strm *zstrm,
		const void *src, unsigned int *dst_len)
{
	/*
	 * Our dst memory (zstrm->buffer) is always `2 * PAGE_SIZE' sized
	 * because sometimes we can endup having a bigger compressed data
	 * due to various reasons: for example compression algorithms tend
	 * to add some padding to the compressed buffer. Speaking of padding,
	 * comp algorithm `842' pads the compressed length to multiple of 8
	 * and returns -ENOSP when the dst memory is not big enough, which
	 * is not something that ZRAM wants to see. We can handle the
	 * `compressed_size > PAGE_SIZE' case easily in ZRAM, but when we
	 * receive -ERRNO from the compressing backend we can't help it
	 * anymore. To make `842' happy we need to tell the exact size of
	 * the dst buffer, zram_drv will take care of the fact that
	 * compressed buffer is too big.
	 */
	*dst_len = PAGE_SIZE * 2;

#if IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS)
	if (zstrm->zstd)
		return zcomp_zstd_compress(zstrm->zstd, src,
					   zstrm->buffer, dst_len);
#endif
	return crypto_comp_compress(zstrm->tfm,
			src, PAGE_SIZE,
			zstrm->buffer, dst_len);
}

int zcomp_decompress(struct zcomp_strm *zstrm,
		const void *src, unsigned int src_len, void *dst)
{
	unsigned int dst_len = PAGE_SIZE;

#if IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS)
	if (zstrm->zstd)
		return zcomp_zstd_decompress(zstrm->zstd, src, src_len, dst);
#endif
	return crypto_comp_decompress(zstrm->tfm,
			src, src_len,
			dst, &dst_len);
}

int zcomp_cpu_up_prepare(unsigned int cpu, struct hlist_node *node)
{
	struct zcomp *comp = hlist_entry(node, struct zcomp, node);
	struct zcomp_strm *zstrm;
	int ret;

	zstrm = per_cpu_ptr(comp->stream, cpu);
	local_lock_init(&zstrm->lock);

	ret = zcomp_strm_init(zstrm, comp);
	if (ret)
		pr_err("Can't allocate a compression stream\n");
	return ret;
}

int zcomp_cpu_dead(unsigned int cpu, struct hlist_node *node)
{
	struct zcomp *comp = hlist_entry(node, struct zcomp, node);
	struct zcomp_strm *zstrm;

	zstrm = per_cpu_ptr(comp->stream, cpu);
	zcomp_strm_free(zstrm);
	return 0;
}

static int zcomp_init(struct zcomp *comp)
{
	int ret;

	comp->stream = alloc_percpu(struct zcomp_strm);
	if (!comp->stream)
		return -ENOMEM;

	ret = cpuhp_state_add_instance(CPUHP_ZCOMP_PREPARE, &comp->node);
	if (ret < 0)
		goto cleanup;
	return 0;

cleanup:
	free_percpu(comp->stream);
	return ret;
}

void zcomp_destroy(struct zcomp *comp)
{
	cpuhp_state_remove_instance(CPUHP_ZCOMP_PREPARE, &comp->node);
	free_percpu(comp->stream);
	kfree(comp);
}

/*
 * search available compressors for requested algorithm.
 * allocate new zcomp and initialize it. return compressing
 * backend pointer or ERR_PTR if things went bad. ERR_PTR(-EINVAL)
 * if requested algorithm is not supported, ERR_PTR(-ENOMEM) in
 * case of allocation error, or any other error potentially
 * returned by zcomp_init().
 */
struct zcomp *zcomp_create(const char *compress)
{
	struct zcomp *comp;
	int error;

	/*
	 * Crypto API will execute /sbin/modprobe if the compression module
	 * is not loaded yet. We must do it here, otherwise we are about to
	 * call /sbin/modprobe under CPU hot-plug lock.
	 */
	if (!zcomp_available_algorithm(compress))
		return ERR_PTR(-EINVAL);

	comp = kzalloc(sizeof(struct zcomp), GFP_KERNEL);
	if (!comp)
		return ERR_PTR(-ENOMEM);

	comp->name = compress;
#if IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS)
	if (!strcmp(compress, "zstd")) {
		comp->use_native_zstd = true;
		comp->zstd_level = clamp_t(int, READ_ONCE(zstd_level),
					   1, zstd_max_clevel());
	}
#endif
	error = zcomp_init(comp);
	if (error) {
		kfree(comp);
		return ERR_PTR(error);
	}
#if IS_ENABLED(CONFIG_ZSTD_COMPRESS) && IS_ENABLED(CONFIG_ZSTD_DECOMPRESS)
	if (comp->use_native_zstd) {
		const zstd_parameters params =
			zstd_get_params(comp->zstd_level, PAGE_SIZE);

		pr_info("zram: using native zstd backend (level=%d, cwksp=%zu B, dwksp=%zu B)\n",
			comp->zstd_level,
			zstd_cctx_workspace_bound(&params.cParams),
			zstd_dctx_workspace_bound());
	}
#endif
	return comp;
}
