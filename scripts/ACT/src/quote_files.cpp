// File names, folders, clipboard, Word and PDF: Get-QuoteName, Get-QuoteFolder, Copy-Png, Show-Folder,
// Close-QuoteWindow, Save-QuotePdf and Save-PdfPng. Also main.
#include "act.h"

#include <shellapi.h>
#include <shcore.h>
#include <shlwapi.h>
#include <algorithm>
#include <climits>
#include <regex>
#include <thread>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Data.Pdf.h>

using namespace Gdiplus;

wstring DefaultQuoteLabel(const wstring& model)
{
    wstring kind = Lower(Trim(model));
    if (kind == L"cc") return L"McCain Foods - Bldg 02 of 06";
    if (kind == L"carport") return L"McCain Foods - Bldg 04 of 06";
    return L"McCain Foods - Bldg 05 of 06";
}

namespace
{
    // The building numbers already used by quote files in a folder, as in "Bldg 02 of 06", for the given total.
    void TakenBuildings(const wstring& folder, int total, std::vector<bool>& taken)
    {
        static const std::wregex bldg(L"\\bBldg\\s+0*(\\d+)\\s+of\\s+0*(\\d+)\\b", std::regex::icase);
        WIN32_FIND_DATAW found;
        HANDLE search = FindFirstFileW(Combine(folder, L"*").c_str(), &found);
        if (search == INVALID_HANDLE_VALUE) return;
        do
        {
            if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            wstring file = found.cFileName;
            if (!EndsWith(file, L".pdf", true) && !EndsWith(file, L".png", true) && !EndsWith(file, L".docx", true)) continue;
            std::wsmatch m;
            if (!std::regex_search(file, m, bldg) || _wtoi(m[2].str().c_str()) != total) continue;
            int number = _wtoi(m[1].str().c_str());
            if (number >= 1 && number <= total) taken[number] = true;
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }

    // When a label such as "McCain Foods - Bldg 02 of 06" names a building number already used in the folder,
    // switches to the lowest free one. Keeps the label as it is when every number is used.
    wstring FreeBuildingLabel(const wstring& label, const wstring& folder, const wstring& pictures)
    {
        static const std::wregex bldg(L"(\\bBldg\\s+)(\\d+)(\\s+of\\s+)(\\d+)\\b", std::regex::icase);
        std::wsmatch m;
        if (!std::regex_search(label, m, bldg)) return label;
        int number = _wtoi(m[2].str().c_str()), total = _wtoi(m[4].str().c_str());
        if (total < 1 || total > 999) return label;
        std::vector<bool> taken(total + 1, false);
        TakenBuildings(folder, total, taken);
        if (!SameText(folder, pictures)) TakenBuildings(pictures, total, taken);
        if (number >= 1 && number <= total && !taken[number]) return label;
        for (int free = 1; free <= total; free++)
        {
            if (taken[free]) continue;
            size_t width = m[2].length();
            wstring digits = std::to_wstring(free);
            if (digits.size() < width) digits.insert(0, width - digits.size(), L'0');
            return m.prefix().str() + m[1].str() + digits + m[3].str() + m[4].str() + m.suffix().str();
        }
        return label;
    }
}

// The name for a quote's files, such as: 60x120x20 M-Model McCain Foods - Bldg 05 of 06. When that building number
// is already used by a quote in the folder, picks the lowest free one. Adds (2), (3) when the whole name is taken.
wstring GetQuoteName(int width, int length, int height, const wstring& model, const wstring& labelText, const wstring& folder, const wstring& pictures)
{
    wstring label = FreeBuildingLabel(labelText, folder, pictures);
    wstring size;
    for (int inches : { width, length, height })
    {
        if (!size.empty()) size += L"x";
        size += std::to_wstring(inches / 12);
        if (inches % 12) size += L"'" + std::to_wstring(inches % 12);
    }
    wstring base;
    for (const wstring& part : { size, model, label })
        if (!Trim(part).empty()) base += (base.empty() ? L"" : L" ") + part;
    base = Squeeze(base);
    if (base.size() > 110) base = base.substr(0, 110);
    base = Trim(base, L" .");
    wstring name = base;
    for (int n = 2; PathExists(Combine(folder, name + L".docx")) || PathExists(Combine(folder, name + L".pdf")) ||
                    PathExists(Combine(pictures, name + L".png")) || PathExists(Combine(pictures, name + L" - Views.png")); n++)
        name = base + Format(L" (%d)", n);
    return name;
}

// Makes the customer's folder under Quotes and returns its path.
wstring GetQuoteFolder(const wstring& actName, const wstring& quotes)
{
    static const std::wregex code(L"\\s*\\([A-Z]{2,6}[0-9]{6,}\\)\\s*$", std::regex::icase);
    static const std::wregex reserved(L"^(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])(\\..*)?$", std::regex::icase);
    wstring customer = std::regex_replace(actName, code, L"");
    for (wchar_t& c : customer)
        if (c < 32 || wcschr(L"\"<>|:*?\\/", c)) c = L' ';
    customer = Trim(Squeeze(customer), L" .");
    if (customer.size() > 60) customer = Trim(customer.substr(0, 60), L" .");
    if (customer.empty()) customer = L"No customer name";
    if (std::regex_match(customer, reserved)) customer = L"_" + customer;
    wstring path = Combine(quotes, customer);
    MakeDirs(path);
    return path;
}

// Puts a PNG on the clipboard as a picture, ready to paste. It stays there after this ends.
void CopyPng(const wstring& png)
{
    GdiplusScope gdiplus;
    Bytes bytes = ReadFileBytes(png);
    auto picture = LoadPicture(bytes);
    Bitmap* bitmap = static_cast<Bitmap*>(picture->image.get());
    UINT w = bitmap->GetWidth(), h = bitmap->GetHeight();
    BitmapData data;
    Rect all(0, 0, (INT)w, (INT)h);
    if (bitmap->LockBits(&all, ImageLockModeRead, PixelFormat24bppRGB, &data) != Ok) throw Error(L"The picture could not be read.");
    UINT stride = (w * 3 + 3) & ~3u;
    HGLOBAL dib = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + (SIZE_T)stride * h);
    auto header = (BITMAPINFOHEADER*)GlobalLock(dib);
    *header = { sizeof(BITMAPINFOHEADER), (LONG)w, (LONG)h, 1, 24, BI_RGB, stride * h };
    auto rows = (uint8_t*)(header + 1);
    for (UINT y = 0; y < h; y++) memcpy(rows + (size_t)(h - 1 - y) * stride, (uint8_t*)data.Scan0 + (size_t)y * data.Stride, w * 3);
    GlobalUnlock(dib);
    bitmap->UnlockBits(&data);
    HGLOBAL pngData = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    memcpy(GlobalLock(pngData), bytes.data(), bytes.size());
    GlobalUnlock(pngData);
    HWND owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    bool open = false;
    for (int attempt = 0; attempt <= 10 && !(open = OpenClipboard(owner) != FALSE); attempt++) Sleep(200);  // Another program may have it open.
    if (!open) { GlobalFree(dib); GlobalFree(pngData); DestroyWindow(owner); throw Error(L"Requested Clipboard operation did not succeed.", L"ExternalException"); }
    EmptyClipboard();
    bool ok = SetClipboardData(RegisterClipboardFormatW(L"PNG"), pngData) != nullptr;
    if (!ok) GlobalFree(pngData);
    if (!SetClipboardData(CF_DIB, dib)) { GlobalFree(dib); ok = false; }
    CloseClipboard();
    DestroyWindow(owner);
    if (!ok) throw Error(L"Requested Clipboard operation did not succeed.", L"ExternalException");
}

// Opens a folder in File Explorer, unless a window already shows it.
wstring ShowFolder(const wstring& path)
{
    ComScope com(COINIT_APARTMENTTHREADED);
    wstring wanted = TrimEnd(FullPath(path), L"\\");
    Disp shell = CreateObject(L"Shell.Application");
    Disp windows = shell.Obj(L"Windows");
    long count = windows.Get(L"Count").AsInt();
    for (long i = 0; i < count; i++)
    {
        try
        {
            Disp window = windows.Obj(L"Item", { Var::Int(i) });
            wstring shown = window.Obj(L"Document").Obj(L"Folder").Obj(L"Self").Get(L"Path").AsString();
            if (SameText(TrimEnd(shown, L"\\"), wanted)) return L"already open";
        }
        catch (const Error&) {}  // Not a folder window.
    }
    ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"\"" + wanted + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    return L"opened";
}

// ---------------------------------------------------------------- Close-QuoteWindow

namespace
{
    BOOL CALLBACK WordWindow(HWND window, LPARAM list)
    {
        wchar_t kind[64] = {};
        GetClassNameW(window, kind, 64);
        if (wcscmp(kind, L"OpusApp") == 0 && IsWindowVisible(window))
        {
            wchar_t title[512] = {};
            GetWindowTextW(window, title, 512);
            ((std::vector<std::pair<HWND, wstring>>*)list)->emplace_back(window, title);
        }
        return TRUE;
    }

    bool QuoteTitle(const wstring& title, const wstring& name)
    {
        if (!StartsWith(title, name, true)) return false;
        wstring rest = title.substr(name.size());
        if (StartsWith(rest, L".docx", true)) rest = rest.substr(5);
        static const std::wregex dash(L"^\\s+-\\s");
        return std::regex_search(rest, dash);
    }
}

// Waits for the Word window showing one quote, closes it, and returns whether it was seen and is gone.
bool CloseQuoteWindow(const wstring& name, int seconds)
{
    Stopwatch clock;
    bool seen = false;
    while (clock.Ms() < seconds * 1000LL)
    {
        std::vector<std::pair<HWND, wstring>> all;
        EnumWindows(WordWindow, (LPARAM)&all);
        bool any = false;
        for (auto& w : all)
            if (QuoteTitle(w.second, name)) { any = seen = true; PostMessageW(w.first, WM_CLOSE, 0, 0); }  // Word may ignore it while loading.
        if (!any && seen) return true;
        Sleep(250);
    }
    return false;
}

// ---------------------------------------------------------------- Save-PdfPng

// Saves every page of a PDF as one tall PNG, using Windows' own PDF reader.
wstring SavePdfPng(const wstring& pdf, const wstring& png, int pageWidth)
{
    wstring result, problem;
    // The WinRT calls wait, which is only allowed off a single-threaded apartment.
    std::thread([&] {
        try
        {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            GdiplusScope gdiplus;
            using namespace winrt::Windows;
            auto wait = [](auto operation, const wchar_t* why) {
                if (operation.wait_for(std::chrono::seconds(30)) != Foundation::AsyncStatus::Completed) throw Error(why);
                return operation.GetResults();
            };
            auto file = wait(Storage::StorageFile::GetFileFromPathAsync(FullPath(pdf)), L"Windows took too long to read the PDF.");
            auto document = wait(Data::Pdf::PdfDocument::LoadFromFileAsync(file), L"Windows took too long to read the PDF.");
            std::vector<std::unique_ptr<Picture>> pages;
            for (uint32_t i = 0; i < document.PageCount(); i++)
            {
                auto page = document.GetPage(i);
                Storage::Streams::InMemoryRandomAccessStream stream;
                Data::Pdf::PdfPageRenderOptions options;
                options.DestinationWidth(pageWidth);
                auto render = page.RenderToStreamAsync(stream, options);
                if (render.wait_for(std::chrono::seconds(30)) != Foundation::AsyncStatus::Completed) throw Error(L"Windows took too long to draw the PDF.");
                stream.Seek(0);
                ComPtr<IStream> classic;
                Check(CreateStreamOverRandomAccessStream(winrt::get_unknown(stream), IID_PPV_ARGS(&classic)));
                pages.push_back(LoadPicture(classic));
                page.Close();
            }
            UINT height = 0;
            for (auto& p : pages) height += p->image->GetHeight();
            wstring temporary = png + L".tmp";
            {
                Bitmap canvas(pageWidth, (INT)height, PixelFormat32bppARGB);
                {
                    Graphics g(&canvas);
                    g.Clear(Color::White);
                    INT y = 0;
                    for (auto& p : pages) { g.DrawImage(p->image.get(), 0, y, (INT)p->image->GetWidth(), (INT)p->image->GetHeight()); y += p->image->GetHeight(); }
                }
                SavePng(canvas, temporary);
            }
            if (!MoveFileExW(temporary.c_str(), png.c_str(), MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(temporary.c_str()); throw Error(SystemMessage(GetLastError())); }
            result = Format(L"%d pages, %d x %u", (int)pages.size(), pageWidth, height);
        }
        catch (const Error& e) { problem = e.message; }
        catch (const winrt::hresult_error& e) { problem = e.message().c_str(); }
        catch (...) { problem = L"The PDF could not be drawn."; }
    }).join();
    if (!problem.empty()) throw Error(problem);
    return result;
}

// ---------------------------------------------------------------- Save-QuotePdf

namespace
{
    // Draws Word's own pages into one tall PNG. Drawn double size and then halved, since Word's text is rough otherwise.
    void SaveWordPng(const Disp& document, const wstring& path)
    {
        Disp active = document.Obj(L"ActiveWindow");
        active.Obj(L"View").Put(L"Type", Var::Int(3));  // Print layout, where pages can be read.
        document.Call(L"Repaginate");
        Disp pages = active.Obj(L"Panes").Obj(L"Item", { Var::Int(1) }).Obj(L"Pages");
        long count = pages.Get(L"Count").AsInt();
        if (count < 1) throw Error(L"Word has no pages to draw.");
        Disp setup = document.Obj(L"PageSetup");
        const int width = 1632;
        int height = RoundEven(width * setup.Get(L"PageHeight").AsDouble() / setup.Get(L"PageWidth").AsDouble());
        Bitmap canvas(width, height * count, PixelFormat32bppARGB);
        {
            Graphics all(&canvas);
            all.Clear(Color::White);
            all.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            all.SetPixelOffsetMode(PixelOffsetModeHighQuality);
            for (long i = 1; i <= count; i++)
            {
                Var bits = pages.Obj(L"Item", { Var::Int(i) }).Get(L"EnhMetaFileBits");
                if (!(bits.v.vt & VT_ARRAY)) throw Error(L"Word gave no page drawing.");
                SAFEARRAY* array = bits.v.parray;
                void* raw;
                SafeArrayAccessData(array, &raw);
                Bytes bytes((uint8_t*)raw, (uint8_t*)raw + array->rgsabound[0].cElements);
                SafeArrayUnaccessData(array);
                ComPtr<IStream> stream;
                stream.Attach(SHCreateMemStream(bytes.data(), (UINT)bytes.size()));
                Metafile drawing(stream.Get());
                Bitmap large(width * 2, height * 2, PixelFormat32bppARGB);
                {
                    Graphics page(&large);
                    page.Clear(Color::White);
                    page.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                    page.DrawImage(&drawing, 0, 0, (INT)large.GetWidth(), (INT)large.GetHeight());
                }
                all.DrawImage(&large, 0, (INT)((i - 1) * height), width, height);
            }
        }
        SavePng(canvas, path);
    }

    BOOL CALLBACK MainWindowOf(HWND window, LPARAM state)
    {
        auto s = (std::pair<DWORD, bool>*)state;
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        if (process == s->first && IsWindowVisible(window) && !GetWindow(window, GW_OWNER)) { s->second = true; return FALSE; }
        return TRUE;
    }
}

// Saves a full-page PNG and a PDF of a quote .docx, using a hidden Word of its own. Never overwrites a file.
// Original is the file ACT saved and opened in Word: that window is closed, then the file is deleted.
int SaveQuotePdf(const wstring& docx, const wstring& pdf, const wstring& original)
{
    ComScope com(COINIT_APARTMENTTHREADED);
    GdiplusScope gdiplus;
    if (!original.empty() && CloseQuoteWindow(BaseName(original), 25))
    {
        // Never delete it unless Word opened and closed it, or Word would say the file is missing.
        for (int attempt = 0; attempt < 20 && PathExists(original) && PathExists(docx); attempt++)
            if (!DeleteFileW(original.c_str())) Sleep(500);
    }
    // The full page. The building picture ends in - Views.
    wstring png = Combine(DirName(pdf), BaseName(pdf) + L".png");
    Disp word, document;
    HANDLE process = nullptr;
    bool ours = false;
    try
    {
        if (PathExists(pdf)) throw Error(L"The PDF already exists.");
        word = CreateObject(L"Word.Application", CLSCTX_LOCAL_SERVER);
        word.Put(L"Visible", Var::Bool(false));
        word.Put(L"DisplayAlerts", Var::Int(0));
        word.Put(L"AutomationSecurity", Var::Int(3));  // Never run macros.
        // Read-only, not added to recent files.
        document = word.Obj(L"Documents").Obj(L"Open", { Var::Str(docx), Var::Bool(false), Var::Bool(true), Var::Bool(false) });
        DWORD id = 0;
        GetWindowThreadProcessId((HWND)(INT_PTR)document.Obj(L"ActiveWindow").Get(L"Hwnd").AsInt(), &id);
        if (id) process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
        document.Call(L"ExportAsFixedFormat", { Var::Str(pdf), Var::Int(17) });
        if (!PathExists(png))
        {
            try { SaveWordPng(document, png); }
            catch (const Error&) { DeleteFileW(png.c_str()); }  // Usually drawn already. Falls back to the PDF below.
        }
    }
    catch (const Error& error) { ErrOut(error.message); }
    if (document) { try { document.Call(L"Close", { Var::Int(0) }); } catch (const Error&) {} }
    if (word)
    {
        try { ours = !word.Get(L"Visible").AsBool() && word.Obj(L"Documents").Get(L"Count").AsInt() == 0; } catch (const Error&) {}
        if (ours) { try { word.Call(L"Quit", { Var::Int(0) }); } catch (const Error&) {} }
    }
    document = Disp();
    word = Disp();
    // Only a Word that is still hidden and empty, so one Jeff is using is never closed.
    if (process)
    {
        if (ours && WaitForSingleObject(process, 8000) != WAIT_OBJECT_0)
        {
            wchar_t image[MAX_PATH] = {};
            DWORD size = MAX_PATH;
            std::pair<DWORD, bool> state(GetProcessId(process), false);
            EnumWindows(MainWindowOf, (LPARAM)&state);
            if (QueryFullProcessImageNameW(process, 0, image, &size) && SameText(FileName(image), L"WINWORD.EXE") && !state.second)
                TerminateProcess(process, 1);
        }
        CloseHandle(process);
    }
    // The Word file was only the source. Keep it beside the picture if there is no PDF.
    bool made = FileSize(pdf) > 0;
    for (int attempt = 0; attempt < 20 && PathExists(docx); attempt++)
    {
        BOOL done = made ? DeleteFileW(docx.c_str()) : MoveFileW(docx.c_str(), ChangeExtension(pdf, L".docx").c_str());
        if (!done) Sleep(500);
    }
    if (!made) return 1;
    if (!PathExists(png))
    {
        try { SavePdfPng(pdf, png, 1632); }
        catch (const Error& error) { ErrOut(error.message); return 1; }
    }
    return 0;
}

// ---------------------------------------------------------------- main

namespace
{
    void Usage()
    {
        ErrOut(L"act.exe <command> -Name value ...\n"
               L"  size       -Window -Width -Length -Height [-Wind -Snow -Customer -Sticker -Model]  (was Set-ActSize.ps1)\n"
               L"  windows                                      (lists open ACT jobs: window number, title)\n"
               L"  fields     [-Window -Tab Customer|Engineering|Sheeting|Building|all -Expand yes|no]\n"
               L"  set        [-Window] -Field Tab/Group/Name -Value text [-Wait ms -Again yes]\n"
               L"  choices    [-Window] -Field Tab/Group/Name   (a picker field's choices, one per line)\n"
               L"  calculate  [-Window]                         (clicks Calculate, prints PRICE)\n"
               L"  menus      [-Window]                         (lists ACT's menu items)\n"
               L"  panels     [-Window]                         (lists the field grids, for fields -Tab)\n"
               L"  show       [-Window] -Panel name             (opens a panel from ACT's Windows menu)\n"
               L"  save       [-Window] -Path file.acte [-Overwrite yes]  (File > Save As; never overwrites unless asked)\n"
               L"  price      -Docx -Price -Factor              (Set-QuotePrice.ps1)\n"
               L"  picture    -Docx -Out [-Thumb]               (Get-QuotePicture.ps1)\n"
               L"  page       -Docx -Out                        (Get-QuotePage.ps1)\n"
               L"  pdf        -Docx -Pdf [-Original]            (Save-QuotePdf.ps1)\n"
               L"  pdfpng     -Pdf -Png [-PageWidth]            (Save-PdfPng.ps1)\n"
               L"  name       -Width -Length -Height -Folder -Pictures [-Model -Label]  (Get-QuoteName.ps1)\n"
               L"  folder     -Quotes [-ActName]                (Get-QuoteFolder.ps1)\n"
               L"  copypng    -Png                              (Copy-Png.ps1)\n"
               L"  showfolder -Path                             (Show-Folder.ps1)\n"
               L"  closeword  -Name -Seconds                    (Close-QuoteWindow.ps1)");
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2) { Usage(); return 2; }
    wstring command = Lower(argv[1]);
    try
    {
        Args a(argc, argv, 2);
        if (command == L"size") return SetActSizeMain(a);
        if (command == L"windows" || command == L"fields" || command == L"set" || command == L"calculate" ||
            command == L"menus" || command == L"choices" || command == L"tools" || command == L"tool" || command == L"dialogs" || command == L"panels" || command == L"show" || command == L"save") return ActFieldsMain(command, a);
        ComScope com(COINIT_APARTMENTTHREADED);
        GdiplusScope gdiplus;
        if (command == L"price") Out(SetQuotePrice(a.Need(L"Docx"), a.Need(L"Price"), a.Need(L"Factor")));
        else if (command == L"picture") Out(std::to_wstring(GetQuotePicture(a.Need(L"Docx"), a.Need(L"Out"), a.Text(L"Thumb"))));
        else if (command == L"page") GetQuotePage(a.Need(L"Docx"), a.Need(L"Out"));
        else if (command == L"pdf") return SaveQuotePdf(a.Need(L"Docx"), a.Need(L"Pdf"), a.Text(L"Original"));
        else if (command == L"pdfpng") Out(SavePdfPng(a.Need(L"Pdf"), a.Need(L"Png"), (int)a.Int(L"PageWidth", 400, 4000, 1632)));
        else if (command == L"name")
        {
            wstring model = a.Text(L"Model");
            Out(GetQuoteName((int)a.Int(L"Width", INT_MIN, INT_MAX), (int)a.Int(L"Length", INT_MIN, INT_MAX), (int)a.Int(L"Height", INT_MIN, INT_MAX),
                             model, a.Text(L"Label", DefaultQuoteLabel(model)), a.Need(L"Folder"), a.Need(L"Pictures")));
        }
        else if (command == L"folder") Out(GetQuoteFolder(a.Text(L"ActName"), a.Need(L"Quotes")));
        else if (command == L"copypng") CopyPng(a.Need(L"Png"));
        else if (command == L"showfolder") Out(ShowFolder(a.Need(L"Path")));
        else if (command == L"closeword") Out(CloseQuoteWindow(a.Need(L"Name"), (int)a.Int(L"Seconds", 0, 3600)) ? L"True" : L"False");
        else { Usage(); return 2; }
        return 0;
    }
    catch (const Error& error) { ErrOut(error.message); return 1; }
    catch (const std::exception& error) { ErrOut(Widen(error.what())); return 1; }
}
