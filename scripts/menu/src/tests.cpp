// JG-SalesPilot.exe --self-test: checks the parts that need no window, against what the Python menu gave.
// Prints one line per check and returns the number that failed.
#include "leads.h"
#include "dialer.h"
#include "native.h"
#include "update.h"
#include "access.h"

#include <clocale>
#include <cstdio>

static int failed = 0, passed = 0;

static void check(bool ok, const wstring& name, const wstring& got = L"") {
    if (ok) { ++passed; return; }
    ++failed;
    wprintf(L"  FAIL  %s%s%s\n", name.c_str(), got.empty() ? L"" : L"  got: ", got.c_str());
}

static wstring opt(const std::optional<int>& value) { return value ? std::to_wstring(*value) : L"None"; }

int self_test() {
    // A windows program has no console: print to the one it was started from, unless the output is redirected.
    HANDLE given = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!given || given == INVALID_HANDLE_VALUE) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        FILE* stream = nullptr;
        freopen_s(&stream, "CONOUT$", "w", stdout);
    }
    _wsetlocale(LC_ALL, L".UTF8");

    struct { const wchar_t* price; const wchar_t* lines[6]; } prices[] = {
        {L"$24,425.78", {L"$19,856.93", L"$4,964.23", L"$24,425.78", L"$6,106.45", L"$53,736.72", L"$13,434.18"}},
        {L"$100.00", {L"$81.29", L"$20.32", L"$100.00", L"$25.00", L"$220.00", L"$55.00"}},
        {L"$0.01", {L"$0.01", L"$0.00", L"$0.01", L"$0.00", L"$0.02", L"$0.01"}},
        {L"$1,234,567.89", {L"$1,003,641.52", L"$250,910.38", L"$1,234,567.89", L"$308,641.97", L"$2,716,049.36", L"$679,012.34"}},
        {L"$99.99", {L"$81.29", L"$20.32", L"$99.99", L"$25.00", L"$219.98", L"$55.00"}},
    };
    for (auto& c : prices) {
        auto lines = price_lines(c.price);
        wstring got;
        bool ok = lines && lines->size() == 3;
        for (int k = 0; ok && k < 3; ++k) {
            ok = (*lines)[k].first == c.lines[2 * k] && (*lines)[k].second == c.lines[2 * k + 1];
            got += (*lines)[k].first + L"/" + (*lines)[k].second + L" ";
        }
        check(ok, wstring(L"price_lines ") + c.price, got);
    }

    struct { const wchar_t* text; int want; } inches[] = {
        {L"40", 480}, {L"40.5", 486}, {L"40'", 480}, {L"40' 6\"", 486}, {L"40'6", 486}, {L"40' - 11\"", 491},
        {L"40' 12", -1}, {L"40.1", -1}, {L"0", -1}, {L"abc", -1}, {L"12345", -1}, {L"40 ' 3", 483}, {L"", -1}, {L" 9 ", 108}};
    for (auto& c : inches) {
        auto got = parse_inches(c.text);
        check(c.want < 0 ? !got : got == c.want, wstring(L"parse_inches \"") + c.text + L"\"", opt(got));
    }

    auto loads = act_loads(L"105 Vmph", L"20 lb/ft\u00B2");
    check(loads && loads->first == 115 && loads->second == 20, L"act_loads minimum wind");
    loads = act_loads(L"140.2 mph", L"12.1 lb/ft2");
    check(loads && loads->first == 141 && loads->second == 13, L"act_loads rounds up");
    check(!act_loads(L"n/a", L"20 lb/ft\u00B2"), L"act_loads not a value");
    loads = act_loads(L"110 Vmph", L"NA");
    check(loads && loads->first == 115 && loads->second == 40, L"act_loads NA snow is 40");

    struct { const wchar_t* in; const wchar_t* out; } places[] = {
        {L"Wichita, Kansas 67202, USA", L"Wichita, KS 67202, USA"}, {L"Kansas, Oklahoma", L"Kansas, OK"},
        {L"Topeka, Kansas", L"Topeka, KS"}, {L"Austin, Texas, United States", L"Austin, TX, United States"},
        {L"Somewhere", L"Somewhere"}};
    for (auto& c : places) check(abbreviate_state(c.in) == c.out, wstring(L"abbreviate_state ") + c.in, abbreviate_state(c.in));

    Lead row{{L"first", L"Jo"}, {L"last", L"Smith"}, {L"city", L"Wichita"}, {L"state", L"Kansas"}, {L"zip", L"7202"},
             {L"phone", L"(316) 555-1212"}};
    check(lead_summary(row) == L"Jo Smith \u00B7 (316) 555-1212 \u00B7 Wichita, KS 07202", L"lead_summary", lead_summary(row));

    struct { const wchar_t* query; const char* json; } customers[] = {
        {L"07202", R"({"first": "Jo", "last": "Smith", "address": "", "city": "Wichita", "state": "KS", "zip": "07202"})"},
        {L"67202", R"({"first": "Jo", "last": "Smith", "address": "", "city": "", "state": "", "zip": "67202"})"},
        {L"12 Main St, Wichita, Kansas 67202, USA",
         R"({"first": "Jo", "last": "Smith", "address": "12 Main St", "city": "Wichita", "state": "KS", "zip": "67202"})"},
        {L"Wichita, KS", R"({"first": "Jo", "last": "Smith", "address": "", "city": "Wichita", "state": "KS", "zip": ""})"},
        {L"Paris, France", R"({"first": "Jo", "last": "Smith", "address": "", "city": "", "state": "", "zip": ""})"}};
    for (auto& c : customers)
        check(act_customer_json(&row, c.query) == c.json, wstring(L"act_customer ") + c.query, from_utf8(act_customer_json(&row, c.query)));
    check(act_customer_json(nullptr, L"67202") == R"({"first": "", "last": "", "address": "", "city": "", "state": "", "zip": "67202"})",
          L"act_customer without a lead");

    std::vector<Lead> records;
    for (auto [first, last, phone] : {std::tuple{L"Jo", L"Smith", L"3165551212"}, {L"John", L"Adams", L"2125550000"},
                                      {L"Al", L"Johnson", L"3165559999"}, {L"Bob", L"Jo", L"1-316-555-1212"}})
        records.push_back({{L"first", first}, {L"last", last}, {L"phone", phone}, {L"city", L""}, {L"state", L""}, {L"zip", L""}});
    struct { const wchar_t* query; std::vector<wstring> names; } searches[] = {
        {L"jo", {L"Jo Smith", L"John Adams", L"Al Johnson", L"Bob Jo"}}, {L"316", {L"Al Johnson", L"Bob Jo", L"Jo Smith"}},
        {L"555 1212", {L"Bob Jo", L"Jo Smith"}}, {L"smi", {L"Jo Smith"}}, {L"hn", {L"Al Johnson", L"John Adams"}},
        {L"jo sm", {L"Jo Smith"}}, {L"x", {}}};
    for (auto& c : searches) {
        std::vector<wstring> got;
        wstring shown;
        for (const Lead* found : search_leads(records, c.query)) {
            got.push_back(lead_name(*found));
            shown += lead_name(*found) + L"; ";
        }
        check(got == c.names, wstring(L"search_leads \"") + c.query + L"\"", shown);
    }

    // leads.csv: read, latest lead, notes saved and read back, other rows untouched.
    wchar_t folder[MAX_PATH];
    GetTempPathW(MAX_PATH, folder);
    wstring path = wstring(folder) + L"rc_menu_self_test.csv";
    string header;
    for (size_t k = 0; k < HEADER.size(); ++k) header += (k ? "," : "") + to_utf8(HEADER[k]);
    auto csv_row = [](const string& first, const string& notes) {
        string cells[21];
        cells[0] = "u-" + first;
        cells[1] = first;
        cells[13] = notes;
        string out;
        for (int k = 0; k < 21; ++k) out += (k ? "," : "") + cells[k];
        return out;
    };
    string data = "\xEF\xBB\xBF" + header + "\r\n" +
                  csv_row("Ann", "\"Added to leads CSV: 2026-11-25T09:00:00-05:00\nLead ID: 5\"") + "\r\n" +
                  csv_row("Ben", "\"Added to leads CSV: 2026-11-26T08:00:00-05:00\nsaid \"\"hi\"\", call back\"") + "\r\n" +
                  csv_row("Cy", "") + "\r\n";
    write_file_replace(path, data);
    string read;
    std::vector<Lead> leads;
    wstring error;
    check(read_file(path, read) && parse_leads(read, leads, error) && leads.size() == 3, L"parse_leads", error);
    std::optional<long long> added;
    const Lead* latest = leads.size() == 3 ? latest_lead(leads, added) : nullptr;
    check(latest && latest->at(L"first") == L"Ben" && added, L"latest_lead is the newest added");
    check(leads.size() == 3 && leads[1].at(L"notes") == L"Added to leads CSV: 2026-11-26T08:00:00-05:00\nsaid \"hi\", call back",
          L"quoted notes with a new line");
    if (leads.size() == 3) {
        error = save_notes(path, leads[0], L"Called, wants 30x40");
        check(error.empty(), L"save_notes", error);
        std::vector<Lead> again;
        read_file(path, read);
        check(parse_leads(read, again, error) && again.size() == 3 &&
                  again[0].at(L"notes") == L"Added to leads CSV: 2026-11-25T09:00:00-05:00\nCalled, wants 30x40" &&
                  again[1].at(L"notes") == leads[1].at(L"notes") && again[2].at(L"first") == L"Cy",
              L"save_notes keeps the added time and the other rows");
        check(read.compare(0, 3, "\xEF\xBB\xBF") == 0, L"save_notes keeps the byte order mark");
        check(!save_notes(path, leads[0], L"stale").empty(), L"save_notes refuses notes changed since the editor opened");
    }
    DeleteFileW(path.c_str());

    Json parsed;
    check(json_parse("{\"a\": true, \"b\": 3, \"c\": \"\\u00e9\\n\", \"d\": [1, {\"e\": null}]}", parsed) &&
              parsed.get(L"a")->b && parsed.get(L"b")->n == 3 && parsed.get(L"c")->s == L"\u00e9\n",
          L"json_parse");
    check(json_quote(L"\u00e9\"") == "\"\\u00e9\\\"\"", L"json_quote like json.dumps");
    check(base64_decode(to_utf8(base64_encode("C:\\quote.png"))) == "C:\\quote.png", L"base64 round trip");

    {
        string calls = "\xEF\xBB\xBF" "date,time,name,phone,city,state,source,lead_id\r\n"
                       "2026-11-26,17:00:00,Old Day,,,,,\r\n"
                       "2026-11-27,09:00:01,\"Smith, Al\",(316) 555-0142,Wichita,KS,x,1\r\n"
                       "2026-11-27,10:15:30,Bo Lee,,,TX,,2\r\n";
        CallStats s = count_calls(calls, L"2026-11-27");
        check(s.today == 2 && s.last_time == L"10:15:30" && s.last_name == L"Bo Lee" && s.last_place == L"TX",
              L"count_calls today and latest", std::to_wstring(s.today) + L" " + s.last_time + L" " + s.last_name);
        s = count_calls(calls + "2026-11-27,10:16:00,,,,,,\r\n", L"2026-11-27");
        check(s.today == 3 && s.last_name.empty(), L"count_calls a call with no lead");
        check(count_calls(calls, L"2026-11-28").today == 0 && count_calls("", L"2026-11-27").today == 0,
              L"count_calls new day and no file");
        string full = "date,time,name,phone,city,state,source,lead_id,seconds,connected,result,call_state\r\n"
                      "2026-11-27,09:00:00,Al,,,,,1,0,0,intercept,PENDING\r\n"
                      "2026-11-27,09:01:00,Bo,,,,,2,48,1,normal,ACTIVE / CALL-ENDED\r\n"
                      "2026-11-27,09:02:00,Di,,,,,5,3,0,no answer,pop-up: No Answer\r\n"
                      "2026-11-27,09:03:00,Cy,,,,,3,4,0,intercept,\r\n"
                      "2026-11-27,08:00:00,Old,,,,,4,,,,\r\n";
        s = count_calls(full, L"2026-11-27");
        check(s.today == 5 && s.intercepts == 2 && s.normal == 1 && s.no_answer == 1 && s.last_name == L"Cy" && s.last_seconds == L"4" &&
                  s.last_result == L"intercept",
              L"count_calls normal and intercepts",
              std::to_wstring(s.today) + L" " + std::to_wstring(s.normal) + L" " + std::to_wstring(s.intercepts));
        check(s.answered == 0 && !s.last_answered, L"count_calls nothing answered under a minute");
        string answers = "date,time,name,phone,city,state,source,lead_id,seconds,connected,result,call_state\r\n"
                         "2026-11-27,11:00:55,Al,,,,,1,8,1,normal,PENDING / DIALING / ANSWER\r\n"
                         "2026-11-27,11:01:00,Bo,,,,,2,60,1,normal,PENDING / DIALING / ANSWER\r\n"
                         "2026-11-27,11:02:00,Cy,,,,,3,78,1,normal,PENDING / DIALING\r\n"
                         "2026-11-27,11:02:30,Gu,,,,,7,,,,\r\n"
                         "2026-11-27,11:02:40,Hy,,,,,8,x61,1,normal,\r\n"
                         "2026-11-27,11:03:00,Di,,,,,4,61,1,normal,ANSWER\r\n"
                         "2026-11-26,11:04:00,Ed,,,,,5,300,1,normal,ANSWER\r\n";
        s = count_calls(answers, L"2026-11-27");
        check(s.today == 6 && s.answered == 2 && s.last_answered, L"count_calls answered: over a minute",
              std::to_wstring(s.answered));
        s = count_calls(answers + "2026-11-27,11:05:00,Fi,,,,,6,4,1,normal,PENDING / DIALING / ANSWER\r\n", L"2026-11-27");
        check(s.answered == 2 && !s.last_answered, L"count_calls last call not answered");
    }

    {
        // Seen with the BT700 (rc_headset_watch.py): the button, then volume up and volume down, which share its start.
        auto bytes = [](std::initializer_list<int> head) { std::vector<BYTE> r(64, 0); int k = 0; for (int b : head) r[k++] = (BYTE)b; return r; };
        auto button = bytes({0x07, 0x01, 0x01, 0x10, 0x0B, 0x02, 0, 0, 0x0A, 0x0E, 0x2B, 0x00, 0, 0x01, 0, 0x07});
        auto nov25 = bytes({0x07, 0x01, 0x01, 0x10, 0x0B, 0x02, 0, 0, 0x0A, 0x0E, 0x2B, 0x04, 0, 0x01, 0x0C});
        auto up = bytes({0x07, 0x01, 0x01, 0x10, 0x0B, 0x02, 0, 0, 0x0A, 0x0E, 0x2B, 0x07, 0, 0x01, 0, 0x02});
        auto down = bytes({0x07, 0x01, 0x01, 0x10, 0x0B, 0x02, 0, 0, 0x0A, 0x0E, 0x2B, 0x07, 0, 0x01, 0, 0x03});
        auto other = bytes({0x07, 0x01, 0x01, 0x10, 0x0A, 0x02, 0, 0, 0x0A, 0x0E, 0x1E, 0, 0, 0x0E});
        BYTE play[] = {0xFF, 0x04}, release[] = {0xFF, 0x00};
        check(is_voicemail_button(0xFFA2, 3, button.data(), 64) && is_voicemail_button(0xFFA2, 3, nov25.data(), 64) &&
                  is_voicemail_button(0x0C, 1, play, 2),
              L"headset: the voicemail button");
        check(!is_voicemail_button(0xFFA2, 3, up.data(), 64) && !is_voicemail_button(0xFFA2, 3, down.data(), 64) &&
                  !is_voicemail_button(0xFFA2, 3, other.data(), 64) && !is_voicemail_button(0x0C, 1, release, 2) &&
                  !is_voicemail_button(0xFFA0, 3, button.data(), 64),
              L"headset: volume up and down are not the voicemail button");
    }

    {
        std::vector<Lead> dial_leads{
            {{L"phone", L"(212) 555-0100"}},
            {{L"phone", L"2125550101"}, {L"callback_date", L"2031-01-02"}},
            {{L"phone", L"2125550102"}, {L"callback_date", L"1/3/2031"}},
            {{L"phone", L"2125550103"}},
            {{L"phone", L"+1 212-555-0103"}, {L"status", L"Do not call"}},
            {{L"phone", L"(613) 555-0104"}, {L"state", L"Ontario"}},
            {{L"phone", L"2125550105"}},
            {{L"phone", L"2125550106 ext 9"}},
            {{L"phone", L"2125550107"}, {L"callback_date", L"2031-02-30"}},
            {{L"phone", L"2125550108"}},
        };
        DialHistory dial_history{
            {L"2125550105", {{DialOutcome::DoNotCall, 100, 0}}},
            {L"2125550108", {{DialOutcome::Voicemail, 100, 86500}}},
        };
        auto queue = dial_queue(dial_leads, dial_history, true);
        check(queue.size() == 4 && queue[0].number == L"2125550101" && queue[0].callback &&
              queue[1].number == L"2125550102" && queue[1].due_at - queue[0].due_at == 86400 &&
              queue[2].number == L"2125550100" && queue[3].due_at == 86500,
              L"dialer: callbacks first, normalize numbers, apply exclusions and recycling");
        check(dial_queue(dial_leads, dial_history, false).size() == 5, L"dialer: optional Canadian filter");
        {
            std::vector<Lead> noted{
                {{L"phone", L"2125550111"}, {L"notes", L"--- 2026-12-01 ---\nDo not call back"}},
                {{L"phone", L"2125550112"}, {L"objection", L"Opted out"}},
                {{L"phone", L"2125550113"}, {L"notes", L"Don't call before noon"}},
                {{L"phone", L"2125550114"}, {L"notes", L"Wants a callback"}},
            };
            auto kept = dial_queue(noted, {}, false);
            check(kept.size() == 1 && kept[0].number == L"2125550114", L"dialer: skips leads whose notes say do not call");
        }
        wchar_t temporary[MAX_PATH]{};
        bool made_file = GetTempFileNameW(folder, L"jgd", 0, temporary) != 0;
        DialHistory loaded;
        check(made_file && save_dial_history(temporary, dial_history) && load_dial_history(temporary, loaded) &&
              dial_queue(dial_leads, loaded, true).size() == queue.size() && loaded.at(L"2125550108").back().due_at == 86500,
              L"dialer: exclusions and retries survive restart");
        if (made_file) {
            check(write_file_replace(temporary, "{\"2125550105\":[]}") && !load_dial_history(temporary, loaded),
                  L"dialer: reject an invalid history file");
            DeleteFileW(temporary);
        }
    }

    // The consumer build's update check: versions, and GitHub's latest-release JSON.
    check(compare_versions(L"v1.0.2", L"1.0.1") == 1, L"update: v1.0.2 is newer than 1.0.1");
    check(compare_versions(L"1.0.1", L"v1.0.1") == 0, L"update: 1.0.1 is v1.0.1");
    check(compare_versions(L"1.0.10", L"1.0.9") == 1, L"update: 1.0.10 is newer than 1.0.9");
    check(compare_versions(L"1.1", L"1.0.5") == 1, L"update: 1.1 is newer than 1.0.5");
    check(compare_versions(L"1.0", L"1.0.0") == 0, L"update: 1.0 is 1.0.0");
    check(compare_versions(L"0.9.9", L"1.0.0") == -1, L"update: 0.9.9 is older than 1.0.0");
    {
        auto release = parse_release(R"({"tag_name": "v1.0.2", "assets": [
            {"name": "notes.txt", "browser_download_url": "https://github.com/o/r/releases/download/v1.0.2/notes.txt"},
            {"name": "JG-SalesPilot-v1.0.2.zip", "browser_download_url": "https://github.com/o/r/releases/download/v1.0.2/JG-SalesPilot-v1.0.2.zip"}]})");
        check(release && release->version == L"1.0.2", L"update: release version", release ? release->version : L"None");
        check(release && ends_with(release->zip_url, L"/JG-SalesPilot-v1.0.2.zip"), L"update: release zip",
              release ? release->zip_url : L"None");
        check(!parse_release(R"({"tag_name": "v1.0.2", "assets": []})"), L"update: a release with no zip is skipped");
        check(!parse_release(R"({"message": "Not Found"})"), L"update: no release");
        check(!parse_release("not json"), L"update: bad JSON");
    }
    {  // JG-ActPilot's access list (access.cpp).
        const string list = "# JG-ActPilot access list\nAAAA-BBBB-CCCC allow  # note\ndddd-eeee-ffff revoke\n"
                            "1111-2222-3333 allow\n1111-2222-3333 revoke\n";
        Access a;
        check(parse_access(list, L"AAAA-BBBB-CCCC", a) && a == Access::Allowed, L"access: allowed");
        check(parse_access(list, L"DDDD-EEEE-FFFF", a) && a == Access::Revoked, L"access: revoked, any case");
        check(parse_access(list, L"1111-2222-3333", a) && a == Access::Revoked, L"access: a revoke wins over an allow");
        check(parse_access(list, L"9999-9999-9999", a) && a == Access::NotListed, L"access: not listed");
        check(!parse_access("404: Not Found", L"AAAA-BBBB-CCCC", a), L"access: not a list counts as offline");
        check(!parse_access("", L"AAAA-BBBB-CCCC", a), L"access: empty counts as offline");
        wstring id = copy_id();
        wprintf(L"  copy ID of this PC: %s\n", id.c_str());
        check(id.size() == 14 && id[4] == L'-' && id[9] == L'-', L"access: copy ID looks like XXXX-XXXX-XXXX", id);
        check(day_number(20270101) - day_number(20261225) == 7, L"access: day numbers");
    }

    wprintf(L"%d/%d passed\n", passed, passed + failed);
    fflush(stdout);
    return failed;
}
