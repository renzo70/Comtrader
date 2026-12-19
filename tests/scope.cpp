// The viewer's plot (view/Scope): the panels share the height, and a trace
// with more samples than pixel columns is never drawn past its own extremes.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "core/Json.hpp"
#include "draw/Embedded.hpp"
#include "measure/Pwm.hpp"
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
    // a converter's leg: 10 kHz, a duty of 0.5 + 0.4 sin(2 pi 50 t), a dead
    // time of 2 us, blocked from 0.06 s to 0.07 s
    {
        const double T = 1e-4, dead = 2e-6, pi = std::acos(-1.0);
        measure::Transitions up, dn;
        auto want = [&](double t) { return 0.5 + 0.4 * std::sin(2 * pi * 50 * t); };
        for (int k = 0; k < 1000; ++k) {
            const double t = k * T;
            if (t >= 0.06 - T / 2 && t < 0.07 - T / 2) continue;
            const double w = want(t + T / 2) * T;       // up in the middle of the period
            dn.push_back({t, 1});
            dn.push_back({t + (T - w) / 2 - dead / 2, 0});
            up.push_back({t + (T - w) / 2 + dead / 2, 1});
            up.push_back({t + (T + w) / 2 - dead / 2, 0});
            dn.push_back({t + (T + w) / 2 + dead / 2, 1});
            dn.push_back({t + T - 1e-9, 0});
        }
        CHECK(std::abs(measure::pwmPeriod(up) - T) < 2e-5);
        CHECK(measure::pwmPeriod({{0.1, 1}, {0.2, 0}}) == 0);        // a relay's contact
        const measure::Leg leg(0, up, 0, &dn, 0, 0.1);
        double worst = 0;
        for (double t = 0.001; t < 0.099; t += 3.7e-5) {
            if (t > 0.0597 && t < 0.0703) continue;
            worst = std::max(worst, std::abs(leg.duty(t) - want(t)));
        }
        CHECK(worst < 0.03);
        CHECK(std::isnan(leg.duty(0.065)) && leg.at(0.065) == measure::Leg::None);
        CHECK(std::abs(leg.frequency(0.03) - 1e4) < 300 && leg.frequency(0.065) == 0);
        CHECK(leg.at(0.03 + T / 2) == measure::Leg::Up && leg.at(0.03 + 5e-7) == measure::Leg::Dn);
        const auto legs = measure::pwmLegs({{"CB.a.closed", 0}, {"inv.a.dn.closed", T}, {"inv.a.up.closed", T}, {"inv.b.up.closed", T}, {"inv.b.dn.closed", 0}, {"chop.closed", T}, {"S_UP", T}});
        CHECK(legs.size() == 4);
        CHECK(legs.size() == 4 && legs[0].name == "S_UP" && legs[1].name == "chop" && legs[1].dn.empty() && legs[2].name == "inv.a" &&
              legs[2].group == "inv" && legs[2].up == "inv.a.up.closed" && legs[2].dn == "inv.a.dn.closed" && legs[3].dn == "inv.b.dn.closed");
    }
    // gates sampled every 10 us, each sample the part of the time since the
    // one before that it was 1: the edges come back to where they were
    {
        const double dt = 1e-5, T = 1e-4, pi = std::acos(-1.0);
        measure::Transitions up;
        for (int k = 0; k < 200; ++k) {
            const double w = (0.5 + 0.45 * std::sin(2 * pi * 50 * k * T)) * T;
            up.push_back({k * T + (T - w) / 2, 1});
            up.push_back({k * T + (T + w) / 2, 0});
        }
        std::vector<double> x{0};
        std::size_t e = 0;
        int s = 0;
        for (int i = 1; i <= 2000; ++i) {
            double a = (i - 1) * dt, on = 0;
            const double b = i * dt;
            while (e < up.size() && up[e].first < b) { if (s) on += up[e].first - a; a = up[e].first; s = up[e].second; ++e; }
            if (s) on += b - a;
            x.push_back(std::min(1.0, std::max(0.0, std::abs(on / dt - 1) < 1e-9 ? 1.0 : on / dt < 1e-9 ? 0.0 : on / dt)));
        }
        measure::Transitions got;
        int s0 = 1;
        CHECK(measure::edgesOf(x.data(), x.size(), 0, dt, s0, got) && s0 == 0 && got.size() == up.size());
        double worst = 0;
        const measure::Leg a(0, up, 0, nullptr, 0, 0.02), b(0, got, 0, nullptr, 0, 0.02, T);
        for (double t = 1e-3; t < 0.019; t += 1.3e-5) worst = std::max(worst, std::abs(a.duty(t) - b.duty(t)));
        CHECK(worst < 0.01);
        CHECK(measure::isLogic(x.data(), x.size()));
        std::vector<double> ref(2001);
        for (std::size_t i = 0; i < ref.size(); ++i) ref[i] = 0.5 + 0.4 * std::sin(0.3 * static_cast<double>(i));
        CHECK(!measure::isLogic(ref.data(), ref.size()));
        x[7] = 1.5;
        CHECK(!measure::edgesOf(x.data(), x.size(), 0, dt, s0, got));
        const auto legs = measure::pwmLegs({{"s.GHA", T}, {"s.GHB", T}, {"s.GLA", T}, {"s.GLB", T}, {"s.HA", 0}, {"s.LA", 0}});
        CHECK(legs.size() == 2 && legs[0].name == "s.GA" && legs[0].up == "s.GHA" && legs[0].dn == "s.GLA" && legs[1].group == "s");
    }
    if (fails) { std::printf("%d failure(s)\n", fails); return 1; }
    std::printf("scope: panels share the height, pulses keep their height  ok\n");
}
