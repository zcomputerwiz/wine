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

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Media_MediaProperties
#include "windows.media.mediaproperties.h"

#include "wine/test.h"

#define TEST_GUID( name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8 ) \
    static const GUID name = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }

TEST_GUID( test_MF_MT_MAJOR_TYPE, 0x48eba18e, 0xf8c9, 0x4687, 0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f );
TEST_GUID( test_MF_MT_SUBTYPE, 0xf7e34c9a, 0x42e8, 0x4714, 0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5 );
TEST_GUID( test_MF_MT_FRAME_SIZE, 0x1652c33d, 0xd6b2, 0x4012, 0xb8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xa3, 0x7d );
TEST_GUID( test_MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 0x1aab75c8, 0xcfef, 0x451c, 0xab, 0x95, 0xac, 0x03, 0x4b, 0x8e, 0x17, 0x31 );
TEST_GUID( test_MF_TRANSCODE_CONTAINERTYPE, 0x150ff23f, 0x4abc, 0x478b, 0xac, 0x4f, 0xe1, 0x91, 0x6f, 0xba, 0x1c, 0xca );
TEST_GUID( test_MFMediaType_Audio, 0x73647561, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 );
TEST_GUID( test_MFMediaType_Video, 0x73646976, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 );
TEST_GUID( test_MFVideoFormat_NV12, 0x3231564e, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 );
TEST_GUID( test_MFTranscodeContainerType_MPEG4, 0xdc6cd05d, 0xb9d0, 0x40ef, 0xbd, 0x35, 0xfa, 0x62, 0x2c, 0x1a, 0xb2, 0x8a );

#define check_interface( obj, iid, exp ) check_interface_( __LINE__, obj, iid, exp )
static void check_interface_( unsigned int line, void *obj, const IID *iid, BOOL supported )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr, expected_hr;

    expected_hr = supported ? S_OK : E_NOINTERFACE;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_( __FILE__, line )( hr == expected_hr, "Got hr %#lx, expected %#lx.\n", hr, expected_hr );
    if (SUCCEEDED(hr))
        IUnknown_Release( unk );
}

static void *get_factory( const WCHAR *name, const IID *iid )
{
    IActivationFactory *factory;
    void *statics = NULL;
    HSTRING str;
    HRESULT hr;

    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK, "%s: got hr %#lx.\n", debugstr_w( name ), hr );
    if (FAILED(hr)) return NULL;

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    /* only the profile's factory is agile */
    check_interface( factory, &IID_IAgileObject, !wcscmp( name, RuntimeClass_Windows_Media_MediaProperties_MediaEncodingProfile ) );

    if (IsEqualGUID( iid, &IID_IActivationFactory )) return factory;
    hr = IActivationFactory_QueryInterface( factory, iid, &statics );
    ok( hr == S_OK, "%s: got hr %#lx.\n", debugstr_w( name ), hr );
    IActivationFactory_Release( factory );
    return statics;
}

#define check_hstring( str, exp ) check_hstring_( __LINE__, str, exp )
static void check_hstring_( unsigned int line, HSTRING str, const WCHAR *expected )
{
    const WCHAR *buffer = WindowsGetStringRawBuffer( str, NULL );
    ok_( __FILE__, line )( !wcscmp( buffer, expected ), "got %s, expected %s.\n", debugstr_w( buffer ), debugstr_w( expected ) );
    WindowsDeleteString( str );
}

#define check_type_subtype( props, type, subtype ) check_type_subtype_( __LINE__, (IInspectable *)(props), type, subtype )
static void check_type_subtype_( unsigned int line, IInspectable *iface, const WCHAR *type, const WCHAR *subtype )
{
    IMediaEncodingProperties *props;
    HSTRING str;
    HRESULT hr;

    hr = IInspectable_QueryInterface( iface, &IID_IMediaEncodingProperties, (void **)&props );
    ok_( __FILE__, line )( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaEncodingProperties_get_Type( props, &str );
    ok_( __FILE__, line )( hr == S_OK, "got hr %#lx.\n", hr );
    check_hstring_( line, str, type );
    hr = IMediaEncodingProperties_get_Subtype( props, &str );
    ok_( __FILE__, line )( hr == S_OK, "got hr %#lx.\n", hr );
    check_hstring_( line, str, subtype );
    IMediaEncodingProperties_Release( props );
}

static IMap_GUID_IInspectable *get_properties( void *iface )
{
    IMediaEncodingProperties *props;
    IMap_GUID_IInspectable *map;
    HRESULT hr;

    hr = IInspectable_QueryInterface( (IInspectable *)iface, &IID_IMediaEncodingProperties, (void **)&props );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaEncodingProperties_get_Properties( props, &map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaEncodingProperties_Release( props );
    return map;
}

#define check_property_count( iface, exp ) check_property_count_( __LINE__, iface, exp )
static void check_property_count_( unsigned int line, void *iface, UINT32 expected )
{
    IMap_GUID_IInspectable *map = get_properties( iface );
    UINT32 size = 0;
    HRESULT hr;

    hr = IMap_GUID_IInspectable_get_Size( map, &size );
    ok_( __FILE__, line )( hr == S_OK, "got hr %#lx.\n", hr );
    ok_( __FILE__, line )( size == expected, "got %u properties, expected %u.\n", size, expected );
    IMap_GUID_IInspectable_Release( map );
}

#define check_guid_property( iface, key, exp ) check_guid_property_( __LINE__, iface, key, exp )
static void check_guid_property_( unsigned int line, void *iface, const GUID *key, const GUID *expected )
{
    IMap_GUID_IInspectable *map = get_properties( iface );
    IPropertyValue *value;
    IInspectable *inspectable;
    GUID guid = {0};
    HRESULT hr;

    hr = IMap_GUID_IInspectable_Lookup( map, *key, &inspectable );
    ok_( __FILE__, line )( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IInspectable_QueryInterface( inspectable, &IID_IPropertyValue, (void **)&value );
        ok_( __FILE__, line )( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IPropertyValue_GetGuid( value, &guid );
        ok_( __FILE__, line )( hr == S_OK, "got hr %#lx.\n", hr );
        ok_( __FILE__, line )( IsEqualGUID( &guid, expected ), "got %s.\n", debugstr_guid( &guid ) );
        IPropertyValue_Release( value );
        IInspectable_Release( inspectable );
    }
    IMap_GUID_IInspectable_Release( map );
}

#define check_video( video, w, h, rate, fn, fd, pn, pd ) check_video_( __LINE__, video, w, h, rate, fn, fd, pn, pd )
static void check_video_( unsigned int line, IVideoEncodingProperties *video, UINT32 width, UINT32 height, UINT32 bitrate,
                          UINT32 fps_num, UINT32 fps_den, UINT32 par_num, UINT32 par_den )
{
    UINT32 value, num, den;
    IMediaRatio *ratio;
    HRESULT hr;

    hr = IVideoEncodingProperties_get_Width( video, &value );
    ok_( __FILE__, line )( hr == S_OK && value == width, "got hr %#lx, width %u.\n", hr, value );
    hr = IVideoEncodingProperties_get_Height( video, &value );
    ok_( __FILE__, line )( hr == S_OK && value == height, "got hr %#lx, height %u.\n", hr, value );
    hr = IVideoEncodingProperties_get_Bitrate( video, &value );
    ok_( __FILE__, line )( hr == S_OK && value == bitrate, "got hr %#lx, bitrate %u.\n", hr, value );
    hr = IVideoEncodingProperties_get_FrameRate( video, &ratio );
    ok_( __FILE__, line )( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaRatio_get_Numerator( ratio, &num );
    IMediaRatio_get_Denominator( ratio, &den );
    ok_( __FILE__, line )( num == fps_num && den == fps_den, "got frame rate %u/%u.\n", num, den );
    IMediaRatio_Release( ratio );
    hr = IVideoEncodingProperties_get_PixelAspectRatio( video, &ratio );
    ok_( __FILE__, line )( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaRatio_get_Numerator( ratio, &num );
    IMediaRatio_get_Denominator( ratio, &den );
    ok_( __FILE__, line )( num == par_num && den == par_den, "got pixel aspect ratio %u/%u.\n", num, den );
    IMediaRatio_Release( ratio );
}

#define check_audio( audio, r, c, b, br ) check_audio_( __LINE__, audio, r, c, b, br )
static void check_audio_( unsigned int line, IAudioEncodingProperties *audio, UINT32 rate, UINT32 channels, UINT32 bits,
                          UINT32 bitrate )
{
    UINT32 value;
    HRESULT hr;

    hr = IAudioEncodingProperties_get_SampleRate( audio, &value );
    ok_( __FILE__, line )( hr == S_OK && value == rate, "got hr %#lx, rate %u.\n", hr, value );
    hr = IAudioEncodingProperties_get_ChannelCount( audio, &value );
    ok_( __FILE__, line )( hr == S_OK && value == channels, "got hr %#lx, channels %u.\n", hr, value );
    hr = IAudioEncodingProperties_get_BitsPerSample( audio, &value );
    ok_( __FILE__, line )( hr == S_OK && value == bits, "got hr %#lx, bits %u.\n", hr, value );
    hr = IAudioEncodingProperties_get_Bitrate( audio, &value );
    ok_( __FILE__, line )( hr == S_OK && value == bitrate, "got hr %#lx, bitrate %u.\n", hr, value );
}

static HRESULT put_subtype( void *iface, const WCHAR *name )
{
    IMediaEncodingProperties *props;
    HSTRING str;
    HRESULT hr;

    IInspectable_QueryInterface( (IInspectable *)iface, &IID_IMediaEncodingProperties, (void **)&props );
    WindowsCreateString( name, wcslen( name ), &str );
    hr = IMediaEncodingProperties_put_Subtype( props, str );
    WindowsDeleteString( str );
    IMediaEncodingProperties_Release( props );
    return hr;
}

static void test_MediaEncodingProfile(void)
{
    IActivationFactory *factory;
    IMediaEncodingProfile *profile;
    IAudioEncodingProperties *audio;
    IVideoEncodingProperties *video, *video2, *video3;
    IContainerEncodingProperties *container;
    IMediaRatio *ratio, *ratio2;
    UINT32 value;
    HSTRING str;
    HRESULT hr;

    factory = get_factory( RuntimeClass_Windows_Media_MediaProperties_MediaEncodingProfile, &IID_IActivationFactory );
    if (!factory) return;
    check_interface( factory, &IID_IMediaEncodingProfileStatics, TRUE );
    check_interface( factory, &IID_IMediaEncodingProfileStatics2, TRUE );
    check_interface( factory, &IID_IMediaEncodingProfileStatics3, TRUE );

    hr = IActivationFactory_ActivateInstance( factory, (IInspectable **)&profile );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    check_interface( profile, &IID_IAgileObject, TRUE );
    hr = IMediaEncodingProfile_GetRuntimeClassName( profile, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_hstring( str, RuntimeClass_Windows_Media_MediaProperties_MediaEncodingProfile );

    /* a new profile has empty streams of each kind */
    hr = IMediaEncodingProfile_get_Audio( profile, &audio );
    ok( hr == S_OK && audio, "got hr %#lx, audio %p.\n", hr, audio );
    check_type_subtype( audio, L"Audio", L"" );
    check_property_count( audio, 1 );
    check_guid_property( audio, &test_MF_MT_MAJOR_TYPE, &test_MFMediaType_Audio );
    check_interface( audio, &IID_IAudioEncodingPropertiesWithFormatUserData, TRUE );
    check_interface( audio, &IID_IVideoEncodingProperties, FALSE );
    check_audio( audio, 0, 0, 0, 0 );
    IAudioEncodingProperties_Release( audio );

    hr = IMediaEncodingProfile_get_Video( profile, &video );
    ok( hr == S_OK && video, "got hr %#lx, video %p.\n", hr, video );
    check_type_subtype( video, L"Video", L"" );
    check_property_count( video, 2 );
    check_guid_property( video, &test_MF_MT_MAJOR_TYPE, &test_MFMediaType_Video );
    check_interface( video, &IID_IVideoEncodingProperties2, TRUE );
    check_interface( video, &IID_IAudioEncodingProperties, FALSE );
    check_video( video, 0, 0, 0, 0, 0, 0, 0 );
    hr = IMediaEncodingProfile_get_Video( profile, &video2 );
    ok( hr == S_OK && video2 == video, "got hr %#lx, video %p, %p.\n", hr, video2, video );
    IVideoEncodingProperties_Release( video2 );
    IVideoEncodingProperties_Release( video );

    hr = IMediaEncodingProfile_get_Container( profile, &container );
    ok( hr == S_OK && container, "got hr %#lx, container %p.\n", hr, container );
    check_type_subtype( container, L"Container", L"" );
    check_property_count( container, 1 );
    IContainerEncodingProperties_Release( container );

    /* frame rate and aspect ratio objects are new each time, and write through */
    factory = get_factory( RuntimeClass_Windows_Media_MediaProperties_VideoEncodingProperties, &IID_IActivationFactory );
    hr = IActivationFactory_ActivateInstance( factory, (IInspectable **)&video );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    hr = IVideoEncodingProperties_get_FrameRate( video, &ratio );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVideoEncodingProperties_get_FrameRate( video, &ratio2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( ratio != ratio2, "got the same ratio twice.\n" );
    hr = IMediaRatio_put_Numerator( ratio, 25 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaRatio_get_Numerator( ratio2, &value );
    ok( hr == S_OK && value == 25, "got hr %#lx, numerator %u.\n", hr, value );
    IMediaRatio_Release( ratio2 );
    IMediaRatio_Release( ratio );
    hr = IVideoEncodingProperties_put_Width( video, 640 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_property_count( video, 4 );
    check_video( video, 640, 0, 0, 25, 0, 0, 0 );

    /* the profile keeps a copy of the stream it is given */
    hr = IMediaEncodingProfile_put_Video( profile, video );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaEncodingProfile_get_Video( profile, &video2 );
    ok( hr == S_OK && video2 != video, "got hr %#lx, video %p, %p.\n", hr, video2, video );
    hr = IVideoEncodingProperties_put_Width( video, 320 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_video( video2, 640, 0, 0, 25, 0, 0, 0 );
    hr = IVideoEncodingProperties_put_Width( video2, 100 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaEncodingProfile_get_Video( profile, &video3 );
    ok( hr == S_OK && video3 == video2, "got hr %#lx, video %p, %p.\n", hr, video3, video2 );
    check_video( video3, 100, 0, 0, 25, 0, 0, 0 );
    IVideoEncodingProperties_Release( video3 );
    IVideoEncodingProperties_Release( video2 );
    IVideoEncodingProperties_Release( video );

    hr = IMediaEncodingProfile_put_Video( profile, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaEncodingProfile_get_Video( profile, &video );
    ok( hr == S_OK && !video, "got hr %#lx, video %p.\n", hr, video );
    hr = IMediaEncodingProfile_put_Audio( profile, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMediaEncodingProfile_get_Audio( profile, &audio );
    ok( hr == S_OK && !audio, "got hr %#lx, audio %p.\n", hr, audio );

    IMediaEncodingProfile_Release( profile );
}

static void test_subtypes(void)
{
    IActivationFactory *factory;
    IVideoEncodingProperties *video;
    IAudioEncodingProperties *audio;
    IContainerEncodingProperties *container;
    UINT32 value;
    HRESULT hr;

    factory = get_factory( RuntimeClass_Windows_Media_MediaProperties_VideoEncodingProperties, &IID_IActivationFactory );
    if (!factory) return;
    IActivationFactory_ActivateInstance( factory, (IInspectable **)&video );
    IActivationFactory_Release( factory );

    hr = put_subtype( video, L"XYZW" );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    check_type_subtype( video, L"Video", L"" );
    hr = put_subtype( video, L"nv12" );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( video, L"Video", L"NV12" );
    check_guid_property( video, &test_MF_MT_SUBTYPE, &test_MFVideoFormat_NV12 );
    check_property_count( video, 3 );
    hr = put_subtype( video, L"{01020304-0506-0708-090a-0b0c0d0e0f10}" );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( video, L"Video", L"{01020304-0506-0708-090A-0B0C0D0E0F10}" );
    hr = put_subtype( video, L"AAC" );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = put_subtype( video, L"" );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( video, L"Video", L"" );
    IVideoEncodingProperties_Release( video );

    factory = get_factory( RuntimeClass_Windows_Media_MediaProperties_AudioEncodingProperties, &IID_IActivationFactory );
    IActivationFactory_ActivateInstance( factory, (IInspectable **)&audio );
    IActivationFactory_Release( factory );
    hr = put_subtype( audio, L"ADTS" );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( audio, L"Audio", L"AACADTS" );
    hr = put_subtype( audio, L"FLOAT" );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( audio, L"Audio", L"Float" );
    hr = put_subtype( audio, L"H264" );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IAudioEncodingProperties_put_Bitrate( audio, 64000 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAudioEncodingProperties_get_Bitrate( audio, &value );
    ok( hr == S_OK && value == 64000, "got hr %#lx, bitrate %u.\n", hr, value );
    IAudioEncodingProperties_Release( audio );

    factory = get_factory( RuntimeClass_Windows_Media_MediaProperties_ContainerEncodingProperties, &IID_IActivationFactory );
    IActivationFactory_ActivateInstance( factory, (IInspectable **)&container );
    IActivationFactory_Release( factory );
    hr = put_subtype( container, L"MPEG4" );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_property_count( container, 2 );
    check_guid_property( container, &test_MF_TRANSCODE_CONTAINERTYPE, &test_MFTranscodeContainerType_MPEG4 );
    hr = put_subtype( container, L"{01020304-0506-0708-090a-0b0c0d0e0f10}" );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( container, L"Container", L"Unknown" );
    hr = put_subtype( container, L"NV12" );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    IContainerEncodingProperties_Release( container );
}

static void test_profile_statics(void)
{
    static const struct
    {
        VideoEncodingQuality quality;
        UINT32 width, height, bitrate, hevc_bitrate, fps_num, fps_den, par_num, par_den, audio_rate, audio_bitrate;
    }
    tests[] =
    {
        { VideoEncodingQuality_HD1080p, 1920, 1080, 18000000, 15000000, 30, 1, 1, 1, 48000, 192000 },
        { VideoEncodingQuality_HD720p, 1280, 720, 9000000, 7500000, 30, 1, 1, 1, 48000, 192000 },
        { VideoEncodingQuality_Wvga, 800, 480, 4500000, 3800000, 30, 1, 1, 1, 44100, 128000 },
        { VideoEncodingQuality_Ntsc, 720, 480, 3000000, 2500000, 30000, 1001, 10, 11, 44100, 128000 },
        { VideoEncodingQuality_Pal, 720, 576, 3000000, 2500000, 25, 1, 12, 11, 44100, 128000 },
        { VideoEncodingQuality_Vga, 640, 480, 3000000, 2500000, 30, 1, 1, 1, 44100, 128000 },
        { VideoEncodingQuality_Qvga, 320, 240, 750000, 630000, 15, 1, 1, 1, 44100, 96000 },
        { VideoEncodingQuality_Uhd2160p, 3840, 2160, 36000000, 30000000, 30, 1, 1, 1, 48000, 192000 },
        { VideoEncodingQuality_Uhd4320p, 7680, 4320, 72000000, 60000000, 30, 1, 1, 1, 48000, 192000 },
    };
    IMediaEncodingProfileStatics *statics;
    IMediaEncodingProfileStatics3 *statics3;
    IMediaEncodingProfile *profile;
    IAudioEncodingProperties *audio;
    IVideoEncodingProperties *video;
    IVideoEncodingProperties2 *video2;
    IContainerEncodingProperties *container;
    unsigned int i;
    INT32 id;
    HRESULT hr;

    statics = get_factory( RuntimeClass_Windows_Media_MediaProperties_MediaEncodingProfile, &IID_IMediaEncodingProfileStatics );
    if (!statics) return;
    hr = IMediaEncodingProfileStatics_QueryInterface( statics, &IID_IMediaEncodingProfileStatics3, (void **)&statics3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "quality %d", tests[i].quality );

        hr = IMediaEncodingProfileStatics_CreateMp4( statics, tests[i].quality, &profile );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IMediaEncodingProfile_get_Video( profile, &video );
        check_type_subtype( video, L"Video", L"H264" );
        check_video( video, tests[i].width, tests[i].height, tests[i].bitrate, tests[i].fps_num, tests[i].fps_den,
                     tests[i].par_num, tests[i].par_den );
        check_property_count( video, 8 );
        IVideoEncodingProperties_QueryInterface( video, &IID_IVideoEncodingProperties2, (void **)&video2 );
        hr = IVideoEncodingProperties2_get_ProfileId( video2, &id );
        ok( hr == S_OK && id == 77, "got hr %#lx, profile %d.\n", hr, id );
        IVideoEncodingProperties2_Release( video2 );
        IVideoEncodingProperties_Release( video );
        IMediaEncodingProfile_get_Audio( profile, &audio );
        check_type_subtype( audio, L"Audio", L"AAC" );
        check_audio( audio, tests[i].audio_rate, 2, 16, tests[i].audio_bitrate );
        check_property_count( audio, 6 );
        IAudioEncodingProperties_Release( audio );
        IMediaEncodingProfile_get_Container( profile, &container );
        check_type_subtype( container, L"Container", L"MPEG4" );
        check_property_count( container, 2 );
        IContainerEncodingProperties_Release( container );
        IMediaEncodingProfile_Release( profile );

        hr = IMediaEncodingProfileStatics3_CreateHevc( statics3, tests[i].quality, &profile );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IMediaEncodingProfile_get_Video( profile, &video );
        check_type_subtype( video, L"Video", L"HEVC" );
        check_video( video, tests[i].width, tests[i].height, tests[i].hevc_bitrate, tests[i].fps_num, tests[i].fps_den,
                     tests[i].par_num, tests[i].par_den );
        IVideoEncodingProperties_Release( video );
        IMediaEncodingProfile_Release( profile );

        winetest_pop_context();
    }

    hr = IMediaEncodingProfileStatics_CreateMp4( statics, VideoEncodingQuality_Auto, &profile );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaEncodingProfile_get_Video( profile, &video );
    check_type_subtype( video, L"Video", L"H264" );
    check_video( video, 0, 0, 0, 0, 0, 0, 0 );
    check_property_count( video, 4 );
    IVideoEncodingProperties_Release( video );
    IMediaEncodingProfile_get_Audio( profile, &audio );
    check_type_subtype( audio, L"Audio", L"AAC" );
    check_audio( audio, 0, 0, 0, 0 );
    check_property_count( audio, 3 );
    IAudioEncodingProperties_Release( audio );
    IMediaEncodingProfile_Release( profile );

    profile = (void *)0xdeadbeef;
    hr = IMediaEncodingProfileStatics_CreateMp4( statics, 99, &profile );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    hr = IMediaEncodingProfileStatics_CreateM4a( statics, AudioEncodingQuality_High, &profile );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaEncodingProfile_get_Video( profile, &video );
    ok( !video, "got video %p.\n", video );
    IMediaEncodingProfile_get_Audio( profile, &audio );
    check_type_subtype( audio, L"Audio", L"AAC" );
    check_audio( audio, 48000, 2, 16, 192000 );
    IAudioEncodingProperties_Release( audio );
    IMediaEncodingProfile_get_Container( profile, &container );
    check_type_subtype( container, L"Container", L"MPEG4" );
    IContainerEncodingProperties_Release( container );
    IMediaEncodingProfile_Release( profile );

    hr = IMediaEncodingProfileStatics_CreateMp3( statics, AudioEncodingQuality_Medium, &profile );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaEncodingProfile_get_Audio( profile, &audio );
    check_type_subtype( audio, L"Audio", L"MP3" );
    check_audio( audio, 44100, 2, 0, 128000 );
    check_property_count( audio, 5 );
    IAudioEncodingProperties_Release( audio );
    IMediaEncodingProfile_get_Container( profile, &container );
    check_type_subtype( container, L"Container", L"MP3" );
    IContainerEncodingProperties_Release( container );
    IMediaEncodingProfile_Release( profile );

    hr = IMediaEncodingProfileStatics_CreateM4a( statics, AudioEncodingQuality_Low, &profile );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IMediaEncodingProfile_get_Audio( profile, &audio );
    check_audio( audio, 44100, 2, 16, 96000 );
    IAudioEncodingProperties_Release( audio );
    IMediaEncodingProfile_Release( profile );

    hr = IMediaEncodingProfileStatics_CreateM4a( statics, 4, &profile );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    IMediaEncodingProfileStatics3_Release( statics3 );
    IMediaEncodingProfileStatics_Release( statics );
}

static void test_stream_statics(void)
{
    IAudioEncodingPropertiesStatics *audio_statics;
    IVideoEncodingPropertiesStatics *video_statics;
    IVideoEncodingPropertiesStatics2 *video_statics2;
    IAudioEncodingProperties *audio;
    IVideoEncodingProperties *video;
    IVideoEncodingProperties2 *video2;
    HSTRING str;
    INT32 id;
    HRESULT hr;

    audio_statics = get_factory( RuntimeClass_Windows_Media_MediaProperties_AudioEncodingProperties,
                                 &IID_IAudioEncodingPropertiesStatics );
    if (!audio_statics) return;
    hr = IAudioEncodingPropertiesStatics_CreateAac( audio_statics, 48000, 2, 192000, &audio );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( audio, L"Audio", L"AAC" );
    check_audio( audio, 48000, 2, 16, 192000 );
    IAudioEncodingProperties_Release( audio );
    hr = IAudioEncodingPropertiesStatics_CreateAacAdts( audio_statics, 44100, 2, 128000, &audio );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( audio, L"Audio", L"AAC" );
    check_audio( audio, 44100, 2, 16, 128000 );
    IAudioEncodingProperties_Release( audio );
    hr = IAudioEncodingPropertiesStatics_CreatePcm( audio_statics, 44100, 2, 16, &audio );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( audio, L"Audio", L"PCM" );
    check_audio( audio, 44100, 2, 16, 1411200 );
    IAudioEncodingProperties_Release( audio );
    hr = IAudioEncodingPropertiesStatics_CreateMp3( audio_statics, 44100, 2, 128000, &audio );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( audio, L"Audio", L"MP3" );
    check_audio( audio, 44100, 2, 0, 128000 );
    IAudioEncodingProperties_Release( audio );
    IAudioEncodingPropertiesStatics_Release( audio_statics );

    video_statics = get_factory( RuntimeClass_Windows_Media_MediaProperties_VideoEncodingProperties,
                                 &IID_IVideoEncodingPropertiesStatics );
    hr = IVideoEncodingPropertiesStatics_CreateH264( video_statics, &video );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( video, L"Video", L"H264ES" );
    check_property_count( video, 4 );
    IVideoEncodingProperties_QueryInterface( video, &IID_IVideoEncodingProperties2, (void **)&video2 );
    hr = IVideoEncodingProperties2_get_ProfileId( video2, &id );
    ok( hr == S_OK && id == 77, "got hr %#lx, profile %d.\n", hr, id );
    hr = IVideoEncodingProperties2_put_ProfileId( video2, 100 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVideoEncodingProperties2_get_ProfileId( video2, &id );
    ok( hr == S_OK && id == 100, "got hr %#lx, profile %d.\n", hr, id );
    IVideoEncodingProperties2_Release( video2 );
    IVideoEncodingProperties_Release( video );

    hr = IVideoEncodingPropertiesStatics_CreateMpeg2( video_statics, &video );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( video, L"Video", L"MPEG2" );
    IVideoEncodingProperties_Release( video );

    WindowsCreateString( L"NV12", 4, &str );
    hr = IVideoEncodingPropertiesStatics_CreateUncompressed( video_statics, str, 640, 480, &video );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( video, L"Video", L"NV12" );
    check_video( video, 640, 480, 0, 0, 0, 0, 0 );
    check_property_count( video, 6 );
    IVideoEncodingProperties_Release( video );
    video = (void *)0xdeadbeef;
    hr = IVideoEncodingPropertiesStatics_CreateUncompressed( video_statics, NULL, 1, 1, &video );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    hr = IVideoEncodingPropertiesStatics_QueryInterface( video_statics, &IID_IVideoEncodingPropertiesStatics2, (void **)&video_statics2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVideoEncodingPropertiesStatics2_CreateHevc( video_statics2, &video );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_type_subtype( video, L"Video", L"HEVCES" );
    IVideoEncodingProperties_QueryInterface( video, &IID_IVideoEncodingProperties2, (void **)&video2 );
    hr = IVideoEncodingProperties2_get_ProfileId( video2, &id );
    ok( hr == S_OK && id == 1, "got hr %#lx, profile %d.\n", hr, id );
    IVideoEncodingProperties2_Release( video2 );
    IVideoEncodingProperties_Release( video );
    IVideoEncodingPropertiesStatics2_Release( video_statics2 );
    IVideoEncodingPropertiesStatics_Release( video_statics );
}

static void test_property_set(void)
{
    IIterable_IKeyValuePair_GUID_IInspectable *iterable;
    IIterator_IKeyValuePair_GUID_IInspectable *iterator;
    IKeyValuePair_GUID_IInspectable *pair;
    IAudioEncodingPropertiesStatics *statics;
    IAudioEncodingProperties *audio;
    IMap_GUID_IInspectable *map;
    IInspectable *value;
    UINT32 size, count = 0;
    boolean has_current, found;
    GUID key;
    HRESULT hr;

    statics = get_factory( RuntimeClass_Windows_Media_MediaProperties_AudioEncodingProperties,
                           &IID_IAudioEncodingPropertiesStatics );
    if (!statics) return;
    hr = IAudioEncodingPropertiesStatics_CreateAac( statics, 48000, 2, 192000, &audio );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAudioEncodingPropertiesStatics_Release( statics );

    map = get_properties( audio );
    hr = IMap_GUID_IInspectable_get_Size( map, &size );
    ok( hr == S_OK && size, "got hr %#lx, size %u.\n", hr, size );
    hr = IMap_GUID_IInspectable_HasKey( map, test_MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &found );
    ok( hr == S_OK && found, "got hr %#lx, found %d.\n", hr, found );
    hr = IMap_GUID_IInspectable_Lookup( map, test_MF_MT_FRAME_SIZE, &value );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );

    hr = IMap_GUID_IInspectable_QueryInterface( map, &IID_IIterable_IKeyValuePair_GUID_IInspectable, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterable_IKeyValuePair_GUID_IInspectable_First( iterable, &iterator );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterator_IKeyValuePair_GUID_IInspectable_get_HasCurrent( iterator, &has_current );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    while (has_current)
    {
        hr = IIterator_IKeyValuePair_GUID_IInspectable_get_Current( iterator, &pair );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IKeyValuePair_GUID_IInspectable_get_Key( pair, &key );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IKeyValuePair_GUID_IInspectable_get_Value( pair, &value );
        ok( hr == S_OK && value, "got hr %#lx.\n", hr );
        IInspectable_Release( value );
        IKeyValuePair_GUID_IInspectable_Release( pair );
        count++;
        hr = IIterator_IKeyValuePair_GUID_IInspectable_MoveNext( iterator, &has_current );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    ok( count == size, "iterated %u of %u.\n", count, size );
    IIterator_IKeyValuePair_GUID_IInspectable_Release( iterator );
    IIterable_IKeyValuePair_GUID_IInspectable_Release( iterable );

    /* the typed properties read the set */
    hr = IMap_GUID_IInspectable_Remove( map, test_MF_MT_AUDIO_AVG_BYTES_PER_SECOND );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_audio( audio, 48000, 2, 16, 0 );
    hr = IMap_GUID_IInspectable_Remove( map, test_MF_MT_AUDIO_AVG_BYTES_PER_SECOND );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    IMap_GUID_IInspectable_Release( map );
    IAudioEncodingProperties_Release( audio );
}

START_TEST(mediaprops)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_MediaEncodingProfile();
    test_subtypes();
    test_profile_statics();
    test_stream_statics();
    test_property_set();

    RoUninitialize();
}
