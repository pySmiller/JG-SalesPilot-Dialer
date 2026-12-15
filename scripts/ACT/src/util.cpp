// Shared helpers: text, files, output, arguments, COM and GDI+.
#include "act.h"

#include <shlobj.h>
#include <shlwapi.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cwctype>
#include <iostream>

// ---------------------------------------------------------------- errors

wstring SystemMessage(DWORD code)
{
    wchar_t* text = nullptr;
    DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                  nullptr, code, 0, (LPWSTR)&text, 0, nullptr);
    wstring message = length ? Trim(wstring(text, length)) : Format(L"Error 0x%08X", (unsigned)code);
    if (text) LocalFree(text);
    return message;
}

void ThrowHr(HRESULT hr, const wstring& what)
{
    wstring message = SystemMessage((DWORD)hr);
    throw Error(what.empty() ? message : what + L" " + message, L"COMException");
}

// ---------------------------------------------------------------- text

wstring Widen(const std::string& utf8)
{
    if (utf8.empty()) return L"";
    int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
    wstring text(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), &text[0], length);
    return text;
}

std::string Narrow(const wstring& text)
{
    if (text.empty()) return "";
    int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8(length, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), &utf8[0], length, nullptr, nullptr);
    return utf8;
}

static bool IsSpace(wchar_t c) { return std::iswspace(c) != 0; }

wstring Trim(const wstring& text, const wchar_t* chars)
{
    size_t first = text.find_first_not_of(chars);
    if (first == wstring::npos) return L"";
    return text.substr(first, text.find_last_not_of(chars) - first + 1);
}

wstring TrimEnd(const wstring& text, const wchar_t* chars)
{
    size_t last = text.find_last_not_of(chars);
    return last == wstring::npos ? L"" : text.substr(0, last + 1);
}

wstring Squeeze(const wstring& text)
{
    wstring result;
    bool space = false;
    for (wchar_t c : text)
    {
        if (IsSpace(c)) { space = true; continue; }
        if (space) result += L' ';
        space = false;
        result += c;
    }
    if (space) result += L' ';
    return result;
}

wstring Lower(wstring text)
{
    if (!text.empty()) CharLowerBuffW(&text[0], (DWORD)text.size());
    return text;
}

bool SameText(const wstring& a, const wstring& b)
{
    return CompareStringOrdinal(a.data(), (int)a.size(), b.data(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

bool StartsWith(const wstring& text, const wstring& start, bool ignoreCase)
{
    if (text.size() < start.size()) return false;
    wstring head = text.substr(0, start.size());
    return ignoreCase ? SameText(head, start) : head == start;
}

bool EndsWith(const wstring& text, const wstring& end, bool ignoreCase)
{
    if (text.size() < end.size()) return false;
    wstring tail = text.substr(text.size() - end.size());
    return ignoreCase ? SameText(tail, end) : tail == end;
}

wstring Replace(wstring text, const wstring& from, const wstring& to)
{
    if (from.empty()) return text;
    for (size_t at = 0; (at = text.find(from, at)) != wstring::npos; at += to.size()) text.replace(at, from.size(), to);
    return text;
}

wstring Format(const wchar_t* format, ...)
{
    va_list list;
    va_start(list, format);
    wchar_t buffer[2048];
    int length = _vsnwprintf_s(buffer, _countof(buffer), _TRUNCATE, format, list);
    va_end(list);
    return wstring(buffer, length < 0 ? wcslen(buffer) : (size_t)length);
}

static const char* Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

wstring Base64(const Bytes& bytes)
{
    wstring text;
    size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3)
    {
        uint32_t n = (bytes[i] << 16) | (bytes[i + 1] << 8) | bytes[i + 2];
        for (int k = 3; k >= 0; k--) text += (wchar_t)Alphabet[(n >> (6 * k)) & 63];
    }
    if (i + 1 == bytes.size())
    {
        uint32_t n = bytes[i] << 16;
        text += (wchar_t)Alphabet[(n >> 18) & 63];
        text += (wchar_t)Alphabet[(n >> 12) & 63];
        text += L"==";
    }
    else if (i + 2 == bytes.size())
    {
        uint32_t n = (bytes[i] << 16) | (bytes[i + 1] << 8);
        text += (wchar_t)Alphabet[(n >> 18) & 63];
        text += (wchar_t)Alphabet[(n >> 12) & 63];
        text += (wchar_t)Alphabet[(n >> 6) & 63];
        text += L'=';
    }
    return text;
}

Bytes Unbase64(const wstring& text)
{
    Bytes bytes;
    uint32_t buffer = 0;
    int bits = 0;
    for (wchar_t c : text)
    {
        if (c == L'=' || IsSpace(c)) continue;
        const char* at = (c < 128) ? strchr(Alphabet, (char)c) : nullptr;
        if (!at || !*at) throw Error(L"The input is not a valid Base-64 string.", L"FormatException");
        buffer = (buffer << 6) | (uint32_t)(at - Alphabet);
        bits += 6;
        if (bits >= 8) { bits -= 8; bytes.push_back((uint8_t)(buffer >> bits)); }
    }
    return bytes;
}

wstring Now(const wchar_t* pattern)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    wstring result, p = pattern;
    for (size_t i = 0; i < p.size();)
    {
        auto take = [&](const wchar_t* token, int value, int width) {
            size_t n = wcslen(token);
            if (p.compare(i, n, token) != 0) return false;
            result += Format(L"%0*d", width, value);
            i += n;
            return true;
        };
        if (take(L"yyyy", t.wYear, 4) || take(L"MM", t.wMonth, 2) || take(L"dd", t.wDay, 2) || take(L"HH", t.wHour, 2) ||
            take(L"mm", t.wMinute, 2) || take(L"ss", t.wSecond, 2)) continue;
        result += p[i++];
    }
    return result;
}

bool ParseInt(const wstring& text, long long& value)
{
    wstring t = Trim(text);
    if (t.empty()) return false;
    wchar_t* end = nullptr;
    errno = 0;
    value = wcstoll(t.c_str(), &end, 10);
    return errno == 0 && end && *end == 0;
}

bool ParseDouble(const wstring& text, double& value)
{
    wstring t = Trim(text);
    if (t.empty()) return false;
    _locale_t c = _create_locale(LC_NUMERIC, "C");
    wchar_t* end = nullptr;
    value = _wcstod_l(t.c_str(), &end, c);
    _free_locale(c);
    return end && *end == 0;
}

double ToDouble(const wstring& text)
{
    double value = 0;
    return ParseDouble(text, value) ? value : 0;
}

int RoundEven(double value) { return (int)std::nearbyint(value); }

// ---------------------------------------------------------------- output

static void Write(DWORD which, const wstring& line)
{
    HANDLE handle = GetStdHandle(which);
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) return;
    wstring text = line + L"\r\n";
    DWORD mode, written;
    if (GetConsoleMode(handle, &mode)) { WriteConsoleW(handle, text.data(), (DWORD)text.size(), &written, nullptr); return; }
    std::string utf8 = Narrow(text);
    WriteFile(handle, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
    FlushFileBuffers(handle);
}

void Out(const wstring& line) { Write(STD_OUTPUT_HANDLE, line); }
void ErrOut(const wstring& line) { Write(STD_ERROR_HANDLE, line); }

bool ReadLine(wstring& line)
{
    HANDLE handle = GetStdHandle(STD_INPUT_HANDLE);
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) return false;
    DWORD mode;
    if (GetConsoleMode(handle, &mode))
    {
        std::wstring typed;
        if (!std::getline(std::wcin, typed)) return false;
        line = TrimEnd(typed, L"\r");
        return true;
    }
    std::string bytes;
    char c;
    DWORD read = 0;
    bool any = false;
    while (ReadFile(handle, &c, 1, &read, nullptr) && read == 1)
    {
        any = true;
        if (c == '\n') break;
        bytes += c;
    }
    if (!any) return false;
    if (!bytes.empty() && bytes.back() == '\r') bytes.pop_back();
    line = Widen(bytes);
    return true;
}

// ---------------------------------------------------------------- files

bool PathExists(const wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool FileExists(const wstring& path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const wstring& path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool FileTime(const wstring& path, long long& size, FILETIME& written)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    size = ((long long)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    written = data.ftLastWriteTime;
    return true;
}

long long FileSize(const wstring& path)
{
    long long size;
    FILETIME written;
    return FileTime(path, size, written) ? size : -1;
}

wstring Combine(const wstring& a, const wstring& b)
{
    if (a.empty()) return b;
    if (b.size() > 1 && (b[1] == L':' || (b[0] == L'\\' && b[1] == L'\\'))) return b;
    if (a.back() == L'\\' || a.back() == L'/') return a + b;
    return a + L"\\" + b;
}

wstring FileName(const wstring& path)
{
    size_t slash = path.find_last_of(L"\\/:");
    return slash == wstring::npos ? path : path.substr(slash + 1);
}

wstring BaseName(const wstring& path)
{
    wstring name = FileName(path);
    size_t dot = name.find_last_of(L'.');
    return dot == wstring::npos ? name : name.substr(0, dot);
}

wstring DirName(const wstring& path)
{
    size_t slash = path.find_last_of(L"\\/");
    return slash == wstring::npos ? L"" : path.substr(0, slash);
}

wstring ChangeExtension(const wstring& path, const wstring& extension)
{
    size_t slash = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    wstring stem = (dot != wstring::npos && (slash == wstring::npos || dot > slash)) ? path.substr(0, dot) : path;
    return stem + extension;
}

wstring FullPath(const wstring& path)
{
    wchar_t buffer[MAX_PATH * 4];
    DWORD length = GetFullPathNameW(path.c_str(), _countof(buffer), buffer, nullptr);
    return length && length < _countof(buffer) ? wstring(buffer, length) : path;
}

void MakeDirs(const wstring& path)
{
    wstring full = FullPath(path);
    if (DirExists(full)) return;
    int result = SHCreateDirectoryExW(nullptr, full.c_str(), nullptr);
    if (result != ERROR_SUCCESS && result != ERROR_ALREADY_EXISTS && result != ERROR_FILE_EXISTS)
        throw Error(L"Could not create " + full + L". " + SystemMessage(result), L"IOException");
}

Bytes ReadFileBytes(const wstring& path, DWORD share)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        DWORD code = GetLastError();
        throw Error(L"Could not open " + path + L". " + SystemMessage(code), L"IOException");
    }
    LARGE_INTEGER size;
    GetFileSizeEx(file, &size);
    Bytes bytes((size_t)size.QuadPart);
    DWORD read = 0;
    size_t done = 0;
    while (done < bytes.size() && ReadFile(file, bytes.data() + done, (DWORD)std::min<size_t>(bytes.size() - done, 1 << 24), &read, nullptr) && read)
        done += read;
    CloseHandle(file);
    if (done != bytes.size()) throw Error(L"Could not read " + path + L".", L"IOException");
    return bytes;
}

void WriteFileBytes(const wstring& path, const Bytes& bytes)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        DWORD code = GetLastError();
        throw Error(L"Could not write " + path + L". " + SystemMessage(code), L"IOException");
    }
    DWORD written = 0;
    BOOL ok = bytes.empty() || WriteFile(file, bytes.data(), (DWORD)bytes.size(), &written, nullptr);
    CloseHandle(file);
    if (!ok || written != bytes.size()) throw Error(L"Could not write " + path + L".", L"IOException");
}

void AppendUtf8Lines(const wstring& path, const std::vector<wstring>& lines)
{
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw Error(L"Could not open " + path + L".", L"IOException");
    std::string text;
    for (const wstring& line : lines) text += Narrow(line) + "\r\n";
    DWORD written;
    WriteFile(file, text.data(), (DWORD)text.size(), &written, nullptr);
    CloseHandle(file);
}

wstring ExePath()
{
    wchar_t buffer[MAX_PATH * 4];
    DWORD length = GetModuleFileNameW(nullptr, buffer, _countof(buffer));
    return wstring(buffer, length);
}

wstring ExeDir() { return DirName(ExePath()); }

wstring LocalAppData()
{
    wchar_t buffer[MAX_PATH * 2];
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, _countof(buffer));
    if (length && length < _countof(buffer)) return wstring(buffer, length);
    PWSTR path = nullptr;
    wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path))) result = path;
    CoTaskMemFree(path);
    return result;
}

wstring Desktop()
{
    PWSTR path = nullptr;
    wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &path))) result = path;
    CoTaskMemFree(path);
    return result;
}

wstring Documents()
{
    PWSTR path = nullptr;
    wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &path))) result = path;
    CoTaskMemFree(path);
    return result;
}

// ---------------------------------------------------------------- arguments

Args::Args(int count, wchar_t** items, int first)
{
    for (int i = first; i < count; i++)
    {
        wstring name = items[i];
        if (name.size() < 2 || (name[0] != L'-' && name[0] != L'/')) throw Error(L"Unexpected argument: " + name, L"ArgumentException");
        name = Lower(name.substr(name[1] == L'-' ? 2 : 1));
        size_t colon = name.find(L':');
        if (colon != wstring::npos) { values[name.substr(0, colon)] = wstring(items[i]).substr(wstring(items[i]).find(L':') + 1); continue; }
        if (i + 1 >= count) throw Error(L"Missing a value for -" + name + L".", L"ArgumentException");
        values[name] = items[++i];
    }
}

bool Args::Has(const wstring& name) const { return values.count(Lower(name)) > 0; }

wstring Args::Text(const wstring& name, const wstring& fallback) const
{
    auto found = values.find(Lower(name));
    return found == values.end() ? fallback : found->second;
}

wstring Args::Need(const wstring& name) const
{
    if (!Has(name)) throw Error(L"Missing the mandatory parameter -" + name + L".", L"ArgumentException");
    return Text(name);
}

long long Args::Int(const wstring& name, long long low, long long high, std::optional<long long> fallback) const
{
    if (!Has(name))
    {
        if (fallback) return *fallback;
        throw Error(L"Missing the mandatory parameter -" + name + L".", L"ArgumentException");
    }
    long long value;
    double number;
    if (!ParseInt(Text(name), value))
    {
        if (!ParseDouble(Text(name), number)) throw Error(L"-" + name + L" is not a number: " + Text(name), L"ArgumentException");
        value = (long long)std::nearbyint(number);
    }
    if (value < low || value > high)
        throw Error(Format(L"-%s %lld is outside the range %lld to %lld.", name.c_str(), value, low, high), L"ArgumentException");
    return value;
}

// ---------------------------------------------------------------- COM

long Var::AsInt() const
{
    VARIANT copy;
    VariantInit(&copy);
    if (FAILED(VariantChangeType(&copy, &v, 0, VT_I4))) return 0;
    return copy.lVal;
}

double Var::AsDouble() const
{
    VARIANT copy;
    VariantInit(&copy);
    if (FAILED(VariantChangeType(&copy, &v, 0, VT_R8))) return 0;
    return copy.dblVal;
}

bool Var::AsBool() const
{
    VARIANT copy;
    VariantInit(&copy);
    if (FAILED(VariantChangeType(&copy, &v, 0, VT_BOOL))) return false;
    return copy.boolVal != VARIANT_FALSE;
}

wstring Var::AsString() const
{
    if (v.vt == VT_BSTR) return v.bstrVal ? wstring(v.bstrVal, SysStringLen(v.bstrVal)) : L"";
    if (v.vt == VT_EMPTY || v.vt == VT_NULL) return L"";
    VARIANT copy;
    VariantInit(&copy);
    if (FAILED(VariantChangeType(&copy, &v, 0, VT_BSTR))) return L"";
    wstring text = copy.bstrVal ? wstring(copy.bstrVal, SysStringLen(copy.bstrVal)) : L"";
    VariantClear(&copy);
    return text;
}

ComPtr<IDispatch> Var::AsDispatch() const
{
    ComPtr<IDispatch> result;
    if ((v.vt == VT_DISPATCH || v.vt == VT_UNKNOWN) && v.punkVal) v.punkVal->QueryInterface(IID_PPV_ARGS(&result));
    return result;
}

Var Disp::Invoke(const wchar_t* name, WORD flags, std::vector<Var> args) const
{
    if (!p) throw Error(wstring(L"You cannot call a method on a null-valued expression: ") + name, L"RuntimeException");
    DISPID id;
    LPOLESTR names[] = { const_cast<LPOLESTR>(name) };
    Check(p->GetIDsOfNames(IID_NULL, names, 1, LOCALE_USER_DEFAULT, &id), (wstring(L"No member ") + name + L".").c_str());
    std::vector<VARIANT> reversed;
    for (auto at = args.rbegin(); at != args.rend(); ++at) reversed.push_back(at->v);
    DISPPARAMS params = { reversed.empty() ? nullptr : reversed.data(), nullptr, (UINT)reversed.size(), 0 };
    DISPID put = DISPID_PROPERTYPUT;
    if (flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF)) { params.rgdispidNamedArgs = &put; params.cNamedArgs = 1; }
    Var result;
    EXCEPINFO problem = {};
    UINT bad = 0;
    HRESULT hr = p->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &params, &result.v, &problem, &bad);
    if (FAILED(hr))
    {
        wstring detail = problem.bstrDescription ? wstring(problem.bstrDescription) : SystemMessage((DWORD)hr);
        if (problem.bstrDescription) SysFreeString(problem.bstrDescription);
        if (problem.bstrSource) SysFreeString(problem.bstrSource);
        if (problem.bstrHelpFile) SysFreeString(problem.bstrHelpFile);
        throw Error(wstring(name) + L": " + Trim(detail), L"COMException");
    }
    return result;
}

void Disp::Put(const wchar_t* name, const Var& value) const { Invoke(name, DISPATCH_PROPERTYPUT, { value }); }

Disp CreateObject(const wchar_t* progId, DWORD context)
{
    CLSID id;
    Check(CLSIDFromProgID(progId, &id), (wstring(L"Could not find ") + progId + L".").c_str());
    ComPtr<IDispatch> object;
    Check(CoCreateInstance(id, nullptr, context, IID_PPV_ARGS(&object)), (wstring(L"Could not start ") + progId + L".").c_str());
    return Disp(object);
}

// ---------------------------------------------------------------- GDI+

GdiplusScope::GdiplusScope()
{
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);
}

GdiplusScope::~GdiplusScope() { if (token) Gdiplus::GdiplusShutdown(token); }

std::unique_ptr<Picture> LoadPicture(ComPtr<IStream> stream)
{
    auto picture = std::make_unique<Picture>();
    picture->stream = stream;
    picture->image.reset(Gdiplus::Image::FromStream(stream.Get()));
    if (!picture->image || picture->image->GetLastStatus() != Gdiplus::Ok) throw Error(L"Parameter is not valid.", L"ArgumentException");
    return picture;
}

std::unique_ptr<Picture> LoadPicture(const Bytes& bytes)
{
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(bytes.empty() ? nullptr : bytes.data(), (UINT)bytes.size()));
    if (!stream) throw Error(L"Out of memory.", L"OutOfMemoryException");
    return LoadPicture(stream);
}

void SavePng(Gdiplus::Image& image, const wstring& path)
{
    UINT count = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&count, &size);
    std::vector<uint8_t> buffer(size);
    auto codecs = (Gdiplus::ImageCodecInfo*)buffer.data();
    Gdiplus::GetImageEncoders(count, size, codecs);
    for (UINT i = 0; i < count; i++)
        if (wcscmp(codecs[i].MimeType, L"image/png") == 0)
        {
            if (image.Save(path.c_str(), &codecs[i].Clsid, nullptr) != Gdiplus::Ok)
                throw Error(L"A generic error occurred in GDI+ saving " + path + L".", L"ExternalException");
            return;
        }
    throw Error(L"Windows has no PNG encoder.", L"ExternalException");
}
