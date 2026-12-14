/*
 * Protected processes (PP and PPL): dominance, the allowed sets and the grant predicate
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/*
 * WineExplorer docs/PROTECTED_PROCESSES.md (B238), sections 1 and 2; work order WO-2 (P1, the server core).
 *
 * A process's protection is one PS_PROTECTION byte: bits 0-2 the type (0 none, 1 PPL, 2 PP), bit 3 audit, bits 4-7
 * the signer. Protection is checked where access is granted: an open, a creation, and every duplication and
 * inheritance, which are judged for the destination process (D1: Windows' open procedure also runs for a
 * duplicated or inherited handle). A destination that dominates the target keeps the mask.
 *
 * Nothing here makes a process protected in a shipped build: every real protection request is refused with
 * STATUS_INVALID_IMAGE_HASH (577) as B206 did, until image policy and admission exist (P2, P3, P5; WO-9). Only a
 * server built with -DWEX_B238_PP_LAB_TEST grants the requested level, so that tests can exercise the access rules on
 * a simulated protected process.
 */

#include "config.h"

#include <stdarg.h>
#include <stdio.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"

#include "object.h"
#include "process.h"
#include "thread.h"
#include "request.h"

#define PP_TYPE(b)    ((b) & 7)
#define PP_SIGNER(b)  ((b) >> 4)

enum { SIGNER_NONE, SIGNER_AUTHENTICODE, SIGNER_CODEGEN, SIGNER_ANTIMALWARE, SIGNER_LSA, SIGNER_WINDOWS,
       SIGNER_WINTCB, SIGNER_WINSYSTEM, SIGNER_APP };

/* the process and thread rights a non-dominating caller may get, by the target's signer. Provisional: the masks
 * follow the Windows 11 host measurements per signer (an elevated caller, with and without SeDebugPrivilege; the
 * SPP reviewer's survey, 2026-12-13), the mechanism behind them is not confirmed, and signers with no measured
 * process (App, Authenticode, Lsa, CodeGen) are not modelled: they keep this lab's earlier sets. Windows 8 masks
 * its protected processes with one set, the creation mask's 0x101801 on the process and 0x100c02 on the thread
 * (token: query only); that is not modelled: the Windows 10+ per-signer values are the default. */
#define PP_PROCESS_BASE  (PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SET_LIMITED_INFORMATION | \
                          SYNCHRONIZE)
#define PP_THREAD_BASE   (THREAD_SET_LIMITED_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE)

static unsigned int allowed_access( unsigned char prot, int thread )
{
    switch (PP_SIGNER( prot ))
    {
    case SIGNER_WINDOWS:      /* PP and PPL Windows, measured: 0x103901 and 0x100c02 */
        return thread ? PP_THREAD_BASE | THREAD_SUSPEND_RESUME
                      : PP_PROCESS_BASE | PROCESS_TERMINATE | PROCESS_SET_QUOTA;
    case SIGNER_WINTCB:       /* PPL WinTcb, measured: 0x103800 and 0x100c00 (PP WinTcb: Wine never creates it) */
    case SIGNER_ANTIMALWARE:  /* PPL Antimalware, measured: the same */
        return thread ? PP_THREAD_BASE : PP_PROCESS_BASE;
    case SIGNER_WINSYSTEM:    /* PP WinSystem, measured: 0x101000 and 0x100800 */
        return thread ? THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE
                      : PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE;
    case SIGNER_APP:          /* PPL App, not measured */
    case SIGNER_AUTHENTICODE: /* PP Authenticode, not measured */
        return thread ? PP_THREAD_BASE | THREAD_RESUME | THREAD_SUSPEND_RESUME : PP_PROCESS_BASE;
    case SIGNER_LSA:          /* PPL Lsa, not measured */
    default:                  /* PPL CodeGen, not measured (Wine never creates it) */
        return thread ? PP_THREAD_BASE | THREAD_RESUME : PP_PROCESS_BASE;
    }
}

/* whether a process with protection a dominates one with protection b (section 1, "Dominance"): a's type is at least
 * b's (PP over PPL) and a's signer at least b's. App signs only Store apps: it dominates App only, and only App
 * dominates it (no Wine image reaches App; no Store app runs in session 0). */
int protection_dominates( unsigned char a, unsigned char b )
{
    if (!PP_TYPE( b )) return 1;
    if (PP_TYPE( a ) < PP_TYPE( b )) return 0;
    if ((PP_SIGNER( a ) == SIGNER_APP) != (PP_SIGNER( b ) == SIGNER_APP)) return 0;
    return PP_SIGNER( a ) >= PP_SIGNER( b );
}

/* the protected process an object stands for: the process itself, or a thread's process; NULL for anything else and
 * for unprotected processes */
static struct process *protected_target( struct object *obj )
{
    struct process *process;

    if (obj->ops->type == &process_type) process = (struct process *)obj;
    else if (obj->ops->type == &thread_type) process = ((struct thread *)obj)->process;
    else return NULL;
    return PP_TYPE( process->protection ) ? process : NULL;
}

int object_is_protected( struct object *obj )
{
    return protected_target( obj ) != NULL;
}

/* everything holder may hold on obj without dominating it: the target's allowed set, plus the terminate right for
 * the process that created it (measured: the creator's handles and later opens, even at Antimalware and Lsa) */
static unsigned int holder_allowed( struct object *obj, struct process *target, struct process *holder )
{
    int thread = obj->ops->type == &thread_type;
    unsigned int allowed = allowed_access( target->protection, thread );

    if (holder && holder == target->pp_creator) allowed |= thread ? THREAD_TERMINATE : PROCESS_TERMINATE;
    return allowed;
}

/* the predicate of section 2: may holder be granted access (the final mapped mask) on obj? The mask is judged whole:
 * a mask with any right outside the set fails, it is never narrowed (MAXIMUM_ALLOWED and generic rights included,
 * as measured). A NULL holder is a holder that is not a process of this server (it never dominates). */
int protection_permits( struct object *obj, unsigned int access, struct process *holder )
{
    struct process *target = protected_target( obj );

    if (!target) return 1;
    if (holder && protection_dominates( holder->protection, target->protection )) return 1;
    if (!(access & ~holder_allowed( obj, target, holder ))) return 1;
    set_error( STATUS_ACCESS_DENIED );
    return 0;
}

/* BWO-9: the token rights a holder that does not dominate a protected process may get on that process's token (or
 * on a token of one of its threads), by the owner's signer. Provisional, like allowed_access: the masks follow the
 * Windows 11 host measurements per signer, the mechanism is not confirmed. Windows and Antimalware: query only;
 * WinTcb: query, source, duplicate, impersonate and the descriptor; WinSystem: the descriptor only. Signers with no
 * measured process are not modelled and fail closed (the descriptor only). Within the mask the token's own
 * descriptor decides, as for any token. ~0 means no mask. */
#define PP_TOKEN_WINTCB_MASK  (TOKEN_QUERY | TOKEN_QUERY_SOURCE | TOKEN_DUPLICATE | TOKEN_IMPERSONATE | READ_CONTROL)

unsigned int protection_token_mask( struct process *owner, struct process *holder )
{
    if (!PP_TYPE( owner->protection )) return ~0u;
    if (holder && protection_dominates( holder->protection, owner->protection )) return ~0u;
    switch (PP_SIGNER( owner->protection ))
    {
    case SIGNER_WINDOWS:     /* measured at PP Windows */
    case SIGNER_ANTIMALWARE:
        return TOKEN_QUERY;
    case SIGNER_WINTCB:
        return PP_TOKEN_WINTCB_MASK;
    case SIGNER_WINSYSTEM:
    default:                 /* not measured */
        return READ_CONTROL;
    }
}

/* the creation mask: what a creator below the new process's level gets for MAXIMUM_ALLOWED on its process and first
 * thread handles (the SPP reviewer's Windows 8 answer, 2026-12-13): TERMINATE, SUSPEND_RESUME, QUERY_LIMITED and
 * SYNCHRONIZE on the process; SUSPEND_RESUME, SET_LIMITED, QUERY_LIMITED and SYNCHRONIZE on the thread */
#define PP_CREATOR_PROCESS_MASK  (PROCESS_TERMINATE | PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION | \
                                  SYNCHRONIZE)
#define PP_CREATOR_THREAD_MASK   (THREAD_SUSPEND_RESUME | THREAD_SET_LIMITED_INFORMATION | \
                                  THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE)

/* the creator's handles to a new protected process and its first thread (section 2: "Creation"): the requested
 * access narrowed to the allowed set plus the creator's rights, then to the creation mask, unless the creator
 * dominates the new process. Wine's CreateProcess asks for *_ALL_ACCESS where Windows asks for MAXIMUM_ALLOWED,
 * so the mask applies to every request. A light level whose thread set lacks THREAD_SUSPEND_RESUME (Antimalware,
 * WinTcb, Lsa; no Windows 8 counterpart) keeps THREAD_RESUME for its creator, the only right it can resume the
 * thread with, whether or not the open-path set has it. */
unsigned int protection_creator_access( struct object *obj, unsigned int access, struct process *creator )
{
    struct process *target = protected_target( obj );
    unsigned int granted;

    if (access & MAXIMUM_ALLOWED) access = GENERIC_ALL;
    access = map_obj_access( obj, access );
    if (!target || protection_dominates( creator->protection, target->protection )) return access;
    granted = access & holder_allowed( obj, target, creator );
    if (obj->ops->type != &thread_type) return granted & PP_CREATOR_PROCESS_MASK;
    if (granted & THREAD_SUSPEND_RESUME) return granted & PP_CREATOR_THREAD_MASK;
    return (granted & PP_CREATOR_THREAD_MASK) | (access & THREAD_RESUME);
}

/* D1: a duplicate of a handle to a protected process or thread gets what the destination may hold, as Windows' open
 * procedure checks a duplication against the destination process (documented behaviour; not measurable here, no
 * protected holder can be made on the host). A destination that dominates the target keeps the mask; otherwise
 * DUPLICATE_SAME_ACCESS is narrowed to the destination's allowed set, and an explicit mask is judged whole, as a
 * direct open by the destination would be. Returns 0 (STATUS_ACCESS_DENIED set) if refused. */
int protection_duplicate_access( struct object *obj, unsigned int *access, struct process *dst, int same_access )
{
    struct process *target = protected_target( obj );

    if (!target || protection_dominates( dst->protection, target->protection )) return 1;
    if (same_access)
    {
        *access &= holder_allowed( obj, target, dst );
        return 1;
    }
    return protection_permits( obj, *access, dst );
}

/* WO-D (B238 follow-up): the PS_PROTECTION bytes Windows takes from NtCreateUserProcess are exactly the ten of the
 * PROTECTION_LEVEL_* values; every other type and signer pair (PPL Authenticode 0x11, PP CodeGen 0x22,
 * PP Antimalware 0x32, PP Lsa 0x42, PPL WinSystem 0x71, PP App 0x82, type 3, signer 0, the audit bit) gives
 * STATUS_INVALID_PARAMETER before any image decision (measured on Windows 11 26300, 64- and 32-bit) */
static int protection_byte_valid( unsigned int b )
{
    switch (b)
    {
    case 0x12:  /* PP Authenticode */
    case 0x21:  /* PPL CodeGen */
    case 0x31:  /* PPL Antimalware */
    case 0x41:  /* PPL Lsa */
    case 0x51:  /* PPL Windows */
    case 0x52:  /* PP Windows */
    case 0x61:  /* PPL WinTcb */
    case 0x62:  /* PP WinTcb */
    case 0x72:  /* PP WinSystem */
    case 0x81:  /* PPL App */
        return 1;
    }
    return 0;
}

/* the protection a new process gets (section 1, "Who may create a protected process"). request is new_process's
 * field: a PS_PROTECTION byte (kernelbase maps the PROTECTION_LEVEL_* values to bytes), or
 * NEW_PROCESS_PROTECTION_SAME (PROTECTION_LEVEL_SAME, resolved here from the creating process, never by the
 * client), NEW_PROCESS_PROTECTION_NONE when the caller passed no protection attribute, or
 * NEW_PROCESS_PROTECTION_INVALID for any other value. Returns the status. */
unsigned int protection_for_new_process( struct process *creator, unsigned int flags, unsigned int request,
                                         unsigned char *prot )
{
    unsigned int requested = request;
    unsigned char byte;

    if (request == NEW_PROCESS_PROTECTION_SAME) requested = PROTECTION_LEVEL_SAME;
    else if (request == NEW_PROCESS_PROTECTION_NONE) requested = PROTECTION_LEVEL_NONE;
    *prot = 0;
    if (requested == PROTECTION_LEVEL_NONE)
    {
        if (!(flags & PROCESS_CREATE_FLAGS_PROTECTED_PROCESS)) return STATUS_SUCCESS;
        return STATUS_INVALID_IMAGE_HASH;  /* the flag alone: the image's own level, and no image has one */
    }
    if (requested == PROTECTION_LEVEL_SAME)
    {
        /* an unprotected creator gets an ordinary process (measured) */
        if (!PP_TYPE( creator->protection )) return STATUS_SUCCESS;
        byte = creator->protection & ~8;  /* Wine never sets the audit bit */
    }
    else if (!(requested & ~0xff) && !PP_TYPE( requested ))
    {
        /* a PS_PROTECTION byte that asks for no protection (kernelbase never sends one) */
        if (!(flags & PROCESS_CREATE_FLAGS_PROTECTED_PROCESS)) return STATUS_SUCCESS;
        return STATUS_INVALID_IMAGE_HASH;
    }
    else if (protection_byte_valid( requested ))
    {
        /* kernelbase maps the PROTECTION_LEVEL_* values to these bytes, as Windows does. The CodeGen, WinTcb and
         * WinSystem signers (levels 0, 5 and 6, and PP WinSystem): 577 on Windows for every image that could be
         * tried (measured); no Wine image reaches them, except through PROTECTION_LEVEL_SAME */
        if (PP_SIGNER( requested ) == SIGNER_CODEGEN || PP_SIGNER( requested ) == SIGNER_WINTCB ||
            PP_SIGNER( requested ) == SIGNER_WINSYSTEM)
            return STATUS_INVALID_IMAGE_HASH;
        byte = requested;
    }
    else return STATUS_INVALID_PARAMETER;  /* checked before any image or admission decision, as on Windows */

#ifdef WEX_B238_PP_LAB_TEST
    /* the lab simulation: any creator gets the level it asks for, except that a protected creator may only ask
     * for a level it dominates (a protected creator that may not: 5, as for any caller that may not create one) */
    if (PP_TYPE( creator->protection ) && !protection_dominates( creator->protection, byte ))
        return STATUS_ACCESS_DENIED;
    *prot = byte;
    fprintf( stderr, "wex-b238-lab: %04x creates a process protected %02x\n", creator->id, byte );
    return STATUS_SUCCESS;
#else
    /* no real admission before image policy, wexci and the sandbox are in (C13): B206's refusal stays; the level is
     * decided above only so that its errors match the lab's */
    (void)byte;
    return STATUS_INVALID_IMAGE_HASH;
#endif
}
