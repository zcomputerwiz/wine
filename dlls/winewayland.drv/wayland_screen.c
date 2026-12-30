/*
 * WAYLANDDRV: reading the screen
 *
 * What a program gets that copies from the screen's DC (GetDC( NULL ), GetPixel, BitBlt), or from the DC of a window that has
 * no surface in the process: a picture of the outputs from the compositor (wlr-screencopy). Drawing on such a DC does nothing.
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <time.h>

#include "waylanddrv.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(waylanddrv);

#define CAPTURE_TIMEOUT 1000  /* ms; the compositor answers with the output's next frame */

static void frame_buffer(void *data, struct zwlr_screencopy_frame_v1 *frame, uint32_t format, uint32_t width,
                         uint32_t height, uint32_t stride)
{
    struct wayland_output_capture *capture = data;

    if (stride == width * WINEWAYLAND_BYTES_PER_PIXEL &&
        (format == WL_SHM_FORMAT_XRGB8888 || format == WL_SHM_FORMAT_ARGB8888 ||
         format == WL_SHM_FORMAT_XBGR8888 || format == WL_SHM_FORMAT_ABGR8888))
        capture->buffer = wayland_shm_buffer_create(width, height, format);
    else
        FIXME("unsupported format %#x, width %u, stride %u\n", format, width, stride);

    if (capture->buffer) zwlr_screencopy_frame_v1_copy(frame, capture->buffer->wl_buffer);
    else capture->done = TRUE;
}

static void frame_flags(void *data, struct zwlr_screencopy_frame_v1 *frame, uint32_t flags)
{
    struct wayland_output_capture *capture = data;
    capture->y_invert = !!(flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT);
}

static void frame_ready(void *data, struct zwlr_screencopy_frame_v1 *frame, uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec)
{
    struct wayland_output_capture *capture = data;
    capture->done = capture->ready = TRUE;
}

static void frame_failed(void *data, struct zwlr_screencopy_frame_v1 *frame)
{
    struct wayland_output_capture *capture = data;
    capture->done = TRUE;
}

/* the frames are of version 1, which has no other events */
static const struct zwlr_screencopy_frame_v1_listener frame_listener =
{
    .buffer = frame_buffer,
    .flags = frame_flags,
    .ready = frame_ready,
    .failed = frame_failed,
};

static UINT64 now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * (UINT64)1000 + ts.tv_nsec / 1000000;
}

static BOOL wait_captures(struct wl_event_queue *queue, const struct wayland_output_capture *captures, unsigned int count)
{
    struct wl_display *display = process_wayland.wl_display;
    struct pollfd pfd = {.fd = wl_display_get_fd(display), .events = POLLIN};
    UINT64 end = now_ms() + CAPTURE_TIMEOUT, now;
    unsigned int i;
    int ret;

    for (;;)
    {
        for (i = 0; i < count; i++) if (!captures[i].done) break;
        if (i == count) return TRUE;

        if (wl_display_prepare_read_queue(display, queue) == -1)
        {
            if (wl_display_dispatch_queue_pending(display, queue) == -1) return FALSE;
            continue;
        }
        wl_display_flush(display);
        now = now_ms();
        if (now >= end || (ret = poll(&pfd, 1, end - now)) <= 0)
        {
            wl_display_cancel_read(display);
            if (now < end && ret < 0 && errno == EINTR) continue;
            return FALSE;
        }
        if (wl_display_read_events(display) == -1) return FALSE;
        if (wl_display_dispatch_queue_pending(display, queue) == -1) return FALSE;
    }
}

/* copies the capture's part of rect (in Win32's physical pixels) into bits, the picture of all of rect */
static void copy_capture(const struct wayland_output_capture *capture, const RECT *rect, DWORD *bits)
{
    const DWORD *src = capture->buffer->map_data;
    int w = capture->monitor.right - capture->monitor.left, h = capture->monitor.bottom - capture->monitor.top;
    int buffer_w = capture->buffer->width, buffer_h = capture->buffer->height;
    BOOL turned = capture->transform & 1;  /* by 90 or 270 degrees: the buffer lies as the output's own pixels do */
    BOOL swap = capture->buffer->format == WL_SHM_FORMAT_XBGR8888 || capture->buffer->format == WL_SHM_FORMAT_ABGR8888;
    int x, y, bx, by;
    DWORD pixel;
    RECT part;

    if (!intersect_rect(&part, rect, &capture->monitor)) return;
    for (y = part.top; y < part.bottom; y++)
    {
        DWORD *dst = bits + (SIZE_T)(y - rect->top) * (rect->right - rect->left) + part.left - rect->left;

        for (x = part.left; x < part.right; x++)
        {
            /* the sizes are the same unless the output's mode is just changing */
            bx = (LONGLONG)(x - capture->monitor.left) * (turned ? buffer_h : buffer_w) / w;
            by = (LONGLONG)(y - capture->monitor.top) * (turned ? buffer_w : buffer_h) / h;
            switch (capture->transform & 3)
            {
            case WL_OUTPUT_TRANSFORM_90: { int t = bx; bx = by; by = buffer_h - 1 - t; break; }
            case WL_OUTPUT_TRANSFORM_180: bx = buffer_w - 1 - bx; by = buffer_h - 1 - by; break;
            case WL_OUTPUT_TRANSFORM_270: { int t = bx; bx = buffer_w - 1 - by; by = t; break; }
            }
            if (capture->y_invert) by = buffer_h - 1 - by;
            pixel = src[by * buffer_w + bx];
            if (swap) pixel = (pixel & 0x00ff00) | (pixel & 0xff) << 16 | (pixel >> 16 & 0xff);
            *dst++ = pixel & 0xffffff;
        }
    }
}

/* A picture of a part of the screen, top down, 32 bits a pixel; black where no output is. NULL when there is none: the
 * compositor cannot, or does not let us (a sandboxed program, or while the administrator's consent prompt is there). */
static DWORD *capture_screen(const RECT *rect)
{
    struct wayland_output_capture captures[16] = {{{0}}};
    struct zwlr_screencopy_manager_v1 *manager;
    struct wl_event_queue *queue;
    unsigned int i, count;
    DWORD *bits = NULL;
    BOOL ok;

    if (!process_wayland.zwlr_screencopy_manager_v1) return NULL;

    /* a queue of its own, so that any thread can wait here */
    if (!(queue = wl_display_create_queue(process_wayland.wl_display))) return NULL;
    if (!(manager = wl_proxy_create_wrapper(process_wayland.zwlr_screencopy_manager_v1)))
    {
        wl_event_queue_destroy(queue);
        return NULL;
    }
    wl_proxy_set_queue((struct wl_proxy *)manager, queue);

    count = wayland_output_capture_rect(rect, manager, &frame_listener, captures, ARRAY_SIZE(captures));
    ok = wait_captures(queue, captures, count);
    for (i = 0; i < count; i++) if (!captures[i].ready) ok = FALSE;
    if (!ok) WARN("no picture of %s from the compositor\n", wine_dbgstr_rect(rect));

    if (ok && (bits = calloc((SIZE_T)(rect->right - rect->left) * (rect->bottom - rect->top), sizeof(*bits))))
        for (i = 0; i < count; i++) copy_capture(&captures[i], rect, bits);

    for (i = 0; i < count; i++)
    {
        zwlr_screencopy_frame_v1_destroy(captures[i].frame);
        if (captures[i].buffer) wayland_shm_buffer_unref(captures[i].buffer);
    }
    wl_proxy_wrapper_destroy(manager);
    wl_event_queue_destroy(queue);
    return bits;
}

static void free_bits(struct gdi_image_bits *bits)
{
    free(bits->ptr);
}

/**********************************************************************
 *          WAYLAND_CreateDC
 */
BOOL WAYLAND_CreateDC(PHYSDEV *pdev, LPCWSTR device, LPCWSTR output, const DEVMODEW *devmode)
{
    PHYSDEV dev = calloc(1, sizeof(*dev));

    if (!dev) return FALSE;
    push_dc_driver(pdev, dev, &waylanddrv_funcs.dc_funcs);
    return TRUE;
}

/**********************************************************************
 *          WAYLAND_DeleteDC
 */
BOOL WAYLAND_DeleteDC(PHYSDEV dev)
{
    free(dev);
    return TRUE;
}

/**********************************************************************
 *          WAYLAND_GetImage
 *
 * ponytail: one round trip and a copy of the whole output for each call, also for GetPixel; keep the last picture for the
 * length of a frame if a program that reads pixel by pixel turns up.
 */
DWORD WAYLAND_GetImage(PHYSDEV dev, BITMAPINFO *info, struct gdi_image_bits *bits, struct bitblt_coords *src)
{
    BITMAPINFOHEADER *header = &info->bmiHeader;
    POINT origin;
    RECT rect;

    memset(header, 0, sizeof(*header));
    header->biSize = sizeof(*header);
    header->biPlanes = 1;
    header->biBitCount = 32;
    header->biCompression = BI_RGB;
    if (!bits) return ERROR_SUCCESS;  /* just querying the color information */

    rect = src->visrect;
    if (IsRectEmpty(&rect) || !NtGdiGetDCPoint(dev->hdc, NtGdiGetDCOrg, &origin)) return ERROR_INVALID_PARAMETER;
    header->biWidth = rect.right - rect.left;
    header->biHeight = rect.top - rect.bottom;
    header->biSizeImage = header->biWidth * -header->biHeight * WINEWAYLAND_BYTES_PER_PIXEL;

    /* make the source rectangle relative to the returned bits */
    src->x -= rect.left;
    src->y -= rect.top;
    OffsetRect(&src->visrect, -rect.left, -rect.top);

    OffsetRect(&rect, origin.x, origin.y);
    if (!(bits->ptr = capture_screen(&rect))) return ERROR_ACCESS_DENIED;
    bits->is_copy = TRUE;
    bits->free = free_bits;
    return ERROR_SUCCESS;
}
