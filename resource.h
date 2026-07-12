#pragma once

#define IDD_MAIN                101
#define IDI_APPICON             102

#define IDC_COMBO_PORT          1001
#define IDC_BUTTON_CONNECT      1002
#define IDC_EDIT_RESULTS        1003
#define IDC_STATIC_STATUS       1008

// Static info grid - value labels (updated at runtime; header labels are
// plain fixed text in the .rc and need no IDs).
#define IDC_STATIC_VAL_NAME     1010
#define IDC_STATIC_VAL_BOARD    1011
#define IDC_STATIC_VAL_VER      1012
#define IDC_STATIC_VAL_OWNER    1013
#define IDC_STATIC_VAL_LAT      1014
#define IDC_STATIC_VAL_LON      1015
#define IDC_STATIC_VAL_ROLE     1016
#define IDC_STATIC_VAL_REPEAT   1017
#define IDC_STATIC_VAL_FREQ     1018
#define IDC_STATIC_VAL_TXPOWER  1019
#define IDC_STATIC_VAL_PUBKEY   1020

// Per-category command rows. There are NUM_CATEGORIES rows; row i's combo
// is IDC_CAT_COMBO_BASE+i, its param edit is IDC_CAT_PARAM_BASE+i, and its
// Send button is IDC_CAT_SEND_BASE+i. Category order must match kCategories
// in main.cpp.
#define NUM_CATEGORIES          13
#define IDC_CAT_COMBO_BASE      2000  // 2000-2012
#define IDC_CAT_PARAM_BASE      2100  // 2100-2112
#define IDC_CAT_SEND_BASE       2200  // 2200-2212

// Menu bar
#define IDR_MAINMENU            400
#define ID_FILE_CONNECT         3001
#define ID_FILE_DISCONNECT      3002
#define ID_FILE_EXIT            3003
#define ID_HELP_DOCS            3004
#define ID_HELP_ABOUT           3005

// Commands menu items: category_index*100 + position_within_category.
// Regenerate these (see the parser used to build them) if CommandTable.h's
// entries or order ever change.
#define IDM_CMD_BASE            4000
