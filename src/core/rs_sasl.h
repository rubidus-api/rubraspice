/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_SASL_H
#define RUBRASPICE_SASL_H

#include "proven.h"
#include "proven_net.h"

#include "rs_spice_proto.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RS_SASL_MAX_MECHLIST     = 4096u,
    RS_SASL_MAX_MECHNAME     = 64u,
    RS_SASL_MAX_DATA_LEN     = 65536u,
    RS_SASL_MAX_STEPS        = 16u,
    RS_SASL_MAX_SSF_FRAME    = (1024u * 1024u),
    RS_SASL_MAX_USERNAME_LEN = 128u,
    RS_SASL_MAX_PASSWORD_LEN = 255u,

    RS_SASL_GSS_LAYER_NONE      = 0x01u,
    RS_SASL_GSS_LAYER_INTEGRITY = 0x02u,
    RS_SASL_GSS_LAYER_CONF      = 0x04u,
};

typedef enum {
    RS_SPICE_AUTH_AUTO = 0,
    RS_SPICE_AUTH_SPICE = 1,
    RS_SPICE_AUTH_SASL = 2,
} rs_spice_auth_mode_t;

typedef enum {
    RS_SASL_STAGE_MECHLIST = 0,
    RS_SASL_STAGE_START,
    RS_SASL_STAGE_STEP,
    RS_SASL_STAGE_RESULT,
    RS_SASL_STAGE_LAYER,
} rs_sasl_stage_t;

typedef struct {
    proven_allocator_t  alloc;
    proven_u8str_view_t service;
    proven_u8str_view_t host;
    proven_u8str_view_t username;
    proven_u8str_view_t password;
    bool                use_tls;
    bool                allow_insecure_plain;
} rs_sasl_params_t;

typedef struct rs_sasl_client {
    void *ctx;
    proven_err_t (*start_fn)(
        void *ctx,
        proven_u8str_view_t mechlist,
        char *out_mech,
        size_t mech_cap,
        bool *out_has_token,
        proven_mem_view_t *out_token,
        bool *out_complete);
    proven_err_t (*step_fn)(
        void *ctx,
        bool has_serverin,
        proven_mem_view_t serverin,
        bool *out_has_token,
        proven_mem_view_t *out_token,
        bool *out_complete);
    uint32_t (*get_ssf_fn)(void *ctx);
    uint32_t (*get_max_buf_fn)(void *ctx);
    proven_err_t (*encode_fn)(
        void *ctx,
        proven_mem_view_t plaintext,
        proven_mem_view_t *out_wrapped);
    proven_err_t (*decode_fn)(
        void *ctx,
        proven_mem_view_t wrapped,
        proven_mem_view_t *out_plaintext);
    void (*free_buf_fn)(void *ctx, const uint8_t *ptr, size_t size);
    void (*destroy_fn)(void *ctx);
} rs_sasl_client_t;

typedef struct rs_sasl_provider {
    void *factory_ctx;
    proven_err_t (*create_fn)(
        void *factory_ctx,
        const rs_sasl_params_t *params,
        proven_u8str_view_t mechlist,
        rs_sasl_client_t *out_client);
} rs_sasl_provider_t;

typedef struct {
    char               mech[32];
    uint32_t           ssf;
    proven_transport_t wrapped_transport;
    bool               transport_wrapped;
} rs_sasl_result_t;

/**
 * @brief Return true if `mechlist` (comma-separated ASCII list) contains `mech` (case-sensitive).
 */
bool rs_sasl_mechlist_contains(proven_u8str_view_t mechlist, const char *mech);

/**
 * @brief Select an RFC 4752 GSSAPI security layer & buffer size from the server's 4-byte token.
 */
[[nodiscard]] proven_err_t rs_sasl_rfc4752_select_layer(
    uint8_t srv_layers,
    uint32_t srv_maxbuf,
    bool use_tls,
    uint8_t *out_layer,
    uint32_t *out_maxbuf,
    uint32_t *out_ssf);

/**
 * @brief Built-in portable SASL PLAIN provider (RFC 4616, TLS required unless opted in).
 */
const rs_sasl_provider_t *rs_sasl_plain_provider(void);

/**
 * @brief Wrap an underlying `proven_transport_t` in RFC 4422 section 3.7 4-byte BE SASL framing.
 *
 * Transfers ownership of `client` into the returned transport (cleaned up on `close_fn` or error).
 */
[[nodiscard]] proven_err_t rs_sasl_transport_wrap(
    proven_allocator_t alloc,
    proven_transport_t inner,
    bool owns_inner,
    rs_sasl_client_t client,
    uint32_t max_send_buf,
    proven_transport_t *out_transport);

/**
 * @brief Execute the SPICE RedLink SASL handshake over `t` after AUTH_SASL mechanism selection.
 */
[[nodiscard]] proven_err_t rs_sasl_handshake(
    proven_allocator_t alloc,
    proven_transport_t t,
    bool owns_inner,
    const rs_sasl_provider_t *provider,
    const rs_sasl_params_t *params,
    proven_net_deadline_t until,
    rs_sasl_result_t *out_res,
    rs_spice_link_err_t *out_link_err,
    rs_sasl_stage_t *out_stage,
    char out_mech[32]);

#endif /* RUBRASPICE_SASL_H */
