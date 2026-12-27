/* StoreConfiguration.FilterUnsupportedSystemFeaturesAsync: what of a list this system has
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

#include <stdio.h>

#include "private.h"

#include "d3d11.h"
#include "d3d12.h"
#include "dxgi.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(store);

#define WINRT_VECTOR_UINT32
#include "wine/winrt_vector.h"
#define WINRT_ASYNC_VALUE
#include "wine/winrt_async.h"

#define FEATURE_NAME L"Windows.ApplicationModel.Store.Preview.StoreSystemFeature"

static BOOL has_architecture( WORD architecture )
{
    SYSTEM_INFO info;

    /* only its own, as on Windows: x86 is not in the list on x64 */
    GetNativeSystemInfo( &info );
    return info.wProcessorArchitecture == architecture;
}

/* A part of the memory never reaches the system, so 7.6 GB are the 8 GB of the label. */
static BOOL has_size( UINT64 size, UINT64 megabytes )
{
    return size >= (megabytes << 20) / 8 * 7;
}

static BOOL has_memory( UINT64 megabytes )
{
    MEMORYSTATUSEX status = {.dwLength = sizeof(status)};
    return GlobalMemoryStatusEx( &status ) && has_size( status.ullTotalPhys, megabytes );
}

/* What the graphics hardware can do does not change while the program runs, and each question makes a device: once. */
static UINT64 video_memory;
static D3D_FEATURE_LEVEL d3d11_level, d3d12_level; /* 0: none */

static BOOL CALLBACK init_video_memory( INIT_ONCE *once, void *param, void **context )
{
    DXGI_ADAPTER_DESC1 desc;
    IDXGIFactory1 *factory;
    IDXGIAdapter1 *adapter;
    UINT i;

    if (FAILED(CreateDXGIFactory1( &IID_IDXGIFactory1, (void **)&factory ))) return TRUE;
    for (i = 0; IDXGIFactory1_EnumAdapters1( factory, i, &adapter ) == S_OK; ++i)
    {
        if (SUCCEEDED(IDXGIAdapter1_GetDesc1( adapter, &desc )) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            video_memory = max( video_memory, desc.DedicatedVideoMemory );
        IDXGIAdapter1_Release( adapter );
    }
    IDXGIFactory1_Release( factory );
    return TRUE;
}

static BOOL CALLBACK init_d3d11_level( INIT_ONCE *once, void *param, void **context )
{
    static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_1 };

    if (FAILED(D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, levels, ARRAY_SIZE(levels), D3D11_SDK_VERSION,
                                  NULL, &d3d11_level, NULL )))
        d3d11_level = 0;
    return TRUE;
}

static BOOL CALLBACK init_d3d12_level( INIT_ONCE *once, void *param, void **context )
{
    static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_12_0 };
    D3D12_FEATURE_DATA_FEATURE_LEVELS data = {.NumFeatureLevels = ARRAY_SIZE(levels), .pFeatureLevelsRequested = levels};
    ID3D12Device *device;

    if (FAILED(D3D12CreateDevice( NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&device ))) return TRUE;
    d3d12_level = D3D_FEATURE_LEVEL_11_0;
    if (SUCCEEDED(ID3D12Device_CheckFeatureSupport( device, D3D12_FEATURE_FEATURE_LEVELS, &data, sizeof(data) )))
        d3d12_level = data.MaxSupportedFeatureLevel;
    ID3D12Device_Release( device );
    return TRUE;
}

static BOOL has_video_memory( UINT64 megabytes )
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce( &once, init_video_memory, NULL, NULL );
    return has_size( video_memory, megabytes );
}

static BOOL has_d3d11( D3D_FEATURE_LEVEL level )
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce( &once, init_d3d11_level, NULL, NULL );
    return d3d11_level >= level;
}

static BOOL has_d3d12( D3D_FEATURE_LEVEL level )
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce( &once, init_d3d12_level, NULL, NULL );
    return d3d12_level >= level;
}

static BOOL has_feature( StoreSystemFeature feature )
{
    switch (feature)
    {
    case StoreSystemFeature_ArchitectureX86:   return has_architecture( PROCESSOR_ARCHITECTURE_INTEL );
    case StoreSystemFeature_ArchitectureX64:   return has_architecture( PROCESSOR_ARCHITECTURE_AMD64 );
    case StoreSystemFeature_ArchitectureArm:   return has_architecture( PROCESSOR_ARCHITECTURE_ARM );
    case StoreSystemFeature_ArchitectureArm64: return has_architecture( PROCESSOR_ARCHITECTURE_ARM64 );
    case StoreSystemFeature_DirectX9:          return has_d3d11( D3D_FEATURE_LEVEL_9_1 );
    case StoreSystemFeature_DirectX10:         return has_d3d11( D3D_FEATURE_LEVEL_10_0 );
    case StoreSystemFeature_DirectX11:         return has_d3d11( D3D_FEATURE_LEVEL_11_0 );
    case StoreSystemFeature_D3D12HardwareFL11: return has_d3d12( D3D_FEATURE_LEVEL_11_0 );
    case StoreSystemFeature_D3D12HardwareFL12: return has_d3d12( D3D_FEATURE_LEVEL_12_0 );
    case StoreSystemFeature_Memory300MB:       return has_memory( 300 );
    case StoreSystemFeature_Memory750MB:       return has_memory( 750 );
    case StoreSystemFeature_Memory1GB:         return has_memory( 1024 );
    case StoreSystemFeature_Memory2GB:         return has_memory( 2 * 1024 );
    case StoreSystemFeature_Memory4GB:         return has_memory( 4 * 1024 );
    case StoreSystemFeature_Memory6GB:         return has_memory( 6 * 1024 );
    case StoreSystemFeature_Memory8GB:         return has_memory( 8 * 1024 );
    case StoreSystemFeature_Memory12GB:        return has_memory( 12 * 1024 );
    case StoreSystemFeature_Memory16GB:        return has_memory( 16 * 1024 );
    case StoreSystemFeature_Memory20GB:        return has_memory( 20 * 1024 );
    case StoreSystemFeature_VideoMemory1GB:    return has_video_memory( 1024 );
    case StoreSystemFeature_VideoMemory2GB:    return has_video_memory( 2 * 1024 );
    case StoreSystemFeature_VideoMemory4GB:    return has_video_memory( 4 * 1024 );
    case StoreSystemFeature_VideoMemory6GB:    return has_video_memory( 6 * 1024 );
    /* Cameras, sensors, hover, NFC and the resolutions of phones: Wine has no answer for them, and Windows leaves
     * them out on a computer without them. */
    default: return FALSE;
    }
}

/* The features of the list that the system has, in its order and as often as they are in it. Values that are none of the
 * enumeration are passed over; when nothing else is in the list, that is an error of the operation. */
static HRESULT filter_features( IIterable_StoreSystemFeature *features, UINT32 **values, UINT32 *count )
{
    IIterator_StoreSystemFeature *iterator;
    UINT32 known = 0, capacity = 0, *grown;
    StoreSystemFeature feature;
    boolean more;
    HRESULT hr;

    if (!features) return E_INVALIDARG;
    if (FAILED(hr = IIterable_StoreSystemFeature_First( features, &iterator ))) return hr;
    for (hr = IIterator_StoreSystemFeature_get_HasCurrent( iterator, &more ); SUCCEEDED(hr) && more;
         hr = IIterator_StoreSystemFeature_MoveNext( iterator, &more ))
    {
        if (FAILED(hr = IIterator_StoreSystemFeature_get_Current( iterator, &feature ))) break;
        if ((UINT32)feature > StoreSystemFeature_ArchitectureArm64)
        {
            FIXME( "unknown feature %u.\n", feature );
            continue;
        }
        ++known;
        if (!has_feature( feature ))
        {
            TRACE( "%u is not there.\n", feature );
            continue;
        }
        if (*count == capacity)
        {
            capacity = max( 8, capacity * 2 );
            if (!(grown = realloc( *values, capacity * sizeof(**values) )))
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            *values = grown;
        }
        (*values)[(*count)++] = feature;
    }
    IIterator_StoreSystemFeature_Release( iterator );
    TRACE( "hr %#lx, %u of %u known features are there; Direct3D 11 %#x, 12 %#x, video memory %I64u.\n", hr, *count, known,
           d3d11_level, d3d12_level, video_memory );
    if (FAILED(hr)) return hr;
    return known ? S_OK : E_INVALIDARG;
}

HRESULT filter_system_features_async( IIterable_StoreSystemFeature *features,
                                      IAsyncOperation_IVectorView_StoreSystemFeature **operation )
{
    static const struct winrt_vector_iids iids =
    {
        .iterable = &IID_IIterable_StoreSystemFeature,
        .iterator = &IID_IIterator_StoreSystemFeature,
        .view = &IID_IVectorView_StoreSystemFeature,
        .type = FEATURE_NAME,
    };
    UINT32 *values = NULL, count = 0;
    IUnknown *view = NULL;
    HRESULT hr;

    if (SUCCEEDED(hr = filter_features( features, &values, &count )))
        hr = winrt_vector_view_u32_create( &iids, values, count, (void **)&view );
    free( values );
    hr = winrt_completed_op_value_create( &IID_IAsyncOperation_IVectorView_StoreSystemFeature,
                                          L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<" FEATURE_NAME L">>",
                                          FALSE, NULL, view, hr, (void **)operation );
    if (view) IUnknown_Release( view );
    return hr;
}
