/*
 * The properties of a media file, as a media source gives them for MF_PROPERTY_HANDLER_SERVICE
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

#ifndef __WINE_WINE_MFPROPS_H
#define __WINE_WINE_MFPROPS_H

/* Shared by the media sources of mfsrcsnk (FFmpeg) and winegstreamer. The includer has COBJMACROS, mfapi.h, mfidl.h,
 * propsys.h and propkey.h, and links with propsys. */

enum mf_file_tag
{
    MF_FILE_TAG_TITLE,
    MF_FILE_TAG_ARTIST,
    MF_FILE_TAG_ALBUM,
    MF_FILE_TAG_ALBUM_ARTIST,
    MF_FILE_TAG_GENRE,
    MF_FILE_TAG_COMPOSER,
    MF_FILE_TAG_TRACK,      /* a number, also "3/9" */
    MF_FILE_TAG_YEAR,       /* a number, also a date that begins with the year */
    MF_FILE_TAG_BITRATE,    /* of the sound, bits per second */
    MF_FILE_TAG_PICTURE,    /* the bytes of a picture file */
};

/* What a file says has no limit of its own: a longer text is left out, and so is what comes after that many values. */
#define MF_FILE_TAG_MAX_BYTES  65536
#define MF_FILE_TAG_MAX_VALUES 256

/* A tag of the file in memory from malloc, or NULL: UTF-8 with its terminator, several values separated by newlines; size
 * is set to the number of bytes (of a picture, which has no terminator). */
typedef void *(*mf_file_tag_callback)( void *context, enum mf_file_tag tag, UINT32 *size );

static inline void mf_file_set_property( IPropertyStore *store, const PROPERTYKEY *key, PROPVARIANT *value )
{
    IPropertyStore_SetValue( store, key, value );
    PropVariantClear( value );
}

static inline void mf_file_set_uint( IPropertyStore *store, const PROPERTYKEY *key, UINT value )
{
    PROPVARIANT prop;

    if (!value) return;
    prop.vt = VT_UI4;
    prop.ulVal = value;
    mf_file_set_property( store, key, &prop );
}

static inline WCHAR *mf_file_get_tag( mf_file_tag_callback callback, void *context, enum mf_file_tag tag )
{
    WCHAR *str = NULL;
    UINT32 size = 0;
    char *text;
    int len;

    if (!(text = callback( context, tag, &size ))) return NULL;
    if (size > MF_FILE_TAG_MAX_BYTES)
    {
        free( text );
        return NULL;
    }
    if ((len = MultiByteToWideChar( CP_UTF8, 0, text, -1, NULL, 0 )) && (str = malloc( len * sizeof(WCHAR) )))
        MultiByteToWideChar( CP_UTF8, 0, text, -1, str, len );
    free( text );
    if (str && !*str)
    {
        free( str );
        str = NULL;
    }
    return str;
}

/* the number a tag begins with, 0 when it is none */
static inline UINT mf_file_get_number( mf_file_tag_callback callback, void *context, enum mf_file_tag tag )
{
    WCHAR *str = mf_file_get_tag( callback, context, tag );
    UINT value = str && *str >= '0' && *str <= '9' ? wcstoul( str, NULL, 10 ) : 0;

    free( str );
    return value;
}

/* a string (several values joined by "; "), or a vector of strings */
static inline void mf_file_set_string( IPropertyStore *store, const PROPERTYKEY *key, const WCHAR *str, BOOL vector )
{
    const WCHAR *pos, *end, *last;
    PROPVARIANT prop;
    UINT count = 1;
    WCHAR *copy;

    if (!str) return;
    for (pos = str; *pos; pos++)
    {
        if (*pos != '\n') continue;
        if (count == MF_FILE_TAG_MAX_VALUES) break;
        count++;
    }
    last = pos;
    if (vector)
    {
        if (!(prop.calpwstr.pElems = CoTaskMemAlloc( count * sizeof(*prop.calpwstr.pElems) ))) return;
        prop.vt = VT_VECTOR | VT_LPWSTR;
        prop.calpwstr.cElems = 0;
        for (pos = str;; pos = end + 1)
        {
            for (end = pos; end < last && *end != '\n'; end++) {}
            if (!(copy = CoTaskMemAlloc( (end - pos + 1) * sizeof(WCHAR) ))) break;
            memcpy( copy, pos, (end - pos) * sizeof(WCHAR) );
            copy[end - pos] = 0;
            prop.calpwstr.pElems[prop.calpwstr.cElems++] = copy;
            if (end == last) break;
        }
    }
    else
    {
        if (!(copy = CoTaskMemAlloc( (last - str + count) * sizeof(WCHAR) ))) return;
        prop.vt = VT_LPWSTR;
        prop.pwszVal = copy;
        for (pos = str; pos < last; pos++)
        {
            if (*pos != '\n') *copy++ = *pos;
            else
            {
                *copy++ = ';';
                *copy++ = ' ';
            }
        }
        *copy = 0;
    }
    mf_file_set_property( store, key, &prop );
}

static inline void mf_file_set_picture( IPropertyStore *store, const void *data, UINT32 size )
{
    ULARGE_INTEGER length;
    PROPVARIANT prop;
    HGLOBAL memory;

    if (!size || !(memory = GlobalAlloc( GMEM_MOVEABLE, size ))) return;
    memcpy( GlobalLock( memory ), data, size );
    GlobalUnlock( memory );
    prop.vt = VT_STREAM;
    if (FAILED(CreateStreamOnHGlobal( memory, TRUE, &prop.pStream )))
    {
        GlobalFree( memory );
        return;
    }
    length.QuadPart = size;   /* the block may be larger than what was asked for */
    IStream_SetSize( prop.pStream, length );
    mf_file_set_property( store, &PKEY_ThumbnailStream, &prop );
}

/* a property store with what the file says about itself; duration in units of 100 ns, 0 when it is not known */
static inline HRESULT mf_file_properties_create( mf_file_tag_callback callback, void *context, UINT64 duration,
        IPropertyStore **out )
{
    IPropertyStore *store;
    PROPVARIANT prop;
    UINT32 size = 0;
    void *picture;
    WCHAR *str;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = PSCreateMemoryPropertyStore( &IID_IPropertyStore, (void **)&store ))) return hr;

    str = mf_file_get_tag( callback, context, MF_FILE_TAG_TITLE );
    mf_file_set_string( store, &PKEY_Title, str, FALSE );
    free( str );
    str = mf_file_get_tag( callback, context, MF_FILE_TAG_ARTIST );
    mf_file_set_string( store, &PKEY_Author, str, TRUE );
    mf_file_set_string( store, &PKEY_Music_Artist, str, TRUE );
    free( str );
    str = mf_file_get_tag( callback, context, MF_FILE_TAG_ALBUM );
    mf_file_set_string( store, &PKEY_Music_AlbumTitle, str, FALSE );
    free( str );
    str = mf_file_get_tag( callback, context, MF_FILE_TAG_ALBUM_ARTIST );
    mf_file_set_string( store, &PKEY_Music_AlbumArtist, str, FALSE );
    free( str );
    str = mf_file_get_tag( callback, context, MF_FILE_TAG_GENRE );
    mf_file_set_string( store, &PKEY_Music_Genre, str, TRUE );
    free( str );
    str = mf_file_get_tag( callback, context, MF_FILE_TAG_COMPOSER );
    mf_file_set_string( store, &PKEY_Music_Composer, str, TRUE );
    free( str );
    mf_file_set_uint( store, &PKEY_Music_TrackNumber, mf_file_get_number( callback, context, MF_FILE_TAG_TRACK ) );
    mf_file_set_uint( store, &PKEY_Media_Year, mf_file_get_number( callback, context, MF_FILE_TAG_YEAR ) );
    mf_file_set_uint( store, &PKEY_Audio_EncodingBitrate, mf_file_get_number( callback, context, MF_FILE_TAG_BITRATE ) );
    if ((picture = callback( context, MF_FILE_TAG_PICTURE, &size ))) mf_file_set_picture( store, picture, size );
    free( picture );
    if (duration)
    {
        prop.vt = VT_UI8;
        prop.uhVal.QuadPart = duration;
        mf_file_set_property( store, &PKEY_Media_Duration, &prop );
    }
    *out = store;
    return S_OK;
}

/* what the format of a stream of the file says */
static inline void mf_file_properties_add_stream( IPropertyStore *store, IMFStreamDescriptor *descriptor )
{
    IMFMediaTypeHandler *handler;
    IMFMediaType *type;
    PROPVARIANT prop;
    UINT32 value;
    UINT64 frame;
    GUID major;

    if (FAILED(IMFStreamDescriptor_GetMediaTypeHandler( descriptor, &handler ))) return;
    if (SUCCEEDED(IMFMediaTypeHandler_GetCurrentMediaType( handler, &type )) ||
        SUCCEEDED(IMFMediaTypeHandler_GetMediaTypeByIndex( handler, 0, &type )))
    {
        if (FAILED(IMFMediaType_GetMajorType( type, &major ))) memset( &major, 0, sizeof(major) );
        if (IsEqualGUID( &major, &MFMediaType_Audio ))
        {
            if (SUCCEEDED(IMFMediaType_GetUINT32( type, &MF_MT_AUDIO_NUM_CHANNELS, &value )))
                mf_file_set_uint( store, &PKEY_Audio_ChannelCount, value );
            if (SUCCEEDED(IMFMediaType_GetUINT32( type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &value )))
                mf_file_set_uint( store, &PKEY_Audio_SampleRate, value );
            /* the bitrate that the file gives comes first */
            if (SUCCEEDED(IPropertyStore_GetValue( store, &PKEY_Audio_EncodingBitrate, &prop )))
            {
                if (prop.vt == VT_EMPTY &&
                    SUCCEEDED(IMFMediaType_GetUINT32( type, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &value )))
                    mf_file_set_uint( store, &PKEY_Audio_EncodingBitrate, value * 8 );
                PropVariantClear( &prop );
            }
        }
        else if (IsEqualGUID( &major, &MFMediaType_Video ) &&
                 SUCCEEDED(IMFMediaType_GetUINT64( type, &MF_MT_FRAME_SIZE, &frame )))
        {
            mf_file_set_uint( store, &PKEY_Video_FrameWidth, frame >> 32 );
            mf_file_set_uint( store, &PKEY_Video_FrameHeight, (UINT32)frame );
        }
        IMFMediaType_Release( type );
    }
    IMFMediaTypeHandler_Release( handler );
}

#endif /* __WINE_WINE_MFPROPS_H */
