#include "leads.h"

#include <algorithm>
#include <cmath>
#include <regex>

const std::vector<wstring> HEADER = {L"uid", L"first", L"last", L"city", L"state", L"phone", L"email", L"flipkey", L"ext",
                                     L"hist", L"zip", L"dates", L"status", L"notes", L"last_updated", L"source_file",
                                     L"sms_step", L"quotes", L"objection", L"call_log", L"callback_date"};
static const wstring ADDED_AT_NOTE = L"Added to leads CSV: ";

static const wstring& field(const Lead& row, const wchar_t* key) {
    static const wstring empty;
    auto at = row.find(key);
    return at == row.end() ? empty : at->second;
}

wstring digits(const wstring& s) {
    wstring d;
    for (wchar_t c : s)
        if (c >= L'0' && c <= L'9') d += c;
    return d.size() == 11 && d[0] == L'1' ? d.substr(1) : d;
}

// ---------------------------------------------------------------- CSV

static bool parse_csv(const wstring& text, std::vector<std::vector<wstring>>& rows) {
    std::vector<wstring> row;
    wstring cell;
    size_t i = 0, n = text.size();
    bool any = false;
    while (i < n) {
        if (text[i] == L'"' && cell.empty()) {
            ++i;
            while (true) {
                if (i >= n) return false;  // A quote never closed.
                if (text[i] == L'"') {
                    if (i + 1 < n && text[i + 1] == L'"') { cell += L'"'; i += 2; continue; }
                    ++i;
                    break;
                }
                cell += text[i++];
            }
            if (i < n && text[i] != L',' && text[i] != L'\r' && text[i] != L'\n') return false;  // csv strict
            any = true;
            continue;
        }
        wchar_t c = text[i];
        if (c == L',') {
            row.push_back(cell);
            cell.clear();
            any = true;
            ++i;
        } else if (c == L'\r' || c == L'\n') {
            if (c == L'\r' && i + 1 < n && text[i + 1] == L'\n') ++i;
            ++i;
            if (any || !cell.empty()) row.push_back(cell);
            if (!row.empty()) rows.push_back(row);
            row.clear();
            cell.clear();
            any = false;
        } else if (c == L'"') {
            return false;  // A quote inside an unquoted value.
        } else {
            cell += c;
            any = true;
            ++i;
        }
    }
    if (any || !cell.empty()) row.push_back(cell);
    if (!row.empty()) rows.push_back(row);
    return true;
}

static wstring csv_cell(const wstring& value) {
    if (value.find_first_of(L",\"\r\n") == wstring::npos) return value;
    wstring out = L"\"";
    for (wchar_t c : value) out += c == L'"' ? L"\"\"" : wstring(1, c);
    return out + L"\"";
}

CallStats count_calls(const string& data, const wstring& today) {
    CallStats stats;
    string body = data.compare(0, 3, "\xEF\xBB\xBF") == 0 ? data.substr(3) : data;
    std::vector<std::vector<wstring>> rows;
    if (!parse_csv(from_utf8(body), rows) || rows.empty()) return stats;  // Being written: the next look gets it.
    std::map<wstring, size_t> column;
    for (size_t k = 0; k < rows[0].size(); ++k) column[rows[0][k]] = k;
    auto cell = [&](const std::vector<wstring>& row, const wchar_t* name) {
        auto it = column.find(name);
        return it != column.end() && it->second < row.size() ? row[it->second] : wstring();
    };
    for (size_t i = 1; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (cell(row, L"date") != today) continue;
        ++stats.today;
        wstring result = cell(row, L"result");
        if (result == L"intercept") ++stats.intercepts;
        if (result == L"normal") ++stats.normal;
        if (result == L"no answer") ++stats.no_answer;
        // Answered: the call lasted more than a minute. RingCentral's ANSWER state is missed on some long calls and
        // shows on short ones, so it is not used.
        wstring seconds = cell(row, L"seconds");
        bool answered = !seconds.empty() && seconds.find_first_not_of(L"0123456789") == wstring::npos &&
                        (seconds.size() > 6 || std::stol(seconds) > ANSWERED_SECONDS);
        if (answered) ++stats.answered;
        if (cell(row, L"time") >= stats.last_time) {
            stats.last_answered = answered;
            stats.last_time = cell(row, L"time");
            stats.last_name = cell(row, L"name");
            wstring city = cell(row, L"city"), state = cell(row, L"state");
            stats.last_place = city.empty() ? state : state.empty() ? city : city + L", " + state;
            stats.last_seconds = cell(row, L"seconds");
            stats.last_result = result;
        }
    }
    return stats;
}

bool parse_leads(const string& data, std::vector<Lead>& out, wstring& error) {
    string body = data.compare(0, 3, "\xEF\xBB\xBF") == 0 ? data.substr(3) : data;
    std::vector<std::vector<wstring>> rows;
    if (!parse_csv(from_utf8(body), rows)) { error = L"The CSV could not be read."; return false; }
    if (rows.empty() || rows[0] != HEADER) { error = L"CSV columns are not the expected 21"; return false; }
    out.clear();
    for (size_t r = 1; r < rows.size(); ++r) {
        if (rows[r].size() != HEADER.size()) { error = L"CSV columns are not the expected 21"; return false; }
        Lead lead;
        for (size_t c = 0; c < HEADER.size(); ++c) lead[HEADER[c]] = rows[r][c];
        out.push_back(std::move(lead));
    }
    return true;
}

// ---------------------------------------------------------------- dates

static long long days_from_civil(long long y, unsigned m, unsigned d) {
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

// An ISO time with its offset, such as 2026-11-26T12:37:03-05:00, as UTC seconds. Without an offset: none.
static std::optional<long long> iso_utc(const wstring& text) {
    static const std::wregex form(
        LR"(\s*(\d{4})-(\d{2})-(\d{2})[T ](\d{2}):(\d{2})(?::(\d{2})(?:\.\d{1,6})?)?(Z|[+-]\d{2}:?\d{2})\s*)");
    std::wsmatch m;
    if (!std::regex_match(text, m, form)) return std::nullopt;
    int month = std::stoi(m[2]), day = std::stoi(m[3]), hour = std::stoi(m[4]), minute = std::stoi(m[5]);
    int second = m[6].matched ? std::stoi(m[6]) : 0;
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 59) return std::nullopt;
    long long seconds = days_from_civil(std::stoi(m[1]), month, day) * 86400 + hour * 3600 + minute * 60 + second;
    wstring zone = m[7];
    if (zone != L"Z") {
        wstring numbers = zone.substr(1);
        numbers.erase(std::remove(numbers.begin(), numbers.end(), L':'), numbers.end());
        int offset = std::stoi(numbers.substr(0, 2)) * 3600 + std::stoi(numbers.substr(2, 2)) * 60;
        seconds -= zone[0] == L'+' ? offset : -offset;
    }
    return seconds;
}

std::optional<long long> added_at(const Lead& row) {
    for (const wstring& line : split_lines(field(row, L"notes")))
        if (starts_with(line, ADDED_AT_NOTE))
            if (auto stamp = iso_utc(line.substr(ADDED_AT_NOTE.size()))) return stamp;
    return std::nullopt;
}

const Lead* latest_lead(const std::vector<Lead>& records, std::optional<long long>& added) {
    added.reset();
    if (records.empty()) return nullptr;
    const Lead* latest = &records.back();
    for (const Lead& row : records) {
        auto stamp = added_at(row);
        if (stamp && (!added || *stamp >= *added)) { latest = &row; added = stamp; }
    }
    return latest;
}

wstring local_stamp(long long utc_seconds) {
    ULARGE_INTEGER ticks;
    ticks.QuadPart = (unsigned long long)(utc_seconds + 11644473600LL) * 10000000ULL;
    FILETIME utc{ticks.LowPart, ticks.HighPart}, local;
    SYSTEMTIME t;
    FileTimeToLocalFileTime(&utc, &local);
    FileTimeToSystemTime(&local, &t);
    static const wchar_t* MONTHS[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
                                      L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
    wchar_t buffer[64];
    int hour = t.wHour % 12 ? t.wHour % 12 : 12;
    swprintf_s(buffer, L"%s %02d, %d %02d:%02d:%02d %s", MONTHS[t.wMonth - 1], t.wDay, t.wYear, hour, t.wMinute, t.wSecond,
               t.wHour < 12 ? L"AM" : L"PM");
    return buffer;
}

// ---------------------------------------------------------------- names and places

static const std::vector<std::pair<wstring, wstring>> STATES = {
    {L"alabama", L"AL"}, {L"alaska", L"AK"}, {L"arizona", L"AZ"}, {L"arkansas", L"AR"}, {L"california", L"CA"},
    {L"colorado", L"CO"}, {L"connecticut", L"CT"}, {L"delaware", L"DE"}, {L"district of columbia", L"DC"},
    {L"florida", L"FL"}, {L"georgia", L"GA"}, {L"hawaii", L"HI"}, {L"idaho", L"ID"}, {L"illinois", L"IL"},
    {L"indiana", L"IN"}, {L"iowa", L"IA"}, {L"kansas", L"KS"}, {L"kentucky", L"KY"}, {L"louisiana", L"LA"},
    {L"maine", L"ME"}, {L"maryland", L"MD"}, {L"massachusetts", L"MA"}, {L"michigan", L"MI"}, {L"minnesota", L"MN"},
    {L"mississippi", L"MS"}, {L"missouri", L"MO"}, {L"montana", L"MT"}, {L"nebraska", L"NE"}, {L"nevada", L"NV"},
    {L"new hampshire", L"NH"}, {L"new jersey", L"NJ"}, {L"new mexico", L"NM"}, {L"new york", L"NY"},
    {L"north carolina", L"NC"}, {L"north dakota", L"ND"}, {L"ohio", L"OH"}, {L"oklahoma", L"OK"}, {L"oregon", L"OR"},
    {L"pennsylvania", L"PA"}, {L"puerto rico", L"PR"}, {L"rhode island", L"RI"}, {L"south carolina", L"SC"},
    {L"south dakota", L"SD"}, {L"tennessee", L"TN"}, {L"texas", L"TX"}, {L"utah", L"UT"}, {L"vermont", L"VT"},
    {L"virginia", L"VA"}, {L"washington", L"WA"}, {L"west virginia", L"WV"}, {L"wisconsin", L"WI"}, {L"wyoming", L"WY"}};

static const wstring* find_state(const wstring& name) {
    wstring key = lower(name);
    for (auto& state : STATES)
        if (state.first == key) return &state.second;
    return nullptr;
}

static bool is_abbreviation(const wstring& code) {
    for (auto& state : STATES)
        if (state.second == code) return true;
    return false;
}

wstring state_abbreviation(const wstring& state) {
    const wstring* code = find_state(state);
    return code ? *code : state;
}

static wstring join(const std::vector<wstring>& parts, const wstring& between) {
    wstring out;
    for (auto& part : parts)
        if (!part.empty()) out += (out.empty() ? L"" : between) + part;
    return out;
}

wstring lead_name(const Lead& row) {
    wstring name = join({trim(field(row, L"first")), trim(field(row, L"last"))}, L" ");
    return name.empty() ? L"Name unavailable" : name;
}

wstring lead_zip(const Lead& row) {
    wstring text = trim(field(row, L"zip"));
    static const std::wregex four(LR"([0-9]{4})");
    return std::regex_match(text, four) ? L"0" + text : text;  // The CSV drops the leading zero of some ZIP codes.
}

wstring lead_summary(const Lead& row, bool include_name) {
    wstring place = join({trim(field(row, L"city")), state_abbreviation(trim(field(row, L"state")))}, L", ");
    place = join({place, lead_zip(row)}, L" ");
    return join({include_name ? lead_name(row) : L"", trim(field(row, L"phone")), place}, L" · ");
}

wstring abbreviate_state(const wstring& location) {
    std::vector<wstring> parts;
    size_t start = 0;
    while (true) {
        size_t at = location.find(L',', start);
        parts.push_back(trim(location.substr(start, at == wstring::npos ? wstring::npos : at - start)));
        if (at == wstring::npos) break;
        start = at + 1;
    }
    static const std::wregex skip(LR"(USA|United States|[0-9]{5}(-[0-9]{4})?)");
    static const std::wregex state_zip(LR"((.+?)(\s+[0-9]{5}(?:-[0-9]{4})?)?)");
    for (size_t index = parts.size() - 1; index > 0; --index) {
        if (std::regex_match(parts[index], skip)) continue;
        std::wsmatch m;
        if (std::regex_match(parts[index], m, state_zip))
            if (const wstring* code = find_state(m[1])) parts[index] = *code + wstring(m[2]);
        break;
    }
    wstring out;
    for (size_t k = 0; k < parts.size(); ++k) out += (k ? L", " : L"") + parts[k];
    return out;
}

static bool has_letter(const wstring& s) {
    for (wchar_t c : s)
        if (iswalpha(c) && !iswdigit(c) && c != L'_') return true;
    return false;
}

std::vector<const Lead*> search_leads(const std::vector<Lead>& records, const wstring& query_text, size_t limit) {
    // Lower case, runs of spaces made one.
    wstring query;
    for (wchar_t c : lower(query_text)) {
        if (iswspace(c)) { if (!query.empty() && query.back() != L' ') query += L' '; }
        else query += c;
    }
    while (!query.empty() && query.back() == L' ') query.pop_back();
    if (query.empty()) return {};
    // Without letters the whole text is one phone number, spaces and punctuation included.
    std::vector<wstring> words;
    if (has_letter(query)) {
        size_t start = 0;
        while (start <= query.size()) {
            size_t at = query.find(L' ', start);
            words.push_back(query.substr(start, at == wstring::npos ? wstring::npos : at - start));
            if (at == wstring::npos) break;
            start = at + 1;
        }
    } else {
        words.push_back(query);
    }
    struct Found { int score; wstring first, last; const Lead* row; };
    std::vector<Found> found;
    for (const Lead& row : records) {
        wstring first = lower(trim(field(row, L"first"))), last = lower(trim(field(row, L"last")));
        wstring phone = digits(field(row, L"phone"));
        int score = 0;
        bool matched = true;
        for (const wstring& word : words) {
            wstring number = digits(word);
            if (!number.empty() && !has_letter(word)) {
                if (phone.find(number) == wstring::npos) { matched = false; break; }
                score += starts_with(phone, number) ? 0 : 1;
            } else if (starts_with(first, word)) {
            } else {
                bool part = false;
                for (const wstring& piece : {first, last}) {
                    size_t start = 0;
                    while (start <= piece.size() && !part) {
                        size_t at = piece.find(L' ', start);
                        wstring bit = piece.substr(start, at == wstring::npos ? wstring::npos : at - start);
                        if (!bit.empty() && starts_with(bit, word)) part = true;
                        if (at == wstring::npos) break;
                        start = at + 1;
                    }
                }
                if (starts_with(last, word) || part) score += 1;
                else if (first.find(word) != wstring::npos || last.find(word) != wstring::npos) score += 2;
                else { matched = false; break; }
            }
        }
        if (matched) found.push_back({score, first, last, &row});
    }
    std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
        if (a.score != b.score) return a.score < b.score;
        if (a.first != b.first) return a.first < b.first;
        return a.last < b.last;
    });
    std::vector<const Lead*> out;
    for (size_t k = 0; k < found.size() && k < limit; ++k) out.push_back(found[k].row);
    return out;
}

string act_customer_json(const Lead* row, const wstring& query_text) {
    std::vector<std::pair<wstring, wstring>> details = {{L"first", L""}, {L"last", L""}, {L"address", L""},
                                                        {L"city", L""}, {L"state", L""}, {L"zip", L""}};
    auto set = [&](const wchar_t* key, const wstring& value) {
        for (auto& item : details)
            if (item.first == key) item.second = value;
    };
    wstring home_city, home_state, home_zip;
    if (row) {
        set(L"first", trim(field(*row, L"first")));
        set(L"last", trim(field(*row, L"last")));
        home_city = trim(field(*row, L"city"));
        home_state = state_abbreviation(trim(field(*row, L"state")));
        home_zip = lead_zip(*row);
    }
    static const std::wregex country(LR"(,?\s*(?:USA|United States)$)", std::regex::icase);
    wstring query = std::regex_replace(trim(query_text), country, L"");
    static const std::wregex zip(LR"([0-9]{5})");
    static const std::wregex address(
        LR"((?:(.*\d.*),\s*)?([^,\d]+),\s*([A-Za-z][A-Za-z ]*?)(?:,?\s+([0-9]{5})(?:-[0-9]{4})?)?)");
    std::wsmatch m;
    if (std::regex_match(query, zip)) {
        set(L"zip", query);
        if (home_zip.substr(0, 5) == query) {  // The building is where the lead lives, so their city and state fit.
            set(L"city", home_city);
            set(L"state", home_state);
        }
    } else if (std::regex_match(query, m, address)) {
        wstring state = m[3];
        const wstring* code = find_state(state);
        wstring upper = state;
        CharUpperBuffW(upper.data(), (DWORD)upper.size());
        state = code ? *code : upper;
        if (is_abbreviation(state)) {
            set(L"address", trim(m[1]));
            set(L"city", trim(m[2]));
            set(L"state", state);
            set(L"zip", m[4].matched ? wstring(m[4]) : L"");
        }
    }
    string out = "{";
    for (size_t k = 0; k < details.size(); ++k)
        out += (k ? ", " : "") + json_quote(details[k].first) + ": " + json_quote(details[k].second);
    return out + "}";
}

// ---------------------------------------------------------------- notes

static wstring lead_id(const Lead& row) {
    static const std::wregex id(LR"(^Lead ID: (\S+)\s*$)");
    for (const wstring& line : split_lines(field(row, L"notes"))) {
        std::wsmatch m;
        if (std::regex_match(line, m, id)) return m[1];
    }
    return L"";
}

static wstring added_line(const Lead& row) {
    for (const wstring& line : split_lines(field(row, L"notes")))
        if (starts_with(line, ADDED_AT_NOTE) && iso_utc(line.substr(ADDED_AT_NOTE.size()))) return line;
    return L"";
}

// One add or save at a time, with rc_add_lead.py too: it locks the first byte of the same file.
struct OnlyOne {
    HANDLE file = INVALID_HANDLE_VALUE;
    bool locked = false;
    OnlyOne() {
        wchar_t folder[MAX_PATH];
        GetTempPathW(MAX_PATH, folder);
        file = CreateFileW((wstring(folder) + L"rc_add_lead.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
        for (int attempt = 0; file != INVALID_HANDLE_VALUE && attempt < 10 && !locked; ++attempt) {
            locked = LockFile(file, 0, 0, 1, 0) != 0;
            if (!locked) Sleep(1000);
        }
    }
    ~OnlyOne() {
        if (locked) UnlockFile(file, 0, 0, 1, 0);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
};

wstring save_notes(const wstring& path, const Lead& lead, const wstring& notes_text) {
    static const wchar_t* IDENTITY[] = {L"uid", L"first", L"last", L"phone", L"email", L"flipkey", L"source_file"};
    auto same = [&](const Lead& row) {
        for (const wchar_t* key : IDENTITY)
            if (field(row, key) != field(lead, key)) return false;
        return lead_id(row) == lead_id(lead) && added_at(row) == added_at(lead);
    };
    OnlyOne lock;
    if (!lock.locked) return L"Another program is saving leads. Try Save again.";
    string before;
    if (!read_file(path, before)) return L"The CSV could not be read.";
    std::vector<Lead> records;
    wstring error;
    if (!parse_leads(before, records, error)) return L"Could not save note. " + error;
    std::vector<Lead*> matching;
    for (Lead& row : records)
        if (same(row)) matching.push_back(&row);
    if (matching.size() != 1) return L"Could not save note. The lead could not be uniquely matched in the CSV.";
    Lead& row = *matching[0];
    if (row[L"notes"] != field(lead, L"notes"))
        return L"Could not save note. The notes changed after this editor opened. Reopen it to see the latest notes.";
    wstring notes = notes_text;
    if (notes == row[L"notes"]) return L"";
    wstring stamp = added_line(lead);
    if (!stamp.empty()) {
        auto lines = split_lines(notes);
        if (std::find(lines.begin(), lines.end(), stamp) == lines.end()) notes = notes.empty() ? stamp : stamp + L"\n" + notes;
    }
    row[L"notes"] = notes;
    wstring text;
    for (size_t c = 0; c < HEADER.size(); ++c) text += (c ? L"," : L"") + csv_cell(HEADER[c]);
    text += L"\r\n";
    for (const Lead& item : records) {
        for (size_t c = 0; c < HEADER.size(); ++c) text += (c ? L"," : L"") + csv_cell(field(item, HEADER[c].c_str()));
        text += L"\r\n";
    }
    string data = (before.compare(0, 3, "\xEF\xBB\xBF") == 0 ? "\xEF\xBB\xBF" : "") + to_utf8(text);
    if (!write_file_replace(path, data)) return L"The CSV is locked. Close it in Excel and try Save again.";
    return L"";
}

// ---------------------------------------------------------------- the Building tab's numbers

// Writeable is the lowest price that can be sold; 1.13 / 1.39 of ACT's price (a 13% markup on cost).
const PriceRow PRICES[3] = {{L"Writeable", 113, 139}, {L"39%", 1, 1}, {L"Sticker shock", 220, 100}};
const wchar_t* STICKER_FACTOR = L"2.20";
const int MIN_WIND = 115;  // Lowest Wind Speed (Ultimate) to enter in ACT, in mph.

static long long half_up(long long numerator, long long denominator) {
    return (2 * numerator + denominator) / (2 * denominator);
}

static wstring money(long long cents) {
    wstring whole = std::to_wstring(cents / 100);
    for (int at = (int)whole.size() - 3; at > 0; at -= 3) whole.insert(at, L",");
    wchar_t part[4];
    swprintf_s(part, L"%02lld", cents % 100);
    return L"$" + whole + L"." + part;
}

std::optional<std::vector<std::pair<wstring, wstring>>> price_lines(const wstring& price) {
    wstring text = trim(price);
    if (starts_with(text, L"$")) text = text.substr(1);
    text.erase(std::remove(text.begin(), text.end(), L','), text.end());
    static const std::wregex number(LR"(([0-9]+)(?:\.([0-9]{1,2}))?)");
    std::wsmatch m;
    if (!std::regex_match(text, m, number)) return std::nullopt;
    wstring fraction = m[2].matched ? wstring(m[2]) : L"0";
    if (fraction.size() == 1) fraction += L"0";
    long long cents = std::stoll(m[1]) * 100 + std::stoll(fraction);
    std::vector<std::pair<wstring, wstring>> out;
    for (const PriceRow& row : PRICES) {
        long long value = half_up(cents * row.numerator, row.denominator);
        out.emplace_back(money(value), money(half_up(value * 25, 100)));  // 25% deposit
    }
    return out;
}

std::optional<int> parse_inches(const wstring& raw) {
    wstring t = trim(raw);
    size_t i = 0;
    auto is_digit = [&](size_t k) { return k < t.size() && t[k] >= L'0' && t[k] <= L'9'; };
    auto spaces = [&] { while (i < t.size() && iswspace(t[i])) ++i; };
    size_t start = i;
    while (is_digit(i) && i - start < 5) ++i;
    if (i == start || i - start > 4) return std::nullopt;
    wstring feet = t.substr(start, i - start);
    if (i < t.size() && t[i] == L'.') {
        size_t dot = i++;
        while (is_digit(i)) ++i;
        if (i == dot + 1) return std::nullopt;
        feet = t.substr(start, i - start);
    }
    spaces();
    int inch = 0;
    if (i < t.size() && t[i] == L'\'') {
        ++i;
        size_t after = i;
        spaces();
        if (i < t.size() && t[i] == L'-') ++i;
        spaces();
        size_t from = i;
        while (is_digit(i) && i - from < 3) ++i;
        if (i > from && i - from <= 2) {
            inch = std::stoi(t.substr(from, i - from));
            spaces();
            if (i < t.size() && t[i] == L'"') ++i;
        } else {
            i = after;  // Only the feet mark.
        }
    }
    if (i != t.size()) return std::nullopt;
    double inches = std::stod(feet) * 12 + inch;
    if (inch > 11 || inches < 1 || std::fabs(inches - std::round(inches)) > 0.001) return std::nullopt;
    return (int)std::round(inches);
}

static const int NA_SNOW = 40;  // Snow load used when ASCE gives "NA".

std::optional<std::pair<int, int>> act_loads(const wstring& wind_text, const wstring& snow_text) {
    static const std::wregex wind(LR"(([0-9]+(?:\.[0-9]+)?)\s*V?mph)", std::regex::icase);
    static const std::wregex snow(L"([0-9]+(?:\\.[0-9]+)?)\\s*lb/ft(?:²|2)", std::regex::icase);
    std::wsmatch w, s;
    wstring wt = trim(wind_text), st = trim(snow_text);
    if (!std::regex_match(wt, w, wind)) return std::nullopt;
    int wind_value = std::max(MIN_WIND, (int)std::ceil(std::stod(w[1])));
    static const std::wregex none(L"n/?a", std::regex::icase);
    if (std::regex_match(st, none)) return std::make_pair(wind_value, NA_SNOW);  // ASCE has no snow number here (Alaska).
    if (!std::regex_match(st, s, snow)) return std::nullopt;
    return std::make_pair(wind_value, (int)std::ceil(std::stod(s[1])));
}
