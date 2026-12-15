// leads.csv and the Building tab's numbers: reading and saving leads, search, places, prices, sizes, wind and snow.
#pragma once
#include "util.h"

#include <optional>

// One row of leads.csv, by column name (the 21 columns of HEADER).
using Lead = std::map<wstring, wstring>;
extern const std::vector<wstring> HEADER;

wstring digits(const wstring& s);  // 11 digits starting with 1 lose the 1, as in rc_add_lead.py.
bool parse_leads(const string& data, std::vector<Lead>& out, wstring& error);
std::optional<long long> added_at(const Lead& row);  // UTC seconds of the "Added to leads CSV:" note.
const Lead* latest_lead(const std::vector<Lead>& records, std::optional<long long>& added);
wstring local_stamp(long long utc_seconds);  // Such as "Nov 26, 2026 12:37:03 PM".
wstring lead_name(const Lead& row);
wstring lead_zip(const Lead& row);
wstring lead_summary(const Lead& row, bool include_name = true);
std::vector<const Lead*> search_leads(const std::vector<Lead>& records, const wstring& query, size_t limit = 8);
wstring abbreviate_state(const wstring& location);
wstring state_abbreviation(const wstring& state);  // "Kansas" -> "KS"; anything else unchanged.
// Customer details for ACT as JSON: row is the chosen lead (or null), query the ZIP or address.
string act_customer_json(const Lead* row, const wstring& query);
// Saves new notes for this lead. Returns "" or why it could not.
wstring save_notes(const wstring& path, const Lead& lead, const wstring& notes);

// calls.csv (rc_calls.py: date, time, name, phone, city, state, source, lead_id, seconds, connected, result,
// call_state), for the Stats tab. Columns are found by name; rows from before result was logged count in today only.
const long ANSWERED_SECONDS = 60;  // A call longer than this counts as answered on the Stats tab.
struct CallStats {
    int today = 0, intercepts = 0, no_answer = 0, normal = 0;  // Rows dated today, by result
    int answered = 0;  // Rows dated today whose call lasted more than ANSWERED_SECONDS
    wstring last_time, last_name, last_place, last_seconds, last_result;  // The latest row today, if any
    bool last_answered = false;
};
CallStats count_calls(const string& data, const wstring& today);  // today as YYYY-MM-DD

// The Building tab's numbers.
struct PriceRow { const wchar_t* label; long long numerator, denominator; };
extern const PriceRow PRICES[3];
extern const wchar_t* STICKER_FACTOR;  // For act.exe: the price the quote shows.
extern const int MIN_WIND;
std::optional<std::vector<std::pair<wstring, wstring>>> price_lines(const wstring& price);  // (price, deposit) each.
std::optional<int> parse_inches(const wstring& text);  // 40, 40.5, 40' or 40' 6"; plain numbers are feet.
std::optional<std::pair<int, int>> act_loads(const wstring& wind, const wstring& snow);  // Rounded up for ACT.
