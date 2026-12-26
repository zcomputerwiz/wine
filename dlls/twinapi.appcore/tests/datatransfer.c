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

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"

#define COBJMACROS
#include "winstring.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_ApplicationModel_DataTransfer
#include "windows.applicationmodel.datatransfer.h"
#include "ole2.h"
#include "shcore.h"
#include "weakreference.h"

#include "wine/test.h"

static void *get_factory( const WCHAR *class_name, REFIID iid )
{
    HSTRING str;
    void *factory = NULL;
    HRESULT hr;

    WindowsCreateString( class_name, wcslen( class_name ), &str );
    hr = RoGetActivationFactory( str, iid, &factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "%s: got hr %#lx.\n", debugstr_w( class_name ), hr );
    return factory;
}

static HSTRING hstr( const WCHAR *str )
{
    HSTRING ret;
    WindowsCreateString( str, wcslen( str ), &ret );
    return ret;
}

static void check_string( HSTRING value, const WCHAR *expected, const char *what )
{
    ok( !wcscmp( WindowsGetStringRawBuffer( value, NULL ), expected ), "%s: got %s.\n", what,
        debugstr_w( WindowsGetStringRawBuffer( value, NULL ) ) );
    WindowsDeleteString( value );
}

/* takes the only reference to object: its weak reference resolves to it, and to NULL once it is released */
static void check_weak_reference( IActivationFactory *factory, IInspectable *object, const char *what )
{
    IWeakReferenceSource *source;
    IWeakReference *weak, *other;
    IUnknown *identity, *actual;
    IInspectable *resolved;
    HRESULT hr;

    source = (void *)0xdeadbeef;
    hr = IActivationFactory_QueryInterface( factory, &IID_IWeakReferenceSource, (void **)&source );
    ok( hr == E_NOINTERFACE && !source, "%s: factory returned %#lx, %p.\n", what, hr, source );
    if (SUCCEEDED(hr) && source) IWeakReferenceSource_Release( source );

    hr = IInspectable_QueryInterface( object, &IID_IWeakReferenceSource, (void **)&source );
    ok( hr == S_OK, "%s: got hr %#lx.\n", what, hr );
    if (FAILED( hr ))
    {
        IInspectable_Release( object );
        return;
    }
    hr = IInspectable_QueryInterface( object, &IID_IUnknown, (void **)&identity );
    ok( hr == S_OK, "%s: got hr %#lx.\n", what, hr );
    hr = IWeakReferenceSource_QueryInterface( source, &IID_IUnknown, (void **)&actual );
    ok( hr == S_OK && actual == identity, "%s: got hr %#lx, %p, expected %p.\n", what, hr, actual, identity );
    if (SUCCEEDED(hr)) IUnknown_Release( actual );
    IUnknown_Release( identity );
    hr = IWeakReferenceSource_GetWeakReference( source, &weak );
    ok( hr == S_OK && !!weak, "%s: got hr %#lx, %p.\n", what, hr, weak );
    if (FAILED(hr) || !weak)
    {
        IWeakReferenceSource_Release( source );
        IInspectable_Release( object );
        return;
    }
    hr = IWeakReferenceSource_GetWeakReference( source, &other );
    ok( hr == S_OK && other == weak, "%s: got hr %#lx, %p, expected %p.\n", what, hr, other, weak );
    if (SUCCEEDED(hr) && other) IWeakReference_Release( other );
    IWeakReferenceSource_Release( source );
    hr = IWeakReference_Resolve( weak, &IID_IInspectable, &resolved );
    ok( hr == S_OK && resolved == object, "%s: got hr %#lx, %p.\n", what, hr, resolved );
    IInspectable_Release( object );
    if (SUCCEEDED(hr) && resolved)
    {
        hr = IWeakReference_Resolve( weak, &IID_IUnknown, (IInspectable **)&actual );
        ok( hr == S_OK && actual == identity, "%s: got hr %#lx, %p, expected %p.\n", what, hr, actual, identity );
        if (SUCCEEDED(hr) && actual) IUnknown_Release( actual );
        IInspectable_Release( resolved );
    }
    resolved = (IInspectable *)0xdeadbeef;
    hr = IWeakReference_Resolve( weak, &IID_IInspectable, &resolved );
    ok( hr == S_OK && !resolved, "%s: got hr %#lx, %p.\n", what, hr, resolved );
    IWeakReference_Release( weak );
}

static void test_StandardDataFormats(void)
{
    IStandardDataFormatsStatics *statics;
    IStandardDataFormatsStatics2 *statics2;
    IStandardDataFormatsStatics3 *statics3;
    IActivationFactory *factory;
    HSTRING value;
    HRESULT hr;

    if (!(factory = get_factory( RuntimeClass_Windows_ApplicationModel_DataTransfer_StandardDataFormats,
                                 &IID_IActivationFactory ))) return;

    hr = IActivationFactory_QueryInterface( factory, &IID_IStandardDataFormatsStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IStandardDataFormatsStatics_get_Text( statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( value, L"Text", "Text" );
    hr = IStandardDataFormatsStatics_get_Html( statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( value, L"HTML Format", "Html" );
    hr = IStandardDataFormatsStatics_get_Rtf( statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( value, L"Rich Text Format", "Rtf" );
    hr = IStandardDataFormatsStatics_get_Uri( statics, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( value, L"UniformResourceLocatorW", "Uri" );
    IStandardDataFormatsStatics_Release( statics );

    hr = IActivationFactory_QueryInterface( factory, &IID_IStandardDataFormatsStatics2, (void **)&statics2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IStandardDataFormatsStatics2_get_ApplicationLink( statics2, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( value, L"ApplicationLink", "ApplicationLink" );
    hr = IStandardDataFormatsStatics2_get_WebLink( statics2, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( value, L"WebLink", "WebLink" );
    IStandardDataFormatsStatics2_Release( statics2 );

    hr = IActivationFactory_QueryInterface( factory, &IID_IStandardDataFormatsStatics3, (void **)&statics3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IStandardDataFormatsStatics3_get_UserActivityJsonArray( statics3, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( value, L"UserActivityJsonArray", "UserActivityJsonArray" );
    IStandardDataFormatsStatics3_Release( statics3 );

    IActivationFactory_Release( factory );
}

static void test_HtmlFormatHelper(void)
{
    static const WCHAR fragment[] = L"<b>caf\x00e9</b>";
    IHtmlFormatHelperStatics *statics;
    HSTRING input, format, result;
    const WCHAR *buffer;
    HRESULT hr;

    if (!(statics = get_factory( RuntimeClass_Windows_ApplicationModel_DataTransfer_HtmlFormatHelper,
                                 &IID_IHtmlFormatHelperStatics ))) return;

    input = hstr( fragment );
    hr = IHtmlFormatHelperStatics_CreateHtmlFormat( statics, input, &format );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    buffer = WindowsGetStringRawBuffer( format, NULL );
    ok( !wcsncmp( buffer, L"Version:1.0\r\nStartHTML:", 23 ), "got %s.\n", debugstr_w( buffer ) );
    ok( !!wcsstr( buffer, L"<!--StartFragment-->" ), "got %s.\n", debugstr_w( buffer ) );
    ok( !!wcsstr( buffer, L"<!--EndFragment-->" ), "got %s.\n", debugstr_w( buffer ) );

    hr = IHtmlFormatHelperStatics_GetStaticFragment( statics, format, &result );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( result, fragment, "fragment" );
    WindowsDeleteString( format );
    WindowsDeleteString( input );

    input = hstr( L"<html><body><!--StartFragment-->x<!--EndFragment--></body></html>" );
    hr = IHtmlFormatHelperStatics_GetStaticFragment( statics, input, &result );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( result, L"x", "marker fragment" );
    WindowsDeleteString( input );

    input = hstr( L"nothing here" );
    hr = IHtmlFormatHelperStatics_GetStaticFragment( statics, input, &result );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    WindowsDeleteString( input );

    IHtmlFormatHelperStatics_Release( statics );
}

static HSTRING get_text( IDataPackageView *view )
{
    IAsyncOperation_HSTRING *operation;
    AsyncStatus status;
    IAsyncInfo *info;
    HSTRING value = NULL;
    HRESULT hr;

    hr = IDataPackageView_GetTextAsync( view, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED( hr )) return NULL;
    hr = IAsyncOperation_HSTRING_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncInfo_get_Status( info, &status );
    ok( hr == S_OK && status == Completed, "got hr %#lx, status %d.\n", hr, status );
    IAsyncInfo_Release( info );
    hr = IAsyncOperation_HSTRING_GetResults( operation, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncOperation_HSTRING_Release( operation );
    return value;
}

static void test_DataPackage(void)
{
    IDataPackagePropertySetView *props_view;
    IDataPackagePropertySet *props;
    IVectorView_HSTRING *formats;
    IDataPackageView *view;
    IActivationFactory *factory;
    IDataPackage *package;
    IInspectable *inspectable;
    HSTRING str, value;
    boolean found;
    UINT32 size;
    HRESULT hr;
    ULONG count;
    IID *iids;

    if (!(factory = get_factory( RuntimeClass_Windows_ApplicationModel_DataTransfer_DataPackage,
                                 &IID_IActivationFactory ))) return;

    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IDataPackage, (void **)&package );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_GetIids( inspectable, &count, &iids );
    ok( hr == S_OK && count == 4, "got hr %#lx, count %lu.\n", hr, count );
    CoTaskMemFree( iids );
    hr = IInspectable_GetRuntimeClassName( inspectable, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( value, L"Windows.ApplicationModel.DataTransfer.DataPackage", "class name" );
    IInspectable_Release( inspectable );

    str = hstr( L"hello" );
    hr = IDataPackage_SetText( package, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    str = hstr( L"<b>hi</b>" );
    hr = IDataPackage_SetHtmlFormat( package, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );

    hr = IDataPackage_GetView( package, &view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    str = hstr( L"text" );
    hr = IDataPackageView_Contains( view, str, &found );
    ok( hr == S_OK && found, "got hr %#lx, found %d.\n", hr, found );
    WindowsDeleteString( str );
    str = hstr( L"Bitmap" );
    hr = IDataPackageView_Contains( view, str, &found );
    ok( hr == S_OK && !found, "got hr %#lx, found %d.\n", hr, found );
    WindowsDeleteString( str );

    check_string( get_text( view ), L"hello", "text" );

    hr = IDataPackageView_get_AvailableFormats( view, &formats );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorView_HSTRING_get_Size( formats, &size );
    ok( hr == S_OK && size == 2, "got hr %#lx, size %u.\n", hr, size );
    hr = IVectorView_HSTRING_GetAt( formats, 0, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( value, L"Text", "format 0" );
    hr = IVectorView_HSTRING_GetAt( formats, 2, &value );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    IVectorView_HSTRING_Release( formats );

    hr = IDataPackage_get_Properties( package, &props );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    str = hstr( L"A title" );
    hr = IDataPackagePropertySet_put_Title( props, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    hr = IDataPackageView_get_Properties( view, &props_view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDataPackagePropertySetView_get_Title( props_view, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( value, L"A title", "title" );
    IDataPackagePropertySetView_Release( props_view );
    IDataPackagePropertySet_Release( props );

    /* SetData refuses a NULL object */
    str = hstr( L"WineNullFormat" );
    hr = IDataPackage_SetData( package, str, NULL );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    hr = IDataPackageView_Contains( view, str, &found );
    ok( hr == S_OK && !found, "got hr %#lx, found %d.\n", hr, found );
    WindowsDeleteString( str );

    IDataPackageView_Release( view );
    IDataPackage_Release( package );

    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_weak_reference( factory, inspectable, "DataPackage" );
    IActivationFactory_Release( factory );
}

static void test_Clipboard(void)
{
    IClipboardStatics *statics;
    IClipboardStatics2 *statics2;
    IDataPackageView *view;
    IDataPackage *package;
    IInspectable *inspectable;
    IActivationFactory *factory;
    HSTRING str, value;
    boolean found, flag;
    HRESULT hr;

    if (!(statics = get_factory( RuntimeClass_Windows_ApplicationModel_DataTransfer_Clipboard,
                                 &IID_IClipboardStatics ))) return;
    hr = IClipboardStatics_QueryInterface( statics, &IID_IClipboardStatics2, (void **)&statics2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    flag = TRUE;
    hr = IClipboardStatics2_IsHistoryEnabled( statics2, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    flag = TRUE;
    hr = IClipboardStatics2_IsRoamingEnabled( statics2, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    IClipboardStatics2_Release( statics2 );

    factory = get_factory( RuntimeClass_Windows_ApplicationModel_DataTransfer_DataPackage, &IID_IActivationFactory );
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_QueryInterface( inspectable, &IID_IDataPackage, (void **)&package );
    IInspectable_Release( inspectable );
    IActivationFactory_Release( factory );

    str = hstr( L"clip \x00e9 text" );
    hr = IDataPackage_SetText( package, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    str = hstr( L"Version:1.0\r\n<b>x</b>" );
    hr = IDataPackage_SetHtmlFormat( package, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );

    hr = IClipboardStatics_SetContent( statics, package );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClipboardStatics_Flush( statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IDataPackage_Release( package );

    hr = IClipboardStatics_GetContent( statics, &view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    str = hstr( L"Text" );
    hr = IDataPackageView_Contains( view, str, &found );
    ok( hr == S_OK && found, "got hr %#lx, found %d.\n", hr, found );
    WindowsDeleteString( str );
    str = hstr( L"HTML Format" );
    hr = IDataPackageView_Contains( view, str, &found );
    ok( hr == S_OK && found, "got hr %#lx, found %d.\n", hr, found );
    WindowsDeleteString( str );
    value = get_text( view );
    check_string( value, L"clip \x00e9 text", "clipboard text" );
    IDataPackageView_Release( view );

    hr = IClipboardStatics_Clear( statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClipboardStatics_GetContent( statics, &view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    str = hstr( L"Text" );
    hr = IDataPackageView_Contains( view, str, &found );
    ok( hr == S_OK && !found, "got hr %#lx, found %d.\n", hr, found );
    WindowsDeleteString( str );
    IDataPackageView_Release( view );

    IClipboardStatics_Release( statics );
}

static void test_ClipboardContentOptions(void)
{
    IVector_HSTRING *roaming, *roaming2, *history;
    IClipboardContentOptions *options;
    IClipboardStatics2 *statics2;
    IActivationFactory *factory;
    IInspectable *inspectable;
    IDataPackage *package;
    IUnknown *unknown;
    TrustLevel trust;
    HSTRING str;
    boolean flag;
    UINT32 size;
    HRESULT hr;

    if (!(factory = get_factory( RuntimeClass_Windows_ApplicationModel_DataTransfer_ClipboardContentOptions,
                                 &IID_IActivationFactory ))) return;
    hr = IActivationFactory_QueryInterface( factory, &IID_IAgileObject, (void **)&unknown );
    ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );

    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IAgileObject, (void **)&unknown );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unknown );
    hr = IInspectable_GetRuntimeClassName( inspectable, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_string( str, L"Windows.ApplicationModel.DataTransfer.ClipboardContentOptions", "class name" );
    hr = IInspectable_GetTrustLevel( inspectable, &trust );
    ok( hr == S_OK && trust == BaseTrust, "got hr %#lx, trust %d.\n", hr, trust );
    hr = IInspectable_QueryInterface( inspectable, &IID_IClipboardContentOptions, (void **)&options );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );

    flag = FALSE;
    hr = IClipboardContentOptions_get_IsRoamable( options, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, flag %d.\n", hr, flag );
    flag = FALSE;
    hr = IClipboardContentOptions_get_IsAllowedInHistory( options, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, flag %d.\n", hr, flag );
    hr = IClipboardContentOptions_put_IsRoamable( options, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClipboardContentOptions_put_IsAllowedInHistory( options, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClipboardContentOptions_get_IsRoamable( options, &flag );
    ok( hr == S_OK && flag == FALSE, "got hr %#lx, flag %d.\n", hr, flag );
    hr = IClipboardContentOptions_get_IsAllowedInHistory( options, &flag );
    ok( hr == S_OK && flag == FALSE, "got hr %#lx, flag %d.\n", hr, flag );
    /* any nonzero value reads back as TRUE */
    hr = IClipboardContentOptions_put_IsRoamable( options, 2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClipboardContentOptions_get_IsRoamable( options, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, flag %d.\n", hr, flag );

    /* each format list is one vector, empty at first, and the same object on every get */
    hr = IClipboardContentOptions_get_RoamingFormats( options, &roaming );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClipboardContentOptions_get_RoamingFormats( options, &roaming2 );
    ok( hr == S_OK && roaming == roaming2, "got hr %#lx, %p, %p.\n", hr, roaming, roaming2 );
    hr = IClipboardContentOptions_get_HistoryFormats( options, &history );
    ok( hr == S_OK && history != roaming, "got hr %#lx, %p.\n", hr, history );
    hr = IVector_HSTRING_get_Size( roaming, &size );
    ok( hr == S_OK && !size, "got hr %#lx, size %u.\n", hr, size );
    hr = IVector_HSTRING_get_Size( history, &size );
    ok( hr == S_OK && !size, "got hr %#lx, size %u.\n", hr, size );
    str = hstr( L"Text" );
    hr = IVector_HSTRING_Append( roaming, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    IVector_HSTRING_Release( roaming );
    IVector_HSTRING_Release( roaming2 );
    hr = IClipboardContentOptions_get_RoamingFormats( options, &roaming );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVector_HSTRING_get_Size( roaming, &size );
    ok( hr == S_OK && size == 1, "got hr %#lx, size %u.\n", hr, size );
    IVector_HSTRING_Release( roaming );
    hr = IVector_HSTRING_get_Size( history, &size );
    ok( hr == S_OK && !size, "got hr %#lx, size %u.\n", hr, size );
    IVector_HSTRING_Release( history );
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_weak_reference( factory, inspectable, "ClipboardContentOptions" );
    IActivationFactory_Release( factory );

    /* the options go to SetContentWithOptions (Snipping Tool copies its snip with them) */
    factory = get_factory( RuntimeClass_Windows_ApplicationModel_DataTransfer_DataPackage, &IID_IActivationFactory );
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_QueryInterface( inspectable, &IID_IDataPackage, (void **)&package );
    IInspectable_Release( inspectable );
    IActivationFactory_Release( factory );
    str = hstr( L"with options" );
    hr = IDataPackage_SetText( package, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    /* Windows refuses the Clipboard statics to this test process (0x8000001d), which test_Clipboard reports */
    str = hstr( RuntimeClass_Windows_ApplicationModel_DataTransfer_Clipboard );
    hr = RoGetActivationFactory( str, &IID_IClipboardStatics2, (void **)&statics2 );
    WindowsDeleteString( str );
    if (SUCCEEDED( hr ))
    {
        flag = FALSE;
        hr = IClipboardStatics2_SetContentWithOptions( statics2, package, options, &flag );
        ok( hr == S_OK && flag == TRUE, "got hr %#lx, flag %d.\n", hr, flag );
        IClipboardStatics2_Release( statics2 );
    }
    IDataPackage_Release( package );
    IClipboardContentOptions_Release( options );
}

/* ---- delayed rendering: a provider is called when another thread or program asks for its format ---- */

/* a 4x3 PNG: pixel (x, y) is blue 10x, green 50y, red 200, alpha 255 */
static const BYTE test_png[] =
{
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x03, 0x08, 0x06, 0x00, 0x00, 0x00, 0xb4, 0xf4, 0xae,
    0xc6, 0x00, 0x00, 0x00, 0x01, 0x73, 0x52, 0x47, 0x42, 0x00, 0xae, 0xce, 0x1c, 0xe9, 0x00, 0x00,
    0x00, 0x04, 0x67, 0x41, 0x4d, 0x41, 0x00, 0x00, 0xb1, 0x8f, 0x0b, 0xfc, 0x61, 0x05, 0x00, 0x00,
    0x00, 0x09, 0x70, 0x48, 0x59, 0x73, 0x00, 0x00, 0x0e, 0xc3, 0x00, 0x00, 0x0e, 0xc3, 0x01, 0xc7,
    0x6f, 0xa8, 0x64, 0x00, 0x00, 0x00, 0x2e, 0x49, 0x44, 0x41, 0x54, 0x18, 0x57, 0x15, 0xc8, 0xb1,
    0x11, 0x00, 0x30, 0x08, 0xc4, 0xb0, 0xaf, 0xa9, 0xa9, 0x19, 0x82, 0x99, 0x18, 0xd6, 0x5b, 0x39,
    0x17, 0x95, 0x0a, 0x89, 0xa4, 0x24, 0x2d, 0x19, 0xc3, 0x46, 0xb6, 0x64, 0x5b, 0xf6, 0xc7, 0x45,
    0xae, 0xe4, 0x5a, 0x6e, 0x7c, 0x4d, 0xed, 0x18, 0x61, 0x46, 0x06, 0x21, 0x7b, 0x00, 0x00, 0x00,
    0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

static const GUID iid_data_provider_handler = {0xe7ecd720, 0xf2f4, 0x4a2d, {0x92, 0x0e, 0x17, 0x0a, 0x2f, 0x48, 0x2a, 0x27}};
static const GUID iid_random_access_stream = {0x905a0fe1, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
static const GUID iid_stream_reference_statics = {0x857309dc, 0x3fbf, 0x4e7d, {0x98, 0x6f, 0xef, 0x3b, 0x1a, 0x07, 0xa9, 0x64}};
static const GUID iid_agile_object = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};

/* an InMemoryRandomAccessStream holding the PNG, at its start */
static IRandomAccessStream *png_stream(void)
{
    IRandomAccessStream *stream = NULL;
    IActivationFactory *factory;
    IInspectable *inspectable;
    LARGE_INTEGER zero = {{ 0 }};
    IStream *com_stream;
    ULONG written;
    HRESULT hr;

    factory = get_factory( L"Windows.Storage.Streams.InMemoryRandomAccessStream", &IID_IActivationFactory );
    if (!factory) return NULL;
    hr = IActivationFactory_ActivateInstance( factory, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    IInspectable_QueryInterface( inspectable, &iid_random_access_stream, (void **)&stream );
    IInspectable_Release( inspectable );
    hr = CreateStreamOverRandomAccessStream( (IUnknown *)stream, &IID_IStream, (void **)&com_stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IStream_Write( com_stream, test_png, sizeof(test_png), &written );
    ok( hr == S_OK && written == sizeof(test_png), "got hr %#lx, %lu written.\n", hr, written );
    IStream_Seek( com_stream, zero, STREAM_SEEK_SET, NULL );
    IStream_Release( com_stream );
    return stream;
}

static IRandomAccessStreamReference *png_reference(void)
{
    IRandomAccessStreamReferenceStatics *statics;
    IRandomAccessStreamReference *reference = NULL;
    IRandomAccessStream *stream;
    HSTRING str;
    HRESULT hr;

    str = hstr( L"Windows.Storage.Streams.RandomAccessStreamReference" );
    hr = RoGetActivationFactory( str, &iid_stream_reference_statics, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED( hr )) return NULL;
    stream = png_stream();
    hr = IRandomAccessStreamReferenceStatics_CreateFromStream( statics, stream, &reference );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IRandomAccessStream_Release( stream );
    IRandomAccessStreamReferenceStatics_Release( statics );
    return reference;
}

/* how a provider answers: with a stream reference, with the stream itself, with the stream half a second later
 * through a deferral, or with a deferral it never completes */
enum provide { PROVIDE_REFERENCE, PROVIDE_STREAM, PROVIDE_LATE, PROVIDE_NEVER };

struct provider
{
    IDataProviderHandler IDataProviderHandler_iface;
    LONG ref;
    enum provide how;
    LONG calls;
    DWORD thread;   /* of the last call */
    IDataProviderDeferral *kept;
};

static inline struct provider *impl_from_IDataProviderHandler( IDataProviderHandler *iface )
{
    return CONTAINING_RECORD( iface, struct provider, IDataProviderHandler_iface );
}

static HRESULT WINAPI provider_QueryInterface( IDataProviderHandler *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &iid_agile_object ) ||
        IsEqualGUID( iid, &iid_data_provider_handler ))
    {
        IDataProviderHandler_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI provider_AddRef( IDataProviderHandler *iface )
{
    return InterlockedIncrement( &impl_from_IDataProviderHandler( iface )->ref );
}

static ULONG WINAPI provider_Release( IDataProviderHandler *iface )
{
    return InterlockedDecrement( &impl_from_IDataProviderHandler( iface )->ref );
}

struct late_args
{
    IDataProviderRequest *request;
    IDataProviderDeferral *deferral;
};

static DWORD WINAPI late_thread( void *arg )
{
    struct late_args *args = arg;
    IRandomAccessStream *stream;
    HRESULT hr;

    RoInitialize( RO_INIT_MULTITHREADED );
    Sleep( 500 );
    stream = png_stream();
    hr = IDataProviderRequest_SetData( args->request, (IInspectable *)stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IRandomAccessStream_Release( stream );
    hr = IDataProviderDeferral_Complete( args->deferral );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IDataProviderDeferral_Release( args->deferral );
    IDataProviderRequest_Release( args->request );
    free( args );
    RoUninitialize();
    return 0;
}

static HRESULT WINAPI provider_Invoke( IDataProviderHandler *iface, IDataProviderRequest *request )
{
    struct provider *impl = impl_from_IDataProviderHandler( iface );
    IDataProviderDeferral *deferral;
    struct late_args *args;
    IInspectable *data;
    DateTime deadline;
    FILETIME now;
    HSTRING id;
    HRESULT hr;

    InterlockedIncrement( &impl->calls );
    impl->thread = GetCurrentThreadId();

    hr = IDataProviderRequest_get_FormatId( request, &id );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( id );
    /* Windows gives six minutes, though the program asking gives up after 30 seconds */
    hr = IDataProviderRequest_get_Deadline( request, &deadline );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    GetSystemTimeAsFileTime( &now );
    deadline.UniversalTime -= (ULONGLONG)now.dwHighDateTime << 32 | now.dwLowDateTime;
    ok( deadline.UniversalTime > 3500 * (INT64)1000000 && deadline.UniversalTime <= 3600 * (INT64)1000000,
        "deadline in %I64d\n", deadline.UniversalTime );

    switch (impl->how)
    {
    case PROVIDE_REFERENCE:
    case PROVIDE_STREAM:
        data = impl->how == PROVIDE_STREAM ? (IInspectable *)png_stream() : (IInspectable *)png_reference();
        hr = IDataProviderRequest_SetData( request, data );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (data) IInspectable_Release( data );
        break;
    case PROVIDE_LATE:
        hr = IDataProviderRequest_GetDeferral( request, &deferral );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        args = malloc( sizeof(*args) );
        args->request = request;
        IDataProviderRequest_AddRef( request );
        args->deferral = deferral;
        CloseHandle( CreateThread( NULL, 0, late_thread, args, 0, NULL ) );
        break;
    case PROVIDE_NEVER:
        hr = IDataProviderRequest_GetDeferral( request, &impl->kept );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        break;
    }
    return S_OK;
}

static const IDataProviderHandlerVtbl provider_vtbl =
{
    provider_QueryInterface,
    provider_AddRef,
    provider_Release,
    provider_Invoke,
};

/* a new provider for each case: a clipboard that an owner left behind may release its provider much later */
static struct provider *new_provider( enum provide how )
{
    static struct provider providers[16];
    static unsigned int used;
    struct provider *provider = &providers[used++ % ARRAY_SIZE(providers)];

    memset( provider, 0, sizeof(*provider) );
    provider->IDataProviderHandler_iface.lpVtbl = &provider_vtbl;
    provider->ref = 1;
    provider->how = how;
    return provider;
}

/* the program that copies: a single-threaded apartment that puts a package on the clipboard, pumps its messages until
 * it is told to stop (after DELAY ms without pumping), maybe flushes, and exits */
struct owner
{
    struct provider *bitmap, *png;   /* the providers of Bitmap and PNG, if any */
    BOOL text, flush;
    DWORD delay;
    HANDLE ready, stop, thread;
    DWORD thread_id;
    HRESULT hr;
};

static DWORD WINAPI owner_thread( void *arg )
{
    struct owner *owner = arg;
    IClipboardStatics *statics;
    IActivationFactory *factory;
    IInspectable *inspectable;
    IDataPackage *package;
    HSTRING str;
    HRESULT hr;
    MSG msg;

    RoInitialize( RO_INIT_SINGLETHREADED );
    str = hstr( RuntimeClass_Windows_ApplicationModel_DataTransfer_Clipboard );
    owner->hr = RoGetActivationFactory( str, &IID_IClipboardStatics, (void **)&statics );
    WindowsDeleteString( str );
    if (FAILED( owner->hr ))
    {
        SetEvent( owner->ready );
        RoUninitialize();
        return 0;
    }

    factory = get_factory( RuntimeClass_Windows_ApplicationModel_DataTransfer_DataPackage, &IID_IActivationFactory );
    IActivationFactory_ActivateInstance( factory, &inspectable );
    IInspectable_QueryInterface( inspectable, &IID_IDataPackage, (void **)&package );
    IInspectable_Release( inspectable );
    IActivationFactory_Release( factory );
    if (owner->text)
    {
        str = hstr( L"owner text" );
        hr = IDataPackage_SetText( package, str );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( str );
    }
    if (owner->bitmap)
    {
        str = hstr( L"Bitmap" );
        hr = IDataPackage_SetDataProvider( package, str, &owner->bitmap->IDataProviderHandler_iface );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( str );
    }
    if (owner->png)
    {
        str = hstr( L"PNG" );
        hr = IDataPackage_SetDataProvider( package, str, &owner->png->IDataProviderHandler_iface );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( str );
    }
    owner->hr = IClipboardStatics_SetContent( statics, package );
    IDataPackage_Release( package );
    SetEvent( owner->ready );

    if (owner->delay) Sleep( owner->delay );
    while (MsgWaitForMultipleObjects( 1, &owner->stop, FALSE, INFINITE, QS_ALLINPUT ) != WAIT_OBJECT_0)
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    if (owner->flush)
    {
        hr = IClipboardStatics_Flush( statics );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    IClipboardStatics_Release( statics );
    RoUninitialize();
    return 0;
}

static BOOL start_owner( struct owner *owner )
{
    owner->ready = CreateEventW( NULL, FALSE, FALSE, NULL );
    owner->stop = CreateEventW( NULL, FALSE, FALSE, NULL );
    owner->thread = CreateThread( NULL, 0, owner_thread, owner, 0, &owner->thread_id );
    ok( !WaitForSingleObject( owner->ready, 10000 ), "the owner did not start\n" );
    ok( owner->hr == S_OK, "SetContent: got hr %#lx.\n", owner->hr );
    return owner->hr == S_OK;
}

static void stop_owner( struct owner *owner )
{
    SetEvent( owner->stop );
    ok( !WaitForSingleObject( owner->thread, 40000 ), "the owner did not exit\n" );
    CloseHandle( owner->thread );
    CloseHandle( owner->ready );
    CloseHandle( owner->stop );
}

/* The readers retry OpenClipboard: on Windows hosts with WSLg, msrdc.exe asks for each new delayed format at once and
 * keeps the clipboard open while it waits, up to 30 seconds. It asks for the bitmap formats, so a Bitmap provider may
 * have been called before a reader here asks. */
static BOOL open_clipboard_patiently(void)
{
    DWORD start = GetTickCount();

    while (!OpenClipboard( NULL ))
    {
        if (GetLastError() != ERROR_ACCESS_DENIED || GetTickCount() - start > 40000) return FALSE;
        Sleep( 50 );
    }
    return TRUE;
}

/* asks for a format with GetClipboardData; *size is that of the data (0 for none) */
static BOOL read_format( UINT format, BYTE *buffer, SIZE_T *size, DWORD *elapsed, DWORD *error )
{
    HANDLE data;
    DWORD start;
    BYTE *ptr;

    *size = 0;
    memset( buffer, 0, sizeof(WCHAR) );
    if (!open_clipboard_patiently()) return FALSE;
    start = GetTickCount();
    SetLastError( 0xdeadbeef );
    data = GetClipboardData( format );
    *error = GetLastError();
    *elapsed = GetTickCount() - start;
    if (data && format == CF_BITMAP)
    {
        BITMAP bm;
        *size = GetObjectW( data, sizeof(bm), &bm ) ? sizeof(bm) : 0;
        memcpy( buffer, &bm, *size );
    }
    else if (data && (ptr = GlobalLock( data )))
    {
        *size = min( GlobalSize( data ), 4096 );
        memcpy( buffer, ptr, *size );
        GlobalUnlock( data );
    }
    CloseClipboard();
    return TRUE;
}

static void check_dib( UINT format, const BYTE *data, SIZE_T size )
{
    const BITMAPINFOHEADER *header = (const BITMAPINFOHEADER *)data;
    static const BYTE top_right[] = { 30, 0, 200, 255 }, bottom_left[] = { 0, 100, 200, 255 };

    ok( size >= sizeof(*header) + 48, "%04x: size %Iu\n", format, size );
    if (size < sizeof(*header) + 48) return;
    ok( header->biSize == (format == CF_DIBV5 ? sizeof(BITMAPV5HEADER) : sizeof(BITMAPINFOHEADER)),
        "%04x: header size %lu\n", format, header->biSize );
    ok( header->biWidth == 4 && header->biHeight == 3 && header->biBitCount == 32, "%04x: %ldx%ld, %u bpp\n",
        format, header->biWidth, header->biHeight, header->biBitCount );
    /* bottom-up: the bits end with the top row */
    ok( !memcmp( data + size - 4, top_right, 4 ), "%04x: top right pixel %02x %02x %02x %02x\n", format,
        data[size - 4], data[size - 3], data[size - 2], data[size - 1] );
    ok( !memcmp( data + size - 48, bottom_left, 4 ), "%04x: bottom left pixel %02x %02x %02x %02x\n", format,
        data[size - 48], data[size - 47], data[size - 46], data[size - 45] );
}

/* another program reads CF_DIB: the bitmap has to cross processes (Snipping Tool's snip is pasted elsewhere) */
static void read_dib_in_child(void)
{
    PROCESS_INFORMATION info;
    STARTUPINFOA startup = { sizeof(startup) };
    char cmdline[MAX_PATH + 32], **argv;

    winetest_get_mainargs( &argv );
    sprintf( cmdline, "\"%s\" datatransfer read_dib", argv[0] );
    ok( CreateProcessA( NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &info ),
        "CreateProcess failed, error %lu\n", GetLastError() );
    winetest_wait_child_process( &info );
    CloseHandle( info.hProcess );
    CloseHandle( info.hThread );
}

static void child_read_dib(void)
{
    static BYTE buffer[4096];
    DWORD elapsed, error;
    SIZE_T size;

    FORMATETC format = { CF_BITMAP, NULL, DVASPECT_CONTENT, -1, TYMED_GDI };
    LARGE_INTEGER zero = {{ 0 }};
    IDataObject *object;
    STGMEDIUM medium;
    STATSTG stat;
    BITMAP bm;
    HRESULT hr;
    ULONG got;

    ok( read_format( CF_DIB, buffer, &size, &elapsed, &error ), "OpenClipboard failed\n" );
    ok( size, "no CF_DIB, error %lu\n", error );
    if (size) check_dib( CF_DIB, buffer, size );

    /* through OLE as well: Bitmap rendered already, PNG's provider first called from here */
    OleInitialize( NULL );
    hr = OleGetClipboard( &object );
    ok( hr == S_OK, "OleGetClipboard got hr %#lx\n", hr );
    if (SUCCEEDED( hr ))
    {
        hr = IDataObject_GetData( object, &format, &medium );
        ok( hr == S_OK, "CF_BITMAP got hr %#lx\n", hr );
        if (SUCCEEDED( hr ))
        {
            ok( medium.tymed == TYMED_GDI, "CF_BITMAP tymed %#lx\n", medium.tymed );
            ok( GetObjectW( medium.hBitmap, sizeof(bm), &bm ) && bm.bmWidth == 4 && bm.bmHeight == 3,
                "CF_BITMAP %dx%d\n", (int)bm.bmWidth, (int)bm.bmHeight );
            ReleaseStgMedium( &medium );
        }
        format.cfFormat = RegisterClipboardFormatW( L"PNG" );
        format.tymed = TYMED_ISTREAM;
        hr = IDataObject_GetData( object, &format, &medium );
        ok( hr == S_OK, "PNG got hr %#lx\n", hr );
        if (SUCCEEDED( hr ))
        {
            ok( medium.tymed == TYMED_ISTREAM, "PNG tymed %#lx\n", medium.tymed );
            if (medium.tymed == TYMED_ISTREAM)
            {
                memset( &stat, 0, sizeof(stat) );
                IStream_Stat( medium.pstm, &stat, STATFLAG_NONAME );
                memset( buffer, 0, sizeof(test_png) );
                got = 0;
                IStream_Seek( medium.pstm, zero, STREAM_SEEK_SET, NULL );
                IStream_Read( medium.pstm, buffer, sizeof(test_png), &got );
                ok( stat.cbSize.QuadPart == sizeof(test_png) && got == sizeof(test_png) &&
                    !memcmp( buffer, test_png, sizeof(test_png) ), "PNG size %I64u, read %lu\n",
                    stat.cbSize.QuadPart, got );
            }
            ReleaseStgMedium( &medium );
        }
        IDataObject_Release( object );
    }
    OleUninitialize();
}

/* what a program using OLE sees: the formats with their media, and PNG as a stream */
struct ole_read
{
    DWORD bitmap_tymed, png_tymed;
    SIZE_T png_size;
    BYTE png_start[8];
    HRESULT hr;
};

static DWORD WINAPI ole_reader_thread( void *arg )
{
    struct ole_read *read = arg;
    UINT png = RegisterClipboardFormatW( L"PNG" );
    FORMATETC format = { png, NULL, DVASPECT_CONTENT, -1, TYMED_ISTREAM };
    IEnumFORMATETC *formats;
    IDataObject *object;
    STGMEDIUM medium;
    STATSTG stat;
    LARGE_INTEGER zero = {{ 0 }};
    ULONG got;

    OleInitialize( NULL );
    if (FAILED( read->hr = OleGetClipboard( &object ) ))
    {
        OleUninitialize();
        return 0;
    }
    if (SUCCEEDED( IDataObject_EnumFormatEtc( object, DATADIR_GET, &formats ) ))
    {
        FORMATETC each;
        while (IEnumFORMATETC_Next( formats, 1, &each, NULL ) == S_OK)
        {
            if (each.cfFormat == CF_BITMAP) read->bitmap_tymed = each.tymed;
            if (each.cfFormat == png) read->png_tymed = each.tymed;
        }
        IEnumFORMATETC_Release( formats );
    }
    if (SUCCEEDED( read->hr = IDataObject_GetData( object, &format, &medium ) ))
    {
        ok( medium.tymed == TYMED_ISTREAM, "got tymed %#lx\n", medium.tymed );
        if (medium.tymed == TYMED_ISTREAM)
        {
            IStream_Stat( medium.pstm, &stat, STATFLAG_NONAME );
            read->png_size = stat.cbSize.QuadPart;
            IStream_Seek( medium.pstm, zero, STREAM_SEEK_SET, NULL );
            IStream_Read( medium.pstm, read->png_start, sizeof(read->png_start), &got );
        }
        ReleaseStgMedium( &medium );
    }
    IDataObject_Release( object );
    OleUninitialize();
    return 0;
}

static void test_delayed_render(void)
{
    UINT png = RegisterClipboardFormatW( L"PNG" );
    struct provider *bitmap, *png_provider;
    struct owner owner;
    struct ole_read ole;
    static BYTE buffer[4096];
    DWORD elapsed, error;
    SIZE_T size;
    HANDLE thread;
    LONG calls;

    /* Bitmap and PNG offered before any provider runs; each runs once, on another thread, when asked */
    bitmap = new_provider( PROVIDE_REFERENCE );
    png_provider = new_provider( PROVIDE_STREAM );
    memset( &owner, 0, sizeof(owner) );
    owner.bitmap = bitmap;
    owner.png = png_provider;
    owner.text = TRUE;
    if (!start_owner( &owner ))
    {
        win_skip( "no Clipboard in a single-threaded apartment\n" );
        stop_owner( &owner );
        return;
    }
    ok( IsClipboardFormatAvailable( CF_BITMAP ), "no CF_BITMAP\n" );
    ok( IsClipboardFormatAvailable( CF_DIB ), "no CF_DIB\n" );
    ok( IsClipboardFormatAvailable( CF_DIBV5 ), "no CF_DIBV5\n" );
    ok( IsClipboardFormatAvailable( png ), "no PNG\n" );
    ok( IsClipboardFormatAvailable( CF_UNICODETEXT ), "no text\n" );
    ok( !png_provider->calls, "PNG provider called %ld times\n", png_provider->calls );
    ok( !bitmap->calls || broken( bitmap->calls == 1 ) /* msrdc */, "Bitmap provider called %ld times\n", bitmap->calls );

    read_dib_in_child();
    ok( bitmap->calls == 1, "Bitmap provider called %ld times\n", bitmap->calls );
    ok( png_provider->calls == 1, "PNG provider called %ld times\n", png_provider->calls );
    ok( read_format( CF_DIB, buffer, &size, &elapsed, &error ), "OpenClipboard failed\n" );
    check_dib( CF_DIB, buffer, size );
    ok( bitmap->calls == 1, "Bitmap provider called %ld times\n", bitmap->calls );
    ok( bitmap->thread != owner.thread_id && bitmap->thread != GetCurrentThreadId(), "called on thread %04lx\n",
        bitmap->thread );
    read_format( CF_DIBV5, buffer, &size, &elapsed, &error );
    check_dib( CF_DIBV5, buffer, size );
    read_format( CF_BITMAP, buffer, &size, &elapsed, &error );
    ok( size == sizeof(BITMAP) && ((BITMAP *)buffer)->bmWidth == 4 && ((BITMAP *)buffer)->bmHeight == 3,
        "got CF_BITMAP size %Iu\n", size );
    ok( bitmap->calls == 1, "Bitmap provider called %ld times\n", bitmap->calls );

    read_format( png, buffer, &size, &elapsed, &error );
    ok( size == sizeof(test_png) && !memcmp( buffer, test_png, size ), "got PNG size %Iu\n", size );
    ok( png_provider->calls == 1, "PNG provider called %ld times\n", png_provider->calls );
    read_format( CF_UNICODETEXT, buffer, &size, &elapsed, &error );
    ok( size >= sizeof(L"owner text") && !wcscmp( (WCHAR *)buffer, L"owner text" ), "got text %s\n",
        debugstr_w( (WCHAR *)buffer ) );

    memset( &ole, 0, sizeof(ole) );
    thread = CreateThread( NULL, 0, ole_reader_thread, &ole, 0, NULL );
    ok( !WaitForSingleObject( thread, 40000 ), "the OLE reader did not finish\n" );
    CloseHandle( thread );
    ok( ole.hr == S_OK, "got hr %#lx\n", ole.hr );
    ok( ole.bitmap_tymed == TYMED_GDI, "CF_BITMAP tymed %#lx\n", ole.bitmap_tymed );
    ok( ole.png_tymed == TYMED_ISTREAM, "PNG tymed %#lx\n", ole.png_tymed );
    ok( ole.png_size == sizeof(test_png) && !memcmp( ole.png_start, test_png, sizeof(ole.png_start) ),
        "OLE PNG size %Iu\n", ole.png_size );
    ok( png_provider->calls == 1, "PNG provider called %ld times\n", png_provider->calls );
    stop_owner( &owner );

    /* PNG is the bytes of a stream; a stream reference gives nothing */
    png_provider = new_provider( PROVIDE_REFERENCE );
    memset( &owner, 0, sizeof(owner) );
    owner.png = png_provider;
    if (start_owner( &owner ))
    {
        read_format( png, buffer, &size, &elapsed, &error );
        ok( !size, "got PNG size %Iu\n", size );
        ok( png_provider->calls == 1, "PNG provider called %ld times\n", png_provider->calls );
    }
    stop_owner( &owner );

    /* a deferral completed later; an owner that pumps only after a second */
    png_provider = new_provider( PROVIDE_LATE );
    memset( &owner, 0, sizeof(owner) );
    owner.png = png_provider;
    owner.delay = 1000;
    if (start_owner( &owner ))
    {
        read_format( png, buffer, &size, &elapsed, &error );
        ok( size == sizeof(test_png), "got PNG size %Iu\n", size );
        ok( elapsed >= 1200 && elapsed < 10000, "took %lu ms\n", elapsed );
    }
    stop_owner( &owner );

    /* another program takes the clipboard: the provider is not called, and it is released */
    png_provider = new_provider( PROVIDE_STREAM );
    memset( &owner, 0, sizeof(owner) );
    owner.png = png_provider;
    if (start_owner( &owner ))
    {
        ok( png_provider->ref > 1, "provider ref %ld\n", png_provider->ref );
        ok( open_clipboard_patiently(), "OpenClipboard failed\n" );
        ok( EmptyClipboard(), "EmptyClipboard failed, error %lu\n", GetLastError() );
        CloseClipboard();
        for (elapsed = 0; png_provider->ref > 1 && elapsed < 2000; elapsed += 50) Sleep( 50 );
        ok( png_provider->ref == 1, "provider ref %ld\n", png_provider->ref );
        ok( !png_provider->calls, "PNG provider called %ld times\n", png_provider->calls );
    }
    stop_owner( &owner );

    /* the owner exits without Flush: a provider not called yet is not called now, and every format is gone, the text
     * given up front too */
    png_provider = new_provider( PROVIDE_STREAM );
    memset( &owner, 0, sizeof(owner) );
    owner.png = png_provider;
    owner.text = TRUE;
    if (start_owner( &owner ))
    {
        stop_owner( &owner );
        ok( !png_provider->calls, "PNG provider called %ld times\n", png_provider->calls );
        read_format( png, buffer, &size, &elapsed, &error );
        ok( !size, "got PNG size %Iu\n", size );
        read_format( CF_UNICODETEXT, buffer, &size, &elapsed, &error );
        ok( !size, "got text %s\n", debugstr_w( (WCHAR *)buffer ) );
    }
    else stop_owner( &owner );

    /* Flush calls the provider on the owner's own thread, and the data stays after it exits */
    png_provider = new_provider( PROVIDE_STREAM );
    memset( &owner, 0, sizeof(owner) );
    owner.png = png_provider;
    owner.flush = TRUE;
    if (start_owner( &owner ))
    {
        stop_owner( &owner );
        ok( png_provider->calls == 1, "PNG provider called %ld times\n", png_provider->calls );
        ok( png_provider->thread == owner.thread_id, "called on thread %04lx, owner %04lx\n", png_provider->thread,
            owner.thread_id );
        read_format( png, buffer, &size, &elapsed, &error );
        ok( size == sizeof(test_png) && !memcmp( buffer, test_png, size ), "got PNG size %Iu\n", size );
    }
    else stop_owner( &owner );

    /* a deferral never completed: the program asking gives up after 30 seconds */
    if (!winetest_interactive)
    {
        skip( "a deferral never completed: takes over 30 seconds, interactive only\n" );
        return;
    }
    png_provider = new_provider( PROVIDE_NEVER );
    memset( &owner, 0, sizeof(owner) );
    owner.png = png_provider;
    if (start_owner( &owner ))
    {
        read_format( png, buffer, &size, &elapsed, &error );
        ok( !size, "got PNG size %Iu\n", size );
        ok( error == ERROR_TIMEOUT, "got error %lu\n", error );
        ok( elapsed >= 29000 && elapsed < 35000, "took %lu ms\n", elapsed );
        calls = png_provider->calls;
        ok( calls == 1, "PNG provider called %ld times\n", calls );
        if (png_provider->kept)
        {
            IDataProviderDeferral_Complete( png_provider->kept );
            IDataProviderDeferral_Release( png_provider->kept );
        }
    }
    stop_owner( &owner );
}

START_TEST(datatransfer)
{
    HRESULT hr;
    char **argv;

    if (winetest_get_mainargs( &argv ) >= 3 && !strcmp( argv[2], "read_dib" ))
    {
        child_read_dib();
        return;
    }

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_StandardDataFormats();
    test_HtmlFormatHelper();
    test_DataPackage();
    test_Clipboard();
    test_ClipboardContentOptions();
    test_delayed_render();

    RoUninitialize();
}
