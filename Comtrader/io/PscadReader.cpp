#include "io/PscadReader.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "io/Import.hpp"

namespace io {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string readAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : text) {
        if (c == '\n' || c == '\r') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

bool pgbLine(const std::string& line) {
    std::size_t i = 0;
    while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
    return line.compare(i, 4, "PGB(") == 0 || lower(line.substr(i, 4)) == "pgb(";
}

struct Channel {
    std::string desc, group, units;
};

// PGB(n) Output Desc="..." Group="..." Max=2.0 Min=-2.0 Units="..."
std::map<int, Channel> readIndex(const std::string& path) {
    std::map<int, Channel> out;
    int lineno = 0;
    for (const std::string& line : lines(readAll(path))) {
        ++lineno;
        if (!pgbLine(line)) continue;
        const std::size_t open = line.find('('), close = line.find(')', open);
        char* end = nullptr;
        const long n = std::strtol(line.c_str() + open + 1, &end, 10);
        if (close == std::string::npos || end != line.c_str() + close || n < 1 || n > 1000000)
            throw std::runtime_error(path + ": line " + std::to_string(lineno) + ": not PGB(n)");
        Channel ch;
        std::size_t i = close + 1;
        while (i < line.size()) {
            while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
            std::size_t k = i;
            while (k < line.size() && line[k] != '=' && !std::isspace(static_cast<unsigned char>(line[k]))) ++k;
            const std::string key = lower(line.substr(i, k - i));
            if (k >= line.size() || line[k] != '=') { i = k; continue; }  // a word alone ("Output")
            std::string value;
            i = k + 1;
            if (i < line.size() && line[i] == '"') {
                const std::size_t q = line.find('"', i + 1);
                value = line.substr(i + 1, (q == std::string::npos ? line.size() : q) - i - 1);
                i = q == std::string::npos ? line.size() : q + 1;
            } else {
                std::size_t e = i;
                while (e < line.size() && !std::isspace(static_cast<unsigned char>(line[e]))) ++e;
                value = line.substr(i, e - i);
                i = e;
            }
            if (key == "desc") ch.desc = value;
            else if (key == "group") ch.group = value;
            else if (key == "units") ch.units = value;
        }
        if (out.count(static_cast<int>(n)) != 0)
            throw std::runtime_error(path + ": line " + std::to_string(lineno) + ": PGB(" + std::to_string(n) + ") twice");
        out[static_cast<int>(n)] = ch;
    }
    if (out.empty()) throw std::runtime_error(path + ": no PGB lines: not a PSCAD index");
    int k = 0;
    for (const auto& [n, ch] : out) {
        (void)ch;
        if (n != ++k) throw std::runtime_error(path + ": no PGB(" + std::to_string(k) + ")");
    }
    return out;
}

// The numbers of a line: apart by spaces, or by the sign that starts the
// next one in a field too narrow for a space (1.0E-01-2.0E-01); 1.0D+00
// as Fortran writes a double. False when it holds anything else.
bool numbers(const std::string& line, std::vector<double>& out) {
    out.clear();
    std::string tok;
    auto flush = [&]() {
        if (tok.empty()) return true;
        for (char& c : tok) if (c == 'D' || c == 'd') c = 'E';
        char* end = nullptr;
        const double v = std::strtod(tok.c_str(), &end);
        if (end == tok.c_str() || *end != '\0') return false;
        out.push_back(v);
        tok.clear();
        return true;
    };
    for (char c : line) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == ',') {
            if (!flush()) return false;
            continue;
        }
        if ((c == '-' || c == '+') && !tok.empty()) {
            const char p = tok.back();
            if (p != 'E' && p != 'e' && p != 'D' && p != 'd')
                if (!flush()) return false;
        }
        tok.push_back(c);
    }
    return flush() && !out.empty();
}

// NAME_01.out, NAME_02.out... beside NAME.inf, in their order
std::vector<fs::path> outFiles(const fs::path& inf) {
    const std::string stem = lower(inf.stem().string()) + "_";
    std::vector<std::pair<long, fs::path>> found;
    std::error_code ec;
    const fs::path dir = inf.parent_path().empty() ? fs::path(".") : inf.parent_path();
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        const std::string name = lower(e.path().filename().string());
        if (name.size() <= stem.size() + 4 || name.compare(0, stem.size(), stem) != 0 ||
            name.compare(name.size() - 4, 4, ".out") != 0)
            continue;
        const std::string digits = name.substr(stem.size(), name.size() - stem.size() - 4);
        if (digits.empty() || !std::all_of(digits.begin(), digits.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
            continue;
        found.emplace_back(std::stol(digits), e.path());
    }
    std::sort(found.begin(), found.end());
    std::vector<fs::path> out;
    for (auto& f : found) out.push_back(f.second);
    return out;
}

}  // namespace

std::string PscadReader::index(const std::string& path) {
    const fs::path p(path);
    const std::string ext = lower(p.extension().string());
    if (ext == ".inf") return path;
    if (ext != ".out") return "";
    // NAME_01.out -> NAME.inf
    std::string stem = p.stem().string();
    const std::size_t u = stem.rfind('_');
    if (u == std::string::npos || u + 1 >= stem.size() ||
        !std::all_of(stem.begin() + static_cast<long>(u) + 1, stem.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
        return "";
    stem.resize(u);
    for (const char* e : {".inf", ".INF", ".Inf"}) {
        const fs::path inf = p.parent_path() / (stem + e);
        std::error_code ec;
        if (fs::is_regular_file(inf, ec)) return inf.string();
    }
    return "";
}

bool PscadReader::matches(const std::string& path) {
    const std::string inf = index(path);
    if (inf.empty()) return false;
    std::ifstream in(inf, std::ios::binary);
    if (!in) return false;
    std::string head(4096, '\0');
    in.read(head.data(), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<std::size_t>(in.gcount()));
    for (const std::string& line : lines(head))
        if (pgbLine(line)) return true;
    return false;
}

Json PscadReader::import(const std::string& path, const std::string& record, const fs::path& record_dir) {
    const std::string inf = index(path);
    if (inf.empty()) throw std::runtime_error(path + ": no PSCAD index (.inf) for it");
    const std::map<int, Channel> channels = readIndex(inf);
    const std::vector<fs::path> outs = outFiles(inf);
    if (outs.empty())
        throw std::runtime_error(inf + ": no " + fs::path(inf).stem().string() + "_01.out beside it");

    std::vector<double> time;
    std::vector<std::vector<double>> cols;
    std::vector<double> row;
    for (std::size_t f = 0; f < outs.size(); ++f) {
        const std::string name = outs[f].string();
        std::vector<std::vector<double>> here;
        std::size_t rows = 0;
        int lineno = 0;
        for (const std::string& line : lines(readAll(name))) {
            ++lineno;
            if (!numbers(line, row)) {
                if (rows == 0) continue;  // a header
                throw std::runtime_error(name + ": line " + std::to_string(lineno) + " is not numbers");
            }
            if (here.empty()) {
                if (row.size() < 2) throw std::runtime_error(name + ": a time and no channels");
                here.resize(row.size());
            }
            if (row.size() != here.size())
                throw std::runtime_error(name + ": line " + std::to_string(lineno) + " has " + std::to_string(row.size()) +
                                         " numbers, the others " + std::to_string(here.size()));
            for (std::size_t c = 0; c < row.size(); ++c) here[c].push_back(row[c]);
            ++rows;
        }
        if (rows == 0) throw std::runtime_error(name + ": no samples");
        if (f == 0) {
            time = here[0];
        } else {
            if (here[0].size() != time.size())
                throw std::runtime_error(name + ": " + std::to_string(here[0].size()) + " samples, " +
                                         outs[0].filename().string() + " " + std::to_string(time.size()));
        }
        for (std::size_t c = 1; c < here.size(); ++c) cols.push_back(std::move(here[c]));
    }
    if (cols.size() != channels.size())
        throw std::runtime_error(inf + " names " + std::to_string(channels.size()) + " channels, the .out files hold " +
                                 std::to_string(cols.size()));
    const TimeBase tb = uniformTime(time, outs[0].string() + ": the time");

    ImportRecord rec;
    rec.record = record;
    rec.format = "pscad";
    rec.file = inf;
    rec.station = fs::path(inf).stem().string();
    rec.device = "PSCAD";
    rec.sample_rate = tb.rate;
    rec.start = tb.start;
    Json source = Json::object();
    source.put("revision", "PSCAD");
    Json files = Json::array();
    for (const fs::path& o : outs) files.push(o.string());
    source.put("out", files);
    // a Desc in two groups (Ia of two breakers): named with its group
    std::map<std::string, int> uses;
    for (const auto& [n, ch] : channels) uses[ch.desc]++;
    Json groups = Json::object();
    std::size_t c = 0;
    for (const auto& [n, ch] : channels) {
        std::string name = ch.desc.empty() ? "PGB" + std::to_string(n) : ch.desc;
        if (!ch.desc.empty() && uses[ch.desc] > 1 && !ch.group.empty()) name += "_" + ch.group;
        std::replace(name.begin(), name.end(), ':', '_');
        std::vector<double>& v = cols[c++];
        bool zero = false, one = false, binary = true;
        for (double x : v) {
            if (x == 0.0) zero = true;
            else if (x == 1.0) one = true;
            else { binary = false; break; }
        }
        if (binary && zero && one) {
            ImportDigital d;
            d.name = name;
            for (double x : v) d.states.push_back(x != 0.0 ? 1 : 0);
            rec.digital.push_back(std::move(d));
        } else {
            rec.analog.push_back({name, ch.units, std::move(v)});
        }
        if (!ch.group.empty()) groups.put(name, ch.group);
    }
    source.put("groups", groups);
    rec.source = source;
    return writeStore(std::move(rec), record_dir);
}

}  // namespace io
