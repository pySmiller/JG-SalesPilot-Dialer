// Reads and writes quote .docx files without Word: the sticker price (Set-QuotePrice.ps1), the building views
// (Get-QuotePicture.ps1) and the whole first page (Get-QuotePage.ps1).
#include "act.h"

#include <algorithm>
#include <cmath>
#include <regex>

using namespace Gdiplus;

namespace
{
    Bytes Part(const Zip& zip, const std::string& name)
    {
        const Zip::Entry* entry = zip.Find(name);
        if (!entry) throw Error(L"The quote has no " + Widen(name) + L".");
        return zip.Read(*entry);
    }

    ComPtr<IXMLDOMDocument2> ReadXml(const Zip& zip, const std::string& name, bool keepSpace)
    {
        return Xml::Load(Part(zip, name), keepSpace);
    }

    std::map<wstring, wstring> Targets(const Zip& zip)
    {
        std::map<wstring, wstring> targets;
        for (auto& link : Xml::Children(Xml::Root(ReadXml(zip, "word/_rels/document.xml.rels", false))))
            if (Xml::LocalName(link) == L"Relationship")
                targets[Xml::Attr(link, L"Id").value_or(L"")] = Xml::Attr(link, L"Target").value_or(L"");
        return targets;
    }

    std::string PartPath(const wstring& target)
    {
        return Narrow(StartsWith(target, L"/") ? Trim(target, L"/") : L"word/" + target);
    }

    std::unique_ptr<Picture> ReadPicture(const Zip& zip, const wstring& target)
    {
        std::string path = PartPath(target);
        const Zip::Entry* entry = zip.Find(path);
        if (!entry) throw Error(L"The quote is missing the picture " + Widen(path) + L".");
        return LoadPicture(zip.Read(*entry));
    }

    bool IsBuilding(const wstring& name)
    {
        static const std::wregex pattern(L"^BM(ISO|FRAME)", std::regex::icase);
        return std::regex_search(name, pattern);
    }

    wstring WithCommas(long long cents)
    {
        wstring whole = std::to_wstring(cents / 100), grouped;
        for (size_t i = 0; i < whole.size(); i++)
        {
            if (i && (whole.size() - i) % 3 == 0) grouped += L',';
            grouped += whole[i];
        }
        return grouped + Format(L".%02lld", cents % 100);
    }
}

// ---------------------------------------------------------------- Set-QuotePrice

namespace
{
    // Cents times a factor, rounded half up, as $12,345.67. The factor is taken in millionths so the sum stays exact.
    wstring Times(long long cents, double factor)
    {
        long long millionths = (long long)std::llround(factor * 1000000);
        long long rounded = (cents * millionths + 500000) / 1000000;  // Both are positive.
        return L"$" + WithCommas(rounded);
    }

    // Writes text over placeholder in document.xml. Word can split the placeholder into several runs, so tags are
    // allowed between its characters, but it must stay in one paragraph. Returns how many there were; only a single
    // one is replaced.
    size_t FillPlaceholder(std::string& xml, const std::string& placeholder, const wstring& text)
    {
        size_t count = 0, foundAt = 0, foundEnd = 0;
        std::string between;
        for (size_t i = 0; i < xml.size(); i++)
        {
            if (xml[i] != '$') continue;
            size_t j = i + 1;
            std::string tags;
            bool ok = true;
            for (size_t k = 1; k < placeholder.size() && ok; k++)
            {
                while (j < xml.size() && xml[j] == '<' && xml.compare(j, 6, "</w:p>") != 0)
                {
                    size_t close = xml.find('>', j + 1);
                    if (close == std::string::npos || close == j + 1) break;
                    tags += xml.substr(j, close + 1 - j);
                    j = close + 1;
                }
                if (j < xml.size() && xml[j] == placeholder[k]) j++;
                else ok = false;
            }
            if (!ok) continue;
            if (++count == 1) { foundAt = i; foundEnd = j; between = tags; }
            i = j - 1;
        }
        if (count == 1) xml = xml.substr(0, foundAt) + Narrow(text) + between + xml.substr(foundEnd);
        return count;
    }
}

// The remaining balance is ACT's own price plus this much, written over $yy,yyy.yy when the template has it.
static const double BALANCE_FACTOR = 1.15;

// Writes ACT's price times a factor over the $xx,xxx.xx placeholder, and ACT's price plus 15% over $yy,yyy.yy if the
// template has one. The quote is replaced only once the new copy is complete.
wstring SetQuotePrice(const wstring& docx, const wstring& price, const wstring& factorText)
{
    static const std::wregex dollars(L"^\\$[0-9,]+\\.[0-9]{2}$");
    if (!std::regex_match(price, dollars)) throw Error(L"The price " + price + L" is not a dollar amount.");
    wstring digits = Replace(Replace(price, L"$", L""), L",", L"");
    long long cents = _wtoi64(digits.substr(0, digits.find(L'.')).c_str()) * 100 + _wtoi64(digits.substr(digits.find(L'.') + 1).c_str());
    double factor;
    if (!ParseDouble(factorText, factor)) throw Error(L"The factor " + factorText + L" is not a number.");
    wstring text = Times(cents, factor);

    Zip zip(ReadFileBytes(docx));
    Bytes raw = Part(zip, "word/document.xml");
    size_t skip = raw.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF ? 3 : 0;
    std::string xml(raw.begin() + skip, raw.end());
    size_t count = FillPlaceholder(xml, "$xx,xxx.xx", text);
    if (count != 1) throw Error(Format(L"The quote has %d places for the price instead of 1, so it was not filled in.", (int)count));
    size_t balances = FillPlaceholder(xml, "$yy,yyy.yy", Times(cents, BALANCE_FACTOR));
    if (balances > 1) throw Error(Format(L"The quote has %d places for the remaining balance instead of 1, so it was not filled in.", (int)balances));
    Bytes updated(xml.begin(), xml.end());
    Xml::Load(updated, false);  // Must still be valid XML.
    wstring temporary = docx + L".tmp";
    try
    {
        WriteFileBytes(temporary, zip.WithEntry("word/document.xml", updated));
        if (!MoveFileExW(temporary.c_str(), docx.c_str(), MOVEFILE_REPLACE_EXISTING)) throw Error(SystemMessage(GetLastError()), L"IOException");
    }
    catch (...)
    {
        DeleteFileW(temporary.c_str());
        throw;
    }
    return text;
}

// ---------------------------------------------------------------- Get-QuotePicture

// Stacks the building pictures into one PNG, with the quote's note under them. Returns how many there were.
int GetQuotePicture(const wstring& docx, const wstring& out, const wstring& thumb)
{
    if (PathExists(out)) throw Error(out + L" already exists.");
    Zip zip(ReadFileBytes(docx));  // Word may have it open.
    auto targets = Targets(zip);
    auto document = ReadXml(zip, "word/document.xml", false);
    struct Shot { std::unique_ptr<Picture> picture; double width, height; };
    std::vector<Shot> pictures;
    for (auto& drawing : Xml::All(document, L"//w:drawing"))
    {
        auto name = Xml::One(drawing, L".//wp:docPr/@name");
        if (!name || !IsBuilding(Xml::Value(name))) continue;  // Skips the logos.
        auto blip = Xml::One(drawing, L".//a:blip");
        wstring id = Xml::Attr(blip, L"embed", Xml::R).value_or(L"");
        auto size = Xml::One(drawing, L".//wp:extent");
        Shot shot;
        shot.picture = ReadPicture(zip, targets[id]);
        shot.width = _wtoi64(Xml::Attr(size, L"cx").value_or(L"0").c_str()) / 914400.0;
        shot.height = _wtoi64(Xml::Attr(size, L"cy").value_or(L"0").c_str()) / 914400.0;
        pictures.push_back(std::move(shot));
    }
    if (pictures.empty()) throw Error(L"The quote has no building pictures.");
    wstring note;
    static const std::wregex notePattern(L"(\\*\\s*NOTE:.*)$", std::regex::icase);
    for (auto& paragraph : Xml::All(document, L"//w:p"))
    {
        wstring text;
        for (auto& t : Xml::All(paragraph, L".//w:t")) text += Xml::InnerText(t);
        text = Trim(text);
        std::wsmatch match;
        if (std::regex_search(text, match, notePattern)) { note = match[1].str(); break; }
    }

    const double dpi = 197, margin = 0.1;
    double wide = 0, high = 0;
    for (auto& p : pictures) { wide = std::max(wide, p.width); high += p.height; }
    wide += 2 * margin;
    high += 0.04 * pictures.size() + 2 * margin;
    if (!note.empty()) high += 0.55;
    Bitmap bitmap(RoundEven(wide * dpi), RoundEven(high * dpi), PixelFormat32bppARGB);
    {
        Graphics canvas(&bitmap);
        canvas.Clear(Color::White);
        canvas.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        canvas.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        double y = margin;
        for (auto& p : pictures)
        {
            canvas.DrawImage(p.picture->image.get(), (REAL)(margin * dpi), (REAL)(y * dpi), (REAL)(p.width * dpi), (REAL)(p.height * dpi));
            y += p.height + 0.04;
        }
        if (!note.empty())
        {
            Font font(L"Calibri", (REAL)(10 * dpi / 72), FontStyleRegular, UnitPixel);
            RectF box((REAL)(margin * dpi), (REAL)((y + 0.05) * dpi), (REAL)((wide - 2 * margin) * dpi), (REAL)(0.5 * dpi));
            SolidBrush black(Color::Black);
            canvas.DrawString(note.c_str(), (INT)note.size(), &font, box, nullptr, &black);
        }
    }
    SavePng(bitmap, out);
    if (!thumb.empty())
    {
        const int gap = 6, n = (int)pictures.size();
        int each = (int)std::floor((440.0 - gap * (n - 1)) / n);
        double tallest = 0;
        for (auto& p : pictures)
            tallest = std::max(tallest, (double)each * p.picture->image->GetHeight() / p.picture->image->GetWidth());
        Bitmap strip(440, (int)std::ceil(tallest), PixelFormat32bppARGB);
        {
            Graphics thumbCanvas(&strip);
            thumbCanvas.Clear(Color::White);
            thumbCanvas.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            int x = 0;
            for (auto& p : pictures)
            {
                thumbCanvas.DrawImage(p.picture->image.get(), x, 0, each, RoundEven((double)each * p.picture->image->GetHeight() / p.picture->image->GetWidth()));
                x += each + gap;
            }
        }
        SavePng(strip, thumb);
    }
    return (int)pictures.size();
}

// ---------------------------------------------------------------- Get-QuotePage

// Draws the whole first page from the quote's own text, fonts and pictures. Stops on anything it cannot lay out,
// or if the quote does not fit on one page, so a wrong page is never saved.
namespace
{
    const double Dpi = 192.0, Twip = Dpi / 1440, Pt = Dpi / 72;

    struct ParSet { double before = 0, after = 0, line = 240; wstring lineRule = L"auto", jc = L"left"; std::vector<double> tabs; };
    struct RunSet { wstring font; double size = 10; bool b = false, i = false, u = false, vanish = false; wstring color = L"000000"; };
    enum Kind { TextPiece, TabPiece, LinePiece, ColumnPiece, PicturePiece, MarkPiece };
    struct Piece { Kind kind; wstring text; RunSet set; double x = 0, width = 0, height = 0; Image* image = nullptr; };
    struct Line { std::vector<Piece> pieces; double up = 0, height = 0, shift = 0; };
    struct Block { std::vector<Line> lines; double before = 0, after = 0; };
    struct Face { std::unique_ptr<FontFamily> family; std::unique_ptr<Font> font; double up, line; };

    bool Blank(const wstring& text) { return Trim(text).empty(); }

    class Page
    {
    public:
        Zip zip;
        ComPtr<IXMLDOMDocument2> styles;
        wstring minorFont, majorFont;
        std::map<wstring, wstring> targets;
        std::vector<std::unique_ptr<Picture>> images;
        std::map<wstring, Face> fonts;
        std::unique_ptr<Bitmap> scratch;
        std::unique_ptr<Graphics> canvas;
        std::unique_ptr<StringFormat> format;
        int buildings = 0;

        explicit Page(Bytes bytes) : zip(std::move(bytes)) {}

        static std::optional<wstring> Val(const Xml::Node& node, const wchar_t* name = L"val") { return Xml::Attr(node, name, Xml::W); }

        static bool On(const Xml::Node& node)
        {
            auto v = Val(node);
            if (!v) return true;
            for (const wchar_t* off : { L"0", L"false", L"off", L"none" }) if (SameText(*v, off)) return false;
            return true;
        }

        // Copies what one w:pPr or w:rPr says over the settings so far.
        static void AddParagraph(ParSet& set, const Xml::Node& node)
        {
            if (!node) return;
            auto s = Xml::One(node, L"w:spacing");
            if (auto v = Val(s, L"before")) set.before = ToDouble(*v);
            if (auto v = Val(s, L"after")) set.after = ToDouble(*v);
            if (auto v = Val(s, L"line")) set.line = ToDouble(*v);
            if (auto v = Val(s, L"lineRule")) set.lineRule = *v;
            auto jc = Val(Xml::One(node, L"w:jc"));
            if (jc && !jc->empty()) set.jc = *jc;
            auto ind = Xml::One(node, L"w:ind");
            for (const wchar_t* k : { L"left", L"start", L"firstLine", L"hanging" })
            {
                auto v = Val(ind, k);
                if (v && !v->empty() && *v != L"0") throw Error(L"Indented text is not supported.");
            }
            if (Xml::One(node, L"w:numPr")) throw Error(L"Lists are not supported.");
            for (auto& t : Xml::All(node, L"w:tabs/w:tab"))
                if (Val(t).value_or(L"") == L"left") set.tabs.push_back(ToDouble(Val(t, L"pos").value_or(L"0")) * Twip);
        }

        void AddRun(RunSet& set, const Xml::Node& node) const
        {
            if (!node) return;
            if (auto f = Xml::One(node, L"w:rFonts"))
            {
                auto theme = Val(f, L"asciiTheme");
                auto ascii = Val(f, L"ascii");
                if (theme && !theme->empty()) set.font = StartsWith(*theme, L"major", true) ? majorFont : minorFont;
                else if (ascii && !ascii->empty()) set.font = *ascii;
            }
            auto size = Val(Xml::One(node, L"w:sz"));
            if (size && !size->empty()) set.size = ToDouble(*size) / 2;
            if (auto n = Xml::One(node, L"w:b")) set.b = On(n);
            if (auto n = Xml::One(node, L"w:i")) set.i = On(n);
            if (auto n = Xml::One(node, L"w:vanish")) set.vanish = On(n);
            if (auto n = Xml::One(node, L"w:u")) set.u = On(n);
            auto color = Val(Xml::One(node, L"w:color"));
            if (color && !color->empty()) set.color = *color == L"auto" ? L"000000" : *color;
        }

        void AddStyle(ParSet* par, RunSet& run, const std::optional<wstring>& id) const
        {
            if (!id || id->empty()) return;
            auto style = Xml::One(styles, (L"//w:style[@w:styleId='" + *id + L"']").c_str());
            if (!style) return;
            AddStyle(par, run, Val(Xml::One(style, L"w:basedOn")));
            if (par) AddParagraph(*par, Xml::One(style, L"w:pPr"));
            AddRun(run, Xml::One(style, L"w:rPr"));
        }

        Face& GetFont(const RunSet& set)
        {
            wstring key = set.font + Format(L"|%g|%d|%d", set.size, set.b, set.i);
            auto found = fonts.find(key);
            if (found != fonts.end()) return found->second;
            int style = FontStyleRegular | (set.b ? FontStyleBold : 0) | (set.i ? FontStyleItalic : 0);
            Face face;
            face.family = std::make_unique<FontFamily>(set.font.c_str());
            WCHAR name[LF_FACESIZE] = {};
            if (face.family->GetLastStatus() != Ok || face.family->GetFamilyName(name) != Ok || !SameText(name, set.font))
                throw Error(L"The font " + set.font + L" is not installed.");
            face.font = std::make_unique<Font>(face.family.get(), (REAL)(set.size * Pt), style, UnitPixel);
            if (face.font->GetLastStatus() != Ok) throw Error(L"The font " + set.font + L" does not have that style.");
            double em = face.family->GetEmHeight(style), size = face.font->GetSize();
            face.up = size * face.family->GetCellAscent(style) / em;
            face.line = size * face.family->GetLineSpacing(style) / em;
            double down = size * face.family->GetCellDescent(style) / em;
            face.up += std::max(0.0, face.line - face.up - down) / 2;
            return fonts.emplace(key, std::move(face)).first->second;
        }

        double Measure(const wstring& text, const RunSet& set)
        {
            RectF bounds;
            canvas->MeasureString(text.c_str(), (INT)text.size(), GetFont(set).font.get(), PointF(0, 0), format.get(), &bounds);
            return bounds.Width;
        }

        // One paragraph as pieces: text, tab, line break, column break or picture.
        std::vector<Piece> Pieces(const Xml::Node& p, const RunSet& base)
        {
            static const std::wregex words(L"[ ]+|[^ ]+");
            std::vector<Piece> pieces;
            for (auto& node : Xml::All(p, L"w:r|w:hyperlink/w:r|w:ins/w:r|w:smartTag/w:r"))
            {
                RunSet set = base;
                AddStyle(nullptr, set, Val(Xml::One(node, L"w:rPr/w:rStyle")));
                AddRun(set, Xml::One(node, L"w:rPr"));
                if (set.vanish) continue;
                for (auto& item : Xml::Children(node))
                {
                    wstring name = Xml::LocalName(item);
                    if (name == L"t")
                    {
                        wstring text = Xml::InnerText(item);
                        for (std::wsregex_iterator m(text.begin(), text.end(), words), end; m != end; ++m)
                            pieces.push_back({ TextPiece, m->str(), set });
                    }
                    else if (name == L"tab") pieces.push_back({ TabPiece, L"", set });
                    else if (name == L"br")
                    {
                        wstring type = Val(item, L"type").value_or(L"");
                        if (type == L"page") throw Error(L"A page break is not supported.");
                        pieces.push_back({ type == L"column" ? ColumnPiece : LinePiece, L"", set });
                    }
                    else if (name == L"drawing")
                    {
                        if (Xml::One(item, L"wp:anchor")) throw Error(L"Floating pictures are not supported.");
                        auto size = Xml::One(item, L"wp:inline/wp:extent");
                        auto blip = Xml::One(item, L".//a:blip");
                        if (!size || !blip) throw Error(L"A drawing is not a picture.");
                        images.push_back(ReadPicture(zip, targets[Xml::Attr(blip, L"embed", Xml::R).value_or(L"")]));
                        if (IsBuilding(Xml::Attr(Xml::One(item, L".//wp:docPr"), L"name").value_or(L""))) buildings++;
                        Piece piece{ PicturePiece, L"", set };
                        piece.image = images.back()->image.get();
                        piece.width = ToDouble(Xml::Attr(size, L"cx").value_or(L"0")) / 914400 * Dpi;
                        piece.height = ToDouble(Xml::Attr(size, L"cy").value_or(L"0")) / 914400 * Dpi;
                        pieces.push_back(piece);
                    }
                    else if (name == L"pict" || name == L"object" || name == L"fldChar" || name == L"sym")
                        throw Error(L"The quote has a " + name + L", which is not supported.");
                }
            }
            return pieces;
        }

        // Lays a paragraph out. Returns blocks of lines, a new block after each column break.
        std::vector<Block> Layout(const Xml::Node& p, double width)
        {
            ParSet par;
            RunSet run;
            run.font = minorFont;
            AddParagraph(par, Xml::One(styles, L"//w:docDefaults/w:pPrDefault/w:pPr"));
            AddRun(run, Xml::One(styles, L"//w:docDefaults/w:rPrDefault/w:rPr"));
            auto id = Val(Xml::One(p, L"w:pPr/w:pStyle"));
            if (!id || id->empty()) id = Val(Xml::One(styles, L"//w:style[@w:type='paragraph' and @w:default='1']"), L"styleId");
            AddStyle(&par, run, id);
            AddParagraph(par, Xml::One(p, L"w:pPr"));
            RunSet mark = run;
            AddRun(mark, Xml::One(p, L"w:pPr/w:rPr"));

            std::vector<Block> blocks;
            std::vector<Line> lines;
            std::vector<Piece> line;
            double x = 0;
            auto close = [&] {
                double up = 0, down = 0;
                bool tall = false;
                std::vector<Piece> markOnly;
                if (line.empty()) markOnly.push_back({ MarkPiece, L"", mark });
                for (const Piece& part : line.empty() ? markOnly : line)
                {
                    if (part.kind == PicturePiece) { up = std::max(up, part.height); tall = true; }
                    else { Face& f = GetFont(part.set); up = std::max(up, f.up); down = std::max(down, f.line - f.up); }
                }
                if (par.lineRule != L"auto") throw Error(L"Fixed line heights are not supported.");
                double end = 0;
                for (const Piece& part : line) if (part.kind != TextPiece || !Blank(part.text)) end = part.x + part.width;
                double shift = par.jc == L"center" ? (width - end) / 2 : (par.jc == L"right" || par.jc == L"end") ? width - end : 0;
                lines.push_back({ line, up, (up + down) * (tall ? 1 : par.line / 240), std::max(0.0, shift) });
                line.clear();
                x = 0;
            };
            std::vector<Piece> words = Pieces(p, run);
            for (size_t n = 0; n < words.size(); n++)
            {
                Piece piece = words[n];
                if (piece.kind == LinePiece) { if (line.empty()) line.push_back({ TextPiece, L"", piece.set }); close(); continue; }
                if (piece.kind == ColumnPiece)
                {
                    if (!line.empty()) close();
                    blocks.push_back({ lines, 0, 0 });
                    lines.clear();
                    continue;
                }
                if (piece.kind == TabPiece)
                {
                    std::vector<double> later;
                    for (double t : par.tabs) if (t > x + 0.5) later.push_back(t);
                    double stop = later.empty() ? 0 : *std::min_element(later.begin(), later.end());
                    if (stop == 0) stop = (std::floor((x + 0.5) / (720 * Twip)) + 1) * 720 * Twip;
                    piece.x = x;
                    piece.width = stop - x;
                    x = stop;
                    line.push_back(piece);
                    continue;
                }
                if (piece.kind == TextPiece) piece.width = Measure(piece.text, piece.set);
                // A word can be in several runs, so measure up to the next space before deciding to wrap.
                double whole = piece.width;
                if (piece.kind == TextPiece && !Blank(piece.text))
                    for (size_t k = n + 1; k < words.size() && words[k].kind == TextPiece && !Blank(words[k].text); k++) whole += Measure(words[k].text, words[k].set);
                bool started = n > 0 && words[n - 1].kind == TextPiece && !Blank(words[n - 1].text) && piece.kind == TextPiece && !Blank(piece.text);
                bool blank = piece.kind == TextPiece && Blank(piece.text);
                if (!line.empty() && !blank && !started && x + whole > width + 1) close();
                piece.x = x;
                x += piece.width;
                line.push_back(piece);
            }
            if (!line.empty() || lines.empty() || (!words.empty() && words.back().kind == LinePiece)) close();
            blocks.push_back({ lines, 0, par.after * Twip });
            blocks[0].before = par.before * Twip;
            return blocks;
        }

        static double Height(const Block& block)
        {
            double h = block.before + block.after;
            for (const Line& l : block.lines) h += l.height;
            return h;
        }

        // Everything in a section in order: blocks, and nothing for a column break.
        std::vector<std::optional<Block>> Flow(const std::vector<Xml::Node>& nodes, double width)
        {
            std::vector<std::optional<Block>> flow;
            for (auto& node : nodes)
            {
                if (Xml::LocalName(node) == L"p")
                {
                    auto parts = Layout(node, width);
                    for (size_t k = 0; k < parts.size(); k++)
                    {
                        if (k) flow.push_back(std::nullopt);
                        if (!parts[k].lines.empty()) flow.push_back(parts[k]);
                    }
                    continue;
                }
                for (auto& row : Xml::All(node, L"w:tr"))
                {
                    auto cells = Xml::All(row, L"w:tc");
                    if (cells.size() != 1) throw Error(L"Tables with several columns are not supported.");
                    std::vector<Block> blocks;
                    for (auto& p : Xml::All(cells[0], L"w:p")) for (auto& b : Layout(p, width)) blocks.push_back(b);
                    for (int side = 0; side < 2 && !blocks.empty(); side++)
                    {
                        const wchar_t* path = side ? L"w:tcPr/w:tcMar/w:bottom" : L"w:tcPr/w:tcMar/w:top";
                        auto v = Val(Xml::One(cells[0], path));
                        if (!v) v = Val(Xml::One(cells[0], path), L"w");
                        if (v && !v->empty())
                        {
                            if (side) blocks.back().after += ToDouble(*v) * Twip;
                            else blocks.front().before += ToDouble(*v) * Twip;
                        }
                    }
                    for (auto& b : blocks) flow.push_back(b);
                }
            }
            return flow;
        }

        void Draw(Graphics& g, const Block& block, double left, double topEdge)
        {
            double y = topEdge + block.before;
            for (const Line& l : block.lines)
            {
                for (const Piece& piece : l.pieces)
                {
                    REAL px = (REAL)(left + l.shift + piece.x);
                    if (piece.kind == PicturePiece) g.DrawImage(piece.image, px, (REAL)(y + l.up - piece.height), (REAL)piece.width, (REAL)piece.height);
                    else if (piece.kind == TextPiece && !piece.text.empty())
                    {
                        Face& face = GetFont(piece.set);
                        unsigned rgb = wcstoul(piece.set.color.c_str(), nullptr, 16);
                        SolidBrush brush(Color(255, (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255));
                        // GDI+ draws from the top of the font's cell.
                        int style = face.font->GetStyle();
                        double size = face.font->GetSize();
                        double topOfCell = y + l.up - size * face.family->GetCellAscent(style) / face.family->GetEmHeight(style);
                        g.DrawString(piece.text.c_str(), (INT)piece.text.size(), face.font.get(), PointF(px, (REAL)topOfCell), format.get(), &brush);
                        if (piece.set.u)
                        {
                            double thick = size * (piece.set.b ? 0.105 : 0.073);
                            g.FillRectangle(&brush, px, (REAL)(y + l.up + size * 0.106), (REAL)piece.width, (REAL)thick);
                        }
                    }
                }
                y += l.height;
            }
        }
    };
}

void GetQuotePage(const wstring& docx, const wstring& out)
{
    if (PathExists(out)) throw Error(out + L" already exists.");
    Page page(ReadFileBytes(docx));
    auto document = ReadXml(page.zip, "word/document.xml", true);
    page.styles = ReadXml(page.zip, "word/styles.xml", true);
    auto theme = ReadXml(page.zip, "word/theme/theme1.xml", true);
    page.minorFont = Xml::Value(Xml::One(theme, L"//a:minorFont/a:latin/@typeface"));
    page.majorFont = Xml::Value(Xml::One(theme, L"//a:majorFont/a:latin/@typeface"));
    page.targets = Targets(page.zip);

    page.scratch = std::make_unique<Bitmap>(1, 1, PixelFormat32bppARGB);
    page.scratch->SetResolution(96, 96);
    page.canvas.reset(Graphics::FromImage(page.scratch.get()));
    page.canvas->SetTextRenderingHint(TextRenderingHintAntiAlias);
    page.format.reset(StringFormat::GenericTypographic()->Clone());
    page.format->SetFormatFlags(page.format->GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces | StringFormatFlagsNoWrap);

    // Split the body into sections. A section's settings are in its last paragraph, or at the end of the body.
    struct Section { std::vector<Xml::Node> nodes; Xml::Node set; };
    std::vector<Section> sections;
    std::vector<Xml::Node> nodes;
    for (auto& node : Xml::Children(Xml::One(document, L"//w:body")))
    {
        wstring name = Xml::LocalName(node);
        if (name == L"sectPr") { sections.push_back({ nodes, node }); nodes.clear(); }
        else if (name == L"p" || name == L"tbl")
        {
            Xml::Node end = name == L"p" ? Xml::One(node, L"w:pPr/w:sectPr") : Xml::Node();
            if (!end || Xml::One(node, L"w:r")) nodes.push_back(node);  // An empty section break takes no room.
            if (end) { sections.push_back({ nodes, end }); nodes.clear(); }
        }
        else if (name == L"sdt") throw Error(L"Content controls are not supported.");
    }
    if (sections.empty()) throw Error(L"The quote has no page settings.");
    auto size = Xml::One(sections[0].set, L"w:pgSz");
    auto edge = Xml::One(sections[0].set, L"w:pgMar");
    auto val = [](const Xml::Node& n, const wchar_t* name) { return ToDouble(Page::Val(n, name).value_or(L"0")); };
    double pageWidth = val(size, L"w") * Twip, pageHeight = val(size, L"h") * Twip;
    double left = val(edge, L"left") * Twip, inside = pageWidth - left - val(edge, L"right") * Twip;
    double y = val(edge, L"top") * Twip;
    // The header pushes the page down if it is taller than the margin.
    if (auto head = Xml::One(sections[0].set, L"w:headerReference[@w:type='default']"))
    {
        double high = val(edge, L"header") * Twip;
        auto header = ReadXml(page.zip, Narrow(L"word/" + page.targets[Xml::Attr(head, L"id", Xml::R).value_or(L"")]), true);
        if (Xml::One(header, L"//w:t|//w:drawing|//w:pict|//w:tbl")) throw Error(L"A header with content is not supported.");
        for (auto& p : Xml::All(header, L"/*/w:p")) for (auto& b : page.Layout(p, inside)) high += Page::Height(b);
        y = std::max(y, high);
    }
    double limit = pageHeight - val(edge, L"bottom") * Twip;
    struct Placed { Block block; double x, y; };
    std::vector<Placed> draw;
    for (size_t s = 0; s < sections.size(); s++)
    {
        Section& section = sections[s];
        if (s > 0 && Page::Val(Xml::One(section.set, L"w:type")).value_or(L"") != L"continuous") throw Error(L"The quote has another page.");
        auto cols = Xml::One(section.set, L"w:cols");
        auto num = Page::Val(cols, L"num");
        auto space = Page::Val(cols, L"space");
        int number = num && !num->empty() ? _wtoi(num->c_str()) : 1;
        double gap = (space && !space->empty() ? ToDouble(*space) : 720) * Twip;
        if (number > 2) throw Error(L"More than two columns is not supported.");
        double width = (inside - gap * (number - 1)) / number;
        auto flow = page.Flow(section.nodes, width);
        std::vector<std::optional<Block>> first, second;
        auto breakAt = std::find_if(flow.begin(), flow.end(), [](const std::optional<Block>& b) { return !b; });
        if (number == 1) { for (auto& b : flow) if (b) first.push_back(b); }
        else if (breakAt != flow.end())
        {
            first.assign(flow.begin(), breakAt);
            second.assign(breakAt + 1, flow.end());
        }
        else
        {
            // Word evens the columns out: the split with the least height.
            double best = 1e300;
            size_t cut = 0;
            for (size_t k = 1; k <= flow.size(); k++)
            {
                double a = 0, b = 0;
                for (size_t n = 0; n < flow.size(); n++) (n < k ? a : b) += Page::Height(*flow[n]);
                if (std::max(a, b) < best) { best = std::max(a, b); cut = k; }
            }
            first.assign(flow.begin(), flow.begin() + cut);
            second.assign(flow.begin() + cut, flow.end());
        }
        double bottom = y;
        for (int column = 0; column < 2; column++)
        {
            double cy = y;
            for (auto& block : column ? second : first)
            {
                if (!block) throw Error(L"More than one column break is not supported.");
                draw.push_back({ *block, left + column * (width + gap), cy });
                cy += Page::Height(*block);
            }
            bottom = std::max(bottom, cy);
        }
        y = bottom;
    }
    for (auto& d : draw)
    {
        bool shows = false;
        for (auto& l : d.block.lines)
            for (auto& p : l.pieces) if (p.kind == PicturePiece || (p.kind == TextPiece && !Blank(p.text))) shows = true;
        if (shows && d.y + Page::Height(d.block) - d.block.after > limit + 1) throw Error(L"The quote does not fit on one page.");
    }
    if (!page.buildings) throw Error(L"The quote has no building pictures.");
    Bitmap bitmap(RoundEven(pageWidth), RoundEven(pageHeight), PixelFormat32bppARGB);
    bitmap.SetResolution(96, 96);
    {
        Graphics g(&bitmap);
        g.Clear(Color::White);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        for (auto& d : draw) page.Draw(g, d.block, d.x, d.y);
    }
    SavePng(bitmap, out);
}
