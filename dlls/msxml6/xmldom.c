/* WinRT Windows.Data.Xml.Dom implementation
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
#include "initguid.h"
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "ole2.h"
#include "msxml6.h"

#include "activation.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage_Streams
#include "windows.storage.streams.h"
#include "robuffer.h"
#define WIDL_using_Windows_Data_Xml_Dom
#include "windows.data.xml.dom.h"

#include "wine/debug.h"
#include "wine/rbtree.h"

WINE_DEFAULT_DEBUG_CHANNEL(msxml);

/* What Windows returns for the errors of the W3C document object model, and for a document without content. */
#define DOM_INDEX_SIZE_ERR         ((HRESULT)0xc00cf001)
#define DOM_HIERARCHY_REQUEST_ERR  ((HRESULT)0xc00cf003)
#define DOM_WRONG_DOCUMENT_ERR     ((HRESULT)0xc00cf004)
#define DOM_INVALID_CHARACTER_ERR  ((HRESULT)0xc00cf005)
#define DOM_NOT_FOUND_ERR          ((HRESULT)0xc00cf008)
#define DOM_NOT_SUPPORTED_ERR      ((HRESULT)0xc00cf009)
#define DOM_INUSE_ATTRIBUTE_ERR    ((HRESULT)0xc00cf00a)
#define XML_MISSING_ROOT           ((HRESULT)0xc00ce558)

/* Our msxml3 gives the node behind an interface for this IID, without a reference. It is the node's identity: each
 * query for a node creates a new msxml3 object, where Windows gives the same WinRT object. */
static const GUID IID_domnode = {0x4f2f4ba2,0xb822,0x11df,{0x8b,0x8a,0x68,0x50,0xdf,0xd7,0x20,0x85}};

/* The WinRT objects are agile, the msxml3 nodes are not safe for use from several threads (not even for references to
 * different nodes of a tree). This lock is held for every use of them, and protects the tree of the WinRT nodes. */
static CRITICAL_SECTION dom_cs;
static CRITICAL_SECTION_DEBUG dom_cs_debug =
{
    0, 0, &dom_cs,
    { &dom_cs_debug.ProcessLocksList, &dom_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": dom_cs") }
};
static CRITICAL_SECTION dom_cs = { &dom_cs_debug, -1, 0, 0, 0, 0 };

#define DEFINE_IINSPECTABLE( pfx, iface_type, impl_type, base_iface )                              \
    static inline impl_type *pfx##_from_##iface_type( iface_type *iface )                          \
    {                                                                                              \
        return CONTAINING_RECORD( iface, impl_type, iface_type##_iface );                          \
    }                                                                                              \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )        \
    {                                                                                              \
        return IInspectable_QueryInterface( (IInspectable *)&pfx##_from_##iface_type( iface )->base_iface, iid, out ); \
    }                                                                                              \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                          \
    {                                                                                              \
        return IInspectable_AddRef( (IInspectable *)&pfx##_from_##iface_type( iface )->base_iface ); \
    }                                                                                              \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                         \
    {                                                                                              \
        return IInspectable_Release( (IInspectable *)&pfx##_from_##iface_type( iface )->base_iface ); \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )         \
    {                                                                                              \
        return IInspectable_GetIids( (IInspectable *)&pfx##_from_##iface_type( iface )->base_iface, iid_count, iids ); \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )      \
    {                                                                                              \
        return IInspectable_GetRuntimeClassName( (IInspectable *)&pfx##_from_##iface_type( iface )->base_iface, class_name ); \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )        \
    {                                                                                              \
        return IInspectable_GetTrustLevel( (IInspectable *)&pfx##_from_##iface_type( iface )->base_iface, trust_level ); \
    }

#define IINSPECTABLE_VTBL( pfx ) pfx##_QueryInterface, pfx##_AddRef, pfx##_Release, pfx##_GetIids, pfx##_GetRuntimeClassName, pfx##_GetTrustLevel

struct node
{
    IXmlNode IXmlNode_iface;
    IXmlNodeSelector IXmlNodeSelector_iface;
    IXmlNodeSerializer IXmlNodeSerializer_iface;
    /* only of the nodes of a type, see node_ifaces */
    IXmlDocument IXmlDocument_iface;
    IXmlDocumentIO IXmlDocumentIO_iface;
    IXmlDocumentIO2 IXmlDocumentIO2_iface;
    IXmlElement IXmlElement_iface;
    IXmlAttribute IXmlAttribute_iface;
    IXmlCharacterData IXmlCharacterData_iface;
    IXmlText IXmlText_iface;
    IXmlCDataSection IXmlCDataSection_iface;
    IXmlComment IXmlComment_iface;
    IXmlProcessingInstruction IXmlProcessingInstruction_iface;
    IXmlDocumentFragment IXmlDocumentFragment_iface;
    IXmlDocumentType IXmlDocumentType_iface;
    IXmlEntityReference IXmlEntityReference_iface;
    IDtdEntity IDtdEntity_iface;
    IDtdNotation IDtdNotation_iface;
    LONG ref;

    DOMNodeType type;
    union /* the interface of the type, all of them extend IXMLDOMNode */
    {
        IXMLDOMNode *node;
        IXMLDOMDocument3 *document;
        IXMLDOMElement *element;
        IXMLDOMAttribute *attribute;
        IXMLDOMCharacterData *data;
        IXMLDOMText *text;
        IXMLDOMProcessingInstruction *pi;
        IXMLDOMDocumentType *doctype;
        IXMLDOMEntity *entity;
        IXMLDOMNotation *notation;
    } dom;

    struct rb_entry entry;
    void *key;
};

static int node_compare( const void *key, const struct rb_entry *entry )
{
    const struct node *node = RB_ENTRY_VALUE( entry, const struct node, entry );
    if ((ULONG_PTR)key == (ULONG_PTR)node->key) return 0;
    return (ULONG_PTR)key < (ULONG_PTR)node->key ? -1 : 1;
}

static struct rb_tree nodes = { node_compare };

#define TYPE(x) (1u << NODE_##x)
#define ALL_TYPES (~0u)
static const struct
{
    const GUID *iid;
    size_t offset;
    unsigned int types;
}
node_ifaces[] =
{
    { &IID_IXmlDocument, offsetof( struct node, IXmlDocument_iface ), TYPE(DOCUMENT) },
    { &IID_IXmlNode, offsetof( struct node, IXmlNode_iface ), ALL_TYPES },
    { &IID_IXmlNodeSerializer, offsetof( struct node, IXmlNodeSerializer_iface ), ALL_TYPES },
    { &IID_IXmlNodeSelector, offsetof( struct node, IXmlNodeSelector_iface ), ALL_TYPES },
    { &IID_IXmlDocumentIO, offsetof( struct node, IXmlDocumentIO_iface ), TYPE(DOCUMENT) },
    { &IID_IXmlDocumentIO2, offsetof( struct node, IXmlDocumentIO2_iface ), TYPE(DOCUMENT) },
    { &IID_IXmlElement, offsetof( struct node, IXmlElement_iface ), TYPE(ELEMENT) },
    { &IID_IXmlAttribute, offsetof( struct node, IXmlAttribute_iface ), TYPE(ATTRIBUTE) },
    { &IID_IXmlCharacterData, offsetof( struct node, IXmlCharacterData_iface ), TYPE(TEXT) | TYPE(CDATA_SECTION) | TYPE(COMMENT) },
    { &IID_IXmlText, offsetof( struct node, IXmlText_iface ), TYPE(TEXT) | TYPE(CDATA_SECTION) },
    { &IID_IXmlCDataSection, offsetof( struct node, IXmlCDataSection_iface ), TYPE(CDATA_SECTION) },
    { &IID_IXmlComment, offsetof( struct node, IXmlComment_iface ), TYPE(COMMENT) },
    { &IID_IXmlProcessingInstruction, offsetof( struct node, IXmlProcessingInstruction_iface ), TYPE(PROCESSING_INSTRUCTION) },
    { &IID_IXmlDocumentFragment, offsetof( struct node, IXmlDocumentFragment_iface ), TYPE(DOCUMENT_FRAGMENT) },
    { &IID_IXmlDocumentType, offsetof( struct node, IXmlDocumentType_iface ), TYPE(DOCUMENT_TYPE) },
    { &IID_IXmlEntityReference, offsetof( struct node, IXmlEntityReference_iface ), TYPE(ENTITY_REFERENCE) },
    { &IID_IDtdEntity, offsetof( struct node, IDtdEntity_iface ), TYPE(ENTITY) },
    { &IID_IDtdNotation, offsetof( struct node, IDtdNotation_iface ), TYPE(NOTATION) },
};

static const struct
{
    const WCHAR *name;
    const IID *iid;
}
node_classes[] =
{
    [NODE_ELEMENT]                = { RuntimeClass_Windows_Data_Xml_Dom_XmlElement, &IID_IXMLDOMElement },
    [NODE_ATTRIBUTE]              = { RuntimeClass_Windows_Data_Xml_Dom_XmlAttribute, &IID_IXMLDOMAttribute },
    [NODE_TEXT]                   = { RuntimeClass_Windows_Data_Xml_Dom_XmlText, &IID_IXMLDOMText },
    [NODE_CDATA_SECTION]          = { RuntimeClass_Windows_Data_Xml_Dom_XmlCDataSection, &IID_IXMLDOMCDATASection },
    [NODE_ENTITY_REFERENCE]       = { RuntimeClass_Windows_Data_Xml_Dom_XmlEntityReference, &IID_IXMLDOMNode },
    [NODE_ENTITY]                 = { RuntimeClass_Windows_Data_Xml_Dom_DtdEntity, &IID_IXMLDOMEntity },
    [NODE_PROCESSING_INSTRUCTION] = { RuntimeClass_Windows_Data_Xml_Dom_XmlProcessingInstruction, &IID_IXMLDOMProcessingInstruction },
    [NODE_COMMENT]                = { RuntimeClass_Windows_Data_Xml_Dom_XmlComment, &IID_IXMLDOMComment },
    [NODE_DOCUMENT]               = { RuntimeClass_Windows_Data_Xml_Dom_XmlDocument, &IID_IXMLDOMDocument3 },
    [NODE_DOCUMENT_TYPE]          = { RuntimeClass_Windows_Data_Xml_Dom_XmlDocumentType, &IID_IXMLDOMDocumentType },
    [NODE_DOCUMENT_FRAGMENT]      = { RuntimeClass_Windows_Data_Xml_Dom_XmlDocumentFragment, &IID_IXMLDOMNode },
    [NODE_NOTATION]               = { RuntimeClass_Windows_Data_Xml_Dom_DtdNotation, &IID_IXMLDOMNotation },
};

/* strings */

static HRESULT return_string( HRESULT hr, BSTR str, HSTRING *value )
{
    *value = NULL;
    if (SUCCEEDED(hr)) hr = WindowsCreateString( str, SysStringLen( str ), value );
    SysFreeString( str );
    return hr;
}

static HRESULT return_inspectable( HRESULT hr, BSTR str, IInspectable **value )
{
    static const WCHAR *class_name = RuntimeClass_Windows_Foundation_PropertyValue;
    IPropertyValueStatics *statics;
    HSTRING_HEADER header;
    HSTRING string;

    *value = NULL;
    if (FAILED(hr) || !str)
    {
        SysFreeString( str );
        return FAILED(hr) ? hr : S_OK;
    }
    if (SUCCEEDED(hr = WindowsCreateStringReference( class_name, wcslen( class_name ), &header, &string )) &&
        SUCCEEDED(hr = RoGetActivationFactory( string, &IID_IPropertyValueStatics, (void **)&statics )))
    {
        if (SUCCEEDED(hr = return_string( S_OK, str, &string )))
        {
            hr = IPropertyValueStatics_CreateString( statics, string, value );
            WindowsDeleteString( string );
        }
        IPropertyValueStatics_Release( statics );
    }
    else SysFreeString( str );
    return hr;
}

static HRESULT return_variant( HRESULT hr, VARIANT *var, IInspectable **value )
{
    BSTR str = NULL;
    if (SUCCEEDED(hr) && V_VT(var) == VT_BSTR)
    {
        str = V_BSTR(var);
        V_VT(var) = VT_EMPTY;
    }
    VariantClear( var );
    return return_inspectable( hr, str, value );
}

static BSTR string_to_bstr( HSTRING string )
{
    UINT32 len;
    const WCHAR *buffer = WindowsGetStringRawBuffer( string, &len );
    return SysAllocStringLen( buffer, len );
}

/* the string of an optional object argument, NULL without one */
static HRESULT inspectable_to_bstr( IInspectable *value, BSTR *str )
{
    IPropertyValue *property;
    HSTRING string;
    HRESULT hr;

    *str = NULL;
    if (!value) return S_OK;
    if (FAILED(IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&property ))) return E_INVALIDARG;
    if (SUCCEEDED(hr = IPropertyValue_GetString( property, &string )))
    {
        if (!(*str = string_to_bstr( string ))) hr = E_OUTOFMEMORY;
        WindowsDeleteString( string );
    }
    else hr = E_INVALIDARG;
    IPropertyValue_Release( property );
    return hr;
}

/* nodes; the functions up to the interfaces are called with dom_cs held */

static void *dom_key( void *iface )
{
    void *key = NULL;
    if (FAILED(IUnknown_QueryInterface( (IUnknown *)iface, &IID_domnode, &key ))) return NULL;
    return key;
}

static const struct IXmlNodeVtbl node_vtbl;
static const struct IXmlNodeSelectorVtbl selector_vtbl;
static const struct IXmlNodeSerializerVtbl serializer_vtbl;
static const struct IXmlDocumentVtbl document_vtbl;
static const struct IXmlDocumentIOVtbl document_io_vtbl;
static const struct IXmlDocumentIO2Vtbl document_io2_vtbl;
static const struct IXmlElementVtbl element_vtbl;
static const struct IXmlAttributeVtbl attribute_vtbl;
static const struct IXmlCharacterDataVtbl data_vtbl;
static const struct IXmlTextVtbl text_vtbl;
static const struct IXmlCDataSectionVtbl cdata_vtbl;
static const struct IXmlCommentVtbl comment_vtbl;
static const struct IXmlProcessingInstructionVtbl pi_vtbl;
static const struct IXmlDocumentFragmentVtbl fragment_vtbl;
static const struct IXmlDocumentTypeVtbl doctype_vtbl;
static const struct IXmlEntityReferenceVtbl entity_reference_vtbl;
static const struct IDtdEntityVtbl entity_vtbl;
static const struct IDtdNotationVtbl notation_vtbl;

/* the WinRT object of an msxml3 node, the existing one if there is one */
static HRESULT node_get( IUnknown *dom, struct node **out )
{
    struct rb_entry *entry;
    struct node *node;
    DOMNodeType type;
    IXMLDOMNode *tmp;
    HRESULT hr;
    void *key;

    *out = NULL;
    if (!(key = dom_key( dom )))
    {
        ERR( "Not a node of our msxml3.\n" );
        return E_UNEXPECTED;
    }
    if ((entry = rb_get( &nodes, key )))
    {
        *out = RB_ENTRY_VALUE( entry, struct node, entry );
        InterlockedIncrement( &(*out)->ref );
        return S_OK;
    }

    if (FAILED(hr = IUnknown_QueryInterface( dom, &IID_IXMLDOMNode, (void **)&tmp ))) return hr;
    hr = IXMLDOMNode_get_nodeType( tmp, &type );
    IXMLDOMNode_Release( tmp );
    if (FAILED(hr)) return hr;
    if (type >= ARRAY_SIZE(node_classes) || !node_classes[type].name) return E_UNEXPECTED;

    if (!(node = calloc( 1, sizeof(*node) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = IUnknown_QueryInterface( dom, node_classes[type].iid, (void **)&node->dom.node )))
    {
        free( node );
        return hr;
    }
    node->IXmlNode_iface.lpVtbl = &node_vtbl;
    node->IXmlNodeSelector_iface.lpVtbl = &selector_vtbl;
    node->IXmlNodeSerializer_iface.lpVtbl = &serializer_vtbl;
    node->IXmlDocument_iface.lpVtbl = &document_vtbl;
    node->IXmlDocumentIO_iface.lpVtbl = &document_io_vtbl;
    node->IXmlDocumentIO2_iface.lpVtbl = &document_io2_vtbl;
    node->IXmlElement_iface.lpVtbl = &element_vtbl;
    node->IXmlAttribute_iface.lpVtbl = &attribute_vtbl;
    node->IXmlCharacterData_iface.lpVtbl = &data_vtbl;
    node->IXmlText_iface.lpVtbl = &text_vtbl;
    node->IXmlCDataSection_iface.lpVtbl = &cdata_vtbl;
    node->IXmlComment_iface.lpVtbl = &comment_vtbl;
    node->IXmlProcessingInstruction_iface.lpVtbl = &pi_vtbl;
    node->IXmlDocumentFragment_iface.lpVtbl = &fragment_vtbl;
    node->IXmlDocumentType_iface.lpVtbl = &doctype_vtbl;
    node->IXmlEntityReference_iface.lpVtbl = &entity_reference_vtbl;
    node->IDtdEntity_iface.lpVtbl = &entity_vtbl;
    node->IDtdNotation_iface.lpVtbl = &notation_vtbl;
    node->ref = 1;
    node->type = type;
    node->key = key;
    rb_put( &nodes, key, &node->entry );
    *out = node;
    return S_OK;
}

/* Returns an interface of the WinRT object of an msxml3 node, or NULL without a node. Takes the reference to the node. */
static HRESULT return_node( HRESULT hr, void *dom, REFIID iid, void **out )
{
    struct node *node;

    *out = NULL;
    if (SUCCEEDED(hr)) hr = S_OK;
    if (!dom) return hr;
    if (SUCCEEDED(hr) && SUCCEEDED(hr = node_get( dom, &node )))
    {
        hr = IXmlNode_QueryInterface( &node->IXmlNode_iface, iid, out );
        IXmlNode_Release( &node->IXmlNode_iface );
    }
    IUnknown_Release( (IUnknown *)dom );
    return hr;
}

static void *node_owner_key( struct node *node )
{
    IXMLDOMDocument *document = NULL;
    void *key;

    if (node->type == NODE_DOCUMENT) return node->key;
    if (FAILED(IXMLDOMNode_get_ownerDocument( node->dom.node, &document )) || !document) return NULL;
    key = dom_key( document );
    IXMLDOMDocument_Release( document );
    return key;
}

static BOOL node_is_child( struct node *node, struct node *child )
{
    IXMLDOMNode *parent = NULL;
    BOOL ret;

    if (FAILED(IXMLDOMNode_get_parentNode( child->dom.node, &parent )) || !parent) return FALSE;
    ret = dom_key( parent ) == node->key;
    IXMLDOMNode_Release( parent );
    return ret;
}

static HRESULT node_check_new_child( struct node *node, struct node *child )
{
    IXMLDOMNode *current = node->dom.node, *parent;
    HRESULT hr = S_OK;

    if (!((TYPE(DOCUMENT) | TYPE(DOCUMENT_FRAGMENT) | TYPE(ELEMENT) | TYPE(ATTRIBUTE)) & (1u << node->type)))
        return DOM_HIERARCHY_REQUEST_ERR;
    if ((TYPE(DOCUMENT) | TYPE(ATTRIBUTE) | TYPE(DOCUMENT_TYPE) | TYPE(ENTITY) | TYPE(NOTATION)) & (1u << child->type))
        return DOM_HIERARCHY_REQUEST_ERR;

    /* the child must not be the node or above it */
    IXMLDOMNode_AddRef( current );
    while (current)
    {
        if (dom_key( current ) == child->key) hr = DOM_HIERARCHY_REQUEST_ERR;
        parent = NULL;
        if (SUCCEEDED(hr)) IXMLDOMNode_get_parentNode( current, &parent );
        IXMLDOMNode_Release( current );
        current = parent;
    }
    if (SUCCEEDED(hr) && node_owner_key( node ) != node_owner_key( child )) hr = DOM_WRONG_DOCUMENT_ERR;
    return hr;
}

/* a failure to create or to set something named is about the characters of its name */
static HRESULT name_error( HRESULT hr, HSTRING name )
{
    return FAILED(hr) && hr != E_OUTOFMEMORY && !WindowsIsStringEmpty( name ) ? DOM_INVALID_CHARACTER_ERR : hr;
}

static HRESULT return_node_list( HRESULT hr, IXMLDOMNodeList *list, IXmlNodeList **out );
static HRESULT return_node_map( HRESULT hr, IXMLDOMNamedNodeMap *map, IXmlNamedNodeMap **out );

static inline struct node *impl_from_IXmlNode( IXmlNode *iface )
{
    return CONTAINING_RECORD( iface, struct node, IXmlNode_iface );
}

/* the object behind an argument, NULL for another implementation's */
static struct node *unsafe_impl_from_IXmlNode( IXmlNode *iface )
{
    if (!iface || iface->lpVtbl != &node_vtbl) return NULL;
    return impl_from_IXmlNode( iface );
}

static struct node *unsafe_impl_from_IXmlAttribute( IXmlAttribute *iface )
{
    if (!iface || iface->lpVtbl != &attribute_vtbl) return NULL;
    return CONTAINING_RECORD( iface, struct node, IXmlAttribute_iface );
}

static HRESULT WINAPI node_QueryInterface( IXmlNode *iface, REFIID iid, void **out )
{
    struct node *node = impl_from_IXmlNode( iface );
    unsigned int i;

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = &node->IXmlNode_iface;
    for (i = 0; !*out && i < ARRAY_SIZE(node_ifaces); i++)
        if ((node_ifaces[i].types & (1u << node->type)) && IsEqualGUID( iid, node_ifaces[i].iid ))
            *out = (char *)node + node_ifaces[i].offset;
    if (!*out)
    {
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IXmlNode_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI node_AddRef( IXmlNode *iface )
{
    struct node *node = impl_from_IXmlNode( iface );
    ULONG ref = InterlockedIncrement( &node->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI node_Release( IXmlNode *iface )
{
    struct node *node = impl_from_IXmlNode( iface );
    ULONG ref;

    /* a lookup must not find a node that is going away */
    EnterCriticalSection( &dom_cs );
    if (!(ref = InterlockedDecrement( &node->ref )))
    {
        rb_remove( &nodes, &node->entry );
        IXMLDOMNode_Release( node->dom.node );
    }
    LeaveCriticalSection( &dom_cs );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    if (!ref) free( node );
    return ref;
}

static HRESULT WINAPI node_GetIids( IXmlNode *iface, ULONG *iid_count, IID **iids )
{
    struct node *node = impl_from_IXmlNode( iface );
    unsigned int i, count = 0;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    *iid_count = 0;
    if (!(*iids = CoTaskMemAlloc( ARRAY_SIZE(node_ifaces) * sizeof(**iids) ))) return E_OUTOFMEMORY;
    for (i = 0; i < ARRAY_SIZE(node_ifaces); i++)
        if (node_ifaces[i].types & (1u << node->type)) (*iids)[count++] = *node_ifaces[i].iid;
    *iid_count = count;
    return S_OK;
}

static HRESULT WINAPI node_GetRuntimeClassName( IXmlNode *iface, HSTRING *class_name )
{
    struct node *node = impl_from_IXmlNode( iface );
    const WCHAR *name = node_classes[node->type].name;

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI node_GetTrustLevel( IXmlNode *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI node_get_NodeValue( IXmlNode *iface, IInspectable **value )
{
    struct node *node = impl_from_IXmlNode( iface );
    VARIANT var;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    VariantInit( &var );
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMNode_get_nodeValue( node->dom.node, &var );
    LeaveCriticalSection( &dom_cs );
    return return_variant( hr, &var, value );
}

static HRESULT WINAPI node_put_NodeValue( IXmlNode *iface, IInspectable *value )
{
    struct node *node = impl_from_IXmlNode( iface );
    VARIANT var;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!((TYPE(ATTRIBUTE) | TYPE(TEXT) | TYPE(CDATA_SECTION) | TYPE(COMMENT) | TYPE(PROCESSING_INSTRUCTION)) & (1u << node->type)))
        return E_INVALIDARG;
    V_VT(&var) = VT_BSTR;
    if (FAILED(hr = inspectable_to_bstr( value, &V_BSTR(&var) ))) return hr;
    if (!V_BSTR(&var)) V_BSTR(&var) = SysAllocString( L"" );

    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMNode_put_nodeValue( node->dom.node, var );
    LeaveCriticalSection( &dom_cs );
    VariantClear( &var );
    return hr;
}

static HRESULT WINAPI node_get_NodeType( IXmlNode *iface, NodeType *value )
{
    struct node *node = impl_from_IXmlNode( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    *value = (NodeType)node->type; /* the values are the same */
    return S_OK;
}

static HRESULT WINAPI node_get_NodeName( IXmlNode *iface, HSTRING *value )
{
    struct node *node = impl_from_IXmlNode( iface );
    BSTR str = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMNode_get_nodeName( node->dom.node, &str );
    LeaveCriticalSection( &dom_cs );
    return return_string( hr, str, value );
}

#define DEFINE_NODE_GETTER( name, getter )                                                  \
static HRESULT WINAPI node_get_##name( IXmlNode *iface, IXmlNode **value )                  \
{                                                                                           \
    struct node *node = impl_from_IXmlNode( iface );                                        \
    IXMLDOMNode *dom = NULL;                                                                \
    HRESULT hr;                                                                             \
                                                                                            \
    TRACE( "iface %p, value %p.\n", iface, value );                                         \
                                                                                            \
    if (!value) return E_INVALIDARG;                                                        \
    EnterCriticalSection( &dom_cs );                                                        \
    hr = IXMLDOMNode_get_##getter( node->dom.node, &dom );                                  \
    hr = return_node( hr, dom, &IID_IXmlNode, (void **)value );                             \
    LeaveCriticalSection( &dom_cs );                                                        \
    return hr;                                                                              \
}

DEFINE_NODE_GETTER( ParentNode, parentNode )
DEFINE_NODE_GETTER( FirstChild, firstChild )
DEFINE_NODE_GETTER( LastChild, lastChild )
DEFINE_NODE_GETTER( PreviousSibling, previousSibling )
DEFINE_NODE_GETTER( NextSibling, nextSibling )

static HRESULT WINAPI node_get_ChildNodes( IXmlNode *iface, IXmlNodeList **value )
{
    struct node *node = impl_from_IXmlNode( iface );
    IXMLDOMNodeList *list = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMNode_get_childNodes( node->dom.node, &list );
    hr = return_node_list( hr, list, value );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI node_get_Attributes( IXmlNode *iface, IXmlNamedNodeMap **value )
{
    struct node *node = impl_from_IXmlNode( iface );
    IXMLDOMNamedNodeMap *map = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMNode_get_attributes( node->dom.node, &map );
    hr = return_node_map( hr, map, value );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI node_HasChildNodes( IXmlNode *iface, boolean *value )
{
    struct node *node = impl_from_IXmlNode( iface );
    VARIANT_BOOL has_children = VARIANT_FALSE;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMNode_hasChildNodes( node->dom.node, &has_children );
    LeaveCriticalSection( &dom_cs );
    *value = !!has_children;
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI node_get_OwnerDocument( IXmlNode *iface, IXmlDocument **value )
{
    struct node *node = impl_from_IXmlNode( iface );
    IXMLDOMDocument *document = NULL;
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    if (node->type != NODE_DOCUMENT) hr = IXMLDOMNode_get_ownerDocument( node->dom.node, &document );
    hr = return_node( hr, document, &IID_IXmlDocument, (void **)value );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI node_InsertBefore( IXmlNode *iface, IXmlNode *new_child, IXmlNode *reference_child, IXmlNode **inserted_child )
{
    struct node *node = impl_from_IXmlNode( iface ), *child, *reference;
    IXMLDOMNode *dom = NULL;
    VARIANT var;
    HRESULT hr;

    TRACE( "iface %p, new_child %p, reference_child %p, inserted_child %p.\n", iface, new_child, reference_child, inserted_child );

    if (!inserted_child) return E_INVALIDARG;
    *inserted_child = NULL;
    reference = unsafe_impl_from_IXmlNode( reference_child );
    if (!(child = unsafe_impl_from_IXmlNode( new_child )) || (reference_child && !reference)) return E_INVALIDARG;

    V_VT(&var) = VT_NULL;
    if (reference)
    {
        V_VT(&var) = VT_UNKNOWN;
        V_UNKNOWN(&var) = (IUnknown *)reference->dom.node;
    }
    EnterCriticalSection( &dom_cs );
    if (reference && !node_is_child( node, reference )) hr = DOM_NOT_FOUND_ERR;
    else if (SUCCEEDED(hr = node_check_new_child( node, child )))
    {
        if (reference == child) IXMLDOMNode_AddRef( dom = child->dom.node ); /* it stays where it is */
        else hr = IXMLDOMNode_insertBefore( node->dom.node, child->dom.node, var, &dom );
    }
    hr = return_node( hr, dom, &IID_IXmlNode, (void **)inserted_child );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI node_ReplaceChild( IXmlNode *iface, IXmlNode *new_child, IXmlNode *reference_child, IXmlNode **previous_child )
{
    struct node *node = impl_from_IXmlNode( iface ), *child, *reference;
    IXMLDOMNode *dom = NULL;
    HRESULT hr;

    TRACE( "iface %p, new_child %p, reference_child %p, previous_child %p.\n", iface, new_child, reference_child, previous_child );

    if (!previous_child) return E_INVALIDARG;
    *previous_child = NULL;
    if (!(child = unsafe_impl_from_IXmlNode( new_child )) || !(reference = unsafe_impl_from_IXmlNode( reference_child )))
        return E_INVALIDARG;

    EnterCriticalSection( &dom_cs );
    if (!node_is_child( node, reference )) hr = DOM_NOT_FOUND_ERR;
    else if (SUCCEEDED(hr = node_check_new_child( node, child )))
    {
        if (reference == child) IXMLDOMNode_AddRef( dom = child->dom.node );
        else hr = IXMLDOMNode_replaceChild( node->dom.node, child->dom.node, reference->dom.node, &dom );
    }
    hr = return_node( hr, dom, &IID_IXmlNode, (void **)previous_child );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI node_RemoveChild( IXmlNode *iface, IXmlNode *child_node, IXmlNode **removed_child )
{
    struct node *node = impl_from_IXmlNode( iface ), *child;
    IXMLDOMNode *dom = NULL;
    HRESULT hr;

    TRACE( "iface %p, child_node %p, removed_child %p.\n", iface, child_node, removed_child );

    if (!removed_child) return E_INVALIDARG;
    *removed_child = NULL;
    if (!(child = unsafe_impl_from_IXmlNode( child_node ))) return E_INVALIDARG;

    EnterCriticalSection( &dom_cs );
    if (!node_is_child( node, child )) hr = DOM_NOT_FOUND_ERR;
    else hr = IXMLDOMNode_removeChild( node->dom.node, child->dom.node, &dom );
    hr = return_node( hr, dom, &IID_IXmlNode, (void **)removed_child );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI node_AppendChild( IXmlNode *iface, IXmlNode *new_child, IXmlNode **appended_child )
{
    struct node *node = impl_from_IXmlNode( iface ), *child;
    IXMLDOMNode *dom = NULL;
    HRESULT hr;

    TRACE( "iface %p, new_child %p, appended_child %p.\n", iface, new_child, appended_child );

    if (!appended_child) return E_INVALIDARG;
    *appended_child = NULL;
    if (!(child = unsafe_impl_from_IXmlNode( new_child ))) return E_INVALIDARG;

    EnterCriticalSection( &dom_cs );
    if (SUCCEEDED(hr = node_check_new_child( node, child )))
        hr = IXMLDOMNode_appendChild( node->dom.node, child->dom.node, &dom );
    hr = return_node( hr, dom, &IID_IXmlNode, (void **)appended_child );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI node_CloneNode( IXmlNode *iface, boolean deep, IXmlNode **new_node )
{
    struct node *node = impl_from_IXmlNode( iface );
    IXMLDOMNode *dom = NULL;
    HRESULT hr;

    TRACE( "iface %p, deep %d, new_node %p.\n", iface, deep, new_node );

    if (!new_node) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMNode_cloneNode( node->dom.node, deep ? VARIANT_TRUE : VARIANT_FALSE, &dom );
    hr = return_node( hr, dom, &IID_IXmlNode, (void **)new_node );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI node_get_NamespaceUri( IXmlNode *iface, IInspectable **value )
{
    struct node *node = impl_from_IXmlNode( iface );
    BSTR str = NULL;
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    if (node->type == NODE_ELEMENT || node->type == NODE_ATTRIBUTE)
    {
        EnterCriticalSection( &dom_cs );
        hr = IXMLDOMNode_get_namespaceURI( node->dom.node, &str );
        LeaveCriticalSection( &dom_cs );
    }
    return return_inspectable( hr, str, value );
}

static HRESULT WINAPI node_get_LocalName( IXmlNode *iface, IInspectable **value )
{
    struct node *node = impl_from_IXmlNode( iface );
    BSTR str = NULL;
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    if (node->type == NODE_ELEMENT || node->type == NODE_ATTRIBUTE)
    {
        EnterCriticalSection( &dom_cs );
        hr = IXMLDOMNode_get_baseName( node->dom.node, &str );
        LeaveCriticalSection( &dom_cs );
    }
    return return_inspectable( hr, str, value );
}

static HRESULT WINAPI node_get_Prefix( IXmlNode *iface, IInspectable **value )
{
    struct node *node = impl_from_IXmlNode( iface );
    BSTR str = NULL;
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    if (node->type == NODE_ELEMENT || node->type == NODE_ATTRIBUTE)
    {
        EnterCriticalSection( &dom_cs );
        hr = IXMLDOMNode_get_prefix( node->dom.node, &str );
        LeaveCriticalSection( &dom_cs );
    }
    return return_inspectable( hr, str, value );
}

static HRESULT WINAPI node_Normalize( IXmlNode *iface )
{
    struct node *node = impl_from_IXmlNode( iface );
    IXMLDOMElement *element = NULL;
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &dom_cs );
    if (node->type == NODE_ELEMENT) hr = IXMLDOMElement_normalize( node->dom.element );
    else if (node->type == NODE_DOCUMENT)
    {
        IXMLDOMDocument3_get_documentElement( node->dom.document, &element );
        if (element)
        {
            hr = IXMLDOMElement_normalize( element );
            IXMLDOMElement_Release( element );
        }
    }
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI node_put_Prefix( IXmlNode *iface, IInspectable *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static const struct IXmlNodeVtbl node_vtbl =
{
    IINSPECTABLE_VTBL( node ),
    /* IXmlNode methods */
    node_get_NodeValue,
    node_put_NodeValue,
    node_get_NodeType,
    node_get_NodeName,
    node_get_ParentNode,
    node_get_ChildNodes,
    node_get_FirstChild,
    node_get_LastChild,
    node_get_PreviousSibling,
    node_get_NextSibling,
    node_get_Attributes,
    node_HasChildNodes,
    node_get_OwnerDocument,
    node_InsertBefore,
    node_ReplaceChild,
    node_RemoveChild,
    node_AppendChild,
    node_CloneNode,
    node_get_NamespaceUri,
    node_get_LocalName,
    node_get_Prefix,
    node_Normalize,
    node_put_Prefix,
};

/* IXmlNodeSelector */

DEFINE_IINSPECTABLE( selector, IXmlNodeSelector, struct node, IXmlNode_iface )

static HRESULT node_set_namespaces( struct node *node, const WCHAR *namespaces )
{
    IXMLDOMDocument2 *document2 = NULL;
    IXMLDOMDocument *document = NULL;
    BSTR property;
    VARIANT var;
    HRESULT hr;

    if (node->type == NODE_DOCUMENT) hr = IXMLDOMDocument3_QueryInterface( node->dom.document, &IID_IXMLDOMDocument2, (void **)&document2 );
    else if (SUCCEEDED(hr = IXMLDOMNode_get_ownerDocument( node->dom.node, &document )) && document)
    {
        hr = IXMLDOMDocument_QueryInterface( document, &IID_IXMLDOMDocument2, (void **)&document2 );
        IXMLDOMDocument_Release( document );
    }
    if (!document2) return FAILED(hr) ? hr : E_FAIL;

    V_VT(&var) = VT_BSTR;
    V_BSTR(&var) = SysAllocString( namespaces );
    property = SysAllocString( L"SelectionNamespaces" );
    hr = IXMLDOMDocument2_setProperty( document2, property, var );
    SysFreeString( property );
    VariantClear( &var );
    IXMLDOMDocument2_Release( document2 );
    return hr;
}

static HRESULT node_select( struct node *node, HSTRING xpath, IInspectable *namespaces, IXmlNode **single, IXmlNodeList **list )
{
    IXMLDOMNodeList *dom_list = NULL;
    IXMLDOMNode *dom = NULL;
    BSTR query, ns;
    HRESULT hr;

    if (single) *single = NULL;
    if (list) *list = NULL;
    if (FAILED(hr = inspectable_to_bstr( namespaces, &ns ))) return hr;
    query = string_to_bstr( xpath );

    EnterCriticalSection( &dom_cs );
    if (ns) hr = node_set_namespaces( node, ns );
    if (SUCCEEDED(hr))
    {
        if (WindowsIsStringEmpty( xpath )) hr = E_FAIL;
        else if (single) hr = IXMLDOMNode_selectSingleNode( node->dom.node, query, &dom );
        else hr = IXMLDOMNode_selectNodes( node->dom.node, query, &dom_list );
        if (ns) node_set_namespaces( node, L"" );
    }
    if (FAILED(hr))
    {
        WARN( "Failed to select %s, hr %#lx.\n", debugstr_hstring( xpath ), hr );
        hr = E_FAIL;
    }
    if (single) hr = return_node( hr, dom, &IID_IXmlNode, (void **)single );
    else hr = return_node_list( hr, dom_list, list );
    LeaveCriticalSection( &dom_cs );

    SysFreeString( query );
    SysFreeString( ns );
    return hr;
}

static HRESULT WINAPI selector_SelectSingleNode( IXmlNodeSelector *iface, HSTRING xpath, IXmlNode **node )
{
    TRACE( "iface %p, xpath %s, node %p.\n", iface, debugstr_hstring( xpath ), node );
    return node ? node_select( selector_from_IXmlNodeSelector( iface ), xpath, NULL, node, NULL ) : E_INVALIDARG;
}

static HRESULT WINAPI selector_SelectNodes( IXmlNodeSelector *iface, HSTRING xpath, IXmlNodeList **node_list )
{
    TRACE( "iface %p, xpath %s, node_list %p.\n", iface, debugstr_hstring( xpath ), node_list );
    return node_list ? node_select( selector_from_IXmlNodeSelector( iface ), xpath, NULL, NULL, node_list ) : E_INVALIDARG;
}

static HRESULT WINAPI selector_SelectSingleNodeNS( IXmlNodeSelector *iface, HSTRING xpath, IInspectable *namespaces, IXmlNode **node )
{
    TRACE( "iface %p, xpath %s, namespaces %p, node %p.\n", iface, debugstr_hstring( xpath ), namespaces, node );
    return node ? node_select( selector_from_IXmlNodeSelector( iface ), xpath, namespaces, node, NULL ) : E_INVALIDARG;
}

static HRESULT WINAPI selector_SelectNodesNS( IXmlNodeSelector *iface, HSTRING xpath, IInspectable *namespaces, IXmlNodeList **node_list )
{
    TRACE( "iface %p, xpath %s, namespaces %p, node_list %p.\n", iface, debugstr_hstring( xpath ), namespaces, node_list );
    return node_list ? node_select( selector_from_IXmlNodeSelector( iface ), xpath, namespaces, NULL, node_list ) : E_INVALIDARG;
}

static const struct IXmlNodeSelectorVtbl selector_vtbl =
{
    IINSPECTABLE_VTBL( selector ),
    /* IXmlNodeSelector methods */
    selector_SelectSingleNode,
    selector_SelectNodes,
    selector_SelectSingleNodeNS,
    selector_SelectNodesNS,
};

/* IXmlNodeSerializer */

DEFINE_IINSPECTABLE( serializer, IXmlNodeSerializer, struct node, IXmlNode_iface )

static HRESULT WINAPI serializer_GetXml( IXmlNodeSerializer *iface, HSTRING *outer_xml )
{
    struct node *node = serializer_from_IXmlNodeSerializer( iface );
    BSTR str = NULL;
    HRESULT hr;

    TRACE( "iface %p, outer_xml %p.\n", iface, outer_xml );

    if (!outer_xml) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMNode_get_xml( node->dom.node, &str );
    LeaveCriticalSection( &dom_cs );
    return return_string( hr, str, outer_xml );
}

static HRESULT WINAPI serializer_get_InnerText( IXmlNodeSerializer *iface, HSTRING *value )
{
    struct node *node = serializer_from_IXmlNodeSerializer( iface );
    BSTR str = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMNode_get_text( node->dom.node, &str );
    LeaveCriticalSection( &dom_cs );
    return return_string( hr, str, value );
}

static HRESULT WINAPI serializer_put_InnerText( IXmlNodeSerializer *iface, HSTRING value )
{
    struct node *node = serializer_from_IXmlNodeSerializer( iface );
    HRESULT hr;
    BSTR str;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );

    if ((TYPE(DOCUMENT) | TYPE(DOCUMENT_TYPE) | TYPE(ENTITY) | TYPE(ENTITY_REFERENCE) | TYPE(NOTATION)) & (1u << node->type))
        return E_INVALIDARG;
    if (!(str = string_to_bstr( value ))) return E_OUTOFMEMORY;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMNode_put_text( node->dom.node, str );
    LeaveCriticalSection( &dom_cs );
    SysFreeString( str );
    return hr;
}

static const struct IXmlNodeSerializerVtbl serializer_vtbl =
{
    IINSPECTABLE_VTBL( serializer ),
    /* IXmlNodeSerializer methods */
    serializer_GetXml,
    serializer_get_InnerText,
    serializer_put_InnerText,
};

/* XmlNodeList and XmlNamedNodeMap */

struct node_list
{
    IXmlNodeList IXmlNodeList_iface;        /* one of the two */
    IXmlNamedNodeMap IXmlNamedNodeMap_iface;
    IVectorView_IXmlNode IVectorView_IXmlNode_iface;
    IIterable_IXmlNode IIterable_IXmlNode_iface;
    LONG ref;

    IXMLDOMNodeList *list;
    IXMLDOMNamedNodeMap *map;
};

static HRESULT node_list_length( struct node_list *list, UINT32 *length )
{
    LONG count = 0;
    HRESULT hr;

    EnterCriticalSection( &dom_cs );
    hr = list->list ? IXMLDOMNodeList_get_length( list->list, &count ) : IXMLDOMNamedNodeMap_get_length( list->map, &count );
    LeaveCriticalSection( &dom_cs );
    *length = count;
    return FAILED(hr) ? hr : S_OK;
}

/* gives NULL for an index past the end */
static HRESULT node_list_item( struct node_list *list, UINT32 index, IXmlNode **node )
{
    IXMLDOMNode *dom = NULL;
    HRESULT hr = S_OK;

    EnterCriticalSection( &dom_cs );
    if (index <= LONG_MAX)
        hr = list->list ? IXMLDOMNodeList_get_item( list->list, index, &dom ) : IXMLDOMNamedNodeMap_get_item( list->map, index, &dom );
    hr = return_node( hr, dom, &IID_IXmlNode, (void **)node );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT node_list_get_many( struct node_list *list, UINT32 start, UINT32 count, IXmlNode **items, UINT32 *copied )
{
    UINT32 i;

    for (i = 0; i < count; i++)
        if (FAILED(node_list_item( list, start + i, &items[i] )) || !items[i]) break;
    *copied = i;
    return S_OK;
}

static inline struct node_list *impl_from_IXmlNodeList( IXmlNodeList *iface )
{
    return CONTAINING_RECORD( iface, struct node_list, IXmlNodeList_iface );
}

static HRESULT WINAPI node_list_QueryInterface( IXmlNodeList *iface, REFIID iid, void **out )
{
    struct node_list *list = impl_from_IXmlNodeList( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = &list->IXmlNodeList_iface;
    else if (list->list && IsEqualGUID( iid, &IID_IXmlNodeList )) *out = &list->IXmlNodeList_iface;
    else if (list->map && IsEqualGUID( iid, &IID_IXmlNamedNodeMap )) *out = &list->IXmlNamedNodeMap_iface;
    else if (IsEqualGUID( iid, &IID_IVectorView_IXmlNode )) *out = &list->IVectorView_IXmlNode_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IXmlNode )) *out = &list->IIterable_IXmlNode_iface;
    else
    {
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IXmlNodeList_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI node_list_AddRef( IXmlNodeList *iface )
{
    struct node_list *list = impl_from_IXmlNodeList( iface );
    ULONG ref = InterlockedIncrement( &list->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI node_list_Release( IXmlNodeList *iface )
{
    struct node_list *list = impl_from_IXmlNodeList( iface );
    ULONG ref = InterlockedDecrement( &list->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        EnterCriticalSection( &dom_cs );
        if (list->list) IXMLDOMNodeList_Release( list->list );
        if (list->map) IXMLDOMNamedNodeMap_Release( list->map );
        LeaveCriticalSection( &dom_cs );
        free( list );
    }
    return ref;
}

static HRESULT WINAPI node_list_GetIids( IXmlNodeList *iface, ULONG *iid_count, IID **iids )
{
    struct node_list *list = impl_from_IXmlNodeList( iface );

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    *iid_count = 0;
    if (!(*iids = CoTaskMemAlloc( 3 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = list->list ? IID_IXmlNodeList : IID_IXmlNamedNodeMap;
    (*iids)[1] = IID_IIterable_IXmlNode;
    (*iids)[2] = IID_IVectorView_IXmlNode;
    *iid_count = 3;
    return S_OK;
}

static HRESULT WINAPI node_list_GetRuntimeClassName( IXmlNodeList *iface, HSTRING *class_name )
{
    struct node_list *list = impl_from_IXmlNodeList( iface );
    const WCHAR *name = list->list ? RuntimeClass_Windows_Data_Xml_Dom_XmlNodeList : RuntimeClass_Windows_Data_Xml_Dom_XmlNamedNodeMap;

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI node_list_GetTrustLevel( IXmlNodeList *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI node_list_get_Length( IXmlNodeList *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return value ? node_list_length( impl_from_IXmlNodeList( iface ), value ) : E_INVALIDARG;
}

static HRESULT WINAPI node_list_Item( IXmlNodeList *iface, UINT32 index, IXmlNode **node )
{
    TRACE( "iface %p, index %u, node %p.\n", iface, index, node );
    return node ? node_list_item( impl_from_IXmlNodeList( iface ), index, node ) : E_INVALIDARG;
}

static const struct IXmlNodeListVtbl node_list_vtbl =
{
    IINSPECTABLE_VTBL( node_list ),
    /* IXmlNodeList methods */
    node_list_get_Length,
    node_list_Item,
};

DEFINE_IINSPECTABLE( node_map, IXmlNamedNodeMap, struct node_list, IXmlNodeList_iface )

static HRESULT WINAPI node_map_get_Length( IXmlNamedNodeMap *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return value ? node_list_length( node_map_from_IXmlNamedNodeMap( iface ), value ) : E_INVALIDARG;
}

static HRESULT WINAPI node_map_Item( IXmlNamedNodeMap *iface, UINT32 index, IXmlNode **node )
{
    TRACE( "iface %p, index %u, node %p.\n", iface, index, node );
    return node ? node_list_item( node_map_from_IXmlNamedNodeMap( iface ), index, node ) : E_INVALIDARG;
}

static HRESULT WINAPI node_map_GetNamedItem( IXmlNamedNodeMap *iface, HSTRING name, IXmlNode **node )
{
    struct node_list *list = node_map_from_IXmlNamedNodeMap( iface );
    BSTR str = string_to_bstr( name );
    IXMLDOMNode *dom = NULL;
    HRESULT hr;

    TRACE( "iface %p, name %s, node %p.\n", iface, debugstr_hstring( name ), node );

    if (!node) hr = E_INVALIDARG;
    else
    {
        EnterCriticalSection( &dom_cs );
        hr = IXMLDOMNamedNodeMap_getNamedItem( list->map, str, &dom );
        hr = return_node( hr, dom, &IID_IXmlNode, (void **)node );
        LeaveCriticalSection( &dom_cs );
    }
    SysFreeString( str );
    return hr;
}

static HRESULT WINAPI node_map_SetNamedItem( IXmlNamedNodeMap *iface, IXmlNode *node, IXmlNode **previous_node )
{
    struct node_list *list = node_map_from_IXmlNamedNodeMap( iface );
    struct node *item = unsafe_impl_from_IXmlNode( node );
    IXMLDOMNode *dom = NULL, *previous = NULL;
    BSTR name = NULL;
    HRESULT hr;

    TRACE( "iface %p, node %p, previous_node %p.\n", iface, node, previous_node );

    if (!previous_node) return E_INVALIDARG;
    *previous_node = NULL;
    if (!item) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    if (SUCCEEDED(hr = IXMLDOMNode_get_nodeName( item->dom.node, &name )))
    {
        IXMLDOMNamedNodeMap_getNamedItem( list->map, name, &previous );
        hr = IXMLDOMNamedNodeMap_setNamedItem( list->map, item->dom.node, &dom );
        if (dom) IXMLDOMNode_Release( dom );
    }
    hr = return_node( hr, previous, &IID_IXmlNode, (void **)previous_node );
    LeaveCriticalSection( &dom_cs );
    SysFreeString( name );
    return hr;
}

static HRESULT WINAPI node_map_RemoveNamedItem( IXmlNamedNodeMap *iface, HSTRING name, IXmlNode **previous_node )
{
    struct node_list *list = node_map_from_IXmlNamedNodeMap( iface );
    BSTR str = string_to_bstr( name );
    IXMLDOMNode *dom = NULL;
    HRESULT hr;

    TRACE( "iface %p, name %s, previous_node %p.\n", iface, debugstr_hstring( name ), previous_node );

    if (!previous_node) hr = E_INVALIDARG;
    else
    {
        EnterCriticalSection( &dom_cs );
        hr = IXMLDOMNamedNodeMap_removeNamedItem( list->map, str, &dom );
        if (SUCCEEDED(hr) && !dom) hr = DOM_NOT_FOUND_ERR;
        hr = return_node( hr, dom, &IID_IXmlNode, (void **)previous_node );
        LeaveCriticalSection( &dom_cs );
    }
    SysFreeString( str );
    return hr;
}

static HRESULT node_map_qualified_item( struct node_list *list, IInspectable *namespace_uri, HSTRING name, BOOL remove, IXmlNode **node )
{
    IXMLDOMNode *dom = NULL;
    BSTR str, uri;
    HRESULT hr;

    *node = NULL;
    if (FAILED(hr = inspectable_to_bstr( namespace_uri, &uri ))) return hr;
    str = string_to_bstr( name );

    EnterCriticalSection( &dom_cs );
    if (remove)
    {
        hr = IXMLDOMNamedNodeMap_getQualifiedItem( list->map, str, uri, &dom );
        if (dom) hr = IXMLDOMNamedNodeMap_removeQualifiedItem( list->map, str, uri, NULL );
        else if (SUCCEEDED(hr)) hr = DOM_NOT_FOUND_ERR;
    }
    else hr = IXMLDOMNamedNodeMap_getQualifiedItem( list->map, str, uri, &dom );
    hr = return_node( hr, dom, &IID_IXmlNode, (void **)node );
    LeaveCriticalSection( &dom_cs );

    SysFreeString( str );
    SysFreeString( uri );
    return hr;
}

static HRESULT WINAPI node_map_GetNamedItemNS( IXmlNamedNodeMap *iface, IInspectable *namespace_uri, HSTRING name, IXmlNode **node )
{
    TRACE( "iface %p, namespace_uri %p, name %s, node %p.\n", iface, namespace_uri, debugstr_hstring( name ), node );
    return node ? node_map_qualified_item( node_map_from_IXmlNamedNodeMap( iface ), namespace_uri, name, FALSE, node ) : E_INVALIDARG;
}

static HRESULT WINAPI node_map_RemoveNamedItemNS( IXmlNamedNodeMap *iface, IInspectable *namespace_uri, HSTRING name, IXmlNode **previous_node )
{
    TRACE( "iface %p, namespace_uri %p, name %s, previous_node %p.\n", iface, namespace_uri, debugstr_hstring( name ), previous_node );
    return previous_node ? node_map_qualified_item( node_map_from_IXmlNamedNodeMap( iface ), namespace_uri, name, TRUE, previous_node ) : E_INVALIDARG;
}

static const struct IXmlNamedNodeMapVtbl node_map_vtbl =
{
    IINSPECTABLE_VTBL( node_map ),
    /* IXmlNamedNodeMap methods */
    node_map_get_Length,
    node_map_Item,
    node_map_GetNamedItem,
    node_map_SetNamedItem,
    node_map_RemoveNamedItem,
    node_map_GetNamedItemNS,
    node_map_RemoveNamedItemNS,
    node_map_SetNamedItem,
};

DEFINE_IINSPECTABLE( view, IVectorView_IXmlNode, struct node_list, IXmlNodeList_iface )

static HRESULT WINAPI view_GetAt( IVectorView_IXmlNode *iface, UINT32 index, IXmlNode **value )
{
    HRESULT hr;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    hr = node_list_item( view_from_IVectorView_IXmlNode( iface ), index, value );
    return SUCCEEDED(hr) && !*value ? E_BOUNDS : hr;
}

static HRESULT WINAPI view_get_Size( IVectorView_IXmlNode *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return value ? node_list_length( view_from_IVectorView_IXmlNode( iface ), value ) : E_INVALIDARG;
}

static HRESULT WINAPI view_IndexOf( IVectorView_IXmlNode *iface, IXmlNode *element, UINT32 *index, BOOLEAN *found )
{
    struct node_list *list = view_from_IVectorView_IXmlNode( iface );
    IXmlNode *node;
    UINT32 i;

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    if (!index || !found) return E_INVALIDARG;
    *index = 0;
    *found = FALSE;
    for (i = 0; !*found && SUCCEEDED(node_list_item( list, i, &node )) && node; i++)
    {
        if (node == element)
        {
            *index = i;
            *found = TRUE;
        }
        IXmlNode_Release( node );
    }
    return S_OK;
}

static HRESULT WINAPI view_GetMany( IVectorView_IXmlNode *iface, UINT32 start_index, UINT32 items_size, IXmlNode **items, UINT32 *count )
{
    struct node_list *list = view_from_IVectorView_IXmlNode( iface );
    UINT32 length;
    HRESULT hr;

    TRACE( "iface %p, start_index %u, items_size %u, items %p, count %p.\n", iface, start_index, items_size, items, count );

    *count = 0;
    if (FAILED(hr = node_list_length( list, &length ))) return hr;
    if (start_index > length) return E_BOUNDS;
    return node_list_get_many( list, start_index, items_size, items, count );
}

static const struct IVectorView_IXmlNodeVtbl view_vtbl =
{
    IINSPECTABLE_VTBL( view ),
    /* IVectorView<IXmlNode> methods */
    view_GetAt,
    view_get_Size,
    view_IndexOf,
    view_GetMany,
};

struct iterator
{
    IIterator_IXmlNode IIterator_IXmlNode_iface;
    LONG ref;

    struct node_list *list;
    UINT32 index;
};

static inline struct iterator *impl_from_IIterator_IXmlNode( IIterator_IXmlNode *iface )
{
    return CONTAINING_RECORD( iface, struct iterator, IIterator_IXmlNode_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_IXmlNode *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IIterator_IXmlNode ))
    {
        IIterator_IXmlNode_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_IXmlNode *iface )
{
    struct iterator *iterator = impl_from_IIterator_IXmlNode( iface );
    ULONG ref = InterlockedIncrement( &iterator->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI iterator_Release( IIterator_IXmlNode *iface )
{
    struct iterator *iterator = impl_from_IIterator_IXmlNode( iface );
    ULONG ref = InterlockedDecrement( &iterator->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IXmlNodeList_Release( &iterator->list->IXmlNodeList_iface );
        free( iterator );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_IXmlNode *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_IXmlNode *iface, HSTRING *class_name )
{
    static const WCHAR *name = L"Windows.Foundation.Collections.IIterator`1<Windows.Data.Xml.Dom.IXmlNode>";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_IXmlNode *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterator_get_Current( IIterator_IXmlNode *iface, IXmlNode **value )
{
    struct iterator *iterator = impl_from_IIterator_IXmlNode( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    hr = node_list_item( iterator->list, iterator->index, value );
    return SUCCEEDED(hr) && !*value ? E_BOUNDS : hr;
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_IXmlNode *iface, boolean *value )
{
    struct iterator *iterator = impl_from_IIterator_IXmlNode( iface );
    UINT32 length;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = FALSE;
    if (SUCCEEDED(hr = node_list_length( iterator->list, &length ))) *value = iterator->index < length;
    return hr;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_IXmlNode *iface, boolean *value )
{
    struct iterator *iterator = impl_from_IIterator_IXmlNode( iface );
    UINT32 length;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = FALSE;
    if (FAILED(hr = node_list_length( iterator->list, &length ))) return hr;
    if (iterator->index < length) iterator->index++;
    *value = iterator->index < length;
    return S_OK;
}

static HRESULT WINAPI iterator_GetMany( IIterator_IXmlNode *iface, UINT32 items_size, IXmlNode **items, UINT32 *count )
{
    struct iterator *iterator = impl_from_IIterator_IXmlNode( iface );
    HRESULT hr;

    TRACE( "iface %p, items_size %u, items %p, count %p.\n", iface, items_size, items, count );

    hr = node_list_get_many( iterator->list, iterator->index, items_size, items, count );
    iterator->index += *count;
    return hr;
}

static const struct IIterator_IXmlNodeVtbl iterator_vtbl =
{
    IINSPECTABLE_VTBL( iterator ),
    /* IIterator<IXmlNode> methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

DEFINE_IINSPECTABLE( iterable, IIterable_IXmlNode, struct node_list, IXmlNodeList_iface )

static HRESULT WINAPI iterable_First( IIterable_IXmlNode *iface, IIterator_IXmlNode **value )
{
    struct node_list *list = iterable_from_IIterable_IXmlNode( iface );
    struct iterator *iterator;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!(iterator = calloc( 1, sizeof(*iterator) ))) return E_OUTOFMEMORY;
    iterator->IIterator_IXmlNode_iface.lpVtbl = &iterator_vtbl;
    iterator->ref = 1;
    IXmlNodeList_AddRef( &list->IXmlNodeList_iface );
    iterator->list = list;
    *value = &iterator->IIterator_IXmlNode_iface;
    return S_OK;
}

static const struct IIterable_IXmlNodeVtbl iterable_vtbl =
{
    IINSPECTABLE_VTBL( iterable ),
    /* IIterable<IXmlNode> methods */
    iterable_First,
};

static struct node_list *node_list_create(void)
{
    struct node_list *list;

    if (!(list = calloc( 1, sizeof(*list) ))) return NULL;
    list->IXmlNodeList_iface.lpVtbl = &node_list_vtbl;
    list->IXmlNamedNodeMap_iface.lpVtbl = &node_map_vtbl;
    list->IVectorView_IXmlNode_iface.lpVtbl = &view_vtbl;
    list->IIterable_IXmlNode_iface.lpVtbl = &iterable_vtbl;
    list->ref = 1;
    return list;
}

/* These two take the reference to the msxml3 object. */
static HRESULT return_node_list( HRESULT hr, IXMLDOMNodeList *dom, IXmlNodeList **out )
{
    struct node_list *list;

    *out = NULL;
    if (SUCCEEDED(hr)) hr = S_OK;
    if (!dom) return hr;
    if (SUCCEEDED(hr) && (list = node_list_create()))
    {
        list->list = dom;
        *out = &list->IXmlNodeList_iface;
        return S_OK;
    }
    IXMLDOMNodeList_Release( dom );
    return FAILED(hr) ? hr : E_OUTOFMEMORY;
}

static HRESULT return_node_map( HRESULT hr, IXMLDOMNamedNodeMap *dom, IXmlNamedNodeMap **out )
{
    struct node_list *list;

    *out = NULL;
    if (SUCCEEDED(hr)) hr = S_OK;
    if (!dom) return hr;
    if (SUCCEEDED(hr) && (list = node_list_create()))
    {
        list->map = dom;
        *out = &list->IXmlNamedNodeMap_iface;
        return S_OK;
    }
    IXMLDOMNamedNodeMap_Release( dom );
    return FAILED(hr) ? hr : E_OUTOFMEMORY;
}

/* IXmlAttribute */

DEFINE_IINSPECTABLE( attribute, IXmlAttribute, struct node, IXmlNode_iface )

static HRESULT WINAPI attribute_get_Name( IXmlAttribute *iface, HSTRING *value )
{
    return node_get_NodeName( &attribute_from_IXmlAttribute( iface )->IXmlNode_iface, value );
}

static HRESULT WINAPI attribute_get_Specified( IXmlAttribute *iface, boolean *value )
{
    struct node *node = attribute_from_IXmlAttribute( iface );
    VARIANT_BOOL specified = VARIANT_TRUE;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMAttribute_get_specified( node->dom.attribute, &specified );
    LeaveCriticalSection( &dom_cs );
    *value = !!specified;
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI attribute_get_Value( IXmlAttribute *iface, HSTRING *value )
{
    return serializer_get_InnerText( &attribute_from_IXmlAttribute( iface )->IXmlNodeSerializer_iface, value );
}

static HRESULT WINAPI attribute_put_Value( IXmlAttribute *iface, HSTRING value )
{
    return serializer_put_InnerText( &attribute_from_IXmlAttribute( iface )->IXmlNodeSerializer_iface, value );
}

static const struct IXmlAttributeVtbl attribute_vtbl =
{
    IINSPECTABLE_VTBL( attribute ),
    /* IXmlAttribute methods */
    attribute_get_Name,
    attribute_get_Specified,
    attribute_get_Value,
    attribute_put_Value,
};

/* IXmlElement */

DEFINE_IINSPECTABLE( element, IXmlElement, struct node, IXmlNode_iface )

/* An attribute of an element, by its qualified name or by local name and namespace; NULL in *attribute without one. */
static HRESULT element_find_attribute( struct node *node, HSTRING name, BOOL qualified, IInspectable *namespace_uri, IXMLDOMNode **attribute )
{
    IXMLDOMNamedNodeMap *map = NULL;
    BSTR str, uri = NULL;
    HRESULT hr;

    *attribute = NULL;
    if (WindowsIsStringEmpty( name )) return S_OK;
    if (FAILED(hr = inspectable_to_bstr( namespace_uri, &uri ))) return hr;
    str = string_to_bstr( name );
    if (SUCCEEDED(hr = IXMLDOMElement_get_attributes( node->dom.element, &map )) && map)
    {
        if (qualified) hr = IXMLDOMNamedNodeMap_getNamedItem( map, str, attribute );
        else hr = IXMLDOMNamedNodeMap_getQualifiedItem( map, str, uri, attribute );
        IXMLDOMNamedNodeMap_Release( map );
    }
    SysFreeString( str );
    SysFreeString( uri );
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT element_get_value( struct node *node, HSTRING name, BOOL qualified, IInspectable *namespace_uri, HSTRING *value )
{
    IXMLDOMNode *attribute;
    BSTR str = NULL;
    HRESULT hr;

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    if (SUCCEEDED(hr = element_find_attribute( node, name, qualified, namespace_uri, &attribute )) && attribute)
    {
        hr = IXMLDOMNode_get_text( attribute, &str );
        IXMLDOMNode_Release( attribute );
    }
    LeaveCriticalSection( &dom_cs );
    return return_string( hr, str, value );
}

static HRESULT element_get_node( struct node *node, HSTRING name, BOOL qualified, IInspectable *namespace_uri, IXmlAttribute **value )
{
    IXMLDOMNode *attribute;
    HRESULT hr;

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = element_find_attribute( node, name, qualified, namespace_uri, &attribute );
    hr = return_node( hr, attribute, &IID_IXmlAttribute, (void **)value );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT element_remove( struct node *node, HSTRING name, BOOL qualified, IInspectable *namespace_uri )
{
    IXMLDOMNode *attribute;
    HRESULT hr;

    EnterCriticalSection( &dom_cs );
    if (SUCCEEDED(hr = element_find_attribute( node, name, qualified, namespace_uri, &attribute )) && attribute)
    {
        hr = IXMLDOMElement_removeAttributeNode( node->dom.element, (IXMLDOMAttribute *)attribute, NULL );
        IXMLDOMNode_Release( attribute );
    }
    LeaveCriticalSection( &dom_cs );
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI element_get_TagName( IXmlElement *iface, HSTRING *value )
{
    return node_get_NodeName( &element_from_IXmlElement( iface )->IXmlNode_iface, value );
}

static HRESULT WINAPI element_GetAttribute( IXmlElement *iface, HSTRING attribute_name, HSTRING *attribute_value )
{
    TRACE( "iface %p, attribute_name %s, attribute_value %p.\n", iface, debugstr_hstring( attribute_name ), attribute_value );
    return element_get_value( element_from_IXmlElement( iface ), attribute_name, TRUE, NULL, attribute_value );
}

static HRESULT WINAPI element_SetAttribute( IXmlElement *iface, HSTRING attribute_name, HSTRING attribute_value )
{
    struct node *node = element_from_IXmlElement( iface );
    VARIANT var;
    HRESULT hr;
    BSTR name;

    TRACE( "iface %p, attribute_name %s, attribute_value %s.\n", iface, debugstr_hstring( attribute_name ), debugstr_hstring( attribute_value ) );

    if (WindowsIsStringEmpty( attribute_name )) return E_INVALIDARG;
    name = string_to_bstr( attribute_name );
    V_VT(&var) = VT_BSTR;
    V_BSTR(&var) = string_to_bstr( attribute_value );
    EnterCriticalSection( &dom_cs );
    hr = name_error( IXMLDOMElement_setAttribute( node->dom.element, name, var ), attribute_name );
    LeaveCriticalSection( &dom_cs );
    VariantClear( &var );
    SysFreeString( name );
    return hr;
}

static HRESULT WINAPI element_RemoveAttribute( IXmlElement *iface, HSTRING attribute_name )
{
    TRACE( "iface %p, attribute_name %s.\n", iface, debugstr_hstring( attribute_name ) );
    return element_remove( element_from_IXmlElement( iface ), attribute_name, TRUE, NULL );
}

static HRESULT WINAPI element_GetAttributeNode( IXmlElement *iface, HSTRING attribute_name, IXmlAttribute **attribute_node )
{
    TRACE( "iface %p, attribute_name %s, attribute_node %p.\n", iface, debugstr_hstring( attribute_name ), attribute_node );
    return element_get_node( element_from_IXmlElement( iface ), attribute_name, TRUE, NULL, attribute_node );
}

static HRESULT WINAPI element_SetAttributeNode( IXmlElement *iface, IXmlAttribute *new_attribute, IXmlAttribute **previous_attribute )
{
    struct node *node = element_from_IXmlElement( iface ), *attribute;
    IXMLDOMAttribute *previous = NULL;
    HRESULT hr;

    TRACE( "iface %p, new_attribute %p, previous_attribute %p.\n", iface, new_attribute, previous_attribute );

    if (!previous_attribute) return E_INVALIDARG;
    *previous_attribute = NULL;
    if (!(attribute = unsafe_impl_from_IXmlAttribute( new_attribute ))) return E_INVALIDARG;

    EnterCriticalSection( &dom_cs );
    if (node_owner_key( node ) != node_owner_key( attribute )) hr = DOM_WRONG_DOCUMENT_ERR;
    else
    {
        hr = IXMLDOMElement_setAttributeNode( node->dom.element, attribute->dom.attribute, &previous );
        if (hr == E_FAIL) hr = DOM_INUSE_ATTRIBUTE_ERR;
    }
    hr = return_node( hr, previous, &IID_IXmlAttribute, (void **)previous_attribute );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI element_RemoveAttributeNode( IXmlElement *iface, IXmlAttribute *attribute_node, IXmlAttribute **removed_attribute )
{
    struct node *node = element_from_IXmlElement( iface ), *attribute;
    IXMLDOMAttribute *removed = NULL;
    HRESULT hr;

    TRACE( "iface %p, attribute_node %p, removed_attribute %p.\n", iface, attribute_node, removed_attribute );

    if (!removed_attribute) return E_INVALIDARG;
    *removed_attribute = NULL;
    if (!(attribute = unsafe_impl_from_IXmlAttribute( attribute_node ))) return E_INVALIDARG;

    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMElement_removeAttributeNode( node->dom.element, attribute->dom.attribute, &removed );
    if (!removed) hr = DOM_NOT_FOUND_ERR;
    hr = return_node( hr, removed, &IID_IXmlAttribute, (void **)removed_attribute );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

/* no name gives an empty list, where msxml3 fails or gives every node */
static HRESULT node_select_none( struct node *node, IXMLDOMNodeList **list )
{
    BSTR query = SysAllocString( L"*[false()]" );
    HRESULT hr = IXMLDOMNode_selectNodes( node->dom.node, query, list );
    SysFreeString( query );
    return hr;
}

static HRESULT WINAPI element_GetElementsByTagName( IXmlElement *iface, HSTRING tag_name, IXmlNodeList **elements )
{
    struct node *node = element_from_IXmlElement( iface );
    BSTR name = string_to_bstr( tag_name );
    IXMLDOMNodeList *list = NULL;
    HRESULT hr = E_INVALIDARG;

    TRACE( "iface %p, tag_name %s, elements %p.\n", iface, debugstr_hstring( tag_name ), elements );

    if (elements)
    {
        EnterCriticalSection( &dom_cs );
        if (WindowsIsStringEmpty( tag_name )) hr = node_select_none( node, &list );
        else hr = IXMLDOMElement_getElementsByTagName( node->dom.element, name, &list );
        hr = return_node_list( hr, list, elements );
        LeaveCriticalSection( &dom_cs );
    }
    SysFreeString( name );
    return hr;
}

static HRESULT document_create_node( IXMLDOMDocument *document, DOMNodeType type, IInspectable *namespace_uri, HSTRING name, IXMLDOMNode **node )
{
    VARIANT var;
    BSTR str, uri;
    HRESULT hr;

    *node = NULL;
    if (FAILED(hr = inspectable_to_bstr( namespace_uri, &uri ))) return hr;
    str = string_to_bstr( name );
    V_VT(&var) = VT_I4;
    V_I4(&var) = type;
    hr = name_error( IXMLDOMDocument_createNode( document, var, str, uri, node ), name );
    SysFreeString( str );
    SysFreeString( uri );
    return hr;
}

static HRESULT WINAPI element_SetAttributeNS( IXmlElement *iface, IInspectable *namespace_uri, HSTRING qualified_name, HSTRING value )
{
    struct node *node = element_from_IXmlElement( iface );
    IXMLDOMAttribute *attribute = NULL, *previous = NULL;
    IXMLDOMDocument *document = NULL;
    IXMLDOMNode *dom = NULL;
    BSTR str;
    HRESULT hr;

    TRACE( "iface %p, namespace_uri %p, qualified_name %s, value %s.\n", iface, namespace_uri, debugstr_hstring( qualified_name ), debugstr_hstring( value ) );

    if (WindowsIsStringEmpty( qualified_name )) return E_INVALIDARG;
    str = string_to_bstr( value );
    EnterCriticalSection( &dom_cs );
    if (SUCCEEDED(hr = IXMLDOMElement_get_ownerDocument( node->dom.element, &document )) &&
        SUCCEEDED(hr = document_create_node( document, NODE_ATTRIBUTE, namespace_uri, qualified_name, &dom )) &&
        SUCCEEDED(hr = IXMLDOMNode_put_text( dom, str )) &&
        SUCCEEDED(hr = IXMLDOMNode_QueryInterface( dom, &IID_IXMLDOMAttribute, (void **)&attribute )))
        hr = IXMLDOMElement_setAttributeNode( node->dom.element, attribute, &previous );
    if (previous) IXMLDOMAttribute_Release( previous );
    if (attribute) IXMLDOMAttribute_Release( attribute );
    if (dom) IXMLDOMNode_Release( dom );
    if (document) IXMLDOMDocument_Release( document );
    LeaveCriticalSection( &dom_cs );
    SysFreeString( str );
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI element_GetAttributeNS( IXmlElement *iface, IInspectable *namespace_uri, HSTRING local_name, HSTRING *value )
{
    TRACE( "iface %p, namespace_uri %p, local_name %s, value %p.\n", iface, namespace_uri, debugstr_hstring( local_name ), value );
    return element_get_value( element_from_IXmlElement( iface ), local_name, FALSE, namespace_uri, value );
}

static HRESULT WINAPI element_RemoveAttributeNS( IXmlElement *iface, IInspectable *namespace_uri, HSTRING local_name )
{
    TRACE( "iface %p, namespace_uri %p, local_name %s.\n", iface, namespace_uri, debugstr_hstring( local_name ) );
    return element_remove( element_from_IXmlElement( iface ), local_name, FALSE, namespace_uri );
}

static HRESULT WINAPI element_GetAttributeNodeNS( IXmlElement *iface, IInspectable *namespace_uri, HSTRING local_name, IXmlAttribute **attribute )
{
    TRACE( "iface %p, namespace_uri %p, local_name %s, attribute %p.\n", iface, namespace_uri, debugstr_hstring( local_name ), attribute );
    return element_get_node( element_from_IXmlElement( iface ), local_name, FALSE, namespace_uri, attribute );
}

static const struct IXmlElementVtbl element_vtbl =
{
    IINSPECTABLE_VTBL( element ),
    /* IXmlElement methods */
    element_get_TagName,
    element_GetAttribute,
    element_SetAttribute,
    element_RemoveAttribute,
    element_GetAttributeNode,
    element_SetAttributeNode,
    element_RemoveAttributeNode,
    element_GetElementsByTagName,
    element_SetAttributeNS,
    element_GetAttributeNS,
    element_RemoveAttributeNS,
    element_SetAttributeNode,
    element_GetAttributeNodeNS,
};

/* IXmlCharacterData, IXmlText, IXmlCDataSection and IXmlComment */

DEFINE_IINSPECTABLE( data, IXmlCharacterData, struct node, IXmlNode_iface )

static HRESULT data_error( HRESULT hr )
{
    if (hr == E_INVALIDARG) return DOM_INDEX_SIZE_ERR;
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI data_get_Data( IXmlCharacterData *iface, HSTRING *value )
{
    struct node *node = data_from_IXmlCharacterData( iface );
    BSTR str = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMCharacterData_get_data( node->dom.data, &str );
    LeaveCriticalSection( &dom_cs );
    return return_string( hr, str, value );
}

static HRESULT WINAPI data_put_Data( IXmlCharacterData *iface, HSTRING value )
{
    struct node *node = data_from_IXmlCharacterData( iface );
    BSTR str = string_to_bstr( value );
    HRESULT hr;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );

    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMCharacterData_put_data( node->dom.data, str );
    LeaveCriticalSection( &dom_cs );
    SysFreeString( str );
    return hr;
}

static HRESULT WINAPI data_get_Length( IXmlCharacterData *iface, UINT32 *value )
{
    struct node *node = data_from_IXmlCharacterData( iface );
    LONG length = 0;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMCharacterData_get_length( node->dom.data, &length );
    LeaveCriticalSection( &dom_cs );
    *value = length;
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI data_SubstringData( IXmlCharacterData *iface, UINT32 offset, UINT32 count, HSTRING *data )
{
    struct node *node = data_from_IXmlCharacterData( iface );
    BSTR str = NULL;
    HRESULT hr;

    TRACE( "iface %p, offset %u, count %u, data %p.\n", iface, offset, count, data );

    if (!data) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = data_error( IXMLDOMCharacterData_substringData( node->dom.data, offset, min( count, LONG_MAX ), &str ) );
    LeaveCriticalSection( &dom_cs );
    return return_string( hr, str, data );
}

static HRESULT WINAPI data_AppendData( IXmlCharacterData *iface, HSTRING data )
{
    struct node *node = data_from_IXmlCharacterData( iface );
    BSTR str = string_to_bstr( data );
    HRESULT hr;

    TRACE( "iface %p, data %s.\n", iface, debugstr_hstring( data ) );

    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMCharacterData_appendData( node->dom.data, str );
    LeaveCriticalSection( &dom_cs );
    SysFreeString( str );
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI data_InsertData( IXmlCharacterData *iface, UINT32 offset, HSTRING data )
{
    struct node *node = data_from_IXmlCharacterData( iface );
    BSTR str = string_to_bstr( data );
    HRESULT hr;

    TRACE( "iface %p, offset %u, data %s.\n", iface, offset, debugstr_hstring( data ) );

    EnterCriticalSection( &dom_cs );
    hr = data_error( IXMLDOMCharacterData_insertData( node->dom.data, offset, str ) );
    LeaveCriticalSection( &dom_cs );
    SysFreeString( str );
    return hr;
}

static HRESULT WINAPI data_DeleteData( IXmlCharacterData *iface, UINT32 offset, UINT32 count )
{
    struct node *node = data_from_IXmlCharacterData( iface );
    HRESULT hr;

    TRACE( "iface %p, offset %u, count %u.\n", iface, offset, count );

    EnterCriticalSection( &dom_cs );
    hr = data_error( IXMLDOMCharacterData_deleteData( node->dom.data, offset, min( count, LONG_MAX ) ) );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI data_ReplaceData( IXmlCharacterData *iface, UINT32 offset, UINT32 count, HSTRING data )
{
    struct node *node = data_from_IXmlCharacterData( iface );
    BSTR str = string_to_bstr( data );
    HRESULT hr;

    TRACE( "iface %p, offset %u, count %u, data %s.\n", iface, offset, count, debugstr_hstring( data ) );

    EnterCriticalSection( &dom_cs );
    hr = data_error( IXMLDOMCharacterData_replaceData( node->dom.data, offset, min( count, LONG_MAX ), str ) );
    LeaveCriticalSection( &dom_cs );
    SysFreeString( str );
    return hr;
}

static const struct IXmlCharacterDataVtbl data_vtbl =
{
    IINSPECTABLE_VTBL( data ),
    /* IXmlCharacterData methods */
    data_get_Data,
    data_put_Data,
    data_get_Length,
    data_SubstringData,
    data_AppendData,
    data_InsertData,
    data_DeleteData,
    data_ReplaceData,
};

DEFINE_IINSPECTABLE( text, IXmlText, struct node, IXmlNode_iface )

static HRESULT WINAPI text_SplitText( IXmlText *iface, UINT32 offset, IXmlText **second_part )
{
    struct node *node = text_from_IXmlText( iface );
    IXMLDOMText *second = NULL;
    LONG length = 0;
    HRESULT hr;

    TRACE( "iface %p, offset %u, second_part %p.\n", iface, offset, second_part );

    if (!second_part) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMText_get_length( node->dom.text, &length );
    if (SUCCEEDED(hr) && offset > length) hr = DOM_INDEX_SIZE_ERR;
    if (SUCCEEDED(hr)) hr = data_error( IXMLDOMText_splitText( node->dom.text, offset, &second ) );
    hr = return_node( hr, second, &IID_IXmlText, (void **)second_part );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static const struct IXmlTextVtbl text_vtbl =
{
    IINSPECTABLE_VTBL( text ),
    /* IXmlText methods */
    text_SplitText,
};

DEFINE_IINSPECTABLE( cdata, IXmlCDataSection, struct node, IXmlNode_iface )
static const struct IXmlCDataSectionVtbl cdata_vtbl = { IINSPECTABLE_VTBL( cdata ) };

DEFINE_IINSPECTABLE( comment, IXmlComment, struct node, IXmlNode_iface )
static const struct IXmlCommentVtbl comment_vtbl = { IINSPECTABLE_VTBL( comment ) };

DEFINE_IINSPECTABLE( fragment, IXmlDocumentFragment, struct node, IXmlNode_iface )
static const struct IXmlDocumentFragmentVtbl fragment_vtbl = { IINSPECTABLE_VTBL( fragment ) };

DEFINE_IINSPECTABLE( entity_reference, IXmlEntityReference, struct node, IXmlNode_iface )
static const struct IXmlEntityReferenceVtbl entity_reference_vtbl = { IINSPECTABLE_VTBL( entity_reference ) };

/* IXmlProcessingInstruction */

DEFINE_IINSPECTABLE( pi, IXmlProcessingInstruction, struct node, IXmlNode_iface )

static HRESULT WINAPI pi_get_Target( IXmlProcessingInstruction *iface, HSTRING *value )
{
    return node_get_NodeName( &pi_from_IXmlProcessingInstruction( iface )->IXmlNode_iface, value );
}

static HRESULT WINAPI pi_get_Data( IXmlProcessingInstruction *iface, HSTRING *value )
{
    struct node *node = pi_from_IXmlProcessingInstruction( iface );
    BSTR str = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMProcessingInstruction_get_data( node->dom.pi, &str );
    LeaveCriticalSection( &dom_cs );
    return return_string( hr, str, value );
}

static HRESULT WINAPI pi_put_Data( IXmlProcessingInstruction *iface, HSTRING value )
{
    struct node *node = pi_from_IXmlProcessingInstruction( iface );
    BSTR str = string_to_bstr( value );
    HRESULT hr;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );

    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMProcessingInstruction_put_data( node->dom.pi, str );
    LeaveCriticalSection( &dom_cs );
    SysFreeString( str );
    return hr;
}

static const struct IXmlProcessingInstructionVtbl pi_vtbl =
{
    IINSPECTABLE_VTBL( pi ),
    /* IXmlProcessingInstruction methods */
    pi_get_Target,
    pi_get_Data,
    pi_put_Data,
};

/* IXmlDocumentType, IDtdEntity and IDtdNotation */

DEFINE_IINSPECTABLE( doctype, IXmlDocumentType, struct node, IXmlNode_iface )

static HRESULT WINAPI doctype_get_Name( IXmlDocumentType *iface, HSTRING *value )
{
    return node_get_NodeName( &doctype_from_IXmlDocumentType( iface )->IXmlNode_iface, value );
}

static HRESULT WINAPI doctype_get_Entities( IXmlDocumentType *iface, IXmlNamedNodeMap **value )
{
    struct node *node = doctype_from_IXmlDocumentType( iface );
    IXMLDOMNamedNodeMap *map = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMDocumentType_get_entities( node->dom.doctype, &map );
    hr = return_node_map( hr, map, value );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI doctype_get_Notations( IXmlDocumentType *iface, IXmlNamedNodeMap **value )
{
    struct node *node = doctype_from_IXmlDocumentType( iface );
    IXMLDOMNamedNodeMap *map = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMDocumentType_get_notations( node->dom.doctype, &map );
    hr = return_node_map( hr, map, value );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static const struct IXmlDocumentTypeVtbl doctype_vtbl =
{
    IINSPECTABLE_VTBL( doctype ),
    /* IXmlDocumentType methods */
    doctype_get_Name,
    doctype_get_Entities,
    doctype_get_Notations,
};

#define DEFINE_DTD_GETTER( pfx, iface_type, name, dom_type, member, getter )                \
static HRESULT WINAPI pfx##_get_##name( iface_type *iface, IInspectable **value )           \
{                                                                                           \
    struct node *node = pfx##_from_##iface_type( iface );                                   \
    HRESULT hr = E_INVALIDARG;                                                              \
    VARIANT var;                                                                            \
                                                                                            \
    TRACE( "iface %p, value %p.\n", iface, value );                                         \
                                                                                            \
    if (!value) return E_INVALIDARG;                                                        \
    VariantInit( &var );                                                                    \
    EnterCriticalSection( &dom_cs );                                                        \
    hr = dom_type##_get_##getter( node->dom.member, &var );                                 \
    LeaveCriticalSection( &dom_cs );                                                        \
    return return_variant( hr, &var, value );                                               \
}

DEFINE_IINSPECTABLE( entity, IDtdEntity, struct node, IXmlNode_iface )
DEFINE_DTD_GETTER( entity, IDtdEntity, PublicId, IXMLDOMEntity, entity, publicId )
DEFINE_DTD_GETTER( entity, IDtdEntity, SystemId, IXMLDOMEntity, entity, systemId )

static HRESULT WINAPI entity_get_NotationName( IDtdEntity *iface, IInspectable **value )
{
    struct node *node = entity_from_IDtdEntity( iface );
    BSTR str = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMEntity_get_notationName( node->dom.entity, &str );
    LeaveCriticalSection( &dom_cs );
    return return_inspectable( hr, str, value );
}

static const struct IDtdEntityVtbl entity_vtbl =
{
    IINSPECTABLE_VTBL( entity ),
    /* IDtdEntity methods */
    entity_get_PublicId,
    entity_get_SystemId,
    entity_get_NotationName,
};

DEFINE_IINSPECTABLE( notation, IDtdNotation, struct node, IXmlNode_iface )
DEFINE_DTD_GETTER( notation, IDtdNotation, PublicId, IXMLDOMNotation, notation, publicId )
DEFINE_DTD_GETTER( notation, IDtdNotation, SystemId, IXMLDOMNotation, notation, systemId )

static const struct IDtdNotationVtbl notation_vtbl =
{
    IINSPECTABLE_VTBL( notation ),
    /* IDtdNotation methods */
    notation_get_PublicId,
    notation_get_SystemId,
};

/* XmlDomImplementation */

struct implementation
{
    IXmlDomImplementation IXmlDomImplementation_iface;
    LONG ref;
    IXMLDOMImplementation *dom;
};

static inline struct implementation *impl_from_IXmlDomImplementation( IXmlDomImplementation *iface )
{
    return CONTAINING_RECORD( iface, struct implementation, IXmlDomImplementation_iface );
}

static HRESULT WINAPI implementation_QueryInterface( IXmlDomImplementation *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IXmlDomImplementation ))
    {
        IXmlDomImplementation_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI implementation_AddRef( IXmlDomImplementation *iface )
{
    struct implementation *impl = impl_from_IXmlDomImplementation( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI implementation_Release( IXmlDomImplementation *iface )
{
    struct implementation *impl = impl_from_IXmlDomImplementation( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IXMLDOMImplementation_Release( impl->dom );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI implementation_GetIids( IXmlDomImplementation *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI implementation_GetRuntimeClassName( IXmlDomImplementation *iface, HSTRING *class_name )
{
    static const WCHAR *name = RuntimeClass_Windows_Data_Xml_Dom_XmlDomImplementation;
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI implementation_GetTrustLevel( IXmlDomImplementation *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI implementation_HasFeature( IXmlDomImplementation *iface, HSTRING feature, IInspectable *version, boolean *feature_supported )
{
    struct implementation *impl = impl_from_IXmlDomImplementation( iface );
    VARIANT_BOOL supported = VARIANT_FALSE;
    BSTR feature_str, version_str;
    HRESULT hr;

    TRACE( "iface %p, feature %s, version %p, feature_supported %p.\n", iface, debugstr_hstring( feature ), version, feature_supported );

    if (!feature_supported) return E_INVALIDARG;
    *feature_supported = FALSE;
    if (FAILED(hr = inspectable_to_bstr( version, &version_str ))) return hr;
    feature_str = string_to_bstr( feature );
    hr = IXMLDOMImplementation_hasFeature( impl->dom, feature_str, version_str, &supported );
    *feature_supported = !!supported;
    SysFreeString( feature_str );
    SysFreeString( version_str );
    return FAILED(hr) ? hr : S_OK;
}

static const struct IXmlDomImplementationVtbl implementation_vtbl =
{
    IINSPECTABLE_VTBL( implementation ),
    /* IXmlDomImplementation methods */
    implementation_HasFeature,
};

/* XmlLoadSettings */

struct settings
{
    UINT32 max_element_depth;
    boolean prohibit_dtd;
    boolean resolve_externals;
    boolean validate_on_parse;
    boolean element_content_white_space;
};

static const struct settings default_settings = { 256, TRUE, FALSE, FALSE, TRUE };

struct load_settings
{
    IXmlLoadSettings IXmlLoadSettings_iface;
    LONG ref;
    struct settings settings;
};

static inline struct load_settings *impl_from_IXmlLoadSettings( IXmlLoadSettings *iface )
{
    return CONTAINING_RECORD( iface, struct load_settings, IXmlLoadSettings_iface );
}

static HRESULT WINAPI settings_QueryInterface( IXmlLoadSettings *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IXmlLoadSettings ))
    {
        IXmlLoadSettings_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI settings_AddRef( IXmlLoadSettings *iface )
{
    struct load_settings *impl = impl_from_IXmlLoadSettings( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI settings_Release( IXmlLoadSettings *iface )
{
    struct load_settings *impl = impl_from_IXmlLoadSettings( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI settings_GetIids( IXmlLoadSettings *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI settings_GetRuntimeClassName( IXmlLoadSettings *iface, HSTRING *class_name )
{
    static const WCHAR *name = RuntimeClass_Windows_Data_Xml_Dom_XmlLoadSettings;
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI settings_GetTrustLevel( IXmlLoadSettings *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

#define DEFINE_SETTING( name, type, member )                                                \
static HRESULT WINAPI settings_get_##name( IXmlLoadSettings *iface, type *value )           \
{                                                                                           \
    TRACE( "iface %p, value %p.\n", iface, value );                                         \
    if (!value) return E_INVALIDARG;                                                        \
    *value = impl_from_IXmlLoadSettings( iface )->settings.member;                          \
    return S_OK;                                                                            \
}                                                                                           \
static HRESULT WINAPI settings_put_##name( IXmlLoadSettings *iface, type value )            \
{                                                                                           \
    TRACE( "iface %p, value %u.\n", iface, (unsigned int)value );                           \
    impl_from_IXmlLoadSettings( iface )->settings.member = value;                           \
    return S_OK;                                                                            \
}

DEFINE_SETTING( MaxElementDepth, UINT32, max_element_depth )
DEFINE_SETTING( ProhibitDtd, boolean, prohibit_dtd )
DEFINE_SETTING( ResolveExternals, boolean, resolve_externals )
DEFINE_SETTING( ValidateOnParse, boolean, validate_on_parse )
DEFINE_SETTING( ElementContentWhiteSpace, boolean, element_content_white_space )

static const struct IXmlLoadSettingsVtbl settings_vtbl =
{
    IINSPECTABLE_VTBL( settings ),
    /* IXmlLoadSettings methods */
    settings_get_MaxElementDepth,
    settings_put_MaxElementDepth,
    settings_get_ProhibitDtd,
    settings_put_ProhibitDtd,
    settings_get_ResolveExternals,
    settings_put_ResolveExternals,
    settings_get_ValidateOnParse,
    settings_put_ValidateOnParse,
    settings_get_ElementContentWhiteSpace,
    settings_put_ElementContentWhiteSpace,
};

/* IXmlDocument */

DEFINE_IINSPECTABLE( document, IXmlDocument, struct node, IXmlNode_iface )

static HRESULT WINAPI document_get_Doctype( IXmlDocument *iface, IXmlDocumentType **value )
{
    struct node *node = document_from_IXmlDocument( iface );
    IXMLDOMDocumentType *doctype = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMDocument3_get_doctype( node->dom.document, &doctype );
    hr = return_node( hr, doctype, &IID_IXmlDocumentType, (void **)value );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI document_get_Implementation( IXmlDocument *iface, IXmlDomImplementation **value )
{
    struct node *node = document_from_IXmlDocument( iface );
    struct implementation *impl;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    *value = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IXmlDomImplementation_iface.lpVtbl = &implementation_vtbl;
    impl->ref = 1;
    if (FAILED(hr = IXMLDOMDocument3_get_implementation( node->dom.document, &impl->dom )))
    {
        free( impl );
        return hr;
    }
    *value = &impl->IXmlDomImplementation_iface;
    return S_OK;
}

static HRESULT WINAPI document_get_DocumentElement( IXmlDocument *iface, IXmlElement **value )
{
    struct node *node = document_from_IXmlDocument( iface );
    IXMLDOMElement *element = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMDocument3_get_documentElement( node->dom.document, &element );
    hr = return_node( hr, element, &IID_IXmlElement, (void **)value );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT document_create( IXmlDocument *iface, DOMNodeType type, IInspectable *namespace_uri, HSTRING name, REFIID iid, void **out )
{
    struct node *node = document_from_IXmlDocument( iface );
    IXMLDOMNode *dom = NULL;
    HRESULT hr;

    if (!out) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = document_create_node( (IXMLDOMDocument *)node->dom.document, type, namespace_uri, name, &dom );
    hr = return_node( hr, dom, iid, out );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI document_CreateElement( IXmlDocument *iface, HSTRING tag_name, IXmlElement **new_element )
{
    TRACE( "iface %p, tag_name %s, new_element %p.\n", iface, debugstr_hstring( tag_name ), new_element );
    return document_create( iface, NODE_ELEMENT, NULL, tag_name, &IID_IXmlElement, (void **)new_element );
}

static HRESULT WINAPI document_CreateDocumentFragment( IXmlDocument *iface, IXmlDocumentFragment **new_document_fragment )
{
    TRACE( "iface %p, new_document_fragment %p.\n", iface, new_document_fragment );
    return document_create( iface, NODE_DOCUMENT_FRAGMENT, NULL, NULL, &IID_IXmlDocumentFragment, (void **)new_document_fragment );
}

static HRESULT WINAPI document_CreateTextNode( IXmlDocument *iface, HSTRING data, IXmlText **new_text_node )
{
    struct node *node = document_from_IXmlDocument( iface );
    BSTR str = string_to_bstr( data );
    IXMLDOMText *text = NULL;
    HRESULT hr = E_INVALIDARG;

    TRACE( "iface %p, data %s, new_text_node %p.\n", iface, debugstr_hstring( data ), new_text_node );

    if (new_text_node)
    {
        EnterCriticalSection( &dom_cs );
        hr = IXMLDOMDocument3_createTextNode( node->dom.document, str, &text );
        hr = return_node( hr, text, &IID_IXmlText, (void **)new_text_node );
        LeaveCriticalSection( &dom_cs );
    }
    SysFreeString( str );
    return hr;
}

static HRESULT WINAPI document_CreateComment( IXmlDocument *iface, HSTRING data, IXmlComment **new_comment )
{
    struct node *node = document_from_IXmlDocument( iface );
    BSTR str = string_to_bstr( data );
    IXMLDOMComment *comment = NULL;
    HRESULT hr = E_INVALIDARG;

    TRACE( "iface %p, data %s, new_comment %p.\n", iface, debugstr_hstring( data ), new_comment );

    if (new_comment)
    {
        EnterCriticalSection( &dom_cs );
        hr = IXMLDOMDocument3_createComment( node->dom.document, str, &comment );
        hr = return_node( hr, comment, &IID_IXmlComment, (void **)new_comment );
        LeaveCriticalSection( &dom_cs );
    }
    SysFreeString( str );
    return hr;
}

static HRESULT WINAPI document_CreateProcessingInstruction( IXmlDocument *iface, HSTRING target, HSTRING data,
                                                            IXmlProcessingInstruction **new_processing_instruction )
{
    struct node *node = document_from_IXmlDocument( iface );
    BSTR target_str = string_to_bstr( target ), data_str = string_to_bstr( data );
    IXMLDOMProcessingInstruction *pi = NULL;
    HRESULT hr = E_INVALIDARG;

    TRACE( "iface %p, target %s, data %s, new_processing_instruction %p.\n", iface, debugstr_hstring( target ), debugstr_hstring( data ),
           new_processing_instruction );

    if (new_processing_instruction)
    {
        EnterCriticalSection( &dom_cs );
        hr = E_FAIL;
        if (!WindowsIsStringEmpty( target ))
            hr = name_error( IXMLDOMDocument3_createProcessingInstruction( node->dom.document, target_str, data_str, &pi ), target );
        hr = return_node( hr, pi, &IID_IXmlProcessingInstruction, (void **)new_processing_instruction );
        LeaveCriticalSection( &dom_cs );
    }
    SysFreeString( target_str );
    SysFreeString( data_str );
    return hr;
}

static HRESULT WINAPI document_CreateAttribute( IXmlDocument *iface, HSTRING name, IXmlAttribute **new_attribute )
{
    TRACE( "iface %p, name %s, new_attribute %p.\n", iface, debugstr_hstring( name ), new_attribute );
    return document_create( iface, NODE_ATTRIBUTE, NULL, name, &IID_IXmlAttribute, (void **)new_attribute );
}

static HRESULT WINAPI document_CreateEntityReference( IXmlDocument *iface, HSTRING name, IXmlEntityReference **new_entity_reference )
{
    TRACE( "iface %p, name %s, new_entity_reference %p.\n", iface, debugstr_hstring( name ), new_entity_reference );
    return document_create( iface, NODE_ENTITY_REFERENCE, NULL, name, &IID_IXmlEntityReference, (void **)new_entity_reference );
}

static HRESULT WINAPI document_GetElementsByTagName( IXmlDocument *iface, HSTRING tag_name, IXmlNodeList **elements )
{
    struct node *node = document_from_IXmlDocument( iface );
    BSTR name = string_to_bstr( tag_name );
    IXMLDOMNodeList *list = NULL;
    HRESULT hr = E_INVALIDARG;

    TRACE( "iface %p, tag_name %s, elements %p.\n", iface, debugstr_hstring( tag_name ), elements );

    if (elements)
    {
        EnterCriticalSection( &dom_cs );
        if (WindowsIsStringEmpty( tag_name )) hr = node_select_none( node, &list );
        else hr = IXMLDOMDocument3_getElementsByTagName( node->dom.document, name, &list );
        hr = return_node_list( hr, list, elements );
        LeaveCriticalSection( &dom_cs );
    }
    SysFreeString( name );
    return hr;
}

static HRESULT WINAPI document_CreateCDataSection( IXmlDocument *iface, HSTRING data, IXmlCDataSection **new_cdata_section )
{
    struct node *node = document_from_IXmlDocument( iface );
    BSTR str = string_to_bstr( data );
    IXMLDOMCDATASection *cdata = NULL;
    HRESULT hr = E_INVALIDARG;

    TRACE( "iface %p, data %s, new_cdata_section %p.\n", iface, debugstr_hstring( data ), new_cdata_section );

    if (new_cdata_section)
    {
        EnterCriticalSection( &dom_cs );
        hr = IXMLDOMDocument3_createCDATASection( node->dom.document, str, &cdata );
        hr = return_node( hr, cdata, &IID_IXmlCDataSection, (void **)new_cdata_section );
        LeaveCriticalSection( &dom_cs );
    }
    SysFreeString( str );
    return hr;
}

static HRESULT WINAPI document_get_DocumentUri( IXmlDocument *iface, HSTRING *value )
{
    struct node *node = document_from_IXmlDocument( iface );
    BSTR str = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMDocument3_get_url( node->dom.document, &str );
    LeaveCriticalSection( &dom_cs );
    return return_string( hr, str, value );
}

static HRESULT WINAPI document_CreateAttributeNS( IXmlDocument *iface, IInspectable *namespace_uri, HSTRING qualified_name, IXmlAttribute **new_attribute )
{
    TRACE( "iface %p, namespace_uri %p, qualified_name %s, new_attribute %p.\n", iface, namespace_uri, debugstr_hstring( qualified_name ), new_attribute );
    return document_create( iface, NODE_ATTRIBUTE, namespace_uri, qualified_name, &IID_IXmlAttribute, (void **)new_attribute );
}

static HRESULT WINAPI document_CreateElementNS( IXmlDocument *iface, IInspectable *namespace_uri, HSTRING qualified_name, IXmlElement **new_element )
{
    TRACE( "iface %p, namespace_uri %p, qualified_name %s, new_element %p.\n", iface, namespace_uri, debugstr_hstring( qualified_name ), new_element );
    return document_create( iface, NODE_ELEMENT, namespace_uri, qualified_name, &IID_IXmlElement, (void **)new_element );
}

static HRESULT WINAPI document_GetElementById( IXmlDocument *iface, HSTRING element_id, IXmlElement **element )
{
    struct node *node = document_from_IXmlDocument( iface );
    BSTR id = string_to_bstr( element_id );
    IXMLDOMNode *dom = NULL;
    HRESULT hr = E_INVALIDARG;

    TRACE( "iface %p, element_id %s, element %p.\n", iface, debugstr_hstring( element_id ), element );

    if (element)
    {
        EnterCriticalSection( &dom_cs );
        hr = IXMLDOMDocument3_nodeFromID( node->dom.document, id, &dom );
        hr = return_node( hr, dom, &IID_IXmlElement, (void **)element );
        LeaveCriticalSection( &dom_cs );
    }
    SysFreeString( id );
    return hr;
}

static HRESULT WINAPI document_ImportNode( IXmlDocument *iface, IXmlNode *node, boolean deep, IXmlNode **new_node )
{
    struct node *document = document_from_IXmlDocument( iface ), *source;
    IXMLDOMNode *dom = NULL;
    HRESULT hr;

    TRACE( "iface %p, node %p, deep %d, new_node %p.\n", iface, node, deep, new_node );

    if (!new_node) return E_INVALIDARG;
    *new_node = NULL;
    if (!(source = unsafe_impl_from_IXmlNode( node ))) return E_INVALIDARG;
    if ((TYPE(DOCUMENT) | TYPE(DOCUMENT_TYPE) | TYPE(ENTITY) | TYPE(NOTATION)) & (1u << source->type)) return DOM_NOT_SUPPORTED_ERR;

    EnterCriticalSection( &dom_cs );
    hr = IXMLDOMDocument3_importNode( document->dom.document, source->dom.node, deep ? VARIANT_TRUE : VARIANT_FALSE, &dom );
    hr = return_node( hr, dom, &IID_IXmlNode, (void **)new_node );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static const struct IXmlDocumentVtbl document_vtbl =
{
    IINSPECTABLE_VTBL( document ),
    /* IXmlDocument methods */
    document_get_Doctype,
    document_get_Implementation,
    document_get_DocumentElement,
    document_CreateElement,
    document_CreateDocumentFragment,
    document_CreateTextNode,
    document_CreateComment,
    document_CreateProcessingInstruction,
    document_CreateAttribute,
    document_CreateEntityReference,
    document_GetElementsByTagName,
    document_CreateCDataSection,
    document_get_DocumentUri,
    document_CreateAttributeNS,
    document_CreateElementNS,
    document_GetElementById,
    document_ImportNode,
};

/* IXmlDocumentIO and IXmlDocumentIO2 */

DEFINE_IINSPECTABLE( document_io, IXmlDocumentIO, struct node, IXmlNode_iface )

static HRESULT document_set_property( IXMLDOMDocument3 *document, const WCHAR *name, VARTYPE type, LONG value )
{
    BSTR str = SysAllocString( name );
    VARIANT var;
    HRESULT hr;

    V_VT(&var) = type;
    if (type == VT_BOOL) V_BOOL(&var) = value ? VARIANT_TRUE : VARIANT_FALSE;
    else V_I4(&var) = value;
    if (FAILED(hr = IXMLDOMDocument3_setProperty( document, str, var ))) WARN( "Failed to set %s, hr %#lx.\n", debugstr_w( name ), hr );
    SysFreeString( str );
    return hr;
}

/* loads the text in a BSTR or the bytes in an array */
static HRESULT document_load( struct node *node, VARIANT *source, IXmlLoadSettings *load_settings )
{
    IXMLDOMDocument3 *document = node->dom.document;
    struct settings settings = default_settings;
    VARIANT_BOOL success = VARIANT_FALSE, ignored;
    IXMLDOMParseError *error;
    LONG code = 0;
    HRESULT hr;

    if (load_settings)
    {
        IXmlLoadSettings_get_MaxElementDepth( load_settings, &settings.max_element_depth );
        IXmlLoadSettings_get_ProhibitDtd( load_settings, &settings.prohibit_dtd );
        IXmlLoadSettings_get_ResolveExternals( load_settings, &settings.resolve_externals );
        IXmlLoadSettings_get_ValidateOnParse( load_settings, &settings.validate_on_parse );
        IXmlLoadSettings_get_ElementContentWhiteSpace( load_settings, &settings.element_content_white_space );
    }

    EnterCriticalSection( &dom_cs );
    IXMLDOMDocument3_put_async( document, VARIANT_FALSE );
    IXMLDOMDocument3_put_resolveExternals( document, settings.resolve_externals ? VARIANT_TRUE : VARIANT_FALSE );
    IXMLDOMDocument3_put_validateOnParse( document, settings.validate_on_parse ? VARIANT_TRUE : VARIANT_FALSE );
    IXMLDOMDocument3_put_preserveWhiteSpace( document, settings.element_content_white_space ? VARIANT_TRUE : VARIANT_FALSE );
    document_set_property( document, L"ProhibitDTD", VT_BOOL, settings.prohibit_dtd );
    document_set_property( document, L"MaxElementDepth", VT_I4, settings.max_element_depth );

    if (V_VT(source) == VT_BSTR && !SysStringLen( V_BSTR(source) )) hr = XML_MISSING_ROOT;
    else
    {
        if (V_VT(source) == VT_BSTR) hr = IXMLDOMDocument3_loadXML( document, V_BSTR(source), &success );
        else hr = IXMLDOMDocument3_load( document, *source, &success );
        if (SUCCEEDED(hr) && !success)
        {
            if (SUCCEEDED(IXMLDOMDocument3_get_parseError( document, &error )))
            {
                IXMLDOMParseError_get_errorCode( error, &code );
                IXMLDOMParseError_Release( error );
            }
            hr = FAILED(code) ? code : E_FAIL;
        }
    }
    if (SUCCEEDED(hr)) hr = S_OK;
    else
    {
        WARN( "Failed to load the document, hr %#lx.\n", hr );
        IXMLDOMDocument3_loadXML( document, NULL, &ignored ); /* leaves it empty */
    }

    /* the document has another tree now */
    rb_remove( &nodes, &node->entry );
    node->key = dom_key( document );
    rb_put( &nodes, node->key, &node->entry );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT WINAPI document_io_LoadXmlWithSettings( IXmlDocumentIO *iface, HSTRING xml, IXmlLoadSettings *load_settings )
{
    struct node *node = document_io_from_IXmlDocumentIO( iface );
    VARIANT source;
    HRESULT hr;

    TRACE( "iface %p, xml %s, load_settings %p.\n", iface, debugstr_hstring( xml ), load_settings );

    V_VT(&source) = VT_BSTR;
    if (!(V_BSTR(&source) = string_to_bstr( xml ))) return E_OUTOFMEMORY;
    hr = document_load( node, &source, load_settings );
    VariantClear( &source );
    return hr;
}

static HRESULT WINAPI document_io_LoadXml( IXmlDocumentIO *iface, HSTRING xml )
{
    return document_io_LoadXmlWithSettings( iface, xml, NULL );
}

static HRESULT WINAPI document_io_SaveToFileAsync( IXmlDocumentIO *iface, __x_ABI_CWindows_CStorage_CIStorageFile *file, IAsyncAction **async_info )
{
    FIXME( "iface %p, file %p, async_info %p stub!\n", iface, file, async_info );
    if (async_info) *async_info = NULL;
    return E_NOTIMPL;
}

static const struct IXmlDocumentIOVtbl document_io_vtbl =
{
    IINSPECTABLE_VTBL( document_io ),
    /* IXmlDocumentIO methods */
    document_io_LoadXml,
    document_io_LoadXmlWithSettings,
    document_io_SaveToFileAsync,
};

DEFINE_IINSPECTABLE( document_io2, IXmlDocumentIO2, struct node, IXmlNode_iface )

static HRESULT WINAPI document_io2_LoadXmlFromBufferWithSettings( IXmlDocumentIO2 *iface, IBuffer *buffer, IXmlLoadSettings *load_settings )
{
    struct node *node = document_io2_from_IXmlDocumentIO2( iface );
    IBufferByteAccess *access;
    UINT32 length = 0;
    VARIANT source;
    BYTE *bytes;
    HRESULT hr;

    TRACE( "iface %p, buffer %p, load_settings %p.\n", iface, buffer, load_settings );

    if (!buffer) return E_INVALIDARG;
    if (FAILED(hr = IBuffer_get_Length( buffer, &length ))) return hr;
    if (!length)
    {
        V_VT(&source) = VT_BSTR;
        V_BSTR(&source) = NULL;
        return document_load( node, &source, load_settings );
    }
    if (FAILED(hr = IBuffer_QueryInterface( buffer, &IID_IBufferByteAccess, (void **)&access ))) return hr;
    if (SUCCEEDED(hr = IBufferByteAccess_Buffer( access, &bytes )))
    {
        V_VT(&source) = VT_ARRAY | VT_UI1;
        if ((V_ARRAY(&source) = SafeArrayCreateVector( VT_UI1, 0, length )))
        {
            memcpy( V_ARRAY(&source)->pvData, bytes, length );
            hr = document_load( node, &source, load_settings );
            VariantClear( &source );
        }
        else hr = E_OUTOFMEMORY;
    }
    IBufferByteAccess_Release( access );
    return hr;
}

static HRESULT WINAPI document_io2_LoadXmlFromBuffer( IXmlDocumentIO2 *iface, IBuffer *buffer )
{
    return document_io2_LoadXmlFromBufferWithSettings( iface, buffer, NULL );
}

static const struct IXmlDocumentIO2Vtbl document_io2_vtbl =
{
    IINSPECTABLE_VTBL( document_io2 ),
    /* IXmlDocumentIO2 methods */
    document_io2_LoadXmlFromBuffer,
    document_io2_LoadXmlFromBufferWithSettings,
};

/* activation factories */

struct factory
{
    IActivationFactory IActivationFactory_iface;
    IXmlDocumentStatics IXmlDocumentStatics_iface; /* of XmlDocument's */
    HRESULT (*create)( IInspectable **instance );
};

static HRESULT document_activate( IInspectable **instance )
{
    IXMLDOMDocument3 *document = NULL;
    HRESULT hr;

    hr = CoCreateInstance( &CLSID_FreeThreadedDOMDocument60, NULL, CLSCTX_INPROC_SERVER, &IID_IXMLDOMDocument3, (void **)&document );
    EnterCriticalSection( &dom_cs );
    hr = return_node( hr, document, &IID_IInspectable, (void **)instance );
    LeaveCriticalSection( &dom_cs );
    return hr;
}

static HRESULT settings_activate( IInspectable **instance )
{
    struct load_settings *impl;

    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IXmlLoadSettings_iface.lpVtbl = &settings_vtbl;
    impl->ref = 1;
    impl->settings = default_settings;
    *instance = (IInspectable *)&impl->IXmlLoadSettings_iface;
    return S_OK;
}

static inline struct factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct factory *factory = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = iface;
        return S_OK;
    }
    if (factory->create == document_activate && IsEqualGUID( iid, &IID_IXmlDocumentStatics ))
    {
        *out = &factory->IXmlDocumentStatics_iface;
        return S_OK;
    }
    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return 2;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return 1;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    return instance ? impl_from_IActivationFactory( iface )->create( instance ) : E_INVALIDARG;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    IINSPECTABLE_VTBL( factory ),
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( statics, IXmlDocumentStatics, struct factory, IActivationFactory_iface )

static HRESULT WINAPI statics_LoadFromUriAsync( IXmlDocumentStatics *iface, IUriRuntimeClass *uri, IAsyncOperation_XmlDocument **async_info )
{
    FIXME( "iface %p, uri %p, async_info %p stub!\n", iface, uri, async_info );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_LoadFromUriWithSettingsAsync( IXmlDocumentStatics *iface, IUriRuntimeClass *uri, IXmlLoadSettings *load_settings,
                                                            IAsyncOperation_XmlDocument **async_info )
{
    FIXME( "iface %p, uri %p, load_settings %p, async_info %p stub!\n", iface, uri, load_settings, async_info );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_LoadFromFileAsync( IXmlDocumentStatics *iface, __x_ABI_CWindows_CStorage_CIStorageFile *file,
                                                 IAsyncOperation_XmlDocument **async_info )
{
    FIXME( "iface %p, file %p, async_info %p stub!\n", iface, file, async_info );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_LoadFromFileWithSettingsAsync( IXmlDocumentStatics *iface, __x_ABI_CWindows_CStorage_CIStorageFile *file,
                                                             IXmlLoadSettings *load_settings, IAsyncOperation_XmlDocument **async_info )
{
    FIXME( "iface %p, file %p, load_settings %p, async_info %p stub!\n", iface, file, load_settings, async_info );
    return E_NOTIMPL;
}

static const struct IXmlDocumentStaticsVtbl statics_vtbl =
{
    IINSPECTABLE_VTBL( statics ),
    /* IXmlDocumentStatics methods */
    statics_LoadFromUriAsync,
    statics_LoadFromUriWithSettingsAsync,
    statics_LoadFromFileAsync,
    statics_LoadFromFileWithSettingsAsync,
};

static struct factory document_factory = { { &factory_vtbl }, { &statics_vtbl }, document_activate };
static struct factory settings_factory = { { &factory_vtbl }, { &statics_vtbl }, settings_activate };

/***********************************************************************
 *      DllGetActivationFactory (MSXML6.@)
 */
HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *name = WindowsGetStringRawBuffer( classid, NULL );

    TRACE( "class %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;
    if (!wcscmp( name, RuntimeClass_Windows_Data_Xml_Dom_XmlDocument )) *factory = &document_factory.IActivationFactory_iface;
    else if (!wcscmp( name, RuntimeClass_Windows_Data_Xml_Dom_XmlLoadSettings )) *factory = &settings_factory.IActivationFactory_iface;
    return *factory ? S_OK : CLASS_E_CLASSNOTAVAILABLE;
}
