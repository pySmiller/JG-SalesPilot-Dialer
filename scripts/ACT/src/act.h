// act.exe: the ACT Dimensions quote helpers, formerly scripts\ACT\*.ps1. One subcommand per old script.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <wrl/client.h>
#include <gdiplus.h>
#include <msxml6.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
using std::wstring;
typedef std::vector<uint8_t> Bytes;

// ---- Errors. Kind stands in for the .NET exception type name, which the logs show in places.
struct Error
{
    wstring message;
    wstring kind;
    explicit Error(wstring text, wstring type = L"InvalidOperationException") : message(std::move(text)), kind(std::move(type)) {}
};
[[noreturn]] void ThrowHr(HRESULT hr, const wstring& what);
inline void Check(HRESULT hr, const wchar_t* what = L"") { if (FAILED(hr)) ThrowHr(hr, what); }
wstring SystemMessage(DWORD code);

// ---- Text
wstring Widen(const std::string& utf8);
std::string Narrow(const wstring& text);
wstring Trim(const wstring& text, const wchar_t* chars = L" \t\r\n\v\f");
wstring TrimEnd(const wstring& text, const wchar_t* chars);
wstring Squeeze(const wstring& text);  // Every run of white space to one space.
wstring Lower(wstring text);
bool SameText(const wstring& a, const wstring& b);  // Ignoring case, like PowerShell's -eq.
bool StartsWith(const wstring& text, const wstring& start, bool ignoreCase = false);
bool EndsWith(const wstring& text, const wstring& end, bool ignoreCase = false);
wstring Replace(wstring text, const wstring& from, const wstring& to);
wstring Format(const wchar_t* format, ...);
wstring Base64(const Bytes& bytes);
Bytes Unbase64(const wstring& text);
wstring Now(const wchar_t* pattern);  // yyyy MM dd HH mm ss only.
bool ParseInt(const wstring& text, long long& value);
bool ParseDouble(const wstring& text, double& value);
double ToDouble(const wstring& text);  // 0 if not a number, like a lenient [double].
int RoundEven(double value);           // PowerShell's [int] cast.

// ---- Output, one line at a time and flushed.
void Out(const wstring& line);
void ErrOut(const wstring& line);
bool ReadLine(wstring& line);

// ---- Files
bool FileExists(const wstring& path);
bool DirExists(const wstring& path);
bool PathExists(const wstring& path);
long long FileSize(const wstring& path);  // -1 if missing.
bool FileTime(const wstring& path, long long& size, FILETIME& written);
wstring Combine(const wstring& a, const wstring& b);
wstring FileName(const wstring& path);
wstring BaseName(const wstring& path);  // Without extension.
wstring DirName(const wstring& path);
wstring ChangeExtension(const wstring& path, const wstring& extension);
wstring FullPath(const wstring& path);
void MakeDirs(const wstring& path);
Bytes ReadFileBytes(const wstring& path, DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
void WriteFileBytes(const wstring& path, const Bytes& bytes);
void AppendUtf8Lines(const wstring& path, const std::vector<wstring>& lines);
wstring ExeDir();
wstring ExePath();
wstring LocalAppData();
wstring Documents();
wstring Desktop();

// ---- Time
class Stopwatch
{
    LARGE_INTEGER start{}, rate{};
public:
    Stopwatch() { QueryPerformanceFrequency(&rate); Restart(); }
    void Restart() { QueryPerformanceCounter(&start); }
    long long Ms() const
    {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return (now.QuadPart - start.QuadPart) * 1000 / rate.QuadPart;
    }
};

// ---- Arguments: -Name value, names ignore case.
class Args
{
    std::map<wstring, wstring> values;
public:
    Args(int count, wchar_t** items, int first);
    bool Has(const wstring& name) const;
    wstring Text(const wstring& name, const wstring& fallback = L"") const;
    wstring Need(const wstring& name) const;
    long long Int(const wstring& name, long long low, long long high, std::optional<long long> fallback = std::nullopt) const;
};

// ---- COM
struct ComScope
{
    HRESULT hr;
    explicit ComScope(DWORD model) { hr = CoInitializeEx(nullptr, model); }
    ~ComScope() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

class Var
{
public:
    VARIANT v;
    Var() { VariantInit(&v); }
    Var(const Var& other) { VariantInit(&v); VariantCopy(&v, &other.v); }
    Var& operator=(const Var& other) { if (this != &other) { VariantClear(&v); VariantCopy(&v, &other.v); } return *this; }
    ~Var() { VariantClear(&v); }
    static Var Int(long value) { Var r; r.v.vt = VT_I4; r.v.lVal = value; return r; }
    static Var Bool(bool value) { Var r; r.v.vt = VT_BOOL; r.v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE; return r; }
    static Var Str(const wstring& value) { Var r; r.v.vt = VT_BSTR; r.v.bstrVal = SysAllocStringLen(value.data(), (UINT)value.size()); return r; }
    long AsInt() const;
    double AsDouble() const;
    bool AsBool() const;
    wstring AsString() const;
    ComPtr<IDispatch> AsDispatch() const;
};

// Late-bound calls, as PowerShell makes them on Word and the shell.
class Disp
{
public:
    ComPtr<IDispatch> p;
    Disp() {}
    explicit Disp(ComPtr<IDispatch> object) : p(std::move(object)) {}
    explicit operator bool() const { return p != nullptr; }
    Var Invoke(const wchar_t* name, WORD flags, std::vector<Var> args = {}) const;
    Var Get(const wchar_t* name, std::vector<Var> args = {}) const { return Invoke(name, DISPATCH_PROPERTYGET | DISPATCH_METHOD, std::move(args)); }
    Disp Obj(const wchar_t* name, std::vector<Var> args = {}) const { return Disp(Get(name, std::move(args)).AsDispatch()); }
    Var Call(const wchar_t* name, std::vector<Var> args = {}) const { return Invoke(name, DISPATCH_METHOD, std::move(args)); }
    void Put(const wchar_t* name, const Var& value) const;
};
Disp CreateObject(const wchar_t* progId, DWORD context = CLSCTX_ALL);

// ---- GDI+
struct GdiplusScope
{
    ULONG_PTR token = 0;
    GdiplusScope();
    ~GdiplusScope();
};
// A picture read from memory. GDI+ needs its stream for as long as the picture lives.
struct Picture
{
    ComPtr<IStream> stream;
    std::unique_ptr<Gdiplus::Image> image;
};
std::unique_ptr<Picture> LoadPicture(const Bytes& bytes);
std::unique_ptr<Picture> LoadPicture(ComPtr<IStream> stream);
void SavePng(Gdiplus::Image& image, const wstring& path);

// ---- Zip, enough for .docx files.
class Zip
{
public:
    struct Entry
    {
        std::string name;
        uint16_t made = 20, needed = 20, flags = 0, method = 0, time = 0, date = 0, internal = 0;
        uint32_t crc = 0, packed = 0, size = 0, external = 0, offset = 0;
        std::string extra, comment;
    };
    Bytes data;
    std::vector<Entry> entries;
    explicit Zip(Bytes bytes);
    const Entry* Find(const std::string& name) const;
    Bytes Read(const Entry& entry) const;
    // A copy of the archive with one entry's content replaced (stored, not compressed).
    Bytes WithEntry(const std::string& name, const Bytes& content) const;
};
uint32_t Crc32(const uint8_t* data, size_t size);

// ---- XML through MSXML, with the w, wp, a and r prefixes ready for XPath.
namespace Xml
{
    extern const wchar_t* W;
    extern const wchar_t* R;
    typedef ComPtr<IXMLDOMNode> Node;
    ComPtr<IXMLDOMDocument2> Load(const Bytes& bytes, bool keepSpace);
    Node One(const Node& node, const wchar_t* path);
    Node One(const ComPtr<IXMLDOMDocument2>& doc, const wchar_t* path);
    std::vector<Node> All(const Node& node, const wchar_t* path);
    std::vector<Node> All(const ComPtr<IXMLDOMDocument2>& doc, const wchar_t* path);
    std::vector<Node> Children(const Node& node);
    Node Root(const ComPtr<IXMLDOMDocument2>& doc);
    wstring LocalName(const Node& node);
    std::optional<wstring> Attr(const Node& node, const wchar_t* name, const wchar_t* space = nullptr);
    wstring InnerText(const Node& node);
    wstring Value(const Node& node);  // An attribute's value.
}

// ---- The subcommands, one per old script. Each returns what the script printed, or throws.
int SetActSizeMain(const Args& args);
int ActFieldsMain(const wstring& command, const Args& args);  // windows, fields, set, choices, calculate, menus, panels, show, save
wstring SetQuotePrice(const wstring& docx, const wstring& price, const wstring& factor);
int GetQuotePicture(const wstring& docx, const wstring& out, const wstring& thumb);
void GetQuotePage(const wstring& docx, const wstring& out);
int SaveQuotePdf(const wstring& docx, const wstring& pdf, const wstring& original);
wstring SavePdfPng(const wstring& pdf, const wstring& png, int pageWidth);
wstring DefaultQuoteLabel(const wstring& model);
wstring GetQuoteName(int width, int length, int height, const wstring& model, const wstring& label,
                     const wstring& folder, const wstring& pictures);
wstring GetQuoteFolder(const wstring& actName, const wstring& quotes);
void CopyPng(const wstring& png);
wstring ShowFolder(const wstring& path);
bool CloseQuoteWindow(const wstring& name, int seconds);
