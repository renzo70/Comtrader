#include "io/PowerFactoryReader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "io/CsvTable.hpp"
#include "io/Import.hpp"

namespace io {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string unquote(std::string s) {
    s = trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    return s;
}

std::string fmt(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}

// "s:speed in p.u.": a letter, a colon, the variable
bool variable(const std::string& field) {
    const std::string f = unquote(field);
    return f.size() >= 3 && std::isalpha(static_cast<unsigned char>(f[0])) && f[1] == ':' &&
           !std::isspace(static_cast<unsigned char>(f[2]));
}

bool variableRow(const std::vector<std::string>& fields) {
    std::size_t n = 0;
    for (const std::string& f : fields) {
        if (trim(f).empty()) continue;
        if (!variable(f)) return false;
        ++n;
    }
    return n >= 2;
}

std::vector<std::string> split(const std::string& line, char sep) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false;
    for (char c : line) {
        if (c == '"') { quoted = !quoted; continue; }
        if (c == sep && !quoted) { out.push_back(cur); cur.clear(); continue; }
        cur.push_back(c);
    }
    out.push_back(cur);
    return out;
}

// "s:speed in p.u." -> speed, p.u.; "m:U1l:bus1 in kV" -> U1l_bus1, kV
void variableAndUnit(const std::string& field, std::string& var, std::string& unit) {
    std::string f = unquote(field);
    unit.clear();
    if (const std::size_t in = f.rfind(" in "); in != std::string::npos) {
        unit = trim(f.substr(in + 4));
        f = trim(f.substr(0, in));
    }
    if (f.size() >= 2 && std::isalpha(static_cast<unsigned char>(f[0])) && f[1] == ':') f = f.substr(2);
    std::replace(f.begin(), f.end(), ':', '_');
    var = f;
}

// "Grid\G1.ElmSym" -> G1
std::string objectName(const std::string& field) {
    std::string f = unquote(field);
    if (const std::size_t bs = f.find_last_of("\\/"); bs != std::string::npos) f = f.substr(bs + 1);
    if (const std::size_t dot = f.rfind('.'); dot != std::string::npos && dot + 4 <= f.size()) {
        const std::string cls = f.substr(dot + 1);
        // a class: Elm..., Sta..., Ind..., Typ... (three letters, a capital first, then more)
        if (std::isupper(static_cast<unsigned char>(cls[0])) &&
            std::all_of(cls.begin(), cls.end(), [](char c) { return std::isalpha(static_cast<unsigned char>(c)); }))
            f = f.substr(0, dot);
    }
    std::replace(f.begin(), f.end(), ':', '_');
    return trim(f);
}

double timeScale(const std::string& unit, const std::string& path) {
    if (unit.empty() || unit == "s") return 1.0;
    if (unit == "ms") return 1e-3;
    if (unit == "us" || unit == "µs" || unit == "μs") return 1e-6;
    if (unit == "min") return 60.0;
    if (unit == "h") return 3600.0;
    throw std::runtime_error(path + ": the time is in '" + unit + "', not a unit of time it knows");
}

}  // namespace

bool PowerFactoryReader::matches(const std::string& path) {
    const std::string ext = lower(fs::path(path).extension().string());
    if (ext != ".csv" && ext != ".txt" && ext != ".tsv") return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string head(8192, '\0');
    in.read(head.data(), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<std::size_t>(in.gcount()));
    if (head.size() >= 3 && head.compare(0, 3, "\xEF\xBB\xBF") == 0) head.erase(0, 3);
    std::vector<std::string> lines;
    std::string cur;
    for (char c : head) {
        if (c == '\n' || c == '\r') {
            if (!trim(cur).empty()) lines.push_back(cur);
            cur.clear();
            if (lines.size() == 2) break;
        } else {
            cur.push_back(c);
        }
    }
    if (lines.size() < 2) return false;
    // the row of variables, first or second (under the row of objects)
    for (const char sep : {',', ';', '\t'})
        for (std::size_t k = 0; k < 2; ++k)
            if (variableRow(split(lines[k], sep))) return true;
    return false;
}

Json PowerFactoryReader::import(const std::string& path, const std::string& record, const fs::path& record_dir) {
    detail::CsvTable tb = detail::readCsvTable(path);
    if (tb.above.empty() || !variableRow(tb.above.back()) || tb.stamped)
        throw std::runtime_error(path + ": not PowerFactory's export (a row of variables, b:tnow in s..., over the numbers)");
    const std::vector<std::string>& vars = tb.above.back();
    const std::vector<std::string>* objects = tb.above.size() >= 2 ? &tb.above[tb.above.size() - 2] : nullptr;
    const std::size_t ncol = tb.ncol, n_in = tb.rows();
    if (ncol < 2) throw std::runtime_error(path + ": a time and no channels");

    std::string tvar, tunit;
    variableAndUnit(vars[0], tvar, tunit);
    const double scale = timeScale(tunit, path);
    std::vector<double> t(n_in);
    for (std::size_t i = 0; i < n_in; ++i) t[i] = tb.col[0][i] * scale;

    // an instant written twice (an event): its second value
    std::vector<std::size_t> keep;
    std::size_t twice = 0;
    for (std::size_t i = 0; i < n_in; ++i) {
        if (!std::isfinite(t[i])) throw std::runtime_error(path + ": no time at sample " + std::to_string(i + 1));
        if (i + 1 < n_in && t[i + 1] == t[i]) { ++twice; continue; }
        if (!keep.empty() && !(t[i] > t[keep.back()]))
            throw std::runtime_error(path + ": the time goes back at sample " + std::to_string(i + 1) + " (" + fmt(t[i]) +
                                     " s after " + fmt(t[keep.back()]) + " s)");
        keep.push_back(i);
    }
    if (keep.size() < 2) throw std::runtime_error(path + ": one instant: no rate in it");
    std::vector<double> tk(keep.size());
    for (std::size_t j = 0; j < keep.size(); ++j) tk[j] = t[keep[j]];

    // the channels, and which are digital (0 and 1 only, both there)
    std::vector<bool> binary(ncol, false);
    for (std::size_t c = 1; c < ncol; ++c) {
        bool zero = false, one = false, b = true;
        for (std::size_t j : keep) {
            const double x = tb.col[c][j];
            if (x == 0.0) zero = true;
            else if (x == 1.0) one = true;
            else { b = false; break; }
        }
        binary[c] = b && zero && one;
    }

    // one rate: as written, or put on the grid of the step most of them have
    double rate = 0.0, start = tk[0];
    std::size_t off = 0;
    std::vector<std::vector<double>> out(ncol);
    bool resampled = false;
    double step = 0.0;
    // the time as printed (six decimals, as PowerFactory writes it): a sample
    // off the line by more than that is off the grid
    double resolution = 1.0;
    for (int d = 0; d <= 9; ++d, resolution /= 10)
        if (std::all_of(tk.begin(), tk.end(), [&](double x) {
                const double k = x / resolution;
                return std::abs(k - std::round(k)) < 1e-3;
            }))
            break;
    const double typical = (tk.back() - tk.front()) / static_cast<double>(tk.size() - 1);
    try {
        rate = uniformTime(tk, path + ": the time", std::max(0.01, 0.6 * resolution / typical)).rate;
        for (std::size_t c = 1; c < ncol; ++c) {
            out[c].reserve(keep.size());
            for (std::size_t j : keep) out[c].push_back(tb.col[c][j]);
        }
    } catch (const std::exception&) {
        std::map<double, std::size_t> count;
        for (std::size_t j = 1; j < tk.size(); ++j) {
            const double d = tk[j] - tk[j - 1];
            const double mag = std::pow(10.0, std::floor(std::log10(d)) - 4);  // five digits
            count[std::round(d / mag) * mag]++;
        }
        std::size_t most = 0;
        for (const auto& [d, k] : count)
            if (k > most) { most = k; step = d; }
        if (const double r = std::round(1.0 / step); std::abs(1.0 / step - r) <= 1e-5 / step) step = 1.0 / r;
        const double span = tk.back() - tk.front();
        const std::size_t m = static_cast<std::size_t>(std::floor(span / step + 1e-6)) + 1;
        if (most * 2 < tk.size() || m > 4 * tk.size())
            throw std::runtime_error(path + ": the simulation's steps vary (" + std::to_string(count.size()) +
                                     " lengths of step): export its results at a constant step");
        for (std::size_t j = 0; j < tk.size(); ++j) {
            const double k = (tk[j] - start) / step;
            if (std::abs(k - std::round(k)) > 1e-4) ++off;
        }
        std::size_t j = 0;
        for (std::size_t c = 1; c < ncol; ++c) out[c].resize(m);
        for (std::size_t i = 0; i < m; ++i) {
            const double ti = start + static_cast<double>(i) * step;
            while (j + 1 < tk.size() && tk[j + 1] <= ti + 1e-9 * step) ++j;
            const std::size_t a = keep[j], b = keep[std::min(j + 1, tk.size() - 1)];
            const double w = j + 1 < tk.size() ? (ti - tk[j]) / (tk[j + 1] - tk[j]) : 0.0;
            for (std::size_t c = 1; c < ncol; ++c) {
                const double xa = tb.col[c][a], xb = tb.col[c][b];
                out[c][i] = binary[c] || w <= 1e-9 ? xa : xa + std::max(0.0, std::min(1.0, w)) * (xb - xa);
            }
        }
        rate = 1.0 / step;
        if (const double r = std::round(rate); std::abs(rate - r) <= 1e-5 * rate) rate = r;
        resampled = true;
    }

    ImportRecord rec;
    rec.record = record;
    rec.format = "powerfactory";
    rec.file = path;
    rec.station = fs::path(path).stem().string();
    rec.device = "PowerFactory";
    rec.sample_rate = rate;
    rec.start = start;
    Json source = Json::object();
    source.put("revision", "PowerFactory");
    if (objects != nullptr) source.put("results", objectName((*objects)[0]));
    if (twice > 0) source.put("instants_twice", static_cast<double>(twice));
    if (resampled) {
        Json r = Json::object();
        r.put("step", step);
        r.put("samples_in", static_cast<double>(n_in));
        r.put("samples_off_grid", static_cast<double>(off));
        source.put("resampled", r);
    }
    for (std::size_t c = 1; c < ncol; ++c) {
        std::string var, unit;
        variableAndUnit(vars[c], var, unit);
        const std::string obj = objects != nullptr ? objectName((*objects)[c]) : std::string();
        const std::string name = obj.empty() ? var : obj + "." + var;
        if (binary[c]) {
            ImportDigital d;
            d.name = name;
            for (double x : out[c]) d.states.push_back(x != 0.0 ? 1 : 0);
            rec.digital.push_back(std::move(d));
        } else {
            rec.analog.push_back({name, unit, std::move(out[c])});
        }
    }
    rec.source = source;
    return writeStore(std::move(rec), record_dir);
}

}  // namespace io
