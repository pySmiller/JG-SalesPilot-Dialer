// Enters wind (mph) and ground snow (lb/ft2) on ACT's Engineering page, then width, length and eave height
// (whole inches) on its Building page, clicks Calculate and prints the price. Only if ACT shows Invalid instead of a price
// (the frame fails for the loads) does it click Optimize and accept the cheapest option. Then it creates a Clearance Quote with that price and saves its pictures as one PNG.
// Values go straight to ACT's own controls. The ACT window is not moved or brought forward; a minimized one is restored
// behind the other windows, since ACT cannot be edited while minimized.
// Formerly Set-ActSize.ps1 and its C# class ActSize; the steps and their timings are unchanged.
#include "act.h"

#include <oleacc.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <mutex>
#include <regex>
#include <thread>

namespace
{
    typedef ComPtr<IAccessible> Acc;

    HWND top;
    std::mutex logLock;
    std::vector<wstring>* Log = new std::vector<wstring>();  // Never freed: the menu thread may outlive main.
    Stopwatch Elapsed;

    void Note(const wstring& text)
    {
        std::lock_guard<std::mutex> hold(logLock);
        Log->push_back(Format(L"%lld ms  ", Elapsed.Ms()) + text);
    }

    Error Fail(const wstring& message) { return Error(message); }

    // ---------------------------------------------------------------- windows

    wstring Text(HWND window)
    {
        wchar_t text[256] = {};
        DWORD_PTR read;
        SendMessageTimeoutW(window, WM_GETTEXT, 256, (LPARAM)text, SMTO_ABORTIFHUNG, 1000, &read);
        text[255] = 0;
        return text;
    }

    wstring ClassName(HWND window)
    {
        wchar_t name[128] = {};
        GetClassNameW(window, name, 128);
        return name;
    }

    bool Contains(const wstring& text, const wstring& part)
    {
        return Lower(text).find(Lower(part)) != wstring::npos;
    }

    BOOL CALLBACK Collect(HWND window, LPARAM list)
    {
        ((std::vector<HWND>*)list)->push_back(window);
        return TRUE;
    }

    std::vector<HWND> Children(HWND parent)
    {
        std::vector<HWND> list;
        EnumChildWindows(parent, Collect, (LPARAM)&list);
        return list;
    }

    std::vector<HWND> TopWindows()
    {
        std::vector<HWND> list;
        EnumWindows(Collect, (LPARAM)&list);
        return list;
    }

    DWORD ProcessOf(HWND window)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        return process;
    }

    void PostClick(HWND window, int screenX, int screenY)
    {
        POINT point = { screenX, screenY };
        ScreenToClient(window, &point);
        LPARAM position = (LPARAM)(((point.y & 0xFFFF) << 16) | (point.x & 0xFFFF));
        PostMessageW(window, WM_MOUSEMOVE, 0, position);
        PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, position);
        PostMessageW(window, WM_LBUTTONUP, 0, position);
    }

    void ClickMiddle(HWND window)
    {
        RECT rect;
        GetWindowRect(window, &rect);
        PostClick(window, (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2);
    }

    // ---------------------------------------------------------------- MSAA

    VARIANT Self()
    {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = CHILDID_SELF;
        return v;
    }

    wstring TakeBstr(BSTR b)
    {
        wstring text = b ? wstring(b, SysStringLen(b)) : L"";
        SysFreeString(b);
        return text;
    }

    wstring AccName(const Acc& a)
    {
        BSTR b = nullptr;
        Check(a->get_accName(Self(), &b));
        return TakeBstr(b);
    }

    wstring AccValue(const Acc& a)
    {
        BSTR b = nullptr;
        Check(a->get_accValue(Self(), &b));
        return TakeBstr(b);
    }

    wstring AccDefaultAction(const Acc& a)
    {
        BSTR b = nullptr;
        Check(a->get_accDefaultAction(Self(), &b));
        return TakeBstr(b);
    }

    long AccNumber(HRESULT hr, Var& value)
    {
        Check(hr);
        if (value.v.vt == VT_I4) return value.v.lVal;
        return value.AsInt();
    }

    long AccRole(const Acc& a)
    {
        Var value;
        return AccNumber(a->get_accRole(Self(), &value.v), value);
    }

    long AccState(const Acc& a)
    {
        Var value;
        return AccNumber(a->get_accState(Self(), &value.v), value);
    }

    void AccLocation(const Acc& a, long& left, long& topEdge, long& width, long& height)
    {
        Check(a->accLocation(&left, &topEdge, &width, &height, Self()));
    }

    Acc FromWindow(HWND window)
    {
        Acc root;
        if (AccessibleObjectFromWindow(window, (DWORD)OBJID_CLIENT, IID_IAccessible, (void**)root.GetAddressOf()) != S_OK) return Acc();
        return root;
    }

    std::vector<Acc> Parts(const Acc& parent)
    {
        long total = 0;
        Check(parent->get_accChildCount(&total));
        std::vector<Acc> list;
        if (total <= 0) return list;
        std::vector<VARIANT> found(total);
        for (VARIANT& v : found) VariantInit(&v);
        long count = 0;
        AccessibleChildren(parent.Get(), 0, total, found.data(), &count);
        for (long i = 0; i < count && i < total; i++)
        {
            if (found[i].vt == VT_DISPATCH && found[i].pdispVal)
            {
                Acc part;
                if (SUCCEEDED(found[i].pdispVal->QueryInterface(IID_PPV_ARGS(&part)))) list.push_back(part);
            }
        }
        for (VARIANT& v : found) VariantClear(&v);
        return list;
    }

    // Values in the order they were found, as C#'s Dictionary kept them.
    struct Values
    {
        std::vector<std::pair<wstring, wstring>> items;
        bool Has(const wstring& key) const
        {
            for (auto& item : items) if (item.first == key) return true;
            return false;
        }
        wstring& operator[](const wstring& key)
        {
            for (auto& item : items) if (item.first == key) return item.second;
            items.emplace_back(key, L"");
            return items.back().second;
        }
        size_t Count() const { return items.size(); }
    };

    typedef std::pair<wstring, wstring> Pair;

    wstring LabelOf(const wstring& key) { return key.substr(key.find(L'/') + 1); }

    // ---------------------------------------------------------------- answering ACT's messages

    // Windows the steps handle themselves, or that show progress.
    const wchar_t* OwnWindows[] = { L"Calculating Job", L"Optimizing Building", L"Select Frame Configuration",
        L"Select ACT Dimensions Contract Template", L"Save New ACT Dimensions Contract", L"Confirm Save As" };
    const wchar_t* GoAhead[] = { L"Yes", L"OK", L"Continue", L"Ignore", L"Close" };
    std::map<HWND, int> answers;
    Stopwatch sinceAnswer;
    wstring Unanswered;

    const std::wregex& Risky()
    {
        static const std::wregex pattern(L"\\b(delete|discard|submit|place (the |an |your )?order|payment|purchase)\\b", std::regex::icase);
        return pattern;
    }

    // If ACT has a message up, press whatever makes it go on. Returns true if a button was pressed.
    bool Answer()
    {
        if (!IsWindow(top) || IsWindowEnabled(top)) return false;
        DWORD owner = ProcessOf(top);
        for (HWND window : TopWindows())
        {
            if (ProcessOf(window) != owner || window == top || !IsWindowVisible(window) || !IsWindowEnabled(window)) continue;
            wstring title = Text(window);
            if (std::find_if(std::begin(OwnWindows), std::end(OwnWindows), [&](const wchar_t* t) { return title == t; }) != std::end(OwnWindows)) continue;
            std::map<wstring, HWND> buttons;
            std::vector<wstring> words;
            for (HWND part : Children(window))
            {
                if (!IsWindowVisible(part)) continue;
                wstring text = Trim(Squeeze(Text(part)), L" ");
                if (Contains(ClassName(part), L"button"))
                {
                    if (IsWindowEnabled(part)) buttons[Replace(text, L"&", L"")] = part;
                }
                else if (!text.empty()) words.push_back(text);
            }
            wstring joined;
            for (size_t i = 0; i < words.size(); i++) joined += (i ? L" / " : L"") + words[i];
            wstring message = Trim(title + L": " + joined);
            // An invalid field entry offers OK to try again or Cancel to go back; only Cancel goes on.
            std::vector<wstring> wanted;
            if (title == L"Properties Window") wanted = { L"Cancel" };
            else wanted.assign(std::begin(GoAhead), std::end(GoAhead));
            bool next = true;
            for (const wstring& name : wanted)
            {
                if (!buttons.count(name)) continue;
                // Never agree to these without Jeff.
                if (std::regex_search(message, Risky()))
                {
                    Unanswered = L" ACT's message needs you: " + (message.size() > 200 ? message.substr(0, 200) : message);
                    break;
                }
                int tries = answers.count(window) ? answers[window] : 0;
                if (tries >= 4 || answers.size() > 25) break;
                if (tries > 0 && sinceAnswer.Ms() < 1000) return false;  // Give the last press time to work.
                answers[window] = tries + 1;
                sinceAnswer.Restart();
                if (tries == 0) Note(L"Pressed " + name + L" on: " + message);
                if (tries % 2 == 0) PostMessageW(buttons[name], BM_CLICK, 0, 0);
                else ClickMiddle(buttons[name]);
                return true;
            }
            (void)next;
        }
        return false;
    }

    void CheckReady()
    {
        if (!IsWindow(top)) throw Fail(L"The ACT window closed.");
        if (IsWindowEnabled(top)) return;
        Stopwatch clock;
        while (!IsWindowEnabled(top) && clock.Ms() < 6000) { Answer(); Sleep(50); }
        if (!IsWindowEnabled(top)) throw Fail(L"ACT has a message or dialog open that could not be answered." + Unanswered);
    }

    bool WaitFor(const std::function<bool()>& done, int milliseconds)
    {
        Stopwatch clock;
        for (;;)
        {
            if (done()) return true;
            if (clock.Ms() >= milliseconds) return false;
            CheckReady();
            Sleep(15);
        }
    }

    bool WaitUntil(const std::function<bool()>& done, int milliseconds)
    {
        Stopwatch clock;
        while (!done())
        {
            if (clock.Ms() >= milliseconds) return false;
            Answer();
            Sleep(30);
        }
        return true;
    }

    // ---------------------------------------------------------------- ACT's property grids

    HWND FindGrid(const wstring& title, HWND& page)
    {
        for (HWND window : Children(top))
        {
            if (Text(window) != title) continue;
            for (HWND child : Children(window))
                if (Text(child) == L"PropertyGridView") { page = window; return child; }
        }
        throw Fail(L"ACT's " + title + L" tab was not found.");
    }

    // ACT only accepts edits on the page showing in its left panel. The tab names are painted on
    // the panel, so click along the strip from the right, until the wanted page shows.
    void OpenPage(HWND page)
    {
        if (IsWindowVisible(page)) return;
        HWND dock = GetParent(page);
        HWND shown = nullptr;
        for (HWND window : Children(dock))
            if (GetParent(window) == dock && IsWindowVisible(window))
            {
                wstring name = Text(window);
                if (name == L"Customer" || name == L"Engineering" || name == L"Sheeting" || name == L"Building") shown = window;
            }
        if (!shown) throw Fail(L"ACT's Customer, Engineering, Sheeting and Building panel is not showing.");
        RECT rect;
        GetWindowRect(shown, &rect);
        wstring title = Text(page);
        double place = title == L"Building" ? 0.89 : title == L"Engineering" ? 0.40 : title == L"Customer" ? 0.13 : 0.0;
        if (place > 0)
        {
            CheckReady();
            PostClick(dock, rect.left + (int)((rect.right - rect.left) * place), rect.bottom + 12);
            if (WaitFor([&] { return IsWindowVisible(page) != FALSE; }, 600)) return;
        }
        for (int x = rect.right - 10; x > rect.left + 4; x -= 14)
        {
            CheckReady();
            PostClick(dock, x, rect.bottom + 12);
            if (WaitFor([&] { return IsWindowVisible(page) != FALSE; }, 200)) return;
        }
        throw Fail(L"Could not switch ACT's left panel to " + Text(page) + L".");
    }

    std::vector<Acc> Rows(HWND grid)
    {
        Acc root = FromWindow(grid);
        if (!root) throw Fail(L"Could not read ACT's fields.");
        return Parts(root);
    }

    wstring Name(const Acc& row) { return Trim(AccName(row)); }

    // Role 58 is a group heading. Match the label inside its group, since labels repeat.
    Acc FindRow(HWND grid, const wstring& group, const wstring& label)
    {
        // ACT rebuilds a page's rows after a size change (Carport's Engineering page lost Ground Snow Load for a moment,
        // 2026-12-01), so a missing row is looked for again for up to 3 seconds before it counts as not there.
        Stopwatch clock;
        for (int attempt = 0; attempt < 4 || clock.Ms() < 3000; attempt++)
        {
            if (attempt >= 4) Sleep(150);
            Acc heading;
            for (const Acc& row : Rows(grid))
            {
                bool isHeading = AccRole(row) == 58;
                if (!heading)
                {
                    if (isHeading && Name(row) == group) heading = row;
                }
                else if (isHeading) break;
                else if (Name(row) == label) return row;
            }
            if (heading && AccDefaultAction(heading) == L"Expand")
            {
                heading->accDoDefaultAction(Self());
                Sleep(50);  // Only for a collapsed group.
            }
            else if (clock.Ms() >= 3000) break;
            else attempt = std::max(attempt, 4);  // Not collapsed: only waiting for ACT now.
        }
        throw Fail(label + L" was not found in ACT.");
    }

    // ACT marks loads it could not look up from the jobsite with a star, such as 110 *.
    bool Same(const wstring& shown, const wstring& wanted) { return shown == wanted || TrimEnd(shown, L" *") == wanted; }

    wstring Feet(int inches) { return Format(L"%d' - %d\"", inches / 12, inches % 12); }

    HWND FindEditor(HWND grid)
    {
        for (HWND window : Children(grid))
            if (Contains(ClassName(window), L".EDIT.") && IsWindowVisible(window)) return window;
        return nullptr;
    }

    wstring Value(HWND grid, const wstring& group, const wstring& label) { return AccValue(FindRow(grid, group, label)); }

    // Whether the row is inside the panel's visible area. ACT gives a row scrolled out of view no text box, and a
    // click aimed at it lands on another row or on nothing.
    bool RowShowing(HWND grid, const Acc& row)
    {
        long left, topEdge, width, height;
        try { AccLocation(row, left, topEdge, width, height); }
        catch (const Error&) { return false; }
        RECT area;
        GetClientRect(grid, &area);
        MapWindowPoints(grid, nullptr, (POINT*)&area, 2);
        return height > 0 && width > 0 && topEdge >= area.top && topEdge + height <= area.bottom;
    }

    // Scrolls ACT's panel until the row shows, with the panel's own scroll bar, as a person would: to the top, then a
    // line at a time. Messages only, so ACT does not come forward. Returns the row, found again in case ACT rebuilt it.
    Acc ShowRow(HWND grid, const wstring& group, const wstring& label, Acc row)
    {
        if (RowShowing(grid, row)) return row;
        HWND bar = nullptr;
        for (HWND window : Children(grid))
            if (GetParent(window) == grid && Contains(ClassName(window), L".SCROLLBAR.")) bar = window;
        if (!bar) return row;
        DWORD_PTR result;
        auto scroll = [&](WPARAM code) {
            SendMessageTimeoutW(grid, WM_VSCROLL, code, (LPARAM)bar, SMTO_ABORTIFHUNG, 2000, &result);
            Sleep(20);
            try { row = FindRow(grid, group, label); }
            catch (const Error&) {}
        };
        scroll(SB_TOP);
        for (int line = 0; line < 300 && !RowShowing(grid, row); line++) scroll(SB_LINEDOWN);
        if (RowShowing(grid, row)) Note(L"Scrolled ACT's panel to " + label);
        return row;
    }

    // Edits through the row's own text box. Setting the row's accessible value changes the number
    // without ACT reacting to it, so dependent values and the price go stale.
    void SetRow(HWND grid, const wstring& group, const wstring& label, const wstring& wanted, int milliseconds, bool recommit)
    {
        CheckReady();
        Acc row = FindRow(grid, group, label);
        wstring before = AccValue(row);
        if (before == wanted && !recommit) return;
        if ((AccState(row) & 0x41) != 0) throw Fail(L"ACT does not allow " + label + L" to be changed here.");
        HWND editor = nullptr;
        wstring seen;
        // The text box moves to the selected row, so wait until it is in this row and shows this row's value.
        auto opened = [&] {
            editor = FindEditor(grid);
            if (!editor) { seen = RowShowing(grid, row) ? L"no text box" : L"no text box, the row is scrolled out of view"; return false; }
            long left, topEdge, width, height;
            wstring value;
            try
            {
                AccLocation(row, left, topEdge, width, height);
                value = AccValue(row);
            }
            catch (const Error&) { seen = L"row was rebuilt"; return false; }
            RECT box;
            GetWindowRect(editor, &box);
            long middle = (box.top + box.bottom) / 2;
            wstring text = Text(editor);
            seen = L"text box shows \"" + text + L"\", row shows \"" + value + L"\"" +
                   Format(L", box middle %ld, row %ld to %ld", middle, topEdge, topEdge + height);
            return height > 0 && middle >= topEdge && middle <= topEdge + height && (text == value || text == before);
        };
        // ACT sometimes rebuilds its rows after an earlier field changes, or keeps the text box where it was after a failed
        // price. Each try uses a fresh row and a stronger way to open it, so one slow refresh never stops the entry.
        bool open = false;
        for (int attempt = 0; attempt < 5 && !open; attempt++)
        {
            if (attempt > 0)
            {
                Note(L"Opening " + label + Format(L" again (try %d): ", attempt + 1) + seen);
                CheckReady();
                try { row = FindRow(grid, group, label); }
                catch (const Error&) { Sleep(300); continue; }
            }
            row = ShowRow(grid, group, label, row);
            if (attempt == 2 || attempt == 4)
            {
                // Click the row's value, as a person would. Posted, so ACT does not come forward.
                long left, topEdge, width, height;
                try { AccLocation(row, left, topEdge, width, height); }
                catch (const Error&) { continue; }
                if (height > 0) PostClick(grid, left + width * 3 / 4, topEdge + height / 2);
            }
            else if (attempt == 3)
                row->accSelect(SELFLAG_TAKEFOCUS | SELFLAG_TAKESELECTION, Self());  // The focus inside ACT only.
            else
                row->accSelect(SELFLAG_TAKESELECTION, Self());  // Select the row without asking for the focus.
            open = WaitFor(opened, attempt == 0 ? 2000 : 1500);
        }
        if (!open) throw Fail(L"ACT did not open " + label + L" for editing in the background (" + seen + L").");
        if ((GetWindowLongW(editor, GWL_STYLE) & ES_READONLY) != 0) throw Fail(label + L" is read-only in ACT.");
        DWORD_PTR result;
        if (SendMessageTimeoutW(editor, WM_SETTEXT, 0, (LPARAM)wanted.c_str(), SMTO_ABORTIFHUNG, 2000, &result) == 0)
            throw Fail(L"ACT did not accept text for " + label + L".");
        PostMessageW(editor, WM_KEYDOWN, VK_RETURN, 0x001C0001);
        PostMessageW(editor, WM_KEYUP, VK_RETURN, (LPARAM)0xC01C0001);
        wstring after = before;
        if (!WaitFor([&] {
                try { after = AccValue(row); }
                catch (const Error&) { after = Value(grid, group, label); }  // ACT rebuilt its rows.
                return Same(after, wanted);
            }, milliseconds)) throw Fail(label + L" shows " + after + L" in ACT instead of " + wanted + L".");
        CheckReady();
    }

    const wchar_t* GroupNames[] = { L"Endwalls", L"Sidewall", L"Roof", L"Jobsite Requirements", L"Customer Address", L"Jobsite Address", L"Distributor Address" };
    bool IsGroupName(const wstring& name)
    {
        for (const wchar_t* g : GroupNames) if (name == g) return true;
        return false;
    }

    // Reads the wanted rows in one pass, since each pass over the grid is slow.
    Values Read(HWND grid, const std::vector<wstring>& wanted)
    {
        Values values;
        wstring group;
        for (const Acc& row : Rows(grid))
        {
            wstring name = Name(row);
            wstring key = group + L"/" + name;
            if (std::find(wanted.begin(), wanted.end(), key) != wanted.end())
            {
                if (!values.Has(key)) values[key] = AccValue(row);
            }
            else if (IsGroupName(name) || AccRole(row) == 58) group = name;
            if (values.Count() == wanted.size()) break;
        }
        for (const wstring& key : wanted)
            if (!values.Has(key))
            {
                size_t slash = key.find(L'/');
                values[key] = Value(grid, key.substr(0, slash), key.substr(slash + 1));  // Opens a collapsed group.
            }
        return values;
    }

    const wstring WidthKey = L"Endwalls/Width", LengthKey = L"Sidewall/Length", HeightKey = L"Roof/Eave Height";
    const wstring PitchKey = L"Roof/Roof Pitch", ApexKey = L"Roof/Height To Apex";
    const wstring WindKey = L"Jobsite Requirements/Wind Speed (Ultimate)", SnowKey = L"Jobsite Requirements/Ground Snow Load";

    HWND engineeringPage, engineering, buildingPage, grid;
    Values before;
    int wantedSizes[3];
    wstring wantedWind, wantedSnow, pitchNote;

    Values ReadSizes() { return Read(grid, { WidthKey, LengthKey, HeightKey, PitchKey, ApexKey }); }

    wstring Show(const Values& values)
    {
        wstring text;
        for (size_t i = 0; i < values.items.size(); i++)
            text += (i ? L" | " : L"") + LabelOf(values.items[i].first) + L"=" + values.items[i].second;
        return text;
    }

    // Finds the rows in one pass. A row in a collapsed group is left out.
    std::map<wstring, Acc> FindRows(HWND where, const std::vector<wstring>& keys)
    {
        std::map<wstring, Acc> rows;
        wstring group;
        for (const Acc& row : Rows(where))
        {
            wstring name = Name(row), key = group + L"/" + name;
            if (std::find(keys.begin(), keys.end(), key) != keys.end()) { if (!rows.count(key)) rows[key] = row; }
            else if (IsGroupName(name) || AccRole(row) == 58) group = name;
            if (rows.size() == keys.size()) break;
        }
        return rows;
    }

    // Writes one page's fields straight to ACT's rows. The page does not need to be showing. On the Building page
    // this gave the same rows and apex as typing. The caller reads every field back and types any that did not take.
    void Batch(HWND where, const std::vector<Pair>& wanted)
    {
        int entered = 0;
        wstring trouble;
        CheckReady();
        Stopwatch clock;
        try
        {
            std::vector<wstring> keys;
            for (const Pair& pair : wanted) keys.push_back(pair.first);
            auto rows = FindRows(where, keys);
            for (const Pair& pair : wanted)
            {
                wstring label = LabelOf(pair.first);
                if (!IsWindowEnabled(top)) { trouble = L"ACT is busy or has a message open"; break; }
                if (!rows.count(pair.first)) { trouble = label + L" not found"; continue; }
                Acc row = rows[pair.first];
                if ((AccState(row) & 0x41) != 0) { trouble = label + L" cannot be changed"; continue; }
                BSTR value = SysAllocString(pair.second.c_str());
                HRESULT hr = row->put_accValue(Self(), value);
                SysFreeString(value);
                Check(hr);
                entered++;
            }
        }
        catch (const Error& error) { trouble = error.kind; }
        CheckReady();  // Answers a message. Stops if one cannot be answered.
        Note(Format(L"Batch: wrote %d of %d fields in %lld ms", entered, (int)wanted.size(), clock.Ms()) + (trouble.empty() ? L"" : L", problem: " + trouble));
    }

    void Set(HWND where, const wstring& key, const wstring& wanted, int milliseconds = 8000, bool recommit = false)
    {
        size_t slash = key.find(L'/');
        SetRow(where, key.substr(0, slash), key.substr(slash + 1), wanted, milliseconds, recommit);
        Note(L"Set " + key.substr(slash + 1));
    }

    // Batches the fields that differ, reads them back once, then enters any that did not take one at a time.
    void SetAll(HWND page, HWND where, Values& shown, const std::vector<Pair>& wanted)
    {
        std::vector<Pair> changes;
        for (const Pair& pair : wanted) if (shown[pair.first] != pair.second) changes.push_back(pair);
        if (changes.empty()) return;
        Batch(where, changes);
        std::vector<wstring> keys;
        for (const Pair& pair : changes) keys.push_back(pair.first);
        Values after = Read(where, keys);
        auto pending = [&] {
            for (const Pair& pair : changes) if (after[pair.first] != pair.second) return true;
            return false;
        };
        // ACT may still be catching up.
        Stopwatch clock;
        while (pending() && clock.Ms() < 500)
        {
            Sleep(50);
            after = Read(where, keys);
        }
        for (const Pair& pair : changes)
            if (after[pair.first] != pair.second) { OpenPage(page); Set(where, pair.first, pair.second); }  // Typing needs the page showing.
    }

    // Peak height of a roof with equal slopes, or 0 if the pitch is not like 3:12.
    double ApexInches(int width, int height, const wstring& pitch)
    {
        static const std::wregex pattern(L"^([0-9.]+):12$");
        std::wsmatch match;
        if (!std::regex_match(pitch, match, pattern)) return 0;
        double rise;
        if (!ParseDouble(match[1].str(), rise)) return 0;
        return height + width / 2.0 * rise / 12;
    }

    // Reads 17' - 7 1/2" to the nearest whole inch below.
    double ReadInches(const wstring& text)
    {
        static const std::wregex pattern(L"^([0-9]+)' - ([0-9]+)");
        std::wsmatch match;
        if (!std::regex_search(text, match, pattern)) return -1;
        return _wtoi(match[1].str().c_str()) * 12.0 + _wtoi(match[2].str().c_str());
    }

    const wchar_t* CustomerRows[] = { L"First Name", L"Last Name", L"Address", L"City", L"State", L"Zip Code" };
    wstring CustomerNote, OptimizeNote;

    wstring Zip5(const wstring& zip)
    {
        wstring z = Trim(zip);
        return z.size() > 5 ? z.substr(0, 5) : z;
    }

    // Enters the details that are known, in CustomerRows order. An empty string means not known. A row that is not
    // known is left alone for the same customer and address, and emptied otherwise so two customers are never mixed.
    void SetCustomer(const std::vector<wstring>& wanted)
    {
        HWND page;
        HWND customers = FindGrid(L"Customer", page);
        std::vector<wstring> keys;
        for (const wchar_t* name : CustomerRows) keys.push_back(wstring(L"Customer Address/") + name);
        Values shown = Read(customers, keys);
        bool sameName = (wanted[0] + wanted[1]).empty() || (SameText(shown[keys[0]], wanted[0]) && SameText(shown[keys[1]], wanted[1]));
        bool sameZip = !wanted[5].empty() ? Zip5(shown[keys[5]]) == Zip5(wanted[5]) : wanted[3].empty() || SameText(shown[keys[3]], wanted[3]);
        std::vector<wstring> problems;
        std::vector<Pair> changes;
        for (size_t i = 0; i < keys.size(); i++)
        {
            bool clear = wanted[i].empty() && (i < 2 ? !sameName : !sameName || !sameZip);
            if (wanted[i].empty() && !clear) continue;
            if (SameText(shown[keys[i]], wanted[i])) continue;
            changes.emplace_back(keys[i], wanted[i]);
        }
        if (changes.empty()) return;
        Batch(customers, changes);
        Values after = Read(customers, keys);
        for (size_t i = 0; i < keys.size(); i++)
        {
            const wstring& key = keys[i];
            if (std::none_of(changes.begin(), changes.end(), [&](const Pair& p) { return p.first == key; })) continue;
            if (SameText(after[key], wanted[i])) continue;
            try { OpenPage(page); Set(customers, keys[i], wanted[i], 3000); }
            catch (const Error& error)
            {
                CheckReady();  // Stop if ACT is showing a message. Otherwise carry on without this row.
                problems.push_back(CustomerRows[i]);
                Note(wstring(CustomerRows[i]) + Format(L" not entered: %d character message", (int)error.message.size()));
            }
        }
        if (!problems.empty())
        {
            wstring list;
            for (size_t i = 0; i < problems.size(); i++) list += (i ? L", " : L"") + problems[i];
            CustomerNote = L"Customer fields to check in ACT: " + list + L".";
        }
    }

    void SetLoads(int wind, int snow)
    {
        wantedWind = std::to_wstring(wind);
        wantedSnow = std::to_wstring(snow);
        Values shown = Read(engineering, { WindKey, SnowKey });
        Note(L"Loads before: " + Show(shown));
        if (shown[WindKey] == wantedWind && shown[SnowKey] == wantedSnow) return;
        SetAll(engineeringPage, engineering, shown, { { WindKey, wantedWind }, { SnowKey, wantedSnow } });
    }

    // Snow only (Canada: no ASCE): ACT keeps its own wind speed.
    void SetSnow(int snow)
    {
        Values shown = Read(engineering, { WindKey, SnowKey });
        Note(L"Loads before: " + Show(shown));
        wantedWind = shown[WindKey];
        wantedSnow = std::to_wstring(snow);
        if (shown[SnowKey] == wantedSnow) return;
        SetAll(engineeringPage, engineering, shown, { { SnowKey, wantedSnow } });
    }

    void SetSizes()
    {
        before = ReadSizes();
        Note(L"Before: " + Show(before));
        const wstring width = Feet(wantedSizes[0]), length = Feet(wantedSizes[1]), height = Feet(wantedSizes[2]);
        SetAll(buildingPage, grid, before, { { WidthKey, width }, { LengthKey, length } });
        // ACT updates Height To Apex when its Eave Height editor commits. Write the eave last.
        OpenPage(buildingPage);
        Set(grid, HeightKey, height, 8000, true);
        double apex = ApexInches(wantedSizes[0], wantedSizes[2], before[PitchKey]);
        auto apex_ready = [&] { return apex <= 0 || std::fabs(ReadInches(Value(grid, L"Roof", L"Height To Apex")) - apex) <= 1; };
        bool retried = false;
        if (!WaitFor(apex_ready, 2000) && before[HeightKey] == height &&
            Value(grid, L"Roof", L"Height To Apex") == before[ApexKey])
        {
            // ACT can ignore a commit of the same number. Make a real edit, then restore the requested height.
            Note(L"Eave Height was unchanged and the apex is stale. Recalculating through the eave editor.");
            try { Set(grid, HeightKey, Feet(wantedSizes[2] + (wantedSizes[2] == 99999 ? -1 : 1))); }
            catch (const Error&)
            {
                Set(grid, HeightKey, height);
                throw;
            }
            Set(grid, HeightKey, height);
            retried = true;
        }
        wstring moved = Value(grid, L"Roof", L"Roof Pitch");
        if (moved != before[PitchKey])
        {
            OpenPage(buildingPage);
            Set(grid, PitchKey, before[PitchKey]);
            pitchNote = L"Roof Pitch moved to " + moved + L" and was put back to " + before[PitchKey] + L".";
        }
        if (retried && !WaitFor(apex_ready, 2000))
            throw Fail(L"ACT did not recalculate Height To Apex after re-entering Eave Height. Check the roof before pricing.");
    }

    // Wind and snow that were not known at the start arrive from the menu when its search ends.
    void WaitForLoads()
    {
        Note(L"Waiting for wind and snow");
        wstring line;
        if (!ReadLine(line)) line = L"FAIL The menu closed.";
        static const std::wregex pattern(L"^LOADS ([0-9]{1,3}) ([0-9]{1,3})$");
        std::wsmatch match;
        if (!std::regex_match(line, match, pattern))
            throw Fail(L"Sizes were entered, but not wind or snow, and Calculate was not clicked. " +
                       (StartsWith(line, L"FAIL ") ? line.substr(5) : L""));
        int wind = _wtoi(match[1].str().c_str());
        if (wind < 115) throw Fail(L"Wind speed was below 115, so it was not entered.");
        SetLoads(wind, _wtoi(match[2].str().c_str()));
    }

    // Everything must still be as entered, and ACT must have reacted to it.
    bool CheckEnteredSizes = true;  // False for act.exe calculate, which entered no sizes of its own.

    void CheckSizes(const wstring& when)
    {
        if (!CheckEnteredSizes) return;
        Values sizes = ReadSizes();
        Values loads;
        bool snowShown = true;
        try { loads = Read(engineering, { WindKey, SnowKey }); }
        catch (const Error&)
        {
            // Carport jobs can lose the Ground Snow Load row after sizes change. It was entered before; carry on.
            snowShown = false;
            loads = Read(engineering, { WindKey });
        }
        Note(when + L": " + Show(sizes) + L" | " + Show(loads) + (snowShown ? L"" : L" | Ground Snow Load not shown, not checked"));
        std::vector<Pair> wanted = { { WidthKey, Feet(wantedSizes[0]) }, { LengthKey, Feet(wantedSizes[1]) },
                                     { HeightKey, Feet(wantedSizes[2]) }, { PitchKey, before[PitchKey] } };
        for (const Pair& pair : wanted)
            if (sizes[pair.first] != pair.second)
                throw Fail(L"ACT changed " + LabelOf(pair.first) + L" to " + sizes[pair.first] + L". " + when + L".");
        if (!Same(loads[WindKey], wantedWind)) throw Fail(L"ACT changed wind speed to " + loads[WindKey] + L". " + when + L".");
        if (snowShown && !Same(loads[SnowKey], wantedSnow)) throw Fail(L"ACT changed ground snow load to " + loads[SnowKey] + L". " + when + L".");
        // ACT recalculates the apex after a real edit. If it did not move and is now wrong, ACT missed the change.
        double wantedApex = ApexInches(wantedSizes[0], wantedSizes[2], sizes[PitchKey]);
        if (wantedApex > 0 && sizes[ApexKey] == before[ApexKey] && std::fabs(ReadInches(sizes[ApexKey]) - wantedApex) > 1)
            throw Fail(L"ACT did not react to the new sizes: Height To Apex still shows " + sizes[ApexKey] +
                       L". Reopen the job without saving, then try again.");
    }

    // Returns a note for the menu, or an empty string.
    wstring Enter(long long window, int width, int length, int height, int wind, int snow, const std::vector<wstring>* customer)
    {
        top = (HWND)(INT_PTR)window;
        if (!IsWindow(top)) throw Fail(L"The ACT window is not open.");
        SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(top));
        // A minimized ACT lays out no rows, so it never opens a text box (Eave Height failed with "no text box", tested
        // 2026-11-30). Restore it behind the other windows, without the focus, and leave it there.
        if (IsIconic(top))
        {
            ShowWindowAsync(top, SW_SHOWNOACTIVATE);
            Stopwatch clock;
            while (IsIconic(top) && clock.Ms() < 3000) Sleep(30);
            if (IsIconic(top)) throw Fail(L"ACT is minimized and did not restore. Restore the ACT window, then try again.");
            SetWindowPos(top, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
            Sleep(300);  // ACT lays out its panels.
            Note(L"ACT was minimized. Restored it behind the other windows.");
        }
        engineering = FindGrid(L"Engineering", engineeringPage);
        grid = FindGrid(L"Building", buildingPage);  // Make sure both exist before changing anything.
        wantedSizes[0] = width;
        wantedSizes[1] = length;
        wantedSizes[2] = height;
        if (customer) SetCustomer(*customer);  // First, since ACT may look up loads for a new address.
        bool snowOnly = wind < 0 && snow >= 0;
        bool known = snowOnly || (wind >= 115 && snow >= 0);
        if (snowOnly) SetSnow(snow);
        else if (known) SetLoads(wind, snow);
        SetSizes();
        if (!known) WaitForLoads();
        return pitchNote;
    }

    // ---------------------------------------------------------------- Calculate

    HWND FindPage(const wstring& title)
    {
        for (HWND window : Children(top))
            if (IsWindowVisible(window) && Text(window) == title) return window;
        return nullptr;
    }

    HWND FindDialog(const wstring& title)
    {
        DWORD owner = ProcessOf(top);
        for (HWND window : TopWindows())
            if (ProcessOf(window) == owner && IsWindowVisible(window) && Text(window) == title) return window;
        return nullptr;
    }

    bool Calculating() { return FindDialog(L"Calculating Job") != nullptr; }

    // The price is the one other visible label beside Selling Price on the Building Model page.
    wstring ShownPrice(HWND page)
    {
        for (HWND window : Children(page))
        {
            if (!IsWindowVisible(window) || GetParent(window) != page) continue;
            if (!Contains(ClassName(window), L".STATIC.")) continue;
            wstring text = Trim(Text(window));
            if (!text.empty() && text != L"*" && text != L"Selling Price") return text;
        }
        return L"";
    }

    // ACT runs at high priority from Calculate until Optimize ends, or for one minute at most.
    std::mutex* boostLock = new std::mutex();
    HANDLE boosted = nullptr, boostTimer = nullptr;
    DWORD originalPriority = 0;
    bool boostDone = false;

    const wchar_t* PriorityName(DWORD priority)
    {
        switch (priority)
        {
        case IDLE_PRIORITY_CLASS: return L"Idle";
        case BELOW_NORMAL_PRIORITY_CLASS: return L"BelowNormal";
        case NORMAL_PRIORITY_CLASS: return L"Normal";
        case ABOVE_NORMAL_PRIORITY_CLASS: return L"AboveNormal";
        case HIGH_PRIORITY_CLASS: return L"High";
        case REALTIME_PRIORITY_CLASS: return L"RealTime";
        default: return L"Unknown";
        }
    }

    void Unboost(const wstring& why);

    VOID CALLBACK BoostEnded(PVOID, BOOLEAN) { Unboost(L"one minute passed"); }

    void Boost(DWORD processId, int milliseconds)
    {
        std::lock_guard<std::mutex> hold(*boostLock);
        if (boostDone || boosted) return;
        boostDone = true;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SET_INFORMATION | SYNCHRONIZE, FALSE, processId);
        if (!process) { Note(L"ACT priority not raised: " + SystemMessage(GetLastError())); return; }  // Only a speedup.
        originalPriority = GetPriorityClass(process);
        if (!originalPriority) { Note(L"ACT priority not raised: " + SystemMessage(GetLastError())); CloseHandle(process); return; }
        if (originalPriority == HIGH_PRIORITY_CLASS || originalPriority == REALTIME_PRIORITY_CLASS) { CloseHandle(process); return; }
        if (!SetPriorityClass(process, HIGH_PRIORITY_CLASS)) { Note(L"ACT priority not raised: " + SystemMessage(GetLastError())); CloseHandle(process); return; }
        boosted = process;
        CreateTimerQueueTimer(&boostTimer, nullptr, BoostEnded, nullptr, (DWORD)milliseconds, 0, WT_EXECUTEONLYONCE);
        Note(wstring(L"ACT priority raised from ") + PriorityName(originalPriority) + L" to High");
    }

    void Unboost(const wstring& why)
    {
        std::lock_guard<std::mutex> hold(*boostLock);
        if (!boosted) return;
        bool exited = WaitForSingleObject(boosted, 0) == WAIT_OBJECT_0;
        if (!exited && GetPriorityClass(boosted) == HIGH_PRIORITY_CLASS && !SetPriorityClass(boosted, originalPriority))
            Note(L"ACT priority not put back: " + SystemMessage(GetLastError()));
        else
            Note(wstring(L"ACT priority put back to ") + PriorityName(originalPriority) + L" (" + why + L")");
        CloseHandle(boosted);
        boosted = nullptr;
        if (boostTimer) DeleteTimerQueueTimer(nullptr, boostTimer, nullptr);
        boostTimer = nullptr;
    }

    bool WaitForStart(int milliseconds)
    {
        Stopwatch clock;
        while (!Calculating() && IsWindowEnabled(top))
        {
            if (clock.Ms() > milliseconds) return false;
            Sleep(20);
        }
        return true;
    }

    const std::wregex& PricePattern()
    {
        static const std::wregex pattern(L"^\\$[0-9,]+\\.[0-9]{2}$");
        return pattern;
    }

    bool IsPrice(const wstring& text) { return std::regex_match(text, PricePattern()); }

    // In cents, since prices are compared exactly.
    long long Amount(const wstring& text)
    {
        wstring digits = Replace(Replace(text, L"$", L""), L",", L"");
        size_t dot = digits.find(L'.');
        long long dollars = _wtoi64(digits.substr(0, dot).c_str());
        long long cents = dot == wstring::npos ? 0 : _wtoi64(digits.substr(dot + 1, 2).c_str());
        return dollars * 100 + cents;
    }

    wstring ShowAmount(long long cents) { return Format(L"%lld.%02lld", cents / 100, cents % 100); }

    // Clicks Calculate, waits for ACT to finish, and returns the selling price. With invalidOk, a word such as Invalid
    // (ACT's frame is too weak for the loads) is returned instead of stopping, so the caller can optimize.
    wstring Calculate(bool invalidOk = false)
    {
        CheckReady();
        CheckSizes(L"Before Calculate");
        HWND page = FindPage(L"Building Model");
        if (!page) throw Fail(L"Sizes entered, but ACT's Building Model page is not showing, so Calculate was not clicked.");
        HWND button = nullptr;
        for (HWND window : Children(page))
            if (IsWindowVisible(window) && IsWindowEnabled(window) && Text(window) == L"Calculate") button = window;
        if (!button) throw Fail(L"Sizes entered, but ACT's Calculate button is not available.");
        Stopwatch clicked;
        // ACT answers a mouse click within a tenth of a second and has ignored the button command so far.
        ClickMiddle(button);
        Boost(ProcessOf(top), 60000);
        wstring started = L"mouse click";
        if (!WaitForStart(3000))
        {
            PostMessageW(button, BM_CLICK, 0, 0);
            started = L"button command";
            if (!WaitForStart(5000))
            {
                Note(L"Calculate: neither the mouse click nor the button command started it");
                throw Fail(L"Sizes entered, but ACT did not start calculating. Click Calculate in ACT.");
            }
        }
        Note(L"Calculate started by " + started);
        Stopwatch clock;
        // ACT is done when the dialog is gone and its main window is usable again.
        while (Calculating() || !IsWindowEnabled(top))
        {
            if (clock.Ms() > 120000) throw Fail(L"Sizes entered, but ACT is still calculating or has a message open." + Unanswered);
            Answer();
            Sleep(30);
        }
        Note(L"Calculation finished");
        // Give ACT time to refresh the price: at least 1.5 seconds after the click, and a moment after it finishes.
        Sleep((DWORD)std::max<long long>(700, 1500 - clicked.Ms()));
        CheckReady();  // Answers a message that came up after calculating.
        WaitUntil([] { return !Calculating() && IsWindowEnabled(top); }, 120000);  // In case the answer made ACT calculate again.
        wstring price = ShownPrice(page);
        Note(L"After Calculate: " + price);
        if (!IsPrice(price) && !(invalidOk && !price.empty())) throw Fail(L"Calculated, but ACT shows " + (price.empty() ? wstring(L"no price.") : L"\"" + price + L"\" for the price."));
        CheckSizes(L"After Calculate");  // Never return a price for sizes or loads that did not hold.
        return price;
    }

    // ---------------------------------------------------------------- Optimize

    HWND FindButton(HWND parent, const wstring& text)
    {
        for (HWND window : Children(parent))
            if (IsWindowVisible(window) && IsWindowEnabled(window) && Text(window) == text) return window;
        return nullptr;
    }

    // Push buttons answer the button command even when covered. Fall back to a mouse-style click.
    bool Press(HWND button, const std::function<bool()>& worked, int milliseconds)
    {
        PostMessageW(button, BM_CLICK, 0, 0);
        if (WaitUntil(worked, milliseconds)) return true;
        ClickMiddle(button);
        return WaitUntil(worked, milliseconds);
    }

    struct Option
    {
        int Row = -1;
        long long Price = 0;
        Acc Cell;
        wstring Bays, Frame, Warnings;
    };

    // The list's cells are named like "Price Row 2".
    std::vector<Option> ReadOptions(HWND dialog, HWND& list)
    {
        static const std::wregex cellName(L"^([\\s\\S]*) Row ([0-9]+)$");
        list = nullptr;
        std::vector<Option> options;
        for (HWND window : Children(dialog))
        {
            if (!IsWindowVisible(window) || !Contains(ClassName(window), L".Window.8.")) continue;
            Acc root = FromWindow(window);
            if (!root) continue;
            for (const Acc& row : Parts(root))
            {
                Option option;
                for (const Acc& cell : Parts(row))
                {
                    wstring name = AccName(cell);
                    std::wsmatch match;
                    if (!std::regex_match(name, match, cellName)) continue;
                    wstring column = Trim(Squeeze(match[1].str()), L" ");
                    wstring value = Trim(AccValue(cell));
                    if (column == L"Price" && IsPrice(value))
                    {
                        option.Row = _wtoi(match[2].str().c_str());
                        option.Price = Amount(value);
                        option.Cell = cell;
                    }
                    else if (column == L"Num Bays") option.Bays = value;
                    else if (column == L"Req'd Frame") option.Frame = value;
                    else if (StartsWith(column, L"Calc Warnings")) option.Warnings = value;
                }
                if (option.Cell) { options.push_back(option); list = window; }
            }
            if (!options.empty()) break;
        }
        return options;
    }

    bool IsSelected(const Acc& item) { return (AccState(item) & STATE_SYSTEM_SELECTED) != 0; }

    bool OnlySelected(const std::vector<Option>& options, const Option& wanted)
    {
        for (const Option& option : options)
            if (IsSelected(option.Cell) != (option.Cell == wanted.Cell)) return false;
        return true;
    }

    Error CancelWith(HWND dialog, const wstring& message)
    {
        HWND cancel = FindButton(dialog, L"Cancel");
        if (cancel && Press(cancel, [&] { return !IsWindowVisible(dialog); }, 1500))
            return Fail(message + L" The Optimize list was cancelled.");
        return Fail(message + L" The Optimize list is still open in ACT.");
    }

    // Optimize had nothing to offer: keep ACT's price, or calculate one if it shows none, and go on.
    wstring KeepPrice(HWND page, const wstring& why)
    {
        CheckReady();
        wstring price = ShownPrice(page);
        if (!IsPrice(price)) price = Calculate();
        else CheckSizes(L"After Optimize");
        OptimizeNote = why;
        Note(why);
        return price;
    }

    // Clicks Optimize, accepts the cheapest option and returns the new selling price.
    wstring Optimize()
    {
        CheckReady();
        CheckSizes(L"Before Optimize");
        HWND page = FindPage(L"Building Model");
        if (!page) throw Fail(L"Sizes entered, but ACT's Building Model page is not showing, so Optimize was not clicked.");
        HWND button = FindButton(page, L"Optimize");
        if (!button) throw Fail(L"Sizes entered, but ACT's Optimize button is not available.");
        const wstring progress = L"Optimizing Building", choose = L"Select Frame Configuration";
        Boost(ProcessOf(top), 60000);
        if (!Press(button, [&] { return FindDialog(progress) || FindDialog(choose) || !IsWindowEnabled(top); }, 2000))
            throw Fail(L"Sizes entered, but ACT did not start optimizing. Click Optimize in ACT.");
        Note(L"Optimize started");

        HWND dialog = nullptr;
        Stopwatch clock, idle;
        while (!(dialog = FindDialog(choose)))
        {
            if (!IsWindow(top)) throw Fail(L"The ACT window closed.");
            Answer();
            if (FindDialog(progress) || Calculating() || !IsWindowEnabled(top)) idle.Restart();
            if (idle.Ms() > 3000) return KeepPrice(page, L"Optimize showed no list, so the price is not optimized.");
            if (clock.Ms() > 300000) throw Fail(L"ACT is still optimizing after five minutes, or has a message open. Check it." + Unanswered);
            Sleep(50);
        }
        HWND list = nullptr;
        std::vector<Option> options;
        int lastCount = -1;
        // Wait until the list is filled in and has stopped growing.
        WaitUntil([&] {
            options = ReadOptions(dialog, list);
            bool steady = !options.empty() && (int)options.size() == lastCount;
            lastCount = (int)options.size();
            return steady;
        }, 5000);
        if (options.empty())
        {
            HWND close = FindButton(dialog, L"Cancel");
            if (close && Press(close, [&] { return !IsWindowVisible(dialog); }, 1500))
                return KeepPrice(page, L"Optimize showed no prices, so the price is not optimized.");
            throw CancelWith(dialog, L"Optimize showed no prices.");
        }
        Option best = options[0];
        for (const Option& option : options)
        {
            Note(Format(L"Option %d: ", option.Row) + option.Bays + L" bays, " + option.Frame + L", " + ShowAmount(option.Price));
            if (option.Price < best.Price) best = option;
        }

        if (!OnlySelected(options, best))
        {
            long left, topEdge, width, height;
            AccLocation(best.Cell, left, topEdge, width, height);
            RECT area;
            GetWindowRect(list, &area);
            long x = left + width / 2, y = topEdge + height / 2;
            if (width > 0 && height > 0 && x > area.left && x < area.right && y > area.top && y < area.bottom) PostClick(list, x, y);
            if (!WaitUntil([&] { return OnlySelected(options, best); }, 1500))
            {
                best.Cell->accSelect(SELFLAG_TAKEFOCUS | SELFLAG_TAKESELECTION, Self());
                if (!WaitUntil([&] { return OnlySelected(options, best); }, 1500)) throw CancelWith(dialog, L"Could not select the cheapest option.");
            }
        }
        HWND ok = FindButton(dialog, L"OK");
        if (!ok) throw CancelWith(dialog, L"The Optimize list has no OK button.");
        Out(L"CLEAR");  // From here the first price no longer fits the job.
        if (!Press(ok, [&] { return !IsWindow(dialog) || !IsWindowVisible(dialog); }, 2000)) throw Fail(L"ACT did not accept the cheapest option. Its list is still open.");
        Note(Format(L"Accepted option %d", best.Row));

        // Let ACT apply the frame and recalculate if it wants to.
        wstring price;
        Stopwatch quiet;
        if (!WaitUntil([&] {
                if (Calculating() || FindDialog(progress) || !IsWindowEnabled(top)) { quiet.Restart(); return false; }
                price = ShownPrice(page);
                return quiet.Ms() >= 1000 && ((IsPrice(price) && Amount(price) == best.Price) || quiet.Ms() >= 4000);
            }, 120000)) throw Fail(L"Optimized, but ACT is still busy or has a message open. Check it." + Unanswered);
        Note(L"After Optimize: " + price);
        if (!IsPrice(price) || Amount(price) != best.Price) price = Calculate();  // The label has not caught up, so ask ACT again.
        else CheckSizes(L"After Optimize");

        std::vector<wstring> concerns;
        size_t start = 0;
        const wstring& warnings = best.Warnings;
        while (start <= warnings.size())
        {
            size_t end = warnings.find_first_of(L"\r\n", start);
            wstring line = warnings.substr(start, end == wstring::npos ? wstring::npos : end - start);
            if (!line.empty() && !Contains(line, L"address") && !Contains(line, L"Delivery pricing")) concerns.push_back(Trim(line));
            if (end == wstring::npos) break;
            start = end + 1;
        }
        wstring joined;
        for (size_t i = 0; i < concerns.size(); i++) joined += (i ? L" " : L"") + concerns[i];
        OptimizeNote = L"Optimized to " + best.Bays + L" bays, " + best.Frame + L"." + (concerns.empty() ? L"" : L" ACT warning: " + joined);
        return price;
    }

    // ---------------------------------------------------------------- Create Quote

    HWND FindControl(HWND dialog, const wstring& kind, int id)
    {
        for (HWND window : Children(dialog))
            if (ClassName(window) == kind && GetDlgCtrlID(window) == id && IsWindowVisible(window)) return window;
        return nullptr;
    }

    std::mutex* menuLock = new std::mutex();
    wstring* menuProblem = new wstring();
    bool* menuFailed = new bool(false);

    void SetMenuProblem(const wstring& text)
    {
        std::lock_guard<std::mutex> hold(*menuLock);
        *menuProblem = text;
        *menuFailed = true;
    }

    bool MenuProblem(wstring& text)
    {
        std::lock_guard<std::mutex> hold(*menuLock);
        text = *menuProblem;
        return *menuFailed;
    }

    // ACT opens its next window from inside this call, so it must run on its own thread.
    void StartQuoteMenu()
    {
        {
            std::lock_guard<std::mutex> hold(*menuLock);
            *menuFailed = false;
            menuProblem->clear();
        }
        HWND window = top;
        std::thread([window] {
            ComScope com(COINIT_MULTITHREADED);
            try
            {
                HWND strip = nullptr;
                for (HWND child : Children(window))
                    if (Text(child) == L"MenuStrip1") strip = child;
                if (!strip) { SetMenuProblem(L"ACT's menu was not found."); return; }
                Acc bar = FromWindow(strip);
                if (!bar) { SetMenuProblem(L"ACT's menu could not be read."); return; }
                for (const Acc& menu : Parts(bar))
                {
                    if (Replace(AccName(menu), L"&", L"") != L"Quote") continue;
                    for (const Acc& item : Parts(menu))
                        if (Replace(AccName(item), L"&", L"") == L"Create Quote / Contract")
                        {
                            item->accDoDefaultAction(Self());
                            return;
                        }
                }
                SetMenuProblem(L"Create Quote / Contract was not found in ACT's Quote menu.");
            }
            catch (const Error& error) { SetMenuProblem(L"ACT's Quote menu did not respond. " + error.message); }
            catch (...) { SetMenuProblem(L"ACT's Quote menu did not respond."); }
        }).detach();
    }

    // Puts a full path in a Windows open dialog and presses Open.
    void FinishFileDialog(HWND dialog, int nameId, const wstring& path, const wstring& action)
    {
        HWND box = nullptr, button = nullptr;
        if (!WaitUntil([&] { return (box = FindControl(dialog, L"Edit", nameId)) && (button = FindControl(dialog, L"Button", 1)); }, 10000))
            throw Fail(L"ACT's file window could not be read. It is still open.");
        bool held = false;
        for (int attempt = 0; attempt < 5 && !held; attempt++)
        {
            DWORD_PTR result;
            SendMessageTimeoutW(box, WM_SETTEXT, 0, (LPARAM)path.c_str(), SMTO_ABORTIFHUNG, 2000, &result);
            Sleep(250);  // The window can fill in its own name while it loads.
            held = Text(box) == path;
        }
        if (!held) throw Fail(L"The file name could not be entered. ACT's file window is still open.");
        if (!Press(button, [&] { return !IsWindow(dialog) || !IsWindowVisible(dialog); }, 5000))
            throw Fail(L"ACT's " + action + L" window did not close. Check it.");
    }

    // After a failed quote, cancel any file window it left so Optimize can run.
    void CloseQuoteWindows()
    {
        for (const wchar_t* title : { L"Confirm Save As", L"Save New ACT Dimensions Contract", L"Select ACT Dimensions Contract Template" })
        {
            HWND dialog = FindDialog(title);
            if (!dialog) continue;
            PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
            WaitUntil([&] { return !IsWindow(dialog) || !IsWindowVisible(dialog); }, 3000);
            Note(wstring(L"Cancelled ") + title);
        }
    }

    long long Ticks(const FILETIME& time) { return ((long long)time.dwHighDateTime << 32) | time.dwLowDateTime; }

    // Quote > Create Quote / Contract with the given template. Returns the saved file's path.
    wstring CreateQuote(const wstring& templatePath, const wstring& folder, const wstring& stamp)
    {
        CheckReady();
        const wstring pick = L"Select ACT Dimensions Contract Template", save = L"Save New ACT Dimensions Contract";
        StartQuoteMenu();
        Note(L"Create Quote started");
        HWND dialog = nullptr;
        wstring problem;
        bool opened = WaitUntil([&] {
            if (MenuProblem(problem)) return true;
            return (dialog = FindDialog(pick)) != nullptr;
        }, 60000);
        if (MenuProblem(problem)) throw Fail(problem);
        if (!opened) throw Fail(L"ACT did not ask for a quote template. Check ACT for a message." + Unanswered);
        FinishFileDialog(dialog, 1148, templatePath, L"template");
        Note(L"Template chosen");

        HWND saving = nullptr;
        if (!WaitUntil([&] { return (saving = FindDialog(save)) != nullptr; }, 120000))
            throw Fail(L"ACT did not ask where to save the quote. Check ACT for a message." + Unanswered);
        HWND box = nullptr, button = nullptr;
        if (!WaitUntil([&] {
                return (box = FindControl(saving, L"Edit", 1001)) && !Trim(Text(box)).empty() && (button = FindControl(saving, L"Button", 1));
            }, 10000)) throw Fail(L"ACT's save window could not be read. It is still open.");
        // ACT's save window suggests its own name, in whatever folder it last used (often the Desktop). Keep that folder,
        // and never replace a file: use "name (2).docx" and so on when the name is taken.
        wstring name = FileName(Trim(Text(box)));
        if (!EndsWith(name, L".docx", true)) name += L".docx";
        const wstring base = BaseName(name);
        // Where the window is likely to be. Used to skip names already taken and to find the saved file.
        std::vector<wstring> folders = { folder, Desktop(), Documents() };
        // ACT's window often opens in OneDrive's Desktop, which is not the Desktop Windows reports.
        for (const wchar_t* variable : { L"OneDriveCommercial", L"OneDrive", L"OneDriveConsumer" })
        {
            wchar_t buffer[MAX_PATH * 2];
            DWORD length = GetEnvironmentVariableW(variable, buffer, _countof(buffer));
            if (!length || length >= _countof(buffer)) continue;
            for (const wchar_t* sub : { L"Desktop", L"Documents" })
            {
                wstring f = Combine(wstring(buffer, length), sub);
                if (std::find(folders.begin(), folders.end(), f) == folders.end()) folders.push_back(f);
            }
        }
        auto taken = [&](const wstring& n) {
            for (const wstring& f : folders) if (PathExists(Combine(f, n))) return true;
            return false;
        };
        int number = 1;
        auto nextName = [&] {
            do name = base + Format(L" (%d).docx", ++number); while (taken(name));
        };
        if (taken(name)) nextName();
        // Typed like a person would: the save window ignores text that is only set, and saves under its old name.
        auto typeName = [&] {
            for (int attempt = 0; attempt < 5; attempt++)
            {
                SetForegroundWindow(saving);
                SendMessageW(box, EM_SETSEL, 0, -1);
                SendMessageW(box, WM_CLEAR, 0, 0);
                for (wchar_t c : name) SendMessageW(box, WM_CHAR, c, 0);
                Sleep(150);
                if (Text(box) == name) return;
            }
            throw Fail(L"The quote name could not be entered. ACT's save window is still open.");
        };
        // Windows' replace question has the save window's own title.
        auto replacePrompt = [&]() -> HWND {
            DWORD owner = ProcessOf(top);
            for (HWND window : TopWindows())
                if (window != saving && ProcessOf(window) == owner && IsWindowVisible(window) && Text(window) == save) return window;
            return nullptr;
        };
        FILETIME pressedTime;
        GetSystemTimeAsFileTime(&pressedTime);
        long long pressed = Ticks(pressedTime);
        for (int tries = 0;; tries++)
        {
            typeName();
            Note(L"Saving as " + name);
            PostMessageW(button, BM_CLICK, 0, 0);
            HWND prompt = nullptr;
            if (!WaitUntil([&] { return !IsWindow(saving) || !IsWindowVisible(saving) || (prompt = replacePrompt()) != nullptr; }, 15000))
                throw Fail(L"ACT's save window did not close. Check it.");
            if (!prompt) break;
            // The name is taken in the folder the window is in: answer No and try the next number.
            HWND no = FindButton(prompt, L"&No");
            if (!no) no = FindButton(prompt, L"No");
            if (no) PostMessageW(no, BM_CLICK, 0, 0);
            else PostMessageW(prompt, WM_COMMAND, IDNO, 0);
            if (!WaitUntil([&] { return !IsWindow(prompt) || !IsWindowVisible(prompt); }, 5000))
                throw Fail(L"Windows is asking whether to replace " + name + L". Answer No and run it again.");
            if (tries >= 20) throw Fail(L"No free quote name was found. ACT's save window is still open.");
            nextName();
        }
        // Find the saved file in whichever likely folder has it, written after Save was pressed.
        wstring path;
        long long size = -1;
        Stopwatch steady;
        if (!WaitUntil([&] {
                for (const wstring& f : folders)
                {
                    long long length;
                    FILETIME written;
                    wstring candidate = Combine(f, name);
                    if (!FileTime(candidate, length, written) || length == 0 || Ticks(written) < pressed - 20000000LL) continue;
                    if (candidate != path || length != size) { path = candidate; size = length; steady.Restart(); }
                    return steady.Ms() >= 1000;
                }
                steady.Restart();
                return false;
            }, 90000)) throw Fail(L"The quote " + name + L" was saved, but not in the Desktop, Documents or " + folder + L".");
        Note(L"Quote saved to " + path);
        return path;
    }

    // ---------------------------------------------------------------- the customer, as base64 of UTF-8 JSON

    // A flat JSON object. Values that are not strings keep their text, as PowerShell would show them.
    std::map<wstring, wstring> ReadJson(const wstring& text)
    {
        std::map<wstring, wstring> values;
        size_t at = 0;
        auto bad = [] { return Error(L"Invalid JSON primitive in the customer details.", L"ArgumentException"); };
        auto skip = [&] { while (at < text.size() && iswspace(text[at])) at++; };
        auto string = [&]() {
            if (text[at] != L'"') throw bad();
            wstring value;
            for (at++; at < text.size() && text[at] != L'"'; at++)
            {
                wchar_t c = text[at];
                if (c != L'\\') { value += c; continue; }
                if (++at >= text.size()) throw bad();
                switch (text[at])
                {
                case L'n': value += L'\n'; break;
                case L't': value += L'\t'; break;
                case L'r': value += L'\r'; break;
                case L'b': value += L'\b'; break;
                case L'f': value += L'\f'; break;
                case L'u':
                    if (at + 4 >= text.size()) throw bad();
                    value += (wchar_t)wcstoul(text.substr(at + 1, 4).c_str(), nullptr, 16);
                    at += 4;
                    break;
                default: value += text[at];
                }
            }
            if (at >= text.size()) throw bad();
            at++;
            return value;
        };
        skip();
        if (at >= text.size() || text[at] != L'{') throw bad();
        at++;
        for (;;)
        {
            skip();
            if (at < text.size() && text[at] == L'}') break;
            wstring key = string();
            skip();
            if (at >= text.size() || text[at] != L':') throw bad();
            at++;
            skip();
            if (at >= text.size()) throw bad();
            wstring value;
            if (text[at] == L'"') value = string();
            else
            {
                size_t end = text.find_first_of(L",}", at);
                if (end == wstring::npos) throw bad();
                value = Trim(text.substr(at, end - at));
                at = end;
                if (value == L"null") value = L"";
                else if (value == L"true") value = L"True";
                else if (value == L"false") value = L"False";
            }
            values[key] = value;
            skip();
            if (at < text.size() && text[at] == L',') { at++; continue; }
            if (at < text.size() && text[at] == L'}') break;
            throw bad();
        }
        return values;
    }

    HANDLE StartHidden(const wstring& commandLine)
    {
        STARTUPINFOW start = { sizeof start };
        PROCESS_INFORMATION info = {};
        std::vector<wchar_t> line(commandLine.begin(), commandLine.end());
        line.push_back(0);
        wstring exe = ExePath();
        if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &info))
            throw Error(SystemMessage(GetLastError()), L"Win32Exception");
        CloseHandle(info.hThread);
        return info.hProcess;
    }

    wstring Quoted(const wstring& text) { return L"\"" + text + L"\""; }

    wstring Base64Text(const wstring& text)
    {
        std::string utf8 = Narrow(text);
        return Base64(Bytes(utf8.begin(), utf8.end()));
    }
}

int SetActSizeMain(const Args& args)
{
    // Checked before anything runs, as PowerShell checked its parameters.
    long long window = args.Int(L"Window", LLONG_MIN, LLONG_MAX);
    int width = (int)args.Int(L"Width", 1, 99999);
    int length = (int)args.Int(L"Length", 1, 99999);
    int height = (int)args.Int(L"Height", 1, 99999);
    // -Snow alone enters only the snow and keeps ACT's wind (Canadian customers).
    // Leave both out to enter the sizes first and then read "LOADS wind snow" (or "FAIL reason") from standard input.
    int wind = (int)args.Int(L"Wind", -1, 400, -1);
    int snow = (int)args.Int(L"Snow", -1, 999, -1);
    // Base64 of UTF-8 JSON: first, last, address, city, state, zip. Empty values are not known.
    wstring customer = args.Text(L"Customer");
    // The quote shows ACT's price times this. RC Menu passes its sticker shock factor.
    wstring sticker = args.Text(L"Sticker", L"2.20");
    double factor;
    if (!ParseDouble(sticker, factor) || factor < 0.1 || factor > 100) throw Error(L"-Sticker must be a number from 0.1 to 100.", L"ArgumentException");
    // M-Model, CC, or Carport, for the names of the quote's files.
    wstring model = args.Text(L"Model");
    // The menu's Settings > Paths: the quote template (.docx) and the folder that holds each customer's quote folder.
    wstring templateArg = Trim(args.Text(L"Template")), quotesArg = Trim(args.Text(L"Quotes"));

    ComScope com(COINIT_APARTMENTTHREADED);
    GdiplusScope gdiplus;
    wstring outcome;
    int code = 0;
    try
    {
        std::vector<wstring> details;
        if (!customer.empty())
        {
            Bytes bytes = Unbase64(customer);
            auto json = ReadJson(Widen(std::string(bytes.begin(), bytes.end())));
            for (const wchar_t* key : { L"first", L"last", L"address", L"city", L"state", L"zip" })
                details.push_back(Trim(json.count(key) ? json[key] : L""));
        }
        wstring note = Enter(window, width, length, height, wind, snow, customer.empty() ? nullptr : &details);
        // CC and M-Model: Optimize and take the cheapest option instead of Calculate.
        // Others (Carport): Calculate prices the building as entered; Optimize runs only when the frame fails.
        wstring price;
        if (_wcsicmp(model.c_str(), L"CC") == 0 || _wcsicmp(model.c_str(), L"M-Model") == 0)
        {
            Out(L"OPTIMIZE");
            price = Optimize();
        }
        else
        {
            Out(L"CALCULATE");
            price = Calculate(true);
        }
        if (!IsPrice(price))
        {
            Note(L"Calculate showed " + price + L", so Optimize runs");
            Out(L"OPTIMIZE");
            price = Optimize();
        }
        Out(L"PRICE " + price);
        Unboost(L"Pricing done");
        // The quote is made from the calculated price. A problem with it is only reported.
        Out(L"QUOTE");
        wstring quoteNote, pdf, fullPage;
        HANDLE pdfWork = nullptr;
        bool drawn = false, noPrice = false;
        auto sendFiles = [&]() -> wstring {
            if (noPrice || !PathExists(fullPage)) return L"";
            wstring copied, said;
            try
            {
                CopyPng(fullPage);
                copied = L" " + Base64Text(fullPage);
                said = L" Full page copied.";
            }
            catch (...) { said = L" Full page not copied to the clipboard."; }
            Out(L"FILES" + copied);
            return said;
        };
        try
        {
            wstring folder = Combine(Documents(), L"ACT Dimensions");
            // The project's own copy: data\ in the project folder (act.exe is in scripts\ACT).
            wstring templatePath = !templateArg.empty() ? templateArg
                                       : Combine(DirName(DirName(ExeDir())), L"data\\Clearance Quote Jeffs version.docx");
            if (!PathExists(templatePath)) throw Error(L"The template was not found at " + templatePath + L".");
            wstring quote = CreateQuote(templatePath, folder, Now(L"yyyy-MM-dd HHmmss"));
            wstring quoteProblem;
            // ACT opens the file it saved in Word, so copy it and leave the original for ACT until that window is closed.
            wstring saved = GetQuoteFolder(BaseName(quote), !quotesArg.empty() ? quotesArg : Combine(folder, L"Quotes"));
            try { ShowFolder(saved); } catch (...) {}  // Only a convenience.
            wstring name = GetQuoteName(width, length, height, model, DefaultQuoteLabel(model), saved, saved);
            wstring original = quote;
            // Only the picture and PDF go in the customer's folder. This copy is their source, and is deleted once the PDF is made.
            wstring work = Combine(LocalAppData(), L"RC Menu\\quotes");
            MakeDirs(work);
            quote = Combine(work, name + Format(L" %lu.docx", GetCurrentProcessId()));
            if (!CopyFileW(original.c_str(), quote.c_str(), FALSE)) throw Error(SystemMessage(GetLastError()), L"IOException");
            try { SetQuotePrice(quote, price, sticker); }
            catch (const Error& error) { quoteProblem = L" Sticker price not filled in: " + error.message; noPrice = true; }
            wstring picture = Combine(saved, name + L" - Views.png");
            // Both pictures come straight from the Word file, without Word.
            fullPage = Combine(saved, name + L".png");
            int count = GetQuotePicture(quote, picture, Combine(LocalAppData(), L"RC Menu\\quote_thumb.png"));
            try { GetQuotePage(quote, fullPage); }
            catch (const Error& error) { quoteProblem += L" Full page is being made by Word, since it could not be drawn directly: " + error.message; }
            drawn = PathExists(fullPage);
            pdf = Combine(saved, name + L".pdf");
            try
            {
                pdfWork = StartHidden(Quoted(ExePath()) + L" pdf -Docx " + Quoted(quote) + L" -Pdf " + Quoted(pdf) + L" -Original " + Quoted(original));
            }
            catch (const Error& error) { quoteProblem += L" The PDF could not be started: " + error.message; }
            // Base64, since a customer's name in the path may not survive the console's encoding.
            Out(L"PICTURE " + Base64Text(picture));
            quoteNote = L"Picture saved." + quoteProblem;
            if (drawn) quoteNote += L" Full page saved." + sendFiles();
            if (noPrice) quoteNote += L" Not copied or texted, since it has no price.";
            if (count != 3) quoteNote += Format(L" It has %d building pictures instead of 3.", count);
        }
        catch (const Error& error)
        {
            quoteNote = L"Quote or picture not finished: " + error.message;
            CloseQuoteWindows();
        }
        catch (const std::exception& error)
        {
            quoteNote = L"Quote or picture not finished: " + Widen(error.what());
            CloseQuoteWindows();
        }
        if (pdfWork)
        {
            WaitForSingleObject(pdfWork, 90000);
            CloseHandle(pdfWork);
            if (PathExists(pdf))
            {
                quoteNote += L" PDF saved.";
                if (!drawn) quoteNote += PathExists(fullPage) ? L" Full page saved." + sendFiles() : L" The full page was not saved.";
            }
            else quoteNote += L" The PDF was not saved.";
        }
        outcome = Squeeze(Trim(L"OK " + OptimizeNote + L" " + CustomerNote + L" " + note + L" " + quoteNote));
        Out(outcome);
    }
    catch (const Error& error)
    {
        outcome = L"Stopped: " + error.message;
        Out(outcome);
        code = 1;
    }
    catch (const std::exception& error)
    {
        outcome = L"Stopped: " + Widen(error.what());
        Out(outcome);
        code = 1;
    }
    Unboost(L"run ended");
    try
    {
        wstring logs = FullPath(Combine(ExeDir(), L"..\\..\\logs"));
        std::vector<wstring> lines = { Now(L"yyyy-MM-dd HH:mm:ss") + L"  " + outcome };
        {
            std::lock_guard<std::mutex> hold(logLock);
            lines.insert(lines.end(), Log->begin(), Log->end());
        }
        AppendUtf8Lines(Combine(logs, L"act_size.txt"), lines);
    }
    catch (...) {}  // The log is only for troubleshooting.
    return code;
}

// ================================================================ act.exe windows / fields / set / calculate
// General field tools for any ACT Dimensions job, used by the ACT building agent (.claude/agents/act-building.md).
// A field is Tab/Group/Name, such as Building/Roof/Eave Height, as "act.exe fields" prints it.
namespace
{
    const wchar_t* Tabs[] = { L"Customer", L"Engineering", L"Sheeting", L"Building" };

    std::vector<HWND> ActWindows()
    {
        std::vector<HWND> list;
        for (HWND window : TopWindows())
            if (IsWindowVisible(window) && StartsWith(Text(window), L"ACT Dimensions - [")) list.push_back(window);
        return list;
    }

    // -Window, or the only ACT job open.
    void UseWindow(const Args& args)
    {
        if (args.Has(L"Window")) top = (HWND)(INT_PTR)args.Int(L"Window", LLONG_MIN, LLONG_MAX);
        else
        {
            auto list = ActWindows();
            if (list.empty()) throw Fail(L"No ACT Dimensions job is open.");
            if (list.size() > 1) throw Fail(L"More than one ACT job is open. Pass -Window (see act.exe windows).");
            top = list[0];
        }
        if (!IsWindow(top)) throw Fail(L"The ACT window is not open.");
        SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(top));
        if (IsIconic(top))
        {
            ShowWindowAsync(top, SW_SHOWNOACTIVATE);
            Stopwatch clock;
            while (IsIconic(top) && clock.Ms() < 3000) Sleep(30);
            if (IsIconic(top)) throw Fail(L"ACT is minimized and did not restore.");
            SetWindowPos(top, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
            Sleep(300);
        }
    }

    // Opens every collapsed group, so every row can be read.
    void ExpandAll(HWND grid)
    {
        for (int pass = 0; pass < 40; pass++)
        {
            bool opened = false;
            for (const Acc& row : Rows(grid))
                if (AccRole(row) == 58 && AccDefaultAction(row) == L"Expand") { row->accDoDefaultAction(Self()); opened = true; Sleep(60); break; }
            if (!opened) return;
        }
    }

    void PrintFields(const wstring& tab, bool expand)
    {
        HWND page;
        HWND grid = FindGrid(tab, page);
        if (expand) ExpandAll(grid);
        wstring group;
        for (const Acc& row : Rows(grid))
        {
            wstring name = Name(row);
            if (AccRole(row) == 58)
            {
                group = name;
                Out(L"[" + tab + L"/" + group + L"]" + (AccDefaultAction(row) == L"Expand" ? L" (collapsed)" : L""));
                continue;
            }
            wstring value;
            try { value = AccValue(row); } catch (const Error&) {}
            long state = 0;
            try { state = AccState(row); } catch (const Error&) {}
            Out(tab + L"/" + group + L"/" + name + L" = " + value + ((state & 0x41) ? L"  (read-only)" : L""));
        }
    }

    void SplitField(const wstring& field, wstring& tab, wstring& group, wstring& name)
    {
        // The group sits between the first and last slash, since a group such as Wrap Around Leantos/Hips has one.
        size_t a = field.find(L'/'), b = field.rfind(L'/');
        if (a == wstring::npos || b == a) throw Error(L"-Field must be Tab/Group/Name, such as Building/Roof/Eave Height.", L"ArgumentException");
        tab = Trim(field.substr(0, a));
        group = Trim(field.substr(a + 1, b - a - 1));
        name = Trim(field.substr(b + 1));
    }

    HWND MenuStrip()
    {
        for (HWND child : Children(top))
            if (Text(child) == L"MenuStrip1") return child;
        throw Fail(L"ACT's menu was not found.");
    }

    wstring MenuName(const Acc& a) { return Trim(Replace(AccName(a), L"&", L"")); }

    void PrintMenus()
    {
        Acc bar = FromWindow(MenuStrip());
        if (!bar) throw Fail(L"ACT's menu could not be read.");
        for (const Acc& menu : Parts(bar))
            for (const Acc& item : Parts(menu))
            {
                wstring name = MenuName(item);
                if (!name.empty()) Out(MenuName(menu) + L"/" + name);
            }
    }

    // Clicks Menu/Item on its own thread, since ACT opens its next window from inside the click.
    void ClickMenu(const wstring& menuName, const std::vector<wstring>& itemNames, wstring& clicked)
    {
        Acc bar = FromWindow(MenuStrip());
        if (!bar) throw Fail(L"ACT's menu could not be read.");
        for (const Acc& menu : Parts(bar))
        {
            if (!SameText(MenuName(menu), menuName)) continue;
            for (const wstring& wanted : itemNames)
                for (const Acc& item : Parts(menu))
                    if (SameText(MenuName(item), wanted))
                    {
                        clicked = MenuName(item);
                        HWND window = top;
                        IAccessible* raw = item.Get();
                        raw->AddRef();
                        std::thread([raw] { ComScope com(COINIT_MULTITHREADED); raw->accDoDefaultAction(Self()); raw->Release(); }).detach();
                        (void)window;
                        return;
                    }
        }
        throw Fail(L"None of these were found in ACT's " + menuName + L" menu. Run act.exe menus to see its items.");
    }

    // A visible window of ACT's process with a file name box and a Save/Open button.
    HWND FindFileDialog()
    {
        DWORD owner = ProcessOf(top);
        for (HWND window : TopWindows())
            if (window != top && ProcessOf(window) == owner && IsWindowVisible(window) && ClassName(window) == L"#32770" &&
                FindControl(window, L"Edit", 1001) && FindControl(window, L"Button", 1)) return window;
        return nullptr;
    }

    HWND FindOverwritePrompt()
    {
        DWORD owner = ProcessOf(top);
        for (HWND window : TopWindows())
            if (ProcessOf(window) == owner && IsWindowVisible(window) && ClassName(window) == L"#32770" && Contains(Text(window), L"Confirm Save As"))
                return window;
        return nullptr;
    }

    bool Poll(const std::function<bool()>& done, int milliseconds)  // Never answers ACT's messages.
    {
        Stopwatch clock;
        while (!done()) { if (clock.Ms() >= milliseconds) return false; Sleep(50); }
        return true;
    }

    // File > Save As, the full path in the file box, Save. Never overwrites unless asked.
    void SaveJob(const wstring& path, bool overwrite)
    {
        if (!EndsWith(path, L".act", true) && !EndsWith(path, L".acte", true)) throw Error(L"-Path must end in .act or .acte.", L"ArgumentException");
        wstring folder = DirName(path);
        if (!PathExists(folder)) throw Fail(L"The folder does not exist: " + folder);
        if (PathExists(path) && !overwrite) throw Fail(L"A file is already there: " + path + L". Pick another name, or pass -Overwrite yes.");
        if (!IsWindowEnabled(top)) throw Fail(L"ACT has a message or dialog open. Close it first.");
        if (FindFileDialog()) throw Fail(L"A file window is already open in ACT. Close it first.");
        wstring clicked;
        ClickMenu(L"File", { L"Save As...", L"Save As", L"Save Job As...", L"Save Job As" }, clicked);
        HWND dialog = nullptr;
        if (!Poll([&] { return (dialog = FindFileDialog()) != nullptr; }, 15000))
            throw Fail(L"Clicked File/" + clicked + L", but no save window opened.");
        HWND box = FindControl(dialog, L"Edit", 1001), button = FindControl(dialog, L"Button", 1);
        bool held = false;
        for (int attempt = 0; attempt < 5 && !held; attempt++)
        {
            DWORD_PTR result;
            SendMessageTimeoutW(box, WM_SETTEXT, 0, (LPARAM)path.c_str(), SMTO_ABORTIFHUNG, 2000, &result);
            Sleep(250);
            held = Text(box) == path;
        }
        if (!held) throw Fail(L"The file name could not be entered. ACT's save window is still open.");
        PostMessageW(button, BM_CLICK, 0, 0);
        HWND prompt = nullptr;
        Poll([&] { return !IsWindowVisible(dialog) || (prompt = FindOverwritePrompt()) != nullptr; }, 15000);
        if (prompt)
        {
            HWND answer = FindControl(prompt, L"Button", overwrite ? IDYES : IDNO);
            if (answer) PostMessageW(answer, BM_CLICK, 0, 0); else PostMessageW(prompt, WM_COMMAND, overwrite ? IDYES : IDNO, 0);
            if (!overwrite)
            {
                Sleep(500);
                if (IsWindow(dialog)) PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
                throw Fail(L"A file is already there: " + path + L". Not saved.");
            }
        }
        if (!Poll([&] { return !IsWindow(dialog) || !IsWindowVisible(dialog); }, 15000)) throw Fail(L"ACT's save window did not close. Check it.");
        if (!Poll([&] { return PathExists(path) && Contains(Text(top), BaseName(path)); }, 30000))
        {
            if (PathExists(path)) { Out(L"SAVED " + path + L"  (ACT's title does not show the new name yet)"); return; }
            throw Fail(L"ACT did not save " + path + L". Check ACT for a message.");
        }
        Out(L"SAVED " + path);
    }

    // Selects the row so its editor and drop-down button move to it. Returns the grid's visible drop-down button.
    HWND SelectRowButton(HWND grid, const wstring& group, const wstring& label, Acc& row)
    {
        row = ShowRow(grid, group, label, FindRow(grid, group, label));
        row->accSelect(SELFLAG_TAKESELECTION, Self());
        HWND button = nullptr;
        Poll([&] {
            long left, topEdge, width, height;
            try { AccLocation(row, left, topEdge, width, height); } catch (const Error&) { return false; }
            for (HWND w : Children(grid))
            {
                if (!IsWindowVisible(w) || !Contains(ClassName(w), L"BUTTON")) continue;
                RECT box; GetWindowRect(w, &box);
                long middle = (box.top + box.bottom) / 2;
                if (middle >= topEdge && middle <= topEdge + height) { button = w; return true; }
            }
            return false;
        }, 2000);
        return button;
    }

    // ACT windows that are visible now and were not before.
    std::vector<HWND> NewWindows(const std::vector<HWND>& before)
    {
        std::vector<HWND> list;
        DWORD owner = ProcessOf(top);
        for (HWND w : TopWindows())
            if (ProcessOf(w) == owner && IsWindowVisible(w) && std::find(before.begin(), before.end(), w) == before.end()) list.push_back(w);
        return list;
    }

    std::vector<HWND> VisibleActWindows() { return NewWindows({}); }

    void DescribeWindow(HWND w, int depth)
    {
        RECT r; GetWindowRect(w, &r);
        Out(wstring(depth * 2, L' ') + ClassName(w) + L" \"" + Text(w) + L"\"" + Format(L" %ldx%ld", r.right - r.left, r.bottom - r.top));
        Acc a = FromWindow(w);
        if (!a) return;
        int shown = 0;
        for (const Acc& part : Parts(a))
        {
            wstring name; try { name = Name(part); } catch (...) {}
            if (!name.empty() && shown++ < 80) Out(wstring(depth * 2 + 2, L' ') + L"- " + name);
        }
    }

    // Opens a picker field's drop-down list (F4 on its editor, as a person would) and returns the list box.
    HWND OpenList(HWND grid, const wstring& group, const wstring& label)
    {
        CheckReady();
        Acc row;
        SelectRowButton(grid, group, label, row);
        auto before = VisibleActWindows();
        HWND list = nullptr;
        auto found = [&] {
            for (HWND w : NewWindows(before))
                for (HWND c : Children(w))
                    if (IsWindowVisible(c) && Contains(ClassName(c), L"LISTBOX")) { list = c; return true; }
            return false;
        };
        for (int attempt = 0; attempt < 3 && !list; attempt++)
        {
            HWND editor = FindEditor(grid);
            if (!editor) { Sleep(300); continue; }
            PostMessageW(editor, WM_KEYDOWN, VK_F4, 0x003E0001);
            PostMessageW(editor, WM_KEYUP, VK_F4, (LPARAM)0xC03E0001);
            Poll(found, 1500);
        }
        if (!list) throw Fail(label + L" did not open a list in ACT. It may open a dialog instead.");
        return list;
    }

    std::vector<wstring> ListItems(HWND list)
    {
        std::vector<wstring> items;
        DWORD_PTR count = 0;
        SendMessageTimeoutW(list, LB_GETCOUNT, 0, 0, SMTO_ABORTIFHUNG, 2000, &count);
        for (int i = 0; i < (int)count; i++)
        {
            DWORD_PTR length = 0;
            SendMessageTimeoutW(list, LB_GETTEXTLEN, i, 0, SMTO_ABORTIFHUNG, 2000, &length);
            std::wstring text((size_t)length + 1, L'\0');
            DWORD_PTR got = 0;
            SendMessageTimeoutW(list, LB_GETTEXT, i, (LPARAM)&text[0], SMTO_ABORTIFHUNG, 2000, &got);
            text.resize((size_t)got);
            items.push_back(Trim(text));
        }
        return items;
    }

    void CloseList(HWND list)
    {
        PostMessageW(list, WM_KEYDOWN, VK_ESCAPE, 0x00010001);
        PostMessageW(list, WM_KEYUP, VK_ESCAPE, (LPARAM)0xC0010001);
        Poll([&] { return !IsWindowVisible(list); }, 1500);
    }

    // Picks an item from a picker field's list, then checks the row shows it.
    void PickFromList(HWND grid, const wstring& group, const wstring& label, const wstring& wanted)
    {
        HWND list = OpenList(grid, group, label);
        auto items = ListItems(list);
        int index = -1;
        for (size_t i = 0; i < items.size(); i++) if (SameText(items[i], wanted)) { index = (int)i; break; }
        if (index < 0)
        {
            CloseList(list);
            wstring all;
            for (size_t i = 0; i < items.size() && i < 60; i++) all += (i ? L"; " : L"") + items[i];
            throw Fail(L"\"" + wanted + L"\" is not one of ACT's choices for " + label + L". Choices: " + all);
        }
        DWORD_PTR result;
        SendMessageTimeoutW(list, LB_SETCURSEL, index, 0, SMTO_ABORTIFHUNG, 2000, &result);
        // A click on the chosen item commits it, as a person's click would.
        RECT item = {};
        SendMessageTimeoutW(list, LB_GETITEMRECT, index, (LPARAM)&item, SMTO_ABORTIFHUNG, 2000, &result);
        MapWindowPoints(list, nullptr, (POINT*)&item, 2);
        PostClick(list, (item.left + item.right) / 2, (item.top + item.bottom) / 2);
        if (!Poll([&] { return !IsWindowVisible(list); }, 2000))
        {
            PostMessageW(list, WM_KEYDOWN, VK_RETURN, 0x001C0001);
            PostMessageW(list, WM_KEYUP, VK_RETURN, (LPARAM)0xC01C0001);
            Poll([&] { return !IsWindowVisible(list); }, 2000);
        }
        wstring after;
        if (!WaitFor([&] { try { after = Value(grid, group, label); } catch (const Error&) { return false; } return SameText(after, wanted); }, 6000))
            throw Fail(label + L" shows " + after + L" in ACT instead of " + wanted + L".");
    }

    // Group and name for Tab/Group/Name when either has a slash (Wrap Around Leantos/Hips, Eave Trim/Gutters):
    // the pair that matches a row in the grid exactly.
    void ResolveField(HWND grid, const wstring& tab, const wstring& field, wstring& group, wstring& name)
    {
        wstring rest = Trim(field.substr(field.find(L'/') + 1));
        wstring heading;
        for (const Acc& row : Rows(grid))
        {
            wstring n = Name(row);
            if (AccRole(row) == 58) { heading = n; continue; }
            if (heading + L"/" + n == rest) { group = heading; name = n; return; }
        }
        // Not showing (a collapsed group): keep the split at the last slash; FindRow opens the group.
        (void)tab;
    }

    void DumpLog()
    {
        std::lock_guard<std::mutex> hold(logLock);
        for (const wstring& line : *Log) Out(L"  log: " + line);
    }
}

int ActFieldsMain(const wstring& command, const Args& args)
{
    ComScope com(COINIT_APARTMENTTHREADED);
    try
    {
        if (command == L"windows")
        {
            for (HWND window : ActWindows()) Out(Format(L"%lld\t", (long long)(INT_PTR)window) + Text(window));
            return 0;
        }
        UseWindow(args);
        if (command == L"fields")
        {
            wstring tab = args.Text(L"Tab", L"all");
            bool expand = SameText(args.Text(L"Expand", L"yes"), L"yes");
            bool known = SameText(tab, L"all");
            for (const wchar_t* t : Tabs)
                if (SameText(tab, L"all") || SameText(tab, t)) { PrintFields(t, expand); known = true; }
            if (!known) PrintFields(tab, expand);  // Any other panel with a field grid, as act.exe panels lists them.
        }
        else if (command == L"set")
        {
            wstring tab, group, name, value = args.Need(L"Value");
            SplitField(args.Need(L"Field"), tab, group, name);
            HWND page;
            HWND grid = FindGrid(tab, page);
            OpenPage(page);
            ResolveField(grid, tab, args.Need(L"Field"), group, name);
            try { SetRow(grid, group, name, value, (int)args.Int(L"Wait", 500, 60000, 8000), SameText(args.Text(L"Again", L"no"), L"yes")); }
            catch (const Error& error)
            {
                // A picker (colors, panels, trims) has a read-only text box: choose from its list instead.
                if (error.message.find(L"is read-only in ACT") == wstring::npos) throw;
                try { PickFromList(grid, group, name, value); }
                catch (const Error& again)
                {
                    if (again.message.find(L"is not one of ACT's choices") != wstring::npos) throw;
                    Note(L"Picking again: " + again.message);  // The first pick after a scroll can miss.
                    Sleep(500);
                    PickFromList(grid, group, name, value);
                }
            }
            CheckReady();
            Out(L"OK " + tab + L"/" + group + L"/" + name + L" = " + Value(grid, group, name));
        }
        else if (command == L"menus") PrintMenus();
        else if (command == L"save") SaveJob(FullPath(args.Need(L"Path")), SameText(args.Text(L"Overwrite", L"no"), L"yes"));
        else if (command == L"show")  // Opens a panel from ACT's Windows menu, such as Openings. Nothing else, so no order or request can be sent.
        {
            wstring clicked;
            ClickMenu(L"Windows", { args.Need(L"Panel") }, clicked);
            Sleep(1500);
            Out(L"SHOWN " + clicked);
        }
        else if (command == L"panels")
        {
            // Each grid with the names of the windows around it; fields -Tab takes any of those names.
            for (HWND grid : Children(top))
            {
                if (Text(grid) != L"PropertyGridView") continue;
                wstring chain;
                for (HWND up = GetParent(grid); up && up != top; up = GetParent(up))
                {
                    wstring name = Text(up);
                    if (!name.empty() && name != L"PropertyGrid") chain += (chain.empty() ? L"" : L" < ") + name;
                }
                Out(chain + (IsWindowVisible(grid) ? L"" : L"  (hidden)"));
            }
        }
        else if (command == L"tools")  // Toolbar buttons (Add Opening, Insulation, Wall Lights...): window, then names.
        {
            for (HWND w : Children(top))
            {
                if (!IsWindowVisible(w)) continue;
                Acc a = FromWindow(w);
                if (!a) continue;
                wstring names;
                for (const Acc& part : Parts(a)) { wstring n; try { n = Name(part); } catch (...) {} if (!n.empty()) names += L" | " + n; }
                if (names.find(L"Insulation") != wstring::npos || names.find(L"Opening") != wstring::npos || args.Has(L"All"))
                    Out(Format(L"%lld ", (long long)(INT_PTR)w) + ClassName(w) + L" \"" + Text(w) + L"\"" + names);
            }
        }
        else if (command == L"tool")  // Presses a model toolbar button (Add Opening, Insulation, Wall Lights), then describes what opened.
        {
            wstring wanted = args.Need(L"Name");
            static const wchar_t* allowed[] = { L"Add Opening", L"Insulation", L"Wall Lights", L"3D", L"Sidewall A", L"Sidewall B", L"Endwall A", L"Endwall B", L"Plan" };
            if (std::none_of(std::begin(allowed), std::end(allowed), [&](const wchar_t* a) { return SameText(wanted, a); }))
                throw Error(L"-Name must be Add Opening, Insulation, Wall Lights, or a view (3D, Sidewall A, ...).", L"ArgumentException");
            if (!IsWindowEnabled(top)) throw Fail(L"ACT has a dialog open already. Run act.exe dialogs.");
            // A posted click on the button's spot in the toolbar window, as act.exe clicks Calculate. ACT stays where it is.
            HWND strip = nullptr;
            long left = 0, topEdge = 0, width = 0, height = 0;
            for (HWND w : Children(top))
            {
                if (!IsWindowVisible(w) || strip) continue;
                Acc a = FromWindow(w);
                if (!a) continue;
                for (const Acc& part : Parts(a))
                {
                    wstring n; try { n = Name(part); } catch (...) {}
                    if (!SameText(n, wanted)) continue;
                    AccLocation(part, left, topEdge, width, height);
                    strip = w;
                    break;
                }
            }
            if (!strip) throw Fail(wanted + L" was not found on ACT's toolbar.");
            RECT area; GetWindowRect(strip, &area);
            if (width <= 0 || left + width / 2 > area.right)
                throw Fail(wanted + L" is hidden in the toolbar's overflow, since the ACT window is too narrow. Make ACT wider (or maximize it), then try again.");
            auto before = VisibleActWindows();
            PostClick(strip, left + width / 2, topEdge + height / 2);
            Poll([&] { return !NewWindows(before).empty(); }, 4000);
            Out(L"PRESSED " + wanted + (NewWindows(before).empty() ? L" (no new window; run act.exe dialogs)" : L""));
        }
        else if (command == L"dialogs")  // Describes ACT's open windows other than the main one: titles, controls, accessible names.
        {
            DWORD owner = ProcessOf(top);
            for (HWND w : TopWindows())
                if (w != top && ProcessOf(w) == owner && IsWindowVisible(w))
                {
                    DescribeWindow(w, 0);
                    for (HWND c : Children(w))
                        if (IsWindowVisible(c)) Out(L"    " + ClassName(c) + Format(L" id=%d \"", GetDlgCtrlID(c)) + Text(c) + L"\"");
                }
        }
        else if (command == L"choices")  // A picker field's choices, one per line. Changes nothing.
        {
            wstring tab, group, name;
            SplitField(args.Need(L"Field"), tab, group, name);
            HWND page; HWND grid = FindGrid(tab, page); OpenPage(page);
            ResolveField(grid, tab, args.Need(L"Field"), group, name);
            HWND list = OpenList(grid, group, name);
            auto items = ListItems(list);
            CloseList(list);
            for (const wstring& item : items) Out(item);
        }
        else if (command == L"calculate")
        {
            CheckEnteredSizes = false;
            wstring price = Calculate(true);
            Unboost(L"calculate done");
            Out((IsPrice(price) ? L"PRICE " : L"SHOWN ") + price);
        }
        else throw Error(L"Unknown command.", L"ArgumentException");
        return 0;
    }
    catch (const Error& error)
    {
        Unboost(L"stopped");
        Out(L"Stopped: " + error.message);
        DumpLog();
        return 1;
    }
}
