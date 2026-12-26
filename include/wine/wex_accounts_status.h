/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The results of wex_accounts_map.h, and under the same rule: never for a DLL of Wine.
 */
#ifndef __WINE_WEX_ACCOUNTS_STATUS_H
#define __WINE_WEX_ACCOUNTS_STATUS_H

/* Private provider statuses, not public authentication errors or NTSTATUS. */
enum wex_account_status
{
    WEX_ACCOUNT_OK,
    WEX_ACCOUNT_UNKNOWN,
    WEX_ACCOUNT_TOMBSTONED,
    WEX_ACCOUNT_NSS_MISMATCH,
    WEX_ACCOUNT_SID_COLLISION,
    WEX_ACCOUNT_MAP_UNREADABLE,
    WEX_ACCOUNT_MAP_UNPROTECTED,
    WEX_ACCOUNT_MAP_INVALID,
    WEX_ACCOUNT_ADMIN_GROUP_MISSING,
    WEX_ACCOUNT_NSS_ERROR,
    WEX_ACCOUNT_UNSUPPORTED,
    WEX_ACCOUNT_LEGACY_CONFLICT,
    WEX_ACCOUNT_CAPABILITY_MISSING
};

#endif /* __WINE_WEX_ACCOUNTS_STATUS_H */
