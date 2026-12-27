/******************************************************************************
 * winspool internal include file
 *
 *
 * Copyright 2005  Huw Davies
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

#include <windef.h>
#include <winuser.h>
#include <winternl.h>

extern HINSTANCE WINSPOOL_hInstance;

extern PRINTPROVIDOR * backend;
extern BOOL load_backend(void);

extern void WINSPOOL_LoadSystemPrinters(void);

#define IDS_CAPTION       10
#define IDS_FILE_EXISTS   11
#define IDS_CANNOT_OPEN   12

#define IDS_PROP_CAPTION       20
#define IDS_PROP_STATUS_READY  21
#define IDS_PROP_STATUS_PAUSED 22
#define IDS_PROP_STATUS_ERROR  23
#define IDS_PROP_STATUS_OFFLINE 24
#define IDS_PROP_STATUS_PRINTING 25
#define IDS_PROP_TEST_DOC      26
#define IDS_PROP_TEST_SENT     27
#define IDS_PROP_TEST_FAILED   28
#define IDS_PROP_ADMIN_NEEDED  29
#define IDS_PROP_SAVE_FAILED   30
#define IDS_PROP_TEST_TITLE    31
#define IDS_PROP_TEST_LINE1    32
#define IDS_PROP_TEST_LINE2    33
#define IDS_PROP_RENAME_NOTE   34
#define IDS_PROP_JOBS_FMT      35
#define IDS_PROP_TEST_ERR_FMT  36

#define FILENAME_DIALOG   100
#define EDITBOX           201

#define PRINTER_PROP_DIALOG     110
#define IDC_PPROP_NAME          210
#define IDC_PPROP_STATUS        211
#define IDC_PPROP_MODEL         212
#define IDC_PPROP_PORT          213
#define IDC_PPROP_LOCATION      214
#define IDC_PPROP_COMMENT       215
#define IDC_PPROP_PREFS         216
#define IDC_PPROP_TESTPAGE      217
#define IDC_PPROP_NOTE          218
#define IDC_PPROP_APPLY         219

#define CUPS_ERRMSG_MAX         512

struct printer_info
{
    WCHAR *name;
    WCHAR *comment;
    WCHAR *location;
    BOOL is_default;
};

struct enum_printers_params
{
    struct printer_info *printers;
    unsigned int *size;
    unsigned int *num;
};

struct get_default_page_size_params
{
    WCHAR *name;
    unsigned int *name_size;
};

struct get_ppd_params
{
    const WCHAR *printer; /* set to NULL to unlink */
    const WCHAR *ppd;
};

/* Flat structs for new CUPS unix calls (no embedded pointers in output buffers). */
struct cups_job_entry
{
    unsigned int job_id;
    int state;
    unsigned int size_kb;
    unsigned int total_pages;
    unsigned int pages_printed;
    unsigned int reserved; /* align creation_time to 8 bytes on all ABIs */
    INT64 creation_time;
    WCHAR title[256];
    WCHAR user[128];
    WCHAR format[64];
};

struct enum_jobs_params
{
    const WCHAR *printer;
    struct cups_job_entry *jobs;
    unsigned int *size;
    unsigned int *count;
    int *ipp_status;
    WCHAR *error_msg;
    unsigned int error_msg_len;
};

enum cups_printer_op_kind
{
    CUPS_OP_PAUSE = 1,
    CUPS_OP_RESUME,
    CUPS_OP_PURGE,
    CUPS_OP_DELETE,
    CUPS_OP_SET_INFO,
    CUPS_OP_SET_DEFAULT,
};

struct printer_op_params
{
    unsigned int op;
    const WCHAR *printer;
    const WCHAR *comment;
    const WCHAR *location;
    int *ipp_status;
    WCHAR *error_msg;
    unsigned int error_msg_len;
};

enum cups_job_op_kind
{
    CUPS_JOB_PAUSE = 1,
    CUPS_JOB_RESUME,
    CUPS_JOB_CANCEL,
    CUPS_JOB_RESTART,
};

struct job_op_params
{
    unsigned int op;
    const WCHAR *printer;
    unsigned int job_id;
    int *ipp_status;
    WCHAR *error_msg;
    unsigned int error_msg_len;
};

struct cups_printer_status_info
{
    int exists;
    int is_default;
    int is_paused;
    int accepting_jobs;
    int pstate;
    unsigned int queued_jobs;
    WCHAR name[256];
    WCHAR comment[256];
    WCHAR location[256];
    WCHAR model[256];
    WCHAR device_uri[512];
    WCHAR state_reasons[256];
};

struct get_printer_status_params
{
    const WCHAR *printer;
    struct cups_printer_status_info *info;
};

struct cups_discovered_printer
{
    WCHAR name[128];
    WCHAR device_uri[512];
    WCHAR make_and_model[256];
    WCHAR info[256];
    WCHAR location[256];
    int is_network;
};

struct discover_printers_params
{
    int timeout_ms;
    struct cups_discovered_printer *printers;
    unsigned int *size;
    unsigned int *count;
    int *has_smb_backend;
    int *ipp_status;
    WCHAR *error_msg;
    unsigned int error_msg_len;
};

struct add_printer_params
{
    const WCHAR *name;
    const WCHAR *device_uri;
    const WCHAR *description;
    const WCHAR *location;
    const WCHAR *ppd_name;
    int make_default;
    int *ipp_status;
    WCHAR *error_msg;
    unsigned int error_msg_len;
};

#define UNIX_CALL( func, params ) WINE_UNIX_CALL( unix_ ## func, params )

enum cups_funcs
{
    unix_process_attach,
    unix_enum_printers,
    unix_get_default_page_size,
    unix_get_ppd,
    unix_enum_jobs,
    unix_printer_op,
    unix_job_op,
    unix_get_printer_status,
    unix_discover_printers,
    unix_add_printer,
    unix_funcs_count,
};
