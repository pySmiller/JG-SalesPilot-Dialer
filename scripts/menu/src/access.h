// JG-ActPilot's access control (access.cpp): an allow-list Jeff keeps on GitHub, an expiry date built into each
// copy, and a revoked copy deleting its own exe. Only JG-ActPilot calls check_access; the others never do.
#pragma once
#include "util.h"

// The list: actpilot-access.txt in the public releases repo. It holds only copy IDs (a hash), never names.
#define JG_ACCESS_HOST L"raw.githubusercontent.com"
#define JG_ACCESS_PATH L"/pySmiller/JG-SalesPilot-releases/main/actpilot-access.txt"
#define JG_ACCESS_HEADER "# JG-ActPilot access list"  // A file without this first line is ignored (treated as offline).
#define JG_ACCESS_GRACE_DAYS 7                         // Days a copy runs without reaching the list.

enum class Access { Allowed, Revoked, NotListed };

// This PC and Windows user's copy ID, such as 1A2B-3C4D-5E6F: the start of SHA-256("jg-actpilot|computer\user").
wstring copy_id();
// What the list says about id. Lines are "ID allow" or "ID revoke"; # starts a comment. False if it is not a list.
bool parse_access(const string& text, const wstring& id, Access& out);
// Days since 2000-01-01 for a YYYYMMDD date, to compare dates.
long day_number(long yyyymmdd);

// Run before the window opens. True to open the app. On false it already told the person why; a revoked copy has also
// started deleting its own exe. Then checks again every 30 minutes while it runs and closes it if revoked.
bool check_access();
