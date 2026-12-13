/* What fills a capture session's frames
 *
 * Copyright (C) 2026 WineExplorer contributors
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

/* A GDI pixel source: one thread per started session copies the item's pixels with BitBlt (a monitor from the screen
 * DC, which holds what is on the screen with desktop composition on and off; a window from its own window DC with its
 * visible part from the screen, see grab_window), compares them with the last copy and, when they changed, makes a
 * frame. It looks every 33 ms (up to 30 frames a second) while the picture changes, and every 200 ms
 * once it has not changed for a second, so an idle session costs a few small copies a second.
 * Not done: the cursor is not drawn into the frames, no border is drawn around the item. */

#include <math.h>

#include "private.h"
#include "wine/debug.h"
#include "wine/dcomp_underlay.h"

WINE_DEFAULT_DEBUG_CHANNEL(capture);

#ifndef CAPTUREBLT
#define CAPTUREBLT 0x40000000
#endif

#define ACTIVE_INTERVAL_MS 33
#define IDLE_INTERVAL_MS 200
#define IDLE_AFTER_MS 1000

struct capture_source
{
    HANDLE thread;
    HANDLE stop;
    DWORD thread_id;
    LONG detached;
    struct frame_pool *pool;
    struct capture_item *item;

    HDC mem_dc;
    HBITMAP bitmap;
    BYTE *bits;         /* the latest copy, top-down BGRX */
    BYTE *previous;     /* the copy the last frame was made from */
    int width, height;
};

BOOL capture_source_supported(void)
{
    return TRUE;
}

static void free_buffers( struct capture_source *source )
{
    if (source->bitmap) DeleteObject( source->bitmap );
    source->bitmap = NULL;
    source->bits = NULL;
    free( source->previous );
    source->previous = NULL;
    source->width = source->height = 0;
}

static BOOL ensure_buffers( struct capture_source *source, int width, int height )
{
    BITMAPINFO info = {{sizeof(info.bmiHeader)}};
    void *bits;

    if (source->width == width && source->height == height && source->bitmap) return TRUE;
    free_buffers( source );
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    if (!(source->bitmap = CreateDIBSection( source->mem_dc, &info, DIB_RGB_COLORS, &bits, NULL, 0 ))) return FALSE;
    if (!(source->previous = calloc( (size_t)width * height, 4 )))
    {
        free_buffers( source );
        return FALSE;
    }
    SelectObject( source->mem_dc, source->bitmap );
    source->bits = bits;
    source->width = width;
    source->height = height;
    return TRUE;
}

static void copy_screen( struct capture_source *source, const RECT *area, int width, int height )
{
    HDC dc;

    if (!(dc = GetDC( NULL ))) return;
    if (!BitBlt( source->mem_dc, 0, 0, width, height, dc, area->left, area->top, SRCCOPY | CAPTUREBLT ))
        WARN( "BitBlt failed, error %lu.\n", GetLastError() );
    ReleaseDC( NULL, dc );
}

/* A window's own picture, with the part of the window that is visible on the screen taken from the screen: without
 * composition, content drawn past GDI (OpenGL, Vulkan, DirectComposition) is only there, and with it the screen
 * holds the window as composed. */
static BOOL grab_window( struct capture_source *source, HWND window, const RECT *area, int width, int height )
{
    RECT window_rect;
    HRGN visible = NULL;
    HDC dc;

    if (!GetWindowRect( window, &window_rect )) return FALSE;
    /* the window's own surface, which holds the composition of a window without a redirection bitmap too */
    if (!(dc = GetDCEx( window, 0, DCX_USESTYLE | DCX_WINDOW | DCX_WINE_COMPOSITION ))) return FALSE;
    if (!BitBlt( source->mem_dc, 0, 0, width, height, dc, area->left - window_rect.left, area->top - window_rect.top, SRCCOPY ))
        WARN( "BitBlt failed, error %lu.\n", GetLastError() );
    if ((visible = CreateRectRgn( 0, 0, 0, 0 )) && GetRandomRgn( dc, visible, SYSRGN ) != 1)
    {
        DeleteObject( visible );
        visible = NULL;
    }
    ReleaseDC( window, dc );

    if (visible)
    {
        OffsetRgn( visible, -area->left, -area->top );
        SelectClipRgn( source->mem_dc, visible );
        copy_screen( source, area, width, height );
        SelectClipRgn( source->mem_dc, NULL );
        DeleteObject( visible );
    }
    return TRUE;
}

/* copies the item's area into source->bits; FALSE when the item is gone */
static BOOL grab( struct capture_source *source, int *width, int *height )
{
    HWND window = capture_item_window( source->item );
    RECT area;
    BOOL ret = TRUE;

    if (!capture_item_area( source->item, &area )) return FALSE;
    *width = area.right - area.left;
    *height = area.bottom - area.top;
    if (*width <= 0 || *height <= 0) return TRUE;
    if (!ensure_buffers( source, *width, *height )) return TRUE;
    GdiFlush();

    if (window) ret = grab_window( source, window, &area, *width, *height );
    else copy_screen( source, &area, *width, *height );
    GdiFlush();
    return ret;
}

static BOOL changed( struct capture_source *source )
{
    size_t size = (size_t)source->width * source->height * 4;

    if (!memcmp( source->bits, source->previous, size )) return FALSE;
    memcpy( source->previous, source->bits, size );
    return TRUE;
}

/* R16G16B16A16Float frames are linear (scRGB), as on Windows: the sRGB value is decoded first */
static UINT16 srgb8_to_half( BYTE value )
{
    double c = value / 255.0;
    float f = c <= 0.04045 ? c / 12.92 : pow( (c + 0.055) / 1.055, 2.4 );
    UINT32 bits, exponent, mantissa;

    if (!value) return 0;
    memcpy( &bits, &f, sizeof(bits) );
    exponent = ((bits >> 23) & 0xff) - 127 + 15;
    mantissa = (bits >> 13) & 0x3ff;
    if ((bits >> 12) & 1) /* round to nearest */
    {
        if (++mantissa == 0x400)
        {
            mantissa = 0;
            exponent++;
        }
    }
    return (exponent << 10) | mantissa;
}

/* the pixels of a texture of the pool's size: the item's content from the top left, the rest left zero; alpha 0xff */
static void *convert( struct capture_source *source, const D3D11_TEXTURE2D_DESC *desc, UINT *pitch )
{
    static UINT16 halves[256];
    static LONG halves_done;
    UINT width = min( desc->Width, (UINT)source->width ), height = min( desc->Height, (UINT)source->height );
    UINT bpp = desc->Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4, x, y;
    BYTE *data;

    if (desc->Format == DXGI_FORMAT_R16G16B16A16_FLOAT && !ReadAcquire( &halves_done ))
    {
        for (x = 0; x < 256; x++) halves[x] = srgb8_to_half( x );
        WriteRelease( &halves_done, 1 );
    }

    *pitch = desc->Width * bpp;
    if (!(data = calloc( desc->Height, *pitch ))) return NULL;
    for (y = 0; y < height; y++)
    {
        const BYTE *src = source->bits + (size_t)y * source->width * 4;
        BYTE *dst = data + (size_t)y * *pitch;

        switch (desc->Format)
        {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            for (x = 0; x < width; x++, src += 4, dst += 4)
            {
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
                dst[3] = 0xff;
            }
            break;
        case DXGI_FORMAT_R8G8B8A8_UNORM:
            for (x = 0; x < width; x++, src += 4, dst += 4)
            {
                dst[0] = src[2];
                dst[1] = src[1];
                dst[2] = src[0];
                dst[3] = 0xff;
            }
            break;
        default:
            for (x = 0; x < width; x++, src += 4, dst += 8)
            {
                UINT16 *half = (UINT16 *)dst;
                half[0] = halves[src[2]];
                half[1] = halves[src[1]];
                half[2] = halves[src[0]];
                half[3] = 0x3c00; /* 1.0 */
            }
            break;
        }
    }
    return data;
}

static TimeSpan system_relative_time(void)
{
    LARGE_INTEGER counter, frequency;
    TimeSpan time;

    QueryPerformanceCounter( &counter );
    QueryPerformanceFrequency( &frequency );
    time.Duration = (counter.QuadPart / frequency.QuadPart) * 10000000 +
                    (counter.QuadPart % frequency.QuadPart) * 10000000 / frequency.QuadPart;
    return time;
}

/* FALSE when the pool had no free buffer, so the frame is still owed */
static BOOL make_frame( struct capture_source *source )
{
    D3D11_SUBRESOURCE_DATA initial = {0};
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D *texture;
    ID3D11Device *device;
    SizeInt32 content;
    UINT pitch;
    HRESULT hr;

    if (frame_pool_get_buffer( source->pool, &device, &desc ) != S_OK) return FALSE;
    if (!(initial.pSysMem = convert( source, &desc, &pitch )))
    {
        ID3D11Device_Release( device );
        frame_pool_return_buffer( source->pool, NULL );
        return TRUE;
    }
    initial.SysMemPitch = pitch;
    hr = ID3D11Device_CreateTexture2D( device, &desc, &initial, &texture );
    free( (void *)initial.pSysMem );
    ID3D11Device_Release( device );
    if (FAILED(hr))
    {
        WARN( "failed to create a %ux%u texture, hr %#lx.\n", desc.Width, desc.Height, hr );
        frame_pool_return_buffer( source->pool, NULL );
        return TRUE;
    }
    content.Width = source->width;
    content.Height = source->height;
    frame_pool_queue_frame( source->pool, texture, content, system_relative_time() );
    return TRUE;
}

static void source_free( struct capture_source *source )
{
    free_buffers( source );
    if (source->mem_dc) DeleteDC( source->mem_dc );
    frame_pool_release( source->pool );
    CloseHandle( source->stop );
    if (source->thread) CloseHandle( source->thread );
    free( source );
}

static DWORD WINAPI source_thread( void *arg )
{
    struct capture_source *source = arg;
    DWORD last_change = GetTickCount(), interval = 0;
    BOOL owed = TRUE, alive = TRUE;

    SetThreadDescription( GetCurrentThread(), L"wine_graphicscapture_source" );
    TRACE( "source %p started.\n", source );

    while (WaitForSingleObject( source->stop, interval ) == WAIT_TIMEOUT)
    {
        int width = 0, height = 0;

        if (alive && !(alive = grab( source, &width, &height ))) TRACE( "the item of source %p is gone.\n", source );
        if (!alive)
        {
            interval = INFINITE;
            continue;
        }
        if (width > 0 && height > 0 && source->bits && changed( source ))
        {
            owed = TRUE;
            last_change = GetTickCount();
        }
        if (owed && source->bits) owed = !make_frame( source );
        interval = GetTickCount() - last_change < IDLE_AFTER_MS ? ACTIVE_INTERVAL_MS : IDLE_INTERVAL_MS;
    }

    TRACE( "source %p stopped.\n", source );
    if (ReadAcquire( &source->detached )) source_free( source );
    return 0;
}

HRESULT capture_source_start( struct frame_pool *pool, struct capture_item *item, BOOL cursor, struct capture_source **out )
{
    struct capture_source *source;

    *out = NULL;
    if (!(source = calloc( 1, sizeof(*source) ))) return E_OUTOFMEMORY;
    source->pool = pool;
    source->item = item;
    if (!(source->stop = CreateEventW( NULL, TRUE, FALSE, NULL )) || !(source->mem_dc = CreateCompatibleDC( NULL )))
    {
        if (source->stop) CloseHandle( source->stop );
        free( source );
        return E_OUTOFMEMORY;
    }
    frame_pool_add_ref( pool );
    if (!(source->thread = CreateThread( NULL, 0, source_thread, source, 0, &source->thread_id )))
    {
        source_free( source );
        return HRESULT_FROM_WIN32( GetLastError() );
    }
    *out = source;
    return S_OK;
}

/* the item must stay alive until this returns; called from the source's own thread (a FrameArrived handler closing its
 * session), the thread frees the source when it leaves */
void capture_source_stop( struct capture_source *source )
{
    if (GetCurrentThreadId() == source->thread_id)
    {
        WriteRelease( &source->detached, 1 );
        SetEvent( source->stop );
        return;
    }
    SetEvent( source->stop );
    WaitForSingleObject( source->thread, INFINITE );
    source_free( source );
}
