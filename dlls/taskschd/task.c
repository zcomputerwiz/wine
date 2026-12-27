/*
 * Copyright 2013 Dmitry Timoshkov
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
#include "initguid.h"
#include "objbase.h"
#include "xmllite.h"
#include "taskschd.h"
#include "winsvc.h"
#include "schrpc.h"
#include "taskschd_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(taskschd);

typedef struct {
    IRepetitionPattern IRepetitionPattern_iface;
    LONG ref;
    BSTR interval;
    BSTR duration;
    VARIANT_BOOL stop_at_duration_end;
} RepetitionPattern;

static inline RepetitionPattern *impl_from_IRepetitionPattern(IRepetitionPattern *iface)
{
    return CONTAINING_RECORD(iface, RepetitionPattern, IRepetitionPattern_iface);
}

static HRESULT WINAPI RepetitionPattern_QueryInterface(IRepetitionPattern *iface, REFIID riid, void **ppv)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);

    TRACE("(%p)->(%s %p)\n", This, debugstr_guid(riid), ppv);

    if (IsEqualGUID(&IID_IUnknown, riid) ||
        IsEqualGUID(&IID_IDispatch, riid) ||
        IsEqualGUID(&IID_IRepetitionPattern, riid))
    {
        *ppv = &This->IRepetitionPattern_iface;
    }
    else
    {
        FIXME("unsupported riid %s\n", debugstr_guid(riid));
        *ppv = NULL;
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown *)*ppv);
    return S_OK;
}

static ULONG WINAPI RepetitionPattern_AddRef(IRepetitionPattern *iface)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);
    LONG ref = InterlockedIncrement(&This->ref);

    TRACE("(%p) ref=%ld\n", This, ref);

    return ref;
}

static ULONG WINAPI RepetitionPattern_Release(IRepetitionPattern *iface)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);
    LONG ref = InterlockedDecrement(&This->ref);

    TRACE("(%p) ref=%ld\n", This, ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);
        SysFreeString(This->interval);
        SysFreeString(This->duration);
        free(This);
    }

    return ref;
}

static HRESULT WINAPI RepetitionPattern_GetTypeInfoCount(IRepetitionPattern *iface, UINT *count)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);
    FIXME("(%p)->(%p)\n", This, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI RepetitionPattern_GetTypeInfo(IRepetitionPattern *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);
    FIXME("(%p)->(%u %lu %p)\n", This, index, lcid, info);
    return E_NOTIMPL;
}

static HRESULT WINAPI RepetitionPattern_GetIDsOfNames(IRepetitionPattern *iface, REFIID riid, LPOLESTR *names,
                                                       UINT count, LCID lcid, DISPID *dispid)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);
    FIXME("(%p)->(%s %p %u %lu %p)\n", This, debugstr_guid(riid), names, count, lcid, dispid);
    return E_NOTIMPL;
}

static HRESULT WINAPI RepetitionPattern_Invoke(IRepetitionPattern *iface, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                                                DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);
    FIXME("(%p)->(%ld %s %lx %x %p %p %p %p)\n", This, dispid, debugstr_guid(riid), lcid, flags,
          params, result, excepinfo, argerr);
    return E_NOTIMPL;
}

static HRESULT WINAPI RepetitionPattern_get_Interval(IRepetitionPattern *iface, BSTR *interval)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);

    TRACE("(%p)->(%p)\n", This, interval);

    if (!interval) return E_POINTER;

    if (This->interval)
    {
        *interval = SysAllocString(This->interval);
        if (!*interval) return E_OUTOFMEMORY;
    }
    else
        *interval = NULL;

    return S_OK;
}

static HRESULT WINAPI RepetitionPattern_put_Interval(IRepetitionPattern *iface, BSTR interval)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);
    BSTR str = NULL;

    TRACE("(%p)->(%s)\n", This, debugstr_w(interval));

    if (interval)
    {
        str = SysAllocString(interval);
        if (!str) return E_OUTOFMEMORY;
    }

    SysFreeString(This->interval);
    This->interval = str;
    return S_OK;
}

static HRESULT WINAPI RepetitionPattern_get_Duration(IRepetitionPattern *iface, BSTR *duration)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);

    TRACE("(%p)->(%p)\n", This, duration);

    if (!duration) return E_POINTER;

    if (This->duration)
    {
        *duration = SysAllocString(This->duration);
        if (!*duration) return E_OUTOFMEMORY;
    }
    else
        *duration = NULL;

    return S_OK;
}

static HRESULT WINAPI RepetitionPattern_put_Duration(IRepetitionPattern *iface, BSTR duration)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);
    BSTR str = NULL;

    TRACE("(%p)->(%s)\n", This, debugstr_w(duration));

    if (duration)
    {
        str = SysAllocString(duration);
        if (!str) return E_OUTOFMEMORY;
    }

    SysFreeString(This->duration);
    This->duration = str;
    return S_OK;
}

static HRESULT WINAPI RepetitionPattern_get_StopAtDurationEnd(IRepetitionPattern *iface, VARIANT_BOOL *stop)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);

    TRACE("(%p)->(%p)\n", This, stop);

    if (!stop) return E_POINTER;

    *stop = This->stop_at_duration_end;
    return S_OK;
}

static HRESULT WINAPI RepetitionPattern_put_StopAtDurationEnd(IRepetitionPattern *iface, VARIANT_BOOL stop)
{
    RepetitionPattern *This = impl_from_IRepetitionPattern(iface);

    TRACE("(%p)->(%x)\n", This, stop);

    This->stop_at_duration_end = stop;
    return S_OK;
}

static const IRepetitionPatternVtbl RepetitionPattern_vtbl = {
    RepetitionPattern_QueryInterface,
    RepetitionPattern_AddRef,
    RepetitionPattern_Release,
    RepetitionPattern_GetTypeInfoCount,
    RepetitionPattern_GetTypeInfo,
    RepetitionPattern_GetIDsOfNames,
    RepetitionPattern_Invoke,
    RepetitionPattern_get_Interval,
    RepetitionPattern_put_Interval,
    RepetitionPattern_get_Duration,
    RepetitionPattern_put_Duration,
    RepetitionPattern_get_StopAtDurationEnd,
    RepetitionPattern_put_StopAtDurationEnd
};

HRESULT RepetitionPattern_create(IRepetitionPattern **out)
{
    RepetitionPattern *pattern;

    pattern = malloc(sizeof(*pattern));
    if (!pattern) return E_OUTOFMEMORY;

    pattern->IRepetitionPattern_iface.lpVtbl = &RepetitionPattern_vtbl;
    pattern->ref = 1;
    pattern->interval = NULL;
    pattern->duration = NULL;
    pattern->stop_at_duration_end = VARIANT_FALSE;

    *out = &pattern->IRepetitionPattern_iface;
    return S_OK;
}

typedef struct
{
    IRegistrationInfo IRegistrationInfo_iface;
    LONG ref;
    WCHAR *description, *author, *version, *date, *documentation, *uri, *source, *sddl;
} registration_info;

static inline registration_info *impl_from_IRegistrationInfo(IRegistrationInfo *iface)
{
    return CONTAINING_RECORD(iface, registration_info, IRegistrationInfo_iface);
}

static ULONG WINAPI RegistrationInfo_AddRef(IRegistrationInfo *iface)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);
    return InterlockedIncrement(&reginfo->ref);
}

static ULONG WINAPI RegistrationInfo_Release(IRegistrationInfo *iface)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);
    LONG ref = InterlockedDecrement(&reginfo->ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);
        free(reginfo->description);
        free(reginfo->author);
        free(reginfo->version);
        free(reginfo->date);
        free(reginfo->documentation);
        free(reginfo->uri);
        free(reginfo->source);
        free(reginfo->sddl);
        free(reginfo);
    }

    return ref;
}

static HRESULT WINAPI RegistrationInfo_QueryInterface(IRegistrationInfo *iface, REFIID riid, void **obj)
{
    if (!riid || !obj) return E_INVALIDARG;

    TRACE("%p,%s,%p\n", iface, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_IRegistrationInfo) ||
        IsEqualGUID(riid, &IID_IDispatch) ||
        IsEqualGUID(riid, &IID_IUnknown))
    {
        IRegistrationInfo_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    FIXME("interface %s is not implemented\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static HRESULT WINAPI RegistrationInfo_GetTypeInfoCount(IRegistrationInfo *iface, UINT *count)
{
    FIXME("%p,%p: stub\n", iface, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI RegistrationInfo_GetTypeInfo(IRegistrationInfo *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    FIXME("%p,%u,%lu,%p: stub\n", iface, index, lcid, info);
    return E_NOTIMPL;
}

static HRESULT WINAPI RegistrationInfo_GetIDsOfNames(IRegistrationInfo *iface, REFIID riid, LPOLESTR *names,
                                                   UINT count, LCID lcid, DISPID *dispid)
{
    FIXME("%p,%s,%p,%u,%lu,%p: stub\n", iface, debugstr_guid(riid), names, count, lcid, dispid);
    return E_NOTIMPL;
}

static HRESULT WINAPI RegistrationInfo_Invoke(IRegistrationInfo *iface, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                                            DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr)
{
    FIXME("%p,%ld,%s,%04lx,%04x,%p,%p,%p,%p: stub\n", iface, dispid, debugstr_guid(riid), lcid, flags,
          params, result, excepinfo, argerr);
    return E_NOTIMPL;
}

static HRESULT WINAPI RegistrationInfo_get_Description(IRegistrationInfo *iface, BSTR *description)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);

    TRACE("%p,%p\n", iface, description);

    if (!description) return E_POINTER;

    if (!reginfo->description) *description = NULL;
    else if (!(*description = SysAllocString(reginfo->description))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_put_Description(IRegistrationInfo *iface, BSTR description)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(description));

    if (description && !(str = wcsdup(description))) return E_OUTOFMEMORY;
    free(reginfo->description);
    reginfo->description = str;
    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_get_Author(IRegistrationInfo *iface, BSTR *author)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);

    TRACE("%p,%p\n", iface, author);

    if (!author) return E_POINTER;

    if (!reginfo->author) *author = NULL;
    else if (!(*author = SysAllocString(reginfo->author))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_put_Author(IRegistrationInfo *iface, BSTR author)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(author));

    if (author && !(str = wcsdup(author))) return E_OUTOFMEMORY;
    free(reginfo->author);
    reginfo->author = str;
    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_get_Version(IRegistrationInfo *iface, BSTR *version)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);

    TRACE("%p,%p\n", iface, version);

    if (!version) return E_POINTER;

    if (!reginfo->version) *version = NULL;
    else if (!(*version = SysAllocString(reginfo->version))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_put_Version(IRegistrationInfo *iface, BSTR version)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(version));

    if (version && !(str = wcsdup(version))) return E_OUTOFMEMORY;
    free(reginfo->version);
    reginfo->version = str;
    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_get_Date(IRegistrationInfo *iface, BSTR *date)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);

    TRACE("%p,%p\n", iface, date);

    if (!date) return E_POINTER;

    if (!reginfo->date) *date = NULL;
    else if (!(*date = SysAllocString(reginfo->date))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_put_Date(IRegistrationInfo *iface, BSTR date)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(date));

    if (date && !(str = wcsdup(date))) return E_OUTOFMEMORY;
    free(reginfo->date);
    reginfo->date = str;
    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_get_Documentation(IRegistrationInfo *iface, BSTR *doc)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);

    TRACE("%p,%p\n", iface, doc);

    if (!doc) return E_POINTER;

    if (!reginfo->documentation) *doc = NULL;
    else if (!(*doc = SysAllocString(reginfo->documentation))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_put_Documentation(IRegistrationInfo *iface, BSTR doc)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(doc));

    if (doc && !(str = wcsdup(doc))) return E_OUTOFMEMORY;
    free(reginfo->documentation);
    reginfo->documentation = str;
    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_get_XmlText(IRegistrationInfo *iface, BSTR *xml)
{
    FIXME("%p,%p: stub\n", iface, xml);
    return E_NOTIMPL;
}

static HRESULT WINAPI RegistrationInfo_put_XmlText(IRegistrationInfo *iface, BSTR xml)
{
    FIXME("%p,%s: stub\n", iface, debugstr_w(xml));
    return E_NOTIMPL;
}

static HRESULT WINAPI RegistrationInfo_get_URI(IRegistrationInfo *iface, BSTR *uri)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);

    TRACE("%p,%p\n", iface, uri);

    if (!uri) return E_POINTER;

    if (!reginfo->uri) *uri = NULL;
    else if (!(*uri = SysAllocString(reginfo->uri))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_put_URI(IRegistrationInfo *iface, BSTR uri)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(uri));

    if (uri && !(str = wcsdup(uri))) return E_OUTOFMEMORY;
    free(reginfo->uri);
    reginfo->uri = str;
    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_get_SecurityDescriptor(IRegistrationInfo *iface, VARIANT *sddl)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);

    TRACE("%p,%p\n", iface, sddl);

    if (!sddl) return E_POINTER;

    VariantInit(sddl);
    if (reginfo->sddl)
    {
        if (!(V_BSTR(sddl) = SysAllocString(reginfo->sddl))) return E_OUTOFMEMORY;
        V_VT(sddl) = VT_BSTR;
    }
    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_put_SecurityDescriptor(IRegistrationInfo *iface, VARIANT sddl)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);

    TRACE("%p,%s\n", iface, debugstr_variant(&sddl));

    if (is_variant_null(&sddl)) return put_string_property(&reginfo->sddl, NULL);
    if (V_VT(&sddl) != VT_BSTR) return E_INVALIDARG;
    return put_string_property(&reginfo->sddl, V_BSTR(&sddl));
}

static HRESULT WINAPI RegistrationInfo_get_Source(IRegistrationInfo *iface, BSTR *source)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);

    TRACE("%p,%p\n", iface, source);

    if (!source) return E_POINTER;

    if (!reginfo->source) *source = NULL;
    else if (!(*source = SysAllocString(reginfo->source))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI RegistrationInfo_put_Source(IRegistrationInfo *iface, BSTR source)
{
    registration_info *reginfo = impl_from_IRegistrationInfo(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(source));

    if (source && !(str = wcsdup(source))) return E_OUTOFMEMORY;
    free(reginfo->source);
    reginfo->source = str;
    return S_OK;
}

static const IRegistrationInfoVtbl RegistrationInfo_vtbl =
{
    RegistrationInfo_QueryInterface,
    RegistrationInfo_AddRef,
    RegistrationInfo_Release,
    RegistrationInfo_GetTypeInfoCount,
    RegistrationInfo_GetTypeInfo,
    RegistrationInfo_GetIDsOfNames,
    RegistrationInfo_Invoke,
    RegistrationInfo_get_Description,
    RegistrationInfo_put_Description,
    RegistrationInfo_get_Author,
    RegistrationInfo_put_Author,
    RegistrationInfo_get_Version,
    RegistrationInfo_put_Version,
    RegistrationInfo_get_Date,
    RegistrationInfo_put_Date,
    RegistrationInfo_get_Documentation,
    RegistrationInfo_put_Documentation,
    RegistrationInfo_get_XmlText,
    RegistrationInfo_put_XmlText,
    RegistrationInfo_get_URI,
    RegistrationInfo_put_URI,
    RegistrationInfo_get_SecurityDescriptor,
    RegistrationInfo_put_SecurityDescriptor,
    RegistrationInfo_get_Source,
    RegistrationInfo_put_Source
};

static HRESULT RegistrationInfo_create(IRegistrationInfo **obj)
{
    registration_info *reginfo;

    reginfo = calloc(1, sizeof(*reginfo));
    if (!reginfo) return E_OUTOFMEMORY;

    reginfo->IRegistrationInfo_iface.lpVtbl = &RegistrationInfo_vtbl;
    reginfo->ref = 1;
    *obj = &reginfo->IRegistrationInfo_iface;

    TRACE("created %p\n", *obj);

    return S_OK;
}

typedef struct
{
    ITaskSettings ITaskSettings_iface;
    LONG ref;
    WCHAR *restart_interval;
    WCHAR *execution_time_limit;
    WCHAR *delete_expired_task_after;
    IIdleSettings *idle_settings;
    int restart_count;
    int priority;
    TASK_INSTANCES_POLICY policy;
    TASK_COMPATIBILITY compatibility;
    BOOL allow_on_demand_start;
    BOOL stop_if_going_on_batteries;
    BOOL disallow_start_if_on_batteries;
    BOOL allow_hard_terminate;
    BOOL start_when_available;
    BOOL run_only_if_network_available;
    BOOL enabled;
    BOOL hidden;
    BOOL run_only_if_idle;
    BOOL wake_to_run;
} TaskSettings;

static inline TaskSettings *impl_from_ITaskSettings(ITaskSettings *iface)
{
    return CONTAINING_RECORD(iface, TaskSettings, ITaskSettings_iface);
}

static ULONG WINAPI TaskSettings_AddRef(ITaskSettings *iface)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);
    return InterlockedIncrement(&taskset->ref);
}

static ULONG WINAPI TaskSettings_Release(ITaskSettings *iface)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);
    LONG ref = InterlockedDecrement(&taskset->ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);
        free(taskset->restart_interval);
        free(taskset->execution_time_limit);
        free(taskset->delete_expired_task_after);
        IIdleSettings_Release(taskset->idle_settings);
        free(taskset);
    }

    return ref;
}

static HRESULT WINAPI TaskSettings_QueryInterface(ITaskSettings *iface, REFIID riid, void **obj)
{
    if (!riid || !obj) return E_INVALIDARG;

    TRACE("%p,%s,%p\n", iface, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_ITaskSettings) ||
        IsEqualGUID(riid, &IID_IDispatch) ||
        IsEqualGUID(riid, &IID_IUnknown))
    {
        ITaskSettings_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    FIXME("interface %s is not implemented\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static HRESULT WINAPI TaskSettings_GetTypeInfoCount(ITaskSettings *iface, UINT *count)
{
    FIXME("%p,%p: stub\n", iface, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskSettings_GetTypeInfo(ITaskSettings *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    FIXME("%p,%u,%lu,%p: stub\n", iface, index, lcid, info);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskSettings_GetIDsOfNames(ITaskSettings *iface, REFIID riid, LPOLESTR *names,
                                                 UINT count, LCID lcid, DISPID *dispid)
{
    FIXME("%p,%s,%p,%u,%lu,%p: stub\n", iface, debugstr_guid(riid), names, count, lcid, dispid);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskSettings_Invoke(ITaskSettings *iface, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                                          DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr)
{
    FIXME("%p,%ld,%s,%04lx,%04x,%p,%p,%p,%p: stub\n", iface, dispid, debugstr_guid(riid), lcid, flags,
          params, result, excepinfo, argerr);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskSettings_get_AllowDemandStart(ITaskSettings *iface, VARIANT_BOOL *allow)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, allow);

    if (!allow) return E_POINTER;

    *allow = taskset->allow_on_demand_start ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_AllowDemandStart(ITaskSettings *iface, VARIANT_BOOL allow)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, allow);

    taskset->allow_on_demand_start = !!allow;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_RestartInterval(ITaskSettings *iface, BSTR *interval)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, interval);

    if (!interval) return E_POINTER;

    if (!taskset->restart_interval)
    {
        *interval = NULL;
        return S_OK;
    }

    if (!taskset->restart_interval) *interval = NULL;
    else if (!(*interval = SysAllocString(taskset->restart_interval))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_RestartInterval(ITaskSettings *iface, BSTR interval)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(interval));

    if (interval && !(str = wcsdup(interval))) return E_OUTOFMEMORY;
    free(taskset->restart_interval);
    taskset->restart_interval = str;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_RestartCount(ITaskSettings *iface, INT *count)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, count);

    if (!count) return E_POINTER;

    *count = taskset->restart_count;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_RestartCount(ITaskSettings *iface, INT count)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, count);

    taskset->restart_count = count;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_MultipleInstances(ITaskSettings *iface, TASK_INSTANCES_POLICY *policy)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, policy);

    if (!policy) return E_POINTER;

    *policy = taskset->policy;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_MultipleInstances(ITaskSettings *iface, TASK_INSTANCES_POLICY policy)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, policy);

    taskset->policy = policy;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_StopIfGoingOnBatteries(ITaskSettings *iface, VARIANT_BOOL *stop)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, stop);

    if (!stop) return E_POINTER;

    *stop = taskset->stop_if_going_on_batteries ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_StopIfGoingOnBatteries(ITaskSettings *iface, VARIANT_BOOL stop)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, stop);

    taskset->stop_if_going_on_batteries = !!stop;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_DisallowStartIfOnBatteries(ITaskSettings *iface, VARIANT_BOOL *disallow)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, disallow);

    if (!disallow) return E_POINTER;

    *disallow = taskset->disallow_start_if_on_batteries ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_DisallowStartIfOnBatteries(ITaskSettings *iface, VARIANT_BOOL disallow)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, disallow);

    taskset->disallow_start_if_on_batteries = !!disallow;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_AllowHardTerminate(ITaskSettings *iface, VARIANT_BOOL *allow)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, allow);

    if (!allow) return E_POINTER;

    *allow = taskset->allow_hard_terminate ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_AllowHardTerminate(ITaskSettings *iface, VARIANT_BOOL allow)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, allow);

    taskset->allow_hard_terminate = !!allow;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_StartWhenAvailable(ITaskSettings *iface, VARIANT_BOOL *start)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, start);

    if (!start) return E_POINTER;

    *start = taskset->start_when_available ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_StartWhenAvailable(ITaskSettings *iface, VARIANT_BOOL start)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, start);

    taskset->start_when_available = !!start;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_XmlText(ITaskSettings *iface, BSTR *xml)
{
    FIXME("%p,%p: stub\n", iface, xml);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskSettings_put_XmlText(ITaskSettings *iface, BSTR xml)
{
    FIXME("%p,%s: stub\n", iface, debugstr_w(xml));
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskSettings_get_RunOnlyIfNetworkAvailable(ITaskSettings *iface, VARIANT_BOOL *run)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, run);

    if (!run) return E_POINTER;

    *run = taskset->run_only_if_network_available ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_RunOnlyIfNetworkAvailable(ITaskSettings *iface, VARIANT_BOOL run)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, run);

    taskset->run_only_if_network_available = !!run;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_ExecutionTimeLimit(ITaskSettings *iface, BSTR *limit)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, limit);

    if (!limit) return E_POINTER;

    if (!taskset->execution_time_limit)
    {
        *limit = NULL;
        return S_OK;
    }

    if (!taskset->execution_time_limit) *limit = NULL;
    else if (!(*limit = SysAllocString(taskset->execution_time_limit))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_ExecutionTimeLimit(ITaskSettings *iface, BSTR limit)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(limit));

    if (limit && !(str = wcsdup(limit))) return E_OUTOFMEMORY;
    free(taskset->execution_time_limit);
    taskset->execution_time_limit = str;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_Enabled(ITaskSettings *iface, VARIANT_BOOL *enabled)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, enabled);

    if (!enabled) return E_POINTER;

    *enabled = taskset->enabled ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_Enabled(ITaskSettings *iface, VARIANT_BOOL enabled)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, enabled);

    taskset->enabled = !!enabled;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_DeleteExpiredTaskAfter(ITaskSettings *iface, BSTR *delay)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, delay);

    if (!delay) return E_POINTER;

    if (!taskset->delete_expired_task_after) *delay = NULL;
    else if (!(*delay = SysAllocString(taskset->delete_expired_task_after))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_DeleteExpiredTaskAfter(ITaskSettings *iface, BSTR delay)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(delay));

    if (delay && !(str = wcsdup(delay))) return E_OUTOFMEMORY;
    free(taskset->delete_expired_task_after);
    taskset->delete_expired_task_after = str;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_Priority(ITaskSettings *iface, INT *priority)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, priority);

    if (!priority) return E_POINTER;

    *priority = taskset->priority;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_Priority(ITaskSettings *iface, INT priority)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, priority);

    taskset->priority = priority;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_Compatibility(ITaskSettings *iface, TASK_COMPATIBILITY *level)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, level);

    if (!level) return E_POINTER;

    *level = taskset->compatibility;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_Compatibility(ITaskSettings *iface, TASK_COMPATIBILITY level)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, level);

    taskset->compatibility = level;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_Hidden(ITaskSettings *iface, VARIANT_BOOL *hidden)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, hidden);

    if (!hidden) return E_POINTER;

    *hidden = taskset->hidden ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_Hidden(ITaskSettings *iface, VARIANT_BOOL hidden)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, hidden);

    taskset->hidden = !!hidden;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_IdleSettings(ITaskSettings *iface, IIdleSettings **settings)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, settings);

    if (!settings) return E_POINTER;

    IIdleSettings_AddRef(*settings = taskset->idle_settings);
    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_IdleSettings(ITaskSettings *iface, IIdleSettings *settings)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);
    HRESULT hr;

    TRACE("%p,%p\n", iface, settings);

    /* none: the defaults again */
    if (settings) IIdleSettings_AddRef(settings);
    else if (FAILED(hr = IdleSettings_create(&settings))) return hr;
    IIdleSettings_Release(taskset->idle_settings);
    taskset->idle_settings = settings;
    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_RunOnlyIfIdle(ITaskSettings *iface, VARIANT_BOOL *run)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, run);

    if (!run) return E_POINTER;

    *run = taskset->run_only_if_idle ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_RunOnlyIfIdle(ITaskSettings *iface, VARIANT_BOOL run)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, run);

    taskset->run_only_if_idle = !!run;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_WakeToRun(ITaskSettings *iface, VARIANT_BOOL *wake)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%p\n", iface, wake);

    if (!wake) return E_POINTER;

    *wake = taskset->wake_to_run ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_put_WakeToRun(ITaskSettings *iface, VARIANT_BOOL wake)
{
    TaskSettings *taskset = impl_from_ITaskSettings(iface);

    TRACE("%p,%d\n", iface, wake);

    taskset->wake_to_run = !!wake;

    return S_OK;
}

static HRESULT WINAPI TaskSettings_get_NetworkSettings(ITaskSettings *iface, INetworkSettings **settings)
{
    FIXME("%p,%p: stub\n", iface, settings);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskSettings_put_NetworkSettings(ITaskSettings *iface, INetworkSettings *settings)
{
    FIXME("%p,%p: stub\n", iface, settings);
    return E_NOTIMPL;
}

static const ITaskSettingsVtbl TaskSettings_vtbl =
{
    TaskSettings_QueryInterface,
    TaskSettings_AddRef,
    TaskSettings_Release,
    TaskSettings_GetTypeInfoCount,
    TaskSettings_GetTypeInfo,
    TaskSettings_GetIDsOfNames,
    TaskSettings_Invoke,
    TaskSettings_get_AllowDemandStart,
    TaskSettings_put_AllowDemandStart,
    TaskSettings_get_RestartInterval,
    TaskSettings_put_RestartInterval,
    TaskSettings_get_RestartCount,
    TaskSettings_put_RestartCount,
    TaskSettings_get_MultipleInstances,
    TaskSettings_put_MultipleInstances,
    TaskSettings_get_StopIfGoingOnBatteries,
    TaskSettings_put_StopIfGoingOnBatteries,
    TaskSettings_get_DisallowStartIfOnBatteries,
    TaskSettings_put_DisallowStartIfOnBatteries,
    TaskSettings_get_AllowHardTerminate,
    TaskSettings_put_AllowHardTerminate,
    TaskSettings_get_StartWhenAvailable,
    TaskSettings_put_StartWhenAvailable,
    TaskSettings_get_XmlText,
    TaskSettings_put_XmlText,
    TaskSettings_get_RunOnlyIfNetworkAvailable,
    TaskSettings_put_RunOnlyIfNetworkAvailable,
    TaskSettings_get_ExecutionTimeLimit,
    TaskSettings_put_ExecutionTimeLimit,
    TaskSettings_get_Enabled,
    TaskSettings_put_Enabled,
    TaskSettings_get_DeleteExpiredTaskAfter,
    TaskSettings_put_DeleteExpiredTaskAfter,
    TaskSettings_get_Priority,
    TaskSettings_put_Priority,
    TaskSettings_get_Compatibility,
    TaskSettings_put_Compatibility,
    TaskSettings_get_Hidden,
    TaskSettings_put_Hidden,
    TaskSettings_get_IdleSettings,
    TaskSettings_put_IdleSettings,
    TaskSettings_get_RunOnlyIfIdle,
    TaskSettings_put_RunOnlyIfIdle,
    TaskSettings_get_WakeToRun,
    TaskSettings_put_WakeToRun,
    TaskSettings_get_NetworkSettings,
    TaskSettings_put_NetworkSettings
};

static HRESULT TaskSettings_create(ITaskSettings **obj)
{
    TaskSettings *taskset;
    HRESULT hr;

    taskset = malloc(sizeof(*taskset));
    if (!taskset) return E_OUTOFMEMORY;

    if (FAILED(hr = IdleSettings_create(&taskset->idle_settings)))
    {
        free(taskset);
        return hr;
    }

    taskset->ITaskSettings_iface.lpVtbl = &TaskSettings_vtbl;
    taskset->ref = 1;
    /* set the defaults */
    taskset->restart_interval = NULL;
    taskset->execution_time_limit = wcsdup(L"PT72H");
    taskset->delete_expired_task_after = NULL;
    taskset->restart_count = 0;
    taskset->priority = 7;
    taskset->policy = TASK_INSTANCES_IGNORE_NEW;
    taskset->compatibility = TASK_COMPATIBILITY_V2;
    taskset->allow_on_demand_start = TRUE;
    taskset->stop_if_going_on_batteries = TRUE;
    taskset->disallow_start_if_on_batteries = TRUE;
    taskset->allow_hard_terminate = TRUE;
    taskset->start_when_available = FALSE;
    taskset->run_only_if_network_available = FALSE;
    taskset->enabled = TRUE;
    taskset->hidden = FALSE;
    taskset->run_only_if_idle = FALSE;
    taskset->wake_to_run = FALSE;

    *obj = &taskset->ITaskSettings_iface;

    TRACE("created %p\n", *obj);

    return S_OK;
}

typedef struct
{
    IPrincipal IPrincipal_iface;
    LONG ref;
    WCHAR *id;
    WCHAR *display_name;
    WCHAR *user_id;
    WCHAR *group_id;
    TASK_LOGON_TYPE logon_type;
    TASK_RUNLEVEL_TYPE run_level;
} Principal;

static inline Principal *impl_from_IPrincipal(IPrincipal *iface)
{
    return CONTAINING_RECORD(iface, Principal, IPrincipal_iface);
}

static ULONG WINAPI Principal_AddRef(IPrincipal *iface)
{
    Principal *principal = impl_from_IPrincipal(iface);
    return InterlockedIncrement(&principal->ref);
}

static ULONG WINAPI Principal_Release(IPrincipal *iface)
{
    Principal *principal = impl_from_IPrincipal(iface);
    LONG ref = InterlockedDecrement(&principal->ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);
        free(principal->id);
        free(principal->display_name);
        free(principal->user_id);
        free(principal->group_id);
        free(principal);
    }

    return ref;
}

static HRESULT WINAPI Principal_QueryInterface(IPrincipal *iface, REFIID riid, void **obj)
{
    if (!riid || !obj) return E_INVALIDARG;

    TRACE("%p,%s,%p\n", iface, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_IPrincipal) ||
        IsEqualGUID(riid, &IID_IDispatch) ||
        IsEqualGUID(riid, &IID_IUnknown))
    {
        IPrincipal_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    FIXME("interface %s is not implemented\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static HRESULT WINAPI Principal_GetTypeInfoCount(IPrincipal *iface, UINT *count)
{
    FIXME("%p,%p: stub\n", iface, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI Principal_GetTypeInfo(IPrincipal *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    FIXME("%p,%u,%lu,%p: stub\n", iface, index, lcid, info);
    return E_NOTIMPL;
}

static HRESULT WINAPI Principal_GetIDsOfNames(IPrincipal *iface, REFIID riid, LPOLESTR *names,
                                              UINT count, LCID lcid, DISPID *dispid)
{
    FIXME("%p,%s,%p,%u,%lu,%p: stub\n", iface, debugstr_guid(riid), names, count, lcid, dispid);
    return E_NOTIMPL;
}

static HRESULT WINAPI Principal_Invoke(IPrincipal *iface, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                                       DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr)
{
    FIXME("%p,%ld,%s,%04lx,%04x,%p,%p,%p,%p: stub\n", iface, dispid, debugstr_guid(riid), lcid, flags,
          params, result, excepinfo, argerr);
    return E_NOTIMPL;
}

static HRESULT WINAPI Principal_get_Id(IPrincipal *iface, BSTR *id)
{
    TRACE("%p,%p\n", iface, id);

    return get_string_property(impl_from_IPrincipal(iface)->id, id);
}

static HRESULT WINAPI Principal_put_Id(IPrincipal *iface, BSTR id)
{
    TRACE("%p,%s\n", iface, debugstr_w(id));

    return put_string_property(&impl_from_IPrincipal(iface)->id, id);
}

static HRESULT WINAPI Principal_get_DisplayName(IPrincipal *iface, BSTR *name)
{
    TRACE("%p,%p\n", iface, name);

    return get_string_property(impl_from_IPrincipal(iface)->display_name, name);
}

static HRESULT WINAPI Principal_put_DisplayName(IPrincipal *iface, BSTR name)
{
    TRACE("%p,%s\n", iface, debugstr_w(name));

    return put_string_property(&impl_from_IPrincipal(iface)->display_name, name);
}

struct service_account
{
    const WCHAR *sid, *name, *other_name;
};

/* The object shows a service account's name, the text has its SID. Windows knows these names and no others
 * ("LocalSystem" is not one), so no name is looked up: that can take long in a domain. */
static const struct service_account *find_service_account(const WCHAR *user)
{
    static const struct service_account accounts[] =
    {
        { L"S-1-5-18", L"SYSTEM", L"SYSTEM" },
        { L"S-1-5-19", L"LOCAL SERVICE", L"LocalService" },
        { L"S-1-5-20", L"NETWORK SERVICE", L"NetworkService" },
    };
    static const WCHAR authority[] = L"NT AUTHORITY\\";
    const WCHAR *name = user;
    unsigned int i;

    if (!user) return NULL;
    if (!wcsnicmp(name, authority, ARRAY_SIZE(authority) - 1)) name += ARRAY_SIZE(authority) - 1;
    for (i = 0; i < ARRAY_SIZE(accounts); i++)
        if (!wcsicmp(user, accounts[i].sid) || !wcsicmp(name, accounts[i].name) || !wcsicmp(name, accounts[i].other_name))
            return &accounts[i];
    return NULL;
}

static HRESULT WINAPI Principal_get_UserId(IPrincipal *iface, BSTR *user_id)
{
    TRACE("%p,%p\n", iface, user_id);

    return get_string_property(impl_from_IPrincipal(iface)->user_id, user_id);
}

static HRESULT WINAPI Principal_put_UserId(IPrincipal *iface, BSTR user_id)
{
    const struct service_account *account;

    TRACE("%p,%s\n", iface, debugstr_w(user_id));

    if ((account = find_service_account(user_id))) return put_string_property(&impl_from_IPrincipal(iface)->user_id, account->name);
    return put_string_property(&impl_from_IPrincipal(iface)->user_id, user_id);
}

static HRESULT WINAPI Principal_get_LogonType(IPrincipal *iface, TASK_LOGON_TYPE *logon_type)
{
    TRACE("%p,%p\n", iface, logon_type);

    if (!logon_type) return E_POINTER;

    *logon_type = impl_from_IPrincipal(iface)->logon_type;
    return S_OK;
}

static HRESULT WINAPI Principal_put_LogonType(IPrincipal *iface, TASK_LOGON_TYPE logon_type)
{
    TRACE("%p,%u\n", iface, logon_type);

    if (logon_type == TASK_LOGON_NONE) return E_INVALIDARG;

    /* (one that a text cannot say fails when the text is made, as on Windows) */
    impl_from_IPrincipal(iface)->logon_type = logon_type;
    return S_OK;
}

static HRESULT WINAPI Principal_get_GroupId(IPrincipal *iface, BSTR *group_id)
{
    TRACE("%p,%p\n", iface, group_id);

    return get_string_property(impl_from_IPrincipal(iface)->group_id, group_id);
}

static HRESULT WINAPI Principal_put_GroupId(IPrincipal *iface, BSTR group_id)
{
    TRACE("%p,%s\n", iface, debugstr_w(group_id));

    return put_string_property(&impl_from_IPrincipal(iface)->group_id, group_id);
}

static HRESULT WINAPI Principal_get_RunLevel(IPrincipal *iface, TASK_RUNLEVEL_TYPE *run_level)
{
    TRACE("%p,%p\n", iface, run_level);

    if (!run_level) return E_POINTER;

    *run_level = impl_from_IPrincipal(iface)->run_level;
    return S_OK;
}

static HRESULT WINAPI Principal_put_RunLevel(IPrincipal *iface, TASK_RUNLEVEL_TYPE run_level)
{
    TRACE("%p,%u\n", iface, run_level);

    impl_from_IPrincipal(iface)->run_level = run_level;
    return S_OK;
}

static const IPrincipalVtbl Principal_vtbl =
{
    Principal_QueryInterface,
    Principal_AddRef,
    Principal_Release,
    Principal_GetTypeInfoCount,
    Principal_GetTypeInfo,
    Principal_GetIDsOfNames,
    Principal_Invoke,
    Principal_get_Id,
    Principal_put_Id,
    Principal_get_DisplayName,
    Principal_put_DisplayName,
    Principal_get_UserId,
    Principal_put_UserId,
    Principal_get_LogonType,
    Principal_put_LogonType,
    Principal_get_GroupId,
    Principal_put_GroupId,
    Principal_get_RunLevel,
    Principal_put_RunLevel
};

static HRESULT Principal_create(IPrincipal **obj)
{
    Principal *principal;

    principal = calloc(1, sizeof(*principal));
    if (!principal) return E_OUTOFMEMORY;

    principal->IPrincipal_iface.lpVtbl = &Principal_vtbl;
    principal->ref = 1;
    principal->logon_type = TASK_LOGON_INTERACTIVE_TOKEN;

    *obj = &principal->IPrincipal_iface;

    TRACE("created %p\n", *obj);

    return S_OK;
}

typedef struct
{
    IExecAction IExecAction_iface;
    LONG ref;
    WCHAR *path;
    WCHAR *directory;
    WCHAR *args;
    WCHAR *id;
} ExecAction;

static inline ExecAction *impl_from_IExecAction(IExecAction *iface)
{
    return CONTAINING_RECORD(iface, ExecAction, IExecAction_iface);
}

static ULONG WINAPI ExecAction_AddRef(IExecAction *iface)
{
    ExecAction *action = impl_from_IExecAction(iface);
    return InterlockedIncrement(&action->ref);
}

static ULONG WINAPI ExecAction_Release(IExecAction *iface)
{
    ExecAction *action = impl_from_IExecAction(iface);
    LONG ref = InterlockedDecrement(&action->ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);
        free(action->path);
        free(action->directory);
        free(action->args);
        free(action->id);
        free(action);
    }

    return ref;
}

static HRESULT WINAPI ExecAction_QueryInterface(IExecAction *iface, REFIID riid, void **obj)
{
    if (!riid || !obj) return E_INVALIDARG;

    TRACE("%p,%s,%p\n", iface, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_IExecAction) ||
        IsEqualGUID(riid, &IID_IAction) ||
        IsEqualGUID(riid, &IID_IDispatch) ||
        IsEqualGUID(riid, &IID_IUnknown))
    {
        IExecAction_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    FIXME("interface %s is not implemented\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static HRESULT WINAPI ExecAction_GetTypeInfoCount(IExecAction *iface, UINT *count)
{
    FIXME("%p,%p: stub\n", iface, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI ExecAction_GetTypeInfo(IExecAction *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    FIXME("%p,%u,%lu,%p: stub\n", iface, index, lcid, info);
    return E_NOTIMPL;
}

static HRESULT WINAPI ExecAction_GetIDsOfNames(IExecAction *iface, REFIID riid, LPOLESTR *names,
                                               UINT count, LCID lcid, DISPID *dispid)
{
    FIXME("%p,%s,%p,%u,%lu,%p: stub\n", iface, debugstr_guid(riid), names, count, lcid, dispid);
    return E_NOTIMPL;
}

static HRESULT WINAPI ExecAction_Invoke(IExecAction *iface, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                                        DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr)
{
    FIXME("%p,%ld,%s,%04lx,%04x,%p,%p,%p,%p: stub\n", iface, dispid, debugstr_guid(riid), lcid, flags,
          params, result, excepinfo, argerr);
    return E_NOTIMPL;
}

static HRESULT WINAPI ExecAction_get_Id(IExecAction *iface, BSTR *id)
{
    ExecAction *action = impl_from_IExecAction(iface);

    TRACE("%p,%p\n", iface, id);

    if (!id) return E_POINTER;

    if (!action->id) *id = NULL;
    else if (!(*id = SysAllocString(action->id))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI ExecAction_put_Id(IExecAction *iface, BSTR id)
{
    ExecAction *action = impl_from_IExecAction(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(id));

    if (id && !(str = wcsdup((id)))) return E_OUTOFMEMORY;
    free(action->id);
    action->id = str;

    return S_OK;
}

static HRESULT WINAPI ExecAction_get_Type(IExecAction *iface, TASK_ACTION_TYPE *type)
{
    TRACE("%p,%p\n", iface, type);

    if (!type) return E_POINTER;

    *type = TASK_ACTION_EXEC;

    return S_OK;
}

static HRESULT WINAPI ExecAction_get_Path(IExecAction *iface, BSTR *path)
{
    ExecAction *action = impl_from_IExecAction(iface);

    TRACE("%p,%p\n", iface, path);

    if (!path) return E_POINTER;

    if (!action->path) *path = NULL;
    else if (!(*path = SysAllocString(action->path))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI ExecAction_put_Path(IExecAction *iface, BSTR path)
{
    ExecAction *action = impl_from_IExecAction(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(path));

    if (path && !(str = wcsdup((path)))) return E_OUTOFMEMORY;
    free(action->path);
    action->path = str;

    return S_OK;
}

static HRESULT WINAPI ExecAction_get_Arguments(IExecAction *iface, BSTR *arguments)
{
    ExecAction *action = impl_from_IExecAction(iface);

    TRACE("%p,%p\n", iface, arguments);

    if (!arguments) return E_POINTER;

    if (!action->args) *arguments = NULL;
    else if (!(*arguments = SysAllocString(action->args))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI ExecAction_put_Arguments(IExecAction *iface, BSTR arguments)
{
    ExecAction *action = impl_from_IExecAction(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(arguments));

    if (arguments && !(str = wcsdup((arguments)))) return E_OUTOFMEMORY;
    free(action->args);
    action->args = str;

    return S_OK;
}

static HRESULT WINAPI ExecAction_get_WorkingDirectory(IExecAction *iface, BSTR *directory)
{
    ExecAction *action = impl_from_IExecAction(iface);

    TRACE("%p,%p\n", iface, directory);

    if (!directory) return E_POINTER;

    if (!action->directory) *directory = NULL;
    else if (!(*directory = SysAllocString(action->directory))) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI ExecAction_put_WorkingDirectory(IExecAction *iface, BSTR directory)
{
    ExecAction *action = impl_from_IExecAction(iface);
    WCHAR *str = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(directory));

    if (directory && !(str = wcsdup((directory)))) return E_OUTOFMEMORY;
    free(action->directory);
    action->directory = str;

    return S_OK;
}

static const IExecActionVtbl Action_vtbl =
{
    ExecAction_QueryInterface,
    ExecAction_AddRef,
    ExecAction_Release,
    ExecAction_GetTypeInfoCount,
    ExecAction_GetTypeInfo,
    ExecAction_GetIDsOfNames,
    ExecAction_Invoke,
    ExecAction_get_Id,
    ExecAction_put_Id,
    ExecAction_get_Type,
    ExecAction_get_Path,
    ExecAction_put_Path,
    ExecAction_get_Arguments,
    ExecAction_put_Arguments,
    ExecAction_get_WorkingDirectory,
    ExecAction_put_WorkingDirectory
};

static HRESULT ExecAction_create(IExecAction **obj)
{
    ExecAction *action;

    action = malloc(sizeof(*action));
    if (!action) return E_OUTOFMEMORY;

    action->IExecAction_iface.lpVtbl = &Action_vtbl;
    action->ref = 1;
    action->path = NULL;
    action->directory = NULL;
    action->args = NULL;
    action->id = NULL;

    *obj = &action->IExecAction_iface;

    TRACE("created %p\n", *obj);

    return S_OK;
}

typedef struct
{
    IActionCollection IActionCollection_iface;
    LONG ref;
    struct object_list list;
    WCHAR *context;
} Actions;

static inline Actions *impl_from_IActionCollection(IActionCollection *iface)
{
    return CONTAINING_RECORD(iface, Actions, IActionCollection_iface);
}

static ULONG WINAPI Actions_AddRef(IActionCollection *iface)
{
    Actions *actions = impl_from_IActionCollection(iface);
    return InterlockedIncrement(&actions->ref);
}

static ULONG WINAPI Actions_Release(IActionCollection *iface)
{
    Actions *actions = impl_from_IActionCollection(iface);
    LONG ref = InterlockedDecrement(&actions->ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);
        object_list_clear(&actions->list);
        free(actions->context);
        free(actions);
    }

    return ref;
}

static HRESULT WINAPI Actions_QueryInterface(IActionCollection *iface, REFIID riid, void **obj)
{
    if (!riid || !obj) return E_INVALIDARG;

    TRACE("%p,%s,%p\n", iface, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_IActionCollection) ||
        IsEqualGUID(riid, &IID_IDispatch) ||
        IsEqualGUID(riid, &IID_IUnknown))
    {
        IActionCollection_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    FIXME("interface %s is not implemented\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static HRESULT WINAPI Actions_GetTypeInfoCount(IActionCollection *iface, UINT *count)
{
    FIXME("%p,%p: stub\n", iface, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI Actions_GetTypeInfo(IActionCollection *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    FIXME("%p,%u,%lu,%p: stub\n", iface, index, lcid, info);
    return E_NOTIMPL;
}

static HRESULT WINAPI Actions_GetIDsOfNames(IActionCollection *iface, REFIID riid, LPOLESTR *names,
                                            UINT count, LCID lcid, DISPID *dispid)
{
    FIXME("%p,%s,%p,%u,%lu,%p: stub\n", iface, debugstr_guid(riid), names, count, lcid, dispid);
    return E_NOTIMPL;
}

static HRESULT WINAPI Actions_Invoke(IActionCollection *iface, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                                     DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr)
{
    FIXME("%p,%ld,%s,%04lx,%04x,%p,%p,%p,%p: stub\n", iface, dispid, debugstr_guid(riid), lcid, flags,
          params, result, excepinfo, argerr);
    return E_NOTIMPL;
}

static HRESULT WINAPI Actions_get_Count(IActionCollection *iface, LONG *count)
{
    TRACE("%p,%p\n", iface, count);

    return object_list_count(&impl_from_IActionCollection(iface)->list, count);
}

static HRESULT WINAPI Actions_get_Item(IActionCollection *iface, LONG index, IAction **action)
{
    TRACE("%p,%ld,%p\n", iface, index, action);

    return object_list_get(&impl_from_IActionCollection(iface)->list, index, (void **)action);
}

static HRESULT WINAPI Actions_get__NewEnum(IActionCollection *iface, IUnknown **penum)
{
    TRACE("%p,%p\n", iface, penum);

    return object_list_enum(&impl_from_IActionCollection(iface)->list, penum);
}

static HRESULT WINAPI Actions_get_XmlText(IActionCollection *iface, BSTR *xml)
{
    FIXME("%p,%p: stub\n", iface, xml);
    return E_NOTIMPL;
}

static HRESULT WINAPI Actions_put_XmlText(IActionCollection *iface, BSTR xml)
{
    FIXME("%p,%s: stub\n", iface, debugstr_w(xml));
    return E_NOTIMPL;
}

static HRESULT WINAPI Actions_Create(IActionCollection *iface, TASK_ACTION_TYPE type, IAction **action)
{
    HRESULT hr;

    TRACE("%p,%u,%p\n", iface, type, action);

    if (!action) return E_POINTER;
    *action = NULL;

    switch (type)
    {
    case TASK_ACTION_EXEC:
        hr = ExecAction_create((IExecAction **)action);
        break;

    case TASK_ACTION_COM_HANDLER:
    case TASK_ACTION_SEND_EMAIL:
    case TASK_ACTION_SHOW_MESSAGE:
        FIXME("unimplemented type %u\n", type);
        return E_NOTIMPL;

    default:
        return E_INVALIDARG;
    }
    if (FAILED(hr)) return hr;

    if (FAILED(hr = object_list_add(&impl_from_IActionCollection(iface)->list, (IDispatch *)*action)))
    {
        IAction_Release(*action);
        *action = NULL;
    }
    return hr;
}

static HRESULT WINAPI Actions_Remove(IActionCollection *iface, VARIANT index)
{
    TRACE("%p,%s\n", iface, debugstr_variant(&index));

    return object_list_remove(&impl_from_IActionCollection(iface)->list, &index);
}

static HRESULT WINAPI Actions_Clear(IActionCollection *iface)
{
    TRACE("%p\n", iface);

    object_list_clear(&impl_from_IActionCollection(iface)->list);
    return S_OK;
}

static HRESULT WINAPI Actions_get_Context(IActionCollection *iface, BSTR *ctx)
{
    TRACE("%p,%p\n", iface, ctx);

    return get_string_property(impl_from_IActionCollection(iface)->context, ctx);
}

static HRESULT WINAPI Actions_put_Context(IActionCollection *iface, BSTR ctx)
{
    TRACE("%p,%s\n", iface, debugstr_w(ctx));

    return put_string_property(&impl_from_IActionCollection(iface)->context, ctx);
}

static const IActionCollectionVtbl Actions_vtbl =
{
    Actions_QueryInterface,
    Actions_AddRef,
    Actions_Release,
    Actions_GetTypeInfoCount,
    Actions_GetTypeInfo,
    Actions_GetIDsOfNames,
    Actions_Invoke,
    Actions_get_Count,
    Actions_get_Item,
    Actions_get__NewEnum,
    Actions_get_XmlText,
    Actions_put_XmlText,
    Actions_Create,
    Actions_Remove,
    Actions_Clear,
    Actions_get_Context,
    Actions_put_Context
};

/* NULL when the collection is an object of the program's own */
static struct object_list *Actions_get_list(IActionCollection *iface)
{
    return iface->lpVtbl == &Actions_vtbl ? &impl_from_IActionCollection(iface)->list : NULL;
}

static HRESULT Actions_create(IActionCollection **obj)
{
    Actions *actions;

    actions = calloc(1, sizeof(*actions));
    if (!actions) return E_OUTOFMEMORY;

    actions->IActionCollection_iface.lpVtbl = &Actions_vtbl;
    actions->ref = 1;

    *obj = &actions->IActionCollection_iface;

    TRACE("created %p\n", *obj);

    return S_OK;
}

typedef struct
{
    ITaskDefinition ITaskDefinition_iface;
    LONG ref;
    IRegistrationInfo *reginfo;
    ITaskSettings *taskset;
    ITriggerCollection *triggers;
    IPrincipal *principal;
    IActionCollection *actions;
    BSTR data;
    WCHAR *given_xml;   /* the text it was read from, and what it made of that then */
    WCHAR *made_xml;
    BOOL incomplete;    /* the given text has parts that the objects do not keep */
    BOOL changed;       /* one of the objects was replaced since */
} TaskDefinition;

static inline TaskDefinition *impl_from_ITaskDefinition(ITaskDefinition *iface)
{
    return CONTAINING_RECORD(iface, TaskDefinition, ITaskDefinition_iface);
}

static ULONG WINAPI TaskDefinition_AddRef(ITaskDefinition *iface)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);
    return InterlockedIncrement(&taskdef->ref);
}

static ULONG WINAPI TaskDefinition_Release(ITaskDefinition *iface)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);
    LONG ref = InterlockedDecrement(&taskdef->ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);

        if (taskdef->reginfo)
            IRegistrationInfo_Release(taskdef->reginfo);
        if (taskdef->taskset)
            ITaskSettings_Release(taskdef->taskset);
        if (taskdef->triggers)
            ITriggerCollection_Release(taskdef->triggers);
        if (taskdef->principal)
            IPrincipal_Release(taskdef->principal);
        if (taskdef->actions)
            IActionCollection_Release(taskdef->actions);
        if (taskdef->data)
            SysFreeString(taskdef->data);
        free(taskdef->given_xml);
        free(taskdef->made_xml);

        free(taskdef);
    }

    return ref;
}

static HRESULT WINAPI TaskDefinition_QueryInterface(ITaskDefinition *iface, REFIID riid, void **obj)
{
    if (!riid || !obj) return E_INVALIDARG;

    TRACE("%p,%s,%p\n", iface, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_ITaskDefinition) ||
        IsEqualGUID(riid, &IID_IDispatch) ||
        IsEqualGUID(riid, &IID_IUnknown))
    {
        ITaskDefinition_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    FIXME("interface %s is not implemented\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static HRESULT WINAPI TaskDefinition_GetTypeInfoCount(ITaskDefinition *iface, UINT *count)
{
    FIXME("%p,%p: stub\n", iface, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskDefinition_GetTypeInfo(ITaskDefinition *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    FIXME("%p,%u,%lu,%p: stub\n", iface, index, lcid, info);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskDefinition_GetIDsOfNames(ITaskDefinition *iface, REFIID riid, LPOLESTR *names,
                                                   UINT count, LCID lcid, DISPID *dispid)
{
    FIXME("%p,%s,%p,%u,%lu,%p: stub\n", iface, debugstr_guid(riid), names, count, lcid, dispid);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskDefinition_Invoke(ITaskDefinition *iface, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                                            DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr)
{
    FIXME("%p,%ld,%s,%04lx,%04x,%p,%p,%p,%p: stub\n", iface, dispid, debugstr_guid(riid), lcid, flags,
          params, result, excepinfo, argerr);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskDefinition_get_RegistrationInfo(ITaskDefinition *iface, IRegistrationInfo **info)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);
    HRESULT hr;

    TRACE("%p,%p\n", iface, info);

    if (!info) return E_POINTER;

    if (!taskdef->reginfo)
    {
        hr = RegistrationInfo_create(&taskdef->reginfo);
        if (hr != S_OK) return hr;
    }

    IRegistrationInfo_AddRef(taskdef->reginfo);
    *info = taskdef->reginfo;

    return S_OK;
}

static HRESULT WINAPI TaskDefinition_put_RegistrationInfo(ITaskDefinition *iface, IRegistrationInfo *info)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);

    TRACE("%p,%p\n", iface, info);

    if (!info) return E_POINTER;

    if (taskdef->reginfo != info) taskdef->changed = TRUE;

    if (taskdef->reginfo)
        IRegistrationInfo_Release(taskdef->reginfo);

    IRegistrationInfo_AddRef(info);
    taskdef->reginfo = info;

    return S_OK;
}

static HRESULT WINAPI TaskDefinition_get_Triggers(ITaskDefinition *iface, ITriggerCollection **triggers)
{
    TaskDefinition *This = impl_from_ITaskDefinition(iface);
    HRESULT hr;

    TRACE("%p,%p\n", This, triggers);

    if (!triggers) return E_POINTER;

    if (!This->triggers && FAILED(hr = TriggerCollection_create(&This->triggers))) return hr;

    ITriggerCollection_AddRef(*triggers = This->triggers);
    return S_OK;
}

static HRESULT WINAPI TaskDefinition_put_Triggers(ITaskDefinition *iface, ITriggerCollection *triggers)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);

    TRACE("%p,%p\n", iface, triggers);

    if (!triggers) return E_POINTER;

    if (taskdef->triggers != triggers) taskdef->changed = TRUE;

    if (taskdef->triggers)
        ITriggerCollection_Release(taskdef->triggers);

    ITriggerCollection_AddRef(triggers);
    taskdef->triggers = triggers;

    return S_OK;
}

static HRESULT WINAPI TaskDefinition_get_Settings(ITaskDefinition *iface, ITaskSettings **settings)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);
    HRESULT hr;

    TRACE("%p,%p\n", iface, settings);

    if (!settings) return E_POINTER;

    if (!taskdef->taskset)
    {
        hr = TaskSettings_create(&taskdef->taskset);
        if (hr != S_OK) return hr;
    }

    ITaskSettings_AddRef(taskdef->taskset);
    *settings = taskdef->taskset;

    return S_OK;
}

static HRESULT WINAPI TaskDefinition_put_Settings(ITaskDefinition *iface, ITaskSettings *settings)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);

    TRACE("%p,%p\n", iface, settings);

    if (!settings) return E_POINTER;

    if (taskdef->taskset != settings) taskdef->changed = TRUE;

    if (taskdef->taskset)
        ITaskSettings_Release(taskdef->taskset);

    ITaskSettings_AddRef(settings);
    taskdef->taskset = settings;

    return S_OK;
}

static HRESULT WINAPI TaskDefinition_get_Data(ITaskDefinition *iface, BSTR *data)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);

    TRACE("%p,%p\n", iface, data);

    if (!data) return E_POINTER;

    if (!taskdef->data)
        *data = NULL;
    else
    {
        *data = SysAllocString(taskdef->data);
        if (!*data) return E_OUTOFMEMORY;
    }

    return S_OK;
}

static HRESULT WINAPI TaskDefinition_put_Data(ITaskDefinition *iface, BSTR data)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);
    BSTR copy = NULL;

    TRACE("%p,%s\n", iface, debugstr_w(data));

    if (data)
    {
        copy = SysAllocString(data);
        if (!copy) return E_OUTOFMEMORY;
    }

    if (taskdef->data)
        SysFreeString(taskdef->data);

    taskdef->data = copy;
    return S_OK;
}

static HRESULT WINAPI TaskDefinition_get_Principal(ITaskDefinition *iface, IPrincipal **principal)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);
    HRESULT hr;

    TRACE("%p,%p\n", iface, principal);

    if (!principal) return E_POINTER;

    if (!taskdef->principal)
    {
        hr = Principal_create(&taskdef->principal);
        if (hr != S_OK) return hr;
    }

    IPrincipal_AddRef(taskdef->principal);
    *principal = taskdef->principal;

    return S_OK;
}

static HRESULT WINAPI TaskDefinition_put_Principal(ITaskDefinition *iface, IPrincipal *principal)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);

    TRACE("%p,%p\n", iface, principal);

    if (!principal) return E_POINTER;

    if (taskdef->principal != principal) taskdef->changed = TRUE;

    if (taskdef->principal)
        IPrincipal_Release(taskdef->principal);

    IPrincipal_AddRef(principal);
    taskdef->principal = principal;

    return S_OK;
}

static HRESULT WINAPI TaskDefinition_get_Actions(ITaskDefinition *iface, IActionCollection **actions)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);
    HRESULT hr;

    TRACE("%p,%p\n", iface, actions);

    if (!actions) return E_POINTER;

    if (!taskdef->actions)
    {
        hr = Actions_create(&taskdef->actions);
        if (hr != S_OK) return hr;
    }

    IActionCollection_AddRef(taskdef->actions);
    *actions = taskdef->actions;

    return S_OK;
}

static HRESULT WINAPI TaskDefinition_put_Actions(ITaskDefinition *iface, IActionCollection *actions)
{
    TaskDefinition *taskdef = impl_from_ITaskDefinition(iface);

    TRACE("%p,%p\n", iface, actions);

    if (!actions) return E_POINTER;

    if (taskdef->actions != actions) taskdef->changed = TRUE;

    if (taskdef->actions)
        IActionCollection_Release(taskdef->actions);

    IActionCollection_AddRef(actions);
    taskdef->actions = actions;

    return S_OK;
}

/* A text as Windows writes it: UTF-16, CRLF, elements without content as <Name />, no line end after the last tag.
 * The first error stays, and everything after it does nothing. */
struct xml_writer
{
    WCHAR *text;
    size_t len, size;
    size_t opened;      /* where the text ended after the last start tag */
    int indent;
    BOOL all;           /* for comparing: also the values that Windows leaves out of the text */
    HRESULT hr;
};

static void write_chars(struct xml_writer *w, const WCHAR *str, size_t len)
{
    if (FAILED(w->hr)) return;
    if (w->len + len + 1 > w->size)
    {
        size_t size = max(w->size * 2, w->len + len + 1024);
        WCHAR *text = realloc(w->text, size * sizeof(WCHAR));

        if (!text)
        {
            w->hr = E_OUTOFMEMORY;
            return;
        }
        w->text = text;
        w->size = size;
    }
    memcpy(w->text + w->len, str, len * sizeof(WCHAR));
    w->len += len;
    w->text[w->len] = 0;
}

static void write_string(struct xml_writer *w, const WCHAR *str)
{
    write_chars(w, str, wcslen(str));
}

/* every text and attribute that comes from outside goes through here */
enum text_kind { TEXT_CONTENT, TEXT_ATTRIBUTE, TEXT_CDATA };

/* As Windows writes it: a line end is CR LF, except in an attribute; what XML cannot hold is an error, because no
 * reader opens a task with it again. */
static void write_escaped(struct xml_writer *w, const WCHAR *str, enum text_kind kind)
{
    const WCHAR *p;

    for (p = str; *p && SUCCEEDED(w->hr); p++)
    {
        if (IS_HIGH_SURROGATE(*p) && IS_LOW_SURROGATE(p[1]))
        {
            write_chars(w, p++, 2);
            continue;
        }
        if (IS_HIGH_SURROGATE(*p) || IS_LOW_SURROGATE(*p))
        {
            w->hr = WR_E_INVALIDSURROGATEPAIR;
            break;
        }
        switch (*p)
        {
        case '\t':
            if (kind == TEXT_ATTRIBUTE) write_string(w, L"&#x9;");
            else write_chars(w, p, 1);
            break;
        case '\r':
            if (kind == TEXT_ATTRIBUTE) write_string(w, L"&#xD;");
            else if (p[1] != '\n') write_string(w, L"\r\n");
            break;
        case '\n':
            write_string(w, kind == TEXT_ATTRIBUTE ? L"&#xA;" : L"\r\n");
            break;
        case '&':
            write_string(w, kind == TEXT_CDATA ? L"&" : L"&amp;");
            break;
        case '<':
            write_string(w, kind == TEXT_CDATA ? L"<" : L"&lt;");
            break;
        case '>':
            /* the end of a CDATA section cannot stand inside one: it is divided between two */
            if (kind == TEXT_CDATA && p - str >= 2 && p[-1] == ']' && p[-2] == ']') write_string(w, L"]]><![CDATA[");
            write_string(w, kind == TEXT_CONTENT ? L"&gt;" : L">");
            break;
        case '"':
            write_string(w, kind == TEXT_ATTRIBUTE ? L"&quot;" : L"\"");
            break;
        default:
            if (*p < ' ' || *p >= 0xfffe) w->hr = WC_E_XMLCHARACTER;
            else write_chars(w, p, 1);
            break;
        }
    }
}

static void write_indent(struct xml_writer *w)
{
    int i;

    for (i = 0; i < w->indent; i++) write_string(w, L"  ");
}

/* the attribute is written when it has a value */
static void open_element(struct xml_writer *w, const WCHAR *name, const WCHAR *attr, const WCHAR *value)
{
    write_indent(w);
    write_string(w, L"<");
    write_string(w, name);
    if (value && *value)
    {
        write_string(w, L" ");
        write_string(w, attr);
        write_string(w, L"=\"");
        write_escaped(w, value, TEXT_ATTRIBUTE);
        write_string(w, L"\"");
    }
    write_string(w, L">\r\n");
    w->indent++;
    w->opened = w->len;
}

static void close_element(struct xml_writer *w, const WCHAR *name)
{
    w->indent--;
    if (SUCCEEDED(w->hr) && w->opened == w->len)
    {
        w->len -= 3;    /* the start tag's end */
        write_string(w, L" />\r\n");
        return;
    }
    write_indent(w);
    write_string(w, L"</");
    write_string(w, name);
    write_string(w, L">\r\n");
}

static void write_text_value(struct xml_writer *w, const WCHAR *name, const WCHAR *value)
{
    write_indent(w);
    write_string(w, L"<");
    write_string(w, name);
    write_string(w, L">");
    write_escaped(w, value, TEXT_CONTENT);
    write_string(w, L"</");
    write_string(w, name);
    write_string(w, L">\r\n");
}

/* The writers below read every object through its interface, because a program may have put one of its own. A value
 * that cannot be read fails the whole text. */
static BOOL check_read(struct xml_writer *w, HRESULT hr)
{
    if (SUCCEEDED(w->hr) && FAILED(hr)) w->hr = hr;
    return SUCCEEDED(w->hr);
}

/* a value that the text does not have, but a comparison needs */
static void write_hidden_value(struct xml_writer *w, int value, const WCHAR *str)
{
    WCHAR s[32];

    if (!w->all) return;
    swprintf(s, ARRAY_SIZE(s), L"<!-- %d ", value);
    write_string(w, s);
    if (str) write_escaped(w, str, TEXT_CONTENT);
    write_string(w, L" -->");
}

/* what a getter gave: written when it is set and not empty; freed */
static void write_string_property(struct xml_writer *w, const WCHAR *name, HRESULT hr, BSTR *str)
{
    if (check_read(w, hr) && *str && **str) write_text_value(w, name, *str);
    if (SUCCEEDED(hr)) SysFreeString(*str);
    *str = NULL;
}

static void write_bool_property(struct xml_writer *w, const WCHAR *name, HRESULT hr, const VARIANT_BOOL *value)
{
    if (check_read(w, hr)) write_text_value(w, name, *value ? L"true" : L"false");
}

static void write_int_property(struct xml_writer *w, const WCHAR *name, HRESULT hr, int value)
{
    WCHAR s[32];

    if (!check_read(w, hr)) return;
    swprintf(s, ARRAY_SIZE(s), L"%d", value);
    write_text_value(w, name, s);
}

static void write_registration_info(struct xml_writer *w, IRegistrationInfo *info)
{
    BSTR str = NULL;
    VARIANT var;
    HRESULT hr;

    open_element(w, L"RegistrationInfo", NULL, NULL);
    if (info)
    {
        hr = IRegistrationInfo_get_Source(info, &str);
        write_string_property(w, L"Source", hr, &str);
        hr = IRegistrationInfo_get_Date(info, &str);
        write_string_property(w, L"Date", hr, &str);
        hr = IRegistrationInfo_get_Author(info, &str);
        write_string_property(w, L"Author", hr, &str);
        hr = IRegistrationInfo_get_Version(info, &str);
        write_string_property(w, L"Version", hr, &str);
        hr = IRegistrationInfo_get_Description(info, &str);
        write_string_property(w, L"Description", hr, &str);
        hr = IRegistrationInfo_get_Documentation(info, &str);
        write_string_property(w, L"Documentation", hr, &str);
        hr = IRegistrationInfo_get_URI(info, &str);
        write_string_property(w, L"URI", hr, &str);
        VariantInit(&var);
        hr = IRegistrationInfo_get_SecurityDescriptor(info, &var);
        if (check_read(w, hr) && !is_variant_null(&var))
        {
            if (V_VT(&var) == VT_BSTR) write_text_value(w, L"SecurityDescriptor", V_BSTR(&var));
            else check_read(w, E_INVALIDARG);
        }
        VariantClear(&var);
    }
    close_element(w, L"RegistrationInfo");
}

static void write_repetition(struct xml_writer *w, ITrigger *trigger)
{
    IRepetitionPattern *repetition;
    VARIANT_BOOL stop;
    BSTR str = NULL;
    HRESULT hr;

    if (!check_read(w, ITrigger_get_Repetition(trigger, &repetition))) return;

    if (w->all)
    {
        if (check_read(w, IRepetitionPattern_get_Duration(repetition, &str)) &&
            check_read(w, IRepetitionPattern_get_StopAtDurationEnd(repetition, &stop)))
            write_hidden_value(w, stop, str);
        SysFreeString(str);
        str = NULL;
    }
    /* a repetition is there when it has an interval, whatever else is set */
    hr = IRepetitionPattern_get_Interval(repetition, &str);
    if (check_read(w, hr) && str && *str)
    {
        open_element(w, L"Repetition", NULL, NULL);
        write_string_property(w, L"Interval", hr, &str);
        hr = IRepetitionPattern_get_Duration(repetition, &str);
        write_string_property(w, L"Duration", hr, &str);
        hr = IRepetitionPattern_get_StopAtDurationEnd(repetition, &stop);
        write_bool_property(w, L"StopAtDurationEnd", hr, &stop);
        close_element(w, L"Repetition");
    }
    else if (SUCCEEDED(hr)) SysFreeString(str);
    IRepetitionPattern_Release(repetition);
}

static void write_time_trigger(struct xml_writer *w, ITrigger *trigger)
{
    ITimeTrigger *time;
    BSTR str = NULL;
    HRESULT hr;

    if (!check_read(w, ITrigger_QueryInterface(trigger, &IID_ITimeTrigger, (void **)&time))) return;
    hr = ITimeTrigger_get_RandomDelay(time, &str);
    write_string_property(w, L"RandomDelay", hr, &str);
    ITimeTrigger_Release(time);
}

static void write_daily_trigger(struct xml_writer *w, ITrigger *trigger)
{
    IDailyTrigger *daily;
    BSTR str = NULL;
    short days = 0;
    HRESULT hr;

    if (!check_read(w, ITrigger_QueryInterface(trigger, &IID_IDailyTrigger, (void **)&daily))) return;
    hr = IDailyTrigger_get_RandomDelay(daily, &str);
    write_string_property(w, L"RandomDelay", hr, &str);
    open_element(w, L"ScheduleByDay", NULL, NULL);
    hr = IDailyTrigger_get_DaysInterval(daily, &days);
    write_int_property(w, L"DaysInterval", hr, days);
    close_element(w, L"ScheduleByDay");
    IDailyTrigger_Release(daily);
}

static void write_registration_trigger(struct xml_writer *w, ITrigger *trigger)
{
    IRegistrationTrigger *registration;
    BSTR str = NULL;
    HRESULT hr;

    if (!check_read(w, ITrigger_QueryInterface(trigger, &IID_IRegistrationTrigger, (void **)&registration))) return;
    hr = IRegistrationTrigger_get_Delay(registration, &str);
    write_string_property(w, L"Delay", hr, &str);
    IRegistrationTrigger_Release(registration);
}

static void write_logon_trigger(struct xml_writer *w, ITrigger *trigger)
{
    ILogonTrigger *logon;
    BSTR str = NULL;
    HRESULT hr;

    if (!check_read(w, ITrigger_QueryInterface(trigger, &IID_ILogonTrigger, (void **)&logon))) return;
    hr = ILogonTrigger_get_UserId(logon, &str);
    write_string_property(w, L"UserId", hr, &str);
    hr = ILogonTrigger_get_Delay(logon, &str);
    write_string_property(w, L"Delay", hr, &str);
    ILogonTrigger_Release(logon);
}

static void write_trigger(struct xml_writer *w, ITrigger *trigger)
{
    static const struct
    {
        TASK_TRIGGER_TYPE2 type;
        const WCHAR *name;
        void (*write)(struct xml_writer *w, ITrigger *trigger);
    } kinds[] =
    {
        { TASK_TRIGGER_TIME, L"TimeTrigger", write_time_trigger },
        { TASK_TRIGGER_DAILY, L"CalendarTrigger", write_daily_trigger },
        { TASK_TRIGGER_REGISTRATION, L"RegistrationTrigger", write_registration_trigger },
        { TASK_TRIGGER_LOGON, L"LogonTrigger", write_logon_trigger },
    };
    TASK_TRIGGER_TYPE2 type;
    VARIANT_BOOL enabled;
    BSTR str = NULL;
    HRESULT hr;
    int i;

    if (!check_read(w, ITrigger_get_Type(trigger, &type))) return;
    for (i = 0; i < ARRAY_SIZE(kinds); i++) if (kinds[i].type == type) break;
    if (i == ARRAY_SIZE(kinds))
    {
        FIXME("trigger type %d is not supported\n", type);
        check_read(w, E_NOTIMPL);
        return;
    }

    if (!check_read(w, ITrigger_get_Id(trigger, &str))) return;
    open_element(w, kinds[i].name, L"id", str);
    SysFreeString(str);
    str = NULL;
    write_repetition(w, trigger);
    hr = ITrigger_get_StartBoundary(trigger, &str);
    write_string_property(w, L"StartBoundary", hr, &str);
    hr = ITrigger_get_EndBoundary(trigger, &str);
    write_string_property(w, L"EndBoundary", hr, &str);
    hr = ITrigger_get_ExecutionTimeLimit(trigger, &str);
    write_string_property(w, L"ExecutionTimeLimit", hr, &str);
    hr = ITrigger_get_Enabled(trigger, &enabled);
    write_bool_property(w, L"Enabled", hr, &enabled);
    kinds[i].write(w, trigger);
    close_element(w, kinds[i].name);
}

static void write_triggers(struct xml_writer *w, ITriggerCollection *triggers)
{
    /* our own collection by its list: one that is incomplete does not answer a program */
    struct object_list *list = triggers ? TriggerCollection_get_list(triggers) : NULL;
    LONG i, count = 0;
    ITrigger *trigger;

    open_element(w, L"Triggers", NULL, NULL);
    if (list) for (i = 0; i < list->count; i++) write_trigger(w, (ITrigger *)list->items[i]);
    else if (triggers) check_read(w, ITriggerCollection_get_Count(triggers, &count));
    for (i = 1; i <= count && SUCCEEDED(w->hr); i++)
    {
        if (!check_read(w, ITriggerCollection_get_Item(triggers, i, &trigger))) break;
        write_trigger(w, trigger);
        ITrigger_Release(trigger);
    }
    close_element(w, L"Triggers");
}

/* the names of TASK_LOGON_TYPE; the others have none */
static const WCHAR * const logon_types[] =
{
    NULL,                           /* TASK_LOGON_NONE */
    L"Password",
    L"S4U",
    L"InteractiveToken",
    NULL,                           /* TASK_LOGON_GROUP */
    NULL,                           /* TASK_LOGON_SERVICE_ACCOUNT */
    L"InteractiveTokenOrPassword",
};

static const WCHAR * const run_levels[] =
{
    L"LeastPrivilege",              /* TASK_RUNLEVEL_LUA */
    L"HighestAvailable",            /* TASK_RUNLEVEL_HIGHEST */
};

static const WCHAR * const instances_policies[] =
{
    L"Parallel",                    /* TASK_INSTANCES_PARALLEL */
    L"Queue",                       /* TASK_INSTANCES_QUEUE */
    L"IgnoreNew",                   /* TASK_INSTANCES_IGNORE_NEW */
    L"StopExisting",                /* TASK_INSTANCES_STOP_EXISTING */
};

/* Written when anything differs from a new definition; the logon type only belongs to a user. */
static void write_principal(struct xml_writer *w, IPrincipal *principal)
{
    BSTR id = NULL, name = NULL, user = NULL, group = NULL;
    TASK_LOGON_TYPE logon = TASK_LOGON_NONE;
    TASK_RUNLEVEL_TYPE level = TASK_RUNLEVEL_LUA;
    const struct service_account *account;

    if (!principal)
    {
        write_hidden_value(w, TASK_LOGON_INTERACTIVE_TOKEN, NULL);     /* what a new one has */
        return;
    }

    if (check_read(w, IPrincipal_get_LogonType(principal, &logon))) write_hidden_value(w, logon, NULL);

    if (check_read(w, IPrincipal_get_Id(principal, &id)) &&
        check_read(w, IPrincipal_get_DisplayName(principal, &name)) &&
        check_read(w, IPrincipal_get_UserId(principal, &user)) &&
        check_read(w, IPrincipal_get_GroupId(principal, &group)) &&
        check_read(w, IPrincipal_get_LogonType(principal, &logon)) &&
        check_read(w, IPrincipal_get_RunLevel(principal, &level)) &&
        ((id && *id) || (name && *name) || (user && *user) || (group && *group) || level != TASK_RUNLEVEL_LUA))
    {
        open_element(w, L"Principals", NULL, NULL);
        open_element(w, L"Principal", L"id", id);
        if (group && *group)
        {
            /* a task runs as a user or for a group */
            if (user && *user) check_read(w, E_INVALIDARG);
            write_text_value(w, L"GroupId", group);
        }
        if (user && *user) write_text_value(w, L"UserId", (account = find_service_account(user)) ? account->sid : user);
        if (user && *user && logon != TASK_LOGON_SERVICE_ACCOUNT)
        {
            if ((unsigned int)logon < ARRAY_SIZE(logon_types) && logon_types[logon])
                write_text_value(w, L"LogonType", logon_types[logon]);
            else
                check_read(w, E_INVALIDARG);
        }
        if (name && *name) write_text_value(w, L"DisplayName", name);
        if ((unsigned int)level < ARRAY_SIZE(run_levels)) write_text_value(w, L"RunLevel", run_levels[level]);
        else check_read(w, E_INVALIDARG);
        close_element(w, L"Principal");
        close_element(w, L"Principals");
    }
    SysFreeString(id);
    SysFreeString(name);
    SysFreeString(user);
    SysFreeString(group);
}

static void write_idle_settings(struct xml_writer *w, ITaskSettings *settings)
{
    IIdleSettings *idle;
    VARIANT_BOOL value;
    BSTR str = NULL;
    HRESULT hr;

    if (!check_read(w, ITaskSettings_get_IdleSettings(settings, &idle))) return;
    open_element(w, L"IdleSettings", NULL, NULL);
    hr = IIdleSettings_get_IdleDuration(idle, &str);
    write_string_property(w, L"Duration", hr, &str);
    hr = IIdleSettings_get_WaitTimeout(idle, &str);
    write_string_property(w, L"WaitTimeout", hr, &str);
    hr = IIdleSettings_get_StopOnIdleEnd(idle, &value);
    write_bool_property(w, L"StopOnIdleEnd", hr, &value);
    hr = IIdleSettings_get_RestartOnIdle(idle, &value);
    write_bool_property(w, L"RestartOnIdle", hr, &value);
    close_element(w, L"IdleSettings");
    IIdleSettings_Release(idle);
}

static void write_settings(struct xml_writer *w, ITaskSettings *settings, TASK_COMPATIBILITY level)
{
    TASK_INSTANCES_POLICY policy;
    INT count = 0, priority = 0;
    VARIANT_BOOL value;
    BSTR str = NULL;
    HRESULT hr;

    open_element(w, L"Settings", NULL, NULL);
    if (check_read(w, ITaskSettings_get_MultipleInstances(settings, &policy)))
    {
        if ((unsigned int)policy < ARRAY_SIZE(instances_policies))
            write_text_value(w, L"MultipleInstancesPolicy", instances_policies[policy]);
        else
            check_read(w, E_INVALIDARG);
    }
    hr = ITaskSettings_get_DisallowStartIfOnBatteries(settings, &value);
    write_bool_property(w, L"DisallowStartIfOnBatteries", hr, &value);
    hr = ITaskSettings_get_StopIfGoingOnBatteries(settings, &value);
    write_bool_property(w, L"StopIfGoingOnBatteries", hr, &value);
    hr = ITaskSettings_get_AllowHardTerminate(settings, &value);
    write_bool_property(w, L"AllowHardTerminate", hr, &value);
    hr = ITaskSettings_get_StartWhenAvailable(settings, &value);
    write_bool_property(w, L"StartWhenAvailable", hr, &value);
    hr = ITaskSettings_get_RunOnlyIfNetworkAvailable(settings, &value);
    write_bool_property(w, L"RunOnlyIfNetworkAvailable", hr, &value);
    write_idle_settings(w, settings);
    hr = ITaskSettings_get_AllowDemandStart(settings, &value);
    write_bool_property(w, L"AllowStartOnDemand", hr, &value);
    hr = ITaskSettings_get_Enabled(settings, &value);
    write_bool_property(w, L"Enabled", hr, &value);
    hr = ITaskSettings_get_Hidden(settings, &value);
    write_bool_property(w, L"Hidden", hr, &value);
    hr = ITaskSettings_get_RunOnlyIfIdle(settings, &value);
    write_bool_property(w, L"RunOnlyIfIdle", hr, &value);
    if (level >= TASK_COMPATIBILITY_V2_1)
    {
        /* ITaskSettings2, which we do not have: a text with another value is marked incomplete */
        write_text_value(w, L"DisallowStartOnRemoteAppSession", L"false");
        write_text_value(w, L"UseUnifiedSchedulingEngine", L"false");
    }
    hr = ITaskSettings_get_WakeToRun(settings, &value);
    write_bool_property(w, L"WakeToRun", hr, &value);
    hr = ITaskSettings_get_ExecutionTimeLimit(settings, &str);
    write_string_property(w, L"ExecutionTimeLimit", hr, &str);
    hr = ITaskSettings_get_DeleteExpiredTaskAfter(settings, &str);
    write_string_property(w, L"DeleteExpiredTaskAfter", hr, &str);
    hr = ITaskSettings_get_Priority(settings, &priority);
    write_int_property(w, L"Priority", hr, priority);
    if (check_read(w, ITaskSettings_get_RestartCount(settings, &count))) write_hidden_value(w, count, NULL);
    hr = ITaskSettings_get_RestartInterval(settings, &str);
    if (check_read(w, hr) && str && *str)
    {
        open_element(w, L"RestartOnFailure", NULL, NULL);
        write_string_property(w, L"Interval", hr, &str);
        hr = ITaskSettings_get_RestartCount(settings, &count);
        if (FAILED(hr) || count) write_int_property(w, L"Count", hr, count);
        close_element(w, L"RestartOnFailure");
    }
    else if (SUCCEEDED(hr)) SysFreeString(str);
    close_element(w, L"Settings");
}

static void write_data(struct xml_writer *w, const WCHAR *data)
{
    if (!data || !*data) return;
    write_indent(w);
    write_string(w, L"<Data><![CDATA[");
    write_escaped(w, data, TEXT_CDATA);
    write_string(w, L"]]></Data>\r\n");
}

static void write_action(struct xml_writer *w, IAction *action)
{
    TASK_ACTION_TYPE type;
    IExecAction *exec;
    BSTR str = NULL;
    HRESULT hr;

    if (!check_read(w, IAction_get_Type(action, &type))) return;
    if (type != TASK_ACTION_EXEC)
    {
        FIXME("action type %d is not supported\n", type);
        check_read(w, E_NOTIMPL);
        return;
    }
    if (!check_read(w, IAction_QueryInterface(action, &IID_IExecAction, (void **)&exec))) return;
    if (check_read(w, IExecAction_get_Id(exec, &str)))
    {
        open_element(w, L"Exec", L"id", str);
        SysFreeString(str);
        str = NULL;
        hr = IExecAction_get_Path(exec, &str);
        write_string_property(w, L"Command", hr, &str);
        hr = IExecAction_get_Arguments(exec, &str);
        write_string_property(w, L"Arguments", hr, &str);
        hr = IExecAction_get_WorkingDirectory(exec, &str);
        write_string_property(w, L"WorkingDirectory", hr, &str);
        close_element(w, L"Exec");
    }
    IExecAction_Release(exec);
}

static void write_actions(struct xml_writer *w, IActionCollection *actions)
{
    struct object_list *list = actions ? Actions_get_list(actions) : NULL;
    LONG i, count = 0;
    BSTR context = NULL;
    IAction *action;

    if (actions)
    {
        if (!list) check_read(w, IActionCollection_get_Count(actions, &count));
        if (!check_read(w, IActionCollection_get_Context(actions, &context))) context = NULL;
    }
    open_element(w, L"Actions", L"Context", context);
    SysFreeString(context);
    if (list) for (i = 0; i < list->count; i++) write_action(w, (IAction *)list->items[i]);
    for (i = 1; i <= count && SUCCEEDED(w->hr); i++)
    {
        if (!check_read(w, IActionCollection_get_Item(actions, i, &action))) break;
        write_action(w, action);
        IAction_Release(action);
    }
    close_element(w, L"Actions");
}

/* The version is 1.N, with the same N as TASK_COMPATIBILITY. */
#define MAX_COMPATIBILITY 6

/* The definition's own text, without what its reader could not keep. ALL: a text for comparing. */
static HRESULT make_xml(TaskDefinition *taskdef, BOOL all, WCHAR **xml)
{
    struct xml_writer w = { .all = all };
    TASK_COMPATIBILITY level = TASK_COMPATIBILITY_V2;
    ITaskSettings *settings;
    WCHAR version[16];

    *xml = NULL;
    if (!check_read(&w, ITaskDefinition_get_Settings(&taskdef->ITaskDefinition_iface, &settings))) return w.hr;
    if (check_read(&w, ITaskSettings_get_Compatibility(settings, &level)) && (unsigned int)level > MAX_COMPATIBILITY)
        check_read(&w, E_INVALIDARG);

    swprintf(version, ARRAY_SIZE(version), L"1.%u", level);
    write_string(&w, L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n<Task version=\"");
    write_string(&w, version);
    write_string(&w, L"\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n");
    w.indent = 1;
    write_registration_info(&w, taskdef->reginfo);
    write_triggers(&w, taskdef->triggers);
    write_principal(&w, taskdef->principal);
    write_settings(&w, settings, level);
    write_data(&w, taskdef->data);
    write_actions(&w, taskdef->actions);
    write_string(&w, L"</Task>");
    ITaskSettings_Release(settings);

    if (FAILED(w.hr))
    {
        free(w.text);
        return w.hr;
    }
    *xml = w.text;
    return S_OK;
}

/* A definition read from a text knows that text and what it made of it then. As long as it makes the same and no
 * collection was cleared or object replaced, nothing was changed, and the given text says everything. */
static HRESULT is_unchanged(TaskDefinition *taskdef, BOOL *unchanged, BOOL *incomplete)
{
    struct object_list *triggers = taskdef->triggers ? TriggerCollection_get_list(taskdef->triggers) : NULL;
    struct object_list *actions = taskdef->actions ? Actions_get_list(taskdef->actions) : NULL;
    WCHAR *xml;
    HRESULT hr;

    /* (a collection may come from another definition) */
    *incomplete = taskdef->incomplete || (triggers && triggers->incomplete) || (actions && actions->incomplete);
    *unchanged = FALSE;
    if (!taskdef->given_xml || taskdef->changed) return S_OK;
    if ((triggers && triggers->changed) || (actions && actions->changed)) return S_OK;
    if (FAILED(hr = make_xml(taskdef, TRUE, &xml))) return hr;
    *unchanged = !wcscmp(taskdef->made_xml, xml);
    free(xml);
    return S_OK;
}

static HRESULT get_xml(TaskDefinition *taskdef, BOOL prefer_given, BSTR *ret)
{
    BOOL unchanged, incomplete;
    WCHAR *xml;
    HRESULT hr;

    *ret = NULL;
    if (FAILED(hr = is_unchanged(taskdef, &unchanged, &incomplete))) return hr;
    if (unchanged && (prefer_given || incomplete))
        return (*ret = SysAllocString(taskdef->given_xml)) ? S_OK : E_OUTOFMEMORY;
    if (incomplete)
    {
        FIXME("the definition was changed and has parts that are not supported\n");
        return E_NOTIMPL;
    }
    if (FAILED(hr = make_xml(taskdef, FALSE, &xml))) return hr;
    if (!(*ret = SysAllocString(xml))) hr = E_OUTOFMEMORY;
    free(xml);
    return hr;
}

static HRESULT WINAPI TaskDefinition_get_XmlText(ITaskDefinition *iface, BSTR *xml)
{
    TRACE("%p,%p\n", iface, xml);

    if (!xml) return E_POINTER;
    return get_xml(impl_from_ITaskDefinition(iface), FALSE, xml);
}

/* The reader. What it does not keep goes through skip_element() or unknown_attribute(), which mark the definition as
 * incomplete. Nothing else may pass over a part of the text. */
struct xml_input
{
    IXmlReader *reader;
    BOOL incomplete;
    BOOL stored;        /* a task of the store: may lack what a new one must have */
};

static const WCHAR task_namespace[] = L"http://schemas.microsoft.com/windows/2004/02/mit/task";

/* An attribute that its element does not have: an error as on Windows, but a task of the store stays readable. */
static HRESULT unknown_attribute(struct xml_input *in, const WCHAR *name)
{
    if (!in->stored)
    {
        WARN("unexpected attribute %s\n", debugstr_w(name));
        return SCHED_E_UNEXPECTEDNODE;
    }
    FIXME("attribute %s is not supported\n", debugstr_w(name));
    in->incomplete = TRUE;
    return S_OK;
}

/* Every element comes through here (next_element), so none can have an attribute that is passed over. The ones
 * that are allowed are read by read_attribute(). */
static HRESULT check_attributes(struct xml_input *in)
{
    static const WCHAR * const with_id[] =
    {
        L"Principal", L"Exec", L"ComHandler", L"SendEmail", L"ShowMessage", L"TimeTrigger", L"CalendarTrigger",
        L"RegistrationTrigger", L"LogonTrigger", L"BootTrigger", L"IdleTrigger", L"EventTrigger",
        L"SessionStateChangeTrigger", L"WnfStateChangeTrigger",
    };
    const WCHAR *name, *prefix, *value, *allowed = L"";
    HRESULT hr, next;
    unsigned int i;

    if (FAILED(hr = IXmlReader_GetLocalName(in->reader, &name, NULL))) return hr;
    if (!wcscmp(name, L"Actions")) allowed = L"Context";
    for (i = 0; i < ARRAY_SIZE(with_id); i++) if (!wcscmp(name, with_id[i])) allowed = L"id";

    for (next = IXmlReader_MoveToFirstAttribute(in->reader); next == S_OK; next = IXmlReader_MoveToNextAttribute(in->reader))
    {
        if (FAILED(hr = IXmlReader_GetLocalName(in->reader, &name, NULL))) break;
        if (FAILED(hr = IXmlReader_GetPrefix(in->reader, &prefix, NULL))) break;
        if (!wcscmp(prefix, L"xmlns")) continue;    /* (what uses it is refused) */
        if (!*prefix && !wcscmp(name, allowed)) continue;
        if (!*prefix && !wcscmp(name, L"xmlns"))
        {
            if (FAILED(hr = IXmlReader_GetValue(in->reader, &value, NULL))) break;
            if (!wcscmp(value, task_namespace)) continue;
            hr = SCHED_E_NAMESPACE;
            break;
        }
        if (!wcscmp(name, allowed) && !in->stored) hr = SCHED_E_NAMESPACE;
        else hr = unknown_attribute(in, name);
        if (FAILED(hr)) break;
    }
    IXmlReader_MoveToElement(in->reader);
    return FAILED(hr) ? hr : S_OK;
}

/* the next element inside the current one: S_OK, or S_FALSE at its end */
static HRESULT next_element(struct xml_input *in, const WCHAR **name)
{
    XmlNodeType type;
    HRESULT hr;

    while (IXmlReader_Read(in->reader, &type) == S_OK)
    {
        switch (type)
        {
        case XmlNodeType_Element:
            if (FAILED(hr = check_attributes(in))) return hr;
            return IXmlReader_GetLocalName(in->reader, name, NULL);
        case XmlNodeType_EndElement:
            return S_FALSE;
        case XmlNodeType_Whitespace:
        case XmlNodeType_Comment:
        case XmlNodeType_ProcessingInstruction:
            break;
        default:
            WARN("unexpected node type %d\n", type);
            return SCHED_E_UNEXPECTEDNODE;
        }
    }
    WARN("the text ends inside an element\n");
    return SCHED_E_MALFORMEDXML;
}

/* the current element with everything in it, not kept */
static HRESULT skip_element(struct xml_input *in, const WCHAR *name)
{
    XmlNodeType type;
    int depth = 1;

    FIXME("%s is not supported\n", debugstr_w(name));
    in->incomplete = TRUE;
    if (IXmlReader_IsEmptyElement(in->reader)) return S_OK;
    while (IXmlReader_Read(in->reader, &type) == S_OK)
    {
        if (type == XmlNodeType_Element && !IXmlReader_IsEmptyElement(in->reader)) depth++;
        else if (type == XmlNodeType_EndElement && !--depth) return S_OK;
    }
    return SCHED_E_MALFORMEDXML;
}

/* The one attribute that an element may have (check_attributes() saw them all); NULL when it is not there. The
 * reader is back at the element. */
static HRESULT read_attribute(struct xml_input *in, const WCHAR *wanted, BSTR *ret)
{
    const WCHAR *name, *value;
    HRESULT hr = S_OK, next;

    *ret = NULL;
    for (next = IXmlReader_MoveToFirstAttribute(in->reader); next == S_OK; next = IXmlReader_MoveToNextAttribute(in->reader))
    {
        if (FAILED(hr = IXmlReader_GetLocalName(in->reader, &name, NULL))) break;
        if (wcscmp(name, wanted)) continue;
        if (FAILED(hr = IXmlReader_GetValue(in->reader, &value, NULL))) break;
        SysFreeString(*ret);
        if (!(*ret = SysAllocString(value)))
        {
            hr = E_OUTOFMEMORY;
            break;
        }
    }
    IXmlReader_MoveToElement(in->reader);
    if (FAILED(hr))
    {
        SysFreeString(*ret);
        *ret = NULL;
        return hr;
    }
    return S_OK;
}

/* the current element's text without the space around it, as on Windows (Description, Arguments and all others) */
static HRESULT read_text(struct xml_input *in, BSTR *ret)
{
    WCHAR *text = NULL, *start, *new_text;
    XmlNodeType type;
    const WCHAR *value;
    UINT value_len;
    size_t len = 0;
    HRESULT hr = S_OK;
    BOOL done;

    *ret = NULL;
    done = IXmlReader_IsEmptyElement(in->reader);
    while (!done && SUCCEEDED(hr))
    {
        if (IXmlReader_Read(in->reader, &type) != S_OK)
        {
            hr = SCHED_E_MALFORMEDXML;
            break;
        }
        switch (type)
        {
        case XmlNodeType_EndElement:
            done = TRUE;
            break;
        case XmlNodeType_Text:
        case XmlNodeType_CDATA:
        case XmlNodeType_Whitespace:
            if (FAILED(hr = IXmlReader_GetValue(in->reader, &value, &value_len))) break;
            if (!(new_text = realloc(text, (len + value_len + 1) * sizeof(WCHAR))))
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            text = new_text;
            memcpy(text + len, value, value_len * sizeof(WCHAR));
            len += value_len;
            text[len] = 0;
            break;
        case XmlNodeType_Comment:
        case XmlNodeType_ProcessingInstruction:
            break;
        default:
            WARN("unexpected node type %d\n", type);
            hr = SCHED_E_UNEXPECTEDNODE;
            break;
        }
    }
    if (SUCCEEDED(hr))
    {
        start = text;
        if (text)
        {
            while (iswspace(*start)) start++, len--;
            while (len && iswspace(start[len - 1])) len--;
        }
        if (!(*ret = SysAllocStringLen(start, len))) hr = E_OUTOFMEMORY;
        TRACE("%s\n", debugstr_w(*ret));
    }
    free(text);
    return hr;
}

static HRESULT read_bool(struct xml_input *in, VARIANT_BOOL *value)
{
    HRESULT hr;
    BSTR text;

    if (FAILED(hr = read_text(in, &text))) return hr;
    if (!wcscmp(text, L"true") || !wcscmp(text, L"1")) *value = VARIANT_TRUE;
    else if (!wcscmp(text, L"false") || !wcscmp(text, L"0")) *value = VARIANT_FALSE;
    else
    {
        WARN("unexpected bool value %s\n", debugstr_w(text));
        hr = SCHED_E_INVALIDVALUE;
    }
    SysFreeString(text);
    return hr;
}

static HRESULT read_int(struct xml_input *in, int *value)
{
    WCHAR *end;
    HRESULT hr;
    BSTR text;

    if (FAILED(hr = read_text(in, &text))) return hr;
    *value = wcstol(text, &end, 10);
    if (end == text || *end)
    {
        WARN("unexpected number %s\n", debugstr_w(text));
        hr = SCHED_E_INVALIDVALUE;
    }
    SysFreeString(text);
    return hr;
}

/* one of the names in LIST */
static HRESULT read_name(struct xml_input *in, const WCHAR * const *list, unsigned int count, int *index)
{
    unsigned int i;
    HRESULT hr;
    BSTR text;

    if (FAILED(hr = read_text(in, &text))) return hr;
    for (i = 0; i < count; i++) if (list[i] && !wcscmp(text, list[i])) break;
    if (i == count)
    {
        WARN("unexpected value %s\n", debugstr_w(text));
        hr = SCHED_E_INVALIDVALUE;
    }
    *index = i;
    SysFreeString(text);
    return hr;
}

/* give an object the current element's text or value; IN, HR, TEXT and VALUE are the caller's */
#define PUT_TEXT(put, obj) \
    do { if (SUCCEEDED(hr = read_text(in, &text))) { hr = put(obj, text); SysFreeString(text); } } while (0)
#define PUT_BOOL(put, obj) \
    do { if (SUCCEEDED(hr = read_bool(in, &value))) hr = put(obj, value); } while (0)

struct trigger_values
{
    BSTR id, start, end, limit, delay, user, interval, duration;
    VARIANT_BOOL enabled, stop;
    int days;
    BOOL by_day;        /* a calendar trigger's kind: daily, or one that is not supported */
    BOOL by_other;
};

static void free_trigger_values(struct trigger_values *v)
{
    SysFreeString(v->id);
    SysFreeString(v->start);
    SysFreeString(v->end);
    SysFreeString(v->limit);
    SysFreeString(v->delay);
    SysFreeString(v->user);
    SysFreeString(v->interval);
    SysFreeString(v->duration);
}

/* a value given twice: the last one counts */
static HRESULT read_value(struct xml_input *in, BSTR *value)
{
    SysFreeString(*value);
    return read_text(in, value);
}

static HRESULT read_repetition(struct xml_input *in, struct trigger_values *v)
{
    const WCHAR *name;
    HRESULT hr = S_FALSE;
    BOOL empty = IXmlReader_IsEmptyElement(in->reader);

    while (!empty && (hr = next_element(in, &name)) == S_OK)
    {
        if (!wcscmp(name, L"Interval")) hr = read_value(in, &v->interval);
        else if (!wcscmp(name, L"Duration")) hr = read_value(in, &v->duration);
        else if (!wcscmp(name, L"StopAtDurationEnd")) hr = read_bool(in, &v->stop);
        else hr = SCHED_E_UNEXPECTEDNODE;
        if (FAILED(hr)) return hr;
    }
    if (FAILED(hr)) return hr;
    if (v->interval && *v->interval) return S_OK;
    /* the writer leaves out a repetition without an interval */
    in->incomplete = TRUE;
    if (in->stored) return S_OK;
    return v->interval ? SCHED_E_INVALIDVALUE : SCHED_E_MISSINGNODE;
}

static HRESULT read_schedule_by_day(struct xml_input *in, struct trigger_values *v)
{
    const WCHAR *name;
    HRESULT hr;

    v->by_day = TRUE;
    if (IXmlReader_IsEmptyElement(in->reader)) return S_OK;
    while ((hr = next_element(in, &name)) == S_OK)
    {
        if (!wcscmp(name, L"DaysInterval")) hr = read_int(in, &v->days);
        else hr = SCHED_E_UNEXPECTEDNODE;
        if (FAILED(hr)) return hr;
        if (v->days < 1 || v->days > SHRT_MAX) return SCHED_E_INVALIDVALUE;
    }
    return hr;
}

static HRESULT read_trigger_values(struct xml_input *in, TASK_TRIGGER_TYPE2 type, struct trigger_values *v)
{
    const WCHAR *delay = type == TASK_TRIGGER_TIME || type == TASK_TRIGGER_DAILY ? L"RandomDelay" : L"Delay";
    const WCHAR *name;
    HRESULT hr;

    if (FAILED(hr = read_attribute(in, L"id", &v->id))) return hr;
    if (IXmlReader_IsEmptyElement(in->reader)) return S_OK;
    while ((hr = next_element(in, &name)) == S_OK)
    {
        if (!wcscmp(name, L"Repetition")) hr = read_repetition(in, v);
        else if (!wcscmp(name, L"StartBoundary")) hr = read_value(in, &v->start);
        else if (!wcscmp(name, L"EndBoundary")) hr = read_value(in, &v->end);
        else if (!wcscmp(name, L"ExecutionTimeLimit")) hr = read_value(in, &v->limit);
        else if (!wcscmp(name, L"Enabled")) hr = read_bool(in, &v->enabled);
        else if (!wcscmp(name, delay)) hr = read_value(in, &v->delay);
        else if (type == TASK_TRIGGER_LOGON && !wcscmp(name, L"UserId")) hr = read_value(in, &v->user);
        else if (type == TASK_TRIGGER_DAILY && !wcscmp(name, L"ScheduleByDay")) hr = read_schedule_by_day(in, v);
        else if (type == TASK_TRIGGER_DAILY && (!wcscmp(name, L"ScheduleByWeek") || !wcscmp(name, L"ScheduleByMonth") ||
                                                !wcscmp(name, L"ScheduleByMonthDayOfWeek")))
        {
            v->by_other = TRUE;
            hr = skip_element(in, name);
        }
        else
        {
            WARN("unexpected element %s\n", debugstr_w(name));
            hr = SCHED_E_UNEXPECTEDNODE;
        }
        if (FAILED(hr)) return hr;
    }
    return hr;
}

/* (the trigger is one of ours, made by Create() a moment ago) */
static HRESULT set_trigger_values(ITrigger *trigger, TASK_TRIGGER_TYPE2 type, const struct trigger_values *v)
{
    IRepetitionPattern *repetition;
    HRESULT hr;

    if (FAILED(hr = ITrigger_put_Id(trigger, v->id)) ||
        FAILED(hr = ITrigger_put_StartBoundary(trigger, v->start)) ||
        FAILED(hr = ITrigger_put_EndBoundary(trigger, v->end)) ||
        FAILED(hr = ITrigger_put_ExecutionTimeLimit(trigger, v->limit)) ||
        FAILED(hr = ITrigger_put_Enabled(trigger, v->enabled)) ||
        FAILED(hr = ITrigger_get_Repetition(trigger, &repetition))) return hr;
    if (SUCCEEDED(hr = IRepetitionPattern_put_Interval(repetition, v->interval)) &&
        SUCCEEDED(hr = IRepetitionPattern_put_Duration(repetition, v->duration)))
        hr = IRepetitionPattern_put_StopAtDurationEnd(repetition, v->stop);
    IRepetitionPattern_Release(repetition);
    if (FAILED(hr)) return hr;

    switch (type)
    {
    case TASK_TRIGGER_TIME:
        return ITimeTrigger_put_RandomDelay((ITimeTrigger *)trigger, v->delay);
    case TASK_TRIGGER_DAILY:
        if (FAILED(hr = IDailyTrigger_put_DaysInterval((IDailyTrigger *)trigger, v->days))) return hr;
        return IDailyTrigger_put_RandomDelay((IDailyTrigger *)trigger, v->delay);
    case TASK_TRIGGER_REGISTRATION:
        return IRegistrationTrigger_put_Delay((IRegistrationTrigger *)trigger, v->delay);
    case TASK_TRIGGER_LOGON:
        if (FAILED(hr = ILogonTrigger_put_UserId((ILogonTrigger *)trigger, v->user))) return hr;
        return ILogonTrigger_put_Delay((ILogonTrigger *)trigger, v->delay);
    default:
        return E_NOTIMPL;
    }
}

static HRESULT read_trigger(struct xml_input *in, TASK_TRIGGER_TYPE2 type, ITriggerCollection *triggers)
{
    struct trigger_values v = { .enabled = VARIANT_TRUE, .stop = VARIANT_FALSE, .days = 1 };
    ITrigger *trigger;
    HRESULT hr;

    hr = read_trigger_values(in, type, &v);
    if (SUCCEEDED(hr) && !in->stored)
    {
        if ((type == TASK_TRIGGER_TIME || type == TASK_TRIGGER_DAILY) && !v.start) hr = SCHED_E_MISSINGNODE;
        if (type == TASK_TRIGGER_DAILY && !v.by_day && !v.by_other) hr = SCHED_E_MISSINGNODE;
    }
    /* (one that is not supported stays in the given text only: skip_element() marked it) */
    if (SUCCEEDED(hr) && !v.by_other && SUCCEEDED(hr = ITriggerCollection_Create(triggers, type, &trigger)))
    {
        hr = set_trigger_values(trigger, type, &v);
        ITrigger_Release(trigger);
    }
    if (SUCCEEDED(hr) && v.by_other) TriggerCollection_get_list(triggers)->incomplete = TRUE;
    free_trigger_values(&v);
    return FAILED(hr) ? hr : S_OK;
}

static BOOL is_one_of(const WCHAR *name, const WCHAR * const *list, unsigned int count)
{
    unsigned int i;

    for (i = 0; i < count; i++) if (!wcscmp(name, list[i])) return TRUE;
    return FALSE;
}

static HRESULT read_triggers(struct xml_input *in, ITaskDefinition *taskdef)
{
    static const WCHAR * const unsupported[] =
    {
        L"BootTrigger", L"IdleTrigger", L"EventTrigger", L"SessionStateChangeTrigger", L"WnfStateChangeTrigger",
    };
    ITriggerCollection *triggers;
    const WCHAR *name;
    HRESULT hr;

    if (IXmlReader_IsEmptyElement(in->reader)) return S_OK;
    if (FAILED(hr = ITaskDefinition_get_Triggers(taskdef, &triggers))) return hr;
    while ((hr = next_element(in, &name)) == S_OK)
    {
        if (!wcscmp(name, L"TimeTrigger")) hr = read_trigger(in, TASK_TRIGGER_TIME, triggers);
        else if (!wcscmp(name, L"CalendarTrigger")) hr = read_trigger(in, TASK_TRIGGER_DAILY, triggers);
        else if (!wcscmp(name, L"RegistrationTrigger")) hr = read_trigger(in, TASK_TRIGGER_REGISTRATION, triggers);
        else if (!wcscmp(name, L"LogonTrigger")) hr = read_trigger(in, TASK_TRIGGER_LOGON, triggers);
        else if (is_one_of(name, unsupported, ARRAY_SIZE(unsupported)))
        {
            TriggerCollection_get_list(triggers)->incomplete = TRUE;
            hr = skip_element(in, name);
        }
        else hr = SCHED_E_UNEXPECTEDNODE;
        if (FAILED(hr)) break;
    }
    ITriggerCollection_Release(triggers);
    return FAILED(hr) ? hr : S_OK;
}

/* A service account has a logon type of its own, whatever the text says. */
static HRESULT set_account_logon_type(Principal *principal)
{
    if (principal->group_id)
    {
        /* a task runs as a user or for a group */
        if (principal->user_id) return SCHED_E_UNEXPECTEDNODE;
        principal->logon_type = TASK_LOGON_GROUP;
    }
    else if (find_service_account(principal->user_id)) principal->logon_type = TASK_LOGON_SERVICE_ACCOUNT;
    return S_OK;
}

static HRESULT read_principal(struct xml_input *in, ITaskDefinition *taskdef)
{
    IPrincipal *principal;
    const WCHAR *name;
    HRESULT hr;
    int index;
    BSTR text;

    /* (it is ours: put_xml() removed what was there) */
    if (FAILED(hr = ITaskDefinition_get_Principal(taskdef, &principal))) return hr;
    if (SUCCEEDED(hr = read_attribute(in, L"id", &text)) && text)
    {
        hr = IPrincipal_put_Id(principal, text);
        SysFreeString(text);
    }
    if (SUCCEEDED(hr) && !IXmlReader_IsEmptyElement(in->reader))
    {
        while ((hr = next_element(in, &name)) == S_OK)
        {
            if (!wcscmp(name, L"UserId")) PUT_TEXT(IPrincipal_put_UserId, principal);
            else if (!wcscmp(name, L"GroupId")) PUT_TEXT(IPrincipal_put_GroupId, principal);
            else if (!wcscmp(name, L"DisplayName")) PUT_TEXT(IPrincipal_put_DisplayName, principal);
            else if (!wcscmp(name, L"LogonType"))
            {
                if (SUCCEEDED(hr = read_name(in, logon_types, ARRAY_SIZE(logon_types), &index)))
                    hr = IPrincipal_put_LogonType(principal, index);
            }
            else if (!wcscmp(name, L"RunLevel"))
            {
                if (SUCCEEDED(hr = read_name(in, run_levels, ARRAY_SIZE(run_levels), &index)))
                    hr = IPrincipal_put_RunLevel(principal, index);
            }
            else hr = skip_element(in, name);
            if (FAILED(hr)) break;
        }
    }
    if (SUCCEEDED(hr)) hr = set_account_logon_type(impl_from_IPrincipal(principal));
    IPrincipal_Release(principal);
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT read_principals(struct xml_input *in, ITaskDefinition *taskdef)
{
    BOOL have_one = FALSE;
    const WCHAR *name;
    HRESULT hr;

    if (IXmlReader_IsEmptyElement(in->reader)) return S_OK;
    while ((hr = next_element(in, &name)) == S_OK)
    {
        if (!wcscmp(name, L"Principal") && !have_one) hr = read_principal(in, taskdef);
        else hr = skip_element(in, name);
        have_one = TRUE;
        if (FAILED(hr)) return hr;
    }
    return hr;
}

static HRESULT read_idle_settings(struct xml_input *in, ITaskSettings *taskset)
{
    IIdleSettings *idle;
    VARIANT_BOOL value;
    const WCHAR *name;
    HRESULT hr;
    BSTR text;

    if (IXmlReader_IsEmptyElement(in->reader)) return S_OK;
    if (FAILED(hr = ITaskSettings_get_IdleSettings(taskset, &idle))) return hr;
    while ((hr = next_element(in, &name)) == S_OK)
    {
        if (!wcscmp(name, L"Duration")) PUT_TEXT(IIdleSettings_put_IdleDuration, idle);
        else if (!wcscmp(name, L"WaitTimeout")) PUT_TEXT(IIdleSettings_put_WaitTimeout, idle);
        else if (!wcscmp(name, L"StopOnIdleEnd")) PUT_BOOL(IIdleSettings_put_StopOnIdleEnd, idle);
        else if (!wcscmp(name, L"RestartOnIdle")) PUT_BOOL(IIdleSettings_put_RestartOnIdle, idle);
        else hr = skip_element(in, name);
        if (FAILED(hr)) break;
    }
    IIdleSettings_Release(idle);
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT read_restart_on_failure(struct xml_input *in, ITaskSettings *taskset)
{
    BOOL have_interval = FALSE, have_count = FALSE;
    const WCHAR *name;
    HRESULT hr = S_FALSE;
    BOOL empty = IXmlReader_IsEmptyElement(in->reader);
    BSTR text;
    int count;

    while (!empty && (hr = next_element(in, &name)) == S_OK)
    {
        if (!wcscmp(name, L"Interval"))
        {
            have_interval = TRUE;
            PUT_TEXT(ITaskSettings_put_RestartInterval, taskset);
        }
        else if (!wcscmp(name, L"Count"))
        {
            have_count = TRUE;
            if (SUCCEEDED(hr = read_int(in, &count))) hr = ITaskSettings_put_RestartCount(taskset, count);
        }
        else hr = skip_element(in, name);
        if (FAILED(hr)) return hr;
    }
    if (FAILED(hr) || (have_interval && have_count)) return hr;
    /* the writer needs both */
    in->incomplete = TRUE;
    return in->stored ? S_OK : SCHED_E_MISSINGNODE;
}

static HRESULT read_settings(struct xml_input *in, ITaskSettings *taskset)
{
    VARIANT_BOOL value;
    const WCHAR *name;
    HRESULT hr;
    BSTR text;
    int number;

    if (IXmlReader_IsEmptyElement(in->reader)) return S_OK;
    while ((hr = next_element(in, &name)) == S_OK)
    {
        TRACE("Element: %s\n", debugstr_w(name));

        if (!wcscmp(name, L"MultipleInstancesPolicy"))
        {
            if (SUCCEEDED(hr = read_name(in, instances_policies, ARRAY_SIZE(instances_policies), &number)))
                hr = ITaskSettings_put_MultipleInstances(taskset, number);
        }
        else if (!wcscmp(name, L"Priority"))
        {
            if (SUCCEEDED(hr = read_int(in, &number))) hr = ITaskSettings_put_Priority(taskset, number);
        }
        else if (!wcscmp(name, L"DisallowStartIfOnBatteries")) PUT_BOOL(ITaskSettings_put_DisallowStartIfOnBatteries, taskset);
        else if (!wcscmp(name, L"StopIfGoingOnBatteries")) PUT_BOOL(ITaskSettings_put_StopIfGoingOnBatteries, taskset);
        else if (!wcscmp(name, L"AllowHardTerminate")) PUT_BOOL(ITaskSettings_put_AllowHardTerminate, taskset);
        else if (!wcscmp(name, L"StartWhenAvailable")) PUT_BOOL(ITaskSettings_put_StartWhenAvailable, taskset);
        else if (!wcscmp(name, L"RunOnlyIfNetworkAvailable")) PUT_BOOL(ITaskSettings_put_RunOnlyIfNetworkAvailable, taskset);
        else if (!wcscmp(name, L"AllowStartOnDemand")) PUT_BOOL(ITaskSettings_put_AllowDemandStart, taskset);
        else if (!wcscmp(name, L"Enabled")) PUT_BOOL(ITaskSettings_put_Enabled, taskset);
        else if (!wcscmp(name, L"Hidden")) PUT_BOOL(ITaskSettings_put_Hidden, taskset);
        else if (!wcscmp(name, L"RunOnlyIfIdle")) PUT_BOOL(ITaskSettings_put_RunOnlyIfIdle, taskset);
        else if (!wcscmp(name, L"WakeToRun")) PUT_BOOL(ITaskSettings_put_WakeToRun, taskset);
        else if (!wcscmp(name, L"DisallowStartOnRemoteAppSession") || !wcscmp(name, L"UseUnifiedSchedulingEngine"))
        {
            /* write_settings() writes them as false */
            if (SUCCEEDED(hr = read_bool(in, &value)) && value)
            {
                FIXME("a setting of ITaskSettings2 is not supported\n");
                in->incomplete = TRUE;
            }
        }
        else if (!wcscmp(name, L"ExecutionTimeLimit")) PUT_TEXT(ITaskSettings_put_ExecutionTimeLimit, taskset);
        else if (!wcscmp(name, L"DeleteExpiredTaskAfter")) PUT_TEXT(ITaskSettings_put_DeleteExpiredTaskAfter, taskset);
        else if (!wcscmp(name, L"IdleSettings")) hr = read_idle_settings(in, taskset);
        else if (!wcscmp(name, L"RestartOnFailure")) hr = read_restart_on_failure(in, taskset);
        /* the later versions have more of them: one that we do not know is not refused */
        else hr = skip_element(in, name);
        if (FAILED(hr)) return hr;
    }
    return hr;
}

static HRESULT read_registration_info(struct xml_input *in, IRegistrationInfo *info)
{
    const WCHAR *name;
    VARIANT var;
    HRESULT hr;
    BSTR text;

    if (IXmlReader_IsEmptyElement(in->reader)) return S_OK;
    while ((hr = next_element(in, &name)) == S_OK)
    {
        TRACE("Element: %s\n", debugstr_w(name));

        if (!wcscmp(name, L"Author")) PUT_TEXT(IRegistrationInfo_put_Author, info);
        else if (!wcscmp(name, L"Description")) PUT_TEXT(IRegistrationInfo_put_Description, info);
        else if (!wcscmp(name, L"Version")) PUT_TEXT(IRegistrationInfo_put_Version, info);
        else if (!wcscmp(name, L"Date")) PUT_TEXT(IRegistrationInfo_put_Date, info);
        else if (!wcscmp(name, L"Documentation")) PUT_TEXT(IRegistrationInfo_put_Documentation, info);
        else if (!wcscmp(name, L"URI")) PUT_TEXT(IRegistrationInfo_put_URI, info);
        else if (!wcscmp(name, L"Source")) PUT_TEXT(IRegistrationInfo_put_Source, info);
        else if (!wcscmp(name, L"SecurityDescriptor"))
        {
            if (SUCCEEDED(hr = read_text(in, &text)))
            {
                V_VT(&var) = VT_BSTR;
                V_BSTR(&var) = text;
                hr = IRegistrationInfo_put_SecurityDescriptor(info, var);
                SysFreeString(text);
            }
        }
        else hr = skip_element(in, name);
        if (FAILED(hr)) return hr;
    }
    return hr;
}

static HRESULT read_exec_action(struct xml_input *in, IActionCollection *actions)
{
    BOOL have_command = FALSE;
    const WCHAR *name;
    IExecAction *exec;
    IAction *action;
    HRESULT hr;
    BSTR text;

    if (FAILED(hr = IActionCollection_Create(actions, TASK_ACTION_EXEC, &action))) return hr;
    hr = IAction_QueryInterface(action, &IID_IExecAction, (void **)&exec);
    IAction_Release(action);
    if (FAILED(hr)) return hr;

    if (SUCCEEDED(hr = read_attribute(in, L"id", &text)) && text)
    {
        hr = IExecAction_put_Id(exec, text);
        SysFreeString(text);
    }
    if (SUCCEEDED(hr) && !IXmlReader_IsEmptyElement(in->reader))
    {
        while ((hr = next_element(in, &name)) == S_OK)
        {
            if (!wcscmp(name, L"Command"))
            {
                have_command = TRUE;
                PUT_TEXT(IExecAction_put_Path, exec);
            }
            else if (!wcscmp(name, L"Arguments")) PUT_TEXT(IExecAction_put_Arguments, exec);
            else if (!wcscmp(name, L"WorkingDirectory")) PUT_TEXT(IExecAction_put_WorkingDirectory, exec);
            else hr = SCHED_E_UNEXPECTEDNODE;
            if (FAILED(hr)) break;
        }
    }
    IExecAction_Release(exec);
    if (FAILED(hr)) return hr;
    return have_command || in->stored ? S_OK : SCHED_E_MISSINGNODE;
}

static HRESULT read_actions(struct xml_input *in, ITaskDefinition *taskdef)
{
    static const WCHAR * const unsupported[] = { L"ComHandler", L"SendEmail", L"ShowMessage" };
    IActionCollection *actions;
    const WCHAR *name;
    BOOL have_one = FALSE;
    HRESULT hr;
    BSTR text;

    if (FAILED(hr = ITaskDefinition_get_Actions(taskdef, &actions))) return hr;
    if (SUCCEEDED(hr = read_attribute(in, L"Context", &text)) && text)
    {
        hr = IActionCollection_put_Context(actions, text);
        SysFreeString(text);
    }
    if (SUCCEEDED(hr) && !IXmlReader_IsEmptyElement(in->reader))
    {
        while ((hr = next_element(in, &name)) == S_OK)
        {
            have_one = TRUE;
            if (!wcscmp(name, L"Exec")) hr = read_exec_action(in, actions);
            else if (is_one_of(name, unsupported, ARRAY_SIZE(unsupported)))
            {
                Actions_get_list(actions)->incomplete = TRUE;
                hr = skip_element(in, name);
            }
            else hr = SCHED_E_UNEXPECTEDNODE;
            if (FAILED(hr)) break;
        }
    }
    IActionCollection_Release(actions);
    if (FAILED(hr)) return hr;
    return have_one || in->stored ? S_OK : SCHED_E_MISSINGNODE;
}

static HRESULT read_data(struct xml_input *in, ITaskDefinition *taskdef)
{
    HRESULT hr;
    BSTR text;

    /* (elements inside it fail here with SCHED_E_UNEXPECTEDNODE) */
    if (FAILED(hr = read_text(in, &text))) return hr;
    hr = ITaskDefinition_put_Data(taskdef, text);
    SysFreeString(text);
    return hr;
}

static HRESULT read_task_attributes(struct xml_input *in, ITaskSettings *taskset)
{
    const WCHAR *name, *prefix, *value;
    BOOL xmlns_ok = FALSE;
    HRESULT hr, next;

    for (next = IXmlReader_MoveToFirstAttribute(in->reader); next == S_OK; next = IXmlReader_MoveToNextAttribute(in->reader))
    {
        if (FAILED(hr = IXmlReader_GetLocalName(in->reader, &name, NULL))) return hr;
        if (FAILED(hr = IXmlReader_GetPrefix(in->reader, &prefix, NULL))) return hr;
        if (FAILED(hr = IXmlReader_GetValue(in->reader, &value, NULL))) return hr;

        TRACE("%s=%s\n", debugstr_w(name), debugstr_w(value));

        if (!wcscmp(prefix, L"xmlns")) continue;
        if (*prefix) hr = !wcscmp(name, L"version") && !in->stored ? SCHED_E_NAMESPACE : unknown_attribute(in, name);
        else if (!wcscmp(name, L"version"))
        {
            if (!wcsncmp(value, L"1.", 2) && value[2] >= '0' && value[2] <= '0' + MAX_COMPATIBILITY && !value[3])
            {
                if (FAILED(hr = ITaskSettings_put_Compatibility(taskset, value[2] - '0'))) return hr;
            }
            else
            {
                FIXME("unknown version %s\n", debugstr_w(value));
                in->incomplete = TRUE;
            }
        }
        else if (!wcscmp(name, L"xmlns"))
            xmlns_ok = !wcscmp(value, task_namespace);
        else
            hr = unknown_attribute(in, name);
        if (FAILED(hr)) return hr;
    }
    IXmlReader_MoveToElement(in->reader);
    return xmlns_ok ? S_OK : SCHED_E_NAMESPACE;
}

static HRESULT read_task(struct xml_input *in, ITaskDefinition *taskdef)
{
    BOOL have_actions = FALSE;
    IRegistrationInfo *info;
    ITaskSettings *taskset;
    IIdleSettings *idle;
    const WCHAR *name;
    HRESULT hr;

    if (FAILED(hr = ITaskDefinition_get_Settings(taskdef, &taskset))) return hr;
    /* a new definition has these two set, one that is read has them only from its text */
    if (SUCCEEDED(hr = ITaskSettings_get_IdleSettings(taskset, &idle)))
    {
        IIdleSettings_put_IdleDuration(idle, NULL);
        IIdleSettings_put_WaitTimeout(idle, NULL);
        IIdleSettings_Release(idle);
        hr = read_task_attributes(in, taskset);
    }
    if (SUCCEEDED(hr) && !IXmlReader_IsEmptyElement(in->reader))
    {
        while ((hr = next_element(in, &name)) == S_OK)
        {
            TRACE("Element: %s\n", debugstr_w(name));

            if (!wcscmp(name, L"RegistrationInfo"))
            {
                if (FAILED(hr = ITaskDefinition_get_RegistrationInfo(taskdef, &info))) break;
                hr = read_registration_info(in, info);
                IRegistrationInfo_Release(info);
            }
            else if (!wcscmp(name, L"Settings")) hr = read_settings(in, taskset);
            else if (!wcscmp(name, L"Triggers")) hr = read_triggers(in, taskdef);
            else if (!wcscmp(name, L"Principals")) hr = read_principals(in, taskdef);
            else if (!wcscmp(name, L"Data")) hr = read_data(in, taskdef);
            else if (!wcscmp(name, L"Actions"))
            {
                have_actions = TRUE;
                hr = read_actions(in, taskdef);
            }
            else hr = SCHED_E_UNEXPECTEDNODE;
            if (FAILED(hr)) break;
        }
    }
    ITaskSettings_Release(taskset);
    if (FAILED(hr)) return hr;
    return have_actions || in->stored ? S_OK : SCHED_E_MISSINGNODE;
}
#undef PUT_TEXT
#undef PUT_BOOL

static HRESULT read_xml(struct xml_input *in, ITaskDefinition *taskdef)
{
    XmlNodeType type;
    const WCHAR *name;
    HRESULT hr;

    while (IXmlReader_Read(in->reader, &type) == S_OK)
    {
        if (type != XmlNodeType_Element) continue;  /* declaration, comments, space */
        if (FAILED(hr = IXmlReader_GetLocalName(in->reader, &name, NULL))) return hr;
        if (!wcscmp(name, L"Task")) return read_task(in, taskdef);
        WARN("unexpected element %s\n", debugstr_w(name));
        return SCHED_E_UNEXPECTEDNODE;
    }

    WARN("Task definition was not found\n");
    return SCHED_E_MALFORMEDXML;
}

static void forget_given_xml(TaskDefinition *taskdef)
{
    free(taskdef->given_xml);
    free(taskdef->made_xml);
    taskdef->given_xml = taskdef->made_xml = NULL;
    taskdef->incomplete = taskdef->changed = FALSE;
}

static void clear_definition(TaskDefinition *taskdef)
{
    forget_given_xml(taskdef);
    if (taskdef->reginfo)
    {
        IRegistrationInfo_Release(taskdef->reginfo);
        taskdef->reginfo = NULL;
    }
    if (taskdef->taskset)
    {
        ITaskSettings_Release(taskdef->taskset);
        taskdef->taskset = NULL;
    }
    if (taskdef->triggers)
    {
        ITriggerCollection_Release(taskdef->triggers);
        taskdef->triggers = NULL;
    }
    if (taskdef->principal)
    {
        IPrincipal_Release(taskdef->principal);
        taskdef->principal = NULL;
    }
    if (taskdef->actions)
    {
        IActionCollection_Release(taskdef->actions);
        taskdef->actions = NULL;
    }
    if (taskdef->data)
    {
        SysFreeString(taskdef->data);
        taskdef->data = NULL;
    }
}

static HRESULT put_xml(TaskDefinition *taskdef, const WCHAR *xml, BOOL stored)
{
    struct xml_input in = { .stored = stored };
    HRESULT hr;
    IStream *stream;
    HGLOBAL hmem;
    WCHAR *buf;

    if (!xml) return E_INVALIDARG;

    /* One byte order mark, what a program has that read an exported file as it is. It does not belong to the text
     * that is kept: the service would store it before the declaration, and then nothing reads the file again. */
    if (*xml == 0xfeff && *++xml == 0xfeff)
    {
        clear_definition(taskdef);
        return SCHED_E_MALFORMEDXML;
    }

    hmem = GlobalAlloc(0, (lstrlenW(xml) + 1) * sizeof(WCHAR));
    if (!hmem) return E_OUTOFMEMORY;

    /* the reader does have the mark: without it, it takes a text that begins with a line end for UTF-8 */
    buf = GlobalLock(hmem);
    buf[0] = 0xfeff;
    memcpy(buf + 1, xml, lstrlenW(xml) * sizeof(WCHAR));
    GlobalUnlock(hmem);

    hr = CreateStreamOnHGlobal(hmem, TRUE, &stream);
    if (hr != S_OK)
    {
        GlobalFree(hmem);
        return hr;
    }

    hr = CreateXmlReader(&IID_IXmlReader, (void **)&in.reader, NULL);
    if (hr != S_OK)
    {
        IStream_Release(stream);
        return hr;
    }

    hr = IXmlReader_SetInput(in.reader, (IUnknown *)stream);
    if (hr == S_OK)
    {
        clear_definition(taskdef);
        hr = read_xml(&in, &taskdef->ITaskDefinition_iface);
        if (SUCCEEDED(hr))
        {
            taskdef->incomplete = in.incomplete;
            if (!(taskdef->given_xml = wcsdup(xml))) hr = E_OUTOFMEMORY;
            else hr = make_xml(taskdef, TRUE, &taskdef->made_xml);
        }
        /* Windows leaves the parts that it has read. We refuse texts that Windows takes, and a program that does
         * not look at the error must not register a part of its task. */
        if (FAILED(hr)) clear_definition(taskdef);
    }

    IXmlReader_Release(in.reader);
    IStream_Release(stream);

    return hr;
}

static HRESULT WINAPI TaskDefinition_put_XmlText(ITaskDefinition *iface, BSTR xml)
{
    TRACE("%p,%s\n", iface, debugstr_w(xml));

    return put_xml(impl_from_ITaskDefinition(iface), xml, FALSE);
}

static const ITaskDefinitionVtbl TaskDefinition_vtbl =
{
    TaskDefinition_QueryInterface,
    TaskDefinition_AddRef,
    TaskDefinition_Release,
    TaskDefinition_GetTypeInfoCount,
    TaskDefinition_GetTypeInfo,
    TaskDefinition_GetIDsOfNames,
    TaskDefinition_Invoke,
    TaskDefinition_get_RegistrationInfo,
    TaskDefinition_put_RegistrationInfo,
    TaskDefinition_get_Triggers,
    TaskDefinition_put_Triggers,
    TaskDefinition_get_Settings,
    TaskDefinition_put_Settings,
    TaskDefinition_get_Data,
    TaskDefinition_put_Data,
    TaskDefinition_get_Principal,
    TaskDefinition_put_Principal,
    TaskDefinition_get_Actions,
    TaskDefinition_put_Actions,
    TaskDefinition_get_XmlText,
    TaskDefinition_put_XmlText
};

/* DEFINITION may be an object of the program's own */
static TaskDefinition *unsafe_impl_from_ITaskDefinition(ITaskDefinition *definition)
{
    return definition->lpVtbl == &TaskDefinition_vtbl ? impl_from_ITaskDefinition(definition) : NULL;
}

/* the text to register: the one the definition was read from, unless it was changed since */
HRESULT TaskDefinition_get_registration_xml(ITaskDefinition *definition, BSTR *xml)
{
    TaskDefinition *taskdef = unsafe_impl_from_ITaskDefinition(definition);
    struct object_list *actions;

    if (!taskdef) return ITaskDefinition_get_XmlText(definition, xml);
    /* a task without an action can be read as a text, but not registered */
    if (!taskdef->actions) return SCHED_E_MISSINGNODE;
    if ((actions = Actions_get_list(taskdef->actions)) && !actions->count && !actions->incomplete) return SCHED_E_MISSINGNODE;
    return get_xml(taskdef, TRUE, xml);
}

/* A task from the store. Earlier versions stored tasks without an action: these can be opened too. */
HRESULT TaskDefinition_load(ITaskDefinition *definition, const WCHAR *xml)
{
    return put_xml(unsafe_impl_from_ITaskDefinition(definition), xml, TRUE);
}

HRESULT TaskDefinition_create(ITaskDefinition **obj)
{
    TaskDefinition *taskdef;

    taskdef = calloc(1, sizeof(*taskdef));
    if (!taskdef) return E_OUTOFMEMORY;

    taskdef->ITaskDefinition_iface.lpVtbl = &TaskDefinition_vtbl;
    taskdef->ref = 1;
    *obj = &taskdef->ITaskDefinition_iface;

    TRACE("created %p\n", *obj);

    return S_OK;
}

typedef struct
{
    ITaskService ITaskService_iface;
    LONG ref;
    BOOL connected;
    DWORD version;
    WCHAR comp_name[MAX_COMPUTERNAME_LENGTH + 1];
    WCHAR user_name[256];
    WCHAR domain_name[256];
} TaskService;

static inline TaskService *impl_from_ITaskService(ITaskService *iface)
{
    return CONTAINING_RECORD(iface, TaskService, ITaskService_iface);
}

static ULONG WINAPI TaskService_AddRef(ITaskService *iface)
{
    TaskService *task_svc = impl_from_ITaskService(iface);
    return InterlockedIncrement(&task_svc->ref);
}

static ULONG WINAPI TaskService_Release(ITaskService *iface)
{
    TaskService *task_svc = impl_from_ITaskService(iface);
    LONG ref = InterlockedDecrement(&task_svc->ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);
        free(task_svc);
    }

    return ref;
}

static HRESULT WINAPI TaskService_QueryInterface(ITaskService *iface, REFIID riid, void **obj)
{
    if (!riid || !obj) return E_INVALIDARG;

    TRACE("%p,%s,%p\n", iface, debugstr_guid(riid), obj);

    if (IsEqualGUID(riid, &IID_ITaskService) ||
        IsEqualGUID(riid, &IID_IDispatch) ||
        IsEqualGUID(riid, &IID_IUnknown))
    {
        ITaskService_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    FIXME("interface %s is not implemented\n", debugstr_guid(riid));
    *obj = NULL;
    return E_NOINTERFACE;
}

static HRESULT WINAPI TaskService_GetTypeInfoCount(ITaskService *iface, UINT *count)
{
    FIXME("%p,%p: stub\n", iface, count);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskService_GetTypeInfo(ITaskService *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    FIXME("%p,%u,%lu,%p: stub\n", iface, index, lcid, info);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskService_GetIDsOfNames(ITaskService *iface, REFIID riid, LPOLESTR *names,
                                                UINT count, LCID lcid, DISPID *dispid)
{
    FIXME("%p,%s,%p,%u,%lu,%p: stub\n", iface, debugstr_guid(riid), names, count, lcid, dispid);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskService_Invoke(ITaskService *iface, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                                         DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr)
{
    FIXME("%p,%ld,%s,%04lx,%04x,%p,%p,%p,%p: stub\n", iface, dispid, debugstr_guid(riid), lcid, flags,
          params, result, excepinfo, argerr);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskService_GetFolder(ITaskService *iface, BSTR path, ITaskFolder **folder)
{
    TaskService *task_svc = impl_from_ITaskService(iface);

    TRACE("%p,%s,%p\n", iface, debugstr_w(path), folder);

    if (!folder) return E_POINTER;

    if (!task_svc->connected)
        return HRESULT_FROM_WIN32(ERROR_ONLY_IF_CONNECTED);

    return TaskFolder_create(path, NULL, folder, FALSE);
}

static HRESULT WINAPI TaskService_GetRunningTasks(ITaskService *iface, LONG flags, IRunningTaskCollection **tasks)
{
    FIXME("%p,%lx,%p: stub\n", iface, flags, tasks);
    return E_NOTIMPL;
}

static HRESULT WINAPI TaskService_NewTask(ITaskService *iface, DWORD flags, ITaskDefinition **definition)
{
    TRACE("%p,%lx,%p\n", iface, flags, definition);

    if (!definition) return E_POINTER;

    if (flags)
        FIXME("unsupported flags %lx\n", flags);

    return TaskDefinition_create(definition);
}

static HRESULT start_schedsvc(void)
{
    SC_HANDLE scm, service;
    SERVICE_STATUS_PROCESS status;
    ULONGLONG start_time;
    HRESULT hr = SCHED_E_SERVICE_NOT_RUNNING;

    TRACE("Trying to start Schedule service\n");

    scm = OpenSCManagerW(NULL, NULL, 0);
    if (!scm) return SCHED_E_SERVICE_NOT_INSTALLED;

    service = OpenServiceW(scm, L"Schedule", SERVICE_START | SERVICE_QUERY_STATUS);
    if (service)
    {
        if (StartServiceW(service, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING)
        {
            start_time = GetTickCount64();
            do
            {
                DWORD dummy;

                if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &dummy))
                {
                    WARN("failed to query scheduler status (%lu)\n", GetLastError());
                    break;
                }

                if (status.dwCurrentState == SERVICE_RUNNING)
                {
                    hr = S_OK;
                    break;
                }

                if (GetTickCount64() - start_time > 30000) break;
                Sleep(1000);

            } while (status.dwCurrentState == SERVICE_START_PENDING);

            if (status.dwCurrentState != SERVICE_RUNNING)
                WARN("scheduler failed to start %lu\n", status.dwCurrentState);
        }
        else
            WARN("failed to start scheduler service (%lu)\n", GetLastError());

        CloseServiceHandle(service);
    }
    else
        WARN("failed to open scheduler service (%lu)\n", GetLastError());

    CloseServiceHandle(scm);
    return hr;
}

static HRESULT WINAPI TaskService_Connect(ITaskService *iface, VARIANT server, VARIANT user, VARIANT domain, VARIANT password)
{
    static WCHAR ncalrpc[] = L"ncalrpc";
    TaskService *task_svc = impl_from_ITaskService(iface);
    WCHAR comp_name[MAX_COMPUTERNAME_LENGTH + 1];
    WCHAR user_name[256];
    WCHAR domain_name[256];
    DWORD len;
    HRESULT hr;
    RPC_WSTR binding_str;
    extern handle_t schrpc_handle;

    TRACE("%p,%s,%s,%s,%s\n", iface, debugstr_variant(&server), debugstr_variant(&user),
          debugstr_variant(&domain), debugstr_variant(&password));

    if (!is_variant_null(&user) || !is_variant_null(&domain) || !is_variant_null(&password))
        FIXME("user/domain/password are ignored\n");

    len = ARRAY_SIZE(comp_name);
    if (!GetComputerNameW(comp_name, &len))
        return HRESULT_FROM_WIN32(GetLastError());

    len = ARRAY_SIZE(user_name);
    if (!GetUserNameW(user_name, &len))
        return HRESULT_FROM_WIN32(GetLastError());

    len = ARRAY_SIZE(domain_name);
    if(!GetEnvironmentVariableW(L"USERDOMAIN", domain_name, len))
    {
        if (!GetComputerNameExW(ComputerNameDnsHostname, domain_name, &len))
            return HRESULT_FROM_WIN32(GetLastError());
        wcsupr(domain_name);
    }

    if (!is_variant_null(&server))
    {
        const WCHAR *server_name;

        if (V_VT(&server) != VT_BSTR)
        {
            FIXME("server variant type %d is not supported\n", V_VT(&server));
            return HRESULT_FROM_WIN32(ERROR_BAD_NETPATH);
        }

        /* skip UNC prefix if any */
        server_name = V_BSTR(&server);
        if (server_name[0] == '\\' && server_name[1] == '\\')
            server_name += 2;

        if (wcsicmp(server_name, comp_name))
        {
            FIXME("connection to remote server %s is not supported\n", debugstr_w(V_BSTR(&server)));
            return HRESULT_FROM_WIN32(ERROR_BAD_NETPATH);
        }
    }

    hr = start_schedsvc();
    if (hr != S_OK) return hr;

    hr = RpcStringBindingComposeW(NULL, ncalrpc, NULL, NULL, NULL, &binding_str);
    if (hr != RPC_S_OK) return hr;
    hr = RpcBindingFromStringBindingW(binding_str, &schrpc_handle);
    RpcStringFreeW(&binding_str);
    if (hr != RPC_S_OK) return hr;

    /* Make sure that the connection works */
    hr = SchRpcHighestVersion(&task_svc->version);
    if (hr != S_OK) return hr;

    TRACE("server version %#lx\n", task_svc->version);

    lstrcpyW(task_svc->comp_name, comp_name);
    lstrcpyW(task_svc->user_name, user_name);
    lstrcpyW(task_svc->domain_name, domain_name);
    task_svc->connected = TRUE;

    return S_OK;
}

static HRESULT WINAPI TaskService_get_Connected(ITaskService *iface, VARIANT_BOOL *connected)
{
    TaskService *task_svc = impl_from_ITaskService(iface);

    TRACE("%p,%p\n", iface, connected);

    if (!connected) return E_POINTER;

    *connected = task_svc->connected ? VARIANT_TRUE : VARIANT_FALSE;

    return S_OK;
}

static HRESULT WINAPI TaskService_get_TargetServer(ITaskService *iface, BSTR *server)
{
    TaskService *task_svc = impl_from_ITaskService(iface);

    TRACE("%p,%p\n", iface, server);

    if (!server) return E_POINTER;

    if (!task_svc->connected)
        return HRESULT_FROM_WIN32(ERROR_ONLY_IF_CONNECTED);

    *server = SysAllocString(task_svc->comp_name);
    if (!*server) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI TaskService_get_ConnectedUser(ITaskService *iface, BSTR *user)
{
    TaskService *task_svc = impl_from_ITaskService(iface);

    TRACE("%p,%p\n", iface, user);

    if (!user) return E_POINTER;

    if (!task_svc->connected)
        return HRESULT_FROM_WIN32(ERROR_ONLY_IF_CONNECTED);

    *user = SysAllocString(task_svc->user_name);
    if (!*user) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI TaskService_get_ConnectedDomain(ITaskService *iface, BSTR *domain)
{
    TaskService *task_svc = impl_from_ITaskService(iface);

    TRACE("%p,%p\n", iface, domain);

    if (!domain) return E_POINTER;

    if (!task_svc->connected)
        return HRESULT_FROM_WIN32(ERROR_ONLY_IF_CONNECTED);

    *domain = SysAllocString(task_svc->domain_name);
    if (!*domain) return E_OUTOFMEMORY;

    return S_OK;
}

static HRESULT WINAPI TaskService_get_HighestVersion(ITaskService *iface, DWORD *version)
{
    TaskService *task_svc = impl_from_ITaskService(iface);

    TRACE("%p,%p\n", iface, version);

    if (!version) return E_POINTER;

    if (!task_svc->connected)
        return HRESULT_FROM_WIN32(ERROR_ONLY_IF_CONNECTED);

    *version = task_svc->version;

    return S_OK;
}

static const ITaskServiceVtbl TaskService_vtbl =
{
    TaskService_QueryInterface,
    TaskService_AddRef,
    TaskService_Release,
    TaskService_GetTypeInfoCount,
    TaskService_GetTypeInfo,
    TaskService_GetIDsOfNames,
    TaskService_Invoke,
    TaskService_GetFolder,
    TaskService_GetRunningTasks,
    TaskService_NewTask,
    TaskService_Connect,
    TaskService_get_Connected,
    TaskService_get_TargetServer,
    TaskService_get_ConnectedUser,
    TaskService_get_ConnectedDomain,
    TaskService_get_HighestVersion
};

HRESULT TaskService_create(void **obj)
{
    TaskService *task_svc;

    task_svc = malloc(sizeof(*task_svc));
    if (!task_svc) return E_OUTOFMEMORY;

    task_svc->ITaskService_iface.lpVtbl = &TaskService_vtbl;
    task_svc->ref = 1;
    task_svc->connected = FALSE;
    *obj = &task_svc->ITaskService_iface;

    TRACE("created %p\n", *obj);

    return S_OK;
}

void __RPC_FAR *__RPC_USER MIDL_user_allocate(SIZE_T n)
{
    return malloc(n);
}

void __RPC_USER MIDL_user_free(void __RPC_FAR *p)
{
    free(p);
}
