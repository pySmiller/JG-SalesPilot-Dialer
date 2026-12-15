#include "dialer.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <regex>
#include <set>

static const wstring& value(const Lead& lead, const wchar_t* key) {
    static const wstring empty;
    auto found = lead.find(key);
    return found == lead.end() ? empty : found->second;
}

const wchar_t* dial_outcome_label(DialOutcome outcome) {
    switch (outcome) {
        case DialOutcome::NoAnswer: return L"No answer";
        case DialOutcome::Voicemail: return L"Left voicemail";
        case DialOutcome::Callback: return L"Callback";
        case DialOutcome::Reached: return L"Reached / done";
        case DialOutcome::DoNotCall: return L"Do not call";
    }
    return L"";
}

wstring dial_number(const Lead& lead) {
    const auto phone = trim(value(lead, L"phone"));
    static const std::wregex pattern(LR"((?:\+?1[ .-]?)?(?:\([2-9]\d{2}\)|[2-9]\d{2})[ .-]?[2-9]\d{2}[ .-]?\d{4})");
    return std::regex_match(phone, pattern) ? digits(phone) : L"";
}

wstring dial_due_text(long long utc_seconds) {
    auto stamp = (std::time_t)utc_seconds;
    std::tm date{};
    wchar_t text[64]{};
    if (localtime_s(&date, &stamp) == 0) std::wcsftime(text, 64, L"%b %d, %Y at %I:%M %p", &date);
    return text;
}

std::optional<long long> dial_local_time(const SYSTEMTIME& local) {
    std::tm date{};
    date.tm_year = local.wYear - 1900;
    date.tm_mon = local.wMonth - 1;
    date.tm_mday = local.wDay;
    date.tm_hour = local.wHour;
    date.tm_min = local.wMinute;
    date.tm_isdst = -1;
    const auto stamp = std::mktime(&date);
    if (stamp < 0 || date.tm_year != local.wYear - 1900 || date.tm_mon != local.wMonth - 1 ||
        date.tm_mday != local.wDay || date.tm_hour != local.wHour || date.tm_min != local.wMinute)
        return std::nullopt;
    return stamp;
}

static std::optional<long long> legacy_callback(const Lead& lead) {
    const auto date = trim(value(lead, L"callback_date"));
    static const std::wregex iso(LR"((\d{4})-(\d{2})-(\d{2}))"), us(LR"((\d{1,2})/(\d{1,2})/(\d{4}))");
    std::wsmatch parts;
    SYSTEMTIME local{};
    if (std::regex_match(date, parts, iso)) {
        local.wYear = (WORD)std::stoi(parts[1]);
        local.wMonth = (WORD)std::stoi(parts[2]);
        local.wDay = (WORD)std::stoi(parts[3]);
    } else if (std::regex_match(date, parts, us)) {
        local.wMonth = (WORD)std::stoi(parts[1]);
        local.wDay = (WORD)std::stoi(parts[2]);
        local.wYear = (WORD)std::stoi(parts[3]);
    } else {
        return std::nullopt;
    }
    return dial_local_time(local);
}

// Notes or objection saying the customer must not be called: "do not call", "don't call", "DNC", "opted out".
bool says_do_not_call(const Lead& lead) {
    static const std::wregex words(LR"(do[\s-]*not[\s-]*call|don'?t[\s-]*call|\bdnc\b|opted[\s-]*out)",
                                   std::regex_constants::icase);
    return std::regex_search(value(lead, L"notes"), words) || std::regex_search(value(lead, L"objection"), words);
}

bool canadian_address(const Lead& lead) {
    static const std::set<wstring> provinces{L"ab", L"bc", L"mb", L"nb", L"nl", L"ns", L"nt", L"nu", L"on", L"pe",
        L"qc", L"sk", L"yt", L"alberta", L"british columbia", L"manitoba", L"new brunswick",
        L"newfoundland and labrador", L"newfoundland", L"nova scotia", L"northwest territories", L"nunavut",
        L"ontario", L"prince edward island", L"quebec", L"québec", L"saskatchewan", L"yukon"};
    static const std::wregex postal(LR"([ABCEGHJ-NPRSTVXY]\d[ABCEGHJ-NPR-TV-Z] *\d[ABCEGHJ-NPR-TV-Z]\d)",
                                    std::regex_constants::icase);
    auto province = lower(trim(value(lead, L"state")));
    province.erase(std::remove(province.begin(), province.end(), L'.'), province.end());
    return provinces.count(province) || std::regex_match(trim(value(lead, L"zip")), postal);
}

std::vector<DialLead> dial_queue(const std::vector<Lead>& leads, const DialHistory& history, bool skip_canada) {
    std::set<wstring> blocked;
    for (const auto& lead : leads) {
        auto status = lower(trim(value(lead, L"status")));
        for (auto& c : status) if (c == L' ' || c == L'-') c = L'_';
        if (status == L"invalid" || status == L"not_interested" || status == L"dnc" || status == L"do_not_call" ||
            says_do_not_call(lead) || (skip_canada && canadian_address(lead)))
            blocked.insert(dial_number(lead));
    }
    std::map<wstring, size_t> emitted;
    std::vector<DialLead> queue;
    for (const auto& lead : leads) {
        auto number = dial_number(lead);
        if (number.empty() || blocked.count(number)) continue;
        auto at = history.find(number);
        const DialAttempt* latest = at != history.end() && !at->second.empty() ? &at->second.back() : nullptr;
        if (latest && latest->due_at == 0) continue;
        const auto callback = latest ? std::nullopt : legacy_callback(lead);
        if (!latest && !callback && !trim(value(lead, L"callback_date")).empty()) continue;
        DialLead entry{&lead, number, latest ? latest->due_at : callback.value_or(0),
                       latest ? latest->outcome == DialOutcome::Callback : callback.has_value()};
        auto [index, first] = emitted.emplace(number, queue.size());
        if (first) queue.push_back(std::move(entry));
        else if (entry.callback && (!queue[index->second].callback || entry.due_at > queue[index->second].due_at))
            queue[index->second] = std::move(entry);
    }
    std::stable_sort(queue.begin(), queue.end(), [](const DialLead& a, const DialLead& b) {
        if (a.callback != b.callback) return a.callback;
        return a.due_at < b.due_at;
    });
    return queue;
}

bool load_dial_history(const wstring& path, DialHistory& history) {
    string bytes;
    if (!read_file(path, bytes)) {
        DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes == INVALID_FILE_ATTRIBUTES &&
               (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND);
    }
    Json data;
    if (!json_parse(bytes, data) || data.kind != Json::Object) return false;
    DialHistory loaded;
    auto valid_stamp = [](const Json& part) {
        return part.kind == Json::Number && part.n >= 0 && part.n <= 253402300799.0 && std::floor(part.n) == part.n;
    };
    for (const auto& [number, entries] : data.fields) {
        if (number.size() != 10 || digits(number) != number || entries.kind != Json::Array || entries.items.empty())
            return false;
        auto [item, inserted] = loaded.try_emplace(number);
        if (!inserted) return false;
        for (const auto& entry : entries.items) {
            if (entry.kind != Json::Array || entry.items.size() != 3) return false;
            const auto& parts = entry.items;
            if (!valid_stamp(parts[0]) || parts[0].n > (int)DialOutcome::DoNotCall ||
                !valid_stamp(parts[1]) || !valid_stamp(parts[2])) return false;
            auto outcome = (DialOutcome)(int)parts[0].n;
            const bool closed = outcome == DialOutcome::Reached || outcome == DialOutcome::DoNotCall;
            if (closed ? parts[2].n != 0 : parts[2].n <= parts[1].n) return false;
            item->second.push_back({outcome, (long long)parts[1].n, (long long)parts[2].n});
        }
    }
    history.swap(loaded);
    return true;
}

bool save_dial_history(const wstring& path, const DialHistory& history) {
    Json data;
    data.kind = Json::Object;
    for (const auto& [number, attempts] : history) {
        Json entries;
        entries.kind = Json::Array;
        for (const auto& attempt : attempts) {
            Json entry;
            entry.kind = Json::Array;
            for (auto field : {(long long)attempt.outcome, attempt.recorded_at, attempt.due_at}) {
                Json part;
                part.kind = Json::Number;
                part.n = (double)field;
                entry.items.push_back(part);
            }
            entries.items.push_back(std::move(entry));
        }
        data.fields.emplace_back(number, std::move(entries));
    }
    return write_file_replace(path, json_write(data));
}
