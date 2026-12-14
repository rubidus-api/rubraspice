/* SPDX-License-Identifier: MIT */
#include "rs_display_internal.h"

#include <string.h>

void rs_cache_init_buckets(rs_pixmap_cache_t *c) {
    for (size_t i = 0u; i < RS_DISPLAY_CACHE_HASH_SIZE; ++i) {
        c->hash_buckets[i] = 0xFFFFu;
    }
    c->hash_tombstones = 0u;
}

static uint32_t rs_cache_hash(uint64_t id) {
    id ^= id >> 33;
    id *= 0xff51afd7ed558ccdULL;
    id ^= id >> 33;
    id *= 0xc4ceb9fe1a85ec53ULL;
    id ^= id >> 33;
    return (uint32_t)(id & (RS_DISPLAY_CACHE_HASH_SIZE - 1u));
}

static void rs_cache_rehash(rs_display_state_t *st) {
    rs_cache_init_buckets(&st->cache);
    for (uint16_t i = 0u; i < RS_DISPLAY_MAX_CACHE_ITEMS; ++i) {
        if (!st->cache.entries[i].used) continue;
        uint32_t h = rs_cache_hash(st->cache.entries[i].id);
        for (size_t step = 0u; step < RS_DISPLAY_CACHE_HASH_SIZE; ++step) {
            uint32_t pos = (h + (uint32_t)step) & (RS_DISPLAY_CACHE_HASH_SIZE - 1u);
            if (st->cache.hash_buckets[pos] == 0xFFFFu) {
                st->cache.hash_buckets[pos] = i;
                break;
            }
        }
    }
}

static void rs_cache_hash_insert(rs_display_state_t *st, uint16_t entry_idx) {
    if (st->cache.hash_tombstones > RS_DISPLAY_CACHE_HASH_SIZE / 4u) {
        rs_cache_rehash(st);
        return;
    }
    uint32_t h = rs_cache_hash(st->cache.entries[entry_idx].id);
    for (size_t step = 0u; step < RS_DISPLAY_CACHE_HASH_SIZE; ++step) {
        uint32_t pos = (h + (uint32_t)step) & (RS_DISPLAY_CACHE_HASH_SIZE - 1u);
        uint16_t b = st->cache.hash_buckets[pos];
        if (b == 0xFFFFu || b == 0xFFFEu) {
            if (b == 0xFFFEu && st->cache.hash_tombstones > 0u) {
                --st->cache.hash_tombstones;
            }
            st->cache.hash_buckets[pos] = entry_idx;
            return;
        }
    }
}

static int32_t rs_cache_find_slot(
    const rs_display_state_t *st,
    uint64_t id,
    uint32_t *out_bucket) {
    uint32_t h = rs_cache_hash(id);
    for (size_t step = 0u; step < RS_DISPLAY_CACHE_HASH_SIZE; ++step) {
        uint32_t pos = (h + (uint32_t)step) & (RS_DISPLAY_CACHE_HASH_SIZE - 1u);
        uint16_t b = st->cache.hash_buckets[pos];
        if (b == 0xFFFFu) {
            return -1;
        }
        if (b == 0xFFFEu || b >= RS_DISPLAY_MAX_CACHE_ITEMS) {
            continue;
        }
        if (st->cache.entries[b].used && st->cache.entries[b].id == id) {
            if (out_bucket != nullptr) *out_bucket = pos;
            return (int32_t)b;
        }
    }
    return -1;
}

static void rs_cache_free_slot(rs_display_state_t *st, size_t idx, uint32_t bucket) {
    if (!st->cache.entries[idx].used) return;
    if (bucket < RS_DISPLAY_CACHE_HASH_SIZE) {
        st->cache.hash_buckets[bucket] = 0xFFFEu;
        ++st->cache.hash_tombstones;
    }
    st->cache.total_bytes -= st->cache.entries[idx].size;
    if (st->cache.entries[idx].pixels != nullptr && proven_alloc_is_valid(st->alloc)) {
        st->alloc.free_fn(st->alloc.ctx, st->cache.entries[idx].pixels);
    }
    memset(&st->cache.entries[idx], 0, sizeof(st->cache.entries[idx]));
}

void rs_cache_clear(rs_display_state_t *st) {
    for (size_t i = 0; i < RS_DISPLAY_MAX_CACHE_ITEMS; ++i) {
        if (st->cache.entries[i].used && st->cache.entries[i].pixels != nullptr &&
            proven_alloc_is_valid(st->alloc)) {
            st->alloc.free_fn(st->alloc.ctx, st->cache.entries[i].pixels);
        }
    }
    size_t max_b = st->cache.max_bytes;
    memset(&st->cache, 0, sizeof(st->cache));
    st->cache.max_bytes = max_b;
    rs_cache_init_buckets(&st->cache);
}

void rs_cache_remove(rs_display_state_t *st, uint64_t id) {
    uint32_t bucket = RS_DISPLAY_CACHE_HASH_SIZE;
    int32_t idx = rs_cache_find_slot(st, id, &bucket);
    if (idx >= 0) {
        rs_cache_free_slot(st, (size_t)idx, bucket);
    }
}

rs_pixmap_entry_t *rs_cache_find_mut(rs_display_state_t *st, uint64_t id) {
    int32_t idx = rs_cache_find_slot(st, id, nullptr);
    return (idx >= 0) ? &st->cache.entries[idx] : nullptr;
}

void rs_cache_put(
    rs_display_state_t *st,
    uint64_t id,
    uint32_t w,
    uint32_t h,
    const uint8_t *bgra,
    size_t size) {
    if (size == 0 || size > st->cache.max_bytes || bgra == nullptr ||
        !proven_alloc_is_valid(st->alloc)) {
        return;
    }
    rs_cache_remove(st, id);

    while (st->cache.total_bytes + size > st->cache.max_bytes) {
        size_t oldest_idx = RS_DISPLAY_MAX_CACHE_ITEMS;
        uint64_t oldest_seq = UINT64_MAX;
        for (size_t i = 0; i < RS_DISPLAY_MAX_CACHE_ITEMS; ++i) {
            if (st->cache.entries[i].used && st->cache.entries[i].seq < oldest_seq) {
                oldest_seq = st->cache.entries[i].seq;
                oldest_idx = i;
            }
        }
        if (oldest_idx == RS_DISPLAY_MAX_CACHE_ITEMS) break;
        uint32_t bkt = RS_DISPLAY_CACHE_HASH_SIZE;
        (void)rs_cache_find_slot(st, st->cache.entries[oldest_idx].id, &bkt);
        rs_cache_free_slot(st, oldest_idx, bkt);
    }

    size_t slot = RS_DISPLAY_MAX_CACHE_ITEMS;
    uint64_t oldest_seq = UINT64_MAX;
    for (size_t i = 0; i < RS_DISPLAY_MAX_CACHE_ITEMS; ++i) {
        if (!st->cache.entries[i].used) {
            slot = i;
            break;
        }
        if (st->cache.entries[i].seq < oldest_seq) {
            oldest_seq = st->cache.entries[i].seq;
            slot = i;
        }
    }
    if (slot == RS_DISPLAY_MAX_CACHE_ITEMS) return;
    if (st->cache.entries[slot].used) {
        uint32_t bkt = RS_DISPLAY_CACHE_HASH_SIZE;
        (void)rs_cache_find_slot(st, st->cache.entries[slot].id, &bkt);
        rs_cache_free_slot(st, slot, bkt);
    }

    proven_result_mem_mut_t mem = st->alloc.alloc_fn(st->alloc.ctx, size, 16u);
    if (!proven_is_ok(mem.err)) return;
    memcpy(mem.value.ptr, bgra, size);
    st->cache.entries[slot].used = true;
    st->cache.entries[slot].id = id;
    st->cache.entries[slot].width = w;
    st->cache.entries[slot].height = h;
    st->cache.entries[slot].pixels = mem.value.ptr;
    st->cache.entries[slot].size = size;
    st->cache.entries[slot].seq = ++st->cache.next_seq;
    st->cache.total_bytes += size;
    rs_cache_hash_insert(st, (uint16_t)slot);
}
