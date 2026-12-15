// The consumer build's and the open JG-ActPilot's versions, and their required update at start (update.cpp).
#pragma once
#include "util.h"

#include <optional>

// The consumer build's version. consumer_buillds\release.ps1 reads it from here for the release's tag (v1.0.1).
#define JG_CONSUMER_VERSION L"1.0.1"
// Its releases: public, holding only the ZIP the app downloads. The source stays in the private repo.
#define JG_RELEASES_REPO L"pySmiller/JG-SalesPilot-releases"

// The open JG-ActPilot (branchuild.ps1 -Open: no allow-list, no expiry) updates the same way from its own public repo.
// branchelease.ps1 reads the version from here for the release's tag (v1.2.0).
#define JG_ACTPILOT_VERSION L"1.2.3"
#define JG_ACTPILOT_RELEASES_REPO L"pySmiller/JG-ActPilot-releases"

// The full RC Menu shared as the Dialer (scripts\menu\build.ps1 -Dialer, JG_DIALER) updates from its own public repo.
// Desktop\projects\JG-SalesPilot-Dialer\update_repo.ps1 -Release reads the version from here for the release's tag.
#define JG_DIALER_VERSION L"1.0.1"
#define JG_DIALER_RELEASES_REPO L"pySmiller/JG-SalesPilot-Dialer"

// What check_for_update() updates: the open JG-ActPilot, the Dialer, or else the consumer build.
#if defined(JG_ACTPILOT) && defined(JG_OPEN)
#define JG_UPDATE_APP L"JG-ActPilot"
#define JG_UPDATE_VERSION JG_ACTPILOT_VERSION
#define JG_UPDATE_REPO JG_ACTPILOT_RELEASES_REPO
#elif defined(JG_DIALER)
#define JG_UPDATE_APP L"JG-SalesPilot"
#define JG_UPDATE_VERSION JG_DIALER_VERSION
#define JG_UPDATE_REPO JG_DIALER_RELEASES_REPO
#else
#define JG_UPDATE_APP L"JG-SalesPilot"
#define JG_UPDATE_VERSION JG_CONSUMER_VERSION
#define JG_UPDATE_REPO JG_RELEASES_REPO
#endif

struct Release {
    wstring version;  // Without the v, such as 1.0.2
    wstring zip_url;  // The release's .zip download
};

// -1, 0 or 1 as version a is older than, the same as or newer than b. A leading v is ignored; missing parts count as 0.
int compare_versions(const wstring& a, const wstring& b);
// The tag and .zip download from GitHub's latest-release JSON, or nothing if it has no tag or no .zip.
std::optional<Release> parse_release(const string& json);
// Run before the window opens. Asks GitHub for the latest release; when it is newer, the app can't be used until it
// updates: Update now downloads it, unpacks it over this folder once the app has closed and starts it again.
// Returns true to open the app (up to date, or GitHub could not be reached), false to close it.
bool check_for_update();
