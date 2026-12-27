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

#ifndef __WINE_TASKSCHD_PRIVATE_H__
#define __WINE_TASKSCHD_PRIVATE_H__

HRESULT TaskService_create(void **obj);
HRESULT TaskDefinition_create(ITaskDefinition **obj);
HRESULT TaskDefinition_get_registration_xml(ITaskDefinition *definition, BSTR *xml);
HRESULT TaskDefinition_load(ITaskDefinition *definition, const WCHAR *xml);
HRESULT RepetitionPattern_create(IRepetitionPattern **obj);
HRESULT TriggerCollection_create(ITriggerCollection **obj);
struct object_list *TriggerCollection_get_list(ITriggerCollection *iface);
HRESULT IdleSettings_create(IIdleSettings **obj);
HRESULT TaskFolder_create(const WCHAR *parent, const WCHAR *path, ITaskFolder **obj, BOOL create);
HRESULT TaskFolderCollection_create(const WCHAR *path, ITaskFolderCollection **obj);
HRESULT RegisteredTask_create(const WCHAR *path, const WCHAR *name, ITaskDefinition *definition, LONG flags,
                              TASK_LOGON_TYPE logon, IRegisteredTask **obj, BOOL create);
HRESULT RegisteredTaskCollection_create(const WCHAR *path, IRegisteredTaskCollection **obj);

WCHAR *get_full_path(const WCHAR *parent, const WCHAR *path);

/* what the collections of a definition hold */
struct object_list
{
    IDispatch **items;
    LONG count;
    BOOL incomplete;    /* the text had more of them, of kinds that are not supported */
    BOOL changed;       /* cleared or replaced: the text does not show it for those */
};

HRESULT object_list_add(struct object_list *list, IDispatch *obj);
HRESULT object_list_count(const struct object_list *list, LONG *count);
HRESULT object_list_get(const struct object_list *list, LONG index, void **obj);
HRESULT object_list_remove(struct object_list *list, VARIANT *index);
void object_list_clear(struct object_list *list);
HRESULT object_list_enum(const struct object_list *list, IUnknown **obj);

static inline HRESULT get_string_property(const WCHAR *str, BSTR *ret)
{
    if (!ret) return E_POINTER;
    *ret = NULL;
    if (str && !(*ret = SysAllocString(str))) return E_OUTOFMEMORY;
    return S_OK;
}

static inline HRESULT put_string_property(WCHAR **str, const WCHAR *value)
{
    WCHAR *copy = NULL;

    if (value && !(copy = wcsdup(value))) return E_OUTOFMEMORY;
    free(*str);
    *str = copy;
    return S_OK;
}

static inline BOOL is_variant_null(const VARIANT *var)
{
    return V_VT(var) == VT_EMPTY || V_VT(var) == VT_NULL ||
          (V_VT(var) == VT_BSTR && (V_BSTR(var) == NULL || !*V_BSTR(var)));
}

#endif /* __WINE_TASKSCHD_PRIVATE_H__ */
