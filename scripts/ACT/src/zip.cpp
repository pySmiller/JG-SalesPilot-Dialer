// Reads .docx (zip) files, and writes a copy with one part replaced. Inflate follows RFC 1951.
#include "act.h"

#include <cstring>

// ---------------------------------------------------------------- CRC-32

uint32_t Crc32(const uint8_t* data, size_t size)
{
    static uint32_t table[256];
    static bool ready = false;
    if (!ready)
    {
        for (uint32_t n = 0; n < 256; n++)
        {
            uint32_t c = n;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[n] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; i++) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

// ---------------------------------------------------------------- inflate

namespace
{
    struct Huffman
    {
        short count[16];
        short symbol[320];
    };

    class Inflater
    {
        const uint8_t* in;
        size_t length, at = 0;
        uint32_t buffer = 0;
        int held = 0;
        Bytes& out;

        [[noreturn]] static void Bad() { throw Error(L"A part of the quote is damaged (bad compressed data).", L"InvalidDataException"); }

        int Bits(int need)
        {
            uint32_t value = buffer;
            while (held < need)
            {
                if (at >= length) Bad();
                value |= (uint32_t)in[at++] << held;
                held += 8;
            }
            buffer = value >> need;
            held -= need;
            return (int)(value & ((1u << need) - 1));
        }

        void Stored()
        {
            buffer = 0;
            held = 0;
            if (at + 4 > length) Bad();
            unsigned size = in[at] | (in[at + 1] << 8);
            unsigned check = in[at + 2] | (in[at + 3] << 8);
            at += 4;
            if (size != (~check & 0xFFFF) || at + size > length) Bad();
            out.insert(out.end(), in + at, in + at + size);
            at += size;
        }

        int Decode(const Huffman& h)
        {
            int code = 0, first = 0, index = 0;
            for (int len = 1; len < 16; len++)
            {
                code |= Bits(1);
                int count = h.count[len];
                if (code - count < first) return h.symbol[index + (code - first)];
                index += count;
                first += count;
                first <<= 1;
                code <<= 1;
            }
            Bad();
        }

        static int Build(Huffman& h, const short* lengths, int n)
        {
            memset(h.count, 0, sizeof h.count);
            for (int s = 0; s < n; s++) h.count[lengths[s]]++;
            if (h.count[0] == n) return 0;
            int left = 1;
            for (int len = 1; len < 16; len++)
            {
                left <<= 1;
                left -= h.count[len];
                if (left < 0) return left;
            }
            short offsets[16];
            offsets[1] = 0;
            for (int len = 1; len < 15; len++) offsets[len + 1] = offsets[len] + h.count[len];
            for (int s = 0; s < n; s++)
                if (lengths[s] != 0) h.symbol[offsets[lengths[s]]++] = (short)s;
            return left;
        }

        void Codes(const Huffman& lengthCode, const Huffman& distanceCode)
        {
            static const short lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                             35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
            static const short lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
            static const short dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                             257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
            static const short dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
            for (;;)
            {
                int symbol = Decode(lengthCode);
                if (symbol < 256) { out.push_back((uint8_t)symbol); continue; }
                if (symbol == 256) return;
                symbol -= 257;
                if (symbol >= 29) Bad();
                int len = lbase[symbol] + Bits(lext[symbol]);
                symbol = Decode(distanceCode);
                if (symbol >= 30) Bad();
                size_t distance = (size_t)dbase[symbol] + Bits(dext[symbol]);
                if (distance > out.size()) Bad();
                size_t from = out.size() - distance;
                for (int k = 0; k < len; k++) out.push_back(out[from + k]);
            }
        }

        void Fixed()
        {
            static Huffman lengthCode, distanceCode;
            static bool ready = false;
            if (!ready)
            {
                short lengths[288];
                int s = 0;
                for (; s < 144; s++) lengths[s] = 8;
                for (; s < 256; s++) lengths[s] = 9;
                for (; s < 280; s++) lengths[s] = 7;
                for (; s < 288; s++) lengths[s] = 8;
                Build(lengthCode, lengths, 288);
                for (s = 0; s < 30; s++) lengths[s] = 5;
                Build(distanceCode, lengths, 30);
                ready = true;
            }
            Codes(lengthCode, distanceCode);
        }

        void Dynamic()
        {
            static const short order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
            short lengths[320];
            int nlen = Bits(5) + 257, ndist = Bits(5) + 1, ncode = Bits(4) + 4;
            if (nlen > 286 || ndist > 30) Bad();
            int index = 0;
            for (; index < ncode; index++) lengths[order[index]] = (short)Bits(3);
            for (; index < 19; index++) lengths[order[index]] = 0;
            Huffman lengthCode, distanceCode;
            if (Build(lengthCode, lengths, 19) != 0) Bad();
            index = 0;
            while (index < nlen + ndist)
            {
                int symbol = Decode(lengthCode);
                if (symbol < 16) { lengths[index++] = (short)symbol; continue; }
                short len = 0;
                int repeat;
                if (symbol == 16)
                {
                    if (index == 0) Bad();
                    len = lengths[index - 1];
                    repeat = 3 + Bits(2);
                }
                else if (symbol == 17) repeat = 3 + Bits(3);
                else repeat = 11 + Bits(7);
                if (index + repeat > nlen + ndist) Bad();
                while (repeat--) lengths[index++] = len;
            }
            if (lengths[256] == 0) Bad();
            int error = Build(lengthCode, lengths, nlen);
            if (error < 0 || (error > 0 && nlen - lengthCode.count[0] != 1)) Bad();
            error = Build(distanceCode, lengths + nlen, ndist);
            if (error < 0 || (error > 0 && ndist - distanceCode.count[0] != 1)) Bad();
            Codes(lengthCode, distanceCode);
        }

    public:
        Inflater(const uint8_t* data, size_t size, Bytes& output) : in(data), length(size), out(output) {}

        void Run()
        {
            int last;
            do
            {
                last = Bits(1);
                int type = Bits(2);
                if (type == 0) Stored();
                else if (type == 1) Fixed();
                else if (type == 2) Dynamic();
                else Bad();
            } while (!last);
        }
    };

    uint16_t U16(const Bytes& b, size_t at)
    {
        if (at + 2 > b.size()) throw Error(L"The quote is not a valid Word file.", L"InvalidDataException");
        return (uint16_t)(b[at] | (b[at + 1] << 8));
    }

    uint32_t U32(const Bytes& b, size_t at)
    {
        if (at + 4 > b.size()) throw Error(L"The quote is not a valid Word file.", L"InvalidDataException");
        return (uint32_t)b[at] | ((uint32_t)b[at + 1] << 8) | ((uint32_t)b[at + 2] << 16) | ((uint32_t)b[at + 3] << 24);
    }

    void Put16(Bytes& b, uint16_t v) { b.push_back((uint8_t)v); b.push_back((uint8_t)(v >> 8)); }
    void Put32(Bytes& b, uint32_t v) { for (int k = 0; k < 4; k++) b.push_back((uint8_t)(v >> (8 * k))); }
}

// ---------------------------------------------------------------- zip

Zip::Zip(Bytes bytes) : data(std::move(bytes))
{
    if (data.size() < 22) throw Error(L"The quote is not a valid Word file.", L"InvalidDataException");
    size_t end = data.size() - 22;
    size_t stop = data.size() > 22 + 65535 ? data.size() - 22 - 65535 : 0;
    while (U32(data, end) != 0x06054b50)
    {
        if (end == stop) throw Error(L"The quote is not a valid Word file.", L"InvalidDataException");
        end--;
    }
    uint16_t count = U16(data, end + 10);
    size_t at = U32(data, end + 16);
    for (uint16_t i = 0; i < count; i++)
    {
        if (U32(data, at) != 0x02014b50) throw Error(L"The quote is not a valid Word file.", L"InvalidDataException");
        Entry e;
        e.made = U16(data, at + 4);
        e.needed = U16(data, at + 6);
        e.flags = U16(data, at + 8);
        e.method = U16(data, at + 10);
        e.time = U16(data, at + 12);
        e.date = U16(data, at + 14);
        e.crc = U32(data, at + 16);
        e.packed = U32(data, at + 20);
        e.size = U32(data, at + 24);
        uint16_t nameLength = U16(data, at + 28), extraLength = U16(data, at + 30), commentLength = U16(data, at + 32);
        e.internal = U16(data, at + 36);
        e.external = U32(data, at + 38);
        e.offset = U32(data, at + 42);
        size_t text = at + 46;
        if (text + nameLength + extraLength + commentLength > data.size()) throw Error(L"The quote is not a valid Word file.", L"InvalidDataException");
        e.name.assign((const char*)&data[text], nameLength);
        e.extra.assign((const char*)&data[text + nameLength], extraLength);
        e.comment.assign((const char*)&data[text + nameLength + extraLength], commentLength);
        entries.push_back(e);
        at = text + nameLength + extraLength + commentLength;
    }
}

const Zip::Entry* Zip::Find(const std::string& name) const
{
    for (const Entry& e : entries)
        if (e.name == name) return &e;
    return nullptr;
}

static size_t DataStart(const Bytes& data, const Zip::Entry& e)
{
    if (U32(data, e.offset) != 0x04034b50) throw Error(L"The quote is not a valid Word file.", L"InvalidDataException");
    size_t start = e.offset + 30 + U16(data, e.offset + 26) + U16(data, e.offset + 28);
    if (start + e.packed > data.size()) throw Error(L"The quote is not a valid Word file.", L"InvalidDataException");
    return start;
}

Bytes Zip::Read(const Entry& e) const
{
    size_t start = DataStart(data, e);
    Bytes out;
    if (e.method == 0) out.assign(data.begin() + start, data.begin() + start + e.packed);
    else if (e.method == 8)
    {
        out.reserve(e.size);
        Inflater(data.data() + start, e.packed, out).Run();
    }
    else throw Error(L"A part of the quote uses an unsupported compression.", L"InvalidDataException");
    if (out.size() != e.size || Crc32(out.data(), out.size()) != e.crc)
        throw Error(L"A part of the quote is damaged (" + Widen(e.name) + L").", L"InvalidDataException");
    return out;
}

Bytes Zip::WithEntry(const std::string& name, const Bytes& content) const
{
    Bytes out;
    std::vector<Entry> written;
    bool found = false;
    for (const Entry& source : entries)
    {
        Entry e = source;
        const uint8_t* body;
        size_t bodySize;
        if (e.name == name)
        {
            found = true;
            e.method = 0;
            e.size = e.packed = (uint32_t)content.size();
            e.crc = Crc32(content.data(), content.size());
            e.needed = 10;
            body = content.data();
            bodySize = content.size();
        }
        else
        {
            body = data.data() + DataStart(data, source);
            bodySize = source.packed;
        }
        e.flags &= ~(uint16_t)0x0008;  // Sizes go in the header, so no data descriptor follows.
        e.offset = (uint32_t)out.size();
        Put32(out, 0x04034b50);
        Put16(out, e.needed);
        Put16(out, e.flags);
        Put16(out, e.method);
        Put16(out, e.time);
        Put16(out, e.date);
        Put32(out, e.crc);
        Put32(out, e.packed);
        Put32(out, e.size);
        Put16(out, (uint16_t)e.name.size());
        Put16(out, 0);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), body, body + bodySize);
        written.push_back(e);
    }
    if (!found) throw Error(L"The quote has no " + Widen(name) + L".", L"InvalidDataException");
    uint32_t directory = (uint32_t)out.size();
    for (const Entry& e : written)
    {
        Put32(out, 0x02014b50);
        Put16(out, e.made);
        Put16(out, e.needed);
        Put16(out, e.flags);
        Put16(out, e.method);
        Put16(out, e.time);
        Put16(out, e.date);
        Put32(out, e.crc);
        Put32(out, e.packed);
        Put32(out, e.size);
        Put16(out, (uint16_t)e.name.size());
        Put16(out, (uint16_t)e.extra.size());
        Put16(out, (uint16_t)e.comment.size());
        Put16(out, 0);
        Put16(out, e.internal);
        Put32(out, e.external);
        Put32(out, e.offset);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), e.extra.begin(), e.extra.end());
        out.insert(out.end(), e.comment.begin(), e.comment.end());
    }
    uint32_t directorySize = (uint32_t)out.size() - directory;
    Put32(out, 0x06054b50);
    Put16(out, 0);
    Put16(out, 0);
    Put16(out, (uint16_t)written.size());
    Put16(out, (uint16_t)written.size());
    Put32(out, directorySize);
    Put32(out, directory);
    Put16(out, 0);
    return out;
}
