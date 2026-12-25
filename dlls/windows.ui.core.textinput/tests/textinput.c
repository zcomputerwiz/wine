/*
 * Copyright 2025 Zhiyi Zhang for CodeWeavers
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
#include "winuser.h"
#include "winstring.h"
#include "roapi.h"
#include "weakreference.h"
#include "wine/test.h"

#define WIDL_using_Windows_UI_ViewManagement_Core
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_UI_Core
#define WIDL_using_Windows_UI_Text_Core
#define WIDL_using_Windows_Globalization
#include "windows.globalization.h"
#include "windows.ui.viewmanagement.core.h"
#include "windows.ui.text.core.h"


#define check_interface(obj, iid, supported) _check_interface(__LINE__, obj, iid, supported)
static void _check_interface(unsigned int line, void *obj, const IID *iid, BOOL supported)
{
    IUnknown *iface = obj, *unknown;
    HRESULT hr;

    hr = IUnknown_QueryInterface(iface, iid, (void **)&unknown);
    ok_(__FILE__, line)(hr == S_OK || (!supported && hr == E_NOINTERFACE), "Got unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
        IUnknown_Release(unknown);
}

static void test_CoreInputViewStatics(void)
{
    IActivationFactory *factory;
    HSTRING str = NULL;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString(RuntimeClass_Windows_UI_ViewManagement_Core_CoreInputView,
                             wcslen(RuntimeClass_Windows_UI_ViewManagement_Core_CoreInputView), &str);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    WindowsDeleteString(str);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx.\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n",
                 wine_dbgstr_w(RuntimeClass_Windows_UI_ViewManagement_Core_CoreInputView));
        return;
    }

    check_interface(factory, &IID_IUnknown, TRUE);
    check_interface(factory, &IID_IInspectable, TRUE);
    check_interface(factory, &IID_IActivationFactory, TRUE);
    check_interface(factory, &IID_ICoreInputViewStatics, TRUE);
    check_interface(factory, &IID_IAgileObject, FALSE);

    ref = IActivationFactory_Release(factory);
    ok(ref == 1, "Got unexpected refcount %ld.\n", ref);
}

static void test_CoreInputView(void)
{
    ICoreInputViewStatics *core_input_view_statics;
    IVectorView_CoreInputViewOcclusion *occlusions;
    ICoreInputView *core_input_view;
    IActivationFactory *factory;
    HSTRING str = NULL;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString(RuntimeClass_Windows_UI_ViewManagement_Core_CoreInputView,
                             wcslen(RuntimeClass_Windows_UI_ViewManagement_Core_CoreInputView), &str);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    WindowsDeleteString(str);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx.\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n",
                 wine_dbgstr_w(RuntimeClass_Windows_UI_ViewManagement_Core_CoreInputView));
        return;
    }

    hr = IActivationFactory_QueryInterface(factory, &IID_ICoreInputViewStatics,
                                           (void **)&core_input_view_statics);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = ICoreInputViewStatics_GetForCurrentView(core_input_view_statics, &core_input_view);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    check_interface(core_input_view, &IID_IUnknown, TRUE);
    check_interface(core_input_view, &IID_IInspectable, TRUE);
    check_interface(core_input_view, &IID_IAgileObject, TRUE);
    check_interface(core_input_view, &IID_IWeakReferenceSource, TRUE);
    check_interface(core_input_view, &IID_ICoreInputView, TRUE);
    check_interface(core_input_view, &IID_ICoreInputView2, TRUE);
    check_interface(core_input_view, &IID_ICoreInputView3, TRUE);
    check_interface(core_input_view, &IID_ICoreInputView4, TRUE);

    hr = ICoreInputView_GetCoreInputViewOcclusions(core_input_view, &occlusions);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    IVectorView_CoreInputViewOcclusion_Release(occlusions);

    ICoreInputView_Release(core_input_view);

    ref = ICoreInputViewStatics_Release(core_input_view_statics);
    ok(ref == 2, "Got unexpected refcount %ld.\n", ref);
    ref = IActivationFactory_Release(factory);
    ok(ref == 1, "Got unexpected refcount %ld.\n", ref);
}

static void check_weak_reference( IActivationFactory *factory, void *instance, REFIID iid, BOOL final_release )
{
    IUnknown *object = instance, *identity, *actual, *requested;
    IWeakReference *weak, *other;
    IWeakReferenceSource *source;
    IInspectable *resolved;
    HRESULT hr;

    if (factory)
    {
        source = (void *)0xdeadbeef;
        hr = IActivationFactory_QueryInterface( factory, &IID_IWeakReferenceSource, (void **)&source );
        ok( hr == E_NOINTERFACE && !source, "Factory QueryInterface returned %#lx, %p.\n", hr, source );
        if (SUCCEEDED(hr) && source) IWeakReferenceSource_Release( source );
    }

    hr = IUnknown_QueryInterface( object, &IID_IWeakReferenceSource, (void **)&source );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr))
    {
        IUnknown_Release( object );
        return;
    }
    hr = IUnknown_QueryInterface( object, &IID_IUnknown, (void **)&identity );
    ok( hr == S_OK, "Object QueryInterface returned %#lx.\n", hr );
    hr = IWeakReferenceSource_QueryInterface( source, &IID_IUnknown, (void **)&actual );
    ok( hr == S_OK && actual == identity, "Source identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
    if (SUCCEEDED(hr)) IUnknown_Release( actual );

    hr = IWeakReferenceSource_GetWeakReference( source, &weak );
    ok( hr == S_OK && !!weak, "GetWeakReference returned %#lx, %p.\n", hr, weak );
    if (FAILED(hr) || !weak)
    {
        IWeakReferenceSource_Release( source );
        IUnknown_Release( identity );
        IUnknown_Release( object );
        return;
    }
    hr = IWeakReferenceSource_GetWeakReference( source, &other );
    ok( hr == S_OK && other == weak, "GetWeakReference returned %#lx, %p, expected %p.\n", hr, other, weak );
    if (SUCCEEDED(hr)) IWeakReference_Release( other );
    IWeakReferenceSource_Release( source );

    hr = IUnknown_QueryInterface( object, iid, (void **)&requested );
    ok( hr == S_OK, "Requested interface QueryInterface returned %#lx.\n", hr );
    hr = IWeakReference_Resolve( weak, iid, &resolved );
    ok( hr == S_OK && resolved == (void *)requested, "Resolve returned %#lx, %p, expected %p.\n", hr, resolved, requested );
    if (requested) IUnknown_Release( requested );
    IUnknown_Release( identity );
    IUnknown_Release( object );
    if (SUCCEEDED(hr) && resolved)
    {
        hr = IWeakReference_Resolve( weak, &IID_IUnknown, (IInspectable **)&actual );
        ok( hr == S_OK && actual == identity, "Resolve identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
        if (SUCCEEDED(hr) && actual) IUnknown_Release( actual );
        IInspectable_Release( resolved );
    }
    if (final_release)
    {
        resolved = (IInspectable *)0xdeadbeef;
        hr = IWeakReference_Resolve( weak, iid, &resolved );
        ok( hr == S_OK && !resolved, "Resolve after destruction returned %#lx, %p.\n", hr, resolved );
        if (SUCCEEDED(hr) && resolved && resolved != (void *)0xdeadbeef) IInspectable_Release( resolved );
    }
    IWeakReference_Release( weak );
}

struct language_handler
{
    ITypedEventHandler_CoreTextServicesManager_IInspectable iface;
    LONG ref;
    unsigned int count;
    ICoreTextServicesManager *sender;
    IInspectable *args;
};

static HRESULT WINAPI language_handler_QueryInterface(ITypedEventHandler_CoreTextServicesManager_IInspectable *iface, REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IAgileObject) ||
        IsEqualGUID(iid, &IID_ITypedEventHandler_CoreTextServicesManager_IInspectable))
    {
        IUnknown_AddRef((IUnknown *)iface);
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI language_handler_AddRef(ITypedEventHandler_CoreTextServicesManager_IInspectable *iface)
{
    return InterlockedIncrement(&CONTAINING_RECORD(iface, struct language_handler, iface)->ref);
}

static ULONG WINAPI language_handler_Release(ITypedEventHandler_CoreTextServicesManager_IInspectable *iface)
{
    return InterlockedDecrement(&CONTAINING_RECORD(iface, struct language_handler, iface)->ref);
}

static HRESULT WINAPI language_handler_Invoke(ITypedEventHandler_CoreTextServicesManager_IInspectable *iface,
                                              ICoreTextServicesManager *sender, IInspectable *args)
{
    struct language_handler *impl = CONTAINING_RECORD(iface, struct language_handler, iface);

    impl->count++;
    impl->sender = sender;
    impl->args = args;
    return S_OK;
}

static const ITypedEventHandler_CoreTextServicesManager_IInspectableVtbl language_handler_vtbl =
{
    language_handler_QueryInterface,
    language_handler_AddRef,
    language_handler_Release,
    language_handler_Invoke,
};

#define check_input_language(a) check_input_language_(__LINE__, a)
static void check_input_language_(unsigned int line, ICoreTextServicesManager *manager)
{
    WCHAR expect[LOCALE_NAME_MAX_LENGTH];
    ILanguage *language = NULL;
    HSTRING tag;
    HRESULT hr;

    LCIDToLocaleName(MAKELCID(LOWORD(GetKeyboardLayout(0)), SORT_DEFAULT), expect, ARRAY_SIZE(expect), 0);
    hr = ICoreTextServicesManager_get_InputLanguage(manager, &language);
    ok_(__FILE__, line)(hr == S_OK && !!language, "Got hr %#lx, language %p.\n", hr, language);
    if (hr != S_OK || !language) return;
    hr = ILanguage_get_LanguageTag(language, &tag);
    ok_(__FILE__, line)(hr == S_OK, "Got hr %#lx.\n", hr);
    ok_(__FILE__, line)(!wcscmp(WindowsGetStringRawBuffer(tag, NULL), expect), "Got language %s, expected %s.\n",
                        debugstr_w(WindowsGetStringRawBuffer(tag, NULL)), debugstr_w(expect));
    WindowsDeleteString(tag);
    ILanguage_Release(language);
}

static void test_input_language(ICoreTextServicesManagerStatics *statics, ICoreTextServicesManager *manager)
{
    struct language_handler handler = {{&language_handler_vtbl}, 1}, second = {{&language_handler_vtbl}, 1};
    EventRegistrationToken token, token2;
    ICoreTextServicesManager *again;
    HKL old, other;
    HSTRING name;
    HWND hwnd;
    HRESULT hr;

    hr = ICoreTextServicesManagerStatics_GetForCurrentView(statics, &again);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(again == manager, "Got %p, expected %p.\n", again, manager);
    ICoreTextServicesManager_Release(again);

    hr = ICoreTextServicesManager_GetRuntimeClassName(manager, &name);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(!wcscmp(WindowsGetStringRawBuffer(name, NULL), RuntimeClass_Windows_UI_Text_Core_CoreTextServicesManager),
       "Got class %s.\n", debugstr_w(WindowsGetStringRawBuffer(name, NULL)));
    WindowsDeleteString(name);

    check_input_language(manager);

    token.value = 0xdeadbeef;
    hr = ICoreTextServicesManager_add_InputLanguageChanged(manager, NULL, &token);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    ok(token.value == 0xdeadbeef, "Got token %#I64x.\n", token.value);
    hr = ICoreTextServicesManager_add_InputLanguageChanged(manager, &handler.iface, &token);
    ok(hr == S_OK && token.value, "Got hr %#lx, token %#I64x.\n", hr, token.value);
    hr = ICoreTextServicesManager_add_InputLanguageChanged(manager, &second.iface, &token2);
    ok(hr == S_OK && token2.value && token2.value != token.value, "Got hr %#lx, token %#I64x.\n", hr, token2.value);

    /* switching the keyboard layout is for Wine only: on Windows it is the user's setting */
    if (winetest_platform_is_wine)
    {
        old = GetKeyboardLayout(0);
        /* other keys, the same language: Wine switches no more than that */
        other = (HKL)(ULONG_PTR)MAKELONG(LOWORD(old), HIWORD(old) == 0x0407 ? 0x0409 : 0x0407);
        hwnd = CreateWindowW(L"static", L"language", WS_POPUP | WS_VISIBLE, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
        ok(!!hwnd, "Got error %lu.\n", GetLastError());
        CreateWindowW(L"static", L"child", WS_CHILD | WS_VISIBLE, 0, 0, 5, 5, hwnd, NULL, NULL, NULL);
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
        ActivateKeyboardLayout(other, 0);
        if (GetKeyboardLayout(0) != other) skip("The keyboard layout does not change.\n");
        else
        {
            ok(handler.count == 1, "Got %u calls.\n", handler.count);
            ok(second.count == 1, "Got %u calls.\n", second.count);
            ok(handler.sender == manager && !handler.args, "Got sender %p, args %p.\n", handler.sender, handler.args);
            check_input_language(manager);

            hr = ICoreTextServicesManager_remove_InputLanguageChanged(manager, token2);
            ok(hr == S_OK, "Got hr %#lx.\n", hr);
            ActivateKeyboardLayout(old, 0);
            ok(handler.count == 2, "Got %u calls.\n", handler.count);
            ok(second.count == 1, "Got %u calls.\n", second.count);
        }
        DestroyWindow(hwnd);
    }

    hr = ICoreTextServicesManager_remove_InputLanguageChanged(manager, token);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = ICoreTextServicesManager_remove_InputLanguageChanged(manager, token2);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = ICoreTextServicesManager_remove_InputLanguageChanged(manager, token);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    token.value = 12345;
    hr = ICoreTextServicesManager_remove_InputLanguageChanged(manager, token);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(second.ref == 1, "Got ref %ld.\n", second.ref);
    ok(handler.ref == 1, "Got ref %ld.\n", handler.ref);
}

static void test_CoreTextServicesManager(void)
{
    ICoreTextServicesManager *core_text_manager;
    ICoreTextServicesManagerStatics *core_text_manager_stat;
    IActivationFactory *factory;
    HSTRING str = NULL;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString(RuntimeClass_Windows_UI_Text_Core_CoreTextServicesManager,
                             wcslen(RuntimeClass_Windows_UI_Text_Core_CoreTextServicesManager), &str);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    WindowsDeleteString(str);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx.\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping tests.\n",
                 wine_dbgstr_w(RuntimeClass_Windows_UI_Text_Core_CoreTextServicesManager));
        return;
    }

    hr = IActivationFactory_QueryInterface(factory, &IID_ICoreTextServicesManagerStatics,
                                           (void **)&core_text_manager_stat);
    ok(hr == S_OK, "Got unexpected hr %#lx.\n", hr);

    hr = ICoreTextServicesManagerStatics_GetForCurrentView(core_text_manager_stat, &core_text_manager);
    ok(hr == S_OK || broken(hr == RPC_E_WRONG_THREAD) /* <= Win10 2009 */, "Got unexpected hr %#lx.\n", hr);
    if (hr == S_OK)
    {
        check_interface(core_text_manager, &IID_IUnknown, TRUE);
        check_interface(core_text_manager, &IID_IInspectable, TRUE);
        check_interface(core_text_manager, &IID_IAgileObject, TRUE);
        check_interface(core_text_manager, &IID_ICoreTextServicesManagerStatics, FALSE);
        check_interface(core_text_manager, &IID_ICoreTextServicesManager, TRUE);
        test_input_language(core_text_manager_stat, core_text_manager);

        check_weak_reference( factory, core_text_manager, &IID_ICoreTextServicesManager, FALSE );
    }

    ref = ICoreTextServicesManagerStatics_Release(core_text_manager_stat);
    ok(ref == 2, "Got unexpected refcount %ld.\n", ref);
    ref = IActivationFactory_Release(factory);
    ok(ref == 1, "Got unexpected refcount %ld.\n", ref);
}

START_TEST(textinput)
{
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize failed, hr %#lx\n", hr);

    test_CoreInputViewStatics();
    test_CoreInputView();
    test_CoreTextServicesManager();

    RoUninitialize();
}
