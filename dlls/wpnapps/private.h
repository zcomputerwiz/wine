/*
 * Copyright 2026 Vibhav Pant for CodeWeavers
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

#ifndef __WPNAPPS_PRIVATE_H
#define __WPNAPPS_PRIVATE_H

#include <activation.h>

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Data_Xml_Dom
#include <windows.data.xml.dom.h>
#define WIDL_using_Windows_UI_Notifications
#include <windows.ui.notifications.h>

extern IActivationFactory *toast_manager_factory;
extern IActivationFactory *toast_notification_factory;
extern IActivationFactory *badge_manager_factory;
extern IActivationFactory *badge_notification_factory;
extern IActivationFactory *tile_manager_factory;
extern IActivationFactory *tile_notification_factory;

/* toast.c */
#define TOAST_TAG_MAX       64      /* Tag and Group, each */
enum toast_event { TOAST_DISMISSED, TOAST_ACTIVATED, TOAST_FAILED, TOAST_EVENTS };
struct toast;
extern HRESULT toast_create( IXmlDocument *content, IToastNotification **out );
extern HRESULT toast_template( ToastTemplateType type, IXmlDocument **out );
extern HRESULT xml_document_create( const WCHAR *xml, IXmlDocument **out );
extern struct toast *unsafe_impl_from_IToastNotification( IToastNotification *iface );
extern HRESULT toast_get_values( struct toast *toast, HSTRING *xml, HSTRING *tag, HSTRING *group, INT64 *expiration, BOOL *popup );
extern void toast_raise( struct toast *toast, enum toast_event event, INT32 value );
extern void toast_addref( struct toast *toast );
extern void toast_release( struct toast *toast );

/* content.c */
#define TOAST_TITLE_MAX     128
#define TOAST_TEXT_MAX      1024
#define TOAST_PICTURE_MAX   256
struct toast_content
{
    WCHAR title[TOAST_TITLE_MAX + 1];
    WCHAR text[TOAST_TEXT_MAX + 1];
    BYTE *picture;                  /* 32-bit pixels, premultiplied, top down; malloc()ed */
    UINT32 picture_width;
    UINT32 picture_height;
};
extern HRESULT toast_read_content( const WCHAR *xml, struct toast_content *content );

/* shell.c; id: what a desktop program calls itself, NULL for the calling application */
extern BOOL shell_id_registered( const WCHAR *id );
extern HRESULT shell_show_toast( const WCHAR *id, struct toast *toast );
extern HRESULT shell_hide_toast( struct toast *toast );
extern HRESULT shell_get_setting( const WCHAR *id, NotificationSetting *setting );

#define DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from, iface_mem, expr )             \
    static inline impl_type *impl_from( iface_type *iface )                                        \
    {                                                                                              \
        return CONTAINING_RECORD( iface, impl_type, iface_mem );                                   \
    }                                                                                              \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_QueryInterface( (IInspectable *)(expr), iid, out );                    \
    }                                                                                              \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                          \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_AddRef( (IInspectable *)(expr) );                                      \
    }                                                                                              \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_Release( (IInspectable *)(expr) );                                     \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )         \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetIids( (IInspectable *)(expr), iid_count, iids );                    \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )      \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetRuntimeClassName( (IInspectable *)(expr), class_name );             \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )        \
    {                                                                                              \
        impl_type *impl = impl_from( iface );                                                      \
        return IInspectable_GetTrustLevel( (IInspectable *)(expr), trust_level );                  \
    }
#define DEFINE_IINSPECTABLE( pfx, iface_type, impl_type, base_iface )                              \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, &impl->base_iface )

#endif /* __WPNAPPS_PRIVATE_H */
