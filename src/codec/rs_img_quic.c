/* SPDX-License-Identifier: MIT */
#include "rs_img_decoders.h"

#include "rs_core.h"
#include "rs_wire.h"

#include <string.h>

#define RS_QUIC_MAGIC_LE      0x43495551u /* "QUIC" */
#define RS_QUIC_EVOL          3u
#define RS_QUIC_WMIMAX        6u
#define RS_QUIC_WMINEXT       2048u
#define RS_QUIC_BPC           8u
#define RS_QUIC_LEVELS        8u
#define RS_QUIC_MAX_CLEN      32u
#define RS_QUIC_NUM_BUCKETS   9u

enum {
    RS_QUIC_TYPE_GRAY = 1,
    RS_QUIC_TYPE_RGB16 = 2,
    RS_QUIC_TYPE_RGB24 = 3,
    RS_QUIC_TYPE_RGB32 = 4,
    RS_QUIC_TYPE_RGBA = 5,
};

typedef struct {
    const uint8_t *src;
    size_t         len;
    size_t         pos;
    size_t         total_bits;
    size_t         bits_consumed;
    uint64_t       reg;
    int            avail; /* valid bits in low 32 of reg (0..32) */
    bool           eof_pad;
} rs_quic_bs_t;

static uint32_t rs_quic_next_word(rs_quic_bs_t *bs) {
    if (bs->pos + 4u <= bs->len) {
        uint32_t w = rs_get_u32_le(bs->src + bs->pos);
        bs->pos += 4u;
        return w;
    }
    bs->eof_pad = true;
    uint32_t w = 0;
    for (size_t i = 0; i < 4u && bs->pos < bs->len; ++i) {
        w |= (uint32_t)bs->src[bs->pos++] << (i * 8u);
    }
    return w;
}

static void rs_quic_bs_init(rs_quic_bs_t *bs, const uint8_t *src, size_t len) {
    bs->src = src;
    bs->len = len;
    bs->pos = 0;
    bs->total_bits = len * 8u;
    bs->bits_consumed = 0u;
    bs->eof_pad = false;
    uint32_t w0 = rs_quic_next_word(bs);
    uint32_t w1 = rs_quic_next_word(bs);
    bs->reg = ((uint64_t)w0 << 32) | (uint64_t)w1;
    bs->avail = 32;
}

static inline uint32_t rs_quic_peek32(const rs_quic_bs_t *bs) {
    return (uint32_t)(bs->reg >> 32);
}

static inline void rs_quic_eat(rs_quic_bs_t *bs, uint32_t n) {
    if (n == 0u) return;
    bs->bits_consumed += n;
    bs->reg <<= n;
    bs->avail -= (int)n;
    if (bs->avail <= 0) {
        uint32_t nw = rs_quic_next_word(bs);
        bs->reg |= (uint64_t)nw << (unsigned)(-bs->avail);
        bs->avail += 32;
    }
}

typedef struct {
    uint32_t n_gr[RS_QUIC_LEVELS];
    uint32_t not_gr_cwlen[RS_QUIC_LEVELS];
    uint32_t not_gr_suffixlen[RS_QUIC_LEVELS];
    uint32_t not_gr_prefixmask[RS_QUIC_LEVELS];
} rs_quic_family_t;

static void rs_quic_family_init(rs_quic_family_t *fam) {
    uint32_t alt_prefix = RS_QUIC_MAX_CLEN - RS_QUIC_BPC; /* 24 */
    for (uint32_t l = 0; l < RS_QUIC_LEVELS; ++l) {
        uint32_t max_gr = (alt_prefix << l);
        if (max_gr >= 256u) {
            fam->n_gr[l] = 256u;
            fam->not_gr_suffixlen[l] = 0u;
            fam->not_gr_cwlen[l] = 32u;
            fam->not_gr_prefixmask[l] = 0u;
        } else {
            fam->n_gr[l] = max_gr;
            uint32_t rem = 256u - max_gr;
            uint32_t sbits = 0u;
            while ((1u << sbits) < rem) {
                ++sbits;
            }
            fam->not_gr_suffixlen[l] = sbits;
            fam->not_gr_cwlen[l] = alt_prefix + sbits;
            fam->not_gr_prefixmask[l] = (alt_prefix < 32u) ? (0xffffffffu >> alt_prefix) : 0u;
        }
    }
}

static uint32_t rs_clz32(uint32_t v) {
    if (v == 0u) return 32u;
    return (uint32_t)__builtin_clz(v);
}

static bool rs_quic_golomb_decode(
    const rs_quic_family_t *fam,
    uint32_t l,
    uint32_t bits,
    uint32_t *out_cwlen,
    uint8_t *out_sym) {
    if (bits > fam->not_gr_prefixmask[l]) {
        uint32_t q = rs_clz32(bits);
        uint32_t cwlen = q + 1u + l;
        if (cwlen > 32u) {
            return false;
        }
        *out_cwlen = cwlen;
        uint32_t suffix = (l == 0u || cwlen == 32u)
            ? (l == 0u ? 0u : (bits & ((1u << l) - 1u)))
            : ((bits >> (32u - cwlen)) & ((1u << l) - 1u));
        uint32_t sym = (q << l) | suffix;
        if (sym >= 256u) {
            return false;
        }
        *out_sym = (uint8_t)sym;
        return true;
    } else {
        uint32_t cwlen = fam->not_gr_cwlen[l];
        uint32_t sbits = fam->not_gr_suffixlen[l];
        if (cwlen > 32u || sbits == 0u) {
            return false;
        }
        *out_cwlen = cwlen;
        uint32_t shift = 32u - cwlen;
        uint32_t suffix = (shift == 0u ? bits : (bits >> shift)) & ((1u << sbits) - 1u);
        uint32_t sym = fam->n_gr[l] + suffix;
        if (sym >= 256u) {
            return false;
        }
        *out_sym = (uint8_t)sym;
        return true;
    }
}

typedef struct {
    uint32_t pcounters[RS_QUIC_LEVELS];
    uint32_t bestcode;
} rs_quic_bucket_t;

typedef struct {
    rs_quic_bucket_t buckets[RS_QUIC_NUM_BUCKETS];
    uint32_t         wmidx;
    uint32_t         wm_trigger;
    uint32_t         w_cnt;
} rs_quic_chan_t;

static const uint32_t k_wait_masks[RS_QUIC_WMIMAX + 1u] = {
    0x00u, 0x01u, 0x03u, 0x07u, 0x0fu, 0x1fu, 0x3fu
};

/* Map correlation magnitude 0..128 to bucket index 0..8 */
static uint32_t rs_quic_bucket_for_corr(int corr) {
    uint32_t ac = (uint32_t)(corr < 0 ? -corr : corr);
    if (ac == 0u) return 0u;
    if (ac == 1u) return 1u;
    if (ac <= 3u) return 2u;
    if (ac <= 7u) return 3u;
    if (ac <= 15u) return 4u;
    if (ac <= 31u) return 5u;
    if (ac <= 63u) return 6u;
    if (ac <= 95u) return 7u;
    return 8u;
}

static void rs_quic_chan_init(rs_quic_chan_t *ch) {
    memset(ch, 0, sizeof(*ch));
    ch->wmidx = 0u;
    ch->wm_trigger = RS_QUIC_WMINEXT;
    ch->w_cnt = 0u;
    for (uint32_t b = 0; b < RS_QUIC_NUM_BUCKETS; ++b) {
        ch->buckets[b].bestcode = 0u;
    }
}

static void rs_quic_update_model(
    const rs_quic_family_t *fam,
    rs_quic_chan_t *ch,
    rs_quic_bucket_t *bkt,
    uint8_t sym) {
    uint32_t best_l = 0u;
    uint32_t best_val = UINT32_MAX;
    uint32_t q_base = sym;
    for (uint32_t l = 0; l < RS_QUIC_LEVELS; ++l) {
        uint32_t cwlen = (q_base < fam->n_gr[l])
            ? ((q_base >> l) + 1u + l)
            : fam->not_gr_cwlen[l];
        bkt->pcounters[l] += cwlen;
        if (bkt->pcounters[l] < best_val) {
            best_val = bkt->pcounters[l];
            best_l = l;
        }
    }
    bkt->bestcode = best_l;

    if (best_val > ch->wm_trigger) {
        for (uint32_t i = 0; i < RS_QUIC_NUM_BUCKETS; ++i) {
            for (uint32_t l = 0; l < RS_QUIC_LEVELS; ++l) {
                ch->buckets[i].pcounters[l] >>= 1;
            }
        }
        if (ch->wmidx < RS_QUIC_WMIMAX) {
            ++ch->wmidx;
        }
    }
    (void)RS_QUIC_EVOL;
}

static inline int rs_quic_u2s(uint8_t sym) {
    return (int)(int8_t)((sym >> 1) ^ (uint8_t)(-(int)(sym & 1u)));
}

static uint32_t rs_quic_decode_runlen(rs_quic_bs_t *bs) {
    uint32_t runlen = 0u;
    uint32_t rep = 0u;
    for (;;) {
        uint32_t bits = rs_quic_peek32(bs);
        uint32_t ones = rs_clz32(~bits);
        if (ones > 0u) {
            uint32_t take = ones < 8u ? ones : 8u;
            runlen += (1u << rep) * take;
            rs_quic_eat(bs, take);
            if (take < 8u) {
                /* consumed up to 0 stop bit */
                rs_quic_eat(bs, 1u);
                break;
            }
            ++rep;
            if (rep > 20u) break;
        } else {
            rs_quic_eat(bs, 1u);
            break;
        }
    }
    if (rep > 0u && runlen > 0u) {
        uint32_t rem = rs_quic_peek32(bs) >> (32u - rep);
        rs_quic_eat(bs, rep);
        runlen += rem;
    }
    return runlen;
}

proven_err_t rs_decode_quic(
    proven_allocator_t alloc,
    proven_mem_view_t quic_blob,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size) {
    if (quic_blob.ptr == nullptr || out_bgra == nullptr || expected_w == 0 || expected_h == 0) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (expected_w > (uint32_t)(INT32_MAX / 4)) {
        return PROVEN_ERR_OVERFLOW;
    }
    rs_surface_spec_t spec = {
        .width = expected_w,
        .height = expected_h,
        .stride = (int32_t)(expected_w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t needed_out = 0;
    proven_err_t err = rs_surface_validate(&spec, out_size, &needed_out);
    if (!proven_is_ok(err)) return err;

    if (quic_blob.size < 24u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t magic = rs_get_u32_le(quic_blob.ptr + 0);
    uint32_t version = rs_get_u32_le(quic_blob.ptr + 4);
    uint32_t qtype = rs_get_u32_le(quic_blob.ptr + 8);
    uint32_t width = rs_get_u32_le(quic_blob.ptr + 12);
    uint32_t height = rs_get_u32_le(quic_blob.ptr + 16);

    if (magic != RS_QUIC_MAGIC_LE || version != 0u || width != expected_w || height != expected_h) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    uint32_t n_channels = 0u;
    switch (qtype) {
    case RS_QUIC_TYPE_GRAY:  n_channels = 1u; break;
    case RS_QUIC_TYPE_RGB24:
    case RS_QUIC_TYPE_RGB32: n_channels = 3u; break;
    case RS_QUIC_TYPE_RGBA:  n_channels = 4u; break;
    default: return PROVEN_ERR_UNSUPPORTED;
    }

    if (!proven_alloc_is_valid(alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }

    size_t corr_row_bytes = 0u;
    size_t corr_ch_bytes = 0u;
    size_t corr_total = 0u;
    if (PROVEN_CKD_MUL(&corr_row_bytes, (size_t)width, sizeof(int)) ||
        PROVEN_CKD_MUL(&corr_ch_bytes, corr_row_bytes, (size_t)n_channels) ||
        PROVEN_CKD_MUL(&corr_total, corr_ch_bytes, 2u) ||
        corr_total > (64u * 1024u * 1024u)) {
        return PROVEN_ERR_OVERFLOW;
    }
    proven_result_mem_mut_t corr_mem = alloc.alloc_fn(alloc.ctx, corr_total, 8u);
    if (!proven_is_ok(corr_mem.err)) {
        return corr_mem.err;
    }
    int *corr_buf = (int *)corr_mem.value.ptr;
    memset(corr_buf, 0, corr_total);

    rs_quic_family_t fam;
    rs_quic_family_init(&fam);

    rs_quic_chan_t chans[4];
    for (uint32_t c = 0; c < n_channels; ++c) {
        rs_quic_chan_init(&chans[c]);
    }

    rs_quic_bs_t bs;
    rs_quic_bs_init(&bs, quic_blob.ptr + 20u, quic_blob.size - 20u);

    size_t row_stride = (size_t)width * 4u;
    /* BGRX channel mapping for RGB24/RGB32/RGBA: wire order R(2), G(1), B(0), A(3) */
    const uint32_t ch_dst_off[4] = {
        n_channels == 1u ? 0u : 2u,
        1u,
        0u,
        3u,
    };

    uint32_t rle_remain = 0u;
    for (uint32_t y = 0; y < height; ++y) {
        uint8_t *cur_row = out_bgra + (size_t)y * row_stride;
        const uint8_t *prev_row = (y > 0u) ? (out_bgra + (size_t)(y - 1u) * row_stride) : nullptr;
        int *prev_corr = corr_buf;
        int *cur_corr = corr_buf + (size_t)width * n_channels;

        if (y == 0u) {
            for (uint32_t x = 0; x < width; ++x) {
                for (uint32_t c = 0; c < n_channels; ++c) {
                    uint32_t d = ch_dst_off[c];
                    uint32_t bidx = (x == 0u) ? 0u : rs_quic_bucket_for_corr(cur_corr[(x - 1u) * n_channels + c]);
                    rs_quic_bucket_t *bkt = &chans[c].buckets[bidx];
                    uint32_t cwlen = 0u;
                    uint8_t sym = 0u;
                    if (!rs_quic_golomb_decode(&fam, bkt->bestcode, rs_quic_peek32(&bs), &cwlen, &sym)) {
                        alloc.free_fn(alloc.ctx, corr_buf);
                        return PROVEN_ERR_INVALID_FORMAT;
                    }
                    rs_quic_eat(&bs, cwlen);
                    int err_val = rs_quic_u2s(sym);
                    cur_corr[x * n_channels + c] = err_val;
                    uint8_t pred = (x == 0u) ? 0u : cur_row[(x - 1u) * 4u + d];
                    cur_row[x * 4u + d] = (uint8_t)((int)pred + err_val);
                    if ((++chans[c].w_cnt & k_wait_masks[chans[c].wmidx]) == 0u) {
                        rs_quic_update_model(&fam, &chans[c], bkt, sym);
                    }
                    if (bs.bits_consumed > bs.total_bits) {
                        alloc.free_fn(alloc.ctx, corr_buf);
                        return PROVEN_ERR_INVALID_FORMAT;
                    }
                }
                if (n_channels == 1u) {
                    uint8_t v = cur_row[x * 4u + 0u];
                    cur_row[x * 4u + 1u] = v;
                    cur_row[x * 4u + 2u] = v;
                    cur_row[x * 4u + 3u] = 0xffu;
                } else if (n_channels == 3u) {
                    cur_row[x * 4u + 3u] = 0xffu;
                }
            }
        } else {
            rle_remain = 0u;
            for (uint32_t x = 0; x < width; ++x) {
                if (x > 0u &&
                    memcmp(cur_row + (size_t)(x - 1u) * 4u, prev_row + (size_t)(x - 1u) * 4u, 4u) == 0 &&
                    rle_remain == 0u) {
                    rle_remain = rs_quic_decode_runlen(&bs);
                    if (bs.bits_consumed > bs.total_bits) {
                        alloc.free_fn(alloc.ctx, corr_buf);
                        return PROVEN_ERR_INVALID_FORMAT;
                    }
                    if (rle_remain > 0u) {
                        --rle_remain;
                        memcpy(cur_row + (size_t)x * 4u, cur_row + (size_t)(x - 1u) * 4u, 4u);
                        for (uint32_t c = 0; c < n_channels; ++c) {
                            cur_corr[x * n_channels + c] = 0;
                        }
                        continue;
                    }
                } else if (x > 0u && rle_remain > 0u) {
                    --rle_remain;
                    memcpy(cur_row + (size_t)x * 4u, cur_row + (size_t)(x - 1u) * 4u, 4u);
                    for (uint32_t c = 0; c < n_channels; ++c) {
                        cur_corr[x * n_channels + c] = 0;
                    }
                    continue;
                }

                for (uint32_t c = 0; c < n_channels; ++c) {
                    uint32_t d = ch_dst_off[c];
                    int corr_a = (x > 0u) ? cur_corr[(x - 1u) * n_channels + c] : 0;
                    int corr_b = prev_corr[x * n_channels + c];
                    uint32_t bidx = rs_quic_bucket_for_corr((corr_a + corr_b) >> 1);
                    rs_quic_bucket_t *bkt = &chans[c].buckets[bidx];
                    uint32_t cwlen = 0u;
                    uint8_t sym = 0u;
                    if (!rs_quic_golomb_decode(&fam, bkt->bestcode, rs_quic_peek32(&bs), &cwlen, &sym)) {
                        alloc.free_fn(alloc.ctx, corr_buf);
                        return PROVEN_ERR_INVALID_FORMAT;
                    }
                    rs_quic_eat(&bs, cwlen);
                    int err_val = rs_quic_u2s(sym);
                    cur_corr[x * n_channels + c] = err_val;
                    int pred = (x == 0u)
                        ? (int)prev_row[d]
                        : (((int)cur_row[(x - 1u) * 4u + d] + (int)prev_row[x * 4u + d]) >> 1);
                    cur_row[x * 4u + d] = (uint8_t)(pred + err_val);
                    if ((++chans[c].w_cnt & k_wait_masks[chans[c].wmidx]) == 0u) {
                        rs_quic_update_model(&fam, &chans[c], bkt, sym);
                    }
                    if (bs.bits_consumed > bs.total_bits) {
                        alloc.free_fn(alloc.ctx, corr_buf);
                        return PROVEN_ERR_INVALID_FORMAT;
                    }
                }
                if (n_channels == 1u) {
                    uint8_t v = cur_row[x * 4u + 0u];
                    cur_row[x * 4u + 1u] = v;
                    cur_row[x * 4u + 2u] = v;
                    cur_row[x * 4u + 3u] = 0xffu;
                } else if (n_channels == 3u) {
                    cur_row[x * 4u + 3u] = 0xffu;
                }
            }
        }

        if (bs.bits_consumed > bs.total_bits) {
            alloc.free_fn(alloc.ctx, corr_buf);
            return PROVEN_ERR_INVALID_FORMAT;
        }
        /* Swap prev_corr and cur_corr rows for next scanline */
        if (y + 1u < height) {
            memcpy(prev_corr, cur_corr, corr_ch_bytes);
        }
    }

    alloc.free_fn(alloc.ctx, corr_buf);
    return bs.bits_consumed > bs.total_bits ? PROVEN_ERR_INVALID_FORMAT : PROVEN_OK;
}
