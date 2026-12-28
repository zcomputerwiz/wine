/*
 * Security Management
 *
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

#ifndef __WINE_SERVER_SECURITY_H
#define __WINE_SERVER_SECURITY_H

#include <sys/types.h>

extern const struct luid SeIncreaseQuotaPrivilege;
extern const struct luid SeSecurityPrivilege;
extern const struct luid SeTakeOwnershipPrivilege;
extern const struct luid SeLoadDriverPrivilege;
extern const struct luid SeSystemProfilePrivilege;
extern const struct luid SeSystemtimePrivilege;
extern const struct luid SeProfileSingleProcessPrivilege;
extern const struct luid SeIncreaseBasePriorityPrivilege;
extern const struct luid SeCreatePagefilePrivilege;
extern const struct luid SeBackupPrivilege;
extern const struct luid SeRestorePrivilege;
extern const struct luid SeShutdownPrivilege;
extern const struct luid SeDebugPrivilege;
extern const struct luid SeSystemEnvironmentPrivilege;
extern const struct luid SeChangeNotifyPrivilege;
extern const struct luid SeRemoteShutdownPrivilege;
extern const struct luid SeUndockPrivilege;
extern const struct luid SeManageVolumePrivilege;
extern const struct luid SeImpersonatePrivilege;
extern const struct luid SeCreateGlobalPrivilege;

extern const struct sid world_sid;
extern const struct sid local_user_sid;
extern const struct sid local_system_sid;
extern const struct sid builtin_users_sid;
extern const struct sid builtin_admins_sid;
extern const struct sid domain_users_sid;

struct ace
{
    unsigned char  type;
    unsigned char  flags;
    unsigned short size;
    unsigned int   mask;
};

/* token functions */

extern struct token *get_token_obj( struct process *process, obj_handle_t handle, unsigned int access );
extern struct token *token_create_admin( unsigned primary, int impersonation_level, int elevation, unsigned int session_id );
/* accounts of the system role (docs/ELEVATION_SYSTEM_ROLE_WORKORDER.md, C3); the numbers are in the protocol */
enum { SERVICE_ACCOUNT_SYSTEM, SERVICE_ACCOUNT_LOCAL_SERVICE, SERVICE_ACCOUNT_NETWORK_SERVICE };
extern struct token *token_create_service( unsigned int account, unsigned int session_id );
extern struct token *token_create_service_sid( unsigned int account, unsigned int session_id,
                                               const struct sid *own_sid );
/* the first interactive user token of the server; gets a new logon (authentication) id */
extern struct token *token_create_first_interactive( unsigned int session_id );
/* copy the authentication (logon) id from src to dst */
extern void token_copy_auth_id( struct token *dst, const struct token *src );
extern int token_service_account( const struct token *token );
extern int token_user_service_account( const struct token *token );
extern int token_is_session_service( struct token *token );
extern int token_is_elevated( struct token *token );
extern int token_keeps_system_group( struct token *token );
extern int token_system_group_mode( struct token *token );
extern int token_protect_elevated( struct token *token );
/* R7: Windows' descriptor for the token of a system process: a service's (service) or another's */
extern int token_protect_system( struct token *token, int service );
extern int token_keep_descriptor( struct token *dst, const struct token *src );
extern void token_make_filtered( struct token *token );
extern void token_make_full( struct token *token );
extern void token_make_standard( struct token *token );
extern int user_is_administrator(void);
extern int security_server_user_in_domain_group( unsigned int rid );
extern int standard_user_session;
extern int token_assign_label( struct token *token, const struct sid *label );
extern struct token *token_duplicate_effective( struct token *src_token, int impersonation_level );
extern struct token *token_duplicate( struct token *src_token, unsigned primary,
                                      int impersonation_level, const struct security_descriptor *sd,
                                      const struct luid_attr *remove_privs, unsigned int remove_priv_count,
                                      const struct sid *remove_groups, unsigned int remove_group_count,
                                      unsigned int from_public_api );
extern int token_impersonation_level( struct token *client, struct token *server );
extern struct token *token_snapshot( struct token *token );
extern int token_below_impersonation( struct token *token );
extern int token_check_privileges( struct token *token, int all_required,
                                   const struct luid_attr *reqprivs,
                                   unsigned int count, struct luid_attr *usedprivs );
extern const struct acl *token_get_default_dacl( struct token *token );
extern int token_set_process_sd( struct object *obj, struct token *token );
extern const struct sid *token_get_owner( struct token *token );
extern const struct sid *token_get_primary_group( struct token *token );
extern unsigned int token_get_session_id( struct token *token );
extern struct sid *token_desktop_manager_user( struct token *token );
extern unsigned int token_desktop_manager_il( struct token *token );
extern int token_may_take_desktop( struct token *token, const struct sid *user, unsigned int session, unsigned int il );
/* WineExplorer system tier: a token described to session 0, and rebuilt there */
extern data_size_t token_describe( struct token *token, void *data, data_size_t size );
extern struct token *token_create_described( const void *data, data_size_t size );
extern int token_can_act( const struct token *token );
extern void token_set_link_bound( struct token *token, unsigned int session );
extern struct token *token_create_session_user( const unsigned int subauth[5], int administrator,
                                                const unsigned int *rids, unsigned int rid_count, unsigned int session_id );
extern unsigned int token_launch_session( struct token *token );
extern int token_launch_unchanged( struct token *token );
extern int token_is_link_bound( struct token *token );
extern unsigned int token_link_session( struct token *token );
/* WineExplorer: link-bound tokens (session0.c's link_bound_token) */
#define LINK_POLICY_ADMIN  1   /* session 0's record: the account is an administrator */
#define LINK_POLICY_MAPPED 2   /* the user was a session's system role, now the account */
extern int token_map_service_user( struct token *token, const unsigned int subauth[5] );
extern int token_apply_link_policy( struct token *token, unsigned int flags, const unsigned int domain[4],
                                    const unsigned int *rids, unsigned int count );
#ifdef WEX_X0_LAB_TEST
extern void token_lab_add_group( struct token *token, const struct sid *sid, unsigned int attrs );
#endif
extern unsigned int token_caller_class( struct token *token );  /* WEX_CALLER_* (wine/wex_caller.h) */
extern void token_get_ids( const struct token *token, struct luid *token_id, struct luid *modified_id );
extern int token_sid_present( struct token *token, const struct sid *sid, int deny );

static inline struct ace *ace_first( const struct acl *acl )
{
    return (struct ace *)(acl + 1);
}

static inline struct ace *ace_next( const struct ace *ace )
{
    return (struct ace *)((char *)ace + ace->size);
}

static inline size_t sid_len( const struct sid *sid )
{
    return offsetof( struct sid, sub_auth[sid->sub_count] );
}

static inline int equal_sid( const struct sid *sid1, const struct sid *sid2 )
{
    return ((sid1->sub_count == sid2->sub_count) && !memcmp( sid1, sid2, sid_len( sid1 )));
}

static inline void *copy_sid( struct sid *dst, const struct sid *src )
{
    memcpy( dst, src, sid_len( src ));
    return (char *)dst + sid_len( src );
}

static inline int sid_valid_size( const struct sid *sid, data_size_t size )
{
    return (size >= offsetof( struct sid, sub_auth[0] ) && size >= sid_len( sid ));
}

static inline struct ace *set_ace( struct ace *ace, const struct sid *sid, unsigned char type,
                                   unsigned char flags, unsigned int mask )
{
    ace->type  = type;
    ace->flags = flags;
    ace->size  = sizeof(*ace) + sid_len( sid );
    ace->mask  = mask;
    memcpy( ace + 1, sid, sid_len( sid ));
    return ace;
}

extern void security_set_thread_token( struct thread *thread, obj_handle_t handle );
extern const struct sid *security_unix_uid_to_sid( uid_t uid );
extern const struct sid *security_server_users_sid(void);
/* system tier T4-0: the server's user SID (Wine's fixed one, or the accounts map's with session 0) */
extern void security_init_server_user(void);
extern const struct sid *security_server_user_sid(void);
extern unsigned int map_request_access( struct object *obj, unsigned int access );
extern int check_object_access( struct token *token, struct object *obj, unsigned int *access );
extern unsigned int token_implicit_owner_rights( struct token *token );
extern int token_is_confined( const struct token *token );
extern int token_is_app_container( const struct token *token );
extern unsigned int token_get_integrity( const struct token *token );
extern int token_may_label( struct token *token, unsigned int rid );
extern int sd_get_label( const struct security_descriptor *sd, unsigned int *rid, unsigned int *policy,
                         unsigned char *flags );
extern unsigned int label_policy_denied( unsigned int policy, const struct generic_map *label_mapping );
extern int current_is_confined(void);
extern struct security_descriptor *make_proxy_sd( unsigned int granted );
extern struct security_descriptor *make_pipe_default_sd( struct token *token );
extern int proxy_set_sd( struct object *obj, const struct security_descriptor *sd, unsigned int set_info );

/* elevation enforcement is on while an elevation helper is configured (registry.c); on a session 0 machine the value
 * is fixed for the server's life (elevation_fix, B84, B115) */
extern int elevation_helper_unset(void);
extern void elevation_fix( int enforced );
static inline int elevation_enforced(void) { return !elevation_helper_unset(); }
extern int object_is_registry_key( struct object *obj );
extern struct security_descriptor *pipe_client_sd( struct object *obj );
extern unsigned int pipe_client_request( struct object *obj, unsigned int access, unsigned int *instance );
extern const struct security_descriptor *device_file_sd( struct object *obj, struct token *token );
extern int is_device_object( struct object *obj );
extern const struct security_descriptor *null_device_sd(void);
extern const struct luid SeAssignPrimaryTokenPrivilege;
extern const struct luid SeTcbPrivilege;
extern int token_has_privilege( struct token *token, struct luid priv );
extern int token_system_security_enabled( struct token *token );
extern int token_holds_privilege( struct token *token, struct luid priv );
extern int sd_check_owner( struct token *token, const struct security_descriptor *sd );
extern unsigned int sd_check_new_object( struct token *token, const struct security_descriptor *sd );
extern unsigned int token_check_assign_primary( struct token *token );
struct fd;
extern int token_package_pending( const struct token *token );
extern int token_package_check_image( struct token *token, struct fd *fd );

static inline int thread_single_check_privilege( struct thread *thread, struct luid priv )
{
    struct token *token = thread_get_impersonation_token( thread );
    const struct luid_attr privs = { priv, 0 };

    if (!token) return FALSE;

    return token_check_privileges( token, TRUE, &privs, 1, NULL );
}


/* security descriptor helper functions */

extern int sd_is_valid( const struct security_descriptor *sd, data_size_t size );
extern struct acl *extract_security_labels( const struct acl *sacl );
extern struct acl *replace_security_labels( const struct acl *old_sacl, const struct acl *new_sacl );

/* gets the discretionary access control list from a security descriptor */
static inline const struct acl *sd_get_dacl( const struct security_descriptor *sd, int *present )
{
    *present = (sd->control & SE_DACL_PRESENT) != 0;

    if (sd->dacl_len)
        return (const struct acl *)((const char *)(sd + 1) +
            sd->owner_len + sd->group_len + sd->sacl_len);
    else
        return NULL;
}

/* gets the system access control list from a security descriptor */
static inline const struct acl *sd_get_sacl( const struct security_descriptor *sd, int *present )
{
    *present = (sd->control & SE_SACL_PRESENT) != 0;

    if (sd->sacl_len)
        return (const struct acl *)((const char *)(sd + 1) +
            sd->owner_len + sd->group_len);
    else
        return NULL;
}

/* gets the owner from a security descriptor */
static inline const struct sid *sd_get_owner( const struct security_descriptor *sd )
{
    if (sd->owner_len)
        return (const struct sid *)(sd + 1);
    else
        return NULL;
}

/* gets the primary group from a security descriptor */
static inline const struct sid *sd_get_group( const struct security_descriptor *sd )
{
    if (sd->group_len)
        return (const struct sid *)((const char *)(sd + 1) + sd->owner_len);
    else
        return NULL;
}

#endif  /* __WINE_SERVER_SECURITY_H */
