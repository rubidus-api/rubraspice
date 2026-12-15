/* SPDX-License-Identifier: MIT */
#include "rs_img_decoders.h"

#include "rs_core.h"
#include "rs_wire.h"

#include <string.h>

#define RS_QUIC_MAGIC_LE   0x43495551u /* "QUIC" */
#define RS_QUIC_VERSION_0  0u
#define RS_QUIC_MAX_CLEN   26u
#define RS_QUIC_WMIMAX     6u
#define RS_QUIC_WMINEXT    2048u
#define RS_QUIC_MAX_CODES  8u
#define RS_QUIC_NUM_BKTS   8u
#define RS_QUIC_MEL_STATES 32u
#define RS_QUIC_MAX_DIM    65536u
#define RS_QUIC_CORR_CAP   (64u * 1024u * 1024u)

enum {
    RS_QUIC_TYPE_GRAY  = 1,
    RS_QUIC_TYPE_RGB16 = 2,
    RS_QUIC_TYPE_RGB24 = 3,
    RS_QUIC_TYPE_RGB32 = 4,
    RS_QUIC_TYPE_RGBA  = 5,
};

static const uint32_t k_quic_tabrand[256] = {
    0x02c57542u, 0x35427717u, 0x2f5a2153u, 0x9244f155u, 0x7bd26d07u, 0x354c6052u, 0x57329b28u, 0x2993868eu,
    0x6cd8808cu, 0x147b46e0u, 0x99db66afu, 0xe32b4cacu, 0x1b671264u, 0x9d433486u, 0x62a4c192u, 0x06089a4bu,
    0x9e3dce44u, 0xdaabee13u, 0x222425eau, 0xa46f331du, 0xcd589250u, 0x8bb81d7fu, 0xc8b736b9u, 0x35948d33u,
    0xd7ac7fd0u, 0x5fbe2803u, 0x2cfbc105u, 0x013dbc4eu, 0x7a37820fu, 0x39f88e9eu, 0xedd58794u, 0xc5076689u,
    0xfcada5a4u, 0x64c2f46du, 0xb3ba3243u, 0x8974b4f9u, 0x5a05aebdu, 0x20afcd00u, 0x39e2b008u, 0x88a18a45u,
    0x600bde29u, 0xf3971aceu, 0xf37b0a6bu, 0x7041495bu, 0x70b707abu, 0x06beffbbu, 0x4206051fu, 0xe13c4ee3u,
    0xc1a78327u, 0x91aa067cu, 0x8295f72au, 0x732917a6u, 0x1d871b4du, 0x4048f136u, 0xf1840e7eu, 0x6a6048c1u,
    0x696cb71au, 0x7ff501c3u, 0x0fc6310bu, 0x57e0f83du, 0x8cc26e74u, 0x11a525a2u, 0x946934c7u, 0x7cd888f0u,
    0x8f9d8604u, 0x4f86e73bu, 0x04520316u, 0xdeeea20cu, 0xf1def496u, 0x67687288u, 0xf540c5b2u, 0x22401484u,
    0x3478658au, 0xc2385746u, 0x01979c2cu, 0x5dad73c8u, 0x0321f58bu, 0xf0fedbeeu, 0x92826ddfu, 0x284bec73u,
    0x5b1a1975u, 0x03df1e11u, 0x20963e01u, 0xa17cf12bu, 0x740d776eu, 0xa7a6bf3cu, 0x01b5cce4u, 0x1118aa76u,
    0xfc6fac0au, 0xce927e9bu, 0x00bf2567u, 0x806f216cu, 0xbca69056u, 0x795bd3e9u, 0xc9dc4557u, 0x8929b6c2u,
    0x789d52ecu, 0x3f3fbf40u, 0xb9197368u, 0xa38c15b5u, 0xc3b44fa8u, 0xca8333b0u, 0xb7e8d590u, 0xbe807febu,
    0xbf5f8360u, 0xd99e2f5cu, 0x372928e1u, 0x7c757c4cu, 0x0db5b154u, 0xc01ede02u, 0x1fc86e78u, 0x1f3985beu,
    0xb4805c77u, 0x00c880fau, 0x974c1b12u, 0x35ab0214u, 0xb2dc840du, 0x5b00ae37u, 0xd313b026u, 0xb260969du,
    0x7f4c8879u, 0x1734c4d3u, 0x49068631u, 0xb9f6a021u, 0x6b863e6fu, 0xcee5debfu, 0x29f8c9fbu, 0x53dd6880u,
    0x72b61223u, 0x1f67a9fdu, 0x0a0f6993u, 0x13e59119u, 0x11cca12eu, 0xfe6b6766u, 0x16b6effcu, 0x97918fc4u,
    0xc2b8a563u, 0x94f2f741u, 0x0bfa8c9au, 0xd1537ae8u, 0xc1da349cu, 0x873c60cau, 0x95005b85u, 0x9b5c080eu,
    0xbc8abbd9u, 0xe1eab1d2u, 0x6dac9070u, 0x4ea9ebf1u, 0xe0cf30d4u, 0x1ef5bd7bu, 0xd161043eu, 0x5d2fa2e2u,
    0xff5d3caeu, 0x86ed9f87u, 0x2aa1daa1u, 0xbd731a34u, 0x9e8f4b22u, 0xb1c2c67au, 0xc21758c9u, 0xa182215du,
    0xccb01948u, 0x8d168df7u, 0x04238cfeu, 0x368c3dbcu, 0x0aeadca5u, 0xbad21c24u, 0x0a71fee5u, 0x9fc5d872u,
    0x54c152c6u, 0xfc329483u, 0x6783384au, 0xeddb3e1cu, 0x65f90e30u, 0x884ad098u, 0xce81675au, 0x4b372f7du,
    0x68bf9a39u, 0x43445f1eu, 0x40f8d8cbu, 0x90d5acb6u, 0x4cd07282u, 0x349eeb06u, 0x0c9d5332u, 0x520b24efu,
    0x80020447u, 0x67976491u, 0x2f931ca3u, 0xfe9b0535u, 0xfcd30220u, 0x61a9e6ccu, 0xa487d8d7u, 0x3f7c5dd1u,
    0x7d0127c5u, 0x48f51d15u, 0x60dea871u, 0xc9a91cb7u, 0x58b53bb3u, 0x9d5e0b2du, 0x624a78b4u, 0x30dbee1bu,
    0x9bdf22e7u, 0x1df5c299u, 0x2d5643a7u, 0xf4dd35ffu, 0x03ca8fd6u, 0x53b47ed8u, 0x6f2c19aau, 0xfeb0c1f4u,
    0x49e54438u, 0x2f2577e6u, 0xbf876969u, 0x72440ea9u, 0xfa0bafb8u, 0x74f5b3a0u, 0x7dd357cdu, 0x89ce1358u,
    0x6ef2cddau, 0x1e7767f3u, 0xa6be9fdbu, 0x4f5f88f8u, 0xba994a3au, 0x08ca6b65u, 0xe0893818u, 0x9e00a16au,
    0xf42bfc8fu, 0x9972eedcu, 0x749c8b51u, 0x32c05f5eu, 0xd706805fu, 0x6bfbb7cfu, 0xd9210a10u, 0x31a1db97u,
    0x923a9559u, 0x37a7a1f6u, 0x059f8861u, 0xca493e62u, 0x65157e81u, 0x8f6467ddu, 0xab85ff9fu, 0x9331aff2u,
    0x8616b9f5u, 0xedbd5695u, 0xee7e29b1u, 0x313ac44fu, 0xb903112fu, 0x432ef649u, 0xdc0a36c0u, 0x61cf2bbau,
    0x81474925u, 0xa8b6c7adu, 0xee5931deu, 0xb2f8158du, 0x59fb7409u, 0x2e3dfaedu, 0x9af25a3fu, 0xe1fed4d5u,
};

static const uint16_t k_quic_besttrig_evol3[11] = {
    110u, 550u, 900u, 800u, 550u, 400u, 350u, 250u, 140u, 160u, 140u,
};

static const uint8_t k_quic_j[RS_QUIC_MEL_STATES] = {
    0u, 0u, 0u, 0u, 1u, 1u, 1u, 1u, 2u, 2u, 2u, 2u, 3u, 3u, 3u, 3u,
    4u, 4u, 5u, 5u, 6u, 6u, 7u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u,
};

typedef struct {
    const uint8_t *src;
    size_t         len;
    size_t         pos;
    size_t         total_bits;
    size_t         bits_consumed;
    uint64_t       reg;
    int            avail;
} rs_quic_bs_t;

static uint32_t rs_quic_next_word(rs_quic_bs_t *bs) {
    if (bs->pos + 4u <= bs->len) {
        uint32_t w = rs_get_u32_le(bs->src + bs->pos);
        bs->pos += 4u;
        return w;
    }
    uint32_t w = 0u;
    for (size_t i = 0u; i < 4u && bs->pos < bs->len; ++i) {
        w |= (uint32_t)bs->src[bs->pos++] << (i * 8u);
    }
    return w;
}

static void rs_quic_bs_init(rs_quic_bs_t *bs, const uint8_t *src, size_t len) {
    bs->src = src;
    bs->len = len;
    bs->pos = 0u;
    bs->total_bits = len * 8u;
    bs->bits_consumed = 0u;
    uint32_t w0 = rs_quic_next_word(bs);
    uint32_t w1 = rs_quic_next_word(bs);
    bs->reg = ((uint64_t)w0 << 32) | (uint64_t)w1;
    bs->avail = 32;
}

static inline uint32_t rs_quic_peek32(const rs_quic_bs_t *bs) {
    return (uint32_t)(bs->reg >> 32);
}

static inline void rs_quic_eat(rs_quic_bs_t *bs, uint32_t n) {
    if (n == 0u || n >= 32u) return;
    bs->bits_consumed += n;
    bs->reg <<= n;
    bs->avail -= (int)n;
    if (bs->avail <= 0) {
        uint32_t nw = rs_quic_next_word(bs);
        bs->reg |= (uint64_t)nw << (unsigned)(-bs->avail);
        bs->avail += 32;
    }
}

static uint32_t rs_clz32(uint32_t v) {
    if (v == 0u) return 32u;
    return (uint32_t)__builtin_clz(v);
}

static uint32_t rs_quic_ceil_log2(uint32_t val) {
    if (val <= 1u) return 0u;
    uint32_t result = 1u;
    val -= 1u;
    while ((val >>= 1) != 0u) {
        ++result;
    }
    return result;
}

typedef struct {
    uint32_t bpc;
    uint32_t levels;
    uint32_t bpc_mask;
    uint32_t n_gr[RS_QUIC_MAX_CODES];
    uint32_t not_gr_cwlen[RS_QUIC_MAX_CODES];
    uint32_t not_gr_suffixlen[RS_QUIC_MAX_CODES];
    uint32_t not_gr_prefixmask[RS_QUIC_MAX_CODES];
    uint32_t xlat_l2u[256];
    uint8_t  bucket_map[256];
} rs_quic_family_t;

static void rs_quic_family_init(rs_quic_family_t *fam, uint32_t bpc) {
    memset(fam, 0, sizeof(*fam));
    fam->bpc = bpc;
    fam->levels = 1u << bpc;
    fam->bpc_mask = fam->levels - 1u;

    for (uint32_t l = 0u; l < bpc; ++l) {
        uint32_t alt_prefix = RS_QUIC_MAX_CLEN - bpc;
        uint32_t max_alt = (1u << (bpc - l)) - 1u;
        if (alt_prefix > max_alt) {
            alt_prefix = max_alt;
        }
        fam->n_gr[l] = alt_prefix << l;
        uint32_t alt_codewords = fam->levels - fam->n_gr[l];
        fam->not_gr_suffixlen[l] = rs_quic_ceil_log2(alt_codewords);
        fam->not_gr_cwlen[l] = alt_prefix + fam->not_gr_suffixlen[l];
        fam->not_gr_prefixmask[l] = (alt_prefix == 0u) ? 0xffffffffu : (0xffffffffu >> alt_prefix);
    }

    for (uint32_t s = 0u; s <= fam->bpc_mask; ++s) {
        fam->xlat_l2u[s] = ((s & 1u) != 0u) ? (fam->bpc_mask - (s >> 1)) : (s >> 1);
    }

    /* DEFevol = 3 bucket sizes: 1, 2, 4, 8, 16, 32, 64, ... */
    uint32_t bnumber = 0u;
    uint32_t bsize = 1u;
    uint32_t repcntr = 2u; /* rep_first + 1 */
    uint32_t bend = 0u;
    do {
        uint32_t bstart = (bnumber > 0u) ? (bend + 1u) : 0u;
        if (--repcntr == 0u) {
            repcntr = 1u; /* rep_next */
            bsize *= 2u;  /* mul_size */
        }
        bend = bstart + bsize - 1u;
        if (bend + bsize >= fam->levels) {
            bend = fam->levels - 1u;
        }
        for (uint32_t i = bstart; i <= bend; ++i) {
            fam->bucket_map[i] = (uint8_t)bnumber;
        }
        ++bnumber;
    } while (bend < fam->levels - 1u && bnumber < RS_QUIC_NUM_BKTS);
}

static bool rs_quic_golomb_decode(
    const rs_quic_family_t *fam,
    uint32_t l,
    uint32_t bits,
    uint32_t *out_cwlen,
    uint8_t *out_sym) {
    if (l >= fam->bpc) return false;

    uint32_t cwlen = 0u;
    uint32_t sym = 0u;
    if (bits > fam->not_gr_prefixmask[l]) {
        uint32_t q = rs_clz32(bits);
        cwlen = q + 1u + l;
        if (cwlen == 0u || cwlen >= 32u) return false;
        uint32_t suffix = (l == 0u) ? 0u : ((bits >> (32u - cwlen)) & ((1u << l) - 1u));
        sym = (q << l) | suffix;
    } else {
        cwlen = fam->not_gr_cwlen[l];
        uint32_t sbits = fam->not_gr_suffixlen[l];
        if (cwlen == 0u || cwlen >= 32u) return false;
        uint32_t suffix = (sbits == 0u) ? 0u : ((bits >> (32u - cwlen)) & ((1u << sbits) - 1u));
        sym = fam->n_gr[l] + suffix;
    }

    if (sym >= fam->levels) return false;
    *out_cwlen = cwlen;
    *out_sym = (uint8_t)sym;
    return true;
}

static inline uint32_t rs_quic_golomb_code_len(
    const rs_quic_family_t *fam,
    uint8_t sym,
    uint32_t l) {
    if ((uint32_t)sym < fam->n_gr[l]) {
        return ((uint32_t)sym >> l) + l + 1u;
    }
    return fam->not_gr_cwlen[l];
}

typedef struct {
    uint32_t pcounters[RS_QUIC_MAX_CODES];
    uint32_t bestcode;
} rs_quic_bucket_t;

typedef struct {
    uint32_t waitcnt;
    uint32_t tabrand_seed;
    uint32_t wm_trigger;
    uint32_t wmidx;
    uint32_t wmileft;
    uint32_t melcstate;
    uint32_t melclen;
    uint32_t melcorder;
} rs_quic_state_t;

typedef struct {
    rs_quic_bucket_t buckets[RS_QUIC_NUM_BKTS];
    rs_quic_state_t  state;
    uint8_t         *corr; /* points to +1 past start so corr[-1] is valid */
} rs_quic_chan_t;

static void rs_quic_state_set_trigger(rs_quic_state_t *st) {
    uint32_t wm = st->wmidx;
    if (wm > 10u) wm = 10u;
    st->wm_trigger = k_quic_besttrig_evol3[wm];
}

static void rs_quic_state_init(rs_quic_state_t *st) {
    st->waitcnt = 0u;
    st->tabrand_seed = 0xffu;
    st->wmidx = 0u;
    st->wmileft = RS_QUIC_WMINEXT;
    rs_quic_state_set_trigger(st);
    st->melcstate = 0u;
    st->melclen = k_quic_j[0];
    st->melcorder = 1u << st->melclen;
}

static inline uint32_t rs_quic_tabrand(rs_quic_state_t *st) {
    return k_quic_tabrand[(++st->tabrand_seed) & 0xffu];
}

static void rs_quic_chan_init(rs_quic_chan_t *ch, uint32_t bpc, uint8_t *corr_base) {
    memset(ch->buckets, 0, sizeof(ch->buckets));
    for (uint32_t b = 0u; b < RS_QUIC_NUM_BKTS; ++b) {
        ch->buckets[b].bestcode = bpc - 1u;
    }
    rs_quic_state_init(&ch->state);
    ch->corr = corr_base + 1u;
}

static inline rs_quic_bucket_t *rs_quic_find_bucket(
    const rs_quic_family_t *fam,
    rs_quic_chan_t *ch,
    uint8_t corr_val) {
    return &ch->buckets[fam->bucket_map[corr_val & fam->bpc_mask]];
}

static void rs_quic_update_model(
    const rs_quic_family_t *fam,
    const rs_quic_state_t *st,
    rs_quic_bucket_t *bkt,
    uint8_t sym) {
    uint32_t bpc = fam->bpc;
    uint32_t bestcode = bpc - 1u;
    bkt->pcounters[bestcode] += rs_quic_golomb_code_len(fam, sym, bestcode);
    uint32_t bestcodelen = bkt->pcounters[bestcode];

    for (uint32_t l = bpc - 1u; l > 0u;) {
        --l;
        bkt->pcounters[l] += rs_quic_golomb_code_len(fam, sym, l);
        if (bkt->pcounters[l] < bestcodelen) {
            bestcode = l;
            bestcodelen = bkt->pcounters[l];
        }
    }
    bkt->bestcode = bestcode;

    if (bestcodelen > st->wm_trigger) {
        for (uint32_t l = 0u; l < bpc; ++l) {
            bkt->pcounters[l] >>= 1;
        }
    }
}

static bool rs_quic_decode_run(
    rs_quic_bs_t *bs,
    rs_quic_state_t *st,
    uint32_t max_run,
    uint32_t *out_run) {
    uint32_t runlen = 0u;

    for (;;) {
        uint32_t ones = rs_clz32(~rs_quic_peek32(bs));
        if (ones > 8u) ones = 8u;

        for (uint32_t hit = 0u; hit < ones; ++hit) {
            if (st->melcorder > max_run - runlen) {
                return false;
            }
            runlen += st->melcorder;
            if (st->melcstate < RS_QUIC_MEL_STATES - 1u) {
                st->melclen = k_quic_j[++st->melcstate];
                st->melcorder = 1u << st->melclen;
            }
        }
        if (ones != 8u) {
            rs_quic_eat(bs, ones + 1u);
            if (bs->bits_consumed > bs->total_bits) return false;
            break;
        }
        rs_quic_eat(bs, 8u);
        if (bs->bits_consumed > bs->total_bits) return false;
    }

    if (st->melclen > 0u) {
        uint32_t rem = rs_quic_peek32(bs) >> (32u - st->melclen);
        rs_quic_eat(bs, st->melclen);
        if (bs->bits_consumed > bs->total_bits || rem > max_run - runlen) {
            return false;
        }
        runlen += rem;
    }

    if (st->melcstate > 0u) {
        st->melclen = k_quic_j[--st->melcstate];
        st->melcorder = 1u << st->melclen;
    }

    *out_run = runlen;
    return true;
}

static inline uint32_t rs_quic_read_sample(
    const uint8_t *px,
    uint32_t off,
    uint32_t bpc) {
    uint8_t v = px[off];
    return (bpc == 5u) ? ((uint32_t)v >> 3) : (uint32_t)v;
}

static inline void rs_quic_write_sample(
    uint8_t *px,
    uint32_t off,
    uint32_t val,
    uint32_t bpc) {
    if (bpc == 5u) {
        uint32_t s = val & 0x1fu;
        px[off] = (uint8_t)((s << 3) | (s >> 2));
    } else {
        px[off] = (uint8_t)val;
    }
}

static inline bool rs_quic_same_rgb(const uint8_t *a, const uint8_t *b) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

static bool rs_quic_decode_symbol_step(
    rs_quic_bs_t *bs,
    const rs_quic_family_t *fam,
    rs_quic_chan_t *ch,
    uint8_t prev_corr,
    uint8_t *out_sym) {
    rs_quic_bucket_t *bkt = rs_quic_find_bucket(fam, ch, prev_corr);
    uint32_t cwlen = 0u;
    uint8_t sym = 0u;
    if (!rs_quic_golomb_decode(fam, bkt->bestcode, rs_quic_peek32(bs), &cwlen, &sym)) {
        return false;
    }
    rs_quic_eat(bs, cwlen);
    if (bs->bits_consumed > bs->total_bits) {
        return false;
    }
    *out_sym = sym;
    return true;
}

static proven_err_t rs_quic_uncompress_row0_seg(
    rs_quic_bs_t *bs,
    const rs_quic_family_t *fam,
    rs_quic_state_t *st,
    rs_quic_chan_t *chans,
    uint32_t c_start,
    uint32_t c_count,
    const uint32_t ch_off[4],
    bool set_alpha_ff,
    uint32_t i,
    uint32_t end,
    uint8_t *cur_row) {
    uint32_t waitmask = (1u << st->wmidx) - 1u;
    int stopidx = 0;

    if (i == 0u) {
        uint8_t *px = cur_row;
        for (uint32_t k = 0u; k < c_count; ++k) {
            rs_quic_chan_t *ch = &chans[c_start + k];
            uint8_t sym = 0u;
            if (!rs_quic_decode_symbol_step(bs, fam, ch, ch->corr[-1], &sym)) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            ch->corr[0] = sym;
            rs_quic_write_sample(px, ch_off[c_start + k], fam->xlat_l2u[sym], fam->bpc);
        }
        if (set_alpha_ff) px[3] = 0xffu;

        if (st->waitcnt > 0u) {
            --st->waitcnt;
        } else {
            st->waitcnt = rs_quic_tabrand(st) & waitmask;
            for (uint32_t k = 0u; k < c_count; ++k) {
                rs_quic_chan_t *ch = &chans[c_start + k];
                rs_quic_update_model(fam, st, rs_quic_find_bucket(fam, ch, ch->corr[-1]), ch->corr[0]);
            }
        }
        stopidx = (int)(++i) + (int)st->waitcnt;
    } else {
        stopidx = (int)i + (int)st->waitcnt;
    }

    while (stopidx < (int)end) {
        for (; (int)i <= stopidx; ++i) {
            uint8_t *px = cur_row + (size_t)i * 4u;
            const uint8_t *left = px - 4u;
            for (uint32_t k = 0u; k < c_count; ++k) {
                rs_quic_chan_t *ch = &chans[c_start + k];
                uint8_t sym = 0u;
                if (!rs_quic_decode_symbol_step(bs, fam, ch, ch->corr[i - 1u], &sym)) {
                    return PROVEN_ERR_INVALID_FORMAT;
                }
                ch->corr[i] = sym;
                uint32_t off = ch_off[c_start + k];
                uint32_t pred = rs_quic_read_sample(left, off, fam->bpc);
                rs_quic_write_sample(px, off, (fam->xlat_l2u[sym] + pred) & fam->bpc_mask, fam->bpc);
            }
            if (set_alpha_ff) px[3] = 0xffu;
        }
        for (uint32_t k = 0u; k < c_count; ++k) {
            rs_quic_chan_t *ch = &chans[c_start + k];
            rs_quic_update_model(
                fam, st,
                rs_quic_find_bucket(fam, ch, ch->corr[(uint32_t)stopidx - 1u]),
                ch->corr[stopidx]);
        }
        stopidx = (int)i + (int)(rs_quic_tabrand(st) & waitmask);
    }

    for (; i < end; ++i) {
        uint8_t *px = cur_row + (size_t)i * 4u;
        const uint8_t *left = px - 4u;
        for (uint32_t k = 0u; k < c_count; ++k) {
            rs_quic_chan_t *ch = &chans[c_start + k];
            uint8_t sym = 0u;
            if (!rs_quic_decode_symbol_step(bs, fam, ch, ch->corr[i - 1u], &sym)) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            ch->corr[i] = sym;
            uint32_t off = ch_off[c_start + k];
            uint32_t pred = rs_quic_read_sample(left, off, fam->bpc);
            rs_quic_write_sample(px, off, (fam->xlat_l2u[sym] + pred) & fam->bpc_mask, fam->bpc);
        }
        if (set_alpha_ff) px[3] = 0xffu;
    }

    st->waitcnt = (uint32_t)(stopidx - (int)end);
    return PROVEN_OK;
}

static proven_err_t rs_quic_uncompress_row_seg(
    rs_quic_bs_t *bs,
    const rs_quic_family_t *fam,
    rs_quic_state_t *st,
    rs_quic_chan_t *chans,
    uint32_t c_start,
    uint32_t c_count,
    const uint32_t ch_off[4],
    bool is_rgb_plane,
    bool set_alpha_ff,
    const uint8_t *prev_row,
    uint8_t *cur_row,
    uint32_t i,
    uint32_t end) {
    uint32_t waitmask = (1u << st->wmidx) - 1u;
    uint32_t run_index = 0u;
    int stopidx = 0;

    if (i == 0u) {
        uint8_t *px = cur_row;
        for (uint32_t k = 0u; k < c_count; ++k) {
            rs_quic_chan_t *ch = &chans[c_start + k];
            uint8_t sym = 0u;
            if (!rs_quic_decode_symbol_step(bs, fam, ch, ch->corr[-1], &sym)) {
                return PROVEN_ERR_INVALID_FORMAT;
            }
            ch->corr[0] = sym;
            uint32_t off = ch_off[c_start + k];
            uint32_t pred = rs_quic_read_sample(prev_row, off, fam->bpc);
            rs_quic_write_sample(px, off, (fam->xlat_l2u[sym] + pred) & fam->bpc_mask, fam->bpc);
        }
        if (set_alpha_ff) px[3] = 0xffu;

        if (st->waitcnt > 0u) {
            --st->waitcnt;
        } else {
            st->waitcnt = rs_quic_tabrand(st) & waitmask;
            for (uint32_t k = 0u; k < c_count; ++k) {
                rs_quic_chan_t *ch = &chans[c_start + k];
                rs_quic_update_model(fam, st, rs_quic_find_bucket(fam, ch, ch->corr[-1]), ch->corr[0]);
            }
        }
        stopidx = (int)(++i) + (int)st->waitcnt;
    } else {
        stopidx = (int)i + (int)st->waitcnt;
    }

    for (;;) {
        bool triggered_rle = false;

        while (stopidx < (int)end) {
            for (; (int)i <= stopidx; ++i) {
                if (i > 2u && run_index != i) {
                    bool prev_eq = is_rgb_plane
                        ? rs_quic_same_rgb(prev_row + (size_t)(i - 1u) * 4u, prev_row + (size_t)i * 4u)
                        : (prev_row[(size_t)(i - 1u) * 4u + ch_off[c_start]] ==
                           prev_row[(size_t)i * 4u + ch_off[c_start]]);
                    bool cur_eq = is_rgb_plane
                        ? rs_quic_same_rgb(cur_row + (size_t)(i - 1u) * 4u, cur_row + (size_t)(i - 2u) * 4u)
                        : (cur_row[(size_t)(i - 1u) * 4u + ch_off[c_start]] ==
                           cur_row[(size_t)(i - 2u) * 4u + ch_off[c_start]]);
                    if (prev_eq && cur_eq) {
                        triggered_rle = true;
                        break;
                    }
                }

                uint8_t *px = cur_row + (size_t)i * 4u;
                const uint8_t *left = px - 4u;
                const uint8_t *up = prev_row + (size_t)i * 4u;
                for (uint32_t k = 0u; k < c_count; ++k) {
                    rs_quic_chan_t *ch = &chans[c_start + k];
                    uint8_t sym = 0u;
                    if (!rs_quic_decode_symbol_step(bs, fam, ch, ch->corr[i - 1u], &sym)) {
                        return PROVEN_ERR_INVALID_FORMAT;
                    }
                    ch->corr[i] = sym;
                    uint32_t off = ch_off[c_start + k];
                    uint32_t a = rs_quic_read_sample(left, off, fam->bpc);
                    uint32_t b = rs_quic_read_sample(up, off, fam->bpc);
                    uint32_t pred = (a + b) >> 1;
                    rs_quic_write_sample(px, off, (fam->xlat_l2u[sym] + pred) & fam->bpc_mask, fam->bpc);
                }
                if (set_alpha_ff) px[3] = 0xffu;
            }
            if (triggered_rle) break;

            for (uint32_t k = 0u; k < c_count; ++k) {
                rs_quic_chan_t *ch = &chans[c_start + k];
                rs_quic_update_model(
                    fam, st,
                    rs_quic_find_bucket(fam, ch, ch->corr[(uint32_t)stopidx - 1u]),
                    ch->corr[stopidx]);
            }
            stopidx = (int)i + (int)(rs_quic_tabrand(st) & waitmask);
        }

        if (!triggered_rle) {
            for (; i < end; ++i) {
                if (i > 2u && run_index != i) {
                    bool prev_eq = is_rgb_plane
                        ? rs_quic_same_rgb(prev_row + (size_t)(i - 1u) * 4u, prev_row + (size_t)i * 4u)
                        : (prev_row[(size_t)(i - 1u) * 4u + ch_off[c_start]] ==
                           prev_row[(size_t)i * 4u + ch_off[c_start]]);
                    bool cur_eq = is_rgb_plane
                        ? rs_quic_same_rgb(cur_row + (size_t)(i - 1u) * 4u, cur_row + (size_t)(i - 2u) * 4u)
                        : (cur_row[(size_t)(i - 1u) * 4u + ch_off[c_start]] ==
                           cur_row[(size_t)(i - 2u) * 4u + ch_off[c_start]]);
                    if (prev_eq && cur_eq) {
                        triggered_rle = true;
                        break;
                    }
                }

                uint8_t *px = cur_row + (size_t)i * 4u;
                const uint8_t *left = px - 4u;
                const uint8_t *up = prev_row + (size_t)i * 4u;
                for (uint32_t k = 0u; k < c_count; ++k) {
                    rs_quic_chan_t *ch = &chans[c_start + k];
                    uint8_t sym = 0u;
                    if (!rs_quic_decode_symbol_step(bs, fam, ch, ch->corr[i - 1u], &sym)) {
                        return PROVEN_ERR_INVALID_FORMAT;
                    }
                    ch->corr[i] = sym;
                    uint32_t off = ch_off[c_start + k];
                    uint32_t a = rs_quic_read_sample(left, off, fam->bpc);
                    uint32_t b = rs_quic_read_sample(up, off, fam->bpc);
                    uint32_t pred = (a + b) >> 1;
                    rs_quic_write_sample(px, off, (fam->xlat_l2u[sym] + pred) & fam->bpc_mask, fam->bpc);
                }
                if (set_alpha_ff) px[3] = 0xffu;
            }
        }

        if (!triggered_rle) {
            st->waitcnt = (uint32_t)(stopidx - (int)end);
            return PROVEN_OK;
        }

        st->waitcnt = (uint32_t)(stopidx - (int)i);
        run_index = i;
        uint32_t run_len = 0u;
        if (!rs_quic_decode_run(bs, st, end - i, &run_len)) {
            return PROVEN_ERR_INVALID_FORMAT;
        }
        uint32_t run_end = i + run_len;
        for (; i < run_end; ++i) {
            uint8_t *dst = cur_row + (size_t)i * 4u;
            const uint8_t *src = dst - 4u;
            if (is_rgb_plane) {
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
                if (set_alpha_ff) dst[3] = 0xffu;
            } else {
                uint32_t off = ch_off[c_start];
                dst[off] = src[off];
            }
        }
        if (i == end) {
            return PROVEN_OK;
        }
        stopidx = (int)i + (int)st->waitcnt;
    }
}

static proven_err_t rs_quic_uncompress_row0(
    rs_quic_bs_t *bs,
    const rs_quic_family_t *fam,
    rs_quic_state_t *st,
    rs_quic_chan_t *chans,
    uint32_t c_start,
    uint32_t c_count,
    const uint32_t ch_off[4],
    bool set_alpha_ff,
    uint32_t width,
    uint8_t *cur_row) {
    uint32_t pos = 0u;
    uint32_t rem = width;

    while (st->wmidx < RS_QUIC_WMIMAX && st->wmileft <= rem) {
        if (st->wmileft > 0u) {
            proven_err_t err = rs_quic_uncompress_row0_seg(
                bs, fam, st, chans, c_start, c_count, ch_off, set_alpha_ff,
                pos, pos + st->wmileft, cur_row);
            if (!proven_is_ok(err)) return err;
            pos += st->wmileft;
            rem -= st->wmileft;
        }
        ++st->wmidx;
        rs_quic_state_set_trigger(st);
        st->wmileft = RS_QUIC_WMINEXT;
    }

    if (rem > 0u) {
        proven_err_t err = rs_quic_uncompress_row0_seg(
            bs, fam, st, chans, c_start, c_count, ch_off, set_alpha_ff,
            pos, pos + rem, cur_row);
        if (!proven_is_ok(err)) return err;
        if (st->wmidx < RS_QUIC_WMIMAX) {
            st->wmileft -= rem;
        }
    }
    return PROVEN_OK;
}

static proven_err_t rs_quic_uncompress_row(
    rs_quic_bs_t *bs,
    const rs_quic_family_t *fam,
    rs_quic_state_t *st,
    rs_quic_chan_t *chans,
    uint32_t c_start,
    uint32_t c_count,
    const uint32_t ch_off[4],
    bool is_rgb_plane,
    bool set_alpha_ff,
    uint32_t width,
    const uint8_t *prev_row,
    uint8_t *cur_row) {
    uint32_t pos = 0u;
    uint32_t rem = width;

    while (st->wmidx < RS_QUIC_WMIMAX && st->wmileft <= rem) {
        if (st->wmileft > 0u) {
            proven_err_t err = rs_quic_uncompress_row_seg(
                bs, fam, st, chans, c_start, c_count, ch_off,
                is_rgb_plane, set_alpha_ff, prev_row, cur_row,
                pos, pos + st->wmileft);
            if (!proven_is_ok(err)) return err;
            pos += st->wmileft;
            rem -= st->wmileft;
        }
        ++st->wmidx;
        rs_quic_state_set_trigger(st);
        st->wmileft = RS_QUIC_WMINEXT;
    }

    if (rem > 0u) {
        proven_err_t err = rs_quic_uncompress_row_seg(
            bs, fam, st, chans, c_start, c_count, ch_off,
            is_rgb_plane, set_alpha_ff, prev_row, cur_row,
            pos, pos + rem);
        if (!proven_is_ok(err)) return err;
        if (st->wmidx < RS_QUIC_WMIMAX) {
            st->wmileft -= rem;
        }
    }
    return PROVEN_OK;
}

proven_err_t rs_decode_quic_ex(
    proven_allocator_t alloc,
    proven_mem_view_t quic_blob,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size,
    bool *out_has_alpha) {
    if (out_has_alpha != nullptr) *out_has_alpha = false;
    if (quic_blob.ptr == nullptr || out_bgra == nullptr || expected_w == 0u || expected_h == 0u) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (expected_w > RS_QUIC_MAX_DIM || expected_h > RS_QUIC_MAX_DIM ||
        expected_w > (uint32_t)(INT32_MAX / 4)) {
        return PROVEN_ERR_OVERFLOW;
    }
    rs_surface_spec_t spec = {
        .width = expected_w,
        .height = expected_h,
        .stride = (int32_t)(expected_w * 4u),
        .bytes_per_pixel = 4u,
    };
    size_t needed_out = 0u;
    proven_err_t err = rs_surface_validate(&spec, out_size, &needed_out);
    if (!proven_is_ok(err)) return err;

    if (quic_blob.size < 24u) {
        return PROVEN_ERR_INVALID_FORMAT;
    }
    uint32_t magic = rs_get_u32_le(quic_blob.ptr + 0u);
    uint32_t version = rs_get_u32_le(quic_blob.ptr + 4u);
    uint32_t qtype = rs_get_u32_le(quic_blob.ptr + 8u);
    uint32_t width = rs_get_u32_le(quic_blob.ptr + 12u);
    uint32_t height = rs_get_u32_le(quic_blob.ptr + 16u);

    if (magic != RS_QUIC_MAGIC_LE || version != RS_QUIC_VERSION_0 ||
        width != expected_w || height != expected_h) {
        return PROVEN_ERR_INVALID_FORMAT;
    }

    uint32_t n_channels = 0u;
    uint32_t bpc = 8u;
    switch (qtype) {
    case RS_QUIC_TYPE_GRAY:  n_channels = 1u; bpc = 8u; break;
    case RS_QUIC_TYPE_RGB16: n_channels = 3u; bpc = 5u; break;
    case RS_QUIC_TYPE_RGB24:
    case RS_QUIC_TYPE_RGB32: n_channels = 3u; bpc = 8u; break;
    case RS_QUIC_TYPE_RGBA:  n_channels = 4u; bpc = 8u; break;
    default: return PROVEN_ERR_UNSUPPORTED;
    }

    if (!proven_alloc_is_valid(alloc)) {
        return PROVEN_ERR_INVALID_ARG;
    }

    size_t corr_stride = (size_t)width + 1u;
    size_t corr_total = 0u;
    if (PROVEN_CKD_MUL(&corr_total, corr_stride, (size_t)n_channels) ||
        corr_total > RS_QUIC_CORR_CAP) {
        return PROVEN_ERR_OVERFLOW;
    }
    proven_result_mem_mut_t corr_mem = alloc.alloc_fn(alloc.ctx, corr_total, 8u);
    if (!proven_is_ok(corr_mem.err)) {
        return corr_mem.err;
    }
    uint8_t *corr_buf = corr_mem.value.ptr;
    memset(corr_buf, 0, corr_total);

    rs_quic_family_t fam;
    rs_quic_family_init(&fam, bpc);

    rs_quic_chan_t chans[4];
    for (uint32_t c = 0u; c < n_channels; ++c) {
        rs_quic_chan_init(&chans[c], bpc, corr_buf + (size_t)c * corr_stride);
    }
    rs_quic_state_t rgb_state;
    rs_quic_state_init(&rgb_state);

    rs_quic_bs_t bs;
    rs_quic_bs_init(&bs, quic_blob.ptr + 20u, quic_blob.size - 20u);

    const uint32_t ch_off[4] = {
        (qtype == RS_QUIC_TYPE_GRAY) ? 0u : 2u,
        1u,
        0u,
        3u,
    };
    size_t row_stride = (size_t)width * 4u;

    if (qtype == RS_QUIC_TYPE_GRAY) {
        chans[0].corr[-1] = 0u;
        err = rs_quic_uncompress_row0(
            &bs, &fam, &chans[0].state, chans, 0u, 1u, ch_off, true, width, out_bgra);
        for (uint32_t y = 1u; proven_is_ok(err) && y < height; ++y) {
            const uint8_t *prev = out_bgra + (size_t)(y - 1u) * row_stride;
            uint8_t *cur = out_bgra + (size_t)y * row_stride;
            chans[0].corr[-1] = chans[0].corr[0];
            err = rs_quic_uncompress_row(
                &bs, &fam, &chans[0].state, chans, 0u, 1u, ch_off, false, true, width, prev, cur);
        }
        if (proven_is_ok(err)) {
            size_t total_px = (size_t)width * (size_t)height;
            for (size_t i = 0u; i < total_px; ++i) {
                uint8_t g = out_bgra[i * 4u + 0u];
                out_bgra[i * 4u + 1u] = g;
                out_bgra[i * 4u + 2u] = g;
                out_bgra[i * 4u + 3u] = 0xffu;
            }
        }
    } else if (qtype == RS_QUIC_TYPE_RGBA) {
        chans[0].corr[-1] = 0u;
        chans[1].corr[-1] = 0u;
        chans[2].corr[-1] = 0u;
        err = rs_quic_uncompress_row0(
            &bs, &fam, &rgb_state, chans, 0u, 3u, ch_off, false, width, out_bgra);
        if (proven_is_ok(err)) {
            chans[3].corr[-1] = 0u;
            err = rs_quic_uncompress_row0(
                &bs, &fam, &chans[3].state, chans, 3u, 1u, ch_off, false, width, out_bgra);
        }
        for (uint32_t y = 1u; proven_is_ok(err) && y < height; ++y) {
            const uint8_t *prev = out_bgra + (size_t)(y - 1u) * row_stride;
            uint8_t *cur = out_bgra + (size_t)y * row_stride;
            chans[0].corr[-1] = chans[0].corr[0];
            chans[1].corr[-1] = chans[1].corr[0];
            chans[2].corr[-1] = chans[2].corr[0];
            err = rs_quic_uncompress_row(
                &bs, &fam, &rgb_state, chans, 0u, 3u, ch_off, true, false, width, prev, cur);
            if (!proven_is_ok(err)) break;
            chans[3].corr[-1] = chans[3].corr[0];
            err = rs_quic_uncompress_row(
                &bs, &fam, &chans[3].state, chans, 3u, 1u, ch_off, false, false, width, prev, cur);
        }
    } else {
        chans[0].corr[-1] = 0u;
        chans[1].corr[-1] = 0u;
        chans[2].corr[-1] = 0u;
        err = rs_quic_uncompress_row0(
            &bs, &fam, &rgb_state, chans, 0u, 3u, ch_off, true, width, out_bgra);
        for (uint32_t y = 1u; proven_is_ok(err) && y < height; ++y) {
            const uint8_t *prev = out_bgra + (size_t)(y - 1u) * row_stride;
            uint8_t *cur = out_bgra + (size_t)y * row_stride;
            chans[0].corr[-1] = chans[0].corr[0];
            chans[1].corr[-1] = chans[1].corr[0];
            chans[2].corr[-1] = chans[2].corr[0];
            err = rs_quic_uncompress_row(
                &bs, &fam, &rgb_state, chans, 0u, 3u, ch_off, true, true, width, prev, cur);
        }
    }

    alloc.free_fn(alloc.ctx, corr_buf);
    if (!proven_is_ok(err)) return err;
    if (bs.bits_consumed > bs.total_bits) return PROVEN_ERR_INVALID_FORMAT;
    if (out_has_alpha != nullptr) *out_has_alpha = (qtype == RS_QUIC_TYPE_RGBA);
    return PROVEN_OK;
}

proven_err_t rs_decode_quic(
    proven_allocator_t alloc,
    proven_mem_view_t quic_blob,
    uint32_t expected_w,
    uint32_t expected_h,
    uint8_t *out_bgra,
    size_t out_size) {
    return rs_decode_quic_ex(alloc, quic_blob, expected_w, expected_h, out_bgra, out_size, nullptr);
}
