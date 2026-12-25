/* The pictures of a MediaPlayer for the XAML framework (WineExplorer)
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

#ifndef __WINE_WEX_MEDIA_FRAMES_H
#define __WINE_WEX_MEDIA_FRAMES_H

/* On Windows a MediaPlayerElement gets the player's surface from the composition. The XAML framework here draws by itself: it asks the player for
 * this private interface and copies each new picture. The application does not see it, unlike the frame server mode of IMediaPlayer5.
 *
 * CopyFrame: a new picture has come since *time (0 at first): S_OK, 32 bits a pixel (BGRX), top down, *time is its time; S_FALSE: none.
 * width and height are those of the session (NaturalVideoWidth, NaturalVideoHeight), otherwise E_INVALIDARG. On any thread with COM. */

#include "unknwn.h"

DEFINE_GUID( IID_IWexMediaPlayerFrames, 0x5b1f3d0e, 0x8a6c, 0x4e0b, 0x9d, 0x4f, 0x57, 0x65, 0x78, 0x46, 0x72, 0x61 );

typedef struct IWexMediaPlayerFrames IWexMediaPlayerFrames;
typedef struct IWexMediaPlayerFramesVtbl
{
    HRESULT (WINAPI *QueryInterface)( IWexMediaPlayerFrames *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( IWexMediaPlayerFrames *iface );
    ULONG (WINAPI *Release)( IWexMediaPlayerFrames *iface );
    HRESULT (WINAPI *CopyFrame)( IWexMediaPlayerFrames *iface, BYTE *bits, UINT32 stride, UINT32 width, UINT32 height, INT64 *time );
} IWexMediaPlayerFramesVtbl;
struct IWexMediaPlayerFrames { const IWexMediaPlayerFramesVtbl *lpVtbl; };

#endif /* __WINE_WEX_MEDIA_FRAMES_H */
