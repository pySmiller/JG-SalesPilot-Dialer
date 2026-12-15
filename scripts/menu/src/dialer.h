#pragma once
#include "leads.h"

enum class DialOutcome { NoAnswer, Voicemail, Callback, Reached, DoNotCall };
const wchar_t* dial_outcome_label(DialOutcome outcome);
wstring dial_number(const Lead& lead);
std::optional<long long> dial_local_time(const SYSTEMTIME& local);
wstring dial_due_text(long long utc_seconds);

struct DialAttempt {
    DialOutcome outcome;
    long long recorded_at;
    long long due_at;  // UTC seconds, or zero when closed.
};
using DialHistory = std::map<wstring, std::vector<DialAttempt>>;

bool load_dial_history(const wstring& path, DialHistory& history);
bool save_dial_history(const wstring& path, const DialHistory& history);

struct DialLead {
    const Lead* lead;
    wstring number;
    long long due_at;
    bool callback;
};
std::vector<DialLead> dial_queue(const std::vector<Lead>& leads, const DialHistory& history, bool skip_canada);
bool canadian_address(const Lead& lead);  // A Canadian province or postal code.
