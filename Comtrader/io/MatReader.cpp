#include "io/MatReader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "io/Import.hpp"
#include "io/Inflate.hpp"

// The Level 5 MAT-file (MATLAB 5 to 7, "MAT-File Format", The MathWorks):
// a header of 128 bytes, then one data element a variable: a tag (its type
// and its size in bytes, or, in four bytes, a small element and its data)
// and its data, to a multiple of 8 bytes. A variable is a miMATRIX: its
// flags (class, complex, logical), its dimensions, its name, then by its
// class the numbers (real, then imaginary), the fields of a structure, the
// cells of a cell array. -v7 keeps each variable in a miCOMPRESSED element,
// a zlib stream of the miMATRIX. Level 4 (-v4): each matrix a header of five
// numbers (type, rows, columns, imaginary, name length), its name and its
// numbers by columns.
namespace io {

namespace {

enum : std::uint32_t {
    miINT8 = 1, miUINT8 = 2, miINT16 = 3, miUINT16 = 4, miINT32 = 5, miUINT32 = 6, miSINGLE = 7,
    miDOUBLE = 9, miINT64 = 12, miUINT64 = 13, miMATRIX = 14, miCOMPRESSED = 15, miUTF8 = 16,
    miUTF16 = 17, miUTF32 = 18
};

enum : int {
    mxCELL = 1, mxSTRUCT = 2, mxOBJECT = 3, mxCHAR = 4, mxSPARSE = 5, mxDOUBLE = 6, mxUINT64 = 15,
    mxFUNCTION = 16, mxOPAQUE = 17
};

constexpr int kDepth = 32;  // structures in structures: deeper is a damaged file

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string fmt(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}

// A variable as read: numbers, text, or what a structure or a cell holds.
struct Var {
    std::string name;
    int cls = 0;
    bool logical = false, complex = false;
    std::vector<std::size_t> dims;
    std::vector<double> re;
    std::string text;
    std::vector<std::string> fields;   // a structure's field names
    std::vector<Var> items;            // a structure's (element by element, field by field), a cell's
    std::size_t count() const {
        std::size_t n = 1;
        for (std::size_t d : dims) n *= d;
        return dims.empty() ? 0 : n;
    }
};

class Mat5 {
public:
    Mat5(std::string path, bool swap) : path_(std::move(path)), swap_(swap) {}

    // the variables of a whole file (after its header)
    std::vector<Var> file(const unsigned char* p, std::size_t n) {
        std::vector<Var> out;
        std::size_t pos = 0;
        while (pos + 8 <= n) {
            const Elem e = tag(p, pos, n, true);
            if (e.type == miCOMPRESSED) {
                compressed_ = true;
                const std::string raw = inflateZlib(e.data, e.size);
                const auto* q = reinterpret_cast<const unsigned char*>(raw.data());
                std::size_t at = 0;
                if (raw.size() < 8) continue;
                const Elem m = tag(q, at, raw.size(), true);
                if (m.type == miMATRIX) out.push_back(matrix(m, 0));
            } else if (e.type == miMATRIX) {
                out.push_back(matrix(e, 0));
            }
        }
        return out;
    }
    bool compressed() const { return compressed_; }

private:
    struct Elem {
        std::uint32_t type = 0;
        const unsigned char* data = nullptr;
        std::size_t size = 0;
    };

    [[noreturn]] void bad(const std::string& why) const {
        throw std::runtime_error(path_ + ": not a MAT-file it can read (" + why + ")");
    }

    std::uint16_t u16(const unsigned char* p) const {
        return swap_ ? static_cast<std::uint16_t>((p[0] << 8) | p[1]) : static_cast<std::uint16_t>(p[0] | (p[1] << 8));
    }
    std::uint32_t u32(const unsigned char* p) const {
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(p[swap_ ? 3 - i : i]) << (8 * i);
        return v;
    }
    std::uint64_t u64(const unsigned char* p) const {
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(p[swap_ ? 7 - i : i]) << (8 * i);
        return v;
    }

    Elem tag(const unsigned char* p, std::size_t& pos, std::size_t end, bool top = false) const {
        if (pos + 8 > end) bad("an element cut short");
        Elem e;
        const std::uint32_t first = u32(p + pos);
        if ((first >> 16) != 0 && !top) {
            // a small element: its size and type in four bytes, its data in the next four
            e.type = first & 0xFFFFu;
            e.size = first >> 16;
            if (e.size > 4) bad("a small element of more than 4 bytes");
            e.data = p + pos + 4;
            pos += 8;
            return e;
        }
        e.type = first;
        e.size = u32(p + pos + 4);
        if (e.size > end - pos - 8) bad("an element longer than the file");
        e.data = p + pos + 8;
        const std::size_t padded = e.type == miCOMPRESSED ? e.size : (e.size + 7) / 8 * 8;
        pos += 8 + std::min(padded, end - pos - 8);
        return e;
    }

    static std::size_t width(std::uint32_t type) {
        switch (type) {
            case miINT8: case miUINT8: case miUTF8: return 1;
            case miINT16: case miUINT16: case miUTF16: return 2;
            case miINT32: case miUINT32: case miSINGLE: case miUTF32: return 4;
            case miDOUBLE: case miINT64: case miUINT64: return 8;
            default: return 0;
        }
    }

    std::vector<double> numbers(const Elem& e) const {
        const std::size_t w = width(e.type);
        if (w == 0) bad("numbers of type " + std::to_string(e.type));
        const std::size_t n = e.size / w;
        std::vector<double> v(n);
        for (std::size_t i = 0; i < n; ++i) {
            const unsigned char* q = e.data + i * w;
            switch (e.type) {
                case miINT8: v[i] = static_cast<std::int8_t>(q[0]); break;
                case miUINT8: case miUTF8: v[i] = q[0]; break;
                case miINT16: v[i] = static_cast<std::int16_t>(u16(q)); break;
                case miUINT16: case miUTF16: v[i] = u16(q); break;
                case miINT32: v[i] = static_cast<std::int32_t>(u32(q)); break;
                case miUINT32: case miUTF32: v[i] = u32(q); break;
                case miINT64: v[i] = static_cast<double>(static_cast<std::int64_t>(u64(q))); break;
                case miUINT64: v[i] = static_cast<double>(u64(q)); break;
                case miSINGLE: {
                    const std::uint32_t b = u32(q);
                    float f;
                    std::memcpy(&f, &b, 4);
                    v[i] = f;
                    break;
                }
                default: {
                    const std::uint64_t b = u64(q);
                    double d;
                    std::memcpy(&d, &b, 8);
                    v[i] = d;
                }
            }
        }
        return v;
    }

    std::string chars(const Elem& e) const {
        std::string s;
        if (e.type == miINT8 || e.type == miUINT8 || e.type == miUTF8) {
            s.assign(reinterpret_cast<const char*>(e.data), e.size);
        } else {
            for (double c : numbers(e)) s.push_back(c < 128 && c >= 0 ? static_cast<char>(c) : '?');
        }
        while (!s.empty() && s.back() == '\0') s.pop_back();
        return s;
    }

    Var matrix(const Elem& m, int depth) {
        if (depth > kDepth) bad("structures nested too deep");
        Var v;
        if (m.size == 0) return v;  // an empty cell
        std::size_t pos = 0;
        const unsigned char* p = m.data;
        const std::size_t end = m.size;
        const Elem flags = tag(p, pos, end);
        if (flags.size < 4) bad("a variable with no flags");
        const std::uint32_t f = u32(flags.data);
        v.cls = static_cast<int>(f & 0xFF);
        v.complex = (f & 0x800) != 0;
        v.logical = (f & 0x200) != 0;
        if (v.cls == mxOPAQUE || v.cls == mxOBJECT || v.cls == mxFUNCTION) {
            // an object: its name, at least, for the message
            if (v.cls == mxOPAQUE) {
                const Elem name = tag(p, pos, end);
                v.name = chars(name);
            }
            return v;
        }
        const Elem dims = tag(p, pos, end);
        for (double d : numbers(dims)) v.dims.push_back(d > 0 ? static_cast<std::size_t>(d) : 0);
        v.name = chars(tag(p, pos, end));
        if (v.cls == mxSPARSE) return v;
        const std::size_t count = v.count();
        if (v.cls == mxSTRUCT) {
            const Elem len = tag(p, pos, end);
            const std::vector<double> l = numbers(len);
            const std::size_t fl = l.empty() ? 0 : static_cast<std::size_t>(l[0]);
            const Elem names = tag(p, pos, end);
            if (fl > 0)
                for (std::size_t i = 0; i + fl <= names.size; i += fl) {
                    std::string n(reinterpret_cast<const char*>(names.data + i), fl);
                    n.resize(std::strlen(n.c_str()));
                    v.fields.push_back(n);
                }
            for (std::size_t k = 0; k < count * v.fields.size() && pos < end; ++k) {
                const Elem e = tag(p, pos, end);
                Var item = e.type == miMATRIX ? matrix(e, depth + 1) : Var{};
                item.name = v.fields[k % v.fields.size()];
                v.items.push_back(std::move(item));
            }
            return v;
        }
        if (v.cls == mxCELL) {
            for (std::size_t k = 0; k < count && pos < end; ++k) {
                const Elem e = tag(p, pos, end);
                v.items.push_back(e.type == miMATRIX ? matrix(e, depth + 1) : Var{});
            }
            return v;
        }
        if (pos >= end) return v;
        const Elem real = tag(p, pos, end);
        if (v.cls == mxCHAR) {
            v.text = chars(real);
            return v;
        }
        v.re = numbers(real);
        if (v.re.size() != count) bad(v.name + " holds " + std::to_string(v.re.size()) + " numbers for " +
                                      std::to_string(count));
        return v;
    }

    std::string path_;
    bool swap_;
    bool compressed_ = false;
};

// Level 4: matrices one after the other, no structures.
std::vector<Var> mat4(const std::string& path, const std::string& b) {
    std::vector<Var> out;
    std::size_t pos = 0;
    const auto* p = reinterpret_cast<const unsigned char*>(b.data());
    while (pos + 20 <= b.size()) {
        std::int32_t h[5];
        bool big = false;
        std::memcpy(h, p + pos, 20);
        if (h[0] < 0 || h[0] > 4052) {
            big = true;
            for (std::int32_t& x : h) {
                const auto u = static_cast<std::uint32_t>(x);
                x = static_cast<std::int32_t>((u >> 24) | ((u >> 8) & 0xFF00u) | ((u << 8) & 0xFF0000u) | (u << 24));
            }
        }
        const int type = h[0], mopt_m = type / 1000, prec = (type / 10) % 10, kind = type % 10;
        if (type < 0 || type > 4052 || (type / 100) % 10 != 0 || prec > 5 || kind > 2 || h[1] < 0 || h[2] < 0 ||
            h[4] < 1 || h[4] > 4096 || (mopt_m != 0 && mopt_m != 1) || (mopt_m == 1) != big)
            throw std::runtime_error(path + ": not a MAT-file it can read (MATLAB 4, 5 to 7: a header it does not know)");
        static const std::size_t widths[6] = {8, 4, 4, 2, 2, 1};
        const std::size_t w = widths[prec];
        const std::size_t count = static_cast<std::size_t>(h[1]) * static_cast<std::size_t>(h[2]);
        if (h[2] != 0 && (count / static_cast<std::size_t>(h[2]) != static_cast<std::size_t>(h[1]) || count > b.size()))
            throw std::runtime_error(path + ": a MATLAB 4 matrix cut short");
        const std::size_t need = 20 + static_cast<std::size_t>(h[4]) + count * w * (h[3] ? 2 : 1);
        if (need > b.size() - pos) throw std::runtime_error(path + ": a MATLAB 4 matrix cut short");
        Var v;
        v.name = std::string(b.data() + pos + 20, static_cast<std::size_t>(h[4]));
        v.name.resize(std::strlen(v.name.c_str()));
        v.dims = {static_cast<std::size_t>(h[1]), static_cast<std::size_t>(h[2])};
        v.complex = h[3] != 0;
        v.cls = kind == 1 ? mxCHAR : kind == 2 ? mxSPARSE : mxDOUBLE;
        const unsigned char* q = p + pos + 20 + h[4];
        v.re.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            unsigned char x[8];
            for (std::size_t k = 0; k < w; ++k) x[k] = q[i * w + (big ? w - 1 - k : k)];
            switch (prec) {
                case 0: { double d; std::memcpy(&d, x, 8); v.re[i] = d; break; }
                case 1: { float f; std::memcpy(&f, x, 4); v.re[i] = f; break; }
                case 2: { std::int32_t k; std::memcpy(&k, x, 4); v.re[i] = k; break; }
                case 3: { std::int16_t k; std::memcpy(&k, x, 2); v.re[i] = k; break; }
                case 4: { std::uint16_t k; std::memcpy(&k, x, 2); v.re[i] = k; break; }
                default: v.re[i] = x[0];
            }
        }
        if (kind == 1) {
            for (double c : v.re) v.text.push_back(static_cast<char>(c));
            v.re.clear();
        }
        out.push_back(std::move(v));
        pos += need;
    }
    return out;
}

// Variables flattened into series of numbers and single numbers, by path.
struct Series {
    std::string name;
    std::vector<double> v;
    bool logical = false;
};
struct Flat {
    std::vector<Series> series;
    std::map<std::string, double> scalars;   // by the last part of the name, lower case
    std::vector<std::string> skipped;
};

std::string leaf(const std::string& name) {
    const std::size_t dot = name.rfind('.');
    return lower(dot == std::string::npos ? name : name.substr(dot + 1));
}

const Var* field(const Var& s, std::size_t element, const std::string& name) {
    const std::size_t nf = s.fields.size();
    for (std::size_t f = 0; f < nf; ++f)
        if (s.fields[f] == name && element * nf + f < s.items.size()) return &s.items[element * nf + f];
    return nullptr;
}

void numeric(const Var& v, const std::string& path, Flat& out) {
    const std::size_t count = v.count();
    if (count == 0) return;
    if (v.complex) { out.skipped.push_back(path + " (complex numbers)"); return; }
    if (count == 1) {
        out.scalars.emplace(leaf(path), v.re[0]);
        return;
    }
    if (v.dims.size() > 2) {
        std::size_t big = 0;
        for (std::size_t d : v.dims) big += d > 1;
        if (big > 2) { out.skipped.push_back(path + " (" + std::to_string(v.dims.size()) + "-D)"); return; }
    }
    // the two sides that are not 1
    std::vector<std::size_t> sides;
    for (std::size_t d : v.dims) if (d > 1) sides.push_back(d);
    if (sides.size() == 1) {
        out.series.push_back({path, v.re, v.logical});
        return;
    }
    const std::size_t rows = sides[0], cols = sides[1];
    if (rows >= cols) {
        for (std::size_t c = 0; c < cols; ++c)
            out.series.push_back({path + "_" + std::to_string(c + 1),
                                  std::vector<double>(v.re.begin() + static_cast<long>(c * rows),
                                                      v.re.begin() + static_cast<long>((c + 1) * rows)),
                                  v.logical});
    } else {
        for (std::size_t r = 0; r < rows; ++r) {
            Series s{path + "_" + std::to_string(r + 1), std::vector<double>(cols), v.logical};
            for (std::size_t i = 0; i < cols; ++i) s.v[i] = v.re[i * rows + r];
            out.series.push_back(std::move(s));
        }
    }
}

void flatten(const Var& v, const std::string& path, Flat& out, int depth) {
    if (depth > kDepth) return;
    switch (v.cls) {
        case 0: case mxCHAR:
            return;  // nothing, or text
        case mxSPARSE:
            out.skipped.push_back(path + " (a sparse matrix)");
            return;
        case mxOBJECT: case mxOPAQUE: case mxFUNCTION:
            out.skipped.push_back(path + " (a MATLAB object: timeseries, timetable, a Simulink Dataset...; "
                                         "save its numbers as vectors)");
            return;
        case mxCELL: {
            const std::size_t n = v.items.size();
            for (std::size_t k = 0; k < n; ++k)
                flatten(v.items[k], n == 1 ? path : path + "_" + std::to_string(k + 1), out, depth + 1);
            return;
        }
        case mxSTRUCT: {
            const std::size_t count = v.count(), nf = v.fields.size();
            if (nf == 0) return;
            // Simulink's structure with time: time, and signals(k).values by label
            const Var* sig = count == 1 ? field(v, 0, "signals") : nullptr;
            if (sig != nullptr && sig->cls == mxSTRUCT && field(*sig, 0, "values") != nullptr) {
                if (const Var* t = field(v, 0, "time")) flatten(*t, path + ".time", out, depth + 1);
                const std::size_t ns = sig->count();
                for (std::size_t k = 0; k < ns; ++k) {
                    std::string label;
                    if (const Var* l = field(*sig, k, "label")) label = l->text;
                    if (label.empty())
                        if (const Var* b = field(*sig, k, "blockName"); b != nullptr && !b->text.empty())
                            label = b->text.substr(b->text.rfind('/') + 1);
                    if (label.empty()) label = ns == 1 ? path : path + "_" + std::to_string(k + 1);
                    if (const Var* values = field(*sig, k, "values")) numeric(*values, label, out);
                }
                return;
            }
            for (std::size_t e = 0; e < count; ++e)
                for (std::size_t f = 0; f < nf && e * nf + f < v.items.size(); ++f)
                    flatten(v.items[e * nf + f],
                            (count == 1 ? path : path + "_" + std::to_string(e + 1)) + "." + v.fields[f], out,
                            depth + 1);
            return;
        }
        default:
            if (v.cls >= mxDOUBLE && v.cls <= mxUINT64) numeric(v, path, out);
    }
}

bool among(const std::string& name, std::initializer_list<const char*> names) {
    for (const char* n : names)
        if (name == n) return true;
    return false;
}

}  // namespace

bool MatReader::matches(const std::string& path) { return lower(fs::path(path).extension().string()) == ".mat"; }

Json MatReader::import(const std::string& path, const std::string& record, const fs::path& record_dir,
                       double sample_rate) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    const std::string b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    std::vector<Var> vars;
    std::string revision, header;
    if (b.size() >= 128 && b.compare(0, 6, "MATLAB") == 0) {
        header = b.substr(0, 116);
        while (!header.empty() && (header.back() == ' ' || header.back() == '\0')) header.pop_back();
        const auto* u = reinterpret_cast<const unsigned char*>(b.data());
        const std::uint16_t version = static_cast<std::uint16_t>(u[124] | (u[125] << 8));
        if (header.compare(0, 10, "MATLAB 7.3") == 0 || version == 0x0200 || version == 0x0002 ||
            (b.size() > 520 && b.compare(512, 4, "\x89HDF") == 0))
            throw std::runtime_error(path + ": a MATLAB 7.3 file, which is HDF5, another format: save it with "
                                            "save(FILE, ..., '-v7')");
        bool swap;
        if (b[126] == 'I' && b[127] == 'M') swap = false;
        else if (b[126] == 'M' && b[127] == 'I') swap = true;
        else throw std::runtime_error(path + ": not a MAT-file it can read (no byte order in its header)");
        Mat5 m(path, swap);
        vars = m.file(u + 128, b.size() - 128);
        revision = m.compressed() ? "MAT v7" : "MAT v5";
    } else {
        vars = mat4(path, b);
        revision = "MAT v4";
    }
    if (vars.empty()) throw std::runtime_error(path + ": no variables in it");

    Flat flat;
    for (const Var& v : vars) {
        if (v.name.rfind("__", 0) == 0) continue;  // MATLAB's own (__function_workspace__)
        flatten(v, v.name, flat, 0);
    }
    if (flat.series.empty())
        throw std::runtime_error(path + ": no vectors of numbers in it" +
                                 (flat.skipped.empty() ? std::string() : " (it has " + flat.skipped.front() + ")"));

    // the time: a vector named so; the length of the most channels wins
    auto isTime = [](const Series& s) {
        return !s.logical && among(leaf(s.name), {"t", "time", "tout", "times", "timestamp", "time_s", "t_s"});
    };
    auto lengthCount = [&](std::size_t n) {
        std::size_t k = 0;
        for (const Series& s : flat.series) k += !isTime(s) && s.v.size() == n;
        return k;
    };
    int tidx = -1;
    std::size_t best = 0;
    for (std::size_t i = 0; i < flat.series.size(); ++i)
        if (isTime(flat.series[i]) && flat.series[i].v.size() >= 2) {
            const std::size_t k = lengthCount(flat.series[i].v.size());
            if (k > best || tidx < 0) { best = k; tidx = static_cast<int>(i); }
        }

    ImportRecord rec;
    rec.record = record;
    rec.format = "matlab";
    rec.file = path;
    rec.station = fs::path(path).stem().string();
    Json source = Json::object();
    source.put("revision", revision);
    if (!header.empty()) source.put("header", header);

    // the rate, or the step, in a number of its own
    double given = 0.0;
    std::string given_by;
    for (const auto& [name, value] : flat.scalars) {
        if (!(value > 0) || !std::isfinite(value)) continue;
        if (among(name, {"fs", "fsamp", "fsample", "sample_rate", "samplerate", "sampling_rate", "samplingrate",
                         "sampling_frequency", "srate"})) {
            given = value; given_by = name; break;
        }
        if (among(name, {"dt", "ts", "tsample", "sample_time", "sampletime", "step", "timestep", "time_step"})) {
            given = 1.0 / value; given_by = name; break;
        }
    }
    for (const auto& [name, value] : flat.scalars)
        if (among(name, {"f0", "fn", "fnom", "f_nom", "fnominal", "f_nominal", "nominal_frequency",
                         "line_frequency", "freq", "frequency", "fsys", "f_sys"}) && value > 1 && value < 1000) {
            rec.line_frequency = value;
            source.put("frequency_from", name);
            break;
        }

    // no time and no rate: a matrix whose first column is a time, [t ia ib ic]
    if (tidx < 0 && !(given > 0) && !(sample_rate > 0)) {
        for (std::size_t i = 0; i < flat.series.size() && tidx < 0; ++i) {
            const std::string& n = flat.series[i].name;
            if (n.size() < 3 || n.compare(n.size() - 2, 2, "_1") != 0) continue;
            try {
                (void)uniformTime(flat.series[i].v, n);
                tidx = static_cast<int>(i);
            } catch (const std::exception&) {
            }
        }
    }

    std::size_t n = 0;
    if (tidx >= 0) {
        const Series& t = flat.series[static_cast<std::size_t>(tidx)];
        const TimeBase tb = uniformTime(t.v, path + ": the time (" + t.name + ")");
        if (sample_rate > 0 && std::abs(sample_rate - tb.rate) > 1e-3 * tb.rate)
            throw std::runtime_error(path + ": its time says " + fmt(tb.rate) + " Hz, not the " + fmt(sample_rate) +
                                     " Hz given");
        rec.sample_rate = tb.rate;
        rec.start = tb.start;
        n = t.v.size();
        source.put("time", t.name);
    } else {
        if (sample_rate > 0 && given > 0 && std::abs(sample_rate - given) > 1e-3 * given)
            throw std::runtime_error(path + ": its " + given_by + " says " + fmt(given) + " Hz, not the " +
                                     fmt(sample_rate) + " Hz given");
        rec.sample_rate = sample_rate > 0 ? sample_rate : given;
        if (!(rec.sample_rate > 0))
            throw std::runtime_error(path + ": no time in it (no vector named t, time or tout, no rate named fs, no "
                                            "step named dt): give its rate: comtrader open FILE --rate HZ");
        if (given > 0) source.put("rate_from", given_by);
        // the length of the most channels (the longer, if two tie)
        for (const Series& s : flat.series) {
            const std::size_t k = lengthCount(s.v.size());
            if (k > lengthCount(n) || (k == lengthCount(n) && s.v.size() > n)) n = s.v.size();
        }
        source.put("time", "");
    }

    // the channels: those as long as the time
    Json skipped = Json::array();
    for (const std::string& s : flat.skipped) skipped.push(s);
    for (std::size_t i = 0; i < flat.series.size(); ++i) {
        if (static_cast<int>(i) == tidx) continue;
        Series& s = flat.series[i];
        if (s.v.size() != n) {
            if (!isTime(s))
                skipped.push(s.name + " (" + std::to_string(s.v.size()) + " samples, the time has " + std::to_string(n) + ")");
            continue;
        }
        if (isTime(s)) continue;  // another time of the same length
        bool zero = false, one = false, binary = true;
        for (double x : s.v) {
            if (x == 0.0) zero = true;
            else if (x == 1.0) one = true;
            else { binary = false; break; }
        }
        if (s.logical || (binary && zero && one)) {
            ImportDigital d;
            d.name = s.name;
            d.states.reserve(n);
            for (double x : s.v) d.states.push_back(x != 0.0 ? 1 : 0);
            rec.digital.push_back(std::move(d));
        } else {
            ImportAnalog a;
            a.name = s.name;
            a.values = std::move(s.v);
            rec.analog.push_back(std::move(a));
        }
    }
    if (rec.analog.empty() && rec.digital.empty())
        throw std::runtime_error(path + ": no vector as long as its time (" + std::to_string(n) + " samples)");
    source.put("skipped", skipped);
    rec.source = source;
    return writeStore(std::move(rec), record_dir);
}

}  // namespace io
