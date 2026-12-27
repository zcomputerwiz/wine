/*
 * Tokens
 *
 * Copyright (C) 1998 Alexandre Julliard
 * Copyright (C) 2003 Mike McCormack
 * Copyright (C) 2005 Robert Shearman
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

#include "config.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <sys/types.h>
#include <unistd.h>
#include <string.h>
#include <time.h>

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"

#include "file.h"
#include "handle.h"
#include "thread.h"
#include "process.h"
#include "request.h"
#include "security.h"
#include "sysrun.h"
#include "accounts.h"
#include "session0.h"
#include "uwp_context.h"
#include "e1s_token.h"
#include "wine/wex_token.h"
#include "wine/wex_profile.h"
#define WEX_CALLER_CONSTANTS_ONLY
#include "wine/wex_caller.h"

#define MAX_SUBAUTH_COUNT 1

const struct luid SeIncreaseQuotaPrivilege        = {  5, 0 };
const struct luid SeAssignPrimaryTokenPrivilege  = {  3, 0 };
const struct luid SeTcbPrivilege                  = {  7, 0 };
const struct luid SeSecurityPrivilege             = {  8, 0 };
const struct luid SeTakeOwnershipPrivilege        = {  9, 0 };
const struct luid SeLoadDriverPrivilege           = { 10, 0 };
const struct luid SeSystemProfilePrivilege        = { 11, 0 };
const struct luid SeSystemtimePrivilege           = { 12, 0 };
const struct luid SeProfileSingleProcessPrivilege = { 13, 0 };
const struct luid SeIncreaseBasePriorityPrivilege = { 14, 0 };
const struct luid SeCreatePagefilePrivilege       = { 15, 0 };
const struct luid SeBackupPrivilege               = { 17, 0 };
const struct luid SeRestorePrivilege              = { 18, 0 };
const struct luid SeShutdownPrivilege             = { 19, 0 };
const struct luid SeDebugPrivilege                = { 20, 0 };
const struct luid SeSystemEnvironmentPrivilege    = { 22, 0 };
const struct luid SeChangeNotifyPrivilege         = { 23, 0 };
const struct luid SeRemoteShutdownPrivilege       = { 24, 0 };
const struct luid SeUndockPrivilege               = { 25, 0 };
const struct luid SeManageVolumePrivilege         = { 28, 0 };
const struct luid SeImpersonatePrivilege          = { 29, 0 };
const struct luid SeCreateGlobalPrivilege         = { 30, 0 };
static const struct luid SeRelabelPrivilege       = { 32, 0 };
static const struct luid SeIncreaseWorkingSetPrivilege = { 33, 0 };
static const struct luid SeTimeZonePrivilege       = { 34, 0 };
static const struct luid SeCreateSymbolicLinkPrivilege = { 35, 0 };
static const struct luid SeDelegateSessionUserImpersonatePrivilege = { 36, 0 };
static const struct luid SeCreateTokenPrivilege   = {  2, 0 };
static const struct luid SeLockMemoryPrivilege    = {  4, 0 };
static const struct luid SeCreatePermanentPrivilege = { 16, 0 };
static const struct luid SeAuditPrivilege         = { 21, 0 };

struct sid_attrs
{
    const struct sid *sid;
    unsigned int      attrs;
};

const struct sid world_sid = { SID_REVISION, 1, SECURITY_WORLD_SID_AUTHORITY, { SECURITY_WORLD_RID } };
const struct sid local_system_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_LOCAL_SYSTEM_RID } };
const struct sid local_user_sid = { SID_REVISION, 5, SECURITY_NT_AUTHORITY, { SECURITY_NT_NON_UNIQUE, 0, 0, 0, 1000 } };
const struct sid builtin_admins_sid = { SID_REVISION, 2, SECURITY_NT_AUTHORITY, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS } };
const struct sid builtin_users_sid = { SID_REVISION, 2, SECURITY_NT_AUTHORITY, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS } };
const struct sid domain_users_sid = { SID_REVISION, 5, SECURITY_NT_AUTHORITY, { SECURITY_NT_NON_UNIQUE, 0, 0, 0, DOMAIN_GROUP_RID_USERS } };

static const struct sid local_sid = { SID_REVISION, 1, SECURITY_LOCAL_SID_AUTHORITY, { SECURITY_LOCAL_RID } };
static const struct sid console_logon_sid = { SID_REVISION, 1, SECURITY_LOCAL_SID_AUTHORITY, { 1 } };
static const struct sid this_organization_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_THIS_ORGANIZATION_RID } };
static const struct sid interactive_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_INTERACTIVE_RID } };
static const struct sid anonymous_logon_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_ANONYMOUS_LOGON_RID } };
static const struct sid authenticated_user_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_AUTHENTICATED_USER_RID } };
static const struct sid high_label_sid = { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { SECURITY_MANDATORY_HIGH_RID } };
static const struct sid system_label_sid = { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { SECURITY_MANDATORY_SYSTEM_RID } };
static const struct sid service_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_SERVICE_RID } };
static const struct sid local_service_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_LOCAL_SERVICE_RID } };
static const struct sid network_service_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_NETWORK_SERVICE_RID } };
static const struct sid all_app_packages_sid = { SID_REVISION, 2, { 0, 0, 0, 0, 0, 15 }, { 2, 1 } };

static struct luid prev_luid_value = { 1000, 0 };

static const WCHAR token_name[] = {'T','o','k','e','n'};

struct type_descr token_type =
{
    { token_name, sizeof(token_name) },   /* name */
    TOKEN_ALL_ACCESS | SYNCHRONIZE,       /* valid_access */
    {                                     /* mapping */
        STANDARD_RIGHTS_READ | TOKEN_QUERY_SOURCE | TOKEN_QUERY | TOKEN_DUPLICATE,
        STANDARD_RIGHTS_WRITE | TOKEN_ADJUST_SESSIONID | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_GROUPS
        | TOKEN_ADJUST_PRIVILEGES,
        STANDARD_RIGHTS_EXECUTE | TOKEN_IMPERSONATE | TOKEN_ASSIGN_PRIMARY,
        TOKEN_ALL_ACCESS
    },
};

struct token
{
    struct object  obj;             /* object header */
    struct luid    token_id;        /* system-unique id of token */
    struct luid    modified_id;     /* new id allocated every time token is modified */
    struct luid    lineage_id;      /* token_id of the first token of the chain of duplicates and filtered copies */
    struct luid    auth_id;         /* authentication (logon) id, shared by all tokens of the same logon */
    struct wex_account e1s_account; /* S10 provenance; zero generation means unmanaged */
    struct list    privileges;      /* privileges available to the token */
    struct list    groups;          /* groups that the user of this token belongs to (sid_and_attributes) */
    struct sid    *user;            /* SID of user this token represents */
    int            user_deny_only;  /* B201: the user SID was disabled by filtering (CreateRestrictedToken): it matches
                                     * deny ACEs only, as on Windows (no allow ACE, no owner's implicit rights) */
    struct sid    *owner;           /* SID of owner */
    struct sid    *primary_group;   /* SID of user's primary group */
    unsigned int   primary;         /* is this a primary or impersonation token? */
    unsigned int   session_id;      /* token session id */
    struct acl    *default_dacl;    /* the default DACL to assign to objects created by this user */
    int            impersonation_level; /* impersonation level this token is capable of if non-primary token */
    int            elevation;       /* elevation type */
    struct list    kernel_object;   /* list of kernel object pointers */
    unsigned int   integrity_rid;   /* integrity level RID */
    struct list    restricted_sids; /* list of restricting SIDs */
    int            is_restricted;   /* token has restricting SIDs */
    int            write_restricted; /* B370: they count for writing only (WRITE_RESTRICTED); is_restricted is set too */
    struct sid    *app_container;   /* AppContainer package SID */
    struct list    capabilities;    /* capability SIDs */
    struct uwp_context *package;    /* package context (UWP compatibility) */
    int            package_pending; /* no process image has been checked against the context yet */
    int            windows_sd;      /* R7: Windows' descriptor was given (token_protect_system, token_protect_elevated) */
    int            link_bound;      /* WineExplorer H3: made by link_bound_token from another server's description */
    unsigned int   link_session;    /* ... for that link's session */
    int            session_system;  /* B132: a session's system role, mapped to its account (token_map_service_user):
                                     * a flag, never a SID, so no ACE matches it; WEX_CALLER_SESSION_SYSTEM says it */
    int            lua_filtered;    /* filtered with LUA_TOKEN: never TokenIsElevated, whatever its type (Windows 11) */
    int            session_launch;  /* B216 step 2: session 0's token for a linked session's user
                                     * (token_create_session_user): a process created with it starts in that session */
    struct luid    launch_luid;     /* ... its modified id when it was made */
    int            launch_changed;  /* ... a copy made with privileges or groups removed (the review's N2) */
};

struct privilege
{
    struct list entry;
    struct luid luid;
    unsigned    enabled  : 1; /* is the privilege currently enabled? */
    unsigned    def      : 1; /* is the privilege enabled by default? */
};

struct group
{
    struct list    entry;
    unsigned int   attrs;
    struct sid     sid;
};

static void token_dump( struct object *obj, int verbose );
static void token_destroy( struct object *obj );

/* an elevated Full token (TokenIsElevated): a Full one filtered with LUA_TOKEN is not, and gives no more right to
 * assign or impersonate an elevated token than a limited one (Codex review, round 7) */
static int token_full_elevated( struct token *token )
{
    return token->elevation == TokenElevationTypeFull && !token->lua_filtered;
}
static int token_set_sd( struct object *obj, const struct security_descriptor *sd,
                         unsigned int set_info );
static struct list *token_get_kernel_obj_list( struct object *obj );
static struct security_descriptor *create_security_label_sd( struct token *token, const struct sid *label_sid,
                                                             unsigned int policy );
static inline void allocate_luid( struct luid *luid );

static const struct object_ops token_ops =
{
    .size    = sizeof(struct token),
    .type    = &token_type,
    .dump    = token_dump,
    .set_sd  = token_set_sd,
    .get_kernel_obj_list = token_get_kernel_obj_list,
    .destroy = token_destroy,
};

static void token_dump( struct object *obj, int verbose )
{
    struct token *token = (struct token *)obj;
    assert( obj->ops == &token_ops );
    fprintf( stderr, "Token id=%d.%u primary=%u impersonation level=%d\n", token->token_id.high_part,
             token->token_id.low_part, token->primary, token->impersonation_level );
}

static int token_set_sd( struct object *obj, const struct security_descriptor *sd,
                         unsigned int set_info )
{
    int ret = default_set_sd( obj, sd, set_info & ~LABEL_SECURITY_INFORMATION );

    if (ret) allocate_luid( &((struct token *)obj)->modified_id );
    return ret;
}

static struct list *token_get_kernel_obj_list( struct object *obj )
{
    struct token *token = (struct token *)obj;
    return &token->kernel_object;
}

/* Has TOKEN fewer restrictions than PROCESS, the token of the program that wants to use it? As Windows 10 and 11 answer (measured
 * 2026-12-25, a restricted program with copies of its unrestricted parent's token): a restricted program gets no token without
 * restrictions unless a privilege lets it (the callers look at that first), and for a thread a fully restricted one gets none that
 * is restricted for writing only. Which restricting SIDs the token has does not matter: Windows lets such a program use a restricted
 * copy with its user's SID in it, so this keeps the full token from it, and is no wall around what the program may write */
static int token_less_restricted( const struct token *token, const struct token *process, int for_thread )
{
    if (!process->is_restricted && list_empty( &process->restricted_sids )) return 0;
    if (!token->is_restricted && list_empty( &token->restricted_sids )) return 1;
    return for_thread && token->write_restricted && !process->write_restricted;
}

void security_set_thread_token( struct thread *thread, obj_handle_t handle )
{
    if (!handle)
    {
        if (thread->token)
            release_object( thread->token );
        thread->token = NULL;
    }
    else
    {
        struct token *token = (struct token *)get_handle_obj( current->process,
                                                              handle,
                                                              TOKEN_IMPERSONATE,
                                                              &token_ops );
        /* WineExplorer B257: a primary token is not a thread's token (Windows: STATUS_BAD_TOKEN_TYPE, measured on
         * Windows 11 for SetThreadToken and NtSetInformationThread, the process token too). A pipe or ALPC server
         * records its client's thread token by reference, so a primary token there would carry state that changes
         * later (B254's pending package). ImpersonateLoggedOnUser duplicates a primary token first. */
        if (token && token->primary)
        {
            release_object( token );
            set_error( STATUS_BAD_TOKEN_TYPE );
            return;
        }
        if (token && thread->process->token)
        {
            /* WineExplorer B99, from Windows' SeTokenCanImpersonate: without an enabled SeImpersonatePrivilege in the
             * thread's process, a token of a higher integrity than the process, or an elevated token while the
             * process is not elevated, goes to the thread as an identification-level copy. Measured: on Windows 11 a
             * Low integrity process may open and duplicate a Medium token of its user, but SetThreadToken and
             * ImpersonateLoggedOnUser with it give its thread an identification token; on Windows 10 the same holds
             * for a Low copy of an elevated administrator's token and its High parent (the lowering disabled the
             * privilege, set_token_integrity_level), while the elevated administrator itself (privilege enabled)
             * gets impersonation of a SYSTEM token. The rule's other part (another user's token) is left to the pipe
             * servers (token_impersonation_level): Windows lets a process impersonate a token it got from LogonUser. */
            struct token *process_token = thread->process->token;
            int had = token->impersonation_level;

            if (had > SecurityIdentification && !token_has_privilege( process_token, SeImpersonatePrivilege ) &&
                (token->integrity_rid > process_token->integrity_rid ||
                 token_less_restricted( token, process_token, TRUE ) ||
                 (token_full_elevated( token ) && !token_full_elevated( process_token ))))
            {
                struct token *copy = token_duplicate( token, FALSE, SecurityIdentification, NULL, NULL, 0, NULL, 0, FALSE );

                release_object( token );
                if (!copy) return;
                token = copy;
            }
        }
        if (token)
        {
            if (thread->token)
                release_object( thread->token );
            thread->token = token;
        }
    }
}

/* The SID of the server's user. Wine gives every user S-1-5-21-0-0-0-1000. With the system tier's session 0,
 * which holds every user's registry, each user needs a SID of their own: a server whose programs use session 0
 * takes its user's SID from the E1 accounts map (docs/SYSTEM_TIER_WORK_ORDERS.md, T4-0); the account bound to the
 * legacy SID keeps S-1-5-21-0-0-0-1000. */
static struct sid mapped_user_sid;
static const struct sid *server_user_sid = &local_user_sid;

/* WineExplorer domain logon WO 2 (docs/DOMAIN_LOGON.md): when the server's user is a domain account of the map,
 * its Domain Users (the domain SID and RID 513, in place of the fixed S-1-5-21-0-0-0-513) and the domain groups
 * the root step recorded at logon; none of it comes from the user's processes. */
#define DOMAIN_GROUPS_MAX 1024
static int server_user_domain;
static struct sid server_domain_users_sid;
/* B293: the primary group of the server's user: RID 513 of the same domain as the user's SID ("None" of the machine for a
 * local account, Domain Users for a domain account), as on Windows */
static const struct sid *server_users_sid = &domain_users_sid;
static struct sid *server_domain_groups;
static unsigned int server_domain_group_count;

static void make_domain_sid( struct sid *sid, const unsigned int subauth[5], unsigned int rid )
{
    unsigned int i;

    sid->revision = SID_REVISION;
    sid->sub_count = 5;
    memcpy( sid->id_auth, local_user_sid.id_auth, sizeof(sid->id_auth) );
    for (i = 0; i < 4; i++) sid->sub_auth[i] = subauth[i];
    sid->sub_auth[4] = rid;
}

/* the server's user is a domain account in the domain group rid (Domain Admins: 512) */
int security_server_user_in_domain_group( unsigned int rid )
{
    unsigned int i;

    if (!server_user_domain) return 0;
    for (i = 0; i < server_domain_group_count; i++)
        if (server_domain_groups[i].sub_auth[4] == rid) return 1;
    return 0;
}

void security_init_server_user(void)
{
    unsigned int subauth[5], i, count;
    uint32_t *rids;

    if (session0_server)
    {
        /* session 0 is the system: its own HKEY_CURRENT_USER is SYSTEM's, never a user's hive */
        server_user_sid = &local_system_sid;
        return;
    }
    if (!session0_client) return;
    if ((rids = malloc( DOMAIN_GROUPS_MAX * sizeof(*rids) )) &&
        accounts_own_domain( getuid(), subauth, rids, DOMAIN_GROUPS_MAX, &count ))
    {
        server_user_domain = 1;
        make_domain_sid( &server_domain_users_sid, subauth, DOMAIN_GROUP_RID_USERS );
        server_users_sid = &server_domain_users_sid;
        if (count && (server_domain_groups = malloc( count * sizeof(*server_domain_groups) )))
        {
            for (i = 0; i < count; i++) make_domain_sid( &server_domain_groups[i], subauth, rids[i] );
            server_domain_group_count = count;
        }
    }
    free( rids );
    if (!accounts_own_sid( getuid(), subauth )) return;
    mapped_user_sid.revision = SID_REVISION;
    mapped_user_sid.sub_count = 5;
    memcpy( mapped_user_sid.id_auth, local_user_sid.id_auth, sizeof(mapped_user_sid.id_auth) );
    for (i = 0; i < 5; i++) mapped_user_sid.sub_auth[i] = subauth[i];
    server_user_sid = &mapped_user_sid;
    if (!server_user_domain)
    {
        make_domain_sid( &server_domain_users_sid, subauth, DOMAIN_GROUP_RID_USERS );
        server_users_sid = &server_domain_users_sid;
    }
}

const struct sid *security_server_users_sid(void)
{
    return server_users_sid;
}

const struct sid *security_server_user_sid(void)
{
    return server_user_sid;
}

const struct sid *security_unix_uid_to_sid( uid_t uid )
{
    /* very simple mapping: either the current user or not the current user */
    if (uid == getuid())
        return server_user_sid;
    else if (uid != (uid_t)-1 && uid == sysrun_admins_uid())
        return &builtin_admins_sid;  /* what an elevated program made in the machine root (sysrun.c) */
    else
        return &anonymous_logon_sid;
}

static int acl_is_valid( const struct acl *acl, data_size_t size )
{
    ULONG i;
    const struct ace *ace;

    if (size < sizeof(*acl)) return FALSE;
    /* the ACL's own size is what copies of it are made with: it must hold all its ACEs, and fit in the data */
    if (acl->size < sizeof(*acl) || acl->size > size) return FALSE;

    size = min(acl->size, MAX_ACL_LEN);
    size -= sizeof(*acl);

    for (i = 0, ace = ace_first( acl ); i < acl->count; i++, ace = ace_next( ace ))
    {
        if (size < sizeof(*ace) || ace->size < sizeof(*ace) || size < ace->size) return FALSE;
        size -= ace->size;
        switch (ace->type)
        {
        case ACCESS_DENIED_ACE_TYPE:
        case ACCESS_ALLOWED_ACE_TYPE:
        case SYSTEM_AUDIT_ACE_TYPE:
        case SYSTEM_ALARM_ACE_TYPE:
        case SYSTEM_MANDATORY_LABEL_ACE_TYPE:
            break;
        default:
            return FALSE;
        }
        if (!sid_valid_size( (const struct sid *)(ace + 1), ace->size - sizeof(*ace) )) return FALSE;
    }
    return TRUE;
}

static unsigned int get_sid_count( const struct sid *sid, data_size_t size )
{
    unsigned int count;

    for (count = 0; sid_valid_size( sid, size ); count++)
    {
        size -= sid_len( sid );
        sid = (const struct sid *)((char *)sid + sid_len( sid ));
    }
    return count;
}

/* checks whether all members of a security descriptor fit inside the size
 * of memory specified */
int sd_is_valid( const struct security_descriptor *sd, data_size_t size )
{
    size_t offset = sizeof(struct security_descriptor);
    const struct sid *group;
    const struct sid *owner;
    const struct acl *sacl;
    const struct acl *dacl;
    int dummy;

    if (size < offset)
        return FALSE;

    if (sd->owner_len >= offsetof(struct sid, sub_auth[255]) || offset + sd->owner_len > size) return FALSE;
    owner = sd_get_owner( sd );
    offset += sd->owner_len;
    if (owner && !sid_valid_size( owner, sd->owner_len )) return FALSE;

    if (sd->group_len >= offsetof(struct sid, sub_auth[255]) || offset + sd->group_len > size) return FALSE;
    group = sd_get_group( sd );
    offset += sd->group_len;
    if (group && !sid_valid_size( group, sd->group_len )) return FALSE;

    if ((sd->sacl_len >= MAX_ACL_LEN) || (offset + sd->sacl_len > size))
        return FALSE;
    sacl = sd_get_sacl( sd, &dummy );
    if (sacl && !acl_is_valid( sacl, sd->sacl_len ))
        return FALSE;
    offset += sd->sacl_len;

    if ((sd->dacl_len >= MAX_ACL_LEN) || (offset + sd->dacl_len > size))
        return FALSE;
    dacl = sd_get_dacl( sd, &dummy );
    if (dacl && !acl_is_valid( dacl, sd->dacl_len ))
        return FALSE;

    return TRUE;
}

/* extract security labels from SACL */
struct acl *extract_security_labels( const struct acl *sacl )
{
    size_t size = sizeof(*sacl);
    const struct ace *ace;
    struct ace *label_ace;
    unsigned int i, count = 0;
    struct acl *label_acl;

    for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
    {
        if (ace->type == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
        {
            size += ace->size;
            count++;
        }
    }

    label_acl = mem_alloc( size );
    if (!label_acl) return NULL;

    label_acl->revision = sacl->revision;
    label_acl->pad1     = 0;
    label_acl->size     = size;
    label_acl->count    = count;
    label_acl->pad2     = 0;

    label_ace = ace_first( label_acl );
    for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
        if (ace->type == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            label_ace = mem_append( label_ace, ace, ace->size );

    return label_acl;
}

/* replace security labels in an existing SACL */
struct acl *replace_security_labels( const struct acl *old_sacl, const struct acl *new_sacl )
{
    const struct ace *ace;
    struct ace *replaced_ace;
    unsigned int i, count = 0;
    unsigned char revision = ACL_REVISION;
    struct acl *replaced_acl;
    data_size_t size = sizeof(*replaced_acl);

    if (old_sacl)
    {
        revision = max( revision, old_sacl->revision );
        for (i = 0, ace = ace_first( old_sacl ); i < old_sacl->count; i++, ace = ace_next( ace ))
        {
            if (ace->type == SYSTEM_MANDATORY_LABEL_ACE_TYPE) continue;
            size += ace->size;
            count++;
        }
    }

    if (new_sacl)
    {
        revision = max( revision, new_sacl->revision );
        for (i = 0, ace = ace_first( new_sacl ); i < new_sacl->count; i++, ace = ace_next( ace ))
        {
            if (ace->type != SYSTEM_MANDATORY_LABEL_ACE_TYPE) continue;
            size += ace->size;
            count++;
        }
    }
    if (size > MAX_ACL_LEN)
    {
        set_error( STATUS_INVALID_ACL );
        return NULL;
    }

    replaced_acl = mem_alloc( size );
    if (!replaced_acl) return NULL;

    replaced_acl->revision = revision;
    replaced_acl->pad1     = 0;
    replaced_acl->size     = size;
    replaced_acl->count    = count;
    replaced_acl->pad2     = 0;

    replaced_ace = (struct ace *)(replaced_acl + 1);
    if (old_sacl)
    {
        for (i = 0, ace = ace_first( old_sacl ); i < old_sacl->count; i++, ace = ace_next( ace ))
            if (ace->type != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
                replaced_ace = mem_append( replaced_ace, ace, ace->size );
    }

    if (new_sacl)
    {
        for (i = 0, ace = ace_first( new_sacl ); i < new_sacl->count; i++, ace = ace_next( ace ))
            if (ace->type == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
                replaced_ace = mem_append( replaced_ace, ace, ace->size );
    }

    return replaced_acl;
}

static inline int is_equal_luid( struct luid luid1, struct luid luid2 )
{
    return (luid1.low_part == luid2.low_part && luid1.high_part == luid2.high_part);
}

static inline void allocate_luid( struct luid *luid )
{
    if (!++prev_luid_value.low_part) ++prev_luid_value.high_part;
    *luid = prev_luid_value;
}

/* allocate a new authentication (logon) id from the same allocator as token ids */
static void alloc_logon_luid( struct luid *luid )
{
    allocate_luid( luid );
}

DECL_HANDLER( allocate_locally_unique_id )
{
    allocate_luid( &reply->luid );
}

static inline struct luid_attr luid_and_attr_from_privilege( const struct privilege *in )
{
    struct luid_attr ret = { in->luid };

    ret.attrs = (in->enabled ? SE_PRIVILEGE_ENABLED : 0) |
                (in->def ? SE_PRIVILEGE_ENABLED_BY_DEFAULT : 0);
    return ret;
}

static struct privilege *privilege_add( struct token *token, struct luid luid, int enabled )
{
    struct privilege *privilege = mem_alloc( sizeof(*privilege) );
    if (privilege)
    {
        privilege->luid = luid;
        privilege->def = privilege->enabled = (enabled != 0);
        list_add_tail( &token->privileges, &privilege->entry );
    }
    return privilege;
}

static inline void privilege_remove( struct privilege *privilege )
{
    list_remove( &privilege->entry );
    free( privilege );
}

static void token_destroy( struct object *obj )
{
    struct token* token;
    struct list *cursor, *cursor_next;

    assert( obj->ops == &token_ops );
    token = (struct token *)obj;

    free( token->user );
    free( token->owner );
    free( token->primary_group );
    free( token->app_container );

    LIST_FOR_EACH_SAFE( cursor, cursor_next, &token->privileges )
    {
        struct privilege *privilege = LIST_ENTRY( cursor, struct privilege, entry );
        privilege_remove( privilege );
    }

    LIST_FOR_EACH_SAFE( cursor, cursor_next, &token->groups )
    {
        struct group *group = LIST_ENTRY( cursor, struct group, entry );
        list_remove( &group->entry );
        free( group );
    }

    LIST_FOR_EACH_SAFE( cursor, cursor_next, &token->restricted_sids )
    {
        struct group *group = LIST_ENTRY( cursor, struct group, entry );
        list_remove( &group->entry );
        free( group );
    }

    LIST_FOR_EACH_SAFE( cursor, cursor_next, &token->capabilities )
    {
        struct group *group = LIST_ENTRY( cursor, struct group, entry );
        list_remove( &group->entry );
        free( group );
    }

    free( token->default_dacl );
    if (token->package) uwp_context_release( token->package );
}

/* creates a new token.
 *  groups may be NULL if group_count is 0.
 *  privs may be NULL if priv_count is 0.
 *  default_dacl may be NULL, indicating that all objects created by the user
 *   are unsecured.
 *  modified_id may be NULL, indicating that a new modified_id luid should be
 *   allocated.
 */
static struct token *create_token( unsigned int primary, unsigned int session_id, const struct sid *user,
                                   const struct sid *owner, const struct sid *primary_group,
                                   const struct sid_attrs *groups, unsigned int group_count,
                                   const struct luid_attr *privs, unsigned int priv_count,
                                   const struct acl *default_dacl, const struct luid *modified_id,
                                   int impersonation_level, int elevation )
{
    struct token *token = alloc_object( &token_ops );
    if (token)
    {
        unsigned int i;

        allocate_luid( &token->token_id );
        token->lineage_id = token->token_id;
        if (modified_id)
            token->modified_id = *modified_id;
        else
            allocate_luid( &token->modified_id );
        /* the caller sets the authentication (logon) id; zero is the unassigned stub */
        token->auth_id.low_part = 0;
        token->auth_id.high_part = 0;
        memset( &token->e1s_account, 0, sizeof(token->e1s_account) );
        list_init( &token->privileges );
        list_init( &token->groups );
        list_init( &token->restricted_sids );
        list_init( &token->capabilities );
        list_init( &token->kernel_object );
        token->primary = primary;
        token->session_id = session_id;
        /* primary tokens don't have impersonation levels */
        if (primary)
            token->impersonation_level = -1;
        else
            token->impersonation_level = impersonation_level;
        token->default_dacl = NULL;
        token->elevation = elevation;
        token->integrity_rid = SECURITY_MANDATORY_HIGH_RID;
        token->app_container = NULL;
        token->is_restricted = 0;
        token->write_restricted = 0;
        token->package = NULL;
        token->package_pending = 0;
        token->windows_sd = 0;
        token->link_bound = 0;    /* H3: a token of this server's own (link_bound_token sets it) */
        token->link_session = 0;
        token->session_system = 0;
        token->session_launch = 0;
        token->launch_changed = 0;
        token->launch_luid.low_part = token->launch_luid.high_part = 0;
        token->user_deny_only = 0;
        token->lua_filtered = 0;

        /* copy user */
        token->user = memdup( user, sid_len( user ));
        if (!token->user)
        {
            release_object( token );
            return NULL;
        }

        /* copy owner */
        token->owner = memdup( owner, sid_len( owner ));
        if (!token->owner)
        {
            release_object( token );
            return NULL;
        }

        /* copy primary group */
        token->primary_group = memdup( primary_group, sid_len( primary_group ));
        if (!token->primary_group)
        {
            release_object( token );
            return NULL;
        }

        /* copy groups */
        for (i = 0; i < group_count; i++)
        {
            size_t size = offsetof( struct group, sid.sub_auth[groups[i].sid->sub_count] );
            struct group *group = mem_alloc( size );

            if (!group)
            {
                release_object( token );
                return NULL;
            }
            group->attrs = groups[i].attrs;
            copy_sid( &group->sid, groups[i].sid );
            list_add_tail( &token->groups, &group->entry );
        }

        /* copy privileges */
        for (i = 0; i < priv_count; i++)
        {
            /* note: we don't check uniqueness: the caller must make sure
             * privs doesn't contain any duplicate luids */
            if (!privilege_add( token, privs[i].luid, privs[i].attrs & SE_PRIVILEGE_ENABLED ))
            {
                release_object( token );
                return NULL;
            }
        }

        if (default_dacl)
        {
            token->default_dacl = memdup( default_dacl, default_dacl->size );
            if (!token->default_dacl)
            {
                release_object( token );
                return NULL;
            }
        }
    }
    return token;
}

/* whether sid is one of the count SIDs packed at filter */
static int sid_in_list( const struct sid *sid, const struct sid *filter, unsigned int count )
{
    unsigned int i;

    for (i = 0; i < count; i++)
    {
        if (equal_sid( sid, filter )) return 1;
        filter = (const struct sid *)((char *)filter + sid_len( filter ));
    }

    return 0;
}

static int filter_group( struct group *group, const struct sid *filter, unsigned int count )
{
    return sid_in_list( &group->sid, filter, count );
}

static int filter_privilege( struct privilege *privilege, const struct luid_attr *filter, unsigned int count )
{
    unsigned int i;

    for (i = 0; i < count; i++)
        if (is_equal_luid( privilege->luid, filter[i].luid )) return 1;

    return 0;
}

/* B104: an impersonation copy for an effective-only client (EffectiveOnly, or a pipe opened without a quality of
 * service): the disabled privileges are left out, as on Windows (measured: 1 of a standard user's 5 privileges) */
struct token *token_duplicate_effective( struct token *src_token, int impersonation_level )
{
    struct luid_attr *remove;
    struct privilege *privilege;
    unsigned int count = 0;
    struct token *token;

    LIST_FOR_EACH_ENTRY( privilege, &src_token->privileges, struct privilege, entry ) count++;
    if (!(remove = mem_alloc( (count ? count : 1) * sizeof(*remove) ))) return NULL;
    count = 0;
    LIST_FOR_EACH_ENTRY( privilege, &src_token->privileges, struct privilege, entry )
        if (!privilege->enabled) remove[count++] = luid_and_attr_from_privilege( privilege );
    token = token_duplicate( src_token, 0, impersonation_level, NULL, remove, count, NULL, 0, FALSE );
    free( remove );
    return token;
}

struct token *token_duplicate( struct token *src_token, unsigned primary,
                               int impersonation_level, const struct security_descriptor *sd,
                               const struct luid_attr *remove_privs, unsigned int remove_priv_count,
                               const struct sid *remove_groups, unsigned int remove_group_count,
                               unsigned int from_public_api )
{
    const struct luid *modified_id =
        primary || (impersonation_level == src_token->impersonation_level) ?
            &src_token->modified_id : NULL;
    struct token *token = NULL;
    struct privilege *privilege;
    struct group *group;

    /* Windows will not turn an identification-level token into a primary token. Stock Wine relies on it
     * (shell32 runas, msi custom actions and the ntdll loader start processes from the linked token), so this
     * only applies while an elevation helper is configured. */
    if (primary && !src_token->primary && src_token->impersonation_level < SecurityImpersonation &&
        elevation_enforced())
    {
        set_error( STATUS_BAD_IMPERSONATION_LEVEL );
        return NULL;
    }

    if (!primary &&
        (impersonation_level < SecurityAnonymous ||
         impersonation_level > SecurityDelegation ||
         (!src_token->primary && (impersonation_level > src_token->impersonation_level))))
    {
        set_error( STATUS_BAD_IMPERSONATION_LEVEL );
        return NULL;
    }

    token = create_token( primary, src_token->session_id, src_token->user, src_token->owner,
                          src_token->primary_group, NULL, 0, NULL, 0, src_token->default_dacl,
                          modified_id, impersonation_level, src_token->elevation );
    if (!token) return token;
    token->lineage_id = src_token->lineage_id;
    token->auth_id = src_token->auth_id;
    token->e1s_account = src_token->e1s_account;
    token->link_bound = src_token->link_bound;  /* a copy of a session's token stays a session's (H3) */
    /* B201: the user SID among the SIDs to disable makes it deny-only, as for a group; a copy keeps it so */
    token->user_deny_only = src_token->user_deny_only ||
                            sid_in_list( src_token->user, remove_groups, remove_group_count );
    token->link_session = src_token->link_session;
    token->session_system = src_token->session_system;
    token->lua_filtered = src_token->lua_filtered;
    token->session_launch = src_token->session_launch;
    token->launch_luid = src_token->launch_luid;
    token->launch_changed = src_token->launch_changed || remove_priv_count || remove_group_count;

    /* copy groups */
    LIST_FOR_EACH_ENTRY( group, &src_token->groups, struct group, entry )
    {
        size_t size = offsetof( struct group, sid.sub_auth[group->sid.sub_count] );
        struct group *newgroup = mem_alloc( size );
        if (!newgroup)
        {
            release_object( token );
            return NULL;
        }
        memcpy( newgroup, group, size );
        if (filter_group( group, remove_groups, remove_group_count ))
        {
            newgroup->attrs &= ~(SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT);
            newgroup->attrs |= SE_GROUP_USE_FOR_DENY_ONLY;
        }
        list_add_tail( &token->groups, &newgroup->entry );
    }

    /* copy privileges */
    LIST_FOR_EACH_ENTRY( privilege, &src_token->privileges, struct privilege, entry )
    {
        if (filter_privilege( privilege, remove_privs, remove_priv_count )) continue;
        if (!privilege_add( token, privilege->luid, privilege->enabled ))
        {
            release_object( token );
            return NULL;
        }
    }

    token->integrity_rid = src_token->integrity_rid;
    if (src_token->app_container)
    {
        token->app_container = memdup( src_token->app_container, sid_len( src_token->app_container ) );
        if (!token->app_container)
        {
            release_object( token );
            return NULL;
        }
    }

    /* copy restricted sids */
    LIST_FOR_EACH_ENTRY( group, &src_token->restricted_sids, struct group, entry )
    {
        size_t size = offsetof( struct group, sid.sub_auth[group->sid.sub_count] );
        struct group *newgroup = mem_alloc( size );
        if (!newgroup)
        {
            release_object( token );
            return NULL;
        }
        memcpy( newgroup, group, size );
        list_add_tail( &token->restricted_sids, &newgroup->entry );
    }
    token->is_restricted = src_token->is_restricted;
    token->write_restricted = src_token->write_restricted;

    /* The package context follows a checked token into every duplicate. A pending one (set_token_package, no
     * image checked yet) follows only primary duplicates: the activation manager and CreateProcessAsUser start
     * the application with those, and the image check settles them. An impersonation duplicate of a pending token
     * would be a package identity that no image ever vouched for (a thread could impersonate it and open a pipe
     * whose server then reads the forged package from the recorded client token), so it gets none (B254). */
    if (src_token->package && (primary || !src_token->package_pending))
    {
        token->package = uwp_context_retain( src_token->package );
        token->package_pending = src_token->package_pending;
    }

    /* copy capabilities */
    LIST_FOR_EACH_ENTRY( group, &src_token->capabilities, struct group, entry )
    {
        size_t size = offsetof( struct group, sid.sub_auth[group->sid.sub_count] );
        struct group *newgroup = mem_alloc( size );
        if (!newgroup)
        {
            release_object( token );
            return NULL;
        }
        memcpy( newgroup, group, size );
        list_add_tail( &token->capabilities, &newgroup->entry );
    }

    if (sd && !default_set_sd( &token->obj, sd, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                              DACL_SECURITY_INFORMATION | SACL_SECURITY_INFORMATION ))
    {
        release_object( token );
        return NULL;
    }

    if (from_public_api)
    {
        /* Public duplication uses creator object defaults, but derives an omitted label from
         * source token integrity state rather than the source object's security descriptor. */
        int has_label = FALSE;

        if (sd)
        {
            const struct acl *sacl;
            int present;

            sacl = sd_get_sacl( sd, &present );
            if (present && sacl)
            {
                const struct ace *ace;
                unsigned int i;
                for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
                    if (ace->type == SYSTEM_MANDATORY_LABEL_ACE_TYPE) { has_label = TRUE; break; }
            }
        }

        if (!has_label)
        {
            struct sid label_sid = { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { token->integrity_rid } };
            struct security_descriptor *label_sd = create_security_label_sd( token, &label_sid,
                                                                             SYSTEM_MANDATORY_LABEL_NO_WRITE_UP );

            if (!label_sd)
            {
                release_object( token );
                return NULL;
            }
            if (!default_set_sd( &token->obj, label_sd, LABEL_SECURITY_INFORMATION ))
            {
                free( label_sd );
                release_object( token );
                return NULL;
            }
            free( label_sd );
        }
    }
    else if (src_token->obj.sd)
    {
        const struct acl *sacl;
        const struct ace *ace;
        unsigned int i;
        int present;

        sacl = sd_get_sacl( src_token->obj.sd, &present );
        if (present)
        {
            for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
            {
                if (ace->type != SYSTEM_MANDATORY_LABEL_ACE_TYPE) continue;
                token_assign_label( token, (const struct sid *)(ace + 1) );
            }
        }
    }

    /* Copying an unchanged security context into a new object preserves its version. */
    if (modified_id) token->modified_id = *modified_id;
    return token;
}

static struct acl *create_default_dacl( const struct sid *user )
{
    struct ace *ace;
    struct acl *default_dacl;
    size_t default_dacl_size = sizeof(*default_dacl) + 2 * sizeof(*ace) +
                               sid_len( &local_system_sid ) + sid_len( user );

    default_dacl = mem_alloc( default_dacl_size );
    if (!default_dacl) return NULL;

    default_dacl->revision = ACL_REVISION;
    default_dacl->pad1     = 0;
    default_dacl->size     = default_dacl_size;
    default_dacl->count    = 2;
    default_dacl->pad2     = 0;

    /* GENERIC_ALL for Local System */
    ace = set_ace( ace_first( default_dacl ), &local_system_sid, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL );
    /* GENERIC_ALL for specified user */
    set_ace( ace_next( ace ), user, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL );

    return default_dacl;
}

/* B134: the owner and default DACL a logon's tokens get on Windows (Windows 11, measured 2026-12-02): the elevated
 * (full) administrator token is owned by Administrators, its default DACL grants Administrators and SYSTEM all and the
 * logon read and execute; any other is owned by its user, its default DACL grants the user and SYSTEM all. The logon's
 * entry names the user here: every token of this server has the same logon SID (S-1-5-5-0-0), so an entry for it would
 * let other users' programs read elevated ones through session 0. */
static struct acl *create_owner_dacl( const struct sid *user, int elevated )
{
    struct acl *dacl;
    struct ace *ace;
    size_t size;

    if (!elevated) return create_default_dacl( user );
    size = sizeof(*dacl) + 3 * sizeof(*ace) + sid_len( &builtin_admins_sid ) + sid_len( &local_system_sid ) +
           sid_len( user );
    if (!(dacl = mem_alloc( size ))) return NULL;
    dacl->revision = ACL_REVISION;
    dacl->pad1     = 0;
    dacl->size     = size;
    dacl->count    = 3;
    dacl->pad2     = 0;
    ace = set_ace( ace_first( dacl ), &builtin_admins_sid, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL );
    ace = set_ace( ace_next( ace ), &local_system_sid, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL );
    set_ace( ace_next( ace ), user, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_READ | GENERIC_EXECUTE );
    return dacl;
}

/* B134: give a token the owner and default DACL above, when its elevation changed (Safe Mode's full token) or its
 * owner is no longer an enabled group (a token session 0 cut to a limited one: a DACL for Administrators would leave it
 * only read and execute on its own objects) */
static int token_set_owner_dacl( struct token *token, int elevated )
{
    const struct sid *owner = elevated ? &builtin_admins_sid : token->user;
    struct acl *dacl = create_owner_dacl( token->user, elevated );
    struct sid *sid = memdup( owner, sid_len( owner ));

    if (!dacl || !sid)
    {
        free( dacl );
        free( sid );
        return 0;
    }
    free( token->owner );
    token->owner = sid;
    free( token->default_dacl );
    token->default_dacl = dacl;
    return 1;
}

struct sid_data
{
    SID_IDENTIFIER_AUTHORITY idauth;
    int count;
    unsigned int subauth[MAX_SUBAUTH_COUNT];
};

static struct security_descriptor *create_security_label_sd( struct token *token, const struct sid *label_sid,
                                                             unsigned int policy )
{
    size_t sid_size = sid_len( label_sid ), sacl_size, sd_size;
    struct security_descriptor *sd;
    struct acl *sacl;

    sacl_size = sizeof(*sacl) + sizeof(struct ace) + sid_size;
    sd_size = sizeof(struct security_descriptor) + sacl_size;
    if (!(sd = mem_alloc( sd_size )))
        return NULL;

    sd->control   = SE_SACL_PRESENT;
    sd->owner_len = 0;
    sd->group_len = 0;
    sd->sacl_len  = sacl_size;
    sd->dacl_len  = 0;

    sacl = (struct acl *)(sd + 1);
    sacl->revision = ACL_REVISION;
    sacl->pad1     = 0;
    sacl->size     = sacl_size;
    sacl->count    = 1;
    sacl->pad2     = 0;

    set_ace( ace_first( sacl ), label_sid, SYSTEM_MANDATORY_LABEL_ACE_TYPE, 0, policy );
    assert( sd_is_valid( sd, sd_size ) );
    return sd;
}

/* B94: the descriptor Windows gives a new process or thread that its creator gave none (measured on Windows 11):
 * owner and group from its (process's) token, the token's default DACL, and the token's integrity as a label with
 * no-write-up and no-read-up, so that a process of a lower integrity of the same user may only query, synchronize
 * with and (a process) terminate it */
int token_set_process_sd( struct object *obj, struct token *token )
{
    struct sid label_sid = { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { token->integrity_rid } };
    struct security_descriptor *label_sd;
    int ret;

    if (!(label_sd = create_security_label_sd( token, &label_sid, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP |
                                                                  SYSTEM_MANDATORY_LABEL_NO_READ_UP )))
        return 0;
    /* a token without a default DACL gives a NULL DACL, as on Windows; the label still applies */
    if (!token_get_default_dacl( token )) label_sd->control |= SE_DACL_PRESENT;
    ret = set_sd_defaults_from_token( obj, label_sd, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                      DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION, token );
    free( label_sd );
    return ret;
}

static void token_disable_privileges_for_level( struct token *token, unsigned int integrity_rid );

int token_assign_label( struct token *token, const struct sid *label )
{
    struct security_descriptor *sd;
    int ret = 0;

    if ((sd = create_security_label_sd( token, label, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP )))
    {
        ret = set_sd_defaults_from_token( &token->obj, sd, LABEL_SECURITY_INFORMATION, token );
        if (ret && label->sub_count > 0)
        {
            unsigned int rid = label->sub_auth[label->sub_count - 1];

            /* every lowering path (SetTokenInformation, AppContainer tokens, filtered and session tokens) disables
             * the enabled privileges the new level could not enable (privilege_allowed_at), as Windows does */
            if (rid < token->integrity_rid) token_disable_privileges_for_level( token, rid );
            token->integrity_rid = rid;
        }
        if (ret)
        {
            allocate_luid( &token->modified_id );
        }
        free( sd );
    }

    return ret;
}

struct token *get_token_obj( struct process *process, obj_handle_t handle, unsigned int access )
{
    return (struct token *)get_handle_obj( process, handle, access, &token_ops );
}

struct token *token_create_admin( unsigned primary, int impersonation_level, int elevation, unsigned int session_id )
{
    struct token *token = NULL;
    struct sid alias_admins_sid = { SID_REVISION, 2, SECURITY_NT_AUTHORITY, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS }};
    struct sid alias_users_sid = { SID_REVISION, 2, SECURITY_NT_AUTHORITY, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS }};
    /* on Windows, this value changes every time the user logs on */
    struct sid logon_sid = { SID_REVISION, 3, SECURITY_NT_AUTHORITY, { SECURITY_LOGON_IDS_RID, 0, 0 /* FIXME: should be randomly generated when tokens are inherited by new processes */ }};
    const struct sid *user_sid = security_unix_uid_to_sid( getuid() );
    /* B134: the elevated token is owned by Administrators */
    const struct sid *owner_sid = elevation == TokenElevationTypeFull ? &builtin_admins_sid : user_sid;
    struct acl *default_dacl = create_owner_dacl( user_sid, elevation == TokenElevationTypeFull );
    const struct luid_attr admin_privs[] =
    {
        { SeChangeNotifyPrivilege, SE_PRIVILEGE_ENABLED },
        { SeTcbPrivilege, 0 },
        { SeSecurityPrivilege, 0 },
        { SeBackupPrivilege, 0 },
        { SeRestorePrivilege, 0 },
        { SeSystemtimePrivilege, 0 },
        { SeShutdownPrivilege, 0 },
        { SeRemoteShutdownPrivilege, 0 },
        { SeTakeOwnershipPrivilege, 0 },
        { SeDebugPrivilege, 0 },
        { SeSystemEnvironmentPrivilege, 0 },
        { SeSystemProfilePrivilege, 0 },
        { SeProfileSingleProcessPrivilege, 0 },
        { SeIncreaseBasePriorityPrivilege, 0 },
        { SeLoadDriverPrivilege, SE_PRIVILEGE_ENABLED },
        { SeCreatePagefilePrivilege, 0 },
        { SeIncreaseQuotaPrivilege, 0 },
        { SeUndockPrivilege, 0 },
        { SeManageVolumePrivilege, 0 },
        { SeImpersonatePrivilege, SE_PRIVILEGE_ENABLED },
        { SeCreateGlobalPrivilege, SE_PRIVILEGE_ENABLED },
        { SeRelabelPrivilege, 0 },  /* B177: held, disabled, as in Windows' administrator token */
    };
    /* note: we don't include non-builtin groups here for the user -
     * telling us these is the job of a client-side program */
    const struct sid_attrs admin_groups[] =
    {
        { &world_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY },
        { &local_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY },
        { &interactive_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY },
        { &authenticated_user_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY },
        { server_users_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY|SE_GROUP_OWNER },
        { &alias_admins_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY|SE_GROUP_OWNER },
        { &alias_users_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY },
        { &logon_sid, SE_GROUP_ENABLED|SE_GROUP_ENABLED_BY_DEFAULT|SE_GROUP_MANDATORY|SE_GROUP_LOGON_ID },
    };

    if (server_user_domain && user_sid == server_user_sid)
    {
        /* a domain account (WO 2): the user is owner (as upstream 11.23 makes it for every account, c18d47f2;
         * Administrators of the elevated token, B134), the
         * domain's Domain Users the primary group, and the recorded domain
         * groups are enabled groups of the token; everything else is the list above (Administrators included,
         * which the logon filters to deny-only or removes as for any account, process.c) */
        struct sid_attrs *groups;
        unsigned int i, n = 0;

        if (!(groups = malloc( (ARRAY_SIZE( admin_groups ) + server_domain_group_count) * sizeof(*groups) )))
        {
            free( default_dacl );
            return NULL;
        }
        for (i = 0; i < ARRAY_SIZE( admin_groups ); i++) groups[n++] = admin_groups[i];
        for (i = 0; i < server_domain_group_count; i++)
        {
            if (equal_sid( &server_domain_groups[i], &server_domain_users_sid )) continue;
            groups[n].sid = &server_domain_groups[i];
            groups[n].attrs = SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;
            n++;
        }
        token = create_token( primary, session_id, user_sid, owner_sid, &server_domain_users_sid,
                              groups, n, admin_privs, ARRAY_SIZE( admin_privs ),
                              default_dacl, NULL, impersonation_level, elevation );
        free( groups );
    }
    else
        token = create_token( primary, session_id, user_sid, owner_sid, server_users_sid,
                              admin_groups, ARRAY_SIZE( admin_groups ), admin_privs, ARRAY_SIZE( admin_privs ),
                              default_dacl, NULL, impersonation_level, elevation );

    /* Assign a high security label to the token. The default would be medium
     * but Wine provides admin access to all applications right now so high
     * makes more sense for the time being. */
    if (!token_assign_label( token, &high_label_sid ))
    {
        release_object( token );
        return NULL;
    }

    free( default_dacl );
    return token;
}

/* B200: the anonymous logon token, as measured on Windows 11: user, owner and primary group ANONYMOUS LOGON, no
 * groups (Everyone does not include anonymous by default), no privileges, Untrusted integrity, an impersonation
 * token at impersonation level in session 0, its default DACL full access (0xf01ff) for Everyone and ANONYMOUS LOGON */
static struct token *token_create_anonymous(void)
{
    static const struct sid untrusted_label_sid =
        { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { SECURITY_MANDATORY_UNTRUSTED_RID } };
    size_t dacl_size = sizeof(struct acl) + 2 * sizeof(struct ace) + sid_len( &world_sid ) +
                       sid_len( &anonymous_logon_sid );
    struct acl *dacl = mem_alloc( dacl_size );
    struct token *token;
    struct ace *ace;

    if (!dacl) return NULL;
    dacl->revision = ACL_REVISION;
    dacl->pad1     = 0;
    dacl->size     = dacl_size;
    dacl->count    = 2;
    dacl->pad2     = 0;
    ace = set_ace( ace_first( dacl ), &world_sid, ACCESS_ALLOWED_ACE_TYPE, 0, STANDARD_RIGHTS_REQUIRED | 0x1ff );
    set_ace( ace_next( ace ), &anonymous_logon_sid, ACCESS_ALLOWED_ACE_TYPE, 0, STANDARD_RIGHTS_REQUIRED | 0x1ff );
    token = create_token( FALSE, 0, &anonymous_logon_sid, &anonymous_logon_sid, &anonymous_logon_sid, NULL, 0,
                          NULL, 0, dacl, NULL, SecurityImpersonation, TokenElevationTypeDefault );
    free( dacl );
    if (token && !token_assign_label( token, &untrusted_label_sid ))
    {
        release_object( token );
        return NULL;
    }
    return token;
}

/* B200: NtImpersonateAnonymousToken: the thread impersonates a new anonymous logon token */
DECL_HANDLER(impersonate_anonymous_token)
{
    struct thread *thread;
    struct token *token;

    if (!(thread = get_thread_from_handle( req->thread, THREAD_IMPERSONATE ))) return;
    if ((token = token_create_anonymous()))
    {
        if (thread->token) release_object( thread->token );
        thread->token = token;
    }
    release_object( thread );
}

/* create the first interactive user token of the server; it gets a new logon (authentication) id */
struct token *token_create_first_interactive( unsigned int session_id )
{
    struct token *token = token_create_admin( TRUE, -1, TokenElevationTypeLimited, session_id );
    if (token)
        alloc_logon_luid( &token->auth_id );
    return token;
}

/* copy the authentication (logon) id from src to dst */
void token_copy_auth_id( struct token *dst, const struct token *src )
{
    dst->auth_id = src->auth_id;
    allocate_luid( &dst->modified_id );
}

/* Tokens of the system role (docs/ELEVATION_SYSTEM_ROLE_WORKORDER.md, C3): LocalSystem, LocalService and
 * NetworkService, all primary, Default elevation, no linked token, System integrity.
 * Privileges and groups follow the native tokens measured in docs/ELEVATION_LOCAL_VALIDATION_WORKORDER.md
 * (Task Scheduler tokens). Left out on purpose: the per-task SIDs and the unknown S-1-5-32-* SIDs. A service's own SID
 * (NT SERVICE\name) is added by token_create_service_sid when services.exe passes it (B114). */
struct token *token_create_service( unsigned int account, unsigned int session_id )
{
    return token_create_service_sid( account, session_id, NULL );
}

/* a service SID, S-1-5-80-x-x-x-x-x (SECURITY_SERVICE_ID_BASE_RID and the SHA-1 of the upper case name) */
static int is_service_id_sid( const struct sid *sid )
{
    static const unsigned char nt_authority[6] = SECURITY_NT_AUTHORITY;

    return sid->revision == SID_REVISION && sid->sub_count == SECURITY_SERVICE_ID_RID_COUNT &&
           !memcmp( sid->id_auth, nt_authority, sizeof(nt_authority) ) &&
           sid->sub_auth[0] == SECURITY_SERVICE_ID_BASE_RID;
}

/* the token of a service account; own_sid, when not NULL, is the service's own SID, added as an enabled group
 * that may own objects, as in Windows' tokens of services whose SID type is unrestricted */
struct token *token_create_service_sid( unsigned int account, unsigned int session_id, const struct sid *own_sid )
{
    const unsigned int on = SE_PRIVILEGE_ENABLED;
    const unsigned int grp = SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;
    const struct luid_attr system_privs[] =
    {
        { SeLockMemoryPrivilege, on }, { SeTcbPrivilege, on }, { SeSystemProfilePrivilege, on },
        { SeProfileSingleProcessPrivilege, on }, { SeIncreaseBasePriorityPrivilege, on },
        { SeCreatePagefilePrivilege, on }, { SeCreatePermanentPrivilege, on }, { SeDebugPrivilege, on },
        { SeAuditPrivilege, on }, { SeChangeNotifyPrivilege, on }, { SeImpersonatePrivilege, on },
        { SeCreateGlobalPrivilege, on }, { SeIncreaseWorkingSetPrivilege, on }, { SeTimeZonePrivilege, on },
        { SeCreateSymbolicLinkPrivilege, on }, { SeDelegateSessionUserImpersonatePrivilege, on },
        { SeAssignPrimaryTokenPrivilege, 0 }, { SeIncreaseQuotaPrivilege, 0 }, { SeSecurityPrivilege, 0 },
        { SeTakeOwnershipPrivilege, 0 }, { SeLoadDriverPrivilege, 0 }, { SeSystemtimePrivilege, 0 },
        { SeBackupPrivilege, 0 }, { SeRestorePrivilege, 0 }, { SeShutdownPrivilege, 0 },
        { SeSystemEnvironmentPrivilege, 0 }, { SeUndockPrivilege, 0 }, { SeManageVolumePrivilege, 0 },
    };
    /* SeImpersonate stays enabled although the measured Task Scheduler tokens lack it: Microsoft documents it as a
     * default privilege of Local Service, Network Service and Local System services */
    const struct luid_attr local_service_privs[] =
    {
        { SeChangeNotifyPrivilege, on }, { SeCreateGlobalPrivilege, on }, { SeImpersonatePrivilege, on },
        { SeAssignPrimaryTokenPrivilege, 0 }, { SeSystemtimePrivilege, 0 }, { SeShutdownPrivilege, 0 },
        { SeAuditPrivilege, 0 }, { SeUndockPrivilege, 0 }, { SeIncreaseWorkingSetPrivilege, 0 },
        { SeTimeZonePrivilege, 0 },
    };
    const struct luid_attr network_service_privs[] =
    {
        { SeChangeNotifyPrivilege, on }, { SeCreateGlobalPrivilege, on }, { SeImpersonatePrivilege, on },
        { SeAssignPrimaryTokenPrivilege, 0 }, { SeIncreaseQuotaPrivilege, 0 }, { SeShutdownPrivilege, 0 },
        { SeAuditPrivilege, 0 }, { SeUndockPrivilege, 0 }, { SeIncreaseWorkingSetPrivilege, 0 },
        { SeTimeZonePrivilege, 0 },
    };
    /* CONSOLE LOGON may be an artifact of the Task Scheduler measurement: provisional */
    const struct sid_attrs service_groups[] =
    {
        { &world_sid, grp }, { &builtin_users_sid, grp }, { &service_sid, grp }, { &console_logon_sid, grp },
        { &authenticated_user_sid, grp }, { &this_organization_sid, grp }, { &local_sid, grp },
        { &builtin_admins_sid, SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_OWNER },
    };
    const struct sid *user;
    const struct sid *owner;
    const struct sid *primary_group = &builtin_users_sid;
    const struct sid_attrs *groups = service_groups;
    const struct luid_attr *privs = local_service_privs;
    unsigned int group_count = ARRAY_SIZE( service_groups ) - 1;  /* no Administrators */
    unsigned int priv_count = ARRAY_SIZE( local_service_privs );
    struct token *token;
    struct acl *default_dacl;

    switch (account)
    {
    case SERVICE_ACCOUNT_SYSTEM:
        user = &local_system_sid;
        owner = &builtin_admins_sid;
        primary_group = &local_system_sid;  /* B295: measured on Windows 10, a LocalSystem service */
        group_count = ARRAY_SIZE( service_groups );
        privs = system_privs;
        priv_count = ARRAY_SIZE( system_privs );
        break;
    case SERVICE_ACCOUNT_LOCAL_SERVICE:
        user = &local_service_sid;
        owner = user;
        break;
    case SERVICE_ACCOUNT_NETWORK_SERVICE:
        user = &network_service_sid;
        owner = user;
        privs = network_service_privs;
        priv_count = ARRAY_SIZE( network_service_privs );
        break;
    default:
        return NULL;
    }
    if (own_sid && !is_service_id_sid( own_sid )) return NULL;

    /* the default DACL of the account: SYSTEM and Administrators for LocalSystem, SYSTEM and the account for the others */
    if (!(default_dacl = create_default_dacl( account == SERVICE_ACCOUNT_SYSTEM ? &builtin_admins_sid : user )))
        return NULL;
    if (own_sid)
    {
        struct sid_attrs with_sid[ARRAY_SIZE( service_groups ) + 1];

        memcpy( with_sid, groups, group_count * sizeof(*groups) );
        with_sid[group_count].sid = own_sid;
        with_sid[group_count].attrs = SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_OWNER;
        token = create_token( 1, session_id, user, owner, primary_group, with_sid, group_count + 1, privs, priv_count,
                              default_dacl, NULL, -1, TokenElevationTypeDefault );
    }
    else
        token = create_token( 1, session_id, user, owner, primary_group, groups, group_count, privs, priv_count,
                              default_dacl, NULL, -1, TokenElevationTypeDefault );
    free( default_dacl );
    if (!token) return NULL;
    /* service (SYSTEM) logons use a fixed authentication id */
    token->auth_id.low_part = 0x3e7;
    token->auth_id.high_part = 0;
    if (!token_assign_label( token, &system_label_sid ))
    {
        release_object( token );
        return NULL;
    }
    return token;
}

static const struct sid session_service_sid =
    { SID_REVISION, 1, { 0, 0, 0, 0, 0, WEX_SESSION_SERVICE_AUTHORITY }, { WEX_SESSION_SERVICE_RID } };
static const struct sid session_service_keeps_group_sid =
    { SID_REVISION, 1, { 0, 0, 0, 0, 0, WEX_SESSION_SERVICE_AUTHORITY }, { WEX_SESSION_SERVICE_KEEPS_GROUP_RID } };

/* the token of a per-session service's process (services.exe said so at its start): its marker group, and the second
 * one when the service is on the list of those that keep the system group */
static int token_add_session_service_group( struct token *token, const struct sid *sid )
{
    struct group *group;
    size_t size = max( offsetof( struct group, sid.sub_auth[sid->sub_count] ), sizeof(*group) );

    if (!(group = mem_alloc( size ))) return 0;
    memset( group, 0, size );
    copy_sid( &group->sid, sid );
    group->attrs = SE_GROUP_MANDATORY | SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT;
    list_add_tail( &token->groups, &group->entry );
    return 1;
}

/* whether a token is a per-session service's (its marker group, enabled or not) */
int token_is_session_service( struct token *token )
{
    return token && token_sid_present( token, &session_service_sid, TRUE );
}

/* whose token is it: the system role account that its user is (SERVICE_ACCOUNT_*), or -1. By the SID alone, also when the
 * user counts for denial only: what the token may do as that account is token_service_account's question */
int token_user_service_account( const struct token *token )
{
    if (equal_sid( token->user, &local_system_sid )) return SERVICE_ACCOUNT_SYSTEM;
    if (equal_sid( token->user, &local_service_sid )) return SERVICE_ACCOUNT_LOCAL_SERVICE;
    if (equal_sid( token->user, &network_service_sid )) return SERVICE_ACCOUNT_NETWORK_SERVICE;
    return -1;
}

/* which system role account a token may act as (SERVICE_ACCOUNT_*), or -1 */
int token_service_account( const struct token *token )
{
    /* B201: a token whose user filtering disabled is no account at all for the system-role gates (fail closed): on
     * Windows a SYSTEM token restricted with SYSTEM disabled, a sandboxed child's, cannot act as SYSTEM */
    if (token->user_deny_only) return -1;
    return token_user_service_account( token );
}

/* The token of an elevated process is only for SYSTEM and Administrators (enabled in the full token only, deny-only
 * in the user's limited token): the user's limited processes must not duplicate, impersonate or assign it. */
int token_protect_elevated( struct token *token )
{
    size_t acl_size = sizeof(struct acl) + 2 * sizeof(struct ace) + sid_len( &local_system_sid ) + sid_len( &builtin_admins_sid );
    size_t size = sizeof(struct security_descriptor) + acl_size;
    struct security_descriptor *sd;
    struct acl *acl;
    struct ace *ace;
    int ret;

    if (!(sd = mem_alloc( size ))) return 0;
    memset( sd, 0, size );
    sd->control = SE_DACL_PRESENT;
    sd->dacl_len = acl_size;
    acl = (struct acl *)(sd + 1);
    acl->revision = ACL_REVISION;
    acl->size = acl_size;
    acl->count = 2;
    ace = set_ace( ace_first( acl ), &local_system_sid, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL );
    set_ace( ace_next( ace ), &builtin_admins_sid, ACCESS_ALLOWED_ACE_TYPE, 0, GENERIC_ALL );
    ret = set_sd_defaults_from_token( &token->obj, sd, DACL_SECURITY_INFORMATION, token );
    free( sd );
    if (ret) token->windows_sd = 1;
    return ret;
}

/* WineExplorer (R7 of docs/SESSION0_SPLIT_REVIEW.md): the descriptor Windows gives the token of a system process,
 * measured black box on Windows 10 (2026-11-24: OpenProcessToken for each right from an elevated administrator, the
 * descriptors read as SYSTEM). The mandatory label is kept. Users get nothing in either kind.
 * - service: a service's token (services.exe asks for one per service, create_service_token). Owner and group the
 *   account; SYSTEM all; the account all, standing in for the service's own SID (S-1-5-80-...), which Windows grants
 *   all and Wine's tokens do not have; Administrators TOKEN_QUERY only.
 * - otherwise, a system process that is not a service (services.exe, wineboot, session 0's own programs; on Windows
 *   wininit, services, lsass, winlogon). Owner Administrators, group SYSTEM; SYSTEM all; Administrators assign,
 *   duplicate, impersonate, query, query source and read control. */
int token_protect_system( struct token *token, int service )
{
    const unsigned int admin_mask = service ? TOKEN_QUERY : TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE |
                                                            TOKEN_QUERY | TOKEN_QUERY_SOURCE | READ_CONTROL;
    const struct sid *owner = service ? token->user : &builtin_admins_sid;
    const struct sid *group = service ? token->user : &local_system_sid;
    const int account_ace = service && !equal_sid( token->user, &local_system_sid );
    size_t acl_size = sizeof(struct acl) + (account_ace ? 3 : 2) * sizeof(struct ace) + sid_len( &local_system_sid ) +
                      (account_ace ? sid_len( token->user ) : 0) + sid_len( &builtin_admins_sid );
    size_t size = sizeof(struct security_descriptor) + sid_len( owner ) + sid_len( group ) + acl_size;
    struct security_descriptor *sd;
    struct acl *acl;
    struct ace *ace;
    char *ptr;
    int ret;

    if (!(sd = mem_alloc( size ))) return 0;
    memset( sd, 0, size );
    sd->control = SE_DACL_PRESENT;
    sd->owner_len = sid_len( owner );
    sd->group_len = sid_len( group );
    sd->dacl_len = acl_size;
    ptr = (char *)(sd + 1);
    memcpy( ptr, owner, sd->owner_len );
    ptr += sd->owner_len;
    memcpy( ptr, group, sd->group_len );
    ptr += sd->group_len;
    acl = (struct acl *)ptr;
    acl->revision = ACL_REVISION;
    acl->size = acl_size;
    acl->count = account_ace ? 3 : 2;
    ace = set_ace( ace_first( acl ), &local_system_sid, ACCESS_ALLOWED_ACE_TYPE, 0, TOKEN_ALL_ACCESS );
    if (account_ace) ace = set_ace( ace_next( ace ), token->user, ACCESS_ALLOWED_ACE_TYPE, 0, TOKEN_ALL_ACCESS );
    set_ace( ace_next( ace ), &builtin_admins_sid, ACCESS_ALLOWED_ACE_TYPE, 0, admin_mask );
    ret = set_sd_defaults_from_token( &token->obj, sd, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                      DACL_SECURITY_INFORMATION, token );
    free( sd );
    if (ret) token->windows_sd = 1;
    return ret;
}

/* a process's new primary token (dst, a duplicate of src, which copied src's label) gets src's owner, group and DACL
 * when src has Windows' descriptor (token_protect_system, token_protect_elevated): a service's process keeps its
 * service descriptor. Any other token's descriptor (most have the default DACL their label came with) is not copied. */
int token_keep_descriptor( struct token *dst, const struct token *src )
{
    if (!src->windows_sd || !src->obj.sd) return 1;
    if (!set_sd_defaults_from_token( &dst->obj, src->obj.sd, OWNER_SECURITY_INFORMATION |
                                     GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, NULL )) return 0;
    dst->windows_sd = 1;
    return 1;
}

/* a primary token that Windows' access checks do not narrow: no restricting SIDs, no AppContainer, its user usable,
 * at least Medium integrity (the implicit label of the machine root's files) */
static int token_is_unrestricted_primary( const struct token *token )
{
    return token->primary && !token->is_restricted && list_empty( &token->restricted_sids ) &&
           !token->app_container && !token->user_deny_only && token->integrity_rid >= SECURITY_MANDATORY_MEDIUM_RID;
}

/* WineExplorer B369 (docs/SANDBOX_STEP_B.md): a token whose file and socket requests the server checks for it, as
 * Windows does: one with restricting SIDs (a write-restricted one too), a user that filtering left for deny only, or
 * below Medium (step 3: such a token may not write what has no label), whether or not it is also a container's. What a
 * container's token alone may do is later work */
int token_is_confined( const struct token *token )
{
    return token && (token->is_restricted || !list_empty( &token->restricted_sids ) || token->user_deny_only ||
                     token->integrity_rid < SECURITY_MANDATORY_MEDIUM_RID);
}

unsigned int token_get_integrity( const struct token *token )
{
    return token->integrity_rid;
}

/* may token set a mandatory label of level rid on an object it holds with WRITE_OWNER: at most its own, unless
 * SeRelabelPrivilege is enabled */
int token_may_label( struct token *token, unsigned int rid )
{
    return rid <= token->integrity_rid || token_has_privilege( token, SeRelabelPrivilege );
}

/* the current thread's effective token (its own, else its process's) is confined; 0 for the server's own work */
int current_is_confined(void)
{
    return current && token_is_confined( current->token ? current->token : current->process->token );
}

/* a token of a process that was elevated, which keeps the system group's raised file access: the full half of a
 * split administrator token, with Administrators enabled and nothing narrowing it. A token an elevated process
 * derives from its own for a sandbox (Administrators deny-only, restricting SIDs, Low integrity) stays Full and
 * TokenIsElevated on Windows (Windows 11, measured 2026-12-02), where its access checks keep it out of the machine
 * root; Unix file access makes none of those checks, so it is not elevated here */
int token_is_elevated( struct token *token )
{
    return token_is_unrestricted_primary( token ) && token->elevation == TokenElevationTypeFull &&
           token_sid_present( token, &builtin_admins_sid, FALSE );
}

/* does a process with this token keep the system group (its Unix process, see new_process) and the raised file
 * access (sysrun_process_created)? An unrestricted SYSTEM token, or an elevated administrator's (above). Not a
 * per-session service's: it does work that any program of the user asks for, with paths and names of the caller's
 * choice, and the raised access is the process's, so impersonating the caller does not take it away. Only the services
 * on services.exe's short list keep it (WEX_SERVICE_TOKEN_KEEPS_GROUP). Without enforced elevation every token of the
 * user is an administrator's full one whose type still says Limited (as in stock Wine), so there it is any
 * administrator's token that no sandbox narrows */
int token_keeps_system_group( struct token *token )
{
    if (token_service_account( token ) == SERVICE_ACCOUNT_SYSTEM)
        return token_is_unrestricted_primary( token ) &&
               (!token_is_session_service( token ) ||
                token_sid_present( token, &session_service_keeps_group_sid, FALSE ));
    if (!elevation_enforced())
        return token_is_unrestricted_primary( token ) && token_sid_present( token, &builtin_admins_sid, FALSE );
    return token_is_elevated( token );
}

/* What the Unix process of a new process with this token keeps of the system group (new_process, get_token_info): all of it
 * (1, token_keeps_system_group); the saved group alone (2); or nothing (0). The saved group alone is for the SYSTEM token of a
 * per-session service that does not keep the group: such a process has the user's access to files, and the user still cannot
 * attach to it, since the kernel lets a user attach only to a process whose real, effective and saved groups are the user's
 * (B416, the review's C1). The server's own record (peer_gid) never has the group for it: the raised file access stays gone */
int token_system_group_mode( struct token *token )
{
    if (token_keeps_system_group( token )) return 1;
    if (token_service_account( token ) == SERVICE_ACCOUNT_SYSTEM && token_is_unrestricted_primary( token ) &&
        token_is_session_service( token )) return 2;
    return 0;
}

/* create the primary token of a service account; only the system role may (SeTcbPrivilege, enabled) */
DECL_HANDLER(create_service_token)
{
    const unsigned int flags = req->account & (WEX_SERVICE_TOKEN_PER_SESSION | WEX_SERVICE_TOKEN_KEEPS_GROUP);
    const unsigned int account = req->account & ~flags;
    struct token *caller = current->process->token, *token;

    /* WineExplorer T5.4: session 0 runs services too; only session 0's own account has programs there */
    if (!session0_server && (!sysrun_active || !elevation_enforced()))
    {
        set_error( STATUS_NOT_SUPPORTED );
        return;
    }
    if (!token_has_privilege( caller, SeTcbPrivilege ))
    {
        set_error( STATUS_PRIVILEGE_NOT_HELD );
        return;
    }
    /* Wine's administrator token also holds SeTcbPrivilege: require the system role itself (in session 0, a
     * process whose token is SYSTEM's: only session 0's own account runs programs there, and its registry-only
     * clients cannot make this request) */
    if (session0_server ? token_service_account( caller ) != SERVICE_ACCOUNT_SYSTEM
                        : !sysrun_process_is_tcb_system( current->process ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    if (account > SERVICE_ACCOUNT_NETWORK_SERVICE || flags == WEX_SERVICE_TOKEN_KEEPS_GROUP)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    /* B114: the service's own SID, computed by services.exe (trusted: the caller is the system role) */
    if (get_req_data_size() && (!sid_valid_size( get_req_data(), get_req_data_size() ) ||
                                !is_service_id_sid( get_req_data() )))
    {
        set_error( STATUS_INVALID_SID );
        return;
    }
    if ((token = token_create_service_sid( account, caller->session_id,
                                           get_req_data_size() ? get_req_data() : NULL )))
    {
        /* services.exe (the system role, checked above) decides which services run per session, and which of them
         * keep the system group */
        if (((flags & WEX_SERVICE_TOKEN_PER_SESSION) &&
             !token_add_session_service_group( token, &session_service_sid )) ||
            ((flags & WEX_SERVICE_TOKEN_KEEPS_GROUP) &&
             !token_add_session_service_group( token, &session_service_keeps_group_sid )))
        {
            release_object( token );
            return;
        }
        if (token_protect_system( token, 1 ))
            reply->token = alloc_handle_no_access_check( current->process, token, TOKEN_ALL_ACCESS, 0 );
        release_object( token );
    }
}

static struct privilege *token_find_privilege( struct token *token, struct luid luid, int enabled_only )
{
    struct privilege *privilege;
    LIST_FOR_EACH_ENTRY( privilege, &token->privileges, struct privilege, entry )
    {
        if (is_equal_luid( luid, privilege->luid ))
        {
            if (enabled_only && !privilege->enabled)
                return NULL;
            return privilege;
        }
    }
    return NULL;
}

/* may a token of this integrity level enable the privilege? Measured on Windows 10 with System, High, Medium and Low
 * copies of an elevated administrator's token and of SYSTEM's, every privilege those tokens hold
 * (docs/STOCK_CHANGES.md, "B99 correction", table G):
 * - High and System: all.
 * - Medium: all except SeTcb, SeTakeOwnership, SeLoadDriver, SeBackup, SeRestore, SeDebug, SeImpersonate and
 *   SeDelegateSessionUserImpersonate.
 * - Below Medium: only SeChangeNotify, SeUndock and SeIncreaseWorkingSet.
 * Privileges neither token holds (SeCreateToken, SeRelabel, SeMachineAccount, SeSyncAgent, SeEnableDelegation,
 * SeTrustedCredManAccess) could not be measured and are refused below High (fail closed).
 * Without this, a Low copy whose SeImpersonatePrivilege the lowering disabled could enable it again and impersonate
 * its High parent */
static int privilege_allowed_at( struct luid luid, unsigned int integrity_rid )
{
    if (integrity_rid >= SECURITY_MANDATORY_HIGH_RID) return 1;
    if (luid.high_part) return 0;
    switch (luid.low_part)
    {
    case 23: /* SeChangeNotifyPrivilege */
    case 25: /* SeUndockPrivilege */
    case 33: /* SeIncreaseWorkingSetPrivilege */
        return 1;
    case 3:  /* SeAssignPrimaryTokenPrivilege */
    case 4:  /* SeLockMemoryPrivilege */
    case 16: /* SeCreatePermanentPrivilege */
    case 21: /* SeAuditPrivilege */
    case 5:  /* SeIncreaseQuotaPrivilege */
    case 8:  /* SeSecurityPrivilege */
    case 11: /* SeSystemProfilePrivilege */
    case 12: /* SeSystemtimePrivilege */
    case 13: /* SeProfileSingleProcessPrivilege */
    case 14: /* SeIncreaseBasePriorityPrivilege */
    case 15: /* SeCreatePagefilePrivilege */
    case 19: /* SeShutdownPrivilege */
    case 22: /* SeSystemEnvironmentPrivilege */
    case 24: /* SeRemoteShutdownPrivilege */
    case 28: /* SeManageVolumePrivilege */
    case 30: /* SeCreateGlobalPrivilege */
    case 34: /* SeTimeZonePrivilege */
    case 35: /* SeCreateSymbolicLinkPrivilege */
        return integrity_rid >= SECURITY_MANDATORY_MEDIUM_RID;
    default: /* High only: 7, 9, 10, 17, 18, 20, 29, 36 measured; 2, 6, 26, 27, 31, 32 not measurable */
        return 0;
    }
}

/* lowering a token disables the enabled privileges its new level could not enable (measured: SeImpersonate and
 * SeDebug at Medium and Low, SeCreateGlobal at Low; SeChangeNotify stays enabled at both) */
static void token_disable_privileges_for_level( struct token *token, unsigned int integrity_rid )
{
    struct privilege *privilege;

    LIST_FOR_EACH_ENTRY( privilege, &token->privileges, struct privilege, entry )
        if (privilege->enabled && !privilege_allowed_at( privilege->luid, integrity_rid )) privilege->enabled = FALSE;
}

static unsigned int token_adjust_privileges( struct token *token, const struct luid_attr *privs,
                                             unsigned int count, struct luid_attr *mod_privs,
                                             unsigned int mod_privs_count )
{
    unsigned int i, modified_count = 0;

    /* mark as modified */
    allocate_luid( &token->modified_id );

    for (i = 0; i < count; i++)
    {
        struct privilege *privilege = token_find_privilege( token, privs[i].luid, FALSE );
        if (!privilege)
        {
            set_error( STATUS_NOT_ALL_ASSIGNED );
            continue;
        }

        if (privs[i].attrs & SE_PRIVILEGE_REMOVED) privilege_remove( privilege );
        else if ((privs[i].attrs & SE_PRIVILEGE_ENABLED) && !privilege->enabled &&
                 !privilege_allowed_at( privs[i].luid, token->integrity_rid ))
        {
            /* Windows does not enable it at this level: success with ERROR_NOT_ALL_ASSIGNED, it stays disabled */
            set_error( STATUS_NOT_ALL_ASSIGNED );
        }
        else
        {
            /* save previous state for caller */
            if (mod_privs_count)
            {
                *mod_privs++ = luid_and_attr_from_privilege( privilege );
                mod_privs_count--;
                modified_count++;
            }
            privilege->enabled = !!(privs[i].attrs & SE_PRIVILEGE_ENABLED);
        }
    }
    return modified_count;
}

static void token_disable_privileges( struct token *token )
{
    struct privilege *privilege;

    /* mark as modified */
    allocate_luid( &token->modified_id );

    LIST_FOR_EACH_ENTRY( privilege, &token->privileges, struct privilege, entry )
        privilege->enabled = FALSE;
}

/* Windows only honours a privilege that is enabled in the primary token. */
int token_has_privilege( struct token *token, struct luid priv )
{
    return token_find_privilege( token, priv, TRUE ) != NULL;
}

/* B216 step 2 (C4): a privilege the token holds, enabled or not. Windows' WTSQueryUserToken and CreateProcessAsUser
 * paths appear to enable SeTcb and SeAssignPrimaryToken for a holder themselves (SYSTEM holds SeAssignPrimaryToken
 * disabled); not measured, the closest black-box behaviour. Used only for tokens bound to another session. */
int token_holds_privilege( struct token *token, struct luid priv )
{
    return token_find_privilege( token, priv, FALSE ) != NULL;
}

/* Can the caller give a process this token? Only enforced while an elevation helper is configured.
 * A token that is not at least an impersonation-level token is refused. A copy of the caller's own
 * token (same lineage: a duplicate or a filtered version) is allowed when it gives no more than the caller has:
 * not a higher integrity, not elevated while the caller is not (B99 route 3: a Low process's token is a copy of its
 * Medium parent's, so the parent's token has its lineage; measured on Windows 11, a Low process's CreateProcessAsUser
 * with a primary copy of its Medium parent's token fails with ERROR_PRIVILEGE_NOT_HELD, one of its own token works),
 * and not without restrictions while the caller is restricted (the same error, measured).
 * Anything else needs SeAssignPrimaryTokenPrivilege, which Wine's service tokens do not have yet, so SeTcbPrivilege
 * (held by a full administrator token and by the planned elevation broker) stands in for it.
 * shortcut: SeTcbPrivilege stands in for SeAssignPrimaryTokenPrivilege, drop it once the broker has its own token. */
unsigned int token_check_assign_primary( struct token *token )
{
    struct token *caller = current->process->token;

    if (!elevation_enforced()) return STATUS_SUCCESS;
    if (!token->primary && token->impersonation_level < SecurityImpersonation)
        return STATUS_BAD_IMPERSONATION_LEVEL;
    if (is_equal_luid( token->lineage_id, caller->lineage_id ) && token->integrity_rid <= caller->integrity_rid &&
        !token_less_restricted( token, caller, FALSE ) &&
        !(token_full_elevated( token ) && !token_full_elevated( caller )))
        return STATUS_SUCCESS;
    if (token_has_privilege( caller, SeAssignPrimaryTokenPrivilege )) return STATUS_SUCCESS;
    /* the stand-in is for whole administrators: a restricted copy of one could enable the privilege, too, and on Windows 10 it gets
     * 1314 like any other program */
    if (token_has_privilege( caller, SeTcbPrivilege ) && !token_less_restricted( token, caller, FALSE )) return STATUS_SUCCESS;
    return STATUS_PRIVILEGE_NOT_HELD;
}

/* B147: a copy of a pipe client's token as it is now (static context tracking), at the token's own level */
struct token *token_snapshot( struct token *token )
{
    int level = token->primary ? SecurityImpersonation : token->impersonation_level;

    return token_duplicate( token, 0, level, NULL, NULL, 0, NULL, 0, FALSE );
}

/* B147: an impersonation token below impersonation level (identification, anonymous) gives no usable context: on
 * Windows a pipe client writing with one gets ERROR_BAD_IMPERSONATION_LEVEL (measured), and an open fails */
int token_below_impersonation( struct token *token )
{
    return token && !token->primary && token->impersonation_level < SecurityImpersonation;
}

/* Impersonation level a server gets for a client token (Windows SeTokenCanImpersonate), for SetThreadToken and a
 * pipe's or port's client alike. An enabled SeImpersonatePrivilege in the server's primary token gives the client's
 * level, also for a client of higher integrity (measured on Windows 10: an elevated administrator's process gets
 * impersonation of SYSTEM both by SetThreadToken and by ImpersonateNamedPipeClient). Without it, a client of higher
 * integrity gives identification, and so does any other client unless it has the server's user and is not elevated
 * while the server is not. B99's Low copy of an elevated token gets identification of its parent because lowering
 * the integrity level disables the privilege (set_token_integrity_level). A restricted server gets identification of a client
 * with fewer restrictions. The pipe server lowers the level further to what the client's quality of service allows. */
int token_impersonation_level( struct token *client, struct token *server )
{
    int level = client->primary ? SecurityImpersonation : client->impersonation_level;

    if (level > SecurityImpersonation) level = SecurityImpersonation;
    if (token_has_privilege( server, SeImpersonatePrivilege )) return level;
    if (client->integrity_rid > server->integrity_rid || token_less_restricted( client, server, TRUE ))
        return level < SecurityIdentification ? level : SecurityIdentification;
    /* identity, not access: a deny-only user (B201) is still that user here, as Windows' same-user rule compares the
     * user SIDs; a restriction narrows what the token is granted, not who it is */
    if (equal_sid( client->user, server->user ) && client->integrity_rid <= server->integrity_rid &&
        !(token_full_elevated( client ) && !token_full_elevated( server )))
        return level;
    return level < SecurityIdentification ? level : SecurityIdentification;
}

int token_check_privileges( struct token *token, int all_required, const struct luid_attr *reqprivs,
                            unsigned int count, struct luid_attr *usedprivs)
{
    unsigned int i, enabled_count = 0;

    for (i = 0; i < count; i++)
    {
        struct privilege *privilege = token_find_privilege( token, reqprivs[i].luid, TRUE );

        if (usedprivs)
            usedprivs[i] = reqprivs[i];

        if (privilege && privilege->enabled)
        {
            enabled_count++;
            if (usedprivs) usedprivs[i].attrs |= SE_PRIVILEGE_USED_FOR_ACCESS;
        }
    }

    if (all_required)
        return (enabled_count == count);
    else
        return (enabled_count > 0);
}

/* SeSecurityPrivilege enabled: what ACCESS_SYSTEM_SECURITY needs on any object */
int token_system_security_enabled( struct token *token )
{
    const struct luid_attr security_priv = { SeSecurityPrivilege, 0 };

    return token_check_privileges( token, TRUE, &security_priv, 1, NULL );
}

/* a SID of the application package authority of this kind: a package's (S-1-15-2-...) or a capability's (S-1-15-3-...). Nothing else
 * may be one in a token: it would match the entries for a group, Administrators for one, that the token does not have */
static int is_app_sid( const struct sid *sid, unsigned int base_rid )
{
    static const unsigned char authority[6] = SECURITY_APP_PACKAGE_AUTHORITY;

    return sid->revision == SID_REVISION && sid->sub_count >= 2 && sid->sub_auth[0] == base_rid &&
           !memcmp( sid->id_auth, authority, sizeof(authority) );
}

/* The token's user and groups, not its AppContainer and capabilities: who is let in is asked with this one (token_access_check).
 * token_sid_present asks for the container's SIDs as well: for entries that deny, and for what a program's own files look like in
 * Unix (sd_to_mode in file.c), where nobody is let in by the answer */
static int token_user_sid_present( struct token *token, const struct sid *sid, int deny )
{
    struct group *group;

    /* B201: a deny-only user (disabled by filtering) matches deny ACEs only, never grants (nor makes the owner) */
    if (equal_sid( token->user, sid ) && (deny || !token->user_deny_only)) return TRUE;

    LIST_FOR_EACH_ENTRY( group, &token->groups, struct group, entry )
    {
        /* Disabled deny-only groups must still participate in deny ACEs, but
         * must never grant access, even if ENABLED is also present. */
        if (group->attrs & SE_GROUP_USE_FOR_DENY_ONLY)
        {
            if (!deny) continue;
        }
        else if (!(group->attrs & SE_GROUP_ENABLED)) continue;
        if (equal_sid( &group->sid, sid )) return TRUE;
    }

    return FALSE;
}

int token_sid_present( struct token *token, const struct sid *sid, int deny )
{
    struct group *group;

    if (token_user_sid_present( token, sid, deny )) return TRUE;

    /* (the token of another server, from its description, may hold what create_lowbox_token refuses) */
    if (token->app_container && is_app_sid( token->app_container, SECURITY_APP_PACKAGE_BASE_RID ))
    {
        if (equal_sid( token->app_container, sid )) return TRUE;
        if (equal_sid( &all_app_packages_sid, sid )) return TRUE;
    }

    LIST_FOR_EACH_ENTRY( group, &token->capabilities, struct group, entry )
    {
        if (!(group->attrs & SE_GROUP_ENABLED) || !is_app_sid( &group->sid, SECURITY_CAPABILITY_BASE_RID )) continue;
        if (equal_sid( &group->sid, sid )) return TRUE;
    }

    return FALSE;
}

/* the mandatory label of sd that applies to the object itself (not inherit-only; Windows honours the first): 1 with
 * *rid, *policy and *flags (each may be NULL). The one reader of labels, for objects and for files */
int sd_get_label( const struct security_descriptor *sd, unsigned int *rid, unsigned int *policy, unsigned char *flags )
{
    const struct acl *sacl;
    const struct ace *ace;
    unsigned int i;
    int present;

    if (!sd || !(sacl = sd_get_sacl( sd, &present )) || !present || !sacl) return 0;
    for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
    {
        const struct sid *sid = (const struct sid *)(ace + 1);

        /* an inherit-only label is for children, not this object (B158) */
        if (ace->type != SYSTEM_MANDATORY_LABEL_ACE_TYPE || (ace->flags & INHERIT_ONLY_ACE) || sid->sub_count != 1)
            continue;
        if (rid) *rid = sid->sub_auth[0];
        if (policy) *policy = ace->mask;
        if (flags) *flags = ace->flags;
        return 1;
    }
    return 0;
}

/* the rights a label of policy refuses a token below its level (B94): the type's own generic rights (label_mapping), as
 * Windows does; an object's mapped rights can add more (a process's and a thread's add the limited query right, which
 * Windows 11 grants a Low process on a Medium one). The one rule, for objects and for files (stored_sd_label_denied) */
unsigned int label_policy_denied( unsigned int policy, const struct generic_map *label_mapping )
{
    unsigned int denied = 0;

    if (!policy || (policy & SYSTEM_MANDATORY_LABEL_NO_WRITE_UP))
        denied |= (label_mapping->write & ~(READ_CONTROL | SYNCHRONIZE)) | WRITE_DAC | WRITE_OWNER | DELETE;
    if (policy & SYSTEM_MANDATORY_LABEL_NO_READ_UP)
        denied |= label_mapping->read & ~SYNCHRONIZE;
    if (policy & SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP)
        denied |= label_mapping->exec & ~(READ_CONTROL | SYNCHRONIZE);
    return denied;
}

/* Checks access to a security descriptor. 'sd' must have been validated by
 * caller. It returns STATUS_SUCCESS if call succeeded or an error indicating
 * the reason. 'status' parameter will indicate if access is granted or denied.
 *
 * If both returned value and 'status' are STATUS_SUCCESS then access is granted.
 */
static unsigned int token_access_check( struct token *token,
                                 const struct security_descriptor *sd,
                                 unsigned int desired_access,
                                 struct luid_attr *privs,
                                 unsigned int *priv_count,
                                 const struct generic_map *mapping,
                                 const struct generic_map *label_mapping,
                                 unsigned int *granted_access,
                                 unsigned int *status )
{
    static const struct sid owner_rights_sid =
        { SID_REVISION, 1, SECURITY_CREATOR_SID_AUTHORITY, { SECURITY_CREATOR_OWNER_RIGHTS_RID } };
    unsigned int current_access = 0;
    unsigned int denied_access = 0;
    unsigned int implicit_owner = 0;
    ULONG i;
    const struct acl *dacl;
    int dacl_present;
    const struct ace *ace;
    const struct sid *owner;
    int is_owner, restricted;
    unsigned int restricted_rights = ~0u;  /* the rights that the restricting SIDs count for */

    /* assume no access rights */
    *granted_access = 0;

    /* fail if desired_access contains generic rights */
    if (desired_access & (GENERIC_READ|GENERIC_WRITE|GENERIC_EXECUTE|GENERIC_ALL))
    {
        if (priv_count) *priv_count = 0;
        return STATUS_GENERIC_NOT_MAPPED;
    }

    dacl = sd_get_dacl( sd, &dacl_present );
    owner = sd_get_owner( sd );
    if (!owner || !sd_get_group( sd ))
    {
        if (priv_count) *priv_count = 0;
        return STATUS_INVALID_SECURITY_DESCR;
    }

    /* Mandatory integrity check: the object's mandatory label (sd_get_label, label_policy_denied) */
    {
        unsigned int obj_integrity, policy;

        if (sd_get_label( sd, &obj_integrity, &policy, NULL ) && token->integrity_rid < obj_integrity)
            denied_access |= label_policy_denied( policy, label_mapping );
    }

    if (!(desired_access & MAXIMUM_ALLOWED) && (desired_access & denied_access))
    {
        if (priv_count) *priv_count = 0;
        *granted_access = 0;
        *status = STATUS_ACCESS_DENIED;
        return STATUS_SUCCESS;
    }

    /* ACCESS_SYSTEM_SECURITY needs SeSecurityPrivilege enabled whatever the DACL, a NULL one too, as on Windows
     * (advapi32:security, a registry key's SACL); stock Wine granted it with the rest of an unprotected object */
    if ((desired_access & ACCESS_SYSTEM_SECURITY) && (!dacl_present || !dacl) &&
        !token_system_security_enabled( token ))
    {
        if (priv_count) *priv_count = 0;
        *status = STATUS_PRIVILEGE_NOT_HELD;
        return STATUS_SUCCESS;
    }

    /* 1: Grant desired access if the object is unprotected */
    if (!dacl_present || !dacl)
    {
        if (priv_count) *priv_count = 0;
        if (desired_access & MAXIMUM_ALLOWED)
            *granted_access = mapping->all & ~denied_access;
        else
            *granted_access = desired_access & ~denied_access;
        return *status = *granted_access == desired_access || (desired_access & MAXIMUM_ALLOWED) ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    }

    /* 2: Check if caller wants access to system security part. Note: access
     * is only granted if specifically asked for */
    if (desired_access & ACCESS_SYSTEM_SECURITY)
    {
        const struct luid_attr security_priv = { SeSecurityPrivilege, 0 };
        struct luid_attr retpriv = security_priv;
        if (token_check_privileges( token, TRUE, &security_priv, 1, &retpriv ))
        {
            if (priv_count)
            {
                /* assumes that there will only be one privilege to return */
                if (*priv_count >= 1)
                {
                    *priv_count = 1;
                    *privs = retpriv;
                }
                else
                {
                    *priv_count = 1;
                    return STATUS_BUFFER_TOO_SMALL;
                }
            }
            current_access |= ACCESS_SYSTEM_SECURITY;
            if (desired_access == current_access)
            {
                *granted_access = current_access;
                return *status = STATUS_SUCCESS;
            }
        }
        else
        {
            if (priv_count) *priv_count = 0;
            *status = STATUS_PRIVILEGE_NOT_HELD;
            return STATUS_SUCCESS;
        }
    }
    else if (priv_count) *priv_count = 0;

    /* 3: Check whether the token is the owner */
    /* NOTE: SeTakeOwnershipPrivilege is not checked for here - it is instead
     * checked when a "set owner" call is made, overriding the access rights
     * determined here. */
    is_owner = token_user_sid_present( token, owner, FALSE );  /* (a package that owns something owns it for nobody) */
    restricted = token->is_restricted || !list_empty( &token->restricted_sids );
    if (is_owner && !restricted)
    {
        /* An effective OWNER RIGHTS ACE replaces the implicit owner grant. */
        for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
            if (!(ace->flags & INHERIT_ONLY_ACE) &&
                (ace->type == ACCESS_ALLOWED_ACE_TYPE || ace->type == ACCESS_DENIED_ACE_TYPE) &&
                equal_sid( (const struct sid *)(ace + 1), &owner_rights_sid ))
                break;
        if (i == dacl->count) implicit_owner = (READ_CONTROL | WRITE_DAC) & ~denied_access;
        current_access |= implicit_owner;
    }

    /* 4: Grant rights according to the DACL */
    for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
    {
        const struct sid *sid = (const struct sid *)(ace + 1);
        int owner_ace;

        if (ace->flags & INHERIT_ONLY_ACE) continue;
        if (ace->type == ACCESS_ALLOWED_ACE_TYPE || ace->type == ACCESS_DENIED_ACE_TYPE)
            owner_ace = equal_sid( sid, &owner_rights_sid );
        else
            continue;

        switch (ace->type)
        {
        case ACCESS_DENIED_ACE_TYPE:
            if (owner_ace ? is_owner : token_sid_present( token, sid, TRUE ))
            {
                unsigned int access = map_access( ace->mask, mapping );
                if (desired_access & MAXIMUM_ALLOWED)
                    denied_access |= access & ~implicit_owner;
                else
                {
                    denied_access |= (access & ~current_access);
                    if (desired_access & access & ~implicit_owner) goto done;
                }
            }
            break;
        case ACCESS_ALLOWED_ACE_TYPE:
            /* An entry for a package or a capability lets nobody in by itself: Windows wants the user to be let in as well, by an entry of
             * his own (measured on Windows 11). Anybody can name any package in a token, so such an entry would open one user's
             * objects to another's programs. The container's own half, which narrows what the user has, is not checked here yet. */
            if (owner_ace ? is_owner && !restricted : token_user_sid_present( token, sid, FALSE ))
            {
                unsigned int access = map_access( ace->mask, mapping );
                if (desired_access & MAXIMUM_ALLOWED)
                    current_access |= access;
                else
                    current_access |= (access & ~denied_access);
            }
            break;
        }

        /* don't bother carrying on checking if we've already got all of
            * rights we need */
        if (desired_access == *granted_access)
            break;
    }

    if (restricted)
    {
        unsigned int restricted_allowed = 0;
        unsigned int restricted_denied = 0;

        /* B370, a token made with WRITE_RESTRICTED: only what writes, right by right as Windows 10 and 11 answer (AccessCheck and
         * opens, 2026-12-25): the type's own write rights that neither reading nor executing has, and always these three */
        if (token->write_restricted)
            restricted_rights = (label_mapping->write & ~(label_mapping->read | label_mapping->exec)) |
                                DELETE | WRITE_DAC | WRITE_OWNER;

        for (i = 0, ace = ace_first( dacl ); i < dacl->count; i++, ace = ace_next( ace ))
        {
            const struct sid *sid = (const struct sid *)(ace + 1);
            struct group *rg;
            int match = 0;

            if (ace->flags & INHERIT_ONLY_ACE) continue;

            LIST_FOR_EACH_ENTRY( rg, &token->restricted_sids, struct group, entry )
            {
                if (equal_sid( &rg->sid, sid ))
                {
                    match = 1;
                    break;
                }
            }
            if (!match) continue;

            switch (ace->type)
            {
            case ACCESS_DENIED_ACE_TYPE:
            {
                unsigned int access = map_access( ace->mask, mapping );
                if (desired_access & MAXIMUM_ALLOWED)
                    restricted_denied |= access;
                else
                {
                    restricted_denied |= (access & ~restricted_allowed);
                    if (desired_access & access & restricted_rights)
                    {
                        *status = STATUS_ACCESS_DENIED;
                        *granted_access = 0;
                        return STATUS_SUCCESS;
                    }
                }
                break;
            }
            case ACCESS_ALLOWED_ACE_TYPE:
            {
                unsigned int access = map_access( ace->mask, mapping );
                if (desired_access & MAXIMUM_ALLOWED)
                    restricted_allowed |= access;
                else
                    restricted_allowed |= (access & ~restricted_denied);
                break;
            }
            }
        }

        if (desired_access & MAXIMUM_ALLOWED)
            current_access &= (restricted_allowed & ~restricted_denied) | ~restricted_rights;
        else
        {
            if (desired_access & restricted_rights & ~restricted_allowed)
            {
                *status = STATUS_ACCESS_DENIED;
                *granted_access = 0;
                return STATUS_SUCCESS;
            }
            current_access &= restricted_allowed | ~restricted_rights;
        }
    }

done:
    if (desired_access & MAXIMUM_ALLOWED)
        *granted_access = current_access & ~denied_access;
    else
        if ((current_access & desired_access) == desired_access)
            *granted_access = current_access & desired_access;
        else
            *granted_access = 0;

    *status = *granted_access ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    return STATUS_SUCCESS;
}

const struct acl *token_get_default_dacl( struct token *token )
{
    return token->default_dacl;
}

const struct sid *token_get_owner( struct token *token )
{
    return token->owner;
}

const struct sid *token_get_primary_group( struct token *token )
{
    return token->primary_group;
}

unsigned int token_get_session_id( struct token *token )
{
    return token->session_id;
}

/* WineExplorer (B120): the identity of the process that manages a desktop (creates its top window) is kept with the
 * desktop. When that process died, only a process of the same user and session, with an integrity level at least as
 * high and a token that is neither an AppContainer's nor restricted, may take the desktop window over. */
struct sid *token_desktop_manager_user( struct token *token )
{
    return token ? memdup( token->user, sid_len( token->user )) : NULL;
}

unsigned int token_desktop_manager_il( struct token *token )
{
    return token->integrity_rid;
}

int token_may_take_desktop( struct token *token, const struct sid *user, unsigned int session, unsigned int il )
{
    if (!token || !user) return 0;
    /* B201: nor a token whose user filtering disabled (is_restricted counts restricting SIDs only) */
    if (token->app_container || token->is_restricted || token->user_deny_only) return 0;
    return equal_sid( token->user, user ) && token->session_id == session && token->integrity_rid >= il;
}

void token_get_ids( const struct token *token, struct luid *token_id, struct luid *modified_id )
{
    *token_id = token->token_id;
    *modified_id = token->modified_id;
}

/* B183: the descriptor of a holder's proxy object, standing in a session's server for an object of session 0 (X3's
 * remote process, X5's global section, B164's bridged pipe end): owner and group SYSTEM, and exactly what session 0
 * granted for everyone and for OWNER RIGHTS. The OWNER RIGHTS entry takes the owner's implicit READ_CONTROL |
 * WRITE_DAC away: a session's system role is SYSTEM in its own server, and so this owner. A handle made later can be
 * narrower, never wider */
struct security_descriptor *make_proxy_sd( unsigned int granted )
{
    static const struct sid owner_rights_sid =
        { SID_REVISION, 1, SECURITY_CREATOR_SID_AUTHORITY, { SECURITY_CREATOR_OWNER_RIGHTS_RID } };
    size_t sys_len = sid_len( &local_system_sid ), world_len = sid_len( &world_sid );
    size_t dacl_len = sizeof(struct acl) + 2 * sizeof(struct ace) + world_len + sid_len( &owner_rights_sid );
    struct security_descriptor *sd;
    struct acl *dacl;
    struct ace *ace;
    struct sid *sid;

    if (!(sd = mem_alloc( sizeof(*sd) + 2 * sys_len + dacl_len ))) return NULL;
    sd->control   = SE_DACL_PRESENT;
    sd->owner_len = sys_len;
    sd->group_len = sys_len;
    sd->sacl_len  = 0;
    sd->dacl_len  = dacl_len;
    sid = (struct sid *)(sd + 1);
    sid = copy_sid( sid, &local_system_sid );
    copy_sid( sid, &local_system_sid );
    dacl = (struct acl *)((char *)(sd + 1) + 2 * sys_len);
    dacl->revision = ACL_REVISION;
    dacl->pad1     = 0;
    dacl->size     = dacl_len;
    dacl->count    = 2;
    dacl->pad2     = 0;
    ace = set_ace( ace_first( dacl ), &world_sid, ACCESS_ALLOWED_ACE_TYPE, 0, granted );
    set_ace( ace_next( ace ), &owner_rights_sid, ACCESS_ALLOWED_ACE_TYPE, 0, granted );
    return sd;
}

/* B165: the descriptor Windows gives a named pipe made without one (measured on Windows 10 and 11 for Medium, Low,
 * elevated and SYSTEM tokens, WineExplorer's docs/B165_PIPE_DEFAULT_DACL.md): owner the token's owner, group its
 * primary group; FILE_ALL_ACCESS for SYSTEM, Administrators and the token's owner (the "creator", so Administrators
 * twice under an elevated token, as Windows writes it), FILE_GENERIC_READ for Everyone and anonymous; and below Medium
 * the token's integrity label (no write up), the ACE create_security_label_sd writes. token: the effective one */
struct security_descriptor *make_pipe_default_sd( struct token *token )
{
    const struct sid *owner = token_get_owner( token ), *group = token_get_primary_group( token );
    struct sid label_sid = { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { token->integrity_rid } };
    int labelled = token->integrity_rid < SECURITY_MANDATORY_MEDIUM_RID;
    size_t owner_len = sid_len( owner ), group_len = sid_len( group );
    size_t dacl_len = sizeof(struct acl) + 5 * sizeof(struct ace) + sid_len( &local_system_sid ) +
                      sid_len( &builtin_admins_sid ) + owner_len + sid_len( &world_sid ) +
                      sid_len( &anonymous_logon_sid );
    size_t sacl_len = labelled ? sizeof(struct acl) + sizeof(struct ace) + sid_len( &label_sid ) : 0;
    struct security_descriptor *sd;
    struct acl *acl;
    struct ace *ace;
    char *p;

    if (!(sd = mem_alloc( sizeof(*sd) + owner_len + group_len + sacl_len + dacl_len ))) return NULL;
    sd->control   = SE_DACL_PRESENT | (labelled ? SE_SACL_PRESENT : 0);
    sd->owner_len = owner_len;
    sd->group_len = group_len;
    sd->sacl_len  = sacl_len;
    sd->dacl_len  = dacl_len;
    p = (char *)(sd + 1);
    memcpy( p, owner, owner_len );
    memcpy( p + owner_len, group, group_len );
    p += owner_len + group_len;
    if (labelled)
    {
        acl = (struct acl *)p;
        acl->revision = ACL_REVISION;
        acl->pad1     = 0;
        acl->size     = sacl_len;
        acl->count    = 1;
        acl->pad2     = 0;
        set_ace( ace_first( acl ), &label_sid, SYSTEM_MANDATORY_LABEL_ACE_TYPE, 0, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP );
        p += sacl_len;
    }
    acl = (struct acl *)p;
    acl->revision = ACL_REVISION;
    acl->pad1     = 0;
    acl->size     = dacl_len;
    acl->count    = 5;
    acl->pad2     = 0;
    ace = set_ace( ace_first( acl ), &local_system_sid, ACCESS_ALLOWED_ACE_TYPE, 0, FILE_ALL_ACCESS );
    ace = set_ace( ace_next( ace ), &builtin_admins_sid, ACCESS_ALLOWED_ACE_TYPE, 0, FILE_ALL_ACCESS );
    ace = set_ace( ace_next( ace ), owner, ACCESS_ALLOWED_ACE_TYPE, 0, FILE_ALL_ACCESS );
    ace = set_ace( ace_next( ace ), &world_sid, ACCESS_ALLOWED_ACE_TYPE, 0, FILE_GENERIC_READ );
    set_ace( ace_next( ace ), &anonymous_logon_sid, ACCESS_ALLOWED_ACE_TYPE, 0, FILE_GENERIC_READ );
    return sd;
}

/* B183: the set_sd of every holder's proxy object: its descriptor only says what session 0 granted, and a change here
 * would change nothing at session 0 (success would be a lie) */
int proxy_set_sd( struct object *obj, const struct security_descriptor *sd, unsigned int set_info )
{
    set_error( STATUS_ACCESS_DENIED );
    return 0;
}

/* WineExplorer B300: the most a file's owner may get where the Unix mode gives it nothing, for this token. A file has no
 * integrity label here, so Windows' default one (Medium, no write up) is applied: measured, a Low owner gets
 * READ_CONTROL only. An AppContainer gets nothing (not measured). */
unsigned int token_implicit_owner_rights( struct token *token )
{
    if (token->app_container) return 0;
    /* whether or not elevation is enforced: this only ever adds rights to an open that has already failed */
    if (!token->primary && token->impersonation_level < SecurityImpersonation) return 0;
    if (token->integrity_rid < SECURITY_MANDATORY_MEDIUM_RID) return READ_CONTROL;
    return READ_CONTROL | WRITE_DAC;
}

/* The rights to check for a request: what was asked for, with the generic rights mapped. A process's and a thread's
 * rights that imply others (process_map_access, thread_map_access) are left as asked: Windows compares exactly those with
 * the descriptor and adds the implied ones to what it granted, so the caller adds them with map_obj_access after the
 * check (BXSRV-6). For every other type this is map_obj_access. */
unsigned int map_request_access( struct object *obj, unsigned int access )
{
    if (obj->ops->type == &process_type || obj->ops->type == &thread_type) return default_map_access( obj, access );
    return map_obj_access( obj, access );
}

/* check the rights asked for, as map_request_access gives them; a process's and a thread's granted rights come back
 * without the implied ones */
int check_object_access(struct token *token, struct object *obj, unsigned int *access)
{
    struct generic_map mapping;
    struct security_descriptor *sd;
    unsigned int status, limit, pipe_instance = 0, label_denied = 0, maximum = 0;
    int res;

    if (!token)
        token = current->token ? current->token : current->process->token;

    /* Identification-level impersonation is for reading the client's identity only. Windows fails every
     * object open with it, a registry key with access denied. */
    if (!token->primary && token->impersonation_level < SecurityImpersonation && elevation_enforced())
    {
        set_error( object_is_registry_key( obj ) ? STATUS_ACCESS_DENIED : STATUS_BAD_IMPERSONATION_LEVEL );
        return FALSE;
    }

    /* WineExplorer B300: a file opened for its owner's rights only never gives more than it was opened with, to any
     * handle: the first one, a duplicate or a reopened one. Before the descriptor, which a file may not have yet */
    if ((limit = file_owner_limit( obj )) || (limit = dir_owner_limit( obj )))
    {
        if (*access & ~(limit | MAXIMUM_ALLOWED))
        {
            set_error( STATUS_ACCESS_DENIED );
            return FALSE;
        }
        if (*access & MAXIMUM_ALLOWED) *access = limit;
    }

    mapping.all = map_request_access( obj, GENERIC_ALL );

    /* as on Windows, an enabled SeDebugPrivilege opens any process or thread, whatever its descriptor says; the
     * descriptors of the system role's processes would otherwise shut out an administrator */
    if (sysrun_active && (obj->ops->type == &process_type || obj->ops->type == &thread_type) &&
        token_has_privilege( token, SeDebugPrivilege ))
    {
        if (*access & MAXIMUM_ALLOWED) *access = mapping.all;
        return TRUE;
    }

    /* a key without a descriptor is checked against its default one while elevation is enforced */
    sd = obj->sd;
    if (!sd && elevation_enforced() && object_is_registry_key( obj )) sd = obj->ops->get_sd( obj );
    /* B369 (docs/SANDBOX_STEP_B.md): a file or folder has no descriptor until somebody asks for it, and none grants
     * everything. A confined token is judged against the one get_sd makes (the managed profile's, a stored one, else
     * the mode's), for the first handle, a duplicate with more rights and MAXIMUM_ALLOWED alike */
    if (token_is_confined( token ) && object_is_disk_file( obj ))
    {
        const struct security_descriptor *inherited;

        if (!(sd = obj->ops->get_sd( obj )))
        {
            set_error( STATUS_ACCESS_DENIED );
            return FALSE;
        }
        /* step 3 (stored_sd_inherited): the made one, of an entry without a descriptor of its own below a folder with one */
        if (sd == obj->sd && (inherited = stored_sd_object_inherited( obj )))
            sd = (struct security_descriptor *)inherited;
        /* step 3: below Medium, a file without a label counts as Medium with no write up (stored_sd_label_denied) */
        if ((label_denied = stored_sd_label_denied( sd, token->integrity_rid )))
        {
            if (map_access( *access, &obj->ops->type->mapping ) & label_denied & ~MAXIMUM_ALLOWED)
            {
                set_error( STATUS_ACCESS_DENIED );
                return FALSE;
            }
            maximum = *access & MAXIMUM_ALLOWED;
        }
    }
    /* a local pipe client end is checked against its pipe's descriptor (B159), by Windows' client rules (B179):
     * FILE_CREATE_PIPE_INSTANCE is not checked but granted, SYNCHRONIZE | FILE_READ_ATTRIBUTES always are */
    if (!sd && (sd = pipe_client_sd( obj ))) *access = pipe_client_request( obj, *access, &pipe_instance );
    if (!sd)
    {
        /* no descriptor grants all but the SACL, which needs the privilege (token_access_check) */
        if ((*access & ACCESS_SYSTEM_SECURITY) && !token_system_security_enabled( token ))
        {
            set_error( STATUS_PRIVILEGE_NOT_HELD );
            return FALSE;
        }
        if (*access & MAXIMUM_ALLOWED) *access = mapping.all;
        return TRUE;
    }

    mapping.read  = map_request_access( obj, GENERIC_READ );
    mapping.write = map_request_access( obj, GENERIC_WRITE );
    mapping.exec  = map_request_access( obj, GENERIC_EXECUTE );

    /* Mandatory integrity check: check if object has a mandatory label */
    {
        const struct acl *sacl;
        int sacl_present;
        sacl = sd_get_sacl( sd, &sacl_present );
        if (sacl_present && sacl)
        {
            const struct ace *ace;
            const struct sid *sid;
            unsigned int i;
            for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
            {
                /* an inherit-only label is for children, not this object (B158) */
                if (ace->type != SYSTEM_MANDATORY_LABEL_ACE_TYPE || (ace->flags & INHERIT_ONLY_ACE)) continue;
                sid = (const struct sid *)(ace + 1);
                if (sid->sub_count > 0)
                {
                    unsigned int obj_integrity = sid->sub_auth[sid->sub_count - 1];
                    if (token->integrity_rid < obj_integrity)
                    {
                        /* the type's own generic mapping (B94): a process's mapped rights add
                         * PROCESS_QUERY_LIMITED_INFORMATION to its read and write ones, which no label refuses */
                        const struct generic_map *raw = &obj->ops->type->mapping;
                        unsigned int write_mask = (raw->write & ~(READ_CONTROL | SYNCHRONIZE)) | WRITE_DAC | WRITE_OWNER | DELETE;
                        if (*access & write_mask)
                        {
                            set_error( STATUS_ACCESS_DENIED );
                            return FALSE;
                        }
                    }
                }
            }
        }
    }

    res = token_access_check( token, sd, *access, NULL, NULL,
                              &mapping, &obj->ops->type->mapping, access, &status ) == STATUS_SUCCESS &&
          status == STATUS_SUCCESS;

    if (!res) set_error( STATUS_ACCESS_DENIED );
    else *access |= pipe_instance;
    if (res && maximum) *access &= ~label_denied;
    return res;
}


/* create a security token */
DECL_HANDLER(create_token)
{
    struct token *token;
    struct object_params params;
    struct sid *user;
    struct sid *owner;
    struct sid *primary_group;
    struct sid_attrs *groups;
    struct luid_attr *privs;
    struct acl *dacl = NULL;
    unsigned int i;
    data_size_t data_size, groups_size;
    struct acl *default_dacl = NULL;
    unsigned int *attrs;
    struct sid *sid;

    /* native NtCreateToken needs SeCreateTokenPrivilege, which no Wine token has; without this check a limited
     * process could make itself an administrator token and impersonate it, past every access check */
    if (elevation_enforced() && !token_has_privilege( current->process->token, SeCreateTokenPrivilege ))
    {
        set_error( STATUS_PRIVILEGE_NOT_HELD );
        return;
    }

    if (!get_req_object_attributes( &params )) return;
    if (params.root) release_object( params.root );  /* unused */

    user = (struct sid *)get_req_data_after_objattr( &params, &data_size );

    if (!user || !sid_valid_size( user, data_size ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    data_size -= sid_len( user );

    owner = (struct sid *)((char *)user + sid_len( user ));
    if (!sid_valid_size( owner, data_size ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    data_size -= sid_len( owner );

    primary_group = (struct sid *)((char *)owner + sid_len( owner ));
    if (!sid_valid_size( primary_group, data_size ))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    data_size -= sid_len( primary_group );

    groups_size = req->group_count * sizeof( attrs[0] );

    if (data_size < groups_size)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    groups = mem_alloc( req->group_count * sizeof( groups[0] ) );
    if (!groups) return;

    attrs = (unsigned int *)((char *)primary_group + sid_len( primary_group ));
    sid = (struct sid *)&attrs[req->group_count];

    for (i = 0; i < req->group_count; i++)
    {
        groups[i].attrs = attrs[i];
        groups[i].sid = sid;

        if (!sid_valid_size( sid, data_size - groups_size ))
        {
            free( groups );
            set_error( STATUS_INVALID_PARAMETER );
            return;
        }

        groups_size += sid_len( sid );
        sid = (struct sid *)((char *)sid + sid_len( sid ));
    }

    data_size -= groups_size;

    if (data_size < req->priv_count * sizeof( privs[0] ))
    {
        free( groups );
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }

    privs = (struct luid_attr *)((char *)attrs + groups_size);
    data_size -= req->priv_count * sizeof( privs[0] );

    if (data_size)
    {
        dacl = (struct acl *)((char *)privs + req->priv_count * sizeof(privs[0]));
        if (!acl_is_valid( dacl, data_size ))
        {
            free( groups );
            set_error( STATUS_INVALID_PARAMETER );
            return;
        }
    }
    else
        dacl = default_dacl = create_default_dacl( user );

    token = create_token( req->primary, default_session_id, user, owner, primary_group, groups,
                          req->group_count, privs, req->priv_count, dacl, NULL,
                          req->impersonation_level, TokenElevationTypeFull );
    if (token)
    {
        /* honor the authentication id supplied by the privileged caller */
        token->auth_id = req->auth_id;
        reply->token = alloc_handle( current->process, token, req->access, params.attr );
        release_object( token );
    }
    free( default_dacl );
    free( groups );
}


/* does an open of a token ask only to read it? (MAXIMUM_ALLOWED and the generic rights that include more do not) */
static int token_access_is_query( unsigned int access )
{
    if (access & MAXIMUM_ALLOWED) return 0;
    access = map_access( access, &token_type.mapping );
    return !(access & ~(TOKEN_QUERY | TOKEN_QUERY_SOURCE | READ_CONTROL));
}

/* BWO-9: a handle to the token of owner (its primary token, or a thread's) for the current process. A holder that
 * does not dominate a protected owner is held to its token mask (protection_token_mask): a right outside it asked
 * for explicitly refuses the open (5), MAXIMUM_ALLOWED resolves inside it; within the mask the token's descriptor
 * decides as for any token. Lab builds only in effect: no shipped process is protected. */
static obj_handle_t open_token_handle( struct process *owner, struct token *token, unsigned int access,
                                       unsigned int attr )
{
    unsigned int mask = protection_token_mask( owner, current->process );

    if (mask == ~0u) return alloc_handle( current->process, token, access, attr );
    access = map_obj_access( &token->obj, access );
    if (!access || (access & ~(mask | MAXIMUM_ALLOWED)))
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    if (!check_object_access( NULL, &token->obj, &access )) return 0;
    if (!(access &= mask))
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    return alloc_handle_no_access_check( current->process, token, access, attr );
}

/* open a security token */
DECL_HANDLER(open_token)
{
    /* Windows needs only the limited query right on the process or thread (OpenProcessToken from Low integrity works
     * there), and the token's own descriptor decides the rest. With elevation enforced, so does this server for a
     * token that has Windows' descriptor (R7): the system role's (token_protect_system) and elevated primary tokens
     * (token_protect_elevated), marked windows_sd. Any other token, also one with a DACL (most have the default DACL
     * that came with their label, which grants their user everything, and an elevated client's impersonation copy
     * has one too), keeps the stricter rule: the limited right opens it only for reading; duplicating, impersonating,
     * assigning or adjusting needs the full query right. */
    unsigned int query = sysrun_active && elevation_enforced();
    unsigned int read_only = token_access_is_query( req->access );

    if (req->flags & OPEN_TOKEN_THREAD)
    {
        struct thread *thread = get_thread_from_handle( req->handle, query ? THREAD_QUERY_LIMITED_INFORMATION : 0 );

        if (thread && query && !read_only && thread->token && !thread->token->windows_sd)
        {
            release_object( thread );
            thread = get_thread_from_handle( req->handle, THREAD_QUERY_INFORMATION );
        }
        if (thread)
        {
            if (thread->token)
            {
                if (!thread->token->primary && thread->token->impersonation_level <= SecurityAnonymous)
                    set_error( STATUS_CANT_OPEN_ANONYMOUS );
                else
                {
                    /* OpenAsSelf: the access check uses the process token, which matters when the caller is
                     * impersonating at identification level (a pipe server reading its client's identity) */
                    struct token *target = thread->token, *impersonated = current->token;
                    if (req->flags & OPEN_TOKEN_AS_SELF) current->token = NULL;
                    reply->token = open_token_handle( thread->process, target, req->access, req->attributes );
                    current->token = impersonated;
                }
            }
            else
                set_error( STATUS_NO_TOKEN );
            release_object( thread );
        }
    }
    else
    {
        struct process *process = get_process_from_handle( req->handle, query ? PROCESS_QUERY_LIMITED_INFORMATION : 0 );

        if (process && query && !read_only && process->token && !process->token->windows_sd)
        {
            release_object( process );
            process = get_process_from_handle( req->handle, PROCESS_QUERY_INFORMATION );
        }
        if (process)
        {
            if (process->token)
                reply->token = open_token_handle( process, process->token, req->access, req->attributes );
            else
                set_error( STATUS_NO_TOKEN );
            release_object( process );
        }
    }
}

/* adjust the privileges held by a token */
DECL_HANDLER(adjust_token_privileges)
{
    struct token *token;
    unsigned int access = TOKEN_ADJUST_PRIVILEGES;

    if (req->get_modified_state) access |= TOKEN_QUERY;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 access, &token_ops )))
    {
        const struct luid_attr *privs = get_req_data();
        struct luid_attr *modified_privs = NULL;
        unsigned int priv_count = get_req_data_size() / sizeof(*privs);
        unsigned int modified_priv_count = 0;

        if (req->get_modified_state && !req->disable_all)
        {
            unsigned int i;
            /* count modified privs */
            for (i = 0; i < priv_count; i++)
            {
                struct privilege *privilege = token_find_privilege( token, privs[i].luid, FALSE );
                if (privilege && req->get_modified_state)
                    modified_priv_count++;
            }
            reply->len = modified_priv_count;
            modified_priv_count = min( modified_priv_count, get_reply_max_size() / sizeof(*modified_privs) );
            if (modified_priv_count)
                modified_privs = set_reply_data_size( modified_priv_count * sizeof(*modified_privs) );
        }
        reply->len = modified_priv_count * sizeof(*modified_privs);

        if (req->disable_all)
            token_disable_privileges( token );
        else
            token_adjust_privileges( token, privs, priv_count, modified_privs, modified_priv_count );

        release_object( token );
    }
}

/* retrieves the list of privileges that may be held be the token */
DECL_HANDLER(get_token_privileges)
{
    struct token *token;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 TOKEN_QUERY,
                                                 &token_ops )))
    {
        int priv_count = 0;
        struct luid_attr *privs;
        struct privilege *privilege;

        LIST_FOR_EACH_ENTRY( privilege, &token->privileges, struct privilege, entry )
            priv_count++;

        reply->len = priv_count * sizeof(*privs);
        if (reply->len <= get_reply_max_size())
        {
            privs = set_reply_data_size( priv_count * sizeof(*privs) );
            if (privs)
                LIST_FOR_EACH_ENTRY( privilege, &token->privileges, struct privilege, entry )
                    *privs++ = luid_and_attr_from_privilege( privilege );
        }
        else
            set_error(STATUS_BUFFER_TOO_SMALL);

        release_object( token );
    }
}

/* creates a duplicate of the token */
DECL_HANDLER(duplicate_token)
{
    struct token *src_token;
    struct object_params params;

    if (!get_req_object_attributes( &params )) return;

    if ((src_token = (struct token *)get_handle_obj( current->process, req->handle,
                                                     TOKEN_DUPLICATE,
                                                     &token_ops )))
    {
        struct token *token = token_duplicate( src_token, req->primary, req->impersonation_level, params.sd, NULL, 0, NULL, 0, TRUE );
        if (token)
        {
            unsigned int access = req->access ? req->access : get_handle_access( current->process, req->handle );
            reply->new_handle = alloc_handle_no_access_check( current->process, token, access, params.attr );
            release_object( token );
        }
        release_object( src_token );
    }
    if (params.root) release_object( params.root );
}

/* the groups that a UAC filtered token keeps for deny only: Administrators, the privileged domain groups
 * (S-1-5-21-a-b-c-RID) and the privileged builtin aliases */
static int sid_is_uac_filtered( const struct sid *sid )
{
    static const unsigned int domain_rids[] = { 512, 516, 517, 518, 519, 520, 521, 526, 527 };
    static const unsigned int alias_rids[] = { 544, 548, 549, 550, 551, 556, 569 };
    unsigned int i;

    if (memcmp( sid->id_auth, local_user_sid.id_auth, sizeof(sid->id_auth) )) return 0;
    if (sid->sub_count == 5 && sid->sub_auth[0] == SECURITY_NT_NON_UNIQUE)
    {
        for (i = 0; i < ARRAY_SIZE(domain_rids); i++) if (sid->sub_auth[4] == domain_rids[i]) return 1;
    }
    else if (sid->sub_count == 2 && sid->sub_auth[0] == SECURITY_BUILTIN_DOMAIN_RID)
    {
        for (i = 0; i < ARRAY_SIZE(alias_rids); i++) if (sid->sub_auth[1] == alias_rids[i]) return 1;
    }
    return 0;
}

/* the privileges a UAC filtered token keeps */
static int privilege_is_lua( struct luid luid )
{
    return is_equal_luid( luid, SeChangeNotifyPrivilege ) || is_equal_luid( luid, SeShutdownPrivilege ) ||
           is_equal_luid( luid, SeUndockPrivilege ) || is_equal_luid( luid, SeIncreaseWorkingSetPrivilege ) ||
           is_equal_luid( luid, SeTimeZonePrivilege );
}

/* native filter_token: DISABLE_MAX_PRIVILEGE keeps only SeChangeNotify; LUA_TOKEN: Administrators and the other
 * UAC filtered groups deny-only and the privileges cut to the filtered five. The type and the integrity stay:
 * Windows 11 keeps an elevated token Full and High with LUA_TOKEN and reports it not elevated (measured 2026-12-02
 * and 12-03, 64 and 32 bit), while a token narrowed every other way (Administrators deny-only, restricting SIDs,
 * DISABLE_MAX_PRIVILEGE, all three, Low) stays elevated: TokenIsElevated is a mark of LUA_TOKEN (lua_filtered), not
 * of the rights left. The elevation gates read the elevated state, not the type: the server's
 * token_is_elevated and the system group need Administrators enabled, TokenIsElevated and the assignment and
 * impersonation gates follow token_full_elevated, CreateProcess asks for elevation by TokenIsElevated; registry virtualization stays off
 * for a Full token (Windows: virtualization not allowed in such a token), and the broker elevates only a Limited
 * caller (a filtered Full one is refused: its linked token is the limited one) */
static void token_apply_filter( struct token *token, unsigned int flags )
{
    if (flags & (DISABLE_MAX_PRIVILEGE | LUA_TOKEN)) allocate_luid( &token->modified_id );
    if (flags & DISABLE_MAX_PRIVILEGE)
    {
        struct list *cursor, *cursor_next;
        LIST_FOR_EACH_SAFE( cursor, cursor_next, &token->privileges )
        {
            struct privilege *privilege = LIST_ENTRY( cursor, struct privilege, entry );
            if (!is_equal_luid( privilege->luid, SeChangeNotifyPrivilege ))
                privilege_remove( privilege );
        }
    }

    if (flags & LUA_TOKEN)
    {
        struct list *cursor, *cursor_next;
        struct group *group;
        struct sid *owner;

        token->lua_filtered = 1;
        LIST_FOR_EACH_ENTRY( group, &token->groups, struct group, entry )
        {
            /* deny-only and nothing else, as on Windows (Administrators 0x10 in Windows 11's limited token and in an
             * elevated one filtered with LUA_TOKEN): neither mandatory nor an owner any more */
            if (sid_is_uac_filtered( &group->sid )) group->attrs = SE_GROUP_USE_FOR_DENY_ONLY;
        }
        LIST_FOR_EACH_SAFE( cursor, cursor_next, &token->privileges )
        {
            struct privilege *privilege = LIST_ENTRY( cursor, struct privilege, entry );
            if (!privilege_is_lua( privilege->luid )) privilege_remove( privilege );
        }
        /* B134: Administrators, an elevated token's owner, is deny-only now: the user owns and the default DACL
         * stays, as on Windows (Windows 11, an elevated token filtered with LUA_TOKEN, measured 2026-12-02) */
        if (sid_is_uac_filtered( token->owner ) && (owner = memdup( token->user, sid_len( token->user ))))
        {
            free( token->owner );
            token->owner = owner;
        }
    }
}

/* native LSA filtered (UAC) token: only SeChangeNotify (enabled), SeShutdown, SeUndock,
 * SeIncreaseWorkingSet and SeTimeZone (disabled) */
void token_make_filtered( struct token *token )
{
    struct list *cursor, *cursor_next;

    token_apply_filter( token, LUA_TOKEN );
    token->elevation = TokenElevationTypeLimited;
    if (token->integrity_rid > SECURITY_MANDATORY_MEDIUM_RID)
    {
        struct sid med_label = { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { SECURITY_MANDATORY_MEDIUM_RID } };
        token_assign_label( token, &med_label );
    }
    LIST_FOR_EACH_SAFE( cursor, cursor_next, &token->privileges )
    {
        struct privilege *privilege = LIST_ENTRY( cursor, struct privilege, entry );
        if (is_equal_luid( privilege->luid, SeChangeNotifyPrivilege )) continue;
        if (is_equal_luid( privilege->luid, SeShutdownPrivilege ) ||
            is_equal_luid( privilege->luid, SeUndockPrivilege ))
            privilege->def = privilege->enabled = FALSE;
        else
            privilege_remove( privilege );
    }
    privilege_add( token, SeIncreaseWorkingSetPrivilege, FALSE );
    privilege_add( token, SeTimeZonePrivilege, FALSE );
    allocate_luid( &token->modified_id );
}

/* an administrator's token that is not split, as in Safe Mode where User Account Control does not run: all its
 * groups and privileges stay, and it is the full (elevated) one, with the filtered half as its linked token, as the
 * full token the broker hands out (docs/SAFE_MODE_ELEVATED_DESKTOP.md) */
void token_make_full( struct token *token )
{
    token->elevation = TokenElevationTypeFull;
    token->lua_filtered = 0;  /* the full token itself, not a filtered copy */
    token_assign_label( token, &high_label_sid );
    token_set_owner_dacl( token, TRUE );  /* B134 */
    allocate_luid( &token->modified_id );
}

/* set when this server gave its user a standard token: tokens derived from it (a filtered copy is Limited
 * again) must not get a linked full token or an administrator grant */
int standard_user_session;

/* a standard user (not in the administrator group): the filtered token without Administrators and without a
 * split, so TokenElevationType is Default as for a non-split token on Windows; the other UAC filtered groups stay
 * for deny only */
void token_make_standard( struct token *token )
{
    struct group *group, *next;

    standard_user_session = 1;

    LIST_FOR_EACH_ENTRY_SAFE( group, next, &token->groups, struct group, entry )
    {
        if (equal_sid( &group->sid, &builtin_admins_sid ))
        {
            list_remove( &group->entry );
            free( group );
        }
        else if (sid_is_uac_filtered( &group->sid ))
        {
            group->attrs &= ~(SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT);
            group->attrs |= SE_GROUP_USE_FOR_DENY_ONLY;
        }
    }
    token->elevation = TokenElevationTypeDefault;
    allocate_luid( &token->modified_id );
}

/* creates a restricted version of a token */
DECL_HANDLER(filter_token)
{
    struct token *src_token;

    if ((src_token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_DUPLICATE, &token_ops )))
    {
        const struct luid_attr *filter_privileges = get_req_data();
        unsigned int priv_count, group_count, restrict_count;
        const struct sid *filter_groups;
        const struct sid *restrict_groups;
        data_size_t total_size = get_req_data_size();
        data_size_t priv_size = min( req->privileges_size, total_size );
        data_size_t disable_size = min( req->disable_sids_size, total_size - priv_size );
        data_size_t restrict_size = total_size - priv_size - disable_size;
        struct token *token;

        priv_count = priv_size / sizeof(struct luid_attr);
        filter_groups = (const struct sid *)((char *)filter_privileges + priv_size);
        group_count = get_sid_count( filter_groups, disable_size );
        restrict_groups = (const struct sid *)((char *)filter_groups + disable_size);
        restrict_count = get_sid_count( restrict_groups, restrict_size );

        /* B370: the flag never loosens a token that is restricted already; Windows refuses it there (Windows 11, measured) */
        if ((req->flags & WRITE_RESTRICTED) && (src_token->is_restricted || !list_empty( &src_token->restricted_sids )))
        {
            set_error( STATUS_INVALID_PARAMETER );
            release_object( src_token );
            return;
        }

        token = token_duplicate( src_token, src_token->primary, src_token->impersonation_level, NULL,
                                 filter_privileges, priv_count, filter_groups, group_count, FALSE );
        if (token)
        {
            token_apply_filter( token, req->flags );

            /* without the flag, filtering makes a write-restricted token a fully restricted one, as on Windows. With the flag
             * and no restricting SIDs nobody grants the writing: such a token reads as its user and writes nowhere */
            token->write_restricted = (req->flags & WRITE_RESTRICTED) != 0;
            token->is_restricted = (src_token->is_restricted || restrict_count > 0 || token->write_restricted);

            /* (one with the flag and no restricting SIDs has none to intersect with: it takes the new ones) */
            if ((src_token->is_restricted && !src_token->write_restricted) || !list_empty( &src_token->restricted_sids ))
            {
                if (restrict_count)
                {
                    struct list *cursor, *cursor_next;
                    LIST_FOR_EACH_SAFE( cursor, cursor_next, &token->restricted_sids )
                    {
                        struct group *rg = LIST_ENTRY( cursor, struct group, entry );
                        const struct sid *s = restrict_groups;
                        unsigned int j, matched = 0;
                        for (j = 0; j < restrict_count; j++)
                        {
                            if (equal_sid( &rg->sid, s )) { matched = 1; break; }
                            s = (const struct sid *)((const char *)s + sid_len( s ));
                        }
                        if (!matched)
                        {
                            list_remove( &rg->entry );
                            free( rg );
                        }
                    }
                    if (list_empty( &token->restricted_sids ))
                    {
                        static const struct sid null_sid = { SID_REVISION, 1, SECURITY_NULL_SID_AUTHORITY, { SECURITY_NULL_RID } };
                        size_t size = max( sizeof(struct group), offsetof( struct group, sid.sub_auth[1] ) );
                        struct group *res_group = mem_alloc( size );
                        if (!res_group)
                        {
                            set_error( STATUS_NO_MEMORY );
                            release_object( token );
                            release_object( src_token );
                            return;
                        }
                        res_group->attrs = SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;
                        copy_sid( &res_group->sid, &null_sid );
                        list_add_tail( &token->restricted_sids, &res_group->entry );
                    }
                }
            }
            else if (restrict_count)
            {
                const struct sid *sid = restrict_groups;
                unsigned int i;
                for (i = 0; i < restrict_count; i++)
                {
                    struct group *existing;
                    int found = 0;
                    LIST_FOR_EACH_ENTRY( existing, &token->restricted_sids, struct group, entry )
                    {
                        if (equal_sid( &existing->sid, sid )) { found = 1; break; }
                    }
                    if (!found)
                    {
                        size_t size = offsetof( struct group, sid.sub_auth[sid->sub_count] );
                        struct group *res_group = mem_alloc( size );
                        if (!res_group)
                        {
                            set_error( STATUS_NO_MEMORY );
                            release_object( token );
                            release_object( src_token );
                            return;
                        }
                        res_group->attrs = SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;
                        copy_sid( &res_group->sid, sid );
                        list_add_tail( &token->restricted_sids, &res_group->entry );
                    }
                    sid = (const struct sid *)((char *)sid + sid_len( sid ));
                }
            }

            {
                unsigned int access = get_handle_access( current->process, req->handle );
                reply->new_handle = alloc_handle_no_access_check( current->process, token, access, 0 );
                release_object( token );
            }
        }
        release_object( src_token );
    }
}

/* creates a LowBox (AppContainer) token */
DECL_HANDLER(create_lowbox_token)
{
    struct token *src_token, *token;

    if ((src_token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_DUPLICATE, &token_ops )))
    {
        const struct sid *package_sid = get_req_data();
        data_size_t package_sid_size = min( req->package_sid_size, get_req_data_size() );
        const struct sid *capabilities_data = (const struct sid *)((char *)package_sid + package_sid_size);
        data_size_t capabilities_size = get_req_data_size() - package_sid_size;
        struct sid low_label_sid = { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { SECURITY_MANDATORY_LOW_RID } };

        const struct sid *capability = capabilities_data;
        data_size_t left = capabilities_size;

        /* as on Windows (11, measured): only capabilities, and no other SID as the package */
        while (left && sid_valid_size( capability, left ) && is_app_sid( capability, SECURITY_CAPABILITY_BASE_RID ))
        {
            left -= sid_len( capability );
            capability = (const struct sid *)((const char *)capability + sid_len( capability ));
        }
        if (left || !package_sid_size || !sid_valid_size( package_sid, package_sid_size ) ||
            !is_app_sid( package_sid, SECURITY_APP_PACKAGE_BASE_RID ))
        {
            set_error( STATUS_INVALID_PARAMETER );
            release_object( src_token );
            return;
        }

        token = token_duplicate( src_token, src_token->primary, src_token->impersonation_level, NULL,
                                 NULL, 0, NULL, 0, FALSE );
        if (token)
        {
            unsigned int access;

            struct privilege *priv, *next_priv;

            token->app_container = memdup( package_sid, sid_len( package_sid ) );
            token_assign_label( token, &low_label_sid );
            /* an AppContainer token keeps only SeChangeNotifyPrivilege and SeIncreaseWorkingSetPrivilege, whatever
             * its source held (measured on Windows 10: NtCreateLowBoxToken from an elevated administrator's token
             * of 24 privileges gives 2, SeChangeNotify enabled, SeIncreaseWorkingSet disabled) */
            LIST_FOR_EACH_ENTRY_SAFE( priv, next_priv, &token->privileges, struct privilege, entry )
                if (!is_equal_luid( priv->luid, SeChangeNotifyPrivilege ) &&
                    !is_equal_luid( priv->luid, SeIncreaseWorkingSetPrivilege ))
                    privilege_remove( priv );

            /* Add capabilities */
            while (capabilities_size > 0)
            {
                size_t size;
                struct group *cap;

                if (!sid_valid_size( capabilities_data, capabilities_size )) break;
                size = offsetof( struct group, sid.sub_auth[capabilities_data->sub_count] );
                cap = mem_alloc( size );
                if (cap)
                {
                    cap->attrs = SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;
                    copy_sid( &cap->sid, capabilities_data );
                    list_add_tail( &token->capabilities, &cap->entry );
                }
                capabilities_size -= sid_len( capabilities_data );
                capabilities_data = (const struct sid *)((char *)capabilities_data + sid_len( capabilities_data ));
            }

            access = req->access ? req->access : get_handle_access( current->process, req->handle );
            reply->token_handle = alloc_handle_no_access_check( current->process, token, access, 0 );
            release_object( token );
        }
        release_object( src_token );
    }
}

/* checks the specified privileges are held by the token */
DECL_HANDLER(check_token_privileges)
{
    struct token *token;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 TOKEN_QUERY,
                                                 &token_ops )))
    {
        unsigned int count = get_req_data_size() / sizeof(struct luid_attr);

        if (!token->primary && token->impersonation_level <= SecurityAnonymous)
            set_error( STATUS_BAD_IMPERSONATION_LEVEL );
        else if (get_reply_max_size() >= count * sizeof(struct luid_attr))
        {
            struct luid_attr *usedprivs = set_reply_data_size( count * sizeof(*usedprivs) );
            reply->has_privileges = token_check_privileges( token, req->all_required, get_req_data(), count, usedprivs );
        }
        else
            set_error( STATUS_BUFFER_OVERFLOW );
        release_object( token );
    }
}

/* checks that a user represented by a token is allowed to access an object
 * represented by a security descriptor */
DECL_HANDLER(access_check)
{
    data_size_t sd_size = get_req_data_size();
    const struct security_descriptor *sd = get_req_data();
    struct token *token;

    if (!sd_is_valid( sd, sd_size ))
    {
        set_error( STATUS_ACCESS_VIOLATION );
        return;
    }

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 TOKEN_QUERY,
                                                 &token_ops )))
    {
        unsigned int status;
        struct luid_attr priv;
        unsigned int priv_count = 1;

        memset(&priv, 0, sizeof(priv));

        /* only impersonation tokens may be used with this function */
        if (token->primary)
        {
            set_error( STATUS_NO_IMPERSONATION_TOKEN );
            release_object( token );
            return;
        }
        /* anonymous impersonation tokens can't be used */
        if (token->impersonation_level <= SecurityAnonymous)
        {
            set_error( STATUS_BAD_IMPERSONATION_LEVEL );
            release_object( token );
            return;
        }

        status = token_access_check( token, sd, req->desired_access, &priv, &priv_count, &req->mapping,
                                     &req->mapping, &reply->access_granted, &reply->access_status );

        reply->privileges_len = priv_count*sizeof(struct luid_attr);

        if ((priv_count > 0) && (reply->privileges_len <= get_reply_max_size()))
        {
            struct luid_attr *privs = set_reply_data_size( priv_count * sizeof(*privs) );
            memcpy( privs, &priv, sizeof(priv) );
        }

        set_error( status );
        release_object( token );
    }
}

/* retrieves an SID from the token */
DECL_HANDLER(get_token_sid)
{
    struct token *token;

    reply->sid_len = 0;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_QUERY, &token_ops )))
    {
        const struct sid *sid = NULL;

        switch (req->which_sid)
        {
        case TokenUser:
            assert(token->user);
            sid = token->user;
            if (token->user_deny_only) reply->attributes = SE_GROUP_USE_FOR_DENY_ONLY;  /* B201, as on Windows */
            break;
        case TokenPrimaryGroup:
            sid = token->primary_group;
            break;
        case TokenOwner:
            sid = token->owner;
            break;
        case TokenAppContainerSid:
            sid = token->app_container;
            break;
        default:
            set_error( STATUS_INVALID_PARAMETER );
            break;
        }

        if (sid)
        {
            reply->sid_len = sid_len( sid );
            if (reply->sid_len <= get_reply_max_size()) set_reply_data( sid, reply->sid_len );
            else set_error( STATUS_BUFFER_TOO_SMALL );
        }
        release_object( token );
    }
}

/* retrieves the groups that the user represented by the token belongs to */
DECL_HANDLER(get_token_groups)
{
    struct token *token;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_QUERY, &token_ops )))
    {
        unsigned int group_count = 0;
        const struct group *group;
        const struct list *group_list = (req->which_groups == 1) ? &token->restricted_sids : &token->groups;

        LIST_FOR_EACH_ENTRY( group, group_list, const struct group, entry )
        {
            if (req->attr_mask && !(group->attrs & req->attr_mask)) continue;
            group_count++;
            reply->sid_len += sid_len( &group->sid );
        }
        reply->attr_len = sizeof(unsigned int) * group_count;

        if (reply->attr_len + reply->sid_len <= get_reply_max_size())
        {
            unsigned int *attr_ptr = set_reply_data_size( reply->attr_len + reply->sid_len );
            struct sid *sid = (struct sid *)(attr_ptr + group_count);

            if (attr_ptr)
            {
                LIST_FOR_EACH_ENTRY( group, group_list, const struct group, entry )
                {
                    if (req->attr_mask && !(group->attrs & req->attr_mask)) continue;
                    sid = copy_sid( sid, &group->sid );
                    *attr_ptr++ = group->attrs;
                }
            }
        }
        else set_error( STATUS_BUFFER_TOO_SMALL );

        release_object( token );
    }
}

DECL_HANDLER(get_token_info)
{
    struct token *token;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_QUERY, &token_ops )))
    {
        reply->token_id = token->token_id;
        reply->modified_id = token->modified_id;
        reply->auth_id = token->auth_id;
        reply->session_id = token->session_id;
        reply->primary = token->primary;
        reply->impersonation_level = token->impersonation_level;
        reply->elevation_type = token->elevation;
        /* Tokens with TokenElevationTypeDefault are considered elevated for the
           purposes of GetTokenInformation(TokenElevation) if they belong to the
           admins group. */
        if (token->elevation == TokenElevationTypeDefault)
            reply->is_elevated = token_sid_present( token, &builtin_admins_sid, FALSE );
        else
            reply->is_elevated = token_full_elevated( token );
        reply->group_count = list_count( &token->groups );
        reply->privilege_count = list_count( &token->privileges );
        reply->integrity_rid = token->integrity_rid;
        reply->is_app_container = (token->app_container != NULL);
        reply->is_restricted = token->is_restricted || !list_empty( &token->restricted_sids );
        /* for a Unix program, which runs with the token's group but without the token */
        reply->keep_group = token_system_group_mode( token );
        release_object( token );
    }
}

DECL_HANDLER(set_token_integrity_level)
{
    struct token *token;

    if ((token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_ADJUST_DEFAULT, &token_ops )))
    {
        struct sid label_sid = { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { req->integrity_rid } };
        int kept;

        /* raising the integrity level needs SeTcbPrivilege, lowering does not */
        if (elevation_enforced() && req->integrity_rid > token->integrity_rid &&
            !token_has_privilege( current->process->token, SeTcbPrivilege ))
        {
            set_error( STATUS_PRIVILEGE_NOT_HELD );
            release_object( token );
            return;
        }
        kept = token_keeps_system_group( token );
        /* lowering disables what the new level could not enable (token_assign_label), so a Low copy of an elevated
         * token no longer impersonates its High parent (token_impersonation_level, WineExplorer B99) */
        token_assign_label( token, &label_sid );
        if (kept && !token_keeps_system_group( token )) processes_lose_system_group( token );
        release_object( token );
    }
}

DECL_HANDLER(get_token_default_dacl)
{
    struct token *token;

    if (!(token = (struct token *)get_handle_obj( current->process, req->handle,
                                                  TOKEN_QUERY, &token_ops )))
        return;

    if (token->default_dacl)
    {
        reply->acl_len = token->default_dacl->size;
        if (reply->acl_len <= get_reply_max_size())
        {
            struct acl *acl_reply = set_reply_data_size( reply->acl_len );
            if (acl_reply) memcpy( acl_reply, token->default_dacl, reply->acl_len );
        }
        else set_error( STATUS_BUFFER_TOO_SMALL );
    }
    release_object( token );
}

DECL_HANDLER(set_token_default_dacl)
{
    struct token *token;
    struct acl *new_dacl = NULL;
    const struct acl *acl = get_req_data();
    unsigned int acl_size = get_req_data_size();

    if (acl_size && !acl_is_valid( acl, acl_size ))
    {
        set_error( STATUS_INVALID_ACL );
        return;
    }

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 TOKEN_ADJUST_DEFAULT,
                                                 &token_ops )))
    {
        /* Allocate before replacing the old DACL: failure must not silently mutate it. */
        if (acl_size && !(new_dacl = memdup( acl, acl_size )))
        {
            release_object( token );
            return;
        }
        free( token->default_dacl );
        token->default_dacl = new_dacl;
        allocate_luid( &token->modified_id );

        release_object( token );
    }
}

/* E1-S10 is deliberately unavailable in normal builds. S18 must supply a
 * trusted consumed-record producer after S8 redemption, current authority and
 * retained-caller validation. The only producer here is a synthetic lab fixture;
 * a kind-4 record, reference or capability mask alone never proves authentication.
 * SPDX-License-Identifier for this new implementation: GPL-2.0-or-later.
 */
#if defined(WEX_E1S10_TOKEN_TEST) && defined(WEX_E1S6_TRANSPORT_TEST) && defined(__linux__)
/* WineExplorer E1 lab: the S10 token context and its operations (R5: wex_e1lab_token.h) */
#define WEX_E1LAB_TOKEN_INCLUDED
#include "wex_e1lab_token.h"
#endif

const struct wex_account *token_e1s_account( struct token *token )
{
    return token->e1s_account.generation ? &token->e1s_account : NULL;
}

const struct sid *token_get_user_sid( struct token *token )
{
    return token->user;
}

int token_e1s_profile_high( struct token *token )
{
    return token->integrity_rid >= SECURITY_MANDATORY_HIGH_RID;
}

int token_e1s_broker(void)
{
#if defined(WEX_E1S10_TOKEN_TEST) && defined(WEX_E1S6_TRANSPORT_TEST) && defined(__linux__)
    return e1s_broker();
#else
    return 0;
#endif
}

/* GPL-2.0-or-later S14b: bind the one-shot LOAD context to the server's lease.
 * Commit does not redeem evidence again or extend its deadline. S18 still owns
 * the final authority/deadline/cancellation checks before guarded resume. */
int token_bind_e1s_profile( obj_handle_t context, struct token *token, const unsigned char *lease_id )
{
#if defined(WEX_E1S10_TOKEN_TEST) && defined(WEX_E1S6_TRANSPORT_TEST) && defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    return e1lab_bind_e1s_profile( context, token, lease_id );
#else
    return 0;
#endif
}

int token_validate_e1s_commit( obj_handle_t context, struct token *token, const unsigned char *lease_id,
                             uint64_t request_id, uint64_t server_gen )
{
#if defined(WEX_E1S10_TOKEN_TEST) && defined(WEX_E1S6_TRANSPORT_TEST) && defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    return e1lab_validate_e1s_commit( context, token, lease_id, request_id, server_gen );
#else
    set_error( STATUS_NOT_SUPPORTED ); return 0;
#endif
}

/* create_process duplicates its primary internally, preserving lineage,
 * AuthenticationId and ModifiedId. SID or logon identity alone is insufficient;
 * a fresh S10 issuance of the same account has a different lineage and logon. */
int token_e1s_commit_identity( struct token *issued, struct token *primary )
{
    return issued && primary && primary->primary && issued->primary &&
           is_equal_luid( issued->lineage_id, primary->lineage_id ) &&
           is_equal_luid( issued->auth_id, primary->auth_id ) &&
           is_equal_luid( issued->modified_id, primary->modified_id ) &&
           issued->session_id == primary->session_id &&
           primary->elevation == TokenElevationTypeFull && primary->integrity_rid == SECURITY_MANDATORY_HIGH_RID &&
           !primary->is_restricted && !primary->app_container &&
           list_empty( &primary->restricted_sids ) && list_empty( &primary->capabilities ) &&
           primary->e1s_account.generation == issued->e1s_account.generation &&
           !memcmp( primary->e1s_account.incarnation, issued->e1s_account.incarnation, 16 ) &&
           equal_sid( primary->user, issued->user );
}

int token_validate_e1s_profile( obj_handle_t context, struct token *token, const struct wex_account *account )
{
#if defined(WEX_E1S10_TOKEN_TEST) && defined(WEX_E1S6_TRANSPORT_TEST) && defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    return e1lab_validate_e1s_profile( context, token, account );
#else
    return 0;
#endif
}

int token_claim_e1s_profile( obj_handle_t context, struct token *token, const void *record,
                            data_size_t size, struct wex_account *account )
{
#if defined(WEX_E1S10_TOKEN_TEST) && defined(WEX_E1S6_TRANSPORT_TEST) && defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    return e1lab_claim_e1s_profile( context, token, record, size, account );
#else
    return 0;
#endif
}

/* Broker storage query before LOAD. Same identity record as LOAD except the
 * storage generation must be 0. Never burns profile_attempted, never grants
 * or extends anything; repeatable only until LOAD has been attempted. */
int token_query_e1s_profile( obj_handle_t context, struct token *token, const void *record,
                             data_size_t size, struct wex_account *account )
{
#if defined(WEX_E1S10_TOKEN_TEST) && defined(WEX_E1S6_TRANSPORT_TEST) && defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    return e1lab_query_e1s_profile( context, token, record, size, account );
#else
    (void)context; (void)token; (void)record; (void)size; (void)account;
    return 0;
#endif
}

/* S14 obtains the request id from the retained consumed context, never from
 * the storage reference, token's numeric handle or an unload caller. */
int token_e1s_profile_request( obj_handle_t context, struct token *token, uint64_t *request_id, uint64_t *server_gen )
{
#if defined(WEX_E1S10_TOKEN_TEST) && defined(WEX_E1S6_TRANSPORT_TEST) && defined(WEX_E1S13_HKU_TEST) && defined(__linux__)
    return e1lab_e1s_profile_request( context, token, request_id, server_gen );
#else
    return 0;
#endif
}

int token_install_e1s_consumed( obj_handle_t context, const struct e1s_token_consumed *record )
{
#if defined(WEX_E1S10_TOKEN_TEST) && defined(WEX_E1S6_TRANSPORT_TEST) && defined(__linux__)
    return e1lab_install_e1s_consumed( context, record );
#else
    set_error( STATUS_NOT_SUPPORTED );
    return 0;
#endif
}

DECL_HANDLER(create_e1s_account_token)
{
#if defined(WEX_E1S10_TOKEN_TEST) && defined(WEX_E1S6_TRANSPORT_TEST) && defined(__linux__)
    e1lab_create_e1s_account_token( req, reply );
#else
    /* No production capability negotiation, consumed-record producer or fallback. */
    set_error( STATUS_NOT_SUPPORTED );
#endif
}

DECL_HANDLER(create_linked_token)
{
    struct token *token, *linked;
    int elevation, primary;

    /* a standard user has no linked token (native: ERROR_NO_SUCH_LOGON_SESSION) */
    if (elevation_enforced() && standard_user_session)
    {
        set_error( STATUS_NO_SUCH_LOGON_SESSION );
        return;
    }

    if ((token = (struct token *)get_handle_obj( current->process, req->handle,
                                                 TOKEN_QUERY, &token_ops )))
    {
        switch (token->elevation)
        {
        case TokenElevationTypeFull:
            elevation = TokenElevationTypeLimited;
            break;
        case TokenElevationTypeLimited:
            elevation = TokenElevationTypeFull;
            break;
        default:
            /* B296: LocalSystem has no linked token and Windows says so (measured, a service and a scheduled task); another
             * account with the default elevation gets success and no handle (advapi32:security) */
            if (equal_sid( token->user, &local_system_sid )) set_error( STATUS_NO_SUCH_LOGON_SESSION );
            release_object( token );
            return;
        }
        /* Everyone gets an identification-level token. Windows hands a SeTcbPrivilege caller a usable primary
         * token (docs/ELEVATION_BOUNDARY_PLAN.md, N6): here only the system role does (the elevation broker),
         * because Wine's administrator token holds SeTcbPrivilege too. */
        primary = elevation_enforced() && sysrun_process_is_tcb_system( current->process );
        if ((linked = token_create_admin( primary, primary ? -1 : SecurityIdentification, elevation, token->session_id )))
        {
            unsigned int access = MAXIMUM_ALLOWED;
            /* the linked token belongs to the same logon as its source */
            linked->auth_id = token->auth_id;
            /* a Medium caller cannot get the write rights of a High token (mandatory label) */
            if (check_object_access( NULL, &linked->obj, &access ))
                reply->linked = alloc_handle_no_access_check( current->process, linked, access & TOKEN_ALL_ACCESS, 0 );
            release_object( linked );
        }
        release_object( token );
    }
}

/* WineExplorer system tier (docs/SYSTEM_TIER_DESIGN.md): a token described by a user's server to session 0,
 * which builds a primary token from it for that program's registry channel. Both ends are the same server
 * build, so the description uses native layout: a header, then the user, owner and primary group SIDs, the
 * AppContainer SID when there is one, the groups, the privileges, the restricting SIDs and the capabilities
 * (each a 32-bit attribute word and a SID, privileges as luid_attr), then the default DACL. Every item is a
 * multiple of 4 bytes long. Last a word of WEX_TOKEN_DESC_* flags, only when one is set: a server from before them
 * refuses such a description by its length, and this one refuses a flag that it does not know, so a restriction is
 * never dropped in silence. */
#define WEX_TOKEN_DESC_MAGIC 0x31544458  /* "XDT1" */
#define WEX_TOKEN_DESC_USER_DENY_ONLY 0x1  /* the user counts for denial only (B201) */
#define WEX_TOKEN_DESC_KNOWN_FLAGS    0x1

struct wex_token_desc
{
    unsigned int magic;
    unsigned int size;
    unsigned int session_id;
    int          elevation;
    unsigned int integrity_rid;
    unsigned int is_restricted;
    unsigned int group_count;
    unsigned int priv_count;
    unsigned int restricted_count;
    unsigned int capability_count;
    unsigned int has_app_container;
    unsigned int dacl_size;
    struct luid  auth_id;
};

static data_size_t desc_put( char *buf, data_size_t pos, data_size_t size, const void *data, data_size_t len )
{
    if (buf && pos + len <= size) memcpy( buf + pos, data, len );
    return pos + len;
}

static data_size_t desc_put_groups( char *buf, data_size_t pos, data_size_t size, struct list *list,
                                    unsigned int *count )
{
    struct group *group;

    *count = 0;
    LIST_FOR_EACH_ENTRY( group, list, struct group, entry )
    {
        pos = desc_put( buf, pos, size, &group->attrs, sizeof(group->attrs) );
        pos = desc_put( buf, pos, size, &group->sid, sid_len( &group->sid ));
        (*count)++;
    }
    return pos;
}

/* describe a token; returns the size needed, the description is written only when it fits */
data_size_t token_describe( struct token *token, void *data, data_size_t size )
{
    struct wex_token_desc hdr;
    struct privilege *priv;
    char *buf = data;
    data_size_t pos = sizeof(hdr);
    unsigned int flags = token->user_deny_only ? WEX_TOKEN_DESC_USER_DENY_ONLY : 0;

    memset( &hdr, 0, sizeof(hdr) );
    hdr.magic = WEX_TOKEN_DESC_MAGIC;
    hdr.session_id = token->session_id;
    hdr.elevation = token->elevation;
    hdr.integrity_rid = token->integrity_rid;
    hdr.is_restricted = token->is_restricted;
    hdr.has_app_container = token->app_container != NULL;
    hdr.dacl_size = token->default_dacl ? token->default_dacl->size : 0;
    hdr.auth_id = token->auth_id;

    pos = desc_put( buf, pos, size, token->user, sid_len( token->user ));
    pos = desc_put( buf, pos, size, token->owner, sid_len( token->owner ));
    pos = desc_put( buf, pos, size, token->primary_group, sid_len( token->primary_group ));
    if (token->app_container) pos = desc_put( buf, pos, size, token->app_container, sid_len( token->app_container ));
    pos = desc_put_groups( buf, pos, size, &token->groups, &hdr.group_count );
    LIST_FOR_EACH_ENTRY( priv, &token->privileges, struct privilege, entry )
    {
        struct luid_attr la;
        la.luid = priv->luid;
        la.attrs = (priv->enabled ? SE_PRIVILEGE_ENABLED : 0) | (priv->def ? SE_PRIVILEGE_ENABLED_BY_DEFAULT : 0);
        pos = desc_put( buf, pos, size, &la, sizeof(la) );
        hdr.priv_count++;
    }
    pos = desc_put_groups( buf, pos, size, &token->restricted_sids, &hdr.restricted_count );
    pos = desc_put_groups( buf, pos, size, &token->capabilities, &hdr.capability_count );
    if (token->default_dacl) pos = desc_put( buf, pos, size, token->default_dacl, token->default_dacl->size );
    if (flags) pos = desc_put( buf, pos, size, &flags, sizeof(flags) );
    hdr.size = pos;
    desc_put( buf, 0, size, &hdr, sizeof(hdr) );
    return pos;
}

static const struct sid *desc_get_sid( const char *buf, data_size_t size, data_size_t *pos )
{
    const struct sid *sid = (const struct sid *)(buf + *pos);

    if (*pos > size || size - *pos < offsetof( struct sid, sub_auth )) return NULL;
    if (!sid_valid_size( sid, size - *pos ) || sid->revision != SID_REVISION) return NULL;
    *pos += sid_len( sid );
    return sid;
}

static int desc_get_groups( const char *buf, data_size_t size, data_size_t *pos, unsigned int count,
                            struct list *list )
{
    unsigned int i, attrs;
    const struct sid *sid;

    for (i = 0; i < count; i++)
    {
        struct group *group;

        if (*pos > size || size - *pos < sizeof(attrs)) return 0;
        memcpy( &attrs, buf + *pos, sizeof(attrs) );
        *pos += sizeof(attrs);
        if (!(sid = desc_get_sid( buf, size, pos ))) return 0;
        if (!(group = mem_alloc( offsetof( struct group, sid.sub_auth[sid->sub_count] )))) return 0;
        group->attrs = attrs;
        copy_sid( &group->sid, sid );
        list_add_tail( list, &group->entry );
    }
    return 1;
}

/* WineExplorer H3 (docs/EVENTLOG_DESIGN.md, the caller class): a token made from another server's description over
 * a link (link_bound_token) records it; its copies keep it */
void token_set_link_bound( struct token *token, unsigned int session )
{
    token->link_bound = 1;
    token->link_session = session;
}

int token_is_link_bound( struct token *token )
{
    return token->link_bound;
}

/* the linked session a token came from (or was made for), 0 for a token of this server's own */
unsigned int token_link_session( struct token *token )
{
    return token->link_bound ? token->link_session : 0;
}

/* B216 step 2 (docs/SESSION0_USER_LAUNCH.md, condition (i)): session 0's token for the user of a linked session,
 * built from session 0's own records only, never from the user's server's description: the account's SID
 * (subauth, S-1-5-21-a-b-c-rid), the interactive logon groups, Domain Users and the recorded domain groups (rids),
 * BUILTIN\Administrators for an administrator; then cut as UAC's filtered token by token_apply_link_policy (applied
 * as for a mapped token, so an administrator's groups are cut too: aliases deny-only, standard privileges, Medium
 * integrity, elevation Limited) and bound to the session's link. A primary token with a logon id of its own. */
struct token *token_create_session_user( const unsigned int subauth[5], int administrator, const unsigned int *rids,
                                         unsigned int rid_count, unsigned int session_id )
{
    static const struct sid medium_label_sid =
        { SID_REVISION, 1, SECURITY_MANDATORY_LABEL_AUTHORITY, { SECURITY_MANDATORY_MEDIUM_RID } };
    const unsigned int grp = SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;
    struct sid alias_admins_sid = { SID_REVISION, 2, SECURITY_NT_AUTHORITY, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS }};
    struct sid alias_users_sid = { SID_REVISION, 2, SECURITY_NT_AUTHORITY, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS }};
    struct sid logon_sid = { SID_REVISION, 3, SECURITY_NT_AUTHORITY, { SECURITY_LOGON_IDS_RID, 0, 0 }};
    struct sid user = { SID_REVISION, 5, SECURITY_NT_AUTHORITY, { 0 }};
    struct sid users513 = { SID_REVISION, 5, SECURITY_NT_AUTHORITY, { 0 }};
    struct sid domain_groups[32];
    struct sid_attrs groups[8 + ARRAY_SIZE(domain_groups)];
    const struct luid_attr privs[] =
    {
        { SeChangeNotifyPrivilege, SE_PRIVILEGE_ENABLED }, { SeShutdownPrivilege, 0 }, { SeUndockPrivilege, 0 },
        { SeIncreaseWorkingSetPrivilege, 0 }, { SeTimeZonePrivilege, 0 },
    };
    unsigned int domain[4], n = 0, i, flags = LINK_POLICY_MAPPED;
    struct luid logon;
    struct acl *dacl;
    struct token *token;

    for (i = 0; i < 5; i++) user.sub_auth[i] = subauth[i];
    for (i = 0; i < 4; i++) users513.sub_auth[i] = domain[i] = subauth[i];
    users513.sub_auth[4] = DOMAIN_GROUP_RID_USERS;
    alloc_logon_luid( &logon );
    logon_sid.sub_auth[1] = logon.high_part;
    logon_sid.sub_auth[2] = logon.low_part;

    groups[n].sid = &world_sid;              groups[n++].attrs = grp;
    groups[n].sid = &local_sid;              groups[n++].attrs = grp;
    groups[n].sid = &interactive_sid;        groups[n++].attrs = grp;
    groups[n].sid = &authenticated_user_sid; groups[n++].attrs = grp;
    groups[n].sid = &users513;               groups[n++].attrs = grp | SE_GROUP_OWNER;
    groups[n].sid = &alias_users_sid;        groups[n++].attrs = grp;
    if (administrator)
    {
        groups[n].sid = &alias_admins_sid;   groups[n++].attrs = grp | SE_GROUP_OWNER;
        flags |= LINK_POLICY_ADMIN;
    }
    groups[n].sid = &logon_sid;              groups[n++].attrs = grp | SE_GROUP_LOGON_ID;
    for (i = 0; i < rid_count && i < ARRAY_SIZE(domain_groups); i++)
    {
        if (rids[i] == DOMAIN_GROUP_RID_USERS) continue;
        domain_groups[i] = users513;
        domain_groups[i].sub_auth[4] = rids[i];
        groups[n].sid = &domain_groups[i];
        groups[n++].attrs = grp;
    }

    if (!(dacl = create_default_dacl( &user ))) return NULL;
    token = create_token( TRUE, session_id, &user, &user, &users513, groups, n, privs, ARRAY_SIZE(privs), dacl, NULL,
                          -1, administrator ? TokenElevationTypeLimited : TokenElevationTypeDefault );
    free( dacl );
    if (!token) return NULL;
    token->auth_id = logon;
    token_apply_link_policy( token, flags, domain, rids, rid_count );
    if (!token_assign_label( token, &medium_label_sid ))
    {
        release_object( token );
        return NULL;
    }
    token->integrity_rid = SECURITY_MANDATORY_MEDIUM_RID;
    token_set_link_bound( token, session_id );
    token->session_launch = 1;
    token->launch_luid = token->modified_id;
    return token;
}

/* N2: is it the user token as session 0 made it (or an unchanged copy)? A launch always runs with the session's own
 * logon token there, so a restricted or adjusted copy's restrictions would be lost: such a token is refused */
int token_launch_unchanged( struct token *token )
{
    return !token->launch_changed && is_equal_luid( token->modified_id, token->launch_luid );
}

/* B216 step 2: the linked session a process created with this token starts in (new_process redirects it), or 0. Only
 * session 0's tokens for a session's user carry it, not every link-bound token: the consent broker starts session 0
 * processes with link-bound tokens. */
unsigned int token_launch_session( struct token *token )
{
    return token->session_launch && token->link_bound ? token->link_session : 0;
}

/* ---- WineExplorer: link-bound tokens (docs/SESSION0_CROSS_SERVER.md, "Link-bound tokens"; B132) ----
 * What a user's server describes beyond its user SID is that server's claim. Session 0 checks it against its own
 * accounts record before the token is used (session0.c, link_bound_token): */

static int sid_in_nt_authority( const struct sid *sid )
{
    static const unsigned char nt_authority[6] = { 0, 0, 0, 0, 0, 5 };
    return sid->revision == SID_REVISION && !memcmp( sid->id_auth, nt_authority, sizeof(nt_authority) );
}

/* a session's system role (SYSTEM, LocalService, NetworkService described by a user's server) becomes the account
 * whose uid runs it: the user SID is the account's, the service SID stays only as a deny-only group (so a deny ACE
 * still matches it, an allow ACE no longer does). A user for denial only stays one, as the account. Nonzero when the
 * user was such an account. */
int token_map_service_user( struct token *token, const unsigned int subauth[5] )
{
    struct sid account = { SID_REVISION, 5, SECURITY_NT_AUTHORITY,
                           { subauth[0], subauth[1], subauth[2], subauth[3], subauth[4] } };
    struct sid *old = token->user, *user;
    struct group *group;
    size_t size;

    if (token_user_service_account( token ) == -1) return 0;
    if (!(user = memdup( &account, sid_len( &account )))) return 0;
    size = max( offsetof( struct group, sid.sub_auth[old->sub_count] ), sizeof(*group) );
    if (!(group = mem_alloc( size )))
    {
        free( user );
        return 0;
    }
    memset( group, 0, size );
    copy_sid( &group->sid, old );
    group->attrs = SE_GROUP_USE_FOR_DENY_ONLY;
    list_add_tail( &token->groups, &group->entry );
    token->user = user;
    token->session_system = 1;  /* the caller class names it (WEX_CALLER_SESSION_SYSTEM); no SID does */
    free( old );
    /* the user's own limited token has INTERACTIVE (its logon): the system role in session 0 is that token, so it
     * writes the Application log as its user does (Windows' descriptor grants IU), never System */
    if (!token_sid_present( token, &interactive_sid, FALSE ))
    {
        size = max( offsetof( struct group, sid.sub_auth[interactive_sid.sub_count] ), sizeof(*group) );
        if ((group = mem_alloc( size )))
        {
            memset( group, 0, size );
            copy_sid( &group->sid, &interactive_sid );
            group->attrs = SE_GROUP_MANDATORY | SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT;
            list_add_tail( &token->groups, &group->entry );
        }
    }
    return 1;
}

/* is rid among the verified ones */
static int rid_verified( unsigned int rid, const unsigned int *rids, unsigned int count )
{
    unsigned int i;
    for (i = 0; i < count; i++) if (rids[i] == rid) return 1;
    return 0;
}

/* An enabled group of the token, or its user: may it stay the owner? */
static int owner_allowed( struct token *token, const struct sid *owner )
{
    struct group *group;

    /* the user, deny-only too (B201): Windows keeps such a token's owner and lets it create objects with it */
    if (equal_sid( owner, token->user )) return 1;
    LIST_FOR_EACH_ENTRY( group, &token->groups, struct group, entry )
        if (equal_sid( &group->sid, owner )) return !(group->attrs & SE_GROUP_USE_FOR_DENY_ONLY) &&
                                                    (group->attrs & SE_GROUP_ENABLED);
    return 0;
}

/* Apply what session 0's record says (flags: LINK_POLICY_ADMIN, the account is an administrator; LINK_POLICY_MAPPED,
 * the user was a session's system role). An administrator's own description (not mapped) is believed, as since T1.
 * Otherwise, as UAC's filtered token: every BUILTIN alias but Users and Guests deny-only (the record models only
 * Administrators, through the admin group); domain groups kept only when verified (the domain record's groups, or
 * the account's own domain's 513, its primary group), never Domain, Schema or Enterprise Admins; a mapped token's
 * SERVICE and per-service groups deny-only; a standard user's privileges; Medium integrity; elevation Limited for an
 * administrator's mapped token, else Default; the owner the user when it is no longer an enabled group. domain:
 * the account's domain SID subauthorities (21, a, b, c), rids its verified domain groups. Nonzero when cut. */
int token_apply_link_policy( struct token *token, unsigned int flags, const unsigned int domain[4],
                             const unsigned int *rids, unsigned int count )
{
    static const unsigned int standard_privileges[] =
    {
        SE_CHANGE_NOTIFY_PRIVILEGE, SE_SHUTDOWN_PRIVILEGE, SE_UNDOCK_PRIVILEGE, SE_INC_WORKING_SET_PRIVILEGE,
        SE_TIME_ZONE_PRIVILEGE,
    };
    struct privilege *privilege, *next;
    struct group *group, *next_group;
    unsigned int i, elevation;
    int cut = 0;

    /* SYSTEM, LocalService and NetworkService as groups of a description that session 0 did not map: no user's token
     * has them, so they are removed, not made deny-only, whatever the description says of them (an administrator's
     * too). A deny-only SYSTEM then means only what token_map_service_user made: a session's system role. */
    if (!(flags & LINK_POLICY_MAPPED))
    {
        LIST_FOR_EACH_ENTRY_SAFE( group, next_group, &token->groups, struct group, entry )
        {
            const struct sid *sid = &group->sid;

            if (!sid_in_nt_authority( sid ) || sid->sub_count != 1 ||
                (sid->sub_auth[0] != SECURITY_LOCAL_SYSTEM_RID && sid->sub_auth[0] != SECURITY_LOCAL_SERVICE_RID &&
                 sid->sub_auth[0] != SECURITY_NETWORK_SERVICE_RID)) continue;
            list_remove( &group->entry );
            free( group );
            cut = 1;
        }
    }
    if ((flags & LINK_POLICY_ADMIN) && !(flags & LINK_POLICY_MAPPED)) return cut;
    LIST_FOR_EACH_ENTRY( group, &token->groups, struct group, entry )
    {
        const struct sid *sid = &group->sid;
        int keep = 1;

        if (group->attrs == SE_GROUP_USE_FOR_DENY_ONLY || !sid_in_nt_authority( sid )) continue;
        if (sid->sub_count == 2 && sid->sub_auth[0] == SECURITY_BUILTIN_DOMAIN_RID)
            keep = sid->sub_auth[1] == DOMAIN_ALIAS_RID_USERS || sid->sub_auth[1] == DOMAIN_ALIAS_RID_GUESTS;
        else if (sid->sub_count == 5 && sid->sub_auth[0] == SECURITY_NT_NON_UNIQUE)
        {
            unsigned int rid = sid->sub_auth[4];
            int same_domain = domain && sid->sub_auth[1] == domain[1] && sid->sub_auth[2] == domain[2] &&
                              sid->sub_auth[3] == domain[3];

            if (rid == DOMAIN_GROUP_RID_ADMINS || rid == DOMAIN_GROUP_RID_SCHEMA_ADMINS ||
                rid == DOMAIN_GROUP_RID_ENTERPRISE_ADMINS)
                keep = 0;
            else keep = same_domain && (rid == DOMAIN_GROUP_RID_USERS || rid_verified( rid, rids, count ));
        }
        else if (sid->sub_count >= 1)
        {
            /* every other NT-authority SID: only the computed logon groups stay (the review: a role SID claimed as a
             * group, SYSTEM above all, would pass its ACEs as the user SID did); everything else deny-only */
            switch (sid->sub_auth[0])
            {
            case SECURITY_NETWORK_RID:            /* 2 */
            case SECURITY_BATCH_RID:              /* 3 */
            case SECURITY_INTERACTIVE_RID:        /* 4 */
            case SECURITY_ANONYMOUS_LOGON_RID:    /* 7 */
            case SECURITY_AUTHENTICATED_USER_RID: /* 11 */
            case SECURITY_TERMINAL_SERVER_RID:    /* 13 */
            case SECURITY_REMOTE_LOGON_RID:       /* 14 */
            case SECURITY_THIS_ORGANIZATION_RID:  /* 15 */
            case SECURITY_LOGON_IDS_RID:          /* 5-x-y, the logon SID */
            case 64:                              /* the authentication package */
            case 113:                             /* local account */
            case 114:                             /* local account and member of Administrators (deny ACEs use it) */
                keep = 1;
                break;
            default:
                keep = 0;
            }
        }
        else keep = 0;
        if (keep) continue;
        group->attrs = SE_GROUP_USE_FOR_DENY_ONLY;
        cut = 1;
    }
    LIST_FOR_EACH_ENTRY_SAFE( privilege, next, &token->privileges, struct privilege, entry )
    {
        for (i = 0; i < ARRAY_SIZE(standard_privileges); i++)
            if (!privilege->luid.high_part && privilege->luid.low_part == standard_privileges[i]) break;
        if (i < ARRAY_SIZE(standard_privileges)) continue;
        privilege_remove( privilege );
        cut = 1;
    }
    if (token->integrity_rid > SECURITY_MANDATORY_MEDIUM_RID)
    {
        token->integrity_rid = SECURITY_MANDATORY_MEDIUM_RID;
        cut = 1;
    }
    elevation = (flags & LINK_POLICY_ADMIN) ? TokenElevationTypeLimited : TokenElevationTypeDefault;
    if (token->elevation != elevation)
    {
        token->elevation = elevation;
        cut = 1;
    }
    /* with the user's default DACL too (B134: an elevated token's grants its user only read and execute) */
    if (token->owner && !owner_allowed( token, token->owner ) && token_set_owner_dacl( token, FALSE )) cut = 1;
    /* the primary group as the owner: SYSTEM or Administrators become the user's 513 (its domain's or the machine's
     * Users group) for an S-1-5-21 account, else the user */
    if (token->primary_group && (equal_sid( token->primary_group, &local_system_sid ) ||
                                 equal_sid( token->primary_group, &builtin_admins_sid )))
    {
        struct sid group, *primary;

        memset( &group, 0, sizeof(group) );
        memcpy( &group, token->user, sid_len( token->user ));  /* (allocated at its length) */
        if (group.sub_count == 5 && group.sub_auth[0] == SECURITY_NT_NON_UNIQUE) group.sub_auth[4] = DOMAIN_GROUP_RID_USERS;
        if ((primary = memdup( &group, sid_len( &group ))))
        {
            free( token->primary_group );
            token->primary_group = primary;
            cut = 1;
        }
    }
    return cut;
}

#ifdef WEX_X0_LAB_TEST
/* the X0 lab (wex_x0lab.c): a group added to a lab token before it is described, to show what session 0 makes of a
 * description that claims it (the link-bound token hardening's test of a role SID claimed as a group) */
void token_lab_add_group( struct token *token, const struct sid *sid, unsigned int attrs )
{
    size_t size = max( offsetof( struct group, sid.sub_auth[sid->sub_count] ), sizeof(struct group) );
    struct group *group;

    if (!(group = mem_alloc( size ))) return;
    memset( group, 0, size );
    copy_sid( &group->sid, sid );
    group->attrs = attrs;
    list_add_tail( &token->groups, &group->entry );
}
#endif

static int token_has_service_group( struct token *token )
{
    struct group *group;

    LIST_FOR_EACH_ENTRY( group, &token->groups, struct group, entry )
    {
        if (group->sid.revision != SID_REVISION || memcmp( group->sid.id_auth, service_sid.id_auth, 6 ) ||
            !group->sid.sub_count)
            continue;
        if (group->sid.sub_auth[0] == SECURITY_SERVICE_RID || group->sid.sub_auth[0] == 80) return 1;
    }
    return 0;
}

/* The one decision of who a service's caller is (E1 and U1), for every service of session 0:
 * - system-local: SYSTEM, LocalService or NetworkService of this server, which is session 0 or a plain prefix's own;
 *   never a token from another server's link, nor a system role in a user's server (it counts as the user, E1);
 * - elevated administrator: a real user (not one of those accounts, no SERVICE group or service SID) with
 *   Administrators enabled, High integrity or more and a token that is not the limited one (T1 believes it);
 * - user: anyone else authenticated (the service accounts and service groups of a link-bound token included), and every
 *   token whose user is for denial only, whatever its groups are: it gave up what the other classes stand for;
 * - none: no token, or anonymous. */
unsigned int token_caller_class( struct token *token )
{
    static const struct sid anonymous_sid = { SID_REVISION, 1, SECURITY_NT_AUTHORITY, { SECURITY_ANONYMOUS_LOGON_RID } };
    int service_account;

    if (!token || equal_sid( token->user, &anonymous_sid )) return WEX_CALLER_NONE;
    if (token->user_deny_only) return WEX_CALLER_USER;
    /* B132: a session's system role over a link, which session 0 maps to its account: only the server can tell it
     * from the user's own token. Only code that asks for this class sees it (R9's B0) */
    if (token->link_bound && token->session_system) return WEX_CALLER_SESSION_SYSTEM;
    service_account = token_service_account( token ) != -1;
    if (service_account)
        return !token->link_bound && (session0_server || !session0_client) ? WEX_CALLER_SYSTEM_LOCAL : WEX_CALLER_USER;
    if (token_has_service_group( token )) return WEX_CALLER_USER;
    if (token_sid_present( token, &builtin_admins_sid, FALSE ) && token->integrity_rid >= SECURITY_MANDATORY_HIGH_RID &&
        token->elevation != TokenElevationTypeLimited)
        return WEX_CALLER_ELEVATED_ADMIN;
    return WEX_CALLER_USER;
}

/* WineExplorer X0: can the token act (a primary token, or an impersonation token at impersonation or delegation
 * level)? An identification or anonymous impersonation token is never described to another server, since the
 * description is always built into a primary token there (docs/SESSION0_CROSS_SERVER.md, "Trust and constraints") */
int token_can_act( const struct token *token )
{
    return token->primary || token->impersonation_level >= SecurityImpersonation;
}

/* build a primary token from a description; NULL if it is malformed */
struct token *token_create_described( const void *data, data_size_t size )
{
    const char *buf = data;
    struct wex_token_desc hdr;
    const struct sid *user, *owner, *group, *app_container = NULL;
    const struct acl *dacl;
    struct token *token;
    data_size_t pos = sizeof(hdr), privs_pos;
    unsigned int i, flags;

    if (size < sizeof(hdr)) return NULL;
    memcpy( &hdr, buf, sizeof(hdr) );
    if (hdr.magic != WEX_TOKEN_DESC_MAGIC || hdr.size != size || hdr.group_count > 1024 || hdr.priv_count > 256 ||
        hdr.restricted_count > 1024 || hdr.capability_count > 1024) return NULL;
    if (!(user = desc_get_sid( buf, size, &pos )) || !(owner = desc_get_sid( buf, size, &pos )) ||
        !(group = desc_get_sid( buf, size, &pos ))) return NULL;
    if (hdr.has_app_container && !(app_container = desc_get_sid( buf, size, &pos ))) return NULL;

    if (!(token = create_token( TRUE, hdr.session_id, user, owner, group, NULL, 0, NULL, 0, NULL, NULL, 0,
                                hdr.elevation ))) return NULL;
    token->integrity_rid = hdr.integrity_rid;
    token->auth_id = hdr.auth_id;
    if (!desc_get_groups( buf, size, &pos, hdr.group_count, &token->groups )) goto error;

    privs_pos = pos;
    if (pos > size || hdr.priv_count > (size - pos) / sizeof(struct luid_attr)) goto error;
    pos += hdr.priv_count * sizeof(struct luid_attr);
    for (i = 0; i < hdr.priv_count; i++)
    {
        struct luid_attr la;
        struct privilege *priv;

        memcpy( &la, buf + privs_pos + i * sizeof(la), sizeof(la) );
        if (!(priv = privilege_add( token, la.luid, la.attrs & SE_PRIVILEGE_ENABLED ))) goto error;
        priv->def = !!(la.attrs & SE_PRIVILEGE_ENABLED_BY_DEFAULT);
    }
    if (!desc_get_groups( buf, size, &pos, hdr.restricted_count, &token->restricted_sids )) goto error;
    if (!desc_get_groups( buf, size, &pos, hdr.capability_count, &token->capabilities )) goto error;
    token->is_restricted = !!hdr.is_restricted;
    if (app_container && !(token->app_container = memdup( app_container, sid_len( app_container )))) goto error;
    if (hdr.dacl_size)
    {
        if (pos > size || size - pos < hdr.dacl_size) goto error;
        dacl = (const struct acl *)(buf + pos);
        if (!acl_is_valid( dacl, hdr.dacl_size ) || dacl->size != hdr.dacl_size) goto error;
        if (!(token->default_dacl = memdup( dacl, hdr.dacl_size ))) goto error;
        pos += hdr.dacl_size;
    }
    if (size - pos == sizeof(flags))
    {
        memcpy( &flags, buf + pos, sizeof(flags) );
        if (!flags || (flags & ~WEX_TOKEN_DESC_KNOWN_FLAGS)) goto error;
        if (flags & WEX_TOKEN_DESC_USER_DENY_ONLY) token->user_deny_only = 1;
        pos += sizeof(flags);
    }
    if (pos != size) goto error;
    return token;

error:
    release_object( token );
    return NULL;
}

/* does the token carry a package context that no process image has been checked against? */
int token_package_pending( const struct token *token )
{
    return token->package && token->package_pending;
}

/* The first executable image of a process settles a pending package context, by the file the process
 * actually maps (device and inode), never by an image string. Returns 0 when that file is not the
 * executable of the application. */
int token_package_check_image( struct token *token, struct fd *fd )
{
    if (!token_package_pending( token )) return 1;
    if (!uwp_context_is_executable( token->package, fd )) return 0;
    token->package_pending = 0;
    return 1;
}

/* give a token the package context of an application of the catalog */
DECL_HANDLER(set_token_package)
{
    struct token *token;
    struct uwp_context *ctx;

    if (!(token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_ADJUST_DEFAULT, &token_ops )))
        return;

    /* Only a token that is not yet the identity of anything: a primary token that no process runs with and
     * that has no context. A process gets a context by being started with such a token from the executable
     * of the application (token_package_check_image), never by changing the token it runs with. */
    if (!token->primary || token->package || is_process_token( token )) set_error( STATUS_ACCESS_DENIED );
    else if (req->flags & ~TOKEN_PACKAGE_FULLTRUST) set_error( STATUS_INVALID_PARAMETER );
    /* a full-trust process has the identity without an AppContainer, at the user's own integrity level */
    else if ((req->flags & TOKEN_PACKAGE_FULLTRUST) && token->app_container) set_error( STATUS_ACCESS_DENIED );
    else if (req->aumid_len > get_req_data_size() || (req->aumid_len & 1) ||  /* the group follows WCHAR-aligned */
             (!(req->flags & TOKEN_PACKAGE_FULLTRUST) && req->aumid_len != get_req_data_size()))
        set_error( STATUS_INVALID_PARAMETER );
    else if ((ctx = uwp_context_from_aumid( get_req_data(), req->aumid_len,
                                            (req->flags & TOKEN_PACKAGE_FULLTRUST) ?
                                                (const WCHAR *)((const char *)get_req_data() + req->aumid_len) : NULL,
                                            get_req_data_size() - req->aumid_len )))
    {
        token->package = ctx;
        token->package_pending = 1;
    }
    release_object( token );
}

/* get the package context of a token */
DECL_HANDLER(get_token_package)
{
    struct token *token;

    if (!(token = (struct token *)get_handle_obj( current->process, req->handle, TOKEN_QUERY, &token_ops )))
        return;

    if (!token->package) set_error( STATUS_NOT_FOUND );
    else
    {
        struct uwp_context_sizes sizes;
        const void *data;

        reply->total      = uwp_context_get_data( token->package, &sizes, &data );
        reply->full_len   = sizes.full_name;
        reply->family_len = sizes.family_name;
        reply->app_len    = sizes.app_id;
        reply->root_len   = sizes.root;
        reply->exe_len    = sizes.executable;
        reply->entry_len  = sizes.entry_point;
        if (reply->total <= get_reply_max_size()) set_reply_data( data, reply->total );
        else set_error( STATUS_BUFFER_TOO_SMALL );
    }
    release_object( token );
}

/* May token give any owner (SeRestorePrivilege enabled)? Session 0 has a registry client's token as it was when the
 * client opened its channel, and sees nothing that the program changed since. So there it is enough that the token
 * holds the privilege and could enable it. That gives nobody anything new: the program can enable it and start a child,
 * whose own channel then has it enabled. For the same reason a program that has removed the privilege, or lowered its
 * integrity, since it opened the channel can still do it. What the token holds is the word of the user's server
 * (described_token_bound checks the user only), its session's system role included (B133); a token below High is
 * refused here (privilege_allowed_at). */
static int token_may_give_any_owner( struct token *token )
{
    if (token_has_privilege( token, SeRestorePrivilege )) return 1;
    return current && current->process->wex_registry_client && token == current->process->token &&
           token_holds_privilege( token, SeRestorePrivilege ) &&
           privilege_allowed_at( SeRestorePrivilege, token->integrity_rid );
}

/* may token make the owner in sd, if there is one, the owner of an object, a new one or one that exists? */
int sd_check_owner( struct token *token, const struct security_descriptor *sd )
{
    const struct sid *owner = sd_get_owner( sd );
    struct group *group;

    if (!sd->owner_len || token_may_give_any_owner( token )) return 1;
    if (equal_sid( owner, token->user )) return 1;  /* a deny-only user too (B201, as owner_allowed) */
    LIST_FOR_EACH_ENTRY( group, &token->groups, struct group, entry )
    {
        if (!equal_sid( &group->sid, owner )) continue;
        return (group->attrs & SE_GROUP_OWNER) && (group->attrs & SE_GROUP_ENABLED) &&
               !(group->attrs & SE_GROUP_USE_FOR_DENY_ONLY);
    }
    return 0;
}

/* X5 (docs/SESSION0_CROSS_SERVER.md, C3): may token create an object with the descriptor sd? Windows' rules on
 * creation, the one helper for them (local creations use it while elevation is enforced, B177):
 * - the owner: the token's user, or a group of it that may own objects (SE_GROUP_OWNER, enabled, not deny-only); any
 *   SID with SeRestorePrivilege enabled; else STATUS_INVALID_OWNER;
 * - a mandatory label above the token's integrity needs SeRelabelPrivilege enabled: STATUS_INVALID_LABEL when the
 *   token holds it disabled, STATUS_PRIVILEGE_NOT_HELD when it does not hold it (measured on Windows 11: a Medium
 *   token gets 1314 for a High or a System label, an elevated one 1299 for a System label);
 * - an audit entry in the SACL (anything but a label) needs SeSecurityPrivilege enabled: STATUS_PRIVILEGE_NOT_HELD. */
unsigned int sd_check_new_object( struct token *token, const struct security_descriptor *sd )
{
    const struct ace *ace;
    const struct acl *sacl;
    unsigned int i;
    int present;

    if (!sd_check_owner( token, sd )) return STATUS_INVALID_OWNER;
    if (!(sacl = sd_get_sacl( sd, &present )) || !present) return STATUS_SUCCESS;
    for (i = 0, ace = ace_first( sacl ); i < sacl->count; i++, ace = ace_next( ace ))
    {
        const struct sid *sid = (const struct sid *)(ace + 1);

        if (ace->type != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
        {
            if (!token_has_privilege( token, SeSecurityPrivilege )) return STATUS_PRIVILEGE_NOT_HELD;
            continue;
        }
        /* a label's SID is under the mandatory label authority (16); anything else is no integrity level */
        if (sid->id_auth[0] || sid->id_auth[1] || sid->id_auth[2] || sid->id_auth[3] || sid->id_auth[4] ||
            sid->id_auth[5] != 16 || sid->sub_count != 1) return STATUS_INVALID_LABEL;
        if (!token_may_label( token, sid->sub_auth[0] ))
            return token_find_privilege( token, SeRelabelPrivilege, FALSE ) ? STATUS_INVALID_LABEL
                                                                           : STATUS_PRIVILEGE_NOT_HELD;
    }
    return STATUS_SUCCESS;
}


/* WineExplorer (docs/SID_TO_NAME.md): the name of an account of the accounts map by SID. Names are not secret (the
 * logon screen lists them, Windows names local accounts to any user), so any caller may ask, in any server that can read
 * the map (session 0's and a user's own). Only the name and the domain flag leave. STATUS_NOT_SUPPORTED when the map
 * cannot be read (no launcher, no accounts: the client keeps its old answers), STATUS_NONE_MAPPED when it was read and has
 * no such active account. */
DECL_HANDLER(lookup_account_sid)
{
    unsigned int subauth[5], i;
    const struct sid *sid = get_req_data();
    char name[WEX_ACCOUNT_NAME_MAX + 1];
    WCHAR *out;
    int domain = 0, found;

    if (!sid_valid_size( sid, get_req_data_size() ) || sid->sub_count != 5 || !sid_in_nt_authority( sid ))
    {
        set_error( STATUS_NONE_MAPPED );
        return;
    }
    for (i = 0; i < 5; i++) subauth[i] = sid->sub_auth[i];
    if ((found = accounts_name_of_sid( subauth, name, sizeof(name), &domain )) < 0)
    {
        set_error( STATUS_NOT_SUPPORTED );
        return;
    }
    if (!found)
    {
        set_error( STATUS_NONE_MAPPED );
        return;
    }
    reply->domain = domain;
    if (strlen( name ) * sizeof(WCHAR) > get_reply_max_size())
    {
        set_error( STATUS_BUFFER_OVERFLOW );
        return;
    }
    if ((out = set_reply_data_size( strlen( name ) * sizeof(WCHAR) )))
        for (i = 0; name[i]; i++) out[i] = (unsigned char)name[i];
}
