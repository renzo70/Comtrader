// The viewer's plot (view/Scope): the panels share the height, and a trace
// with more samples than pixel columns is never drawn past its own extremes.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "core/Json.hpp"
#include "draw/Embedded.hpp"
#include "view/Scope.hpp"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

// a pulse train of 0 and 1, 100 samples a pulse
struct Pulses : view::Columns {
    std::vector<double> d;
    Pulses() { for (int i = 0; i < 100000; ++i) d.push_back((i / 50) % 2 ? 1.0 : 0.0); }
    bool has(int id) const override { return id == 0; }
    int size(int) const override { return static_cast<int>(d.size()); }
    double rate(int) const override { return 1e5; }
    double start(int) const override { return 0; }
    const double* data(int) const override { return d.data(); }
    void envelope(int, double t0, double t1, int n, float* out) const override {
        for (int k = 0; k < n; ++k) {
            const long a = std::clamp(std::lround((t0 + (t1 - t0) * k / n) * 1e5), 0L, 99999L);
            const long b = std::clamp(std::lround((t0 + (t1 - t0) * (k + 1) / n) * 1e5), a, 99999L);
            const auto m = std::minmax_element(d.begin() + a, d.begin() + b + 1);
            out[2 * k] = static_cast<float>(*m.first);
            out[2 * k + 1] = static_cast<float>(*m.second);
        }
    }
    bool live(int, double&, double&) const override { return false; }
    unsigned long revision() const override { return 0; }
};

int main() {
    const Pulses cols;
    view::Scope s;
    std::string scene = "{\"colors\":{\"surface\":\"#ffffff\",\"text\":\"#000000\",\"text2\":\"#000000\",\"grid\":\"#ffffff\",\"line\":\"#ffffff\","
                        "\"digital\":\"#000000\",\"accent\":\"#000000\"},\"records\":[{\"name\":\"r\",\"marks\":[]}],\"panels\":[";
    for (int p = 0; p < 7; ++p)
        scene += std::string(p ? "," : "") + "{\"kind\":\"analog\",\"rec\":0,\"title\":\"\",\"ylim\":[-1,2],\"traces\":[{\"col\":0,\"color\":\"#ff0000\",\"name\":\"\"}]}";
    s.scene(scene + "]}");
    for (const int H : {641, 911, 1261}) {
        const std::string f = "{\"W\":900,\"H\":" + std::to_string(H) + ",\"dpr\":1,\"view\":[0.2,0.25]}";
        CHECK(s.frame(f, cols, draw::embeddedFonts()));
        const ctjson::Json g = ctjson::Json::parseObject(s.geometry());
        CHECK(g.getDouble("H") == H);               // all in sight, no scroll
        const auto& ps = g.getValue("panels")->arrayItems();
        CHECK(ps.size() == 7);
        const double h = ps[0].getDouble("h");
        for (const auto& p : ps) CHECK(p.getDouble("h") == h);
        const double end = ps.back().getDouble("y") + h;
        CHECK(H - end >= 30 && H - end < 38);       // the space used to the axis
        // red only between 0 and 1 (and the line's own thickness)
        const double y = ps[3].getDouble("y"), one = y + h / 3, zero = y + 2 * h / 3;
        int first = -1, last = -1;
        for (int r = static_cast<int>(y) + 2; r < y + h - 2; ++r)
            for (int x = 300; x < 880; ++x) {
                const unsigned char* q = s.pixels().data() + 4 * (static_cast<std::size_t>(r) * s.width() + x);
                if (q[0] > 200 && q[1] < 200) { if (first < 0) first = r; last = r; }
            }
        CHECK(first >= one - 2 && first <= one + 1 && last <= zero + 1 && last >= zero - 2);
    }
    // a name with no room is cut, whatever its characters
    for (const char* name : {"La.fault.closed and more of it", "\xc3\xb1\xc3\xa1\xc3\xa9\xc3\xb1\xc3\xa1\xc3\xa9\xc3\xb1\xc3\xa1\xc3\xa9\xc3\xb1\xc3\xa1\xc3\xa9\xc3\xb1\xc3\xa1\xc3\xa9", "W"}) {
        s.scene(std::string("{\"records\":[{\"name\":\"r\",\"marks\":[]}],\"panels\":[{\"kind\":\"digital\",\"rec\":0,\"rows\":[{\"name\":\"") + name +
                "\",\"has\":true,\"initial\":0,\"tr\":[[0.1,1]]}]}]}");
        CHECK(s.frame("{\"W\":900,\"H\":300,\"dpr\":1,\"view\":[0,1]}", cols, draw::embeddedFonts()));
    }
    if (fails) { std::printf("%d failure(s)\n", fails); return 1; }
    std::printf("scope: panels share the height, pulses keep their height  ok\n");
}
