// Draws SVG charts from results/metrics.csv and results/fragmentation.csv into
// RESULTS_DIR/plots/, which must exist. Standard library only, so the plots
// need no plotting tool on the grading machine.
//   plot_results RESULTS_DIR
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

// ---------- CSV input ----------

struct Table {
    std::vector<std::string> header;
    std::vector<std::vector<std::string>> rows;
    std::size_t col(const std::string& name) const {
        for (std::size_t i = 0; i < header.size(); ++i)
            if (header[i] == name) return i;
        throw std::runtime_error("CSV has no column named " + name);
    }
};

std::vector<std::string> split(const std::string& line) {
    std::vector<std::string> f;
    std::string cur;
    for (char c : line) {
        if (c == ',') {
            f.push_back(cur);
            cur.clear();
        } else if (c != '\r') {
            cur += c;
        }
    }
    f.push_back(cur);
    return f;
}

Table read_csv(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error(path + ": cannot open");
    Table t;
    std::string line;
    if (!std::getline(in, line)) throw std::runtime_error(path + ": empty");
    t.header = split(line);
    while (std::getline(in, line))
        if (!line.empty()) t.rows.push_back(split(line));
    return t;
}

double num(const std::string& s) { return s.empty() ? 0.0 : std::strtod(s.c_str(), nullptr); }

std::size_t index_of(std::vector<std::string>& list, const std::string& v) {
    for (std::size_t i = 0; i < list.size(); ++i)
        if (list[i] == v) return i;
    list.push_back(v);
    return list.size() - 1;
}

struct Run {
    std::size_t trace, policy;
    bool ok;
    double mops, utilization, frag_mean, blocks_per_search, probes_per_search;
};

struct Series {
    std::size_t trace, policy;
    std::vector<double> op, frag, heap, live;
};

struct Data {
    std::vector<std::string> traces, policies;  // in first-appearance order
    std::vector<Run> runs;
    std::vector<Series> series;

    const Run* run(std::size_t t, std::size_t p) const {
        for (const Run& r : runs)
            if (r.trace == t && r.policy == p) return &r;
        return nullptr;
    }
};

Data load(const std::string& dir) {
    Data d;
    const Table m = read_csv(dir + "/metrics.csv");
    const std::size_t ct = m.col("trace"), cp = m.col("policy"), cs = m.col("status"),
                      cops = m.col("ops_per_sec"), cu = m.col("utilization"), cf = m.col("frag_mean"),
                      cb = m.col("blocks_per_search"), cpr = m.col("probes_per_search");
    for (const auto& r : m.rows) {
        if (r.size() != m.header.size()) continue;
        d.runs.push_back({index_of(d.traces, r[ct]), index_of(d.policies, r[cp]), r[cs] == "ok",
                          num(r[cops]) / 1e6, num(r[cu]), num(r[cf]), num(r[cb]), num(r[cpr])});
    }
    const Table f = read_csv(dir + "/fragmentation.csv");
    const std::size_t ft = f.col("trace"), fp = f.col("policy"), fo = f.col("op"),
                      ffr = f.col("fragmentation"), fh = f.col("heap_bytes"), fl = f.col("live_bytes");
    for (const auto& r : f.rows) {
        if (r.size() != f.header.size()) continue;
        const std::size_t t = index_of(d.traces, r[ft]), p = index_of(d.policies, r[fp]);
        Series* s = nullptr;
        for (Series& x : d.series)
            if (x.trace == t && x.policy == p) s = &x;
        if (!s) {
            d.series.push_back({t, p, {}, {}, {}, {}});
            s = &d.series.back();
        }
        s->op.push_back(num(r[fo]));
        s->frag.push_back(num(r[ffr]));
        s->heap.push_back(num(r[fh]));
        s->live.push_back(num(r[fl]));
    }
    return d;
}

// ---------- number formatting and scales ----------

std::string fixed(double v, int decimals) {
    char b[48];
    std::snprintf(b, sizeof b, "%.*f", decimals, v);
    return b;
}

// 1,284 -> "1.3K", 4,851,627 -> "4.9M"; small values keep up to 2 decimals.
std::string compact(double v) {
    const double a = std::fabs(v);
    const char* suffix = "";
    double s = v;
    if (a >= 1e9) { s = v / 1e9; suffix = "G"; }
    else if (a >= 1e6) { s = v / 1e6; suffix = "M"; }
    else if (a >= 1e4) { s = v / 1e3; suffix = "K"; }
    const bool scaled = *suffix != '\0';
    int decimals = 2;
    if (std::fabs(s) >= 100 || (!scaled && std::fabs(s) >= 10)) decimals = 0;
    else if (scaled || std::fabs(s) >= 1) decimals = 1;
    std::string out = fixed(s, decimals);
    if (out.find('.') != std::string::npos) {
        while (out.back() == '0') out.pop_back();
        if (out.back() == '.') out.pop_back();
    }
    return out + suffix;
}

// Tick step of 1, 2, or 5 x 10^k giving about `target` intervals up to max.
double nice_step(double max, int target) {
    if (max <= 0) return 1;
    const double raw = max / target;
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double r = raw / mag;
    return (r <= 1 ? 1 : r <= 2 ? 2 : r <= 5 ? 5 : 10) * mag;
}

std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}

// ---------- SVG output ----------

// Colors follow the dataviz reference palette; dark mode uses its dark steps.
const char* const STYLE = R"(<style>
svg { --surface:#ffffff; --ink:#191919; --ink2:#666666; --grid:#e7e7e7; --axis:#c2c2c2;
  --s1:#257de0; --s2:#f47230; --s3:#00b894; --s4:#f2a600; --s5:#ee7fac; --s6:#008a17;
  font-family: system-ui, -apple-system, "Segoe UI", sans-serif; }
@media (prefers-color-scheme: dark) { svg { --surface:#191919; --ink:#efefef; --ink2:#9c9c9c;
  --grid:#303030; --axis:#474747; --s1:#338ced; --s2:#e76624; --s3:#00a888; --s4:#d28e05;
  --s5:#e24d8b; --s6:#0aac23; } }
.bg { fill:var(--surface); }
.title { fill:var(--ink); font-size:16px; font-weight:600; }
.panel { fill:var(--ink); font-size:13px; font-weight:600; }
.t1 { fill:var(--ink); font-size:11px; }
.t2 { fill:var(--ink2); font-size:11px; font-variant-numeric:tabular-nums; }
.sub { fill:var(--ink2); font-size:12px; }
.grid { stroke:var(--grid); stroke-width:1; }
.axis { stroke:var(--axis); stroke-width:1; }
.bar { fill:var(--s1); }
.ln { fill:none; stroke-width:2; stroke-linejoin:round; stroke-linecap:round; }
.live { stroke:var(--ink2); }
.k1 { stroke:var(--s1); } .k2 { stroke:var(--s2); } .k3 { stroke:var(--s3); }
.k4 { stroke:var(--s4); } .k5 { stroke:var(--s5); } .k6 { stroke:var(--s6); }
.hit { fill:transparent; }
</style>
)";

class Svg {
public:
    Svg(double w, double h) : w_(w), h_(h) {}
    std::ostringstream body;

    void text(double x, double y, const std::string& s, const char* cls, const char* anchor = "start") {
        body << "<text x=\"" << fixed(x, 1) << "\" y=\"" << fixed(y, 1) << "\" class=\"" << cls
             << "\" text-anchor=\"" << anchor << "\">" << esc(s) << "</text>\n";
    }
    void line(double x1, double y1, double x2, double y2, const char* cls) {
        body << "<line x1=\"" << fixed(x1, 1) << "\" y1=\"" << fixed(y1, 1) << "\" x2=\"" << fixed(x2, 1)
             << "\" y2=\"" << fixed(y2, 1) << "\" class=\"" << cls << "\"/>\n";
    }
    // Horizontal bar from baseline x0 to x1: square at the baseline, 4px rounded data end.
    void hbar(double x0, double x1, double y, double thick, const std::string& tip) {
        const double w = x1 - x0;
        if (w <= 0.5) return;
        const double r = std::fmin(4.0, std::fmin(w, thick / 2));
        body << "<g><title>" << esc(tip) << "</title><path class=\"bar\" d=\"M" << fixed(x0, 1) << ','
             << fixed(y, 1) << " H" << fixed(x1 - r, 1) << " A" << r << ',' << r << " 0 0 1 " << fixed(x1, 1)
             << ',' << fixed(y + r, 1) << " V" << fixed(y + thick - r, 1) << " A" << r << ',' << r
             << " 0 0 1 " << fixed(x1 - r, 1) << ',' << fixed(y + thick, 1) << " H" << fixed(x0, 1)
             << " Z\"/></g>\n";
    }
    void polyline(const std::vector<double>& xs, const std::vector<double>& ys, const std::string& cls) {
        body << "<polyline class=\"" << cls << "\" points=\"";
        for (std::size_t i = 0; i < xs.size(); ++i) body << fixed(xs[i], 1) << ',' << fixed(ys[i], 1) << ' ';
        body << "\"/>\n";
    }
    void circle(double x, double y, double r, const char* cls, const std::string& tip) {
        body << "<circle cx=\"" << fixed(x, 1) << "\" cy=\"" << fixed(y, 1) << "\" r=\"" << r << "\" class=\""
             << cls << "\"><title>" << esc(tip) << "</title></circle>\n";
    }
    void save(const std::string& path, const std::string& label) const {
        std::ofstream out(path);
        if (!out) throw std::runtime_error(path + ": cannot write");
        out << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << w_ << "\" height=\"" << h_
            << "\" viewBox=\"0 0 " << w_ << ' ' << h_ << "\" role=\"img\" aria-label=\"" << esc(label)
            << "\">\n"
            << STYLE << "<rect class=\"bg\" width=\"100%\" height=\"100%\"/>\n"
            << body.str() << "</svg>\n";
    }

private:
    double w_, h_;
};

constexpr double MARGIN = 24, HEADER = 64, COLS = 3, PANEL_GAP = 28;

void header(Svg& svg, const std::string& title, const std::string& subtitle) {
    svg.text(MARGIN, 30, title, "title");
    svg.text(MARGIN, 50, subtitle, "sub");
}

// Legend row of short line keys, one per policy, in palette order.
double legend(Svg& svg, const Data& d, double y, bool with_live) {
    double x = MARGIN;
    for (std::size_t p = 0; p < d.policies.size(); ++p) {
        svg.line(x, y - 4, x + 16, y - 4, ("ln k" + std::to_string(p % 6 + 1)).c_str());
        svg.text(x + 22, y, d.policies[p], "t1");
        x += 30 + 7.0 * d.policies[p].size();
    }
    if (with_live) {
        svg.line(x, y - 4, x + 16, y - 4, "ln live");
        svg.text(x + 22, y, "live requested bytes", "t1");
    }
    return y + 18;
}

// ---------- chart types ----------

// One panel per trace, one horizontal bar per policy, the value at each bar tip.
void bar_panels(const Data& d, const std::string& path, const std::string& title, const std::string& subtitle,
                double (*value)(const Run&), std::string (*label)(double)) {
    const double pw = 300, row = 28, thick = 16, label_w = 76, tip_room = 52;
    const double ph = 34 + row * d.policies.size() + 22;
    const std::size_t rows = (d.traces.size() + 2) / 3;
    Svg svg(MARGIN * 2 + COLS * pw + (COLS - 1) * PANEL_GAP, HEADER + rows * (ph + PANEL_GAP));
    header(svg, title, subtitle);

    for (std::size_t t = 0; t < d.traces.size(); ++t) {
        const double px = MARGIN + (t % 3) * (pw + PANEL_GAP), py = HEADER + (t / 3) * (ph + PANEL_GAP);
        svg.text(px, py + 16, d.traces[t], "panel");
        double max = 0;
        for (std::size_t p = 0; p < d.policies.size(); ++p)
            if (const Run* r = d.run(t, p); r && r->ok) max = std::fmax(max, value(*r));
        const double x0 = px + label_w, x1 = px + pw - tip_room;
        const double step = nice_step(max, 3), top = std::ceil(max / step) * step;
        const double y0 = py + 30, y1 = y0 + row * d.policies.size();
        for (double v = 0; v <= top + step / 2; v += step) {
            const double x = x0 + (top > 0 ? v / top : 0) * (x1 - x0);
            if (v > 0) svg.line(x, y0, x, y1, "grid");
            svg.text(x, y1 + 14, compact(v), "t2", "middle");
        }
        svg.line(x0, y0, x0, y1, "axis");
        for (std::size_t p = 0; p < d.policies.size(); ++p) {
            const double y = y0 + row * p + (row - thick) / 2;
            svg.text(x0 - 8, y + thick - 4, d.policies[p], "t1", "end");
            const Run* r = d.run(t, p);
            if (!r || !r->ok) {
                svg.text(x0 + 6, y + thick - 4, "n/a (too slow)", "t2");
                continue;
            }
            const double v = value(*r);
            const double xe = x0 + (top > 0 ? v / top : 0) * (x1 - x0);
            svg.hbar(x0, xe, y, thick, d.traces[t] + ", " + d.policies[p] + ": " + label(v));
            svg.text(std::fmax(xe, x0) + 6, y + thick - 4, label(v), "t2");
        }
    }
    svg.save(path, title);
}

// Small multiples of a value over the trace's ops, one line per policy.
void line_panels(const Data& d, const std::string& path, const std::string& title, const std::string& subtitle,
                 const std::vector<double> Series::*field, bool fixed_unit_range, bool with_live,
                 std::string (*label)(double)) {
    const double pw = 300, ph = 190;
    const std::size_t rows = (d.traces.size() + 2) / 3;
    const double top0 = HEADER + 22;
    Svg svg(MARGIN * 2 + COLS * pw + (COLS - 1) * PANEL_GAP, top0 + rows * (ph + PANEL_GAP));
    header(svg, title, subtitle);
    legend(svg, d, HEADER + 6, with_live);

    for (std::size_t t = 0; t < d.traces.size(); ++t) {
        const double px = MARGIN + (t % 3) * (pw + PANEL_GAP), py = top0 + (t / 3) * (ph + PANEL_GAP);
        svg.text(px, py + 16, d.traces[t], "panel");
        double xmax = 0, ymax = fixed_unit_range ? 1 : 0;
        for (const Series& s : d.series) {
            if (s.trace != t) continue;
            for (std::size_t i = 0; i < s.op.size(); ++i) {
                xmax = std::fmax(xmax, s.op[i]);
                if (!fixed_unit_range) ymax = std::fmax(ymax, (s.*field)[i]);
                if (with_live) ymax = std::fmax(ymax, s.live[i]);
            }
        }
        const double ystep = fixed_unit_range ? 0.25 : nice_step(ymax, 4);
        const double ytop = fixed_unit_range ? 1 : std::ceil(ymax / ystep) * ystep;
        const double x0 = px + 44, x1 = px + pw - 8, y0 = py + 28, y1 = py + ph - 22;
        auto X = [&](double v) { return x0 + (xmax > 0 ? v / xmax : 0) * (x1 - x0); };
        auto Y = [&](double v) { return y1 - (ytop > 0 ? v / ytop : 0) * (y1 - y0); };
        for (double v = 0; v <= ytop + ystep / 2; v += ystep) {
            svg.line(x0, Y(v), x1, Y(v), v == 0 ? "axis" : "grid");
            svg.text(x0 - 6, Y(v) + 4, label(v), "t2", "end");
        }
        const double xstep = nice_step(xmax, 3);
        for (double v = 0; v <= xmax + xstep / 100; v += xstep) svg.text(X(v), y1 + 15, compact(v), "t2", "middle");

        const Series* live_from = nullptr;
        for (const Series& s : d.series) {
            if (s.trace != t) continue;
            std::vector<double> xs, ys;
            for (std::size_t i = 0; i < s.op.size(); ++i) {
                xs.push_back(X(s.op[i]));
                ys.push_back(Y((s.*field)[i]));
            }
            svg.polyline(xs, ys, "ln k" + std::to_string(s.policy % 6 + 1));
            if (!live_from) live_from = &s;
        }
        if (with_live && live_from) {
            std::vector<double> xs, ys;
            for (std::size_t i = 0; i < live_from->op.size(); ++i) {
                xs.push_back(X(live_from->op[i]));
                ys.push_back(Y(live_from->live[i]));
            }
            svg.polyline(xs, ys, "ln live");
        }
        // Hover targets: one transparent circle per sample, bigger than the line.
        for (const Series& s : d.series) {
            if (s.trace != t) continue;
            for (std::size_t i = 0; i < s.op.size(); ++i) {
                std::string tip = d.traces[t] + ", " + d.policies[s.policy] + " after " + compact(s.op[i]) +
                                  " ops: " + label((s.*field)[i]);
                if (with_live) tip += " (live " + compact(s.live[i]) + ")";
                svg.circle(X(s.op[i]), Y((s.*field)[i]), 5, "hit", tip);
            }
        }
    }
    svg.save(path, title);
}

// Hash table probes per search, one bar per trace. The table does the same work
// under every policy, so the first policy's run stands for the trace.
void probes_chart(const Data& d, const std::string& path) {
    const double row = 28, thick = 16, label_w = 100, width = 640;
    Svg svg(width, HEADER + 30 + row * d.traces.size() + 30);
    const std::string title = "Hash table probes per search";
    header(svg, title, "Slots visited per insert, lookup, or remove in the trace-ID table. Data: results/metrics.csv");
    std::vector<double> vals(d.traces.size(), 0);
    double max = 0;
    for (std::size_t t = 0; t < d.traces.size(); ++t) {
        for (const Run& r : d.runs)
            if (r.trace == t && r.ok) {
                vals[t] = r.probes_per_search;
                break;
            }
        max = std::fmax(max, vals[t]);
    }
    const double x0 = MARGIN + label_w, x1 = width - MARGIN - 52, y0 = HEADER + 16;
    const double y1 = y0 + row * d.traces.size();
    const double step = nice_step(max, 4), top = std::ceil(max / step) * step;
    for (double v = 0; v <= top + step / 2; v += step) {
        const double x = x0 + (top > 0 ? v / top : 0) * (x1 - x0);
        if (v > 0) svg.line(x, y0, x, y1, "grid");
        svg.text(x, y1 + 14, compact(v), "t2", "middle");
    }
    svg.line(x0, y0, x0, y1, "axis");
    for (std::size_t t = 0; t < d.traces.size(); ++t) {
        const double y = y0 + row * t + (row - thick) / 2;
        const double xe = x0 + (top > 0 ? vals[t] / top : 0) * (x1 - x0);
        svg.text(x0 - 8, y + thick - 4, d.traces[t], "t1", "end");
        svg.hbar(x0, xe, y, thick, d.traces[t] + ": " + fixed(vals[t], 2) + " probes per search");
        svg.text(std::fmax(xe, x0) + 6, y + thick - 4, fixed(vals[t], vals[t] < 10 ? 2 : 0), "t2");
    }
    svg.save(path, title);
}

std::string two_decimals(double v) { return fixed(v, 2); }
std::string mops_label(double v) { return v < 10 ? fixed(v, 2) : fixed(v, 1); }

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: plot_results RESULTS_DIR\n";
        return 2;
    }
    const std::string dir = argv[1], out = dir + "/plots/";
    try {
        const Data d = load(dir);
        if (d.runs.empty()) throw std::runtime_error("metrics.csv has no runs");

        bar_panels(d, out + "utilization.svg", "Utilization by policy",
                   "Peak live requested bytes / heap size. Higher is better. Data: results/metrics.csv",
                   [](const Run& r) { return r.utilization; }, two_decimals);
        bar_panels(d, out + "throughput.svg", "Throughput by policy",
                   "Million trace ops per second over the replay loop. Higher is better. Each panel has its "
                   "own scale. Data: results/metrics.csv",
                   [](const Run& r) { return r.mops; }, mops_label);
        bar_panels(d, out + "fragmentation.svg", "Mean external fragmentation by policy",
                   "1 - largest free block / total free bytes, averaged over the samples. Lower is better. "
                   "Data: results/metrics.csv",
                   [](const Run& r) { return r.frag_mean; }, two_decimals);
        bar_panels(d, out + "blocks_per_search.svg", "Blocks examined per fit search",
                   "Blocks or tree nodes a policy visits to find a fit. Lower is better. Each panel has its "
                   "own scale. Data: results/metrics.csv",
                   [](const Run& r) { return r.blocks_per_search; }, compact);
        probes_chart(d, out + "probes_per_search.svg");
        line_panels(d, out + "fragmentation_over_time.svg", "External fragmentation over each trace",
                    "1 - largest free block / total free bytes at about 200 points per trace. "
                    "Data: results/fragmentation.csv",
                    &Series::frag, true, false, two_decimals);
        line_panels(d, out + "heap_over_time.svg", "Heap size over each trace",
                    "Heap bytes per policy, with the live requested bytes every policy must hold. "
                    "Data: results/fragmentation.csv",
                    &Series::heap, false, true, compact);
        std::cout << "wrote 7 SVG charts to " << out << '\n';
    } catch (const std::exception& e) {
        std::cerr << "plot_results: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
