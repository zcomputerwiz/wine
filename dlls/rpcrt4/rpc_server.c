/*
 * RPC server API
 *
 * Copyright 2001 Ove Kåven, TransGaming Technologies
 * Copyright 2004 Filip Navara
 * Copyright 2006-2008 Robert Shearman (for CodeWeavers)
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"

#include "rpc.h"
#include "rpcndr.h"
#include "excpt.h"

#include "wine/debug.h"
#include "wine/exception.h"
#include "wine/experimental.h"

#include "rpc_server.h"
#include "rpc_assoc.h"
#include "rpc_message.h"
#include "rpc_defs.h"
#include "ncastatus.h"
#include "secext.h"
#include "sddl.h"

WINE_DEFAULT_DEBUG_CHANNEL(rpc);

typedef struct _RpcPacket
{
  struct _RpcConnection* conn;
  RpcPktHdr* hdr;
  RPC_MESSAGE* msg;
  unsigned char *auth_data;
  ULONG auth_length;
} RpcPacket;

typedef struct _RpcObjTypeMap
{
  /* FIXME: a hash table would be better. */
  struct _RpcObjTypeMap *next;
  UUID Object;
  UUID Type;
} RpcObjTypeMap;

static RpcObjTypeMap *RpcObjTypeMaps;

/* list of type RpcServerProtseq */
static struct list protseqs = LIST_INIT(protseqs);
static struct list server_interfaces = LIST_INIT(server_interfaces);
static struct list server_registered_auth_info = LIST_INIT(server_registered_auth_info);
static struct list server_interface_groups = LIST_INIT(server_interface_groups);

static CRITICAL_SECTION server_cs;
static CRITICAL_SECTION_DEBUG server_cs_debug =
{
    0, 0, &server_cs,
    { &server_cs_debug.ProcessLocksList, &server_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": server_cs") }
};
static CRITICAL_SECTION server_cs = { &server_cs_debug, -1, 0, 0, 0, 0 };

struct rpc_interface_group
{
    struct list entry;
    struct list protseqs, registrations;
    RPC_INTERFACE_TEMPLATEW *interfaces;
    RPC_ENDPOINT_TEMPLATEW *endpoints;
    RPC_BINDING_VECTOR *bindings;
    ULONG mapped_interfaces;
    ULONG interface_count, endpoint_count, idle_period;
    RPC_INTERFACE_GROUP_IDLE_CALLBACK_FN *idle_callback;
    void *idle_context;
    BOOL active, busy;
};

static void rpc_group_stop(struct rpc_interface_group *group);
static RPC_STATUS make_endpoint_sd(const char *protseq, PSECURITY_DESCRIPTOR source, PSECURITY_DESCRIPTOR *sd);

static RPC_STATUS copy_group_sd(void *source, void **copy)
{
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD revision, size = 0;
    void *sd;

    if (!source) return RPC_S_OK;
    if (!IsValidSecurityDescriptor(source) ||
        !GetSecurityDescriptorControl(source, &control, &revision))
        return ERROR_INVALID_SECURITY_DESCR;
    if (control & SE_SELF_RELATIVE)
    {
        size = GetSecurityDescriptorLength(source);
        if (!(sd = malloc(size))) return RPC_S_OUT_OF_MEMORY;
        memcpy(sd, source, size);
    }
    else
    {
        if (MakeSelfRelativeSD(source, NULL, &size) ||
            GetLastError() != ERROR_INSUFFICIENT_BUFFER || !size)
            return ERROR_INVALID_SECURITY_DESCR;
        if (!(sd = malloc(size))) return RPC_S_OUT_OF_MEMORY;
        if (!MakeSelfRelativeSD(source, sd, &size))
        {
            free(sd);
            return ERROR_INVALID_SECURITY_DESCR;
        }
    }
    *copy = sd;
    return RPC_S_OK;
}

static RPC_STATUS copy_group_interface_sd(PSECURITY_DESCRIPTOR source, void **copy)
{
    BYTE owner_buffer[sizeof(TOKEN_OWNER) + SECURITY_MAX_SID_SIZE];
    BYTE group_buffer[sizeof(TOKEN_PRIMARY_GROUP) + SECURITY_MAX_SID_SIZE];
    BOOL owner_defaulted, group_defaulted, dacl_present, dacl_defaulted, sacl_present, sacl_defaulted = FALSE;
    SECURITY_DESCRIPTOR sd;
    PSID owner, group;
    PACL dacl, sacl = NULL;
    HANDLE token;
    DWORD size;

    if (!source) return RPC_S_OK;
    if (!IsValidSecurityDescriptor(source) ||
        !GetSecurityDescriptorOwner(source, &owner, &owner_defaulted) ||
        !GetSecurityDescriptorGroup(source, &group, &group_defaulted) ||
        !GetSecurityDescriptorDacl(source, &dacl_present, &dacl, &dacl_defaulted) ||
        !GetSecurityDescriptorSacl(source, &sacl_present, &sacl, &sacl_defaulted))
        return ERROR_INVALID_SECURITY_DESCR;
    if (!dacl_present) return RPC_S_CANNOT_SUPPORT;
    if (owner && group) return copy_group_sd(source, copy);

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return GetLastError();
    if ((!owner && !GetTokenInformation(token, TokenOwner, owner_buffer, sizeof(owner_buffer), &size)) ||
        (!group && !GetTokenInformation(token, TokenPrimaryGroup, group_buffer, sizeof(group_buffer), &size)))
    {
        DWORD error = GetLastError();
        CloseHandle(token);
        return error;
    }
    CloseHandle(token);

    if (!InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorOwner(&sd, owner ? owner : ((TOKEN_OWNER *)owner_buffer)->Owner,
                                    !owner || owner_defaulted) ||
        !SetSecurityDescriptorGroup(&sd, group ? group : ((TOKEN_PRIMARY_GROUP *)group_buffer)->PrimaryGroup,
                                    !group || group_defaulted) ||
        !SetSecurityDescriptorDacl(&sd, dacl_present, dacl, dacl_defaulted) ||
        !SetSecurityDescriptorSacl(&sd, sacl_present, sacl, sacl_defaulted))
        return ERROR_INVALID_SECURITY_DESCR;
    return copy_group_sd(&sd, copy);
}

static void free_interface_group(struct rpc_interface_group *group)
{
    ULONG i, j;

    for (i = 0; i < group->interface_count; ++i)
    {
        RPC_INTERFACE_TEMPLATEW *iface = &group->interfaces[i];

        if (iface->UuidVector)
        {
            for (j = 0; j < iface->UuidVector->Count; ++j) free(iface->UuidVector->Uuid[j]);
            free(iface->UuidVector);
        }
        free(iface->MgrTypeUuid);
        free(iface->Annotation);
        free(iface->SecurityDescriptor);
    }
    for (i = 0; i < group->endpoint_count; ++i)
    {
        free(group->endpoints[i].ProtSeq);
        free(group->endpoints[i].Endpoint);
        free(group->endpoints[i].SecurityDescriptor);
    }
    free(group->interfaces);
    free(group->endpoints);
    free(group);
}

static RPC_STATUS copy_group_interface(RPC_INTERFACE_TEMPLATEW *dst,
                                       const RPC_INTERFACE_TEMPLATEW *src)
{
    ULONG i, count;
    size_t size;

    if (src->Version || !src->IfSpec) return RPC_S_INVALID_ARG;
    *dst = *src;
    dst->MgrTypeUuid = NULL;
    dst->UuidVector = NULL;
    dst->Annotation = NULL;
    dst->SecurityDescriptor = NULL;
    if (src->MgrTypeUuid)
    {
        if (!(dst->MgrTypeUuid = malloc(sizeof(UUID)))) return RPC_S_OUT_OF_MEMORY;
        *dst->MgrTypeUuid = *src->MgrTypeUuid;
    }
    if (src->UuidVector)
    {
        count = src->UuidVector->Count;
        if (__builtin_mul_overflow(count, sizeof(UUID *), &size) ||
            __builtin_add_overflow(size, offsetof(UUID_VECTOR, Uuid), &size) ||
            !(dst->UuidVector = calloc(1, size)))
            return RPC_S_OUT_OF_MEMORY;
        dst->UuidVector->Count = count;
        for (i = 0; i < count; ++i)
        {
            if (!src->UuidVector->Uuid[i]) return RPC_S_INVALID_ARG;
            if (!(dst->UuidVector->Uuid[i] = malloc(sizeof(UUID)))) return RPC_S_OUT_OF_MEMORY;
            *dst->UuidVector->Uuid[i] = *src->UuidVector->Uuid[i];
        }
    }
    if (src->Annotation && !(dst->Annotation = wcsdup(src->Annotation)))
        return RPC_S_OUT_OF_MEMORY;
    return copy_group_interface_sd(src->SecurityDescriptor, &dst->SecurityDescriptor);
}

/***********************************************************************
 *             RpcServerInterfaceGroupCreateW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerInterfaceGroupCreateW(RPC_INTERFACE_TEMPLATEW *interfaces,
    ULONG num_interfaces, RPC_ENDPOINT_TEMPLATEW *endpoints, ULONG num_endpoints,
    ULONG idle_period, RPC_INTERFACE_GROUP_IDLE_CALLBACK_FN *callback, void *context,
    PRPC_INTERFACE_GROUP result)
{
    struct rpc_interface_group *group;
    RPC_STATUS status = RPC_S_OUT_OF_MEMORY;
    ULONG i;

    TRACE("%p, %lu, %p, %lu, %lu, %p, %p, %p\n", interfaces, num_interfaces,
          endpoints, num_endpoints, idle_period, callback, context, result);

    if (!result) return RPC_S_INVALID_ARG;
    *result = NULL;
    if (!num_interfaces || !interfaces || !num_endpoints || !endpoints ||
        (!callback && idle_period != INFINITE))
        return RPC_S_INVALID_ARG;
    if (!(group = calloc(1, sizeof(*group)))) return RPC_S_OUT_OF_MEMORY;
    if (!(group->interfaces = calloc(num_interfaces, sizeof(*interfaces))) ||
        !(group->endpoints = calloc(num_endpoints, sizeof(*endpoints)))) goto failed;

    group->interface_count = num_interfaces;
    list_init(&group->protseqs);
    list_init(&group->registrations);
    group->endpoint_count = num_endpoints;
    group->idle_period = idle_period;
    group->idle_callback = callback;
    group->idle_context = context;
    for (i = 0; i < num_interfaces; ++i)
        if ((status = copy_group_interface(&group->interfaces[i], &interfaces[i]))) goto failed;
    for (i = 0; i < num_endpoints; ++i)
    {
        RPC_ENDPOINT_TEMPLATEW *dst = &group->endpoints[i], *src = &endpoints[i];

        status = RPC_S_INVALID_ARG;
        if (src->Version || !src->ProtSeq) goto failed;
        dst->Backlog = src->Backlog;
        status = RPC_S_OUT_OF_MEMORY;
        if (!(dst->ProtSeq = wcsdup(src->ProtSeq))) goto failed;
        if (src->Endpoint && !(dst->Endpoint = wcsdup(src->Endpoint))) goto failed;
        if ((status = copy_group_sd(src->SecurityDescriptor, &dst->SecurityDescriptor))) goto failed;
    }

    EnterCriticalSection(&server_cs);
    list_add_tail(&server_interface_groups, &group->entry);
    LeaveCriticalSection(&server_cs);
    *result = group;
    return RPC_S_OK;

failed:
    free_interface_group(group);
    return status;
}

/***********************************************************************
 *             RpcServerInterfaceGroupClose (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerInterfaceGroupClose(RPC_INTERFACE_GROUP handle)
{
    RpcBinding *binding = I_RpcGetCurrentCallHandle();
    struct rpc_interface_group *group;

    TRACE("%p\n", handle);

    EnterCriticalSection(&server_cs);
    LIST_FOR_EACH_ENTRY(group, &server_interface_groups, struct rpc_interface_group, entry)
    {
        if (group != handle) continue;
        if (group->busy || (binding && binding->FromConn && binding->FromConn->protseq &&
                            binding->FromConn->protseq->group == group))
        {
            LeaveCriticalSection(&server_cs);
            return RPC_S_CALL_IN_PROGRESS;
        }
        list_remove(&group->entry);
        group->active = FALSE;
        LeaveCriticalSection(&server_cs);
        rpc_group_stop(group);
        free_interface_group(group);
        return RPC_S_OK;
    }
    LeaveCriticalSection(&server_cs);
    return RPC_S_INVALID_ARG;
}

static CRITICAL_SECTION listen_cs;
static CRITICAL_SECTION_DEBUG listen_cs_debug =
{
    0, 0, &listen_cs,
    { &listen_cs_debug.ProcessLocksList, &listen_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": listen_cs") }
};
static CRITICAL_SECTION listen_cs = { &listen_cs_debug, -1, 0, 0, 0, 0 };

static CRITICAL_SECTION server_auth_info_cs;
static CRITICAL_SECTION_DEBUG server_auth_info_cs_debug =
{
    0, 0, &server_auth_info_cs,
    { &server_auth_info_cs_debug.ProcessLocksList, &server_auth_info_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": server_auth_info_cs") }
};
static CRITICAL_SECTION server_auth_info_cs = { &server_auth_info_cs_debug, -1, 0, 0, 0, 0 };

/* whether the server is currently listening */
static BOOL std_listen;
/* total listeners including auto listeners */
static LONG listen_count;
/* event set once all manual listening is finished */
static HANDLE listen_done_event;

static UUID uuid_nil;

static inline RpcObjTypeMap *LookupObjTypeMap(UUID *ObjUuid)
{
  RpcObjTypeMap *rslt = RpcObjTypeMaps;
  RPC_STATUS dummy;

  while (rslt) {
    if (! UuidCompare(ObjUuid, &rslt->Object, &dummy)) break;
    rslt = rslt->next;
  }

  return rslt;
}

static inline UUID *LookupObjType(UUID *ObjUuid)
{
  RpcObjTypeMap *map = LookupObjTypeMap(ObjUuid);
  if (map)
    return &map->Type;
  else
    return &uuid_nil;
}

static RpcServerInterface* RPCRT4_find_interface(RpcConnection *conn, UUID* object,
                                                 const RPC_SYNTAX_IDENTIFIER *if_id,
                                                 const RPC_SYNTAX_IDENTIFIER *transfer_syntax,
                                                 BOOL check_object)
{
  UUID* MgrType = NULL;
  RpcServerInterface* cif;
  RPC_STATUS status;
  struct rpc_interface_group *group = conn->protseq ? conn->protseq->group : NULL;
  struct list *interfaces = group ? &group->registrations : &server_interfaces;

  if (check_object)
    MgrType = LookupObjType(object);
  EnterCriticalSection(&server_cs);
  LIST_FOR_EACH_ENTRY(cif, interfaces, RpcServerInterface, entry) {
    if (!memcmp(if_id, &cif->If->InterfaceId, sizeof(RPC_SYNTAX_IDENTIFIER)) &&
        (!transfer_syntax || !memcmp(transfer_syntax, &cif->If->TransferSyntax, sizeof(RPC_SYNTAX_IDENTIFIER))) &&
        (check_object == FALSE || UuidEqual(MgrType, &cif->MgrTypeUuid, &status)) &&
        (group ? group->active : std_listen)) {
      InterlockedIncrement(&cif->CurrentCalls);
      break;
    }
  }
  LeaveCriticalSection(&server_cs);
  if (&cif->entry == interfaces) cif = NULL;
  TRACE("returning %p for object %s, if_id { %d.%d %s }\n", cif,
    debugstr_guid(object), if_id->SyntaxVersion.MajorVersion,
    if_id->SyntaxVersion.MinorVersion, debugstr_guid(&if_id->SyntaxGUID));
  return cif;
}

static void RPCRT4_release_server_interface(RpcServerInterface *sif)
{
  if (!InterlockedDecrement(&sif->CurrentCalls) &&
      sif->Delete) {
    /* sif must have been removed from server_interfaces before
     * CallsCompletedEvent is set */
    if (sif->CallsCompletedEvent)
      SetEvent(sif->CallsCompletedEvent);
    free(sif);
  }
}

static RpcPktHdr *handle_bind_error(RpcConnection *conn, RPC_STATUS error)
{
    unsigned int reject_reason;
    switch (error)
    {
    case RPC_S_SERVER_TOO_BUSY:
        reject_reason = REJECT_TEMPORARY_CONGESTION;
        break;
    case ERROR_OUTOFMEMORY:
    case RPC_S_OUT_OF_RESOURCES:
        reject_reason = REJECT_LOCAL_LIMIT_EXCEEDED;
        break;
    case RPC_S_PROTOCOL_ERROR:
        reject_reason = REJECT_PROTOCOL_VERSION_NOT_SUPPORTED;
        break;
    case RPC_S_UNKNOWN_AUTHN_SERVICE:
        reject_reason = REJECT_UNKNOWN_AUTHN_SERVICE;
        break;
    case ERROR_ACCESS_DENIED:
        reject_reason = REJECT_INVALID_CHECKSUM;
        break;
    default:
        FIXME("unexpected status value %ld\n", error);
        /* fall through */
    case RPC_S_INVALID_BOUND:
        reject_reason = REJECT_REASON_NOT_SPECIFIED;
        break;
    }
    return RPCRT4_BuildBindNackHeader(NDR_LOCAL_DATA_REPRESENTATION,
                                      RPC_VER_MAJOR, RPC_VER_MINOR,
                                      reject_reason);
}

static RPC_STATUS process_bind_packet_no_send(
    RpcConnection *conn, RpcPktBindHdr *hdr, RPC_MESSAGE *msg,
    unsigned char *auth_data, ULONG auth_length, RpcPktHdr **ack_response,
    unsigned char **auth_data_out, ULONG *auth_length_out)
{
  RPC_STATUS status;
  RpcContextElement *ctxt_elem;
  unsigned int i;
  RpcResult *results;

  /* validate data */
  for (i = 0, ctxt_elem = msg->Buffer;
       i < hdr->num_elements;
       i++, ctxt_elem = (RpcContextElement *)&ctxt_elem->transfer_syntaxes[ctxt_elem->num_syntaxes])
  {
      if (((char *)ctxt_elem - (char *)msg->Buffer) > msg->BufferLength ||
          ((char *)&ctxt_elem->transfer_syntaxes[ctxt_elem->num_syntaxes] - (char *)msg->Buffer) > msg->BufferLength)
      {
          ERR("inconsistent data in packet - packet length %d, num elements %d\n",
              msg->BufferLength, hdr->num_elements);
          return RPC_S_INVALID_BOUND;
      }
  }

  if (hdr->max_tsize < RPC_MIN_PACKET_SIZE ||
      !UuidIsNil(&conn->ActiveInterface.SyntaxGUID, &status) ||
      conn->server_binding)
  {
    TRACE("packet size less than min size, or active interface syntax guid non-null\n");

    return RPC_S_INVALID_BOUND;
  }

  results = malloc(hdr->num_elements * sizeof(*results));
  if (!results)
    return RPC_S_OUT_OF_RESOURCES;

  for (i = 0, ctxt_elem = (RpcContextElement *)msg->Buffer;
       i < hdr->num_elements;
       i++, ctxt_elem = (RpcContextElement *)&ctxt_elem->transfer_syntaxes[ctxt_elem->num_syntaxes])
  {
      RpcServerInterface* sif = NULL;
      unsigned int j;

      for (j = 0; !sif && j < ctxt_elem->num_syntaxes; j++)
      {
          sif = RPCRT4_find_interface(conn, NULL, &ctxt_elem->abstract_syntax,
                                      &ctxt_elem->transfer_syntaxes[j], FALSE);
          if (sif)
              break;
      }
      if (sif)
      {
          RPCRT4_release_server_interface(sif);
          TRACE("accepting bind request on connection %p for %s\n", conn,
                debugstr_guid(&ctxt_elem->abstract_syntax.SyntaxGUID));
          results[i].result = RESULT_ACCEPT;
          results[i].reason = REASON_NONE;
          results[i].transfer_syntax = ctxt_elem->transfer_syntaxes[j];

          /* save the interface for later use */
          /* FIXME: save linked list */
          conn->ActiveInterface = ctxt_elem->abstract_syntax;
      }
      else if ((sif = RPCRT4_find_interface(conn, NULL, &ctxt_elem->abstract_syntax,
                                            NULL, FALSE)) != NULL)
      {
          RPCRT4_release_server_interface(sif);
          TRACE("not accepting bind request on connection %p for %s - no transfer syntaxes supported\n",
                conn, debugstr_guid(&ctxt_elem->abstract_syntax.SyntaxGUID));
          results[i].result = RESULT_PROVIDER_REJECTION;
          results[i].reason = REASON_TRANSFER_SYNTAXES_NOT_SUPPORTED;
          memset(&results[i].transfer_syntax, 0, sizeof(results[i].transfer_syntax));
      }
      else
      {
          TRACE("not accepting bind request on connection %p for %s - abstract syntax not supported\n",
                conn, debugstr_guid(&ctxt_elem->abstract_syntax.SyntaxGUID));
          results[i].result = RESULT_PROVIDER_REJECTION;
          results[i].reason = REASON_ABSTRACT_SYNTAX_NOT_SUPPORTED;
          memset(&results[i].transfer_syntax, 0, sizeof(results[i].transfer_syntax));
      }
  }

  /* create temporary binding */
  status = RPCRT4_MakeBinding(&conn->server_binding, conn);
  if (status != RPC_S_OK)
  {
      free(results);
      return status;
  }

  status = RpcServerAssoc_GetAssociation(rpcrt4_conn_get_name(conn),
                                         conn->NetworkAddr, conn->Endpoint,
                                         conn->NetworkOptions,
                                         hdr->assoc_gid,
                                         &conn->server_binding->Assoc);
  if (status != RPC_S_OK)
  {
      free(results);
      return status;
  }

  if (auth_length)
  {
      status = RPCRT4_ServerConnectionAuth(conn, TRUE,
                                           (RpcAuthVerifier *)auth_data,
                                           auth_length, auth_data_out,
                                           auth_length_out);
      if (status != RPC_S_OK)
      {
          free(results);
          return status;
      }
  }

  *ack_response = RPCRT4_BuildBindAckHeader(NDR_LOCAL_DATA_REPRESENTATION,
                                            RPC_MAX_PACKET_SIZE,
                                            RPC_MAX_PACKET_SIZE,
                                            conn->server_binding->Assoc->assoc_group_id,
                                            conn->Endpoint, hdr->num_elements,
                                            results);
  free(results);

  if (*ack_response)
      conn->MaxTransmissionSize = hdr->max_tsize;
  else
      status = RPC_S_OUT_OF_RESOURCES;

  return status;
}

static RPC_STATUS process_bind_packet(RpcConnection *conn, RpcPktBindHdr *hdr,
                                      RPC_MESSAGE *msg,
                                      unsigned char *auth_data,
                                      ULONG auth_length)
{
    RPC_STATUS status;
    RpcPktHdr *response = NULL;
    unsigned char *auth_data_out = NULL;
    ULONG auth_length_out = 0;

    status = process_bind_packet_no_send(conn, hdr, msg, auth_data, auth_length,
                                         &response, &auth_data_out,
                                         &auth_length_out);
    if (status != RPC_S_OK)
        response = handle_bind_error(conn, status);
    if (response)
        status = RPCRT4_SendWithAuth(conn, response, NULL, 0, auth_data_out, auth_length_out);
    else
        status = ERROR_OUTOFMEMORY;
    free(response);

    return status;
}


/* the interface-specific right: a call needs it */
#define RPC_INTERFACE_ACCESS 1

/* Windows does not check an interface group's interface descriptor on calls (measured: callers it denies, owner-only
 * and READ_CONTROL-only descriptors, a Low caller below a Medium label, authenticated or not, all reach the method).
 * The check below is kept, tested, behind WINE_EXPERIMENTAL=rpcgroupsd. */
static BOOL group_call_check_enabled(void)
{
    return __wine_experimental_enabled(L"rpcgroupsd");
}

/* What Windows does check, at activation: the descriptor's owner must be one the server could set (its user, or a
 * group it may own) and its label no higher than the server's integrity; otherwise activation fails with
 * ERROR_OUTOFMEMORY (measured). */
static BOOL group_sd_settable(PSECURITY_DESCRIPTOR sd)
{
    BYTE user_buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    BYTE label_buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    TOKEN_USER *user = (TOKEN_USER *)user_buffer;
    TOKEN_MANDATORY_LABEL *label = (TOKEN_MANDATORY_LABEL *)label_buffer;
    TOKEN_GROUPS *groups = NULL;
    BOOL ok = FALSE, owner_ok, present, defaulted;
    DWORD size, i, integrity;
    HANDLE token;
    PSID owner;
    PACL sacl;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) &&
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return FALSE;
    if (!GetSecurityDescriptorOwner(sd, &owner, &defaulted) || !owner ||
        !GetTokenInformation(token, TokenUser, user_buffer, sizeof(user_buffer), &size) ||
        !GetTokenInformation(token, TokenIntegrityLevel, label_buffer, sizeof(label_buffer), &size) ||
        !*GetSidSubAuthorityCount(label->Label.Sid))
        goto done;
    if (!(owner_ok = EqualSid(owner, user->User.Sid)))
    {
        GetTokenInformation(token, TokenGroups, NULL, 0, &size);
        if (!(groups = malloc(size)) || !GetTokenInformation(token, TokenGroups, groups, size, &size)) goto done;
        for (i = 0; i < groups->GroupCount && !owner_ok; i++)
            owner_ok = (groups->Groups[i].Attributes & SE_GROUP_OWNER) && EqualSid(owner, groups->Groups[i].Sid);
        if (!owner_ok) goto done;
    }
    integrity = *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1);
    if (!GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted)) goto done;
    if (present && sacl)
    {
        for (i = 0; i < sacl->AceCount; i++)
        {
            SYSTEM_MANDATORY_LABEL_ACE *ace;
            PSID sid;

            if (!GetAce(sacl, i, (void **)&ace)) goto done;
            if (ace->Header.AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE) continue;
            sid = &ace->SidStart;
            if (!*GetSidSubAuthorityCount(sid) ||
                *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1) > integrity)
                goto done;
        }
    }
    ok = TRUE;
done:
    free(groups);
    CloseHandle(token);
    return ok;
}

/* A mandatory label in the descriptor's SACL is applied by AccessCheck itself (the server's access check, with the
 * mapping given). A descriptor without one counts as Medium with no-write-up, as an unlabelled object does on
 * Windows: a caller below Medium loses the write rights, applied the way the server applies a no-write-up label. */
static DWORD group_apply_default_label(PSECURITY_DESCRIPTOR sd, HANDLE token, DWORD granted,
                                       const GENERIC_MAPPING *mapping)
{
    BYTE buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    TOKEN_MANDATORY_LABEL *label = (TOKEN_MANDATORY_LABEL *)buffer;
    BOOL present, defaulted;
    DWORD size, i;
    PACL sacl;

    if (!GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted)) return 0;
    if (present && sacl)
    {
        for (i = 0; i < sacl->AceCount; i++)
        {
            ACE_HEADER *ace;

            if (!GetAce(sacl, i, (void **)&ace)) return 0;
            /* an inherit-only label does not label this descriptor */
            if (ace->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE && !(ace->AceFlags & INHERIT_ONLY_ACE))
                return granted;
        }
    }
    if (!GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof(buffer), &size) ||
        !IsValidSid(label->Label.Sid) || !*GetSidSubAuthorityCount(label->Label.Sid))
        return 0;
    if (*GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1) >=
        SECURITY_MANDATORY_MEDIUM_RID)
        return granted;
    return granted & ~((mapping->GenericWrite & ~(READ_CONTROL | SYNCHRONIZE)) | WRITE_DAC | WRITE_OWNER | DELETE);
}

static BOOL group_descriptor_allows(PSECURITY_DESCRIPTOR sd, RpcConnection *conn)
{
    /* RPC interfaces add one interface-specific bit to the standard rights. */
    GENERIC_MAPPING mapping = {READ_CONTROL | RPC_INTERFACE_ACCESS, READ_CONTROL | RPC_INTERFACE_ACCESS,
                               READ_CONTROL | RPC_INTERFACE_ACCESS, STANDARD_RIGHTS_ALL | RPC_INTERFACE_ACCESS};
    PRIVILEGE_SET privileges;
    DWORD size = sizeof(privileges), granted;
    BOOL allowed = FALSE;
    HANDLE token;

    if (!(token = RPCRT4_group_get_client_token(conn))) return FALSE;
    /* only the interface right admits a call: standard rights alone (READ_CONTROL, or what an owner gets
     * implicitly) do not */
    if (AccessCheck(sd, token, MAXIMUM_ALLOWED, &mapping, &privileges, &size, &granted, &allowed) &&
        allowed)
        allowed = !!(group_apply_default_label(sd, token, granted, &mapping) & RPC_INTERFACE_ACCESS);
    else
        allowed = FALSE;
    CloseHandle(token);
    return allowed;
}

static RPC_STATUS process_request_packet(RpcConnection *conn, RpcPktRequestHdr *hdr, RPC_MESSAGE *msg)
{
  RPC_STATUS status;
  RpcPktHdr *response = NULL;
  RpcServerInterface* sif;
  RPC_DISPATCH_FUNCTION func;
  BOOL exception;
  UUID *object_uuid;
  NDR_SCONTEXT context_handle;
  void *buf = msg->Buffer;

  /* fail if the connection isn't bound with an interface */
  if (UuidIsNil(&conn->ActiveInterface.SyntaxGUID, &status)) {
    /* FIXME: should send BindNack instead */
    response = RPCRT4_BuildFaultHeader(NDR_LOCAL_DATA_REPRESENTATION,
                                       status);

    RPCRT4_Send(conn, response, NULL, 0);
    free(response);
    return RPC_S_OK;
  }

  if (hdr->common.flags & RPC_FLG_OBJECT_UUID) {
    object_uuid = (UUID*)(hdr + 1);
  } else {
    object_uuid = NULL;
  }

  sif = RPCRT4_find_interface(conn, object_uuid, &conn->ActiveInterface, NULL, TRUE);
  if (!sif) {
    WARN("interface %s no longer registered, returning fault packet\n", debugstr_guid(&conn->ActiveInterface.SyntaxGUID));
    response = RPCRT4_BuildFaultHeader(NDR_LOCAL_DATA_REPRESENTATION,
                                       NCA_S_UNK_IF);

    RPCRT4_Send(conn, response, NULL, 0);
    free(response);
    return RPC_S_OK;
  }
  msg->RpcInterfaceInformation = sif->If;
  /* copy the endpoint vector from sif to msg so that midl-generated code will use it */
  msg->ManagerEpv = sif->MgrEpv;
  if (object_uuid != NULL) {
    RPCRT4_SetBindingObject(msg->Handle, object_uuid);
  }

  /* find dispatch function */
  msg->ProcNum = hdr->opnum;
  if (sif->Flags & RPC_IF_OLE) {
    /* native ole32 always gives us a dispatch table with a single entry
    * (I assume that's a wrapper for IRpcStubBuffer::Invoke) */
    func = *sif->If->DispatchTable->DispatchTable;
  } else {
    if (msg->ProcNum >= sif->If->DispatchTable->DispatchTableCount) {
      WARN("invalid procnum (%d/%d)\n", msg->ProcNum, sif->If->DispatchTable->DispatchTableCount);
      response = RPCRT4_BuildFaultHeader(NDR_LOCAL_DATA_REPRESENTATION,
                                         NCA_S_OP_RNG_ERROR);

      RPCRT4_Send(conn, response, NULL, 0);
      free(response);
      RPCRT4_release_server_interface(sif);
      return RPC_S_OK;
    }
    func = sif->If->DispatchTable->DispatchTable[msg->ProcNum];
  }

  /* put in the drep. FIXME: is this more universally applicable?
    perhaps we should move this outward... */
  msg->DataRepresentation =
    MAKELONG( MAKEWORD(hdr->common.drep[0], hdr->common.drep[1]),
              MAKEWORD(hdr->common.drep[2], hdr->common.drep[3]));

  exception = FALSE;

  /* dispatch */
  RPCRT4_SetThreadCurrentCallOpNum(hdr->opnum);
  RPCRT4_SetThreadCurrentCallHandle(msg->Handle);
  __TRY {
    if (sif->group)
    {
      if (sif->group_sd && group_call_check_enabled() && !group_descriptor_allows(sif->group_sd, conn))
        RpcRaiseException(RPC_S_ACCESS_DENIED);
      if (sif->IfCallbackFn && !(sif->Flags & RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH) && !conn->AuthInfo)
        RpcRaiseException(RPC_S_ACCESS_DENIED);
      if (sif->IfCallbackFn && sif->IfCallbackFn(sif->If, msg->Handle))
        RpcRaiseException(RPC_S_ACCESS_DENIED);
    }
    if (func) func(msg);
  } __EXCEPT_ALL {
    WARN("exception caught with code 0x%08lx = %ld\n", GetExceptionCode(), GetExceptionCode());
    exception = TRUE;
    if (GetExceptionCode() == STATUS_ACCESS_VIOLATION)
      status = ERROR_NOACCESS;
    else
      status = GetExceptionCode();
    response = RPCRT4_BuildFaultHeader(msg->DataRepresentation,
                                       RPC2NCA_STATUS(status));
  } __ENDTRY
    RPCRT4_SetThreadCurrentCallHandle(NULL);

  /* release any unmarshalled context handles */
  while ((context_handle = RPCRT4_PopThreadContextHandle()) != NULL)
    RpcServerAssoc_ReleaseContextHandle(conn->server_binding->Assoc, context_handle, TRUE);

  if (!exception)
    response = RPCRT4_BuildResponseHeader(msg->DataRepresentation,
                                          msg->BufferLength);

  /* send response packet */
  if (response) {
    status = RPCRT4_Send(conn, response, exception ? NULL : msg->Buffer,
                         exception ? 0 : msg->BufferLength);
    free(response);
  } else
    ERR("out of memory\n");

  msg->RpcInterfaceInformation = NULL;
  RPCRT4_release_server_interface(sif);

  if (msg->Buffer == buf) buf = NULL;
  TRACE("freeing Buffer=%p\n", buf);
  I_RpcFree(buf);

  return status;
}

static RPC_STATUS process_auth3_packet(RpcConnection *conn,
                                       RpcPktCommonHdr *hdr,
                                       RPC_MESSAGE *msg,
                                       unsigned char *auth_data,
                                       ULONG auth_length)
{
    RPC_STATUS status;

    if (UuidIsNil(&conn->ActiveInterface.SyntaxGUID, &status) ||
        !auth_length || msg->BufferLength != 0)
        status = RPC_S_PROTOCOL_ERROR;
    else
    {
        status = RPCRT4_ServerConnectionAuth(conn, FALSE,
                                             (RpcAuthVerifier *)auth_data,
                                             auth_length, NULL, NULL);
    }

    /* FIXME: client doesn't expect a response to this message so must store
     * status in connection so that fault packet can be returned when next
     * packet is received */

    return RPC_S_OK;
}

static void RPCRT4_process_packet(RpcConnection* conn, RpcPktHdr* hdr,
                                  RPC_MESSAGE* msg, unsigned char *auth_data,
                                  ULONG auth_length)
{
  msg->Handle = (RPC_BINDING_HANDLE)conn->server_binding;

  switch (hdr->common.ptype) {
    case PKT_BIND:
      TRACE("got bind packet\n");
      process_bind_packet(conn, &hdr->bind, msg, auth_data, auth_length);
      break;

    case PKT_REQUEST:
      TRACE("got request packet\n");
      process_request_packet(conn, &hdr->request, msg);
      break;

    case PKT_AUTH3:
      TRACE("got auth3 packet\n");
      process_auth3_packet(conn, &hdr->common, msg, auth_data, auth_length);
      break;
    default:
      FIXME("unhandled packet type %u\n", hdr->common.ptype);
      break;
  }

  /* clean up */
  I_RpcFree(msg->Buffer);
  free(hdr);
  free(msg);
  free(auth_data);
}

static DWORD CALLBACK RPCRT4_worker_thread(LPVOID the_arg)
{
  RpcPacket *pkt = the_arg;
  RPCRT4_process_packet(pkt->conn, pkt->hdr, pkt->msg, pkt->auth_data,
                        pkt->auth_length);
  RPCRT4_ReleaseConnection(pkt->conn);
  free(pkt);
  return 0;
}

static DWORD CALLBACK RPCRT4_io_thread(LPVOID the_arg)
{
  RpcConnection* conn = the_arg;
  RpcPktHdr *hdr;
  RPC_MESSAGE *msg;
  RPC_STATUS status;
  RpcPacket *packet;
  unsigned char *auth_data;
  ULONG auth_length;

  TRACE("(%p)\n", conn);
  SetThreadDescription(GetCurrentThread(), L"wine_rpcrt4_io");

  for (;;) {
    msg = calloc(1, sizeof(RPC_MESSAGE));
    if (!msg) break;

    status = RPCRT4_ReceiveWithAuth(conn, &hdr, msg, &auth_data, &auth_length);
    if (status != RPC_S_OK) {
      WARN("receive failed with error %lx\n", status);
      free(msg);
      break;
    }

    switch (hdr->common.ptype) {
    case PKT_BIND:
      TRACE("got bind packet\n");

      status = process_bind_packet(conn, &hdr->bind, msg, auth_data,
                                   auth_length);
      break;

    case PKT_REQUEST:
      TRACE("got request packet\n");

      packet = malloc(sizeof(RpcPacket));
      if (!packet) {
        I_RpcFree(msg->Buffer);
        free(hdr);
        free(msg);
        free(auth_data);
        goto exit;
      }
      packet->conn = RPCRT4_GrabConnection( conn );
      packet->hdr = hdr;
      packet->msg = msg;
      packet->auth_data = auth_data;
      packet->auth_length = auth_length;
      if (!QueueUserWorkItem(RPCRT4_worker_thread, packet, WT_EXECUTELONGFUNCTION)) {
        ERR("couldn't queue work item for worker thread, error was %ld\n", GetLastError());
        RPCRT4_ReleaseConnection(packet->conn);
        free(packet);
        status = RPC_S_OUT_OF_RESOURCES;
      } else {
        continue;
      }
      break;

    case PKT_AUTH3:
      TRACE("got auth3 packet\n");

      status = process_auth3_packet(conn, &hdr->common, msg, auth_data,
                                    auth_length);
      break;
    default:
      FIXME("unhandled packet type %u\n", hdr->common.ptype);
      break;
    }

    I_RpcFree(msg->Buffer);
    free(hdr);
    free(msg);
    free(auth_data);

    if (status != RPC_S_OK) {
      WARN("processing packet failed with error %lu\n", status);
      break;
    }
  }
exit:
  RPCRT4_ReleaseConnection(conn);
  return 0;
}

void RPCRT4_new_client(RpcConnection* conn)
{
  HANDLE thread = CreateThread(NULL, 0, RPCRT4_io_thread, conn, 0, NULL);
  if (!thread) {
    DWORD err = GetLastError();
    ERR("failed to create thread, error=%08lx\n", err);
    RPCRT4_ReleaseConnection(conn);
  }
  /* we could set conn->thread, but then we'd have to make the io_thread wait
   * for that, otherwise the thread might finish, destroy the connection, and
   * free the memory we'd write to before we did, causing crashes and stuff -
   * so let's implement that later, when we really need conn->thread */

  CloseHandle( thread );
}

static DWORD CALLBACK RPCRT4_server_thread(LPVOID the_arg)
{
  int res;
  unsigned int count;
  void *objs = NULL;
  RpcServerProtseq* cps = the_arg;
  RpcConnection* conn;
  BOOL set_ready_event = FALSE;

  TRACE("(the_arg == ^%p)\n", the_arg);
  SetThreadDescription(GetCurrentThread(), L"wine_rpcrt4_server");

  for (;;) {
    objs = cps->ops->get_wait_array(cps, objs, &count);

    if (set_ready_event)
    {
        /* signal to function that changed state that we are now sync'ed */
        SetEvent(cps->server_ready_event);
        set_ready_event = FALSE;
    }

    /* start waiting */
    res = cps->ops->wait_for_new_connection(cps, count, objs);

    if (res == -1 || (res == 0 && (cps->group ?
        InterlockedCompareExchange(&cps->stopping, 0, 0) : !std_listen)))
    {
      /* cleanup */
      cps->ops->free_wait_array(cps, objs);
      break;
    }
    else if (res == 0)
      set_ready_event = TRUE;
  }

  TRACE("closing connections\n");

  EnterCriticalSection(&cps->cs);
  LIST_FOR_EACH_ENTRY(conn, &cps->listeners, RpcConnection, protseq_entry)
    RPCRT4_CloseConnection(conn);
  LIST_FOR_EACH_ENTRY(conn, &cps->connections, RpcConnection, protseq_entry)
  {
    RPCRT4_GrabConnection(conn);
    rpcrt4_conn_close_read(conn);
  }
  LeaveCriticalSection(&cps->cs);

  if (res == 0 && (cps->group || !std_listen))
      SetEvent(cps->server_ready_event);

  TRACE("waiting for active connections to close\n");

  EnterCriticalSection(&cps->cs);
  while (!list_empty(&cps->connections))
  {
    conn = LIST_ENTRY(list_head(&cps->connections), RpcConnection, protseq_entry);
    LeaveCriticalSection(&cps->cs);
    rpcrt4_conn_release_and_wait(conn);
    EnterCriticalSection(&cps->cs);
  }
  LeaveCriticalSection(&cps->cs);

  EnterCriticalSection(&listen_cs);
  if (!cps->group)
  {
    CloseHandle(cps->server_thread);
    cps->server_thread = NULL;
  }
  LeaveCriticalSection(&listen_cs);
  TRACE("done\n");
  return 0;
}

/* tells the server thread that the state has changed and waits for it to
 * make the changes */
static void RPCRT4_sync_with_server_thread(RpcServerProtseq *ps)
{
  /* make sure we are the only thread sync'ing the server state, otherwise
   * there is a race with the server thread setting an older state and setting
   * the server_ready_event when the new state hasn't yet been applied */
  WaitForSingleObject(ps->mgr_mutex, INFINITE);

  ps->ops->signal_state_changed(ps);

  /* wait for server thread to make the requested changes before returning */
  WaitForSingleObject(ps->server_ready_event, INFINITE);

  ReleaseMutex(ps->mgr_mutex);
}

static RPC_STATUS RPCRT4_start_listen_protseq(RpcServerProtseq *ps, BOOL auto_listen)
{
  RPC_STATUS status = RPC_S_OK;

  EnterCriticalSection(&listen_cs);
  if (ps->server_thread) goto done;

  if (!ps->mgr_mutex) ps->mgr_mutex = CreateMutexW(NULL, FALSE, NULL);
  if (!ps->server_ready_event) ps->server_ready_event = CreateEventW(NULL, FALSE, FALSE, NULL);
  if (!ps->mgr_mutex || !ps->server_ready_event)
  {
    status = RPC_S_OUT_OF_RESOURCES;
    goto done;
  }
  ps->server_thread = CreateThread(NULL, 0, RPCRT4_server_thread, ps, 0, NULL);
  if (!ps->server_thread)
    status = RPC_S_OUT_OF_RESOURCES;

done:
  LeaveCriticalSection(&listen_cs);
  return status;
}

static RPC_STATUS RPCRT4_start_listen(BOOL auto_listen)
{
  RPC_STATUS status = RPC_S_ALREADY_LISTENING;
  RpcServerProtseq *cps;

  TRACE("\n");

  EnterCriticalSection(&listen_cs);
  if (auto_listen || !listen_done_event)
  {
    status = RPC_S_OK;
    if(!auto_listen)
      listen_done_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (++listen_count == 1)
      std_listen = TRUE;
  }
  LeaveCriticalSection(&listen_cs);
  if (status) return status;

  if (std_listen)
  {
    EnterCriticalSection(&server_cs);
    LIST_FOR_EACH_ENTRY(cps, &protseqs, RpcServerProtseq, entry)
    {
      status = RPCRT4_start_listen_protseq(cps, TRUE);
      if (status != RPC_S_OK)
        break;
      
      /* make sure server is actually listening on the interface before
       * returning */
      RPCRT4_sync_with_server_thread(cps);
    }
    LeaveCriticalSection(&server_cs);
  }

  return status;
}

static RPC_STATUS RPCRT4_stop_listen(BOOL auto_listen)
{
  BOOL stop_listen = FALSE;
  RPC_STATUS status = RPC_S_OK;

  EnterCriticalSection(&listen_cs);
  if (!std_listen && (auto_listen || !listen_done_event))
  {
    status = RPC_S_NOT_LISTENING;
  }
  else
  {
    stop_listen = listen_count != 0 && --listen_count == 0;
    assert(listen_count >= 0);
    if (stop_listen)
      std_listen = FALSE;
  }
  LeaveCriticalSection(&listen_cs);

  if (status) return status;

  if (stop_listen) {
    RpcServerProtseq *cps;
    EnterCriticalSection(&server_cs);
    LIST_FOR_EACH_ENTRY(cps, &protseqs, RpcServerProtseq, entry)
      RPCRT4_sync_with_server_thread(cps);
    LeaveCriticalSection(&server_cs);
  }

  if (!auto_listen)
  {
      EnterCriticalSection(&listen_cs);
      SetEvent( listen_done_event );
      LeaveCriticalSection(&listen_cs);
  }
  return RPC_S_OK;
}

static BOOL RPCRT4_protseq_is_endpoint_registered(RpcServerProtseq *protseq, const char *endpoint)
{
  RpcConnection *conn;
  BOOL registered = FALSE;
  EnterCriticalSection(&protseq->cs);
  LIST_FOR_EACH_ENTRY(conn, &protseq->listeners, RpcConnection, protseq_entry) {
    if (!endpoint || !strcmp(endpoint, conn->Endpoint)) {
      registered = TRUE;
      break;
    }
  }
  LeaveCriticalSection(&protseq->cs);
  return registered;
}

/* an endpoint already in use keeps the descriptor it was opened with */
static RPC_STATUS RPCRT4_use_protseq(RpcServerProtseq* ps, const char *endpoint, PSECURITY_DESCRIPTOR source)
{
  PSECURITY_DESCRIPTOR sd;
  RPC_STATUS status;

  EnterCriticalSection(&ps->cs);

  if (RPCRT4_protseq_is_endpoint_registered(ps, endpoint))
    status = RPC_S_OK;
  else if (!(status = make_endpoint_sd(ps->Protseq, source, &sd)))
    status = ps->ops->open_endpoint(ps, endpoint, sd);

  LeaveCriticalSection(&ps->cs);

  if (status != RPC_S_OK)
    return status;

  if (std_listen)
  {
    status = RPCRT4_start_listen_protseq(ps, FALSE);
    if (status == RPC_S_OK)
      RPCRT4_sync_with_server_thread(ps);
  }

  return status;
}

/***********************************************************************
 *             RpcServerInqBindings (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerInqBindings( RPC_BINDING_VECTOR** BindingVector )
{
  RPC_STATUS status;
  DWORD count;
  RpcServerProtseq* ps;
  RpcConnection* conn;

  if (BindingVector)
    TRACE("(*BindingVector == ^%p)\n", *BindingVector);
  else
    ERR("(BindingVector == NULL!!?)\n");

  EnterCriticalSection(&server_cs);
  /* count connections */
  count = 0;
  LIST_FOR_EACH_ENTRY(ps, &protseqs, RpcServerProtseq, entry) {
    EnterCriticalSection(&ps->cs);
    LIST_FOR_EACH_ENTRY(conn, &ps->listeners, RpcConnection, protseq_entry)
      count++;
    LeaveCriticalSection(&ps->cs);
  }
  if (count) {
    /* export bindings */
    *BindingVector = malloc(sizeof(RPC_BINDING_VECTOR) + sizeof(RPC_BINDING_HANDLE) * (count - 1));
    (*BindingVector)->Count = count;
    count = 0;
    LIST_FOR_EACH_ENTRY(ps, &protseqs, RpcServerProtseq, entry) {
      EnterCriticalSection(&ps->cs);
      LIST_FOR_EACH_ENTRY(conn, &ps->listeners, RpcConnection, protseq_entry) {
       RPCRT4_MakeBinding((RpcBinding**)&(*BindingVector)->BindingH[count],
                          conn);
       count++;
      }
      LeaveCriticalSection(&ps->cs);
    }
    status = RPC_S_OK;
  } else {
    *BindingVector = NULL;
    status = RPC_S_NO_BINDINGS;
  }
  LeaveCriticalSection(&server_cs);
  return status;
}

/***********************************************************************
 *             RpcServerUseProtseqEpA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerUseProtseqEpA( RPC_CSTR Protseq, UINT MaxCalls, RPC_CSTR Endpoint, LPVOID SecurityDescriptor )
{
  RPC_POLICY policy;
  
  TRACE( "(%s,%u,%s,%p)\n", Protseq, MaxCalls, Endpoint, SecurityDescriptor );
  
  /* This should provide the default behaviour */
  policy.Length        = sizeof( policy );
  policy.EndpointFlags = 0;
  policy.NICFlags      = 0;
  
  return RpcServerUseProtseqEpExA( Protseq, MaxCalls, Endpoint, SecurityDescriptor, &policy );
}

/***********************************************************************
 *             RpcServerUseProtseqEpW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerUseProtseqEpW( RPC_WSTR Protseq, UINT MaxCalls, RPC_WSTR Endpoint, LPVOID SecurityDescriptor )
{
  RPC_POLICY policy;
  
  TRACE( "(%s,%u,%s,%p)\n", debugstr_w( Protseq ), MaxCalls, debugstr_w( Endpoint ), SecurityDescriptor );
  
  /* This should provide the default behaviour */
  policy.Length        = sizeof( policy );
  policy.EndpointFlags = 0;
  policy.NICFlags      = 0;
  
  return RpcServerUseProtseqEpExW( Protseq, MaxCalls, Endpoint, SecurityDescriptor, &policy );
}

/***********************************************************************
 *             alloc_serverprotoseq (internal)
 *
 * The caller must have exclusive access to the list.
 */
static RPC_STATUS alloc_serverprotoseq(UINT MaxCalls, const char *Protseq, struct list *list,
                                      RpcServerProtseq **ps)
{
  const struct protseq_ops *ops = rpcrt4_get_protseq_ops(Protseq);

  if (!ops)
  {
    FIXME("protseq %s not supported\n", debugstr_a(Protseq));
    return RPC_S_PROTSEQ_NOT_SUPPORTED;
  }

  *ps = ops->alloc();
  if (!*ps)
    return RPC_S_OUT_OF_RESOURCES;
  (*ps)->MaxCalls = MaxCalls;
  if (!((*ps)->Protseq = strdup(Protseq)))
  {
    free(*ps);
    return RPC_S_OUT_OF_MEMORY;
  }
  (*ps)->ops = ops;
  list_init(&(*ps)->listeners);
  list_init(&(*ps)->connections);
  InitializeCriticalSectionEx(&(*ps)->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO);
  (*ps)->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": RpcServerProtseq.cs");

  list_add_tail(list, &(*ps)->entry);

  TRACE("new protseq %p created for %s\n", *ps, Protseq);

  return RPC_S_OK;
}

/* The caller must have exclusive access to the list. */
static void destroy_serverprotoseq(RpcServerProtseq *ps)
{
    free(ps->Protseq);
    ps->cs.DebugInfo->Spare[0] = 0;
    DeleteCriticalSection(&ps->cs);
    CloseHandle(ps->mgr_mutex);
    CloseHandle(ps->server_ready_event);
    list_remove(&ps->entry);
    free(ps);
}

static void rpc_group_stop(struct rpc_interface_group *group)
{
    RpcServerProtseq *ps, *next;
    RpcServerInterface *iface, *next_iface;
    RpcConnection *conn;

    while (group->mapped_interfaces)
    {
        RPC_INTERFACE_TEMPLATEW *item = &group->interfaces[--group->mapped_interfaces];
        ULONG i;

        /* Delete each endpoint separately so a missing entry cannot block the rest. */
        for (i = 0; i < group->bindings->Count; ++i)
        {
            RPC_BINDING_VECTOR endpoint = {1, {group->bindings->BindingH[i]}};
            RPC_STATUS status = RpcEpUnregister(item->IfSpec, &endpoint, item->UuidVector);

            if (status != RPC_S_OK && status != EPT_S_NOT_REGISTERED)
                WARN("Could not unregister interface group endpoint, status %ld.\n", status);
        }
    }
    if (group->bindings) RpcBindingVectorFree(&group->bindings);

    LIST_FOR_EACH_ENTRY_SAFE(ps, next, &group->protseqs, RpcServerProtseq, entry)
    {
        if (ps->server_thread)
        {
            InterlockedExchange(&ps->stopping, TRUE);
            ps->ops->signal_state_changed(ps);
            WaitForSingleObject(ps->server_thread, INFINITE);
            CloseHandle(ps->server_thread);
        }
        while (!list_empty(&ps->listeners))
        {
            conn = LIST_ENTRY(list_head(&ps->listeners), RpcConnection, protseq_entry);
            RPCRT4_ReleaseConnection(conn);
        }
        destroy_serverprotoseq(ps);
    }
    LIST_FOR_EACH_ENTRY_SAFE(iface, next_iface, &group->registrations, RpcServerInterface, entry)
    {
        list_remove(&iface->entry);
        free(iface);
    }
}

/* An ncalrpc endpoint is an ALPC port on Windows and a named pipe in Wine. In the endpoint's descriptor (our own
 * copy), the port's connect right (1) also grants the pipe rights an ncalrpc client opens with, and so do the generic
 * rights whose port mapping includes it (read, write, all), so that the descriptor admits and refuses the callers it
 * does on Windows (measured: 1, GENERIC_READ and GENERIC_READ | GENERIC_WRITE connect; READ_CONTROL alone does not).
 * A port has no instances and nobody but its owner changes it, while a pipe does: an allow ACE's generic rights are
 * mapped to file rights and lose FILE_CREATE_PIPE_INSTANCE, WRITE_DAC and WRITE_OWNER, except the creator's (its own
 * SID or OWNER RIGHTS). Otherwise "Everyone: all", common for an ALPC port, would let any process add an instance,
 * take the next client and impersonate it, or rewrite the descriptor to that end. The creator adds instances as a
 * pipe's creator (named_pipe.c) and, as owner, keeps changing the descriptor. The SACL's label loses its no-write-up
 * (below). */
static void endpoint_sd_to_pipe(PSECURITY_DESCRIPTOR sd, PSID creator)
{
    static const DWORD creator_only = FILE_CREATE_PIPE_INSTANCE | WRITE_DAC | WRITE_OWNER;
    static GENERIC_MAPPING file_mapping = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE,
                                            FILE_ALL_ACCESS };
    BYTE owner_rights[SECURITY_MAX_SID_SIZE] = {0};
    DWORD i, size = sizeof(owner_rights);
    BOOL present, defaulted;
    PACL dacl;

    if (!sd || !GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) || !present || !dacl) return;
    CreateWellKnownSid(WinCreatorOwnerRightsSid, NULL, owner_rights, &size);
    for (i = 0; i < dacl->AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *ace;
        DWORD mask;

        if (!GetAce(dacl, i, (void **)&ace)) return;
        if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE && ace->Header.AceType != ACCESS_DENIED_ACE_TYPE) continue;
        mask = ace->Mask;
        if (mask & (1 | GENERIC_READ | GENERIC_WRITE | GENERIC_ALL))
            mask |= FILE_GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES;
        if (ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE)
        {
            PSID sid = &ace->SidStart;

            MapGenericMask(&mask, &file_mapping);
            mask &= ~(GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL);
            if (!(creator && EqualSid(sid, creator)) && !EqualSid(sid, (PSID)owner_rights)) mask &= ~creator_only;
        }
        ace->Mask = mask;
    }
    /* B166: a no-write-up label does not keep a caller of lower integrity from connecting to the port (measured:
     * a Low process connects to an endpoint labelled Medium no-write-up), while on the pipe it would refuse the
     * write data a client opens with. A label of no policy but that one goes (an empty policy counts as
     * no-write-up), another loses that bit. */
    if (!GetSecurityDescriptorSacl(sd, &present, &dacl, &defaulted) || !present || !dacl) return;
    for (i = dacl->AceCount; i-- > 0;)
    {
        SYSTEM_MANDATORY_LABEL_ACE *ace;

        if (!GetAce(dacl, i, (void **)&ace)) return;
        if (ace->Header.AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE) continue;
        if (ace->Mask & ~SYSTEM_MANDATORY_LABEL_NO_WRITE_UP) ace->Mask &= ~SYSTEM_MANDATORY_LABEL_NO_WRITE_UP;
        else DeleteAce(dacl, i);
    }
}

/* The descriptor of an endpoint's pipe instances (B167), a malloc'd copy, NULL for a TCP endpoint. The caller's
 * descriptor as given (ncacn_np) or with the port rights mapped (ncalrpc); without one, the one Windows' runtime
 * gives an ncacn_np endpoint (measured): Everyone and Anonymous 0x12019b (read and write, not FILE_APPEND_DATA, so
 * nobody else adds instances), the creator full access. An ncalrpc endpoint gets it too: on Windows any caller
 * connects to one without a descriptor, and 0x12019b holds the rights an ncalrpc client opens with. The creator is the
 * user of the thread's token when it impersonates, else of the process's (unmeasured which Windows takes). */
static RPC_STATUS make_endpoint_sd(const char *protseq, PSECURITY_DESCRIPTOR source, PSECURITY_DESCRIPTOR *sd)
{
    BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PSECURITY_DESCRIPTOR built;
    WCHAR sddl[160], *user;
    RPC_STATUS status;
    HANDLE token;
    DWORD size;
    BOOL ok;

    *sd = NULL;
    if (strcmp(protseq, "ncalrpc") && strcmp(protseq, "ncacn_np")) return RPC_S_OK;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) &&
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return GetLastError();
    ok = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size);
    status = ok ? RPC_S_OK : GetLastError();
    CloseHandle(token);
    if (!ok) return status;
    if (source)
    {
        if ((status = copy_group_sd(source, sd))) return status;
        if (!strcmp(protseq, "ncalrpc")) endpoint_sd_to_pipe(*sd, ((TOKEN_USER *)buffer)->User.Sid);
        return RPC_S_OK;
    }
    if (!ConvertSidToStringSidW(((TOKEN_USER *)buffer)->User.Sid, &user)) return GetLastError();
    swprintf(sddl, ARRAY_SIZE(sddl), L"D:(A;;0x12019b;;;WD)(A;;0x12019b;;;AN)(A;;FA;;;%s)", user);
    LocalFree(user);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &built, NULL))
        return GetLastError();
    status = copy_group_sd(built, sd);
    LocalFree(built);
    return status;
}

static RPC_STATUS rpc_group_start(struct rpc_interface_group *group)
{
    static const WCHAR local_protseq[] = L"ncalrpc";
    RpcServerProtseq *ps;
    RpcServerInterface *iface;
    RPC_STATUS status;
    char *endpoint;
    ULONG i;
    size_t size;

    /* The group listener currently supports local endpoints and no idle timer. */
    if (group->idle_period != INFINITE)
    {
        FIXME("Idle notification for interface groups is unsupported.\n");
        return RPC_S_CANNOT_SUPPORT;
    }
    for (i = 0; i < group->interface_count; ++i)
    {
        RPC_INTERFACE_TEMPLATEW *item = &group->interfaces[i];
        RPC_SERVER_INTERFACE *spec = item->IfSpec;

        if (item->Flags & ~(RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY |
                            RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH | RPC_IF_SEC_NO_CACHE))
        {
            FIXME("Unsupported interface group flags %#x.\n", item->Flags);
            return RPC_S_CANNOT_SUPPORT;
        }
        if (!spec->DispatchTable) return RPC_S_INVALID_ARG;
        if (item->SecurityDescriptor && !group_sd_settable(item->SecurityDescriptor)) return ERROR_OUTOFMEMORY;
        if (!(iface = calloc(1, sizeof(*iface)))) return RPC_S_OUT_OF_MEMORY;
        iface->group = group;
        iface->If = spec;
        if (item->MgrTypeUuid) iface->MgrTypeUuid = *item->MgrTypeUuid;
        iface->MgrEpv = item->MgrEpv ? item->MgrEpv : spec->DefaultManagerEpv;
        iface->Flags = item->Flags | RPC_IF_AUTOLISTEN;
        iface->MaxCalls = item->MaxCalls;
        iface->MaxRpcSize = item->MaxRpcSize;
        iface->IfCallbackFn = item->IfCallback;
        iface->group_sd = item->SecurityDescriptor;
        list_add_tail(&group->registrations, &iface->entry);
    }
    if (__builtin_mul_overflow(group->endpoint_count, sizeof(RPC_BINDING_HANDLE), &size) ||
        __builtin_add_overflow(size, offsetof(RPC_BINDING_VECTOR, BindingH), &size) ||
        !(group->bindings = calloc(1, size))) return RPC_S_OUT_OF_MEMORY;
    for (i = 0; i < group->endpoint_count; ++i)
    {
        RPC_ENDPOINT_TEMPLATEW *item = &group->endpoints[i];
        RpcConnection *listener;
        RPC_CSTR string;

        if (wcscmp(item->ProtSeq, local_protseq)) return RPC_S_PROTSEQ_NOT_SUPPORTED;
        endpoint = RPCRT4_strdupWtoA(item->Endpoint);
        if (item->Endpoint && !endpoint) return RPC_S_OUT_OF_MEMORY;
        status = alloc_serverprotoseq(item->Backlog, "ncalrpc", &group->protseqs, &ps);
        if (!status)
        {
            PSECURITY_DESCRIPTOR sd;

            ps->group = group;
            if (!(status = make_endpoint_sd("ncalrpc", item->SecurityDescriptor, &sd)))
                status = ps->ops->open_endpoint(ps, endpoint, sd);
        }
        free(endpoint);
        if (status) return status;

        listener = LIST_ENTRY(list_head(&ps->listeners), RpcConnection, protseq_entry);
        status = RpcStringBindingComposeA(NULL, (RPC_CSTR)ps->Protseq, NULL,
                                          (RPC_CSTR)listener->Endpoint, NULL, &string);
        if (status) return status;
        status = RpcBindingFromStringBindingA(string, &group->bindings->BindingH[i]);
        RpcStringFreeA(&string);
        if (status) return status;
        group->bindings->Count++;
    }
    LIST_FOR_EACH_ENTRY(ps, &group->protseqs, RpcServerProtseq, entry)
    {
        HANDLE events[2];

        if ((status = RPCRT4_start_listen_protseq(ps, TRUE))) return status;
        events[0] = ps->server_thread;
        events[1] = ps->server_ready_event;
        ps->ops->signal_state_changed(ps);
        if (WaitForMultipleObjects(ARRAY_SIZE(events), events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
            return RPC_S_CANT_CREATE_ENDPOINT;
    }
    for (i = 0; i < group->interface_count; ++i)
    {
        RPC_INTERFACE_TEMPLATEW *item = &group->interfaces[i];

        group->mapped_interfaces++;
        status = RpcEpRegisterW(item->IfSpec, group->bindings, item->UuidVector, item->Annotation);
        if (status) return status;
    }
    return RPC_S_OK;
}

/***********************************************************************
 *             RpcServerInterfaceGroupActivate (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerInterfaceGroupActivate(RPC_INTERFACE_GROUP handle)
{
    struct rpc_interface_group *group;
    RPC_STATUS status;

    TRACE("%p\n", handle);
    EnterCriticalSection(&server_cs);
    LIST_FOR_EACH_ENTRY(group, &server_interface_groups, struct rpc_interface_group, entry)
    {
        if (group != handle) continue;
        if (group->busy || group->active)
        {
            status = group->busy ? RPC_S_CALL_IN_PROGRESS : RPC_S_ALREADY_LISTENING;
            LeaveCriticalSection(&server_cs);
            return status;
        }
        group->busy = TRUE;
        LeaveCriticalSection(&server_cs);
        status = rpc_group_start(group);
        if (status) rpc_group_stop(group);
        EnterCriticalSection(&server_cs);
        group->active = !status;
        group->busy = FALSE;
        LeaveCriticalSection(&server_cs);
        return status;
    }
    LeaveCriticalSection(&server_cs);
    return RPC_S_INVALID_ARG;
}

/* Finds a given protseq or creates a new one if one doesn't already exist */
static RPC_STATUS RPCRT4_get_or_create_serverprotseq(UINT MaxCalls, const char *Protseq, RpcServerProtseq **ps)
{
    RPC_STATUS status;
    RpcServerProtseq *cps;

    EnterCriticalSection(&server_cs);

    LIST_FOR_EACH_ENTRY(cps, &protseqs, RpcServerProtseq, entry)
        if (!strcmp(cps->Protseq, Protseq))
        {
            TRACE("found existing protseq object for %s\n", Protseq);
            *ps = cps;
            LeaveCriticalSection(&server_cs);
            return S_OK;
        }

    status = alloc_serverprotoseq(MaxCalls, Protseq, &protseqs, ps);

    LeaveCriticalSection(&server_cs);

    return status;
}

/***********************************************************************
 *             RpcServerUseProtseqEpExA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerUseProtseqEpExA( RPC_CSTR Protseq, UINT MaxCalls, RPC_CSTR Endpoint, LPVOID SecurityDescriptor,
                                            PRPC_POLICY lpPolicy )
{
  RpcServerProtseq* ps;
  RPC_STATUS status;

  TRACE("(%s,%u,%s,%p,{%u,%lu,%lu})\n", debugstr_a((const char *)Protseq),
       MaxCalls, debugstr_a((const char *)Endpoint), SecurityDescriptor,
       lpPolicy->Length, lpPolicy->EndpointFlags, lpPolicy->NICFlags );

  status = RPCRT4_get_or_create_serverprotseq(MaxCalls, (const char *)Protseq, &ps);
  if (status != RPC_S_OK)
    return status;

  return RPCRT4_use_protseq(ps, (const char *)Endpoint, SecurityDescriptor);
}

/***********************************************************************
 *             RpcServerUseProtseqEpExW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerUseProtseqEpExW( RPC_WSTR Protseq, UINT MaxCalls, RPC_WSTR Endpoint, LPVOID SecurityDescriptor,
                                            PRPC_POLICY lpPolicy )
{
  RpcServerProtseq* ps;
  RPC_STATUS status;
  LPSTR ProtseqA;
  LPSTR EndpointA;

  TRACE("(%s,%u,%s,%p,{%u,%lu,%lu})\n", debugstr_w( Protseq ), MaxCalls,
       debugstr_w( Endpoint ), SecurityDescriptor,
       lpPolicy->Length, lpPolicy->EndpointFlags, lpPolicy->NICFlags );

  ProtseqA = RPCRT4_strdupWtoA(Protseq);
  status = RPCRT4_get_or_create_serverprotseq(MaxCalls, ProtseqA, &ps);
  free(ProtseqA);
  if (status != RPC_S_OK)
    return status;

  EndpointA = RPCRT4_strdupWtoA(Endpoint);
  status = RPCRT4_use_protseq(ps, EndpointA, SecurityDescriptor);
  free(EndpointA);
  return status;
}

/***********************************************************************
 *             RpcServerUseProtseqA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerUseProtseqA(RPC_CSTR Protseq, unsigned int MaxCalls, void *SecurityDescriptor)
{
  RPC_STATUS status;
  RpcServerProtseq* ps;

  TRACE("(Protseq == %s, MaxCalls == %d, SecurityDescriptor == ^%p)\n", debugstr_a((char*)Protseq), MaxCalls, SecurityDescriptor);

  status = RPCRT4_get_or_create_serverprotseq(MaxCalls, (const char *)Protseq, &ps);
  if (status != RPC_S_OK)
    return status;

  return RPCRT4_use_protseq(ps, NULL, SecurityDescriptor);
}

/***********************************************************************
 *             RpcServerUseProtseqW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerUseProtseqW(RPC_WSTR Protseq, unsigned int MaxCalls, void *SecurityDescriptor)
{
  RPC_STATUS status;
  RpcServerProtseq* ps;
  LPSTR ProtseqA;

  TRACE("Protseq == %s, MaxCalls == %d, SecurityDescriptor == ^%p)\n", debugstr_w(Protseq), MaxCalls, SecurityDescriptor);

  ProtseqA = RPCRT4_strdupWtoA(Protseq);
  status = RPCRT4_get_or_create_serverprotseq(MaxCalls, ProtseqA, &ps);
  free(ProtseqA);
  if (status != RPC_S_OK)
    return status;

  return RPCRT4_use_protseq(ps, NULL, SecurityDescriptor);
}

void RPCRT4_destroy_all_protseqs(void)
{
    RpcServerProtseq *cps, *cursor2;

    if (listen_count != 0)
        std_listen = FALSE;

    EnterCriticalSection(&server_cs);
    LIST_FOR_EACH_ENTRY_SAFE(cps, cursor2, &protseqs, RpcServerProtseq, entry)
    {
        if (listen_count != 0)
            RPCRT4_sync_with_server_thread(cps);
        destroy_serverprotoseq(cps);
    }
    LeaveCriticalSection(&server_cs);
    DeleteCriticalSection(&server_cs);
    DeleteCriticalSection(&listen_cs);
}

/***********************************************************************
 *             RpcServerRegisterIf (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerRegisterIf( RPC_IF_HANDLE IfSpec, UUID* MgrTypeUuid, RPC_MGR_EPV* MgrEpv )
{
  TRACE("(%p,%s,%p)\n", IfSpec, debugstr_guid(MgrTypeUuid), MgrEpv);
  return RpcServerRegisterIf3( IfSpec, MgrTypeUuid, MgrEpv, 0, RPC_C_LISTEN_MAX_CALLS_DEFAULT, (UINT)-1, NULL, NULL );
}

/***********************************************************************
 *             RpcServerRegisterIfEx (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerRegisterIfEx( RPC_IF_HANDLE IfSpec, UUID* MgrTypeUuid, RPC_MGR_EPV* MgrEpv,
                       UINT Flags, UINT MaxCalls, RPC_IF_CALLBACK_FN* IfCallbackFn )
{
  TRACE("(%p,%s,%p,%u,%u,%p)\n", IfSpec, debugstr_guid(MgrTypeUuid), MgrEpv, Flags, MaxCalls, IfCallbackFn);
  return RpcServerRegisterIf3( IfSpec, MgrTypeUuid, MgrEpv, Flags, MaxCalls, (UINT)-1, IfCallbackFn, NULL );
}

/***********************************************************************
 *             RpcServerRegisterIf2 (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerRegisterIf2( RPC_IF_HANDLE IfSpec, UUID* MgrTypeUuid, RPC_MGR_EPV* MgrEpv,
                      UINT Flags, UINT MaxCalls, UINT MaxRpcSize, RPC_IF_CALLBACK_FN* IfCallbackFn )
{
  return RpcServerRegisterIf3( IfSpec, MgrTypeUuid, MgrEpv, Flags, MaxCalls, MaxRpcSize, IfCallbackFn, NULL );
}

/***********************************************************************
 *             RpcServerRegisterIf3 (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerRegisterIf3( RPC_IF_HANDLE IfSpec, UUID* MgrTypeUuid, RPC_MGR_EPV* MgrEpv,
    UINT Flags, UINT MaxCalls, UINT MaxRpcSize, RPC_IF_CALLBACK_FN* IfCallbackFn, void* SecurityDescriptor)
{
  PRPC_SERVER_INTERFACE If = IfSpec;
  RpcServerInterface* sif;
  unsigned int i;

  TRACE("(%p,%s,%p,%u,%u,%u,%p,%p)\n", IfSpec, debugstr_guid(MgrTypeUuid), MgrEpv, Flags, MaxCalls,
        MaxRpcSize, IfCallbackFn, SecurityDescriptor);

  if (SecurityDescriptor)
      FIXME("Unsupported SecurityDescriptor argument.\n");

  TRACE(" interface id: %s %d.%d\n", debugstr_guid(&If->InterfaceId.SyntaxGUID),
                                     If->InterfaceId.SyntaxVersion.MajorVersion,
                                     If->InterfaceId.SyntaxVersion.MinorVersion);
  TRACE(" transfer syntax: %s %d.%d\n", debugstr_guid(&If->TransferSyntax.SyntaxGUID),
                                        If->TransferSyntax.SyntaxVersion.MajorVersion,
                                        If->TransferSyntax.SyntaxVersion.MinorVersion);
  TRACE(" dispatch table: %p\n", If->DispatchTable);
  if (If->DispatchTable) {
    TRACE("  dispatch table count: %d\n", If->DispatchTable->DispatchTableCount);
    for (i=0; i<If->DispatchTable->DispatchTableCount; i++) {
      TRACE("   entry %d: %p\n", i, If->DispatchTable->DispatchTable[i]);
    }
    TRACE("  reserved: %Id\n", If->DispatchTable->Reserved);
  }
  TRACE(" protseq endpoint count: %d\n", If->RpcProtseqEndpointCount);
  TRACE(" default manager epv: %p\n", If->DefaultManagerEpv);
  TRACE(" interpreter info: %p\n", If->InterpreterInfo);

  sif = calloc(1, sizeof(RpcServerInterface));
  sif->If           = If;
  if (MgrTypeUuid) {
    sif->MgrTypeUuid = *MgrTypeUuid;
    sif->MgrEpv       = MgrEpv;
  } else {
    memset(&sif->MgrTypeUuid, 0, sizeof(UUID));
    sif->MgrEpv       = If->DefaultManagerEpv;
  }
  sif->Flags        = Flags;
  sif->MaxCalls     = MaxCalls;
  sif->MaxRpcSize   = MaxRpcSize;
  sif->IfCallbackFn = IfCallbackFn;

  EnterCriticalSection(&server_cs);
  list_add_head(&server_interfaces, &sif->entry);
  LeaveCriticalSection(&server_cs);

  if (sif->Flags & RPC_IF_AUTOLISTEN)
      RPCRT4_start_listen(TRUE);

  return RPC_S_OK;
}

/***********************************************************************
 *             RpcServerUnregisterIf (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerUnregisterIf( RPC_IF_HANDLE IfSpec, UUID* MgrTypeUuid, UINT WaitForCallsToComplete )
{
  PRPC_SERVER_INTERFACE If = IfSpec;
  HANDLE event = NULL;
  BOOL found = FALSE;
  BOOL completed = TRUE;
  RpcServerInterface *cif;
  RPC_STATUS status;

  TRACE("(IfSpec == (RPC_IF_HANDLE)^%p (%s), MgrTypeUuid == %s, WaitForCallsToComplete == %u)\n",
    IfSpec, debugstr_guid(&If->InterfaceId.SyntaxGUID), debugstr_guid(MgrTypeUuid), WaitForCallsToComplete);

  EnterCriticalSection(&server_cs);
  LIST_FOR_EACH_ENTRY(cif, &server_interfaces, RpcServerInterface, entry) {
    if (((!IfSpec && !(cif->Flags & RPC_IF_AUTOLISTEN)) ||
        (IfSpec && !memcmp(&If->InterfaceId, &cif->If->InterfaceId, sizeof(RPC_SYNTAX_IDENTIFIER)))) &&
        UuidEqual(MgrTypeUuid, &cif->MgrTypeUuid, &status)) {
      list_remove(&cif->entry);
      TRACE("unregistering cif %p\n", cif);
      if (cif->CurrentCalls) {
        completed = FALSE;
        cif->Delete = TRUE;
        if (WaitForCallsToComplete)
          cif->CallsCompletedEvent = event = CreateEventW(NULL, FALSE, FALSE, NULL);
      }
      found = TRUE;
      break;
    }
  }
  LeaveCriticalSection(&server_cs);

  if (!found) {
    ERR("not found for object %s\n", debugstr_guid(MgrTypeUuid));
    return RPC_S_UNKNOWN_IF;
  }

  if (completed)
    free(cif);
  else if (event) {
    /* sif will be freed when the last call is completed, so be careful not to
     * touch that memory here as that could happen before we get here */
    WaitForSingleObject(event, INFINITE);
    CloseHandle(event);
  }

  return RPC_S_OK;
}

/***********************************************************************
 *             RpcServerUnregisterIfEx (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerUnregisterIfEx( RPC_IF_HANDLE IfSpec, UUID* MgrTypeUuid, int RundownContextHandles )
{
  FIXME("(IfSpec == (RPC_IF_HANDLE)^%p, MgrTypeUuid == %s, RundownContextHandles == %d): stub\n",
    IfSpec, debugstr_guid(MgrTypeUuid), RundownContextHandles);

  return RPC_S_OK;
}

/***********************************************************************
 *             RpcObjectSetType (RPCRT4.@)
 *
 * PARAMS
 *   ObjUuid  [I] "Object" UUID
 *   TypeUuid [I] "Type" UUID
 *
 * RETURNS
 *   RPC_S_OK                 The call succeeded
 *   RPC_S_INVALID_OBJECT     The provided object (nil) is not valid
 *   RPC_S_ALREADY_REGISTERED The provided object is already registered
 *
 * Maps "Object" UUIDs to "Type" UUIDs.  Passing the nil UUID as the type
 * resets the mapping for the specified object UUID to nil (the default).
 * The nil object is always associated with the nil type and cannot be
 * reassigned.  Servers can support multiple implementations on the same
 * interface by registering different end-point vectors for the different
 * types.  There's no need to call this if a server only supports the nil
 * type, as is typical.
 */
RPC_STATUS WINAPI RpcObjectSetType( UUID* ObjUuid, UUID* TypeUuid )
{
  RpcObjTypeMap *map = RpcObjTypeMaps, *prev = NULL;
  RPC_STATUS dummy;

  TRACE("(ObjUUID == %s, TypeUuid == %s).\n", debugstr_guid(ObjUuid), debugstr_guid(TypeUuid));
  if ((! ObjUuid) || UuidIsNil(ObjUuid, &dummy)) {
    /* nil uuid cannot be remapped */
    return RPC_S_INVALID_OBJECT;
  }

  /* find the mapping for this object if there is one ... */
  while (map) {
    if (! UuidCompare(ObjUuid, &map->Object, &dummy)) break;
    prev = map;
    map = map->next;
  }
  if ((! TypeUuid) || UuidIsNil(TypeUuid, &dummy)) {
    /* ... and drop it from the list */
    if (map) {
      if (prev) 
        prev->next = map->next;
      else
        RpcObjTypeMaps = map->next;
      free(map);
    }
  } else {
    /* ... , fail if we found it ... */
    if (map)
      return RPC_S_ALREADY_REGISTERED;
    /* ... otherwise create a new one and add it in. */
    map = malloc(sizeof(RpcObjTypeMap));
    map->Object = *ObjUuid;
    map->Type = *TypeUuid;
    map->next = NULL;
    if (prev)
      prev->next = map; /* prev is the last map in the linklist */
    else
      RpcObjTypeMaps = map;
  }

  return RPC_S_OK;
}

struct rpc_server_registered_auth_info
{
    struct list entry;
    USHORT auth_type;
    WCHAR *package_name;
    WCHAR *principal;
    ULONG max_token;
};

static RPC_STATUS find_security_package(ULONG auth_type, SecPkgInfoW **packages_buf, SecPkgInfoW **ret)
{
    SECURITY_STATUS sec_status;
    SecPkgInfoW *packages;
    ULONG package_count;
    ULONG i;

    sec_status = EnumerateSecurityPackagesW(&package_count, &packages);
    if (sec_status != SEC_E_OK)
    {
        ERR("EnumerateSecurityPackagesW failed with error 0x%08lx\n", sec_status);
        return RPC_S_SEC_PKG_ERROR;
    }

    for (i = 0; i < package_count; i++)
        if (packages[i].wRPCID == auth_type)
            break;

    if (i == package_count)
    {
        WARN("unsupported AuthnSvc %lu\n", auth_type);
        FreeContextBuffer(packages);
        return RPC_S_UNKNOWN_AUTHN_SERVICE;
    }

    TRACE("found package %s for service %lu\n", debugstr_w(packages[i].Name), auth_type);
    *packages_buf = packages;
    *ret = packages + i;
    return RPC_S_OK;
}

RPC_STATUS RPCRT4_ServerGetRegisteredAuthInfo(
    USHORT auth_type, CredHandle *cred, TimeStamp *exp, ULONG *max_token)
{
    RPC_STATUS status = RPC_S_UNKNOWN_AUTHN_SERVICE;
    struct rpc_server_registered_auth_info *auth_info;
    SECURITY_STATUS sec_status;

    EnterCriticalSection(&server_auth_info_cs);
    LIST_FOR_EACH_ENTRY(auth_info, &server_registered_auth_info, struct rpc_server_registered_auth_info, entry)
    {
        if (auth_info->auth_type == auth_type)
        {
            sec_status = AcquireCredentialsHandleW((SEC_WCHAR *)auth_info->principal, auth_info->package_name,
                                                   SECPKG_CRED_INBOUND, NULL, NULL, NULL, NULL,
                                                   cred, exp);
            if (sec_status != SEC_E_OK)
            {
                status = RPC_S_SEC_PKG_ERROR;
                break;
            }

            *max_token = auth_info->max_token;
            status = RPC_S_OK;
            break;
        }
    }
    LeaveCriticalSection(&server_auth_info_cs);

    return status;
}

void RPCRT4_ServerFreeAllRegisteredAuthInfo(void)
{
    struct rpc_server_registered_auth_info *auth_info, *cursor2;

    EnterCriticalSection(&server_auth_info_cs);
    LIST_FOR_EACH_ENTRY_SAFE(auth_info, cursor2, &server_registered_auth_info, struct rpc_server_registered_auth_info, entry)
    {
        free(auth_info->package_name);
        free(auth_info->principal);
        free(auth_info);
    }
    LeaveCriticalSection(&server_auth_info_cs);
    DeleteCriticalSection(&server_auth_info_cs);
}

/***********************************************************************
 *             RpcServerRegisterAuthInfoA (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerRegisterAuthInfoA( RPC_CSTR ServerPrincName, ULONG AuthnSvc, RPC_AUTH_KEY_RETRIEVAL_FN GetKeyFn,
                            LPVOID Arg )
{
    WCHAR *principal_name = NULL;
    RPC_STATUS status;

    TRACE("(%s,%lu,%p,%p)\n", ServerPrincName, AuthnSvc, GetKeyFn, Arg);

    if(ServerPrincName && !(principal_name = RPCRT4_strdupAtoW((const char*)ServerPrincName)))
        return RPC_S_OUT_OF_RESOURCES;

    status = RpcServerRegisterAuthInfoW(principal_name, AuthnSvc, GetKeyFn, Arg);

    free(principal_name);
    return status;
}

/***********************************************************************
 *             RpcServerRegisterAuthInfoW (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerRegisterAuthInfoW( RPC_WSTR ServerPrincName, ULONG AuthnSvc, RPC_AUTH_KEY_RETRIEVAL_FN GetKeyFn,
                            LPVOID Arg )
{
    struct rpc_server_registered_auth_info *auth_info;
    SecPkgInfoW *packages, *package;
    WCHAR *package_name;
    ULONG max_token;
    RPC_STATUS status;

    TRACE("(%s,%lu,%p,%p)\n", debugstr_w(ServerPrincName), AuthnSvc, GetKeyFn, Arg);

    status = find_security_package(AuthnSvc, &packages, &package);
    if (status != RPC_S_OK)
        return status;

    package_name = wcsdup(package->Name);
    max_token = package->cbMaxToken;
    FreeContextBuffer(packages);
    if (!package_name)
        return RPC_S_OUT_OF_RESOURCES;

    auth_info = calloc(1, sizeof(*auth_info));
    if (!auth_info) {
        free(package_name);
        return RPC_S_OUT_OF_RESOURCES;
    }

    if (ServerPrincName && !(auth_info->principal = wcsdup(ServerPrincName))) {
        free(package_name);
        free(auth_info);
        return RPC_S_OUT_OF_RESOURCES;
    }

    auth_info->auth_type = AuthnSvc;
    auth_info->package_name = package_name;
    auth_info->max_token = max_token;

    EnterCriticalSection(&server_auth_info_cs);
    list_add_tail(&server_registered_auth_info, &auth_info->entry);
    LeaveCriticalSection(&server_auth_info_cs);

    return RPC_S_OK;
}

/******************************************************************************
 * RpcServerInqDefaultPrincNameA   (rpcrt4.@)
 */
RPC_STATUS RPC_ENTRY RpcServerInqDefaultPrincNameA(ULONG AuthnSvc, RPC_CSTR *PrincName)
{
    RPC_STATUS ret;
    RPC_WSTR principalW;

    TRACE("%lu, %p\n", AuthnSvc, PrincName);

    if ((ret = RpcServerInqDefaultPrincNameW( AuthnSvc, &principalW )) == RPC_S_OK)
    {
        if (!(*PrincName = (RPC_CSTR)RPCRT4_strdupWtoA( principalW ))) return RPC_S_OUT_OF_MEMORY;
        RpcStringFreeW( &principalW );
    }
    return ret;
}

/******************************************************************************
 * RpcServerInqDefaultPrincNameW   (rpcrt4.@)
 */
RPC_STATUS RPC_ENTRY RpcServerInqDefaultPrincNameW(ULONG AuthnSvc, RPC_WSTR *PrincName)
{
    ULONG len = 0;

    FIXME("%lu, %p\n", AuthnSvc, PrincName);

    if (AuthnSvc != RPC_C_AUTHN_WINNT) return RPC_S_UNKNOWN_AUTHN_SERVICE;

    GetUserNameExW( NameSamCompatible, NULL, &len );
    if (GetLastError() != ERROR_MORE_DATA) return RPC_S_INTERNAL_ERROR;

    if (!(*PrincName = malloc(len * sizeof(WCHAR))))
        return RPC_S_OUT_OF_MEMORY;

    GetUserNameExW( NameSamCompatible, *PrincName, &len );
    return RPC_S_OK;
}

/***********************************************************************
 *             RpcServerListen (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcServerListen( UINT MinimumCallThreads, UINT MaxCalls, UINT DontWait )
{
  RPC_STATUS status = RPC_S_OK;

  TRACE("(%u,%u,%u)\n", MinimumCallThreads, MaxCalls, DontWait);

  if (list_empty(&protseqs))
    return RPC_S_NO_PROTSEQS_REGISTERED;

  status = RPCRT4_start_listen(FALSE);

  if (DontWait || (status != RPC_S_OK)) return status;

  return RpcMgmtWaitServerListen();
}

/***********************************************************************
 *             RpcMgmtServerWaitListen (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtWaitServerListen( void )
{
  RpcServerProtseq *protseq;
  HANDLE event, wait_thread;

  TRACE("()\n");

  EnterCriticalSection(&listen_cs);
  event = listen_done_event;
  LeaveCriticalSection(&listen_cs);

  if (!event)
      return RPC_S_NOT_LISTENING;

  TRACE( "waiting for server calls to finish\n" );
  WaitForSingleObject( event, INFINITE );
  TRACE( "done waiting\n" );

  EnterCriticalSection(&listen_cs);
  /* wait for server threads to finish */
  while(1)
  {
      if (listen_count)
          break;

      wait_thread = NULL;
      EnterCriticalSection(&server_cs);
      LIST_FOR_EACH_ENTRY(protseq, &protseqs, RpcServerProtseq, entry)
      {
          if ((wait_thread = protseq->server_thread))
              break;
      }
      LeaveCriticalSection(&server_cs);
      if (!wait_thread)
          break;

      TRACE("waiting for thread %lu\n", GetThreadId(wait_thread));
      LeaveCriticalSection(&listen_cs);
      WaitForSingleObject(wait_thread, INFINITE);
      EnterCriticalSection(&listen_cs);
  }
  if (listen_done_event == event)
  {
      listen_done_event = NULL;
      CloseHandle( event );
  }
  LeaveCriticalSection(&listen_cs);
  return RPC_S_OK;
}

/***********************************************************************
 *             RpcMgmtStopServerListening (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtStopServerListening ( RPC_BINDING_HANDLE Binding )
{
  TRACE("(Binding == (RPC_BINDING_HANDLE)^%p)\n", Binding);

  if (Binding) {
    FIXME("client-side invocation not implemented.\n");
    return RPC_S_WRONG_KIND_OF_BINDING;
  }
  
  return RPCRT4_stop_listen(FALSE);
}

/***********************************************************************
 *             RpcMgmtEnableIdleCleanup (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtEnableIdleCleanup(void)
{
    FIXME("(): stub\n");
    return RPC_S_OK;
}

/***********************************************************************
 *             I_RpcServerStartListening (RPCRT4.@)
 */
RPC_STATUS WINAPI I_RpcServerStartListening( HWND hWnd )
{
  FIXME( "(%p): stub\n", hWnd );

  return RPC_S_OK;
}

/***********************************************************************
 *             I_RpcServerStopListening (RPCRT4.@)
 */
RPC_STATUS WINAPI I_RpcServerStopListening( void )
{
  FIXME( "(): stub\n" );

  return RPC_S_OK;
}

/***********************************************************************
 *             I_RpcWindowProc (RPCRT4.@)
 */
UINT WINAPI I_RpcWindowProc( void *hWnd, UINT Message, UINT wParam, ULONG lParam )
{
  FIXME( "(%p,%08x,%08x,%08lx): stub\n", hWnd, Message, wParam, lParam );

  return 0;
}

/***********************************************************************
 *             RpcMgmtInqIfIds (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtInqIfIds(RPC_BINDING_HANDLE Binding, RPC_IF_ID_VECTOR **IfIdVector)
{
  FIXME("(%p,%p): stub\n", Binding, IfIdVector);
  return RPC_S_INVALID_BINDING;
}

/***********************************************************************
 *             RpcMgmtInqStats (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtInqStats(RPC_BINDING_HANDLE Binding, RPC_STATS_VECTOR **Statistics)
{
  RPC_STATS_VECTOR *stats;

  FIXME("(%p,%p)\n", Binding, Statistics);

  if ((stats = malloc(sizeof(RPC_STATS_VECTOR))))
  {
    stats->Count = 1;
    stats->Stats[0] = 0;
    *Statistics = stats;
    return RPC_S_OK;
  }
  return RPC_S_OUT_OF_RESOURCES;
}

/***********************************************************************
 *             RpcMgmtStatsVectorFree (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtStatsVectorFree(RPC_STATS_VECTOR **StatsVector)
{
  FIXME("(%p)\n", StatsVector);

  if (StatsVector)
  {
    free(*StatsVector);
    *StatsVector = NULL;
  }
  return RPC_S_OK;
}

/***********************************************************************
 *             RpcMgmtEpEltInqBegin (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtEpEltInqBegin(RPC_BINDING_HANDLE Binding, ULONG InquiryType,
    RPC_IF_ID *IfId, ULONG VersOption, UUID *ObjectUuid, RPC_EP_INQ_HANDLE* InquiryContext)
{
  FIXME("(%p,%lu,%p,%lu,%p,%p): stub\n",
        Binding, InquiryType, IfId, VersOption, ObjectUuid, InquiryContext);
  return RPC_S_INVALID_BINDING;
}

/***********************************************************************
 *             RpcMgmtIsServerListening (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtIsServerListening(RPC_BINDING_HANDLE Binding)
{
  RPC_STATUS status = RPC_S_NOT_LISTENING;

  TRACE("(%p)\n", Binding);

  if (Binding) {
    RpcBinding *rpc_binding = (RpcBinding*)Binding;
    status = RPCRT4_IsServerListening(rpc_binding->Protseq, rpc_binding->Endpoint);
  }else {
    EnterCriticalSection(&listen_cs);
    if (listen_done_event && std_listen) status = RPC_S_OK;
    LeaveCriticalSection(&listen_cs);
  }

  return status;
}

/***********************************************************************
 *             RpcMgmtSetAuthorizationFn (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtSetAuthorizationFn(RPC_MGMT_AUTHORIZATION_FN fn)
{
  FIXME("(%p): stub\n", fn);
  return RPC_S_OK;
}

/***********************************************************************
 *             RpcMgmtSetServerStackSize (RPCRT4.@)
 */
RPC_STATUS WINAPI RpcMgmtSetServerStackSize(ULONG ThreadStackSize)
{
  FIXME("(0x%lx): stub\n", ThreadStackSize);
  return RPC_S_OK;
}

/***********************************************************************
 *             I_RpcGetCurrentCallHandle (RPCRT4.@)
 */
RPC_BINDING_HANDLE WINAPI I_RpcGetCurrentCallHandle(void)
{
    TRACE("\n");
    return RPCRT4_GetThreadCurrentCallHandle();
}
