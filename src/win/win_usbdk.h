/* SPDX-License-Identifier: MIT */
#ifndef RUBRASPICE_WIN_USBDK_H
#define RUBRASPICE_WIN_USBDK_H

#ifdef _WIN32

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

enum {
    RS_WIN_USBDK_MAX_ID_LEN = 200u,
};

typedef struct {
    uint16_t vid;
    uint16_t pid;
    uint16_t bcd_device;
    uint8_t  dev_class;
    uint8_t  dev_subclass;
    uint8_t  dev_protocol;
    uint8_t  speed;
    uint8_t  num_configs;
    uint64_t port;
    wchar_t  device_id[RS_WIN_USBDK_MAX_ID_LEN];
    wchar_t  instance_id[RS_WIN_USBDK_MAX_ID_LEN];
} rs_win_usb_dev_t;

typedef struct rs_win_usbdk_handle rs_win_usbdk_handle_t;

bool rs_win_usbdk_available(void);
bool rs_win_usbdk_enumerate(rs_win_usb_dev_t *out, size_t cap, size_t *out_count);

rs_win_usbdk_handle_t *rs_win_usbdk_open(
    const rs_win_usb_dev_t *dev,
    uint8_t *out_cfg_desc,
    size_t cfg_cap,
    size_t *out_cfg_len);

void rs_win_usbdk_close(rs_win_usbdk_handle_t *h);

uint8_t rs_win_usbdk_control(
    rs_win_usbdk_handle_t *h,
    uint8_t ep,
    uint8_t req_type,
    uint8_t req,
    uint16_t val,
    uint16_t idx,
    uint8_t *data,
    uint16_t len,
    uint16_t *out_xfer_len);

uint8_t rs_win_usbdk_pipe_xfer(
    rs_win_usbdk_handle_t *h,
    uint8_t ep,
    uint8_t xfer_type,
    uint8_t *buf,
    uint32_t len,
    uint32_t *out_xfer_len);

bool rs_win_usbdk_set_alt(rs_win_usbdk_handle_t *h, uint8_t iface, uint8_t alt);
bool rs_win_usbdk_reset(rs_win_usbdk_handle_t *h);
void rs_win_usbdk_abort_pipe(rs_win_usbdk_handle_t *h, uint8_t ep);

#endif /* _WIN32 */

#endif /* RUBRASPICE_WIN_USBDK_H */
