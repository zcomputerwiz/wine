/*
 * Implementation of the Printer User Interface Dialogs: private Header
 *
 * Copyright 2007 Detlef Riekenberg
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

#ifndef __WINE_PRINTUI_PRIVATE__
#define __WINE_PRINTUI_PRIVATE__

/* Index for Options with an argument */
/* Must be in order with optionsW     */
typedef enum _OPT_INDEX {
    OPT_A = 0,
    OPT_B,
    OPT_C,
    OPT_F,
    OPT_H,
    OPT_J,
    OPT_L,
    OPT_M,
    OPT_N,
    OPT_R,
    OPT_T,
    OPT_V,
    OPT_MAX
} OPT_INDEX;

/* Index for Flags without an argument */
/* Must be in order with flagsW        */
typedef enum _FLAG_INDEX {
    FLAG_Q = 0,
    FLAG_W,
    FLAG_Y,
    FLAG_Z,
    FLAG_ZZ,
    FLAG_MAX
} FLAG_INDEX;


typedef struct tag_context {
    HWND    hWnd;
    DWORD   nCmdShow;
    LPWSTR  * argv;
    LPWSTR  pNextCharW;
    int     argc;
    int     next_arg;
    WCHAR   command;
    WCHAR   subcommand;
    LPWSTR  options[OPT_MAX];
    BOOL    flags[FLAG_MAX];
} context_t;

extern HINSTANCE printui_instance;

/* Shared CUPS helper structures matching dlls/winspool.drv/wspool.h */
#define PRINTUI_CUPS_ERRMSG_MAX 512

struct printui_cups_discovered_printer
{
    WCHAR name[128];
    WCHAR device_uri[512];
    WCHAR make_and_model[256];
    WCHAR info[256];
    WCHAR location[256];
    int is_network;
};

struct printui_cups_printer_status_info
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

extern void CDECL __wine_cups_last_error(int *ipp_status, WCHAR *msg, unsigned int msg_len);
extern BOOL CDECL __wine_cups_get_printer_status(const WCHAR *name,
                                                 struct printui_cups_printer_status_info *info);
extern LONG CDECL __wine_cups_discover_printers(int timeout_ms,
                                                struct printui_cups_discovered_printer *printers,
                                                unsigned int *size, unsigned int *count,
                                                int *has_smb_backend, int *ipp_status,
                                                WCHAR *error_msg, unsigned int error_msg_len);
extern LONG CDECL __wine_cups_add_printer(const WCHAR *name, const WCHAR *device_uri,
                                          const WCHAR *description, const WCHAR *location,
                                          const WCHAR *ppd_name, int make_default,
                                          int *ipp_status, WCHAR *error_msg,
                                          unsigned int error_msg_len);

extern void show_printer_queue(HWND parent, const WCHAR *printer_name, int show_cmd);
extern void show_add_printer_wizard(HWND parent);

/* Menu and control IDs */
#define IDM_QUEUE_MENU             100
#define IDM_Q_PAUSE_PRINTER        101
#define IDM_Q_CANCEL_ALL           102
#define IDM_Q_SET_DEFAULT          103
#define IDM_Q_PREFERENCES          104
#define IDM_Q_PROPERTIES           105
#define IDM_Q_REFRESH              106
#define IDM_Q_CLOSE                107
#define IDM_Q_DOC_PAUSE            110
#define IDM_Q_DOC_RESUME           111
#define IDM_Q_DOC_RESTART          112
#define IDM_Q_DOC_CANCEL           113

#define IDC_QUEUE_LIST             201
#define IDC_QUEUE_STATUS           202

#define IDD_WIZ_DISCOVER           301
#define IDD_WIZ_DETAILS            302
#define IDC_WIZ_RADIO_DISCOVER     310
#define IDC_WIZ_LIST               311
#define IDC_WIZ_REFRESH            312
#define IDC_WIZ_RADIO_URI          313
#define IDC_WIZ_STATUS             314
#define IDC_WIZ_URI                320
#define IDC_WIZ_URI_HINT           321
#define IDC_WIZ_NAME               322
#define IDC_WIZ_LOCATION           323
#define IDC_WIZ_COMMENT            324
#define IDC_WIZ_DEFAULT            325
#define IDC_WIZ_TESTPAGE           326

/* String IDs */
#define IDS_Q_TITLE_PAUSED         400
#define IDS_Q_COL_DOCUMENT         401
#define IDS_Q_COL_STATUS           402
#define IDS_Q_COL_OWNER            403
#define IDS_Q_COL_PAGES            404
#define IDS_Q_COL_SIZE             405
#define IDS_Q_COL_SUBMITTED        406
#define IDS_Q_STATUS_FMT           407
#define IDS_Q_READY                408
#define IDS_Q_PAUSED               409
#define IDS_Q_PRINTING             410
#define IDS_Q_ERROR                411
#define IDS_Q_CANCEL_ALL_CONFIRM   412
#define IDS_Q_ADMIN_NEEDED         413
#define IDS_Q_OP_FAILED            414
#define IDS_Q_SIZE_KB_FMT          415
#define IDS_Q_SIZE_BYTES_FMT       416
#define IDS_Q_PAGES_FMT            417
#define IDS_Q_OPEN_FAILED          418

#define IDS_WIZ_TITLE              430
#define IDS_WIZ_DISC_TITLE         431
#define IDS_WIZ_DISC_SUBTITLE      432
#define IDS_WIZ_DET_TITLE          433
#define IDS_WIZ_DET_SUBTITLE       434
#define IDS_WIZ_COL_NAME           435
#define IDS_WIZ_COL_MODEL          436
#define IDS_WIZ_COL_URI            437
#define IDS_WIZ_SEARCHING          438
#define IDS_WIZ_FOUND_FMT          439
#define IDS_WIZ_NONE_FOUND         440
#define IDS_WIZ_NO_CUPS            441
#define IDS_WIZ_URI_HINT_BASE      442
#define IDS_WIZ_URI_HINT_SMB       443
#define IDS_WIZ_SELECT_PRINTER     444
#define IDS_WIZ_BAD_URI            445
#define IDS_WIZ_BAD_NAME           446
#define IDS_WIZ_ADMIN_NEEDED       447
#define IDS_WIZ_ADD_FAILED         448
#define IDS_WIZ_ADDED_FMT          449
#define IDS_WIZ_TEST_DOC           450
#define IDS_WIZ_TEST_FAILED        451

#endif
