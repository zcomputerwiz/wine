/*
 * Tests for Windows.Data.Xml.Dom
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

#include <stdarg.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "ole2.h"
#include "roapi.h"

#include "initguid.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Data_Xml_Dom
#include "windows.data.xml.dom.h"

#include "wine/test.h"

static HSTRING hstr( const WCHAR *str )
{
    HSTRING ret;
    HRESULT hr = WindowsCreateString( str, str ? wcslen( str ) : 0, &ret );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    return ret;
}

#define check_string( a, b, c ) check_string_( __LINE__, a, b, c )
static void check_string_( unsigned int line, HRESULT hr, HSTRING str, const WCHAR *expected )
{
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), expected ), "got %s, expected %s.\n",
                         debugstr_hstring( str ), debugstr_w( expected ) );
    WindowsDeleteString( str );
}

#define check_value( a, b, c ) check_value_( __LINE__, a, b, c )
static void check_value_( unsigned int line, HRESULT hr, IInspectable *value, const WCHAR *expected )
{
    IPropertyValue *property;
    HSTRING str = NULL;

    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( !value == !expected, "got %p, expected %s.\n", value, debugstr_w( expected ) );
    if (!value) return;
    hr = IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&property );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IPropertyValue_GetString( property, &str );
    if (expected) check_string_( line, hr, str, expected );
    IPropertyValue_Release( property );
    IInspectable_Release( value );
}

static IInspectable *create_value( const WCHAR *str )
{
    IPropertyValueStatics *statics;
    HSTRING name = hstr( RuntimeClass_Windows_Foundation_PropertyValue ), value = hstr( str );
    IInspectable *ret = NULL;
    HRESULT hr;

    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IPropertyValueStatics_CreateString( statics, value, &ret );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IPropertyValueStatics_Release( statics );
    WindowsDeleteString( name );
    WindowsDeleteString( value );
    return ret;
}

#define check_class( a, b ) check_class_( __LINE__, a, b )
static void check_class_( unsigned int line, void *iface, const WCHAR *expected )
{
    WCHAR name[128] = L"Windows.Data.Xml.Dom.";
    HSTRING str = NULL;
    HRESULT hr;

    ok_(__FILE__, line)( !!iface, "got no object.\n" );
    if (!iface) return;
    hr = IInspectable_GetRuntimeClassName( (IInspectable *)iface, &str );
    check_string_( line, hr, str, wcscat( name, expected ) );
}

#define check_interface( a, b, c ) check_interface_( __LINE__, a, b, c )
static void check_interface_( unsigned int line, void *iface, REFIID iid, BOOL supported )
{
    IUnknown *unk;
    HRESULT hr = IUnknown_QueryInterface( (IUnknown *)iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == (supported ? S_OK : E_NOINTERFACE), "got hr %#lx for %s.\n", hr, debugstr_guid( iid ) );
    if (SUCCEEDED(hr)) IUnknown_Release( unk );
}

#define check_same( a, b ) check_same_( __LINE__, a, b )
static void check_same_( unsigned int line, void *a, void *b )
{
    IUnknown *unk1 = NULL, *unk2 = NULL;
    IUnknown_QueryInterface( (IUnknown *)a, &IID_IUnknown, (void **)&unk1 );
    IUnknown_QueryInterface( (IUnknown *)b, &IID_IUnknown, (void **)&unk2 );
    ok_(__FILE__, line)( unk1 == unk2, "got different objects %p, %p.\n", unk1, unk2 );
    IUnknown_Release( unk1 );
    IUnknown_Release( unk2 );
}

#define check_xml( a, b ) check_xml_( __LINE__, a, b )
static void check_xml_( unsigned int line, void *iface, const WCHAR *expected )
{
    IXmlNodeSerializer *serializer;
    HSTRING str = NULL;
    HRESULT hr;

    hr = IUnknown_QueryInterface( (IUnknown *)iface, &IID_IXmlNodeSerializer, (void **)&serializer );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlNodeSerializer_GetXml( serializer, &str );
    check_string_( line, hr, str, expected );
    IXmlNodeSerializer_Release( serializer );
}

static IXmlNode *as_node( void *iface )
{
    IXmlNode *node = NULL;
    HRESULT hr = IUnknown_QueryInterface( (IUnknown *)iface, &IID_IXmlNode, (void **)&node );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    return node;
}

/* a method that gives a node, or NULL with an error */
#define check_node( hr, node, expected_hr, expected_xml ) check_node_( __LINE__, hr, node, expected_hr, expected_xml )
static void check_node_( unsigned int line, HRESULT hr, void *node, HRESULT expected_hr, const WCHAR *expected_xml )
{
    ok_(__FILE__, line)( hr == expected_hr, "got hr %#lx, expected %#lx.\n", hr, expected_hr );
    ok_(__FILE__, line)( !node == !expected_xml, "got node %p.\n", node );
    if (!node) return;
    if (expected_xml) check_xml_( line, node, expected_xml );
    IUnknown_Release( (IUnknown *)node );
}

static void *activate( const WCHAR *name, REFIID iid )
{
    HSTRING str = hstr( name );
    IInspectable *inspectable = NULL;
    void *ret = NULL;
    HRESULT hr;

    hr = RoActivateInstance( str, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    if (!inspectable) return NULL;
    hr = IInspectable_QueryInterface( inspectable, iid, &ret );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    return ret;
}

static HRESULT load( IXmlDocument *document, const WCHAR *xml, IXmlLoadSettings *settings )
{
    HSTRING str = hstr( xml );
    IXmlDocumentIO *io;
    HRESULT hr;

    hr = IXmlDocument_QueryInterface( document, &IID_IXmlDocumentIO, (void **)&io );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (settings) hr = IXmlDocumentIO_LoadXmlWithSettings( io, str, settings );
    else hr = IXmlDocumentIO_LoadXml( io, str );
    IXmlDocumentIO_Release( io );
    WindowsDeleteString( str );
    return hr;
}

static IXmlDocument *create_document( const WCHAR *xml )
{
    IXmlDocument *document = activate( RuntimeClass_Windows_Data_Xml_Dom_XmlDocument, &IID_IXmlDocument );
    HRESULT hr;

    if (document && xml)
    {
        hr = load( document, xml, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    return document;
}

static void test_document(void)
{
    static const WCHAR *xml = L"<?xml version=\"1.0\"?>\r\n<!--c--><m:math xmlns:m=\"urn:m\" a=\"1\" m:b=\"2\" id=\"k\">\n"
                              "  <m:mi>x</m:mi> <mn>2&#x3C0;&lt;</mn><![CDATA[<d>]]><?pi some data?></m:math>";
    static const struct { const WCHAR *class, *name, *value, *uri, *local, *prefix, *xml, *text; } children[] =
    {
        { L"XmlText", L"#text", L"\n  ", NULL, NULL, NULL, L"\r\n  ", L"\n  " },
        { L"XmlElement", L"m:mi", NULL, L"urn:m", L"mi", L"m", L"<m:mi xmlns:m=\"urn:m\">x</m:mi>", L"x" },
        { L"XmlText", L"#text", L" ", NULL, NULL, NULL, L" ", L" " },
        { L"XmlElement", L"mn", NULL, NULL, L"mn", NULL, L"<mn>2\x3c0&lt;</mn>", L"2\x3c0<" },
        { L"XmlCDataSection", L"#cdata-section", L"<d>", NULL, NULL, NULL, L"<![CDATA[<d>]]>", L"<d>" },
        { L"XmlProcessingInstruction", L"pi", L"some data", NULL, NULL, NULL, L"<?pi some data?>", L"some data" },
    };
    static const struct { const WCHAR *name, *value, *uri, *local, *prefix, *xml; } attributes[] =
    {
        { L"xmlns:m", L"urn:m", L"http://www.w3.org/2000/xmlns/", L"m", L"xmlns", L"xmlns:m=\"urn:m\"" },
        { L"a", L"1", NULL, L"a", NULL, L"a=\"1\"" },
        { L"m:b", L"2", L"urn:m", L"b", L"m", L"m:b=\"2\"" },
        { L"id", L"k", NULL, L"id", NULL, L"id=\"k\"" },
    };
    IXmlNode *document_node, *root, *node, *next, *parent;
    IXmlElement *element, *element2;
    IXmlNodeSerializer *serializer;
    IXmlDocument *document, *owner;
    IXmlNamedNodeMap *map;
    IXmlNodeList *list;
    IInspectable *value;
    UINT32 i, length;
    NodeType type;
    boolean bool;
    HSTRING str;
    HRESULT hr;

    if (!(document = create_document( NULL ))) return;
    check_class( document, L"XmlDocument" );
    check_interface( document, &IID_IAgileObject, TRUE );
    check_interface( document, &IID_IXmlNode, TRUE );
    check_interface( document, &IID_IXmlNodeSelector, TRUE );
    check_interface( document, &IID_IXmlNodeSerializer, TRUE );
    check_interface( document, &IID_IXmlDocumentIO, TRUE );
    check_interface( document, &IID_IXmlDocumentIO2, TRUE );
    check_interface( document, &IID_IXmlElement, FALSE );

    check_xml( document, L"" );
    element = (void *)0xdeadbeef;
    hr = IXmlDocument_get_DocumentElement( document, &element );
    ok( hr == S_OK && !element, "got hr %#lx, element %p.\n", hr, element );
    document_node = as_node( document );
    node = (void *)0xdeadbeef;
    hr = IXmlNode_get_FirstChild( document_node, &node );
    ok( hr == S_OK && !node, "got hr %#lx, node %p.\n", hr, node );

    hr = load( document, xml, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_xml( document, L"<?xml version=\"1.0\"?><!--c--><m:math xmlns:m=\"urn:m\" a=\"1\" m:b=\"2\" id=\"k\">\r\n"
                         "  <m:mi>x</m:mi> <mn>2\x3c0&lt;</mn><![CDATA[<d>]]><?pi some data?></m:math>" );
    hr = IXmlNode_get_NodeType( document_node, &type );
    ok( hr == S_OK && type == NodeType_DocumentNode, "got hr %#lx, type %d.\n", hr, type );
    str = NULL;
    hr = IXmlNode_get_NodeName( document_node, &str );
    check_string( hr, str, L"#document" );
    value = (void *)0xdeadbeef;
    hr = IXmlNode_get_NodeValue( document_node, &value );
    check_value( hr, value, NULL );
    owner = (void *)0xdeadbeef;
    hr = IXmlNode_get_OwnerDocument( document_node, &owner );
    ok( hr == S_OK && !owner, "got hr %#lx, owner %p.\n", hr, owner );
    hr = IXmlNode_get_Attributes( document_node, &map );
    ok( hr == S_OK && !map, "got hr %#lx, map %p.\n", hr, map );
    hr = IXmlNode_get_ChildNodes( document_node, &list );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlNodeList_get_Length( list, &length );
    ok( hr == S_OK && length == 3, "got hr %#lx, length %u.\n", hr, length );
    IXmlNodeList_Release( list );

    /* a node is the same object each time */
    hr = IXmlDocument_get_DocumentElement( document, &element );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class( element, L"XmlElement" );
    check_interface( element, &IID_IXmlNode, TRUE );
    check_interface( element, &IID_IXmlText, FALSE );
    check_interface( element, &IID_IXmlDocument, FALSE );
    hr = IXmlDocument_get_DocumentElement( document, &element2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_same( element, element2 );
    IXmlElement_Release( element2 );
    root = as_node( element );
    hr = IXmlNode_get_ParentNode( root, &parent );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_same( parent, document );
    IXmlNode_Release( parent );
    hr = IXmlNode_get_OwnerDocument( root, &owner );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_same( owner, document );
    IXmlDocument_Release( owner );

    hr = IXmlNode_get_FirstChild( root, &node );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    for (i = 0; i < ARRAY_SIZE(children) && node; i++)
    {
        winetest_push_context( "child %u", i );
        check_class( node, children[i].class );
        check_xml( node, children[i].xml );
        str = NULL;
        hr = IXmlNode_get_NodeName( node, &str );
        check_string( hr, str, children[i].name );
        hr = IXmlNode_get_NodeValue( node, &value );
        check_value( hr, value, children[i].value );
        hr = IXmlNode_get_NamespaceUri( node, &value );
        check_value( hr, value, children[i].uri );
        hr = IXmlNode_get_LocalName( node, &value );
        check_value( hr, value, children[i].local );
        hr = IXmlNode_get_Prefix( node, &value );
        check_value( hr, value, children[i].prefix );
        IXmlNode_QueryInterface( node, &IID_IXmlNodeSerializer, (void **)&serializer );
        str = NULL;
        hr = IXmlNodeSerializer_get_InnerText( serializer, &str );
        check_string( hr, str, children[i].text );
        IXmlNodeSerializer_Release( serializer );
        hr = IXmlNode_get_ParentNode( node, &parent );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        check_same( parent, root );
        IXmlNode_Release( parent );
        hr = IXmlNode_get_NextSibling( node, &next );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IXmlNode_Release( node );
        node = next;
        winetest_pop_context();
    }
    ok( i == ARRAY_SIZE(children) && !node, "got %u children.\n", i );
    hr = IXmlNode_HasChildNodes( root, &bool );
    ok( hr == S_OK && bool == TRUE, "got hr %#lx, %d.\n", hr, bool );

    hr = IXmlNode_get_Attributes( root, &map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class( map, L"XmlNamedNodeMap" );
    check_interface( map, &IID_IVectorView_IXmlNode, TRUE );
    check_interface( map, &IID_IIterable_IXmlNode, TRUE );
    check_interface( map, &IID_IXmlNodeList, FALSE );
    hr = IXmlNamedNodeMap_get_Length( map, &length );
    ok( hr == S_OK && length == ARRAY_SIZE(attributes), "got hr %#lx, length %u.\n", hr, length );
    for (i = 0; i < ARRAY_SIZE(attributes); i++)
    {
        winetest_push_context( "attribute %u", i );
        hr = IXmlNamedNodeMap_Item( map, i, &node );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        check_class( node, L"XmlAttribute" );
        check_xml( node, attributes[i].xml );
        str = NULL;
        hr = IXmlNode_get_NodeName( node, &str );
        check_string( hr, str, attributes[i].name );
        hr = IXmlNode_get_NodeValue( node, &value );
        check_value( hr, value, attributes[i].value );
        hr = IXmlNode_get_NamespaceUri( node, &value );
        check_value( hr, value, attributes[i].uri );
        hr = IXmlNode_get_LocalName( node, &value );
        check_value( hr, value, attributes[i].local );
        hr = IXmlNode_get_Prefix( node, &value );
        check_value( hr, value, attributes[i].prefix );
        hr = IXmlNode_get_ParentNode( node, &parent );
        ok( hr == S_OK && !parent, "got hr %#lx, parent %p.\n", hr, parent );
        IXmlNode_Release( node );
        winetest_pop_context();
    }
    node = (void *)0xdeadbeef;
    hr = IXmlNamedNodeMap_Item( map, i, &node );
    ok( hr == S_OK && !node, "got hr %#lx, node %p.\n", hr, node );
    str = hstr( L"z" );
    hr = IXmlNamedNodeMap_GetNamedItem( map, str, &node );
    ok( hr == S_OK && !node, "got hr %#lx, node %p.\n", hr, node );
    hr = IXmlNamedNodeMap_RemoveNamedItem( map, str, &node );
    ok( hr == 0xc00cf008 && !node, "got hr %#lx, node %p.\n", hr, node );
    WindowsDeleteString( str );
    str = hstr( L"a" );
    hr = IXmlNamedNodeMap_GetNamedItem( map, str, &node );
    check_node( hr, node, S_OK, L"a=\"1\"" );
    WindowsDeleteString( str );
    IXmlNamedNodeMap_Release( map );

    IXmlNode_Release( root );
    IXmlElement_Release( element );
    IXmlNode_Release( document_node );
    length = IXmlDocument_Release( document );
    ok( !length, "got ref %u.\n", length );
}

static void test_element(void)
{
    IXmlDocument *document = create_document( L"<a b='1' xmlns:p='urn:p' p:c='2'><d/><d>t</d></a>" );
    IInspectable *uri = create_value( L"urn:p" );
    HSTRING a, b, c, z, d, bad, str;
    IXmlAttribute *attribute, *previous;
    IXmlNodeSerializer *serializer;
    IXmlElement *element, *child;
    IXmlNodeList *list;
    UINT32 length;
    HRESULT hr;

    if (!document) return;
    a = hstr( L"a" ); b = hstr( L"b" ); c = hstr( L"c" ); z = hstr( L"z" ); d = hstr( L"d" ); bad = hstr( L"q r" );
    hr = IXmlDocument_get_DocumentElement( document, &element );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    str = NULL;
    hr = IXmlElement_get_TagName( element, &str );
    check_string( hr, str, L"a" );
    str = NULL;
    hr = IXmlElement_GetAttribute( element, b, &str );
    check_string( hr, str, L"1" );
    hr = IXmlElement_GetAttribute( element, z, &str );
    check_string( hr, str, L"" );
    hr = IXmlElement_GetAttribute( element, NULL, &str );
    check_string( hr, str, L"" );
    hr = IXmlElement_GetAttributeNS( element, NULL, b, &str );
    check_string( hr, str, L"1" );
    hr = IXmlElement_GetAttributeNS( element, uri, c, &str );
    check_string( hr, str, L"2" );
    hr = IXmlElement_GetAttributeNS( element, NULL, c, &str );
    check_string( hr, str, L"" );
    hr = IXmlElement_GetAttributeNode( element, z, &attribute );
    ok( hr == S_OK && !attribute, "got hr %#lx, attribute %p.\n", hr, attribute );
    hr = IXmlElement_RemoveAttribute( element, z );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlElement_SetAttribute( element, NULL, NULL );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IXmlElement_SetAttribute( element, bad, NULL );
    ok( hr == 0xc00cf005, "got hr %#lx.\n", hr );
    hr = IXmlElement_SetAttribute( element, z, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlElement_GetAttributeNode( element, z, &attribute );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class( attribute, L"XmlAttribute" );
    check_xml( attribute, L"z=\"\"" );
    hr = IXmlElement_SetAttributeNode( element, attribute, &previous );
    ok( hr == 0xc00cf00a && !previous, "got hr %#lx, %p.\n", hr, previous );
    hr = IXmlElement_RemoveAttributeNode( element, attribute, &previous );
    ok( hr == S_OK && previous == attribute, "got hr %#lx, %p.\n", hr, previous );
    if (previous) IXmlAttribute_Release( previous );
    hr = IXmlElement_RemoveAttributeNode( element, attribute, &previous );
    ok( hr == 0xc00cf008 && !previous, "got hr %#lx, %p.\n", hr, previous );
    hr = IXmlElement_SetAttributeNode( element, NULL, &previous );
    ok( hr == E_INVALIDARG && !previous, "got hr %#lx, %p.\n", hr, previous );
    IXmlAttribute_Release( attribute );
    hr = IXmlDocument_CreateAttribute( document, b, &attribute );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlAttribute_put_Value( attribute, bad );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlElement_SetAttributeNode( element, attribute, &previous );
    check_node( hr, previous, S_OK, L"b=\"1\"" );
    IXmlAttribute_Release( attribute );
    hr = IXmlElement_RemoveAttributeNS( element, uri, c );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    /* the new attribute comes last */
    IXmlElement_QueryInterface( element, &IID_IXmlNodeSerializer, (void **)&serializer );
    str = NULL;
    hr = IXmlNodeSerializer_GetXml( serializer, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    todo_wine ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"<a xmlns:p=\"urn:p\" b=\"q r\"><d/><d>t</d></a>" ),
                  "got %s.\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );
    IXmlNodeSerializer_Release( serializer );

    hr = IXmlElement_GetElementsByTagName( element, d, &list );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlNodeList_get_Length( list, &length );
    ok( hr == S_OK && length == 2, "got hr %#lx, length %u.\n", hr, length );
    IXmlNodeList_Release( list );
    hr = IXmlDocument_GetElementsByTagName( document, NULL, &list );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlNodeList_get_Length( list, &length );
    ok( hr == S_OK && !length, "got hr %#lx, length %u.\n", hr, length );
    IXmlNodeList_Release( list );

    hr = IXmlDocument_CreateElement( document, NULL, &child );
    check_node( hr, child, E_FAIL, NULL );
    hr = IXmlDocument_CreateElement( document, bad, &child );
    check_node( hr, child, 0xc00cf005, NULL );
    WindowsDeleteString( a );
    a = hstr( L"r:new" );
    hr = IXmlDocument_CreateElementNS( document, uri, a, &child );
    check_node( hr, child, S_OK, L"<r:new xmlns:r=\"urn:p\"/>" );
    hr = IXmlDocument_CreateAttributeNS( document, uri, a, &attribute );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IXmlAttribute_Release( attribute );

    WindowsDeleteString( a ); WindowsDeleteString( b ); WindowsDeleteString( c );
    WindowsDeleteString( z ); WindowsDeleteString( d ); WindowsDeleteString( bad );
    IInspectable_Release( uri );
    IXmlElement_Release( element );
    IXmlDocument_Release( document );
}

static void test_lists(void)
{
    IXmlDocument *document = create_document( L"<a><b/><c/><b/></a>" );
    IVectorView_IXmlNode *view;
    IIterable_IXmlNode *iterable;
    IIterator_IXmlNode *iterator;
    IXmlNode *node, *other, *many[3];
    IXmlNodeList *list;
    HSTRING str;
    UINT32 value;
    boolean bool;
    HRESULT hr;

    if (!document) return;
    str = hstr( L"b" );
    hr = IXmlDocument_GetElementsByTagName( document, str, &list );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    check_class( list, L"XmlNodeList" );
    check_interface( list, &IID_IXmlNamedNodeMap, FALSE );
    check_interface( list, &IID_IAgileObject, TRUE );
    hr = IXmlNodeList_Item( list, 1, &node );
    ok( hr == S_OK && !!node, "got hr %#lx, node %p.\n", hr, node );
    hr = IXmlNodeList_Item( list, 2, &other );
    ok( hr == S_OK && !other, "got hr %#lx, node %p.\n", hr, other );
    hr = IXmlNodeList_Item( list, 0x80000000, &other );
    ok( hr == S_OK && !other, "got hr %#lx, node %p.\n", hr, other );

    hr = IXmlNodeList_QueryInterface( list, &IID_IVectorView_IXmlNode, (void **)&view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorView_IXmlNode_get_Size( view, &value );
    ok( hr == S_OK && value == 2, "got hr %#lx, size %u.\n", hr, value );
    hr = IVectorView_IXmlNode_GetAt( view, 1, &other );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_same( node, other );
    IXmlNode_Release( other );
    hr = IVectorView_IXmlNode_GetAt( view, 2, &other );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IVectorView_IXmlNode_IndexOf( view, node, &value, &bool );
    ok( hr == S_OK && bool && value == 1, "got hr %#lx, %d, %u.\n", hr, bool, value );
    other = as_node( document );
    hr = IVectorView_IXmlNode_IndexOf( view, other, &value, &bool );
    ok( hr == S_OK && !bool && !value, "got hr %#lx, %d, %u.\n", hr, bool, value );
    IXmlNode_Release( other );
    hr = IVectorView_IXmlNode_GetMany( view, 1, 3, many, &value );
    ok( hr == S_OK && value == 1, "got hr %#lx, %u.\n", hr, value );
    IXmlNode_Release( many[0] );
    hr = IVectorView_IXmlNode_GetMany( view, 2, 3, many, &value );
    ok( hr == S_OK && !value, "got hr %#lx, %u.\n", hr, value );
    hr = IVectorView_IXmlNode_GetMany( view, 3, 3, many, &value );
    ok( hr == E_BOUNDS && !value, "got hr %#lx, %u.\n", hr, value );
    IVectorView_IXmlNode_Release( view );
    IXmlNode_Release( node );

    hr = IXmlNodeList_QueryInterface( list, &IID_IIterable_IXmlNode, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterable_IXmlNode_First( iterable, &iterator );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterator_IXmlNode_get_HasCurrent( iterator, &bool );
    ok( hr == S_OK && bool, "got hr %#lx, %d.\n", hr, bool );
    hr = IIterator_IXmlNode_MoveNext( iterator, &bool );
    ok( hr == S_OK && bool, "got hr %#lx, %d.\n", hr, bool );
    hr = IIterator_IXmlNode_get_Current( iterator, &node );
    check_node( hr, node, S_OK, L"<b/>" );
    hr = IIterator_IXmlNode_MoveNext( iterator, &bool );
    ok( hr == S_OK && !bool, "got hr %#lx, %d.\n", hr, bool );
    hr = IIterator_IXmlNode_get_Current( iterator, &node );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    hr = IIterator_IXmlNode_MoveNext( iterator, &bool );
    ok( hr == S_OK && !bool, "got hr %#lx, %d.\n", hr, bool );
    IIterator_IXmlNode_Release( iterator );
    IIterable_IXmlNode_Release( iterable );
    IXmlNodeList_Release( list );
    IXmlDocument_Release( document );
}

static void test_selection(void)
{
    static const struct { const WCHAR *query; const WCHAR *namespaces; HRESULT hr; UINT32 count; } tests[] =
    {
        { L"//b", NULL, S_OK, 2 },
        { L"//none", NULL, S_OK, 0 },
        { L"//p:d", NULL, E_FAIL },
        { L"//q:d", L"xmlns:q='urn:p'", S_OK, 1 },
        { L"//q:d", NULL, E_FAIL },
        { L"(", NULL, E_FAIL },
        { L"", NULL, E_FAIL },
    };
    IXmlDocument *document = create_document( L"<a xmlns:p='urn:p'><b/><p:d/><b/></a>" );
    IXmlNodeSelector *selector;
    IInspectable *namespaces;
    IXmlNodeList *list;
    IXmlNode *node;
    UINT32 i, length;
    HSTRING query;
    HRESULT hr;

    if (!document) return;
    hr = IXmlDocument_QueryInterface( document, &IID_IXmlNodeSelector, (void **)&selector );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", debugstr_w( tests[i].query ) );
        query = hstr( tests[i].query );
        namespaces = tests[i].namespaces ? create_value( tests[i].namespaces ) : NULL;
        node = NULL;
        if (namespaces) hr = IXmlNodeSelector_SelectSingleNodeNS( selector, query, namespaces, &node );
        else hr = IXmlNodeSelector_SelectSingleNode( selector, query, &node );
        ok( hr == tests[i].hr, "got hr %#lx.\n", hr );
        ok( !node == !tests[i].count, "got node %p.\n", node );
        if (node) IXmlNode_Release( node );
        list = NULL;
        if (namespaces) hr = IXmlNodeSelector_SelectNodesNS( selector, query, namespaces, &list );
        else hr = IXmlNodeSelector_SelectNodes( selector, query, &list );
        ok( hr == tests[i].hr, "got hr %#lx.\n", hr );
        ok( !list == !!FAILED(tests[i].hr), "got list %p.\n", list );
        if (list)
        {
            hr = IXmlNodeList_get_Length( list, &length );
            ok( hr == S_OK && length == tests[i].count, "got hr %#lx, length %u.\n", hr, length );
            IXmlNodeList_Release( list );
        }
        if (namespaces) IInspectable_Release( namespaces );
        WindowsDeleteString( query );
        winetest_pop_context();
    }
    IXmlNodeSelector_Release( selector );
    IXmlDocument_Release( document );
}

static void test_tree(void)
{
    IXmlDocument *document = create_document( L"<a><b><c/></b><d/></a>" ), *other = create_document( L"<x><y z='1'>t</y></x>" ), *owner;
    IXmlNode *document_node, *other_node, *root, *b, *c, *d, *q, *y, *node, *parent;
    IXmlDocumentFragment *fragment;
    IXmlNodeSerializer *serializer;
    IXmlCharacterData *data;
    IXmlElement *element;
    IXmlText *text, *text2;
    IInspectable *value;
    HSTRING str, out;
    UINT32 length;
    HRESULT hr;

    if (!document || !other) return;
    document_node = as_node( document );
    other_node = as_node( other );
    IXmlNode_get_FirstChild( document_node, &root );
    IXmlNode_get_FirstChild( root, &b );
    IXmlNode_get_FirstChild( b, &c );
    IXmlNode_get_LastChild( root, &d );
    str = hstr( L"q" );
    hr = IXmlDocument_CreateElement( document, str, &element );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    q = as_node( element );
    IXmlElement_Release( element );

    hr = IXmlNode_AppendChild( c, root, &node );
    check_node( hr, node, 0xc00cf003, NULL );
    hr = IXmlNode_AppendChild( c, c, &node );
    check_node( hr, node, 0xc00cf003, NULL );
    hr = IXmlNode_AppendChild( root, document_node, &node );
    check_node( hr, node, 0xc00cf003, NULL );
    hr = IXmlNode_AppendChild( root, NULL, &node );
    check_node( hr, node, E_INVALIDARG, NULL );
    hr = IXmlNode_AppendChild( document_node, q, &node );
    check_node( hr, node, E_FAIL, NULL );
    hr = IXmlNode_InsertBefore( root, q, c, &node );
    check_node( hr, node, 0xc00cf008, NULL );
    hr = IXmlNode_InsertBefore( root, NULL, b, &node );
    check_node( hr, node, E_INVALIDARG, NULL );
    hr = IXmlNode_InsertBefore( root, q, NULL, &node );
    check_node( hr, node, S_OK, L"<q/>" );
    check_xml( root, L"<a><b><c/></b><d/><q/></a>" );
    hr = IXmlNode_InsertBefore( root, q, b, &node );
    ok( hr == S_OK && node == q, "got hr %#lx, node %p.\n", hr, node );
    if (node) IXmlNode_Release( node );
    check_xml( root, L"<a><q/><b><c/></b><d/></a>" );
    hr = IXmlNode_ReplaceChild( root, q, c, &node );
    check_node( hr, node, 0xc00cf008, NULL );
    hr = IXmlNode_ReplaceChild( root, q, d, &node );
    check_node( hr, node, S_OK, L"<d/>" );
    check_xml( root, L"<a><b><c/></b><q/></a>" );
    hr = IXmlNode_RemoveChild( root, d, &node );
    check_node( hr, node, 0xc00cf008, NULL );
    hr = IXmlNode_RemoveChild( root, NULL, &node );
    check_node( hr, node, E_INVALIDARG, NULL );
    hr = IXmlNode_RemoveChild( root, q, &node );
    check_node( hr, node, S_OK, L"<q/>" );
    hr = IXmlNode_CloneNode( root, TRUE, &node );
    check_node( hr, node, S_OK, L"<a><b><c/></b></a>" );
    hr = IXmlNode_CloneNode( root, FALSE, &node );
    check_node( hr, node, S_OK, L"<a/>" );

    /* nodes of another document */
    IXmlNode_get_FirstChild( other_node, &node );
    IXmlNode_get_FirstChild( node, &y );
    IXmlNode_Release( node );
    hr = IXmlNode_AppendChild( root, y, &node );
    check_node( hr, node, 0xc00cf004, NULL );
    hr = IXmlDocument_ImportNode( document, y, FALSE, &node );
    check_node( hr, node, S_OK, L"<y z=\"1\"/>" );
    hr = IXmlDocument_ImportNode( document, other_node, TRUE, &node );
    check_node( hr, node, 0xc00cf009, NULL );
    hr = IXmlDocument_ImportNode( document, NULL, TRUE, &node );
    check_node( hr, node, E_INVALIDARG, NULL );
    hr = IXmlDocument_ImportNode( document, y, TRUE, &node );
    ok( hr == S_OK && !!node, "got hr %#lx, node %p.\n", hr, node );
    if (node)
    {
        check_xml( node, L"<y z=\"1\">t</y>" );
        hr = IXmlNode_get_ParentNode( node, &parent );
        ok( hr == S_OK && !parent, "got hr %#lx, parent %p.\n", hr, parent );
        hr = IXmlNode_get_OwnerDocument( node, &owner );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        check_same( owner, document );
        IXmlDocument_Release( owner );
        hr = IXmlNode_AppendChild( root, node, &parent );
        check_node( hr, parent, S_OK, L"<y z=\"1\">t</y>" );
        IXmlNode_Release( node );
    }
    check_xml( root, L"<a><b><c/></b><y z=\"1\">t</y></a>" );
    check_xml( other, L"<x><y z=\"1\">t</y></x>" );

    /* text */
    WindowsDeleteString( str );
    str = hstr( L"abc" );
    hr = IXmlDocument_CreateTextNode( document, str, &text );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class( text, L"XmlText" );
    check_interface( text, &IID_IXmlCharacterData, TRUE );
    check_interface( text, &IID_IXmlCDataSection, FALSE );
    node = as_node( text );
    hr = IXmlNode_AppendChild( node, c, &parent );
    check_node( hr, parent, 0xc00cf003, NULL );
    hr = IXmlNode_AppendChild( c, node, &parent );
    check_node( hr, parent, S_OK, L"abc" );
    IXmlNode_Release( node );
    hr = IXmlText_SplitText( text, 9, &text2 );
    check_node( hr, text2, 0xc00cf001, NULL );
    hr = IXmlText_SplitText( text, 2, &text2 );
    check_node( hr, text2, S_OK, L"c" );
    check_xml( c, L"<c>abc</c>" );
    hr = IXmlNode_Normalize( c );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlText_QueryInterface( text, &IID_IXmlCharacterData, (void **)&data );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlCharacterData_put_Data( data, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlCharacterData_get_Length( data, &length );
    ok( hr == S_OK && length == 3, "got hr %#lx, length %u.\n", hr, length );
    out = NULL;
    hr = IXmlCharacterData_SubstringData( data, 1, 9, &out );
    check_string( hr, out, L"bc" );
    hr = IXmlCharacterData_SubstringData( data, 3, 1, &out );
    check_string( hr, out, L"" );
    hr = IXmlCharacterData_SubstringData( data, 4, 1, &out );
    ok( hr == 0xc00cf001, "got hr %#lx.\n", hr );
    hr = IXmlCharacterData_InsertData( data, 4, str );
    ok( hr == 0xc00cf001, "got hr %#lx.\n", hr );
    hr = IXmlCharacterData_DeleteData( data, 4, 1 );
    ok( hr == 0xc00cf001, "got hr %#lx.\n", hr );
    hr = IXmlCharacterData_ReplaceData( data, 4, 1, str );
    ok( hr == 0xc00cf001, "got hr %#lx.\n", hr );
    hr = IXmlCharacterData_DeleteData( data, 1, 9 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlCharacterData_AppendData( data, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    out = NULL;
    hr = IXmlCharacterData_get_Data( data, &out );
    check_string( hr, out, L"aabc" );
    hr = IXmlCharacterData_put_Data( data, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    out = NULL;
    hr = IXmlCharacterData_get_Data( data, &out );
    check_string( hr, out, L"" );
    IXmlCharacterData_Release( data );
    IXmlText_Release( text );

    /* values and inner text */
    value = create_value( L"v" );
    hr = IXmlNode_put_NodeValue( c, value );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    IInspectable_Release( value );
    WindowsDeleteString( str );
    str = hstr( L"in&ner" );
    IXmlNode_QueryInterface( c, &IID_IXmlNodeSerializer, (void **)&serializer );
    hr = IXmlNodeSerializer_put_InnerText( serializer, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_xml( c, L"<c>in&amp;ner</c>" );
    hr = IXmlNodeSerializer_put_InnerText( serializer, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IXmlNodeSerializer_Release( serializer );
    IXmlNode_QueryInterface( document_node, &IID_IXmlNodeSerializer, (void **)&serializer );
    hr = IXmlNodeSerializer_put_InnerText( serializer, str );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    IXmlNodeSerializer_Release( serializer );

    /* a fragment */
    hr = IXmlDocument_CreateDocumentFragment( document, &fragment );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class( fragment, L"XmlDocumentFragment" );
    node = as_node( fragment );
    hr = IXmlNode_AppendChild( node, d, &parent );
    check_node( hr, parent, S_OK, L"<d/>" );
    hr = IXmlNode_AppendChild( node, q, &parent );
    check_node( hr, parent, S_OK, L"<q/>" );
    hr = IXmlNode_AppendChild( b, node, &parent );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (parent) IXmlNode_Release( parent );
    IXmlNode_Release( node );
    IXmlDocumentFragment_Release( fragment );
    IXmlNode_RemoveChild( b, c, &node );
    if (node) IXmlNode_Release( node );
    check_xml( b, L"<b><d/><q/></b>" );

    WindowsDeleteString( str );
    IXmlNode_Release( y );
    IXmlNode_Release( q );
    IXmlNode_Release( d );
    IXmlNode_Release( c );
    IXmlNode_Release( b );
    IXmlNode_Release( root );
    IXmlNode_Release( other_node );
    IXmlNode_Release( document_node );
    IXmlDocument_Release( other );
    IXmlDocument_Release( document );
}

static void test_load(void)
{
    static const struct { const WCHAR *xml; HRESULT hr; const WCHAR *out; BOOL todo_hr; } tests[] =
    {
        { L"<a>", 0xc00ce553, L"", TRUE },
        { L"", 0xc00ce558, L"" },
        { NULL, 0xc00ce558, L"" },
        { L"text", 0xc00ce556, L"" },
        { L"<a/>tail", 0xc00ce556, L"" },
        { L"<a/><b/>", 0xc00ce555, L"" },
        { L"<a/><!DOCTYPE a>", 0xc00ce57e, L"" },
        { L"<a/> \n", S_OK, L"<a/>" },
        { L"<p:a/>", 0xc00ce01d, L"" },
        { L"<a b='1' b='2'/>", 0xc00ce554, L"" },
        { L"<!DOCTYPE a [<!ENTITY e 'v'>]><a>&e;</a>", 0xc00ce584, L"" },
        { L"<a> <b/>\r\n <c> </c></a>", S_OK, L"<a> <b/>\r\n <c> </c></a>" },
        { L"<?xml version=\"1.0\" encoding=\"utf-16\"?><a/>", S_OK, L"<?xml version=\"1.0\" encoding=\"utf-16\"?><a/>" },
        { L"<a xmlns='u'><b/></a>", S_OK, L"<a xmlns=\"u\"><b/></a>" },
        { L"<a>&#x3C;&gt;&quot;\x3c0</a>", S_OK, L"<a>&lt;&gt;\"\x3c0</a>" },
    };
    IXmlLoadSettings *settings;
    IXmlDocumentType *doctype;
    IXmlNamedNodeMap *map;
    IXmlDocument *document;
    IXmlElement *element;
    UINT32 i, depth;
    boolean bool;
    IXmlNode *node;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", debugstr_w( tests[i].xml ) );
        if (!(document = create_document( L"<before/>" ))) return;
        hr = load( document, tests[i].xml, NULL );
        todo_wine_if( tests[i].todo_hr ) ok( hr == tests[i].hr, "got hr %#lx.\n", hr );
        ok( FAILED(hr) == FAILED(tests[i].hr), "got hr %#lx.\n", hr );
        check_xml( document, tests[i].out );
        IXmlDocument_Release( document );
        winetest_pop_context();
    }

    /* the document stays the same object when it is loaded again */
    document = create_document( L"<a/>" );
    hr = load( document, L"<b/>", NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IXmlDocument_get_DocumentElement( document, &element );
    check_xml( element, L"<b/>" );
    node = as_node( element );
    IXmlElement_Release( element );
    {
        IXmlDocument *owner;
        hr = IXmlNode_get_OwnerDocument( node, &owner );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        check_same( owner, document );
        IXmlDocument_Release( owner );
    }
    /* a node keeps its tree */
    IXmlDocument_Release( document );
    check_xml( node, L"<b/>" );
    IXmlNode_Release( node );

    settings = activate( RuntimeClass_Windows_Data_Xml_Dom_XmlLoadSettings, &IID_IXmlLoadSettings );
    if (!settings) return;
    check_class( settings, L"XmlLoadSettings" );
    hr = IXmlLoadSettings_get_MaxElementDepth( settings, &depth );
    ok( hr == S_OK && depth == 256, "got hr %#lx, %u.\n", hr, depth );
    hr = IXmlLoadSettings_get_ProhibitDtd( settings, &bool );
    ok( hr == S_OK && bool, "got hr %#lx, %d.\n", hr, bool );
    hr = IXmlLoadSettings_get_ResolveExternals( settings, &bool );
    ok( hr == S_OK && !bool, "got hr %#lx, %d.\n", hr, bool );
    hr = IXmlLoadSettings_get_ValidateOnParse( settings, &bool );
    ok( hr == S_OK && !bool, "got hr %#lx, %d.\n", hr, bool );
    hr = IXmlLoadSettings_get_ElementContentWhiteSpace( settings, &bool );
    ok( hr == S_OK && bool, "got hr %#lx, %d.\n", hr, bool );

    document = create_document( NULL );
    IXmlLoadSettings_put_MaxElementDepth( settings, 2 );
    hr = load( document, L"<a><b><c/></b></a>", settings );
    ok( hr == 0xc00ce586, "got hr %#lx.\n", hr );
    IXmlLoadSettings_put_MaxElementDepth( settings, 3 );
    hr = load( document, L"<a><b><c/></b></a>", settings );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IXmlLoadSettings_put_MaxElementDepth( settings, 0 );
    hr = load( document, L"<a><b><c/></b></a>", settings );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    IXmlLoadSettings_put_ProhibitDtd( settings, FALSE );
    hr = load( document, L"<!DOCTYPE a [<!ENTITY e 'v'>]><a>&e;</a>", settings );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IXmlDocument_get_Doctype( document, &doctype );
    ok( hr == S_OK && !!doctype, "got hr %#lx, %p.\n", hr, doctype );
    if (doctype)
    {
        check_class( doctype, L"XmlDocumentType" );
        hr = IXmlDocumentType_get_Entities( doctype, &map );
        ok( hr == S_OK && !!map, "got hr %#lx, %p.\n", hr, map );
        if (map)
        {
            hr = IXmlNamedNodeMap_get_Length( map, &depth );
            ok( hr == S_OK && depth == 1, "got hr %#lx, %u.\n", hr, depth );
            hr = IXmlNamedNodeMap_Item( map, 0, &node );
            ok( hr == S_OK && !!node, "got hr %#lx, %p.\n", hr, node );
            if (node)
            {
                check_class( node, L"DtdEntity" );
                check_interface( node, &IID_IDtdEntity, TRUE );
                IXmlNode_Release( node );
            }
            IXmlNamedNodeMap_Release( map );
        }
        IXmlDocumentType_Release( doctype );
    }
    IXmlDocument_Release( document );
    IXmlLoadSettings_Release( settings );
}

START_TEST(xmldom)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    test_document();
    test_element();
    test_lists();
    test_selection();
    test_tree();
    test_load();

    RoUninitialize();
}
