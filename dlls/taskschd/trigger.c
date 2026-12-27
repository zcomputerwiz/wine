/*
 * Task Scheduler: triggers, their collection and the idle settings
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

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "taskschd.h"
#include "taskschd_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(taskschd);

/* IDispatch of every object here is a stub, as in the rest of the module */
static HRESULT WINAPI dispatch_GetTypeInfoCount(IDispatch *iface, UINT *count)
{
    FIXME("%p,%p: stub\n", iface, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI dispatch_GetTypeInfo(IDispatch *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    FIXME("%p,%u,%lu,%p: stub\n", iface, index, lcid, info);
    return E_NOTIMPL;
}

static HRESULT WINAPI dispatch_GetIDsOfNames(IDispatch *iface, REFIID riid, LPOLESTR *names, UINT count, LCID lcid, DISPID *dispid)
{
    FIXME("%p,%s,%p,%u,%lu,%p: stub\n", iface, debugstr_guid(riid), names, count, lcid, dispid);
    return E_NOTIMPL;
}

static HRESULT WINAPI dispatch_Invoke(IDispatch *iface, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                                      DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr)
{
    FIXME("%p,%ld,%s,%04lx,%04x,%p,%p,%p,%p: stub\n", iface, dispid, debugstr_guid(riid), lcid, flags,
          params, result, excepinfo, argerr);
    return E_NOTIMPL;
}

/* The methods below take the common base of the interface whose table they stand in; the layout is the same. */
#define DISPATCH_METHODS \
    (void *)dispatch_GetTypeInfoCount, \
    (void *)dispatch_GetTypeInfo, \
    (void *)dispatch_GetIDsOfNames, \
    (void *)dispatch_Invoke

/* a collection's enumerator: a copy of the list, so that a change of the collection does not disturb it */
struct list_enum
{
    IEnumVARIANT IEnumVARIANT_iface;
    LONG ref;
    LONG pos;
    struct object_list list;
};

static HRESULT list_enum_create(const struct object_list *list, LONG pos, IUnknown **obj);

static inline struct list_enum *impl_from_IEnumVARIANT(IEnumVARIANT *iface)
{
    return CONTAINING_RECORD(iface, struct list_enum, IEnumVARIANT_iface);
}

static HRESULT WINAPI list_enum_QueryInterface(IEnumVARIANT *iface, REFIID riid, void **obj)
{
    if (!obj) return E_POINTER;

    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IEnumVARIANT))
    {
        IEnumVARIANT_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    WARN("interface %s is not implemented\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI list_enum_AddRef(IEnumVARIANT *iface)
{
    return InterlockedIncrement(&impl_from_IEnumVARIANT(iface)->ref);
}

static ULONG WINAPI list_enum_Release(IEnumVARIANT *iface)
{
    struct list_enum *This = impl_from_IEnumVARIANT(iface);
    LONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        object_list_clear(&This->list);
        free(This);
    }
    return ref;
}

static HRESULT WINAPI list_enum_Next(IEnumVARIANT *iface, ULONG count, VARIANT *var, ULONG *fetched)
{
    struct list_enum *This = impl_from_IEnumVARIANT(iface);
    ULONG i;

    TRACE("%p,%lu,%p,%p\n", iface, count, var, fetched);

    if (!var && count) return E_POINTER;

    for (i = 0; i < count && This->pos < This->list.count; i++, This->pos++)
    {
        V_VT(&var[i]) = VT_DISPATCH;
        V_DISPATCH(&var[i]) = This->list.items[This->pos];
        IDispatch_AddRef(V_DISPATCH(&var[i]));
    }
    if (fetched) *fetched = i;
    return i == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_enum_Skip(IEnumVARIANT *iface, ULONG count)
{
    struct list_enum *This = impl_from_IEnumVARIANT(iface);
    ULONG left = This->list.count - This->pos;

    This->pos += min(count, left);
    return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_enum_Reset(IEnumVARIANT *iface)
{
    impl_from_IEnumVARIANT(iface)->pos = 0;
    return S_OK;
}

static HRESULT WINAPI list_enum_Clone(IEnumVARIANT *iface, IEnumVARIANT **obj)
{
    struct list_enum *This = impl_from_IEnumVARIANT(iface);

    if (!obj) return E_POINTER;
    return list_enum_create(&This->list, This->pos, (IUnknown **)obj);
}

static const IEnumVARIANTVtbl list_enum_vtbl =
{
    list_enum_QueryInterface,
    list_enum_AddRef,
    list_enum_Release,
    list_enum_Next,
    list_enum_Skip,
    list_enum_Reset,
    list_enum_Clone
};

static HRESULT list_enum_create(const struct object_list *list, LONG pos, IUnknown **obj)
{
    struct list_enum *This;
    HRESULT hr;
    LONG i;

    *obj = NULL;
    if (!(This = calloc(1, sizeof(*This)))) return E_OUTOFMEMORY;
    This->IEnumVARIANT_iface.lpVtbl = &list_enum_vtbl;
    This->ref = 1;
    This->pos = pos;
    for (i = 0; i < list->count; i++)
    {
        if (FAILED(hr = object_list_add(&This->list, list->items[i])))
        {
            IEnumVARIANT_Release(&This->IEnumVARIANT_iface);
            return hr;
        }
    }
    *obj = (IUnknown *)&This->IEnumVARIANT_iface;
    return S_OK;
}

/* The list takes a reference of its own. */
HRESULT object_list_add(struct object_list *list, IDispatch *obj)
{
    IDispatch **items = realloc(list->items, (list->count + 1) * sizeof(*items));

    if (!items) return E_OUTOFMEMORY;
    list->items = items;
    IDispatch_AddRef(items[list->count++] = obj);
    return S_OK;
}

/* A list that lacks something says so, instead of "there is none". */
static BOOL is_incomplete(const struct object_list *list)
{
    if (list->incomplete) FIXME("the collection has parts that are not supported\n");
    return list->incomplete;
}

HRESULT object_list_count(const struct object_list *list, LONG *count)
{
    if (!count) return E_POINTER;
    if (is_incomplete(list)) return E_NOTIMPL;
    *count = list->count;
    return S_OK;
}

/* Collections count from 1. */
HRESULT object_list_get(const struct object_list *list, LONG index, void **obj)
{
    if (!obj) return E_POINTER;
    *obj = NULL;
    if (is_incomplete(list)) return E_NOTIMPL;
    if (index < 1) return E_INVALIDARG;
    if (index > list->count) return E_FAIL;
    IDispatch_AddRef(list->items[index - 1]);
    *obj = list->items[index - 1];
    return S_OK;
}

HRESULT object_list_remove(struct object_list *list, VARIANT *index)
{
    VARIANT number;
    LONG i;

    if (is_incomplete(list)) return E_NOTIMPL;
    VariantInit(&number);
    if (FAILED(VariantChangeType(&number, index, 0, VT_I4))) return E_INVALIDARG;
    i = V_I4(&number);
    if (i < 1 || i > list->count) return E_INVALIDARG;
    IDispatch_Release(list->items[i - 1]);
    memmove(&list->items[i - 1], &list->items[i], (list->count - i) * sizeof(*list->items));
    list->count--;
    list->changed = TRUE;
    return S_OK;
}

void object_list_clear(struct object_list *list)
{
    while (list->count) IDispatch_Release(list->items[--list->count]);
    free(list->items);
    list->items = NULL;
    list->incomplete = FALSE;
    list->changed = TRUE;
}

HRESULT object_list_enum(const struct object_list *list, IUnknown **obj)
{
    if (!obj) return E_POINTER;
    if (is_incomplete(list)) return E_NOTIMPL;
    return list_enum_create(list, 0, obj);
}

/* One object for every kind of trigger: ITrigger's methods are the same for all, and the kinds differ in a few values. */
struct trigger
{
    ITrigger ITrigger_iface;
    LONG ref;
    TASK_TRIGGER_TYPE2 type;
    const IID *iid;
    WCHAR *id;
    WCHAR *time_limit;
    WCHAR *start_boundary;
    WCHAR *end_boundary;
    WCHAR *delay;       /* RandomDelay of the time and daily triggers */
    WCHAR *user_id;     /* logon */
    short days;         /* daily */
    BOOL enabled;
    IRepetitionPattern *repetition;
};

static inline struct trigger *impl_from_ITrigger(ITrigger *iface)
{
    return CONTAINING_RECORD(iface, struct trigger, ITrigger_iface);
}

static HRESULT WINAPI trigger_QueryInterface(ITrigger *iface, REFIID riid, void **obj)
{
    struct trigger *This = impl_from_ITrigger(iface);

    TRACE("%p,%s,%p\n", iface, debugstr_guid(riid), obj);

    if (!obj) return E_POINTER;

    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDispatch) ||
        IsEqualGUID(riid, &IID_ITrigger) || IsEqualGUID(riid, This->iid))
    {
        ITrigger_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    FIXME("unsupported riid %s\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI trigger_AddRef(ITrigger *iface)
{
    return InterlockedIncrement(&impl_from_ITrigger(iface)->ref);
}

static ULONG WINAPI trigger_Release(ITrigger *iface)
{
    struct trigger *This = impl_from_ITrigger(iface);
    LONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);
        IRepetitionPattern_Release(This->repetition);
        free(This->id);
        free(This->time_limit);
        free(This->start_boundary);
        free(This->end_boundary);
        free(This->delay);
        free(This->user_id);
        free(This);
    }
    return ref;
}

static HRESULT WINAPI trigger_get_Type(ITrigger *iface, TASK_TRIGGER_TYPE2 *type)
{
    TRACE("%p,%p\n", iface, type);

    if (!type) return E_POINTER;
    *type = impl_from_ITrigger(iface)->type;
    return S_OK;
}

#define STRING_PROPERTY(name, field) \
static HRESULT WINAPI trigger_get_##name(ITrigger *iface, BSTR *value) \
{ \
    TRACE("%p,%p\n", iface, value); \
    return get_string_property(impl_from_ITrigger(iface)->field, value); \
} \
static HRESULT WINAPI trigger_put_##name(ITrigger *iface, BSTR value) \
{ \
    TRACE("%p,%s\n", iface, debugstr_w(value)); \
    return put_string_property(&impl_from_ITrigger(iface)->field, value); \
}

STRING_PROPERTY(Id, id)
STRING_PROPERTY(ExecutionTimeLimit, time_limit)
STRING_PROPERTY(StartBoundary, start_boundary)
STRING_PROPERTY(EndBoundary, end_boundary)
STRING_PROPERTY(Delay, delay)
STRING_PROPERTY(UserId, user_id)
#undef STRING_PROPERTY

static HRESULT WINAPI trigger_get_Repetition(ITrigger *iface, IRepetitionPattern **repeat)
{
    struct trigger *This = impl_from_ITrigger(iface);

    TRACE("%p,%p\n", iface, repeat);

    if (!repeat) return E_POINTER;
    IRepetitionPattern_AddRef(*repeat = This->repetition);
    return S_OK;
}

static HRESULT WINAPI trigger_put_Repetition(ITrigger *iface, IRepetitionPattern *repeat)
{
    struct trigger *This = impl_from_ITrigger(iface);

    TRACE("%p,%p\n", iface, repeat);

    if (!repeat) return E_POINTER;
    IRepetitionPattern_AddRef(repeat);
    IRepetitionPattern_Release(This->repetition);
    This->repetition = repeat;
    return S_OK;
}

static HRESULT WINAPI trigger_get_Enabled(ITrigger *iface, VARIANT_BOOL *enabled)
{
    TRACE("%p,%p\n", iface, enabled);

    if (!enabled) return E_POINTER;
    *enabled = impl_from_ITrigger(iface)->enabled ? VARIANT_TRUE : VARIANT_FALSE;
    return S_OK;
}

static HRESULT WINAPI trigger_put_Enabled(ITrigger *iface, VARIANT_BOOL enabled)
{
    TRACE("%p,%x\n", iface, enabled);

    impl_from_ITrigger(iface)->enabled = !!enabled;
    return S_OK;
}

static HRESULT WINAPI trigger_get_DaysInterval(ITrigger *iface, short *days)
{
    TRACE("%p,%p\n", iface, days);

    if (!days) return E_POINTER;
    *days = impl_from_ITrigger(iface)->days;
    return S_OK;
}

static HRESULT WINAPI trigger_put_DaysInterval(ITrigger *iface, short days)
{
    TRACE("%p,%d\n", iface, days);

    if (days <= 0) return E_INVALIDARG;
    impl_from_ITrigger(iface)->days = days;
    return S_OK;
}

#define TRIGGER_METHODS \
    (void *)trigger_QueryInterface, \
    (void *)trigger_AddRef, \
    (void *)trigger_Release, \
    DISPATCH_METHODS, \
    (void *)trigger_get_Type, \
    (void *)trigger_get_Id, \
    (void *)trigger_put_Id, \
    (void *)trigger_get_Repetition, \
    (void *)trigger_put_Repetition, \
    (void *)trigger_get_ExecutionTimeLimit, \
    (void *)trigger_put_ExecutionTimeLimit, \
    (void *)trigger_get_StartBoundary, \
    (void *)trigger_put_StartBoundary, \
    (void *)trigger_get_EndBoundary, \
    (void *)trigger_put_EndBoundary, \
    (void *)trigger_get_Enabled, \
    (void *)trigger_put_Enabled

static const ITimeTriggerVtbl time_trigger_vtbl =
{
    TRIGGER_METHODS,
    (void *)trigger_get_Delay,
    (void *)trigger_put_Delay
};

static const IDailyTriggerVtbl daily_trigger_vtbl =
{
    TRIGGER_METHODS,
    (void *)trigger_get_DaysInterval,
    (void *)trigger_put_DaysInterval,
    (void *)trigger_get_Delay,
    (void *)trigger_put_Delay
};

static const IRegistrationTriggerVtbl registration_trigger_vtbl =
{
    TRIGGER_METHODS,
    (void *)trigger_get_Delay,
    (void *)trigger_put_Delay
};

static const ILogonTriggerVtbl logon_trigger_vtbl =
{
    TRIGGER_METHODS,
    (void *)trigger_get_Delay,
    (void *)trigger_put_Delay,
    (void *)trigger_get_UserId,
    (void *)trigger_put_UserId
};

static HRESULT trigger_create(TASK_TRIGGER_TYPE2 type, ITrigger **obj)
{
    struct trigger *This;
    const void *vtbl;
    const IID *iid;
    HRESULT hr;

    switch (type)
    {
    case TASK_TRIGGER_TIME:
        vtbl = &time_trigger_vtbl;
        iid = &IID_ITimeTrigger;
        break;
    case TASK_TRIGGER_DAILY:
        vtbl = &daily_trigger_vtbl;
        iid = &IID_IDailyTrigger;
        break;
    case TASK_TRIGGER_REGISTRATION:
        vtbl = &registration_trigger_vtbl;
        iid = &IID_IRegistrationTrigger;
        break;
    case TASK_TRIGGER_LOGON:
        vtbl = &logon_trigger_vtbl;
        iid = &IID_ILogonTrigger;
        break;
    case TASK_TRIGGER_EVENT:
    case TASK_TRIGGER_WEEKLY:
    case TASK_TRIGGER_MONTHLY:
    case TASK_TRIGGER_MONTHLYDOW:
    case TASK_TRIGGER_IDLE:
    case TASK_TRIGGER_BOOT:
    case TASK_TRIGGER_SESSION_STATE_CHANGE:
    case TASK_TRIGGER_CUSTOM_TRIGGER_01:
        FIXME("unimplemented type %d\n", type);
        return E_NOTIMPL;
    default:
        return E_INVALIDARG;
    }

    if (!(This = calloc(1, sizeof(*This)))) return E_OUTOFMEMORY;
    if (FAILED(hr = RepetitionPattern_create(&This->repetition)))
    {
        free(This);
        return hr;
    }
    This->ITrigger_iface.lpVtbl = vtbl;
    This->ref = 1;
    This->type = type;
    This->iid = iid;
    This->days = 1;
    This->enabled = TRUE;
    *obj = &This->ITrigger_iface;
    return S_OK;
}

struct trigger_collection
{
    ITriggerCollection ITriggerCollection_iface;
    LONG ref;
    struct object_list list;
};

static inline struct trigger_collection *impl_from_ITriggerCollection(ITriggerCollection *iface)
{
    return CONTAINING_RECORD(iface, struct trigger_collection, ITriggerCollection_iface);
}

static HRESULT WINAPI triggers_QueryInterface(ITriggerCollection *iface, REFIID riid, void **obj)
{
    TRACE("%p,%s,%p\n", iface, debugstr_guid(riid), obj);

    if (!obj) return E_POINTER;

    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDispatch) || IsEqualGUID(riid, &IID_ITriggerCollection))
    {
        ITriggerCollection_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    FIXME("unimplemented interface %s\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI triggers_AddRef(ITriggerCollection *iface)
{
    return InterlockedIncrement(&impl_from_ITriggerCollection(iface)->ref);
}

static ULONG WINAPI triggers_Release(ITriggerCollection *iface)
{
    struct trigger_collection *This = impl_from_ITriggerCollection(iface);
    LONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        object_list_clear(&This->list);
        free(This);
    }
    return ref;
}

static HRESULT WINAPI triggers_get_Count(ITriggerCollection *iface, LONG *count)
{
    TRACE("%p,%p\n", iface, count);

    return object_list_count(&impl_from_ITriggerCollection(iface)->list, count);
}

static HRESULT WINAPI triggers_get_Item(ITriggerCollection *iface, LONG index, ITrigger **trigger)
{
    TRACE("%p,%ld,%p\n", iface, index, trigger);

    return object_list_get(&impl_from_ITriggerCollection(iface)->list, index, (void **)trigger);
}

static HRESULT WINAPI triggers_get__NewEnum(ITriggerCollection *iface, IUnknown **penum)
{
    TRACE("%p,%p\n", iface, penum);

    return object_list_enum(&impl_from_ITriggerCollection(iface)->list, penum);
}

static HRESULT WINAPI triggers_Create(ITriggerCollection *iface, TASK_TRIGGER_TYPE2 type, ITrigger **trigger)
{
    HRESULT hr;

    TRACE("%p,%d,%p\n", iface, type, trigger);

    if (!trigger) return E_POINTER;
    *trigger = NULL;
    if (FAILED(hr = trigger_create(type, trigger))) return hr;
    if (FAILED(hr = object_list_add(&impl_from_ITriggerCollection(iface)->list, (IDispatch *)*trigger)))
    {
        ITrigger_Release(*trigger);
        *trigger = NULL;
    }
    return hr;
}

static HRESULT WINAPI triggers_Remove(ITriggerCollection *iface, VARIANT index)
{
    TRACE("%p,%s\n", iface, debugstr_variant(&index));

    return object_list_remove(&impl_from_ITriggerCollection(iface)->list, &index);
}

static HRESULT WINAPI triggers_Clear(ITriggerCollection *iface)
{
    TRACE("%p\n", iface);

    object_list_clear(&impl_from_ITriggerCollection(iface)->list);
    return S_OK;
}

static const ITriggerCollectionVtbl triggers_vtbl =
{
    triggers_QueryInterface,
    triggers_AddRef,
    triggers_Release,
    DISPATCH_METHODS,
    triggers_get_Count,
    triggers_get_Item,
    triggers_get__NewEnum,
    triggers_Create,
    triggers_Remove,
    triggers_Clear
};

/* NULL when the collection is an object of the program's own */
struct object_list *TriggerCollection_get_list(ITriggerCollection *iface)
{
    return iface->lpVtbl == &triggers_vtbl ? &impl_from_ITriggerCollection(iface)->list : NULL;
}

HRESULT TriggerCollection_create(ITriggerCollection **obj)
{
    struct trigger_collection *This;

    if (!(This = calloc(1, sizeof(*This)))) return E_OUTOFMEMORY;
    This->ITriggerCollection_iface.lpVtbl = &triggers_vtbl;
    This->ref = 1;
    *obj = &This->ITriggerCollection_iface;
    return S_OK;
}

struct idle_settings
{
    IIdleSettings IIdleSettings_iface;
    LONG ref;
    WCHAR *duration;
    WCHAR *wait_timeout;
    BOOL stop_on_idle_end;
    BOOL restart_on_idle;
};

static inline struct idle_settings *impl_from_IIdleSettings(IIdleSettings *iface)
{
    return CONTAINING_RECORD(iface, struct idle_settings, IIdleSettings_iface);
}

static HRESULT WINAPI idle_QueryInterface(IIdleSettings *iface, REFIID riid, void **obj)
{
    TRACE("%p,%s,%p\n", iface, debugstr_guid(riid), obj);

    if (!obj) return E_POINTER;

    if (IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDispatch) || IsEqualGUID(riid, &IID_IIdleSettings))
    {
        IIdleSettings_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    FIXME("unimplemented interface %s\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI idle_AddRef(IIdleSettings *iface)
{
    return InterlockedIncrement(&impl_from_IIdleSettings(iface)->ref);
}

static ULONG WINAPI idle_Release(IIdleSettings *iface)
{
    struct idle_settings *This = impl_from_IIdleSettings(iface);
    LONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        free(This->duration);
        free(This->wait_timeout);
        free(This);
    }
    return ref;
}

static HRESULT WINAPI idle_get_IdleDuration(IIdleSettings *iface, BSTR *delay)
{
    TRACE("%p,%p\n", iface, delay);
    return get_string_property(impl_from_IIdleSettings(iface)->duration, delay);
}

static HRESULT WINAPI idle_put_IdleDuration(IIdleSettings *iface, BSTR delay)
{
    TRACE("%p,%s\n", iface, debugstr_w(delay));
    return put_string_property(&impl_from_IIdleSettings(iface)->duration, delay);
}

static HRESULT WINAPI idle_get_WaitTimeout(IIdleSettings *iface, BSTR *timeout)
{
    TRACE("%p,%p\n", iface, timeout);
    return get_string_property(impl_from_IIdleSettings(iface)->wait_timeout, timeout);
}

static HRESULT WINAPI idle_put_WaitTimeout(IIdleSettings *iface, BSTR timeout)
{
    TRACE("%p,%s\n", iface, debugstr_w(timeout));
    return put_string_property(&impl_from_IIdleSettings(iface)->wait_timeout, timeout);
}

static HRESULT WINAPI idle_get_StopOnIdleEnd(IIdleSettings *iface, VARIANT_BOOL *stop)
{
    TRACE("%p,%p\n", iface, stop);

    if (!stop) return E_POINTER;
    *stop = impl_from_IIdleSettings(iface)->stop_on_idle_end ? VARIANT_TRUE : VARIANT_FALSE;
    return S_OK;
}

static HRESULT WINAPI idle_put_StopOnIdleEnd(IIdleSettings *iface, VARIANT_BOOL stop)
{
    TRACE("%p,%x\n", iface, stop);

    impl_from_IIdleSettings(iface)->stop_on_idle_end = !!stop;
    return S_OK;
}

static HRESULT WINAPI idle_get_RestartOnIdle(IIdleSettings *iface, VARIANT_BOOL *restart)
{
    TRACE("%p,%p\n", iface, restart);

    if (!restart) return E_POINTER;
    *restart = impl_from_IIdleSettings(iface)->restart_on_idle ? VARIANT_TRUE : VARIANT_FALSE;
    return S_OK;
}

static HRESULT WINAPI idle_put_RestartOnIdle(IIdleSettings *iface, VARIANT_BOOL restart)
{
    TRACE("%p,%x\n", iface, restart);

    impl_from_IIdleSettings(iface)->restart_on_idle = !!restart;
    return S_OK;
}

static const IIdleSettingsVtbl idle_vtbl =
{
    idle_QueryInterface,
    idle_AddRef,
    idle_Release,
    DISPATCH_METHODS,
    idle_get_IdleDuration,
    idle_put_IdleDuration,
    idle_get_WaitTimeout,
    idle_put_WaitTimeout,
    idle_get_StopOnIdleEnd,
    idle_put_StopOnIdleEnd,
    idle_get_RestartOnIdle,
    idle_put_RestartOnIdle
};

HRESULT IdleSettings_create(IIdleSettings **obj)
{
    struct idle_settings *This;

    if (!(This = calloc(1, sizeof(*This)))) return E_OUTOFMEMORY;
    This->IIdleSettings_iface.lpVtbl = &idle_vtbl;
    This->ref = 1;
    This->stop_on_idle_end = TRUE;
    if (!(This->duration = wcsdup(L"PT10M")) || !(This->wait_timeout = wcsdup(L"PT1H")))
    {
        IIdleSettings_Release(&This->IIdleSettings_iface);
        return E_OUTOFMEMORY;
    }
    *obj = &This->IIdleSettings_iface;
    return S_OK;
}
