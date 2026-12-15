/* SPDX-License-Identifier: MIT */
#include "rs_display_internal.h"

#include <string.h>

#define RS_CACHE_BUCKET_EMPTY UINT32_MAX
#define RS_CACHE_BUCKET_TOMB  (UINT32_MAX - 1u)

void rs_cache_init_buckets(rs_pixmap_cache_t *c) {
    if (c == nullptr || c->hash_buckets == nullptr) {
        if (c != nullptr) c->hash_tombstones = 0u;
        return;
    }
    for (size_t i = 0u; i < c->hash_size; ++i) {
        c->hash_buckets[i] = RS_CACHE_BUCKET_EMPTY;
    }
    c->hash_tombstones = 0u;
}

static uint32_t rs_cache_hash(uint64_t id, size_t hash_size) {
    id ^= id >> 33;
    id *= 0xff51afd7ed558ccdULL;
    id ^= id >> 33;
    id *= 0xc4ceb9fe1a85ec53ULL;
    id ^= id >> 33;
    return (uint32_t)(id & (uint64_t)(hash_size - 1u));
}

static void rs_cache_rehash(rs_display_state_t *st) {
    rs_cache_init_buckets(&st->cache);
    if (st->cache.entries == nullptr || st->cache.hash_buckets == nullptr || st->cache.hash_size == 0u) {
        return;
    }
    size_t mask = st->cache.hash_size - 1u;
    for (uint32_t i = 0u; i < (uint32_t)st->cache.entry_cap; ++i) {
        if (!st->cache.entries[i].used) continue;
        uint32_t h = rs_cache_hash(st->cache.entries[i].id, st->cache.hash_size);
        for (size_t step = 0u; step < st->cache.hash_size; ++step) {
            size_t pos = ((size_t)h + step) & mask;
            if (st->cache.hash_buckets[pos] == RS_CACHE_BUCKET_EMPTY) {
                st->cache.hash_buckets[pos] = i;
                break;
            }
        }
    }
}

static bool rs_cache_ensure_cap(rs_display_state_t *st, size_t min_cap) {
    if (st->cache.entries != nullptr && st->cache.hash_buckets != nullptr &&
        st->cache.entry_cap >= min_cap) {
        return true;
    }
    if (!proven_alloc_is_valid(st->alloc)) return false;

    size_t new_cap = (st->cache.entry_cap == 0u)
        ? RS_DISPLAY_INIT_CACHE_ITEMS
        : (st->cache.entry_cap * 2u);
    if (new_cap < min_cap) new_cap = min_cap;
    if (new_cap > RS_DISPLAY_MAX_CACHE_ITEMS) new_cap = RS_DISPLAY_MAX_CACHE_ITEMS;
    if (new_cap <= st->cache.entry_cap && st->cache.entries != nullptr) return false;

    size_t new_hash = new_cap * 2u;
    if (new_hash < RS_DISPLAY_CACHE_HASH_MIN) new_hash = RS_DISPLAY_CACHE_HASH_MIN;

    size_t ent_bytes = 0u;
    size_t bkt_bytes = 0u;
    if (PROVEN_CKD_MUL(&ent_bytes, new_cap, sizeof(rs_pixmap_entry_t)) ||
        PROVEN_CKD_MUL(&bkt_bytes, new_hash, sizeof(uint32_t))) {
        return false;
    }
    proven_result_mem_mut_t em = st->alloc.alloc_fn(st->alloc.ctx, ent_bytes, 16u);
    if (!proven_is_ok(em.err)) return false;
    proven_result_mem_mut_t bm = st->alloc.alloc_fn(st->alloc.ctx, bkt_bytes, 16u);
    if (!proven_is_ok(bm.err)) {
        st->alloc.free_fn(st->alloc.ctx, em.value.ptr);
        return false;
    }

    rs_pixmap_entry_t *new_entries = (rs_pixmap_entry_t *)em.value.ptr;
    memset(new_entries, 0, ent_bytes);
    if (st->cache.entries != nullptr) {
        memcpy(new_entries, st->cache.entries, st->cache.entry_cap * sizeof(rs_pixmap_entry_t));
        st->alloc.free_fn(st->alloc.ctx, st->cache.entries);
    }
    if (st->cache.hash_buckets != nullptr) {
        st->alloc.free_fn(st->alloc.ctx, st->cache.hash_buckets);
    }
    st->cache.entries = new_entries;
    st->cache.entry_cap = new_cap;
    st->cache.hash_buckets = (uint32_t *)bm.value.ptr;
    st->cache.hash_size = new_hash;
    rs_cache_rehash(st);
    return true;
}

static void rs_cache_hash_insert(rs_display_state_t *st, uint32_t entry_idx) {
    if (st->cache.hash_buckets == nullptr || st->cache.hash_size == 0u) return;
    if (st->cache.hash_tombstones > st->cache.hash_size / 4u) {
        rs_cache_rehash(st);
        return;
    }
    size_t mask = st->cache.hash_size - 1u;
    uint32_t h = rs_cache_hash(st->cache.entries[entry_idx].id, st->cache.hash_size);
    for (size_t step = 0u; step < st->cache.hash_size; ++step) {
        size_t pos = ((size_t)h + step) & mask;
        uint32_t b = st->cache.hash_buckets[pos];
        if (b == RS_CACHE_BUCKET_EMPTY || b == RS_CACHE_BUCKET_TOMB) {
            if (b == RS_CACHE_BUCKET_TOMB && st->cache.hash_tombstones > 0u) {
                --st->cache.hash_tombstones;
            }
            st->cache.hash_buckets[pos] = entry_idx;
            return;
        }
    }
}

static int64_t rs_cache_find_slot(
    const rs_display_state_t *st,
    uint64_t id,
    size_t *out_bucket) {
    if (st->cache.entries == nullptr || st->cache.hash_buckets == nullptr ||
        st->cache.hash_size == 0u) {
        return -1;
    }
    size_t mask = st->cache.hash_size - 1u;
    uint32_t h = rs_cache_hash(id, st->cache.hash_size);
    for (size_t step = 0u; step < st->cache.hash_size; ++step) {
        size_t pos = ((size_t)h + step) & mask;
        uint32_t b = st->cache.hash_buckets[pos];
        if (b == RS_CACHE_BUCKET_EMPTY) {
            return -1;
        }
        if (b == RS_CACHE_BUCKET_TOMB || (size_t)b >= st->cache.entry_cap) {
            continue;
        }
        if (st->cache.entries[b].used && st->cache.entries[b].id == id) {
            if (out_bucket != nullptr) *out_bucket = pos;
            return (int64_t)b;
        }
    }
    return -1;
}

static void rs_cache_free_slot(rs_display_state_t *st, size_t idx, size_t bucket) {
    if (st->cache.entries == nullptr || idx >= st->cache.entry_cap || !st->cache.entries[idx].used) {
        return;
    }
    if (st->cache.hash_buckets != nullptr && bucket < st->cache.hash_size) {
        st->cache.hash_buckets[bucket] = RS_CACHE_BUCKET_TOMB;
        ++st->cache.hash_tombstones;
    }
    st->cache.total_bytes -= st->cache.entries[idx].size;
    if (st->cache.entries[idx].pixels != nullptr && proven_alloc_is_valid(st->alloc)) {
        st->alloc.free_fn(st->alloc.ctx, st->cache.entries[idx].pixels);
    }
    memset(&st->cache.entries[idx], 0, sizeof(st->cache.entries[idx]));
}

void rs_cache_clear(rs_display_state_t *st) {
    if (st == nullptr) return;
    if (st->cache.entries != nullptr && proven_alloc_is_valid(st->alloc)) {
        for (size_t i = 0u; i < st->cache.entry_cap; ++i) {
            if (st->cache.entries[i].used && st->cache.entries[i].pixels != nullptr) {
                st->alloc.free_fn(st->alloc.ctx, st->cache.entries[i].pixels);
            }
        }
        st->alloc.free_fn(st->alloc.ctx, st->cache.entries);
    }
    if (st->cache.hash_buckets != nullptr && proven_alloc_is_valid(st->alloc)) {
        st->alloc.free_fn(st->alloc.ctx, st->cache.hash_buckets);
    }
    size_t max_b = st->cache.max_bytes;
    memset(&st->cache, 0, sizeof(st->cache));
    st->cache.max_bytes = max_b;
}

void rs_cache_remove(rs_display_state_t *st, uint64_t id) {
    if (st == nullptr) return;
    size_t bucket = st->cache.hash_size;
    int64_t idx = rs_cache_find_slot(st, id, &bucket);
    if (idx >= 0) {
        rs_cache_free_slot(st, (size_t)idx, bucket);
    }
}

rs_pixmap_entry_t *rs_cache_find_mut(rs_display_state_t *st, uint64_t id) {
    if (st == nullptr) return nullptr;
    int64_t idx = rs_cache_find_slot(st, id, nullptr);
    return (idx >= 0) ? &st->cache.entries[(size_t)idx] : nullptr;
}

void rs_cache_put(
    rs_display_state_t *st,
    uint64_t id,
    uint32_t w,
    uint32_t h,
    const uint8_t *bgra,
    size_t size,
    bool has_alpha) {
    if (st == nullptr || size == 0u || size > st->cache.max_bytes || bgra == nullptr ||
        !proven_alloc_is_valid(st->alloc)) {
        return;
    }
    if (!rs_cache_ensure_cap(st, RS_DISPLAY_INIT_CACHE_ITEMS)) {
        return;
    }
    rs_cache_remove(st, id);

    while (st->cache.total_bytes + size > st->cache.max_bytes) {
        size_t oldest_idx = st->cache.entry_cap;
        uint64_t oldest_seq = UINT64_MAX;
        for (size_t i = 0u; i < st->cache.entry_cap; ++i) {
            if (st->cache.entries[i].used && st->cache.entries[i].seq < oldest_seq) {
                oldest_seq = st->cache.entries[i].seq;
                oldest_idx = i;
            }
        }
        if (oldest_idx == st->cache.entry_cap) break;
        size_t bkt = st->cache.hash_size;
        (void)rs_cache_find_slot(st, st->cache.entries[oldest_idx].id, &bkt);
        rs_cache_free_slot(st, oldest_idx, bkt);
    }

    size_t slot = st->cache.entry_cap;
    uint64_t oldest_seq = UINT64_MAX;
    for (size_t i = 0u; i < st->cache.entry_cap; ++i) {
        if (!st->cache.entries[i].used) {
            slot = i;
            break;
        }
        if (st->cache.entries[i].seq < oldest_seq) {
            oldest_seq = st->cache.entries[i].seq;
            slot = i;
        }
    }
    if (slot == st->cache.entry_cap && st->cache.entry_cap < RS_DISPLAY_MAX_CACHE_ITEMS) {
        size_t prev_cap = st->cache.entry_cap;
        if (rs_cache_ensure_cap(st, prev_cap + 1u)) {
            slot = prev_cap;
        }
    }
    if (slot >= st->cache.entry_cap) {
        size_t oldest_idx = 0u;
        oldest_seq = UINT64_MAX;
        for (size_t i = 0u; i < st->cache.entry_cap; ++i) {
            if (st->cache.entries[i].used && st->cache.entries[i].seq < oldest_seq) {
                oldest_seq = st->cache.entries[i].seq;
                oldest_idx = i;
            }
        }
        slot = oldest_idx;
    }
    if (st->cache.entries[slot].used) {
        size_t bkt = st->cache.hash_size;
        (void)rs_cache_find_slot(st, st->cache.entries[slot].id, &bkt);
        rs_cache_free_slot(st, slot, bkt);
    }

    proven_result_mem_mut_t mem = st->alloc.alloc_fn(st->alloc.ctx, size, 16u);
    if (!proven_is_ok(mem.err)) return;
    memcpy(mem.value.ptr, bgra, size);
    st->cache.entries[slot].used = true;
    st->cache.entries[slot].has_alpha = has_alpha;
    st->cache.entries[slot].id = id;
    st->cache.entries[slot].width = w;
    st->cache.entries[slot].height = h;
    st->cache.entries[slot].pixels = mem.value.ptr;
    st->cache.entries[slot].size = size;
    st->cache.entries[slot].seq = ++st->cache.next_seq;
    st->cache.total_bytes += size;
    rs_cache_hash_insert(st, (uint32_t)slot);
}
