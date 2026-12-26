/* SPDX-License-Identifier: MIT */
#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <knownfolders.h>

#include "win_usbdk.h"
#include "rs_usbredir.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    WCHAR DeviceID[RS_WIN_USBDK_MAX_ID_LEN];
    WCHAR InstanceID[RS_WIN_USBDK_MAX_ID_LEN];
} rs_usbdk_dev_id_t;

#pragma pack(push, 1)
typedef struct {
    uint8_t  bLength;
    uint8_t  bDescriptorType;
    uint16_t bcdUSB;
    uint8_t  bDeviceClass;
    uint8_t  bDeviceSubClass;
    uint8_t  bDeviceProtocol;
    uint8_t  bMaxPacketSize0;
    uint16_t idVendor;
    uint16_t idProduct;
    uint16_t bcdDevice;
    uint8_t  iManufacturer;
    uint8_t  iProduct;
    uint8_t  iSerialNumber;
    uint8_t  bNumConfigurations;
} rs_usbdk_dev_desc_t;
#pragma pack(pop)

_Static_assert(sizeof(rs_usbdk_dev_desc_t) == 18u, "USB Device Descriptor must be 18 bytes");

typedef struct {
    rs_usbdk_dev_id_t   ID;
    ULONG64             FilterID;
    ULONG64             Port;
    ULONG64             Speed;
    rs_usbdk_dev_desc_t DeviceDescriptor;
} rs_usbdk_dev_info_t;

typedef struct {
    rs_usbdk_dev_id_t ID;
    ULONG64           Index;
} rs_usbdk_cfg_req_t;

typedef struct {
    ULONG64 BytesTransferred;
    ULONG64 UsbdStatus;
} rs_usbdk_gen_result_t;

typedef struct {
    rs_usbdk_gen_result_t GenResult;
    uint64_t              IsochronousResultsArray;
} rs_usbdk_xfer_result_t;

typedef struct {
    uint64_t               EndpointAddress;
    uint64_t               Buffer;
    uint64_t               BufferLength;
    uint64_t               TransferType;
    uint64_t               IsochronousPacketsArraySize;
    uint64_t               IsochronousPacketsArray;
    rs_usbdk_xfer_result_t Result;
} rs_usbdk_xfer_req_t;

typedef enum {
    RS_USBDK_XFER_FAILURE = 0,
    RS_USBDK_XFER_SUCCESS = 1,
    RS_USBDK_XFER_ASYNC   = 2,
} rs_usbdk_xfer_status_t;

enum {
    RS_USBDK_TYPE_CONTROL   = 0u,
    RS_USBDK_TYPE_BULK      = 1u,
    RS_USBDK_TYPE_INTERRUPT = 2u,
    RS_USBDK_TYPE_ISO       = 3u,
};

typedef BOOL (*pfn_usbdk_get_devs_t)(rs_usbdk_dev_info_t **, PULONG);
typedef void (*pfn_usbdk_rel_devs_t)(rs_usbdk_dev_info_t *);
typedef HANDLE (*pfn_usbdk_start_redir_t)(rs_usbdk_dev_id_t *);
typedef BOOL (*pfn_usbdk_stop_redir_t)(HANDLE);
typedef BOOL (*pfn_usbdk_get_cfg_t)(rs_usbdk_cfg_req_t *, uint8_t **, PULONG);
typedef void (*pfn_usbdk_rel_cfg_t)(uint8_t *);
typedef rs_usbdk_xfer_status_t (*pfn_usbdk_pipe_op_t)(HANDLE, rs_usbdk_xfer_req_t *, LPOVERLAPPED);
typedef BOOL (*pfn_usbdk_abort_pipe_t)(HANDLE, ULONG64);
typedef BOOL (*pfn_usbdk_set_alt_t)(HANDLE, ULONG64, ULONG64);
typedef BOOL (*pfn_usbdk_reset_dev_t)(HANDLE);
typedef HANDLE (*pfn_usbdk_get_sys_h_t)(HANDLE);

typedef struct {
    _Atomic bool             loaded;
    HMODULE                  dll;
    pfn_usbdk_get_devs_t     GetDevicesList;
    pfn_usbdk_rel_devs_t     ReleaseDevicesList;
    pfn_usbdk_start_redir_t  StartRedirect;
    pfn_usbdk_stop_redir_t   StopRedirect;
    pfn_usbdk_get_cfg_t      GetConfigurationDescriptor;
    pfn_usbdk_rel_cfg_t      ReleaseConfigurationDescriptor;
    pfn_usbdk_pipe_op_t      WritePipe;
    pfn_usbdk_pipe_op_t      ReadPipe;
    pfn_usbdk_abort_pipe_t   AbortPipe;
    pfn_usbdk_set_alt_t      SetAltsetting;
    pfn_usbdk_reset_dev_t    ResetDevice;
    pfn_usbdk_get_sys_h_t    GetRedirectorSystemHandle;
} rs_usbdk_api_t;

static rs_usbdk_api_t g_usbdk = { 0 };
static SRWLOCK g_usbdk_lock = SRWLOCK_INIT;

static bool rs_ensure_usbdk(void) {
    if (atomic_load_explicit(&g_usbdk.loaded, memory_order_acquire)) return true;

    AcquireSRWLockExclusive(&g_usbdk_lock);
    if (atomic_load_explicit(&g_usbdk.loaded, memory_order_relaxed)) {
        ReleaseSRWLockExclusive(&g_usbdk_lock);
        return true;
    }

    /* Never use bare LoadLibraryW (avoids CWD/Downloads DLL hijack). */
    HMODULE dll = LoadLibraryExW(L"UsbDkHelper.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dll == nullptr) {
        PWSTR pf_path = nullptr;
        HRESULT hr_kf = SHGetKnownFolderPath(&FOLDERID_ProgramFiles, 0u, nullptr, &pf_path);
        if (SUCCEEDED(hr_kf) && pf_path != nullptr && pf_path[0] != L'\0') {
            wchar_t full_path[512];
            int n = _snwprintf(
                full_path, sizeof(full_path) / sizeof(full_path[0]),
                L"%ls\\UsbDk Runtime Library\\UsbDkHelper.dll", pf_path);
            if (n > 0 && (size_t)n < (sizeof(full_path) / sizeof(full_path[0]))) {
                dll = LoadLibraryExW(
                    full_path, nullptr,
                    LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            }
        }
        if (pf_path != nullptr) CoTaskMemFree(pf_path);
    }
    if (dll == nullptr) {
        ReleaseSRWLockExclusive(&g_usbdk_lock);
        return false;
    }

    union { FARPROC fp; pfn_usbdk_get_devs_t fn; } f1 = { .fp = GetProcAddress(dll, "UsbDk_GetDevicesList") };
    union { FARPROC fp; pfn_usbdk_rel_devs_t fn; } f2 = { .fp = GetProcAddress(dll, "UsbDk_ReleaseDevicesList") };
    union { FARPROC fp; pfn_usbdk_start_redir_t fn; } f3 = { .fp = GetProcAddress(dll, "UsbDk_StartRedirect") };
    union { FARPROC fp; pfn_usbdk_stop_redir_t fn; } f4 = { .fp = GetProcAddress(dll, "UsbDk_StopRedirect") };
    union { FARPROC fp; pfn_usbdk_get_cfg_t fn; } f5 = { .fp = GetProcAddress(dll, "UsbDk_GetConfigurationDescriptor") };
    union { FARPROC fp; pfn_usbdk_rel_cfg_t fn; } f6 = { .fp = GetProcAddress(dll, "UsbDk_ReleaseConfigurationDescriptor") };
    union { FARPROC fp; pfn_usbdk_pipe_op_t fn; } f7 = { .fp = GetProcAddress(dll, "UsbDk_WritePipe") };
    union { FARPROC fp; pfn_usbdk_pipe_op_t fn; } f8 = { .fp = GetProcAddress(dll, "UsbDk_ReadPipe") };
    union { FARPROC fp; pfn_usbdk_abort_pipe_t fn; } f9 = { .fp = GetProcAddress(dll, "UsbDk_AbortPipe") };
    union { FARPROC fp; pfn_usbdk_set_alt_t fn; } f10 = { .fp = GetProcAddress(dll, "UsbDk_SetAltsetting") };
    union { FARPROC fp; pfn_usbdk_reset_dev_t fn; } f11 = { .fp = GetProcAddress(dll, "UsbDk_ResetDevice") };
    union { FARPROC fp; pfn_usbdk_get_sys_h_t fn; } f12 = { .fp = GetProcAddress(dll, "UsbDk_GetRedirectorSystemHandle") };

    if (f1.fn == nullptr || f2.fn == nullptr || f3.fn == nullptr || f4.fn == nullptr ||
        f5.fn == nullptr || f6.fn == nullptr || f7.fn == nullptr || f8.fn == nullptr ||
        f12.fn == nullptr) {
        FreeLibrary(dll);
        ReleaseSRWLockExclusive(&g_usbdk_lock);
        return false;
    }
    g_usbdk.dll = dll;
    g_usbdk.GetDevicesList = f1.fn;
    g_usbdk.ReleaseDevicesList = f2.fn;
    g_usbdk.StartRedirect = f3.fn;
    g_usbdk.StopRedirect = f4.fn;
    g_usbdk.GetConfigurationDescriptor = f5.fn;
    g_usbdk.ReleaseConfigurationDescriptor = f6.fn;
    g_usbdk.WritePipe = f7.fn;
    g_usbdk.ReadPipe = f8.fn;
    g_usbdk.AbortPipe = f9.fn;
    g_usbdk.SetAltsetting = f10.fn;
    g_usbdk.ResetDevice = f11.fn;
    g_usbdk.GetRedirectorSystemHandle = f12.fn;
    atomic_store_explicit(&g_usbdk.loaded, true, memory_order_release);
    ReleaseSRWLockExclusive(&g_usbdk_lock);
    return true;
}

struct rs_win_usbdk_handle {
    HANDLE dev_h;
    HANDLE sys_h;
};

static uint8_t rs_map_usbd_status(uint32_t st) {
    if ((st & 0x80000000u) == 0u) return RS_USB_REDIR_SUCCESS;
    switch (st) {
    case 0xC0000004u: return RS_USB_REDIR_STALL;     /* USBD_STATUS_STALL_PID */
    case 0xC000000Cu: /* USBD_STATUS_BUFFER_OVERRUN */
    case 0xC0000012u: return RS_USB_REDIR_BABBLE;    /* USBD_STATUS_BABBLE_DETECTED */
    case 0xC0010000u: return RS_USB_REDIR_CANCELLED; /* USBD_STATUS_CANCELED */
    case 0xC0000005u: return RS_USB_REDIR_TIMEOUT;   /* USBD_STATUS_DEV_NOT_RESPONDING */
    default:          return RS_USB_REDIR_IOERROR;
    }
}

static uint8_t rs_map_usbdk_speed(ULONG64 sp) {
    switch (sp) {
    case 1u: return RS_USB_REDIR_SPEED_LOW;
    case 2u: return RS_USB_REDIR_SPEED_FULL;
    case 3u: return RS_USB_REDIR_SPEED_HIGH;
    case 4u: return RS_USB_REDIR_SPEED_SUPER;
    default: return RS_USB_REDIR_SPEED_UNKNOWN;
    }
}

bool rs_win_usbdk_available(void) {
    return rs_ensure_usbdk();
}

bool rs_win_usbdk_enumerate(rs_win_usb_dev_t *out, size_t cap, size_t *out_count) {
    if (out_count != nullptr) *out_count = 0u;
    if (!rs_ensure_usbdk()) return false;

    rs_usbdk_dev_info_t *list = nullptr;
    ULONG cnt = 0u;
    if (!g_usbdk.GetDevicesList(&list, &cnt)) return false;

    size_t wr = 0u;
    if (list != nullptr && out != nullptr) {
        for (ULONG i = 0u; i < cnt && wr < cap; ++i) {
            if (list[i].DeviceDescriptor.bDeviceClass == 9u) continue; /* Skip USB hubs */
            memset(&out[wr], 0, sizeof(out[wr]));
            out[wr].vid = list[i].DeviceDescriptor.idVendor;
            out[wr].pid = list[i].DeviceDescriptor.idProduct;
            out[wr].bcd_device = list[i].DeviceDescriptor.bcdDevice;
            out[wr].dev_class = list[i].DeviceDescriptor.bDeviceClass;
            out[wr].dev_subclass = list[i].DeviceDescriptor.bDeviceSubClass;
            out[wr].dev_protocol = list[i].DeviceDescriptor.bDeviceProtocol;
            out[wr].num_configs = list[i].DeviceDescriptor.bNumConfigurations;
            out[wr].speed = rs_map_usbdk_speed(list[i].Speed);
            out[wr].port = (uint64_t)list[i].Port;
            wcsncpy(out[wr].device_id, list[i].ID.DeviceID, RS_WIN_USBDK_MAX_ID_LEN - 1u);
            wcsncpy(out[wr].instance_id, list[i].ID.InstanceID, RS_WIN_USBDK_MAX_ID_LEN - 1u);
            ++wr;
        }
    }
    if (list != nullptr) g_usbdk.ReleaseDevicesList(list);
    if (out_count != nullptr) *out_count = wr;
    return true;
}

rs_win_usbdk_handle_t *rs_win_usbdk_open(
    const rs_win_usb_dev_t *dev,
    uint8_t *out_cfg_desc,
    size_t cfg_cap,
    size_t *out_cfg_len) {
    if (out_cfg_len != nullptr) *out_cfg_len = 0u;
    if (dev == nullptr || !rs_ensure_usbdk()) return nullptr;

    rs_usbdk_dev_id_t did = { 0 };
    wcsncpy(did.DeviceID, dev->device_id, RS_WIN_USBDK_MAX_ID_LEN - 1u);
    wcsncpy(did.InstanceID, dev->instance_id, RS_WIN_USBDK_MAX_ID_LEN - 1u);

    if (out_cfg_desc != nullptr && cfg_cap > 0u) {
        rs_usbdk_cfg_req_t creq = { .ID = did, .Index = 0u };
        uint8_t *cdesc = nullptr;
        ULONG clen = 0u;
        if (g_usbdk.GetConfigurationDescriptor(&creq, &cdesc, &clen) && cdesc != nullptr) {
            if ((size_t)clen > cfg_cap) {
                g_usbdk.ReleaseConfigurationDescriptor(cdesc);
                return nullptr;
            }
            if (clen > 0u) {
                memcpy(out_cfg_desc, cdesc, (size_t)clen);
            }
            if (out_cfg_len != nullptr) *out_cfg_len = (size_t)clen;
            g_usbdk.ReleaseConfigurationDescriptor(cdesc);
        }
    }

    HANDLE dh = g_usbdk.StartRedirect(&did);
    if (dh == nullptr || dh == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    HANDLE sh = g_usbdk.GetRedirectorSystemHandle(dh);
    if (sh == nullptr || sh == INVALID_HANDLE_VALUE) {
        (void)g_usbdk.StopRedirect(dh);
        return nullptr;
    }

    rs_win_usbdk_handle_t *h = (rs_win_usbdk_handle_t *)calloc(1u, sizeof(*h));
    if (h == nullptr) {
        (void)g_usbdk.StopRedirect(dh);
        return nullptr;
    }
    h->dev_h = dh;
    h->sys_h = sh;
    return h;
}

void rs_win_usbdk_close(rs_win_usbdk_handle_t *h) {
    if (h == nullptr) return;
    if (atomic_load_explicit(&g_usbdk.loaded, memory_order_acquire) &&
        h->dev_h != nullptr && h->dev_h != INVALID_HANDLE_VALUE) {
        (void)g_usbdk.StopRedirect(h->dev_h);
    }
    free(h);
}

/* What the driver says it moved, never more than the buffer it was given. */
static uint32_t rs_usbdk_count(uint64_t bytes, const rs_usbdk_xfer_req_t *req) {
    return (uint32_t)(bytes < req->BufferLength ? bytes : req->BufferLength);
}

static uint8_t rs_run_sync_pipe(
    rs_win_usbdk_handle_t *h,
    bool is_read,
    rs_usbdk_xfer_req_t *req,
    uint32_t *out_bytes) {
    if (out_bytes != nullptr) *out_bytes = 0u;
    if (h == nullptr || !atomic_load_explicit(&g_usbdk.loaded, memory_order_acquire) ||
        h->sys_h == nullptr || h->sys_h == INVALID_HANDLE_VALUE) {
        return RS_USB_REDIR_INVAL;
    }

    OVERLAPPED ov = { 0 };
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ov.hEvent == nullptr) return RS_USB_REDIR_IOERROR;

    rs_usbdk_xfer_status_t st = is_read
        ? g_usbdk.ReadPipe(h->dev_h, req, &ov)
        : g_usbdk.WritePipe(h->dev_h, req, &ov);

    uint8_t redir_st = RS_USB_REDIR_IOERROR;
    if (st == RS_USBDK_XFER_SUCCESS) {
        redir_st = rs_map_usbd_status((uint32_t)req->Result.GenResult.UsbdStatus);
        if (redir_st == RS_USB_REDIR_SUCCESS && out_bytes != nullptr) {
            *out_bytes = rs_usbdk_count(req->Result.GenResult.BytesTransferred, req);
        }
    } else if (st == RS_USBDK_XFER_ASYNC) {
        DWORD wr = WaitForSingleObject(ov.hEvent, 5000u);
        DWORD xfer = 0u;
        if (wr == WAIT_OBJECT_0) {
            if (GetOverlappedResult(h->sys_h, &ov, &xfer, FALSE)) {
                redir_st = rs_map_usbd_status((uint32_t)req->Result.GenResult.UsbdStatus);
                if (redir_st == RS_USB_REDIR_SUCCESS && out_bytes != nullptr) {
                    uint64_t bt = req->Result.GenResult.BytesTransferred;
                    if (bt == 0u && xfer > 0u) bt = xfer;
                    *out_bytes = rs_usbdk_count(bt, req);
                }
            } else if (req->Result.GenResult.UsbdStatus != 0u) {
                uint8_t mapped = rs_map_usbd_status((uint32_t)req->Result.GenResult.UsbdStatus);
                redir_st = (mapped == RS_USB_REDIR_SUCCESS) ? RS_USB_REDIR_IOERROR : mapped;
            } else {
                redir_st = RS_USB_REDIR_IOERROR;
            }
        } else {
            if (g_usbdk.AbortPipe != nullptr) {
                (void)g_usbdk.AbortPipe(h->dev_h, req->EndpointAddress);
            }
            (void)CancelIoEx(h->sys_h, &ov);
            (void)GetOverlappedResult(h->sys_h, &ov, &xfer, TRUE);
            redir_st = (wr == WAIT_TIMEOUT) ? RS_USB_REDIR_TIMEOUT : RS_USB_REDIR_IOERROR;
        }
    }
    CloseHandle(ov.hEvent);
    return redir_st;
}

uint8_t rs_win_usbdk_control(
    rs_win_usbdk_handle_t *h,
    uint8_t ep,
    uint8_t req_type,
    uint8_t req,
    uint16_t val,
    uint16_t idx,
    uint8_t *data,
    uint16_t len,
    uint16_t *out_xfer_len) {
    if (out_xfer_len != nullptr) *out_xfer_len = 0u;
    if (h == nullptr || !atomic_load_explicit(&g_usbdk.loaded, memory_order_acquire)) {
        return RS_USB_REDIR_INVAL;
    }

    size_t total = 8u + (size_t)len;
    uint8_t *ctrl_buf = (uint8_t *)calloc(1u, total);
    if (ctrl_buf == nullptr) return RS_USB_REDIR_IOERROR;

    ctrl_buf[0] = req_type;
    ctrl_buf[1] = req;
    ctrl_buf[2] = (uint8_t)(val & 0xffu);
    ctrl_buf[3] = (uint8_t)(val >> 8);
    ctrl_buf[4] = (uint8_t)(idx & 0xffu);
    ctrl_buf[5] = (uint8_t)(idx >> 8);
    ctrl_buf[6] = (uint8_t)(len & 0xffu);
    ctrl_buf[7] = (uint8_t)(len >> 8);

    bool is_in = ((req_type & 0x80u) != 0u);
    if (!is_in && len > 0u && data != nullptr) {
        memcpy(ctrl_buf + 8u, data, len);
    }

    rs_usbdk_xfer_req_t xreq = {
        .EndpointAddress = ep,
        .Buffer = (uint64_t)(uintptr_t)ctrl_buf,
        .BufferLength = (uint64_t)total,
        .TransferType = RS_USBDK_TYPE_CONTROL,
    };
    uint32_t xbytes = 0u;
    uint8_t status = rs_run_sync_pipe(h, is_in, &xreq, &xbytes);
    if (status == RS_USB_REDIR_SUCCESS) {
        if (xbytes > len) xbytes = len;
        if (is_in && xbytes > 0u && data != nullptr) {
            memcpy(data, ctrl_buf + 8u, xbytes);
        }
        if (out_xfer_len != nullptr) *out_xfer_len = (uint16_t)xbytes;
    }
    free(ctrl_buf);
    return status;
}

uint8_t rs_win_usbdk_pipe_xfer(
    rs_win_usbdk_handle_t *h,
    uint8_t ep,
    uint8_t xfer_type,
    uint8_t *buf,
    uint32_t len,
    uint32_t *out_xfer_len) {
    if (out_xfer_len != nullptr) *out_xfer_len = 0u;
    if (h == nullptr || !atomic_load_explicit(&g_usbdk.loaded, memory_order_acquire)) {
        return RS_USB_REDIR_INVAL;
    }
    if (len > 0u && buf == nullptr) return RS_USB_REDIR_INVAL;

    uint8_t dummy = 0u;
    rs_usbdk_xfer_req_t xreq = {
        .EndpointAddress = ep,
        .Buffer = (uint64_t)(uintptr_t)(len > 0u ? buf : &dummy),
        .BufferLength = (uint64_t)len,
        .TransferType = (xfer_type == RS_USB_EP_TYPE_INTERRUPT)
            ? RS_USBDK_TYPE_INTERRUPT : RS_USBDK_TYPE_BULK,
    };
    bool is_in = ((ep & 0x80u) != 0u);
    return rs_run_sync_pipe(h, is_in, &xreq, out_xfer_len);
}

bool rs_win_usbdk_set_alt(rs_win_usbdk_handle_t *h, uint8_t iface, uint8_t alt) {
    if (h == nullptr || !atomic_load_explicit(&g_usbdk.loaded, memory_order_acquire) ||
        g_usbdk.SetAltsetting == nullptr) {
        return false;
    }
    return g_usbdk.SetAltsetting(h->dev_h, iface, alt) != FALSE;
}

bool rs_win_usbdk_reset(rs_win_usbdk_handle_t *h) {
    if (h == nullptr || !atomic_load_explicit(&g_usbdk.loaded, memory_order_acquire) ||
        g_usbdk.ResetDevice == nullptr) {
        return false;
    }
    return g_usbdk.ResetDevice(h->dev_h) != FALSE;
}

void rs_win_usbdk_abort_pipe(rs_win_usbdk_handle_t *h, uint8_t ep) {
    if (h == nullptr || !atomic_load_explicit(&g_usbdk.loaded, memory_order_acquire) ||
        g_usbdk.AbortPipe == nullptr) {
        return;
    }
    (void)g_usbdk.AbortPipe(h->dev_h, ep);
}

#endif /* _WIN32 */
