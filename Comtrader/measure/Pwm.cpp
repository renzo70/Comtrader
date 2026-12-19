#include "measure/Pwm.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>

namespace measure {

double pwmPeriod(const Transitions& tr) {
    if (tr.size() < 40) return 0;
    std::vector<double> gaps;
    double last = std::numeric_limits<double>::quiet_NaN();
    for (const auto& [t, v] : tr) {
        if (!v) continue;
        if (!std::isnan(last) && t > last) gaps.push_back(t - last);
        last = t;
    }
    if (gaps.empty()) return 0;
    std::nth_element(gaps.begin(), gaps.begin() + static_cast<std::ptrdiff_t>(gaps.size() / 2), gaps.end());
    const double p = gaps[gaps.size() / 2];
    return p <= 5e-3 ? p : 0;
}

std::vector<PwmLeg> pwmLegs(const std::vector<PwmChannel>& all) {
    static const std::pair<const char*, const char*> pairs[] = {{"up", "dn"}, {"upper", "lower"}, {"top", "bot"}, {"hi", "lo"}, {"p", "n"}};
    std::map<std::string, const PwmChannel*> byName;
    for (const PwmChannel& c : all) byName[c.name] = &c;
    auto split = [](const std::string& s) {
        std::vector<std::string> v{""};
        for (char ch : s) { if (ch == '.') v.emplace_back(); else v.back() += ch; }
        return v;
    };
    auto join = [](const std::vector<std::string>& v) {
        std::string s;
        for (std::size_t i = 0; i < v.size(); ++i) s += (i ? "." : "") + v[i];
        return s;
    };
    auto lower = [](std::string s) { for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); return s; };

    std::vector<PwmLeg> legs;
    std::map<std::string, bool> used;
    for (const PwmChannel& c : all) {
        if (used[c.name]) continue;
        PwmLeg leg;
        std::vector<std::string> parts = split(c.name);
        for (std::size_t i = parts.size(); i-- > 0 && leg.up.empty();) {
            for (const auto& [u, d] : pairs) {
                const bool isUp = lower(parts[i]) == u;
                if (!isUp && lower(parts[i]) != d) continue;
                std::vector<std::string> other = parts;
                // (written as the one at hand: UP has its DN)
                other[i] = isUp ? d : u;
                if (std::isupper(static_cast<unsigned char>(parts[i][0])))
                    for (char& ch : other[i]) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                const auto it = byName.find(join(other));
                if (it == byName.end()) continue;
                leg.up = isUp ? c.name : it->first;
                leg.dn = isUp ? it->first : c.name;
                leg.period = std::max(c.period, it->second->period);
                parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        }
        if (leg.up.empty()) { leg.up = c.name; leg.period = c.period; }
        if (!(leg.period > 0)) continue;
        used[leg.up] = true;
        if (!leg.dn.empty()) used[leg.dn] = true;
        if (parts.size() > 1 && parts.back() == "closed") parts.pop_back();
        leg.name = join(parts);
        if (parts.size() > 1) parts.pop_back(); else parts = {""};
        leg.group = join(parts);
        legs.push_back(std::move(leg));
    }
    std::sort(legs.begin(), legs.end(), [](const PwmLeg& a, const PwmLeg& b) { return a.name < b.name; });
    return legs;
}

Leg::Leg(int up0, const Transitions& up, int dn0, const Transitions* dn, double t0, double t1) : t0_(t0), t1_(t1), alone_(dn == nullptr) {
    period_ = std::max(pwmPeriod(up), dn ? pwmPeriod(*dn) : 0.0);
    static const Transitions none;
    const Transitions& d = dn ? *dn : none;
    int u = up0 ? 1 : 0, l = dn && dn0 ? 1 : 0;
    auto state = [&] { return static_cast<State>(u * 2 + l); };
    s0_ = state();
    State was = s0_;
    std::size_t i = 0, j = 0;
    while (i < up.size() || j < d.size()) {
        const double t = std::min(i < up.size() ? up[i].first : INFINITY, j < d.size() ? d[j].first : INFINITY);
        while (i < up.size() && up[i].first <= t) {
            const int v = up[i++].second ? 1 : 0;
            // (a valve that opens and closes again as the current passes to
            // it has not begun another period)
            if (v && !u && (rises_.empty() || t - rises_.back() > period_ / 2)) rises_.push_back(t);
            u = v;
        }
        while (j < d.size() && d[j].first <= t) l = d[j++].second ? 1 : 0;
        if (state() == was) continue;
        was = state();
        ch_.push_back({t, was});
    }
    // both closed: the leg is as much up as down
    double a = 0, b = 0, last = t0_;
    State s = s0_;
    for (const Change& c : ch_) {
        const double dt = c.t - last;
        a += dt * (s == Up ? 1 : s == Both ? 0.5 : 0);
        b += dt * (s == None ? 0 : 1);
        up_.push_back(a);
        on_.push_back(b);
        last = c.t;
        s = c.s;
    }
}

Leg::State Leg::at(double t) const {
    const auto it = std::upper_bound(ch_.begin(), ch_.end(), t, [](double x, const Change& c) { return x < c.t; });
    return it == ch_.begin() ? s0_ : (it - 1)->s;
}

void Leg::closed(double t, double& up, double& on) const {
    const auto it = std::upper_bound(ch_.begin(), ch_.end(), t, [](double x, const Change& c) { return x < c.t; });
    const std::size_t k = static_cast<std::size_t>(it - ch_.begin());
    const State s = k ? ch_[k - 1].s : s0_;
    const double dt = t - (k ? ch_[k - 1].t : t0_);
    up = (k ? up_[k - 1] : 0) + dt * (s == Up ? 1 : s == Both ? 0.5 : 0);
    on = (k ? on_[k - 1] : 0) + dt * (s == None ? 0 : 1);
}

double Leg::duty(double t) const {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (!(period_ > 0) || t < t0_ || t > t1_) return nan;
    // a whole period, kept inside the record at its ends
    double a = t - period_ / 2, b = t + period_ / 2;
    if (b > t1_) { a -= b - t1_; b = t1_; }
    if (a < t0_) { b = std::min(t1_, b + (t0_ - a)); a = t0_; }
    double ua, oa, ub, ob;
    closed(a, ua, oa);
    closed(b, ub, ob);
    if (alone_) return (ub - ua) / (b - a);
    if (ob - oa < 0.5 * (b - a)) return nan;
    return (ub - ua) / (ob - oa);
}

double Leg::frequency(double t) const {
    if (!(period_ > 0) || rises_.size() < 2) return 0;
    const double w = 5 * period_;
    const auto a = std::lower_bound(rises_.begin(), rises_.end(), t - w), b = std::upper_bound(rises_.begin(), rises_.end(), t + w);
    return b - a < 2 ? 0 : static_cast<double>(b - a - 1) / (*(b - 1) - *a);
}

}  // namespace measure
