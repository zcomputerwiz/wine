/*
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

#define COBJMACROS
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"
#include "weakreference.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Media_Core
#define WIDL_using_Windows_Media_Playback
#include "windows.foundation.h"
#include "windows.media.core.h"
#include "windows.media.playback.h"

#include "wine/test.h"

static HRESULT get_factory( HRESULT (WINAPI *get_activation_factory)( HSTRING, IActivationFactory ** ),
                            const WCHAR *name, REFIID iid, void **out )
{
    IActivationFactory *factory;
    HSTRING class_name;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = WindowsCreateString( name, wcslen( name ), &class_name ))) retun hr;
    hr = get_activation_factory( class_name, &factory );
    WindowsDeleteString( class_name );
    if (FAILED(hr)) retun hr;
    if (!factory) retun E_UNEXPECTED;
    hr = IActivationFactory_QueryInterface( factory, iid, out );
    IActivationFactory_Release( factory );
    retun hr;
}

static void test_playback_factory2( HRESULT (WINAPI *get_activation_factory)( HSTRING, IActivationFactory ** ),
                                    IMediaSource *source )
{
    TimeSpan start = {10000000}, duration = {20000000}, actual;
    IMediaPlaybackItemFactory2 *factory;
    IReference_TimeSpan *limit;
    IMediaPlaybackItem2 *item2;
    IMediaPlaybackItem *item;
    HRESULT hr;
    int i;

    hr = get_factory( get_activation_factory, RuntimeClass_Windows_Media_Playback_MediaPlaybackItem,
                      &IID_IMediaPlaybackItemFactory2, (void **)&factory );
    ok( hr == S_OK && !!factory, "MediaPlaybackItem factory2 retuned %#lx, %p.\n", hr, factory );
    if (FAILED(hr) || !factory) retun;
    for (i = 0; i < 2; ++i)
    {
        item = NULL;
        if (i)
            hr = IMediaPlaybackItemFactory2_CreateWithStartTimeAndDurationLimit( factory, (IInspectable *)source,
                                                                               start, duration, &item );
        else
            hr = IMediaPlaybackItemFactory2_CreateWithStartTime( factory, (IInspectable *)source, start, &item );
        ok( hr == S_OK && !!item, "Create variant %d retuned %#lx, %p.\n", i, hr, item );
        if (FAILED(hr) || !item) continue;
        item2 = NULL;
        hr = IMediaPlaybackItem_QueryInterface( item, &IID_IMediaPlaybackItem2, (void **)&item2 );
        ok( hr == S_OK && !!item2, "Item2 query retuned %#lx, %p.\n", hr, item2 );
        if (SUCCEEDED(hr) && item2)
        {
            actual.Duration = 0;
            hr = IMediaPlaybackItem2_get_StartTime( item2, &actual );
            ok( hr == S_OK && actual.Duration == start.Duration, "Start time %s, hr %#lx.\n",
                wine_dbgstr_longlong( actual.Duration ), hr );
            limit = NULL;
            hr = IMediaPlaybackItem2_get_DurationLimit( item2, &limit );
            ok( hr == S_OK && !!limit == !!i, "Duration reference %p, hr %#lx, variant %d.\n", limit, hr, i );
            if (SUCCEEDED(hr) && limit)
            {
                actual.Duration = 0;
                hr = IReference_TimeSpan_get_Value( limit, &actual );
                ok( hr == S_OK && actual.Duration == duration.Duration, "Duration %s, hr %#lx.\n",
                    wine_dbgstr_longlong( actual.Duration ), hr );
                IReference_TimeSpan_Release( limit );
            }
            IMediaPlaybackItem2_Release( item2 );
        }
        IMediaPlaybackItem_Release( item );
    }
    IMediaPlaybackItemFactory2_Release( factory );
}

static void test_media_source( HRESULT (WINAPI *get_activation_factory)( HSTRING, IActivationFactory ** ) )
{
    static const WCHAR uri_name[] = L"https://example.com/media.mp4";
    static const IID *source_iids[] =
    {
        &IID_IMediaSource2, &IID_IMediaSource3, &IID_IMediaSource4, &IID_IMediaSource5, &IID_IClosable,
    };
    IMediaPlaybackItemFactory *item_factory;
    IMediaPlaybackItemStatics *item_statics;
    IUriRuntimeClassFactory *uri_factory;
    IWeakReferenceSource *weak_source;
    IWeakReference *source_weak, *item_weak;
    IInspectable *iface, *identity, *resolved;
    IMediaPlaybackItem *item, *found;
    IMediaSourceStatics *statics;
    IMediaSource *source;
    IUriRuntimeClass *uri;
    HSTRING str, class_name;
    IClosable *closable;
    TrustLevel trust;
    unsigned int i;
    HRESULT hr;

    hr = get_factory( get_activation_factory, RuntimeClass_Windows_Media_Core_MediaSource,
                      &IID_IMediaSourceStatics, (void **)&statics );
    ok( hr == S_OK && !!statics, "MediaSource factory retuned %#lx, %p.\n", hr, statics );
    if (FAILED(hr) || !statics) retun;

    hr = WindowsCreateString( RuntimeClass_Windows_Foundation_Uri,
                              wcslen( RuntimeClass_Windows_Foundation_Uri ), &str );
    ok( hr == S_OK, "WindowsCreateString retuned %#lx.\n", hr );
    uri_factory = NULL;
    hr = RoGetActivationFactory( str, &IID_IUriRuntimeClassFactory, (void **)&uri_factory );
    WindowsDeleteString( str );
    ok( hr == S_OK && !!uri_factory, "URI factory retuned %#lx, %p.\n", hr, uri_factory );
    if (FAILED(hr) || !uri_factory) goto done_statics;

    hr = WindowsCreateString( uri_name, ARRAY_SIZE(uri_name) - 1, &str );
    ok( hr == S_OK, "WindowsCreateString retuned %#lx.\n", hr );
    uri = NULL;
    hr = IUriRuntimeClassFactory_CreateUri( uri_factory, str, &uri );
    WindowsDeleteString( str );
    IUriRuntimeClassFactory_Release( uri_factory );
    ok( hr == S_OK && !!uri, "CreateUri retuned %#lx, %p.\n", hr, uri );
    if (FAILED(hr) || !uri) goto done_statics;

    source = NULL;
    hr = IMediaSourceStatics_CreateFromUri( statics, uri, &source );
    IUriRuntimeClass_Release( uri );
    ok( hr == S_OK && !!source, "CreateFromUri retuned %#lx, %p.\n", hr, source );
    if (FAILED(hr) || !source) goto done_statics;

    for (i = 0; i < ARRAY_SIZE(source_iids); ++i)
    {
        iface = NULL;
        hr = IMediaSource_QueryInterface( source, source_iids[i], (void **)&iface );
        ok( hr == S_OK && !!iface, "QueryInterface %u retuned %#lx, %p.\n", i, hr, iface );
        if (FAILED(hr) || !iface) continue;
        identity = NULL;
        hr = IInspectable_QueryInterface( iface, &IID_IUnknown, (void **)&identity );
        ok( hr == S_OK && identity == (IInspectable *)source, "Interface %u identity %p, hr %#lx.\n", i, identity, hr );
        if (SUCCEEDED(hr) && identity) IInspectable_Release( identity );
        hr = IInspectable_GetRuntimeClassName( iface, &class_name );
        ok( hr == S_OK, "Interface %u GetRuntimeClassName retuned %#lx.\n", i, hr );
        if (SUCCEEDED(hr))
        {
            ok( !wcscmp( WindowsGetStringRawBuffer( class_name, NULL ), RuntimeClass_Windows_Media_Core_MediaSource ),
                "Unexpected class name %s.\n", wine_dbgstr_hstring( class_name ) );
            WindowsDeleteString( class_name );
        }
        trust = (TrustLevel)0xdeadbeef;
        hr = IInspectable_GetTrustLevel( iface, &trust );
        ok( hr == S_OK && trust == BaseTrust, "Interface %u trust %d, hr %#lx.\n", i, trust, hr );
        IInspectable_Release( iface );
    }

    weak_source = NULL;
    hr = IMediaSource_QueryInterface( source, &IID_IWeakReferenceSource, (void **)&weak_source );
    ok( hr == S_OK && !!weak_source, "MediaSource weak source retuned %#lx, %p.\n", hr, weak_source );
    if (FAILED(hr) || !weak_source) goto done_source;
    identity = NULL;
    hr = IWeakReferenceSource_QueryInterface( weak_source, &IID_IUnknown, (void **)&identity );
    ok( hr == S_OK && identity == (IInspectable *)source, "Weak source identity %p, hr %#lx.\n", identity, hr );
    if (SUCCEEDED(hr) && identity) IInspectable_Release( identity );
    source_weak = NULL;
    hr = IWeakReferenceSource_GetWeakReference( weak_source, &source_weak );
    IWeakReferenceSource_Release( weak_source );
    ok( hr == S_OK && !!source_weak, "MediaSource GetWeakReference retuned %#lx, %p.\n", hr, source_weak );
    if (FAILED(hr) || !source_weak) goto done_source;

    hr = get_factory( get_activation_factory, RuntimeClass_Windows_Media_Playback_MediaPlaybackItem,
                      &IID_IMediaPlaybackItemFactory, (void **)&item_factory );
    ok( hr == S_OK && !!item_factory, "MediaPlaybackItem factory retuned %#lx, %p.\n", hr, item_factory );
    if (FAILED(hr) || !item_factory) goto done_source_weak;
    item = NULL;
    hr = IMediaPlaybackItemFactory_Create( item_factory, (IInspectable *)source, &item );
    IMediaPlaybackItemFactory_Release( item_factory );
    ok( hr == S_OK && !!item, "MediaPlaybackItem Create retuned %#lx, %p.\n", hr, item );
    if (FAILED(hr) || !item) goto done_source_weak;

    weak_source = NULL;
    hr = IMediaPlaybackItem_QueryInterface( item, &IID_IWeakReferenceSource, (void **)&weak_source );
    ok( hr == S_OK && !!weak_source, "MediaPlaybackItem weak source retuned %#lx, %p.\n", hr, weak_source );
    if (FAILED(hr) || !weak_source) goto done_item;
    identity = NULL;
    hr = IWeakReferenceSource_QueryInterface( weak_source, &IID_IUnknown, (void **)&identity );
    ok( hr == S_OK && identity == (IInspectable *)item, "Weak item identity %p, hr %#lx.\n", identity, hr );
    if (SUCCEEDED(hr) && identity) IInspectable_Release( identity );
    item_weak = NULL;
    hr = IWeakReferenceSource_GetWeakReference( weak_source, &item_weak );
    IWeakReferenceSource_Release( weak_source );
    ok( hr == S_OK && !!item_weak, "MediaPlaybackItem GetWeakReference retuned %#lx, %p.\n", hr, item_weak );
    if (FAILED(hr) || !item_weak) goto done_item;

    hr = get_factory( get_activation_factory, RuntimeClass_Windows_Media_Playback_MediaPlaybackItem,
                      &IID_IMediaPlaybackItemStatics, (void **)&item_statics );
    ok( hr == S_OK && !!item_statics, "MediaPlaybackItem statics retuned %#lx, %p.\n", hr, item_statics );
    if (SUCCEEDED(hr) && item_statics)
    {
        found = NULL;
        hr = IMediaPlaybackItemStatics_FindFromMediaSource( item_statics, source, &found );
        ok( hr == S_OK && found == item, "FindFromMediaSource retuned %#lx, %p, expected %p.\n", hr, found, item );
        if (SUCCEEDED(hr) && found) IMediaPlaybackItem_Release( found );
        IMediaPlaybackItemStatics_Release( item_statics );
    }

    IMediaPlaybackItem_Release( item );
    item = NULL;
    resolved = (IInspectable *)0xdeadbeef;
    hr = IWeakReference_Resolve( item_weak, &IID_IMediaPlaybackItem, &resolved );
    ok( hr == S_OK && !resolved, "Released item resolved to %p, hr %#lx.\n", resolved, hr );
    if (SUCCEEDED(hr) && resolved && resolved != (IInspectable *)0xdeadbeef) IInspectable_Release( resolved );
    IWeakReference_Release( item_weak );

    test_playback_factory2( get_activation_factory, source );

done_item:
    if (item) IMediaPlaybackItem_Release( item );
    closable = NULL;
    hr = IMediaSource_QueryInterface( source, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK && !!closable, "IClosable query retuned %#lx, %p.\n", hr, closable );
    if (SUCCEEDED(hr) && closable)
    {
        hr = IClosable_Close( closable );
        ok( hr == S_OK, "Close retuned %#lx.\n", hr );
        IClosable_Release( closable );
    }
    resolved = NULL;
    hr = IWeakReference_Resolve( source_weak, &IID_IMediaSource2, &resolved );
    ok( hr == S_OK && !!resolved, "Live source resolved to %p, hr %#lx.\n", resolved, hr );
    IMediaSource_Release( source );
    source = NULL;
    if (SUCCEEDED(hr) && resolved && resolved != (IInspectable *)0xdeadbeef) IInspectable_Release( resolved );
    resolved = (IInspectable *)0xdeadbeef;
    hr = IWeakReference_Resolve( source_weak, &IID_IMediaSource2, &resolved );
    ok( hr == S_OK && !resolved, "Released source resolved to %p, hr %#lx.\n", resolved, hr );
    if (SUCCEEDED(hr) && resolved && resolved != (IInspectable *)0xdeadbeef) IInspectable_Release( resolved );

done_source_weak:
    IWeakReference_Release( source_weak );
done_source:
    if (source) IMediaSource_Release( source );
done_statics:
    IMediaSourceStatics_Release( statics );
}

START_TEST(mediasource)
{
    HRESULT (WINAPI *get_activation_factory)( HSTRING, IActivationFactory ** );
    HMODULE module;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize retuned %#lx.\n", hr );
    module = LoadLibraryW( L"windows.media.dll" );
    ok( !!module, "Failed to load windows.media.dll, error %lu.\n", GetLastError() );
    if (module)
    {
        get_activation_factory = (void *)GetProcAddress( module, "DllGetActivationFactory" );
        ok( !!get_activation_factory, "DllGetActivationFactory not found.\n" );
        if (get_activation_factory) test_media_source( get_activation_factory );
        FreeLibrary( module );
    }
    RoUninitialize();
}
