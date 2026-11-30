// allocsim replays each trace through every policy and writes the results.
//   allocsim [options] RESULTS_DIR TRACE_FILE...
// The options are for development. run.sh passes only --stats.
//   --stats FILE       stats.csv for the replay check, table size, and heap reservation
//   --policy NAME      run only this policy (repeatable)
//   --max-ops N        replay only the first N ops (skips the replay check)
//   --samples N        fragmentation samples per trace (default 200)
//   --check-every N    HEAP_CHECK builds only: ops between heap checks (default 1)
#include "allocator.h"
#include "replay.h"
#include "trace.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

const char* const ALL_POLICIES[] = {"implicit", "explicit", "segregated", "rbtree"};

// The implicit policy walks every block per malloc. Above this many live blocks
// it would take far longer than run.sh's budget. Only alloc-test1, at 131K, is over.
constexpr uint64_t IMPLICIT_MAX_LIVE_BLOCKS = 100000;

struct Options {
    std::string stats_csv;
    std::vector<std::string> policies;
    uint64_t max_ops = 0;
    uint64_t samples = 200;
    ReplayOptions replay;
    std::string results_dir;
    std::vector<std::string> traces;
};

[[noreturn]] void usage(const std::string& error) {
    std::cerr << "allocsim: " << error << "\n"
              << "usage: allocsim [--stats FILE] [--policy NAME]... [--max-ops N]\n"
              << "                [--samples N] [--check-every N] RESULTS_DIR TRACE_FILE...\n";
    std::exit(2);
}

uint64_t parse_count(const std::string& flag, const char* value) {
    char* end = nullptr;
    const unsigned long long v = std::strtoull(value, &end, 10);
    if (end == value || *end != '\0') usage(flag + " needs a non-negative integer");
    return v;
}

Options parse_args(int argc, char** argv) {
    Options o;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&]() -> const char* {
            if (i + 1 >= argc) usage(arg + " needs a value");
            return argv[++i];
        };
        if (arg == "--stats") o.stats_csv = value();
        else if (arg == "--policy") o.policies.push_back(value());
        else if (arg == "--max-ops") o.max_ops = parse_count(arg, value());
        else if (arg == "--samples") o.samples = parse_count(arg, value());
        else if (arg == "--check-every") o.replay.check_every = parse_count(arg, value());
        else if (arg.size() > 1 && arg[0] == '-') usage("unknown option " + arg);
        else positional.push_back(arg);
    }
    if (positional.size() < 2) usage("need RESULTS_DIR and at least one TRACE_FILE");
    o.results_dir = positional[0];
    o.traces.assign(positional.begin() + 1, positional.end());
    if (o.policies.empty()) o.policies.assign(std::begin(ALL_POLICIES), std::end(ALL_POLICIES));
    for (const std::string& p : o.policies)
        if (!make_allocator(p)) usage("unknown policy " + p);
    return o;
}

std::string trace_name(const std::string& path) {
    std::string name = path.substr(path.find_last_of('/') + 1);
    const std::string suffix = ".trace";
    if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
        name.erase(name.size() - suffix.size());
    return name;
}

std::string fmt(const char* format, double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, format, v);
    return buf;
}

std::ofstream open_output(const std::string& path) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error(path + ": cannot write (does the directory exist?)");
    return out;
}

void write_metrics_row(std::ostream& out, const std::string& trace, const std::string& policy,
                       const RunResult& r) {
    out << trace << ',' << policy << ",ok," << r.ops << ',' << fmt("%.6f", r.seconds) << ','
        << fmt("%.0f", r.ops_per_sec()) << ',' << r.peak_live_bytes << ',' << r.peak_live_blocks << ','
        << r.heap_bytes << ',' << fmt("%.6f", r.utilization()) << ',' << fmt("%.6f", r.frag_mean) << ','
        << fmt("%.6f", r.frag_final) << ',' << r.alloc.mallocs << ',' << r.alloc.frees << ','
        << r.alloc.reallocs << ',' << r.alloc.reallocs_in_place << ',' << r.alloc.fit_searches << ','
        << r.alloc.blocks_examined << ',' << fmt("%.4f", r.blocks_per_search()) << ','
        << r.alloc.fit_misses << ',' << r.heap_extends << ',' << r.table.searches << ','
        << r.table.probes << ',' << fmt("%.4f", r.probes_per_search()) << '\n';
}

}  // namespace

int main(int argc, char** argv) {
    const Options opt = parse_args(argc, argv);
    bool all_checks_passed = true;
    try {
        std::ofstream metrics = open_output(opt.results_dir + "/metrics.csv");
        std::ofstream frag = open_output(opt.results_dir + "/fragmentation.csv");
        metrics << "trace,policy,status,ops,seconds,ops_per_sec,peak_live_bytes,peak_live_blocks,"
                   "heap_bytes,utilization,frag_mean,frag_final,mallocs,frees,reallocs,"
                   "reallocs_in_place,fit_searches,blocks_examined,blocks_per_search,fit_misses,"
                   "heap_extends,table_searches,table_probes,probes_per_search\n";
        frag << "trace,policy,op,live_bytes,heap_bytes,free_bytes,largest_free,fragmentation\n";

        std::ostringstream summary;
        summary << "Allocator simulator results\n\n"
                << "Throughput counts only the replay loop. It excludes trace parsing and\n"
                << "fragmentation sampling. It includes the trace-ID hash table, which does\n"
                << "the same work for every policy.\n"
                << "Utilization is peak live requested bytes divided by the final heap size.\n"
                << "The heap never shrinks, so the final size is also the peak.\n"
                << "Fragmentation is 1 - largest free block / total free bytes. Each trace is\n"
                << "sampled " << opt.samples << " times at even op intervals; frag mean averages\n"
                << "those samples and frag final is the last one.\n"
                << "Blocks/search is blocks or tree nodes examined per fit search.\n";

        for (const std::string& path : opt.traces) {
            const std::string name = trace_name(path);
            const auto t0 = std::chrono::steady_clock::now();
            std::vector<TraceOp> ops = read_trace(path);
            const double parse_s =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (opt.max_ops != 0 && ops.size() > opt.max_ops) ops.resize(opt.max_ops);
            std::cout << name << ": " << ops.size() << " ops parsed in " << fmt("%.2f", parse_s) << " s\n";

            TraceStats expected;
            if (!opt.stats_csv.empty()) expected = read_trace_stats(opt.stats_csv, name);
            const bool checkable = expected.found && opt.max_ops == 0;
            ReplayOptions ro = opt.replay;
            ro.sample_every = opt.samples == 0 ? 0 : std::max<uint64_t>(1, ops.size() / opt.samples);
            if (expected.found) {
                ro.record_capacity = expected.peak_live_blocks;
                ro.table_capacity = expected.peak_live_blocks * 4 / 3 + 1;
            }
            const uint64_t reserve = expected.found ? 2 * expected.peak_live_bytes + (1u << 20) : 0;

            std::ostringstream rows;
            std::string check_note = !expected.found ? "not checked, no row in stats.csv"
                                     : !checkable    ? "not checked, --max-ops replays a prefix"
                                                     : "matches traces/stats.csv";
            RunResult first;
            bool have_first = false;
            for (const std::string& policy : opt.policies) {
                if (policy == "implicit" && expected.peak_live_blocks > IMPLICIT_MAX_LIVE_BLOCKS) {
                    metrics << name << ',' << policy << ",skipped (too slow),,,,,,,,,,,,,,,,,,,,,\n";
                    char line[160];
                    std::snprintf(line, sizeof line, "  %-10s n/a (too slow with %llu live blocks)\n",
                                  policy.c_str(),
                                  static_cast<unsigned long long>(expected.peak_live_blocks));
                    rows << line;
                    std::cout << "  " << policy << ": skipped, too slow\n";
                    continue;
                }
                std::unique_ptr<Allocator> allocator = make_allocator(policy);
                allocator->init(reserve);
                std::vector<FragSample> samples;
                const RunResult r = replay(ops, *allocator, ro, samples);
                allocator.reset();

                if (checkable && (r.peak_live_bytes != expected.peak_live_bytes ||
                                  r.peak_live_blocks != expected.peak_live_blocks ||
                                  r.ops != expected.ops)) {
                    all_checks_passed = false;
                    check_note = "MISMATCH with traces/stats.csv (" + policy + ": " +
                                 std::to_string(r.ops) + " ops, peak " + std::to_string(r.peak_live_bytes) +
                                 " B in " + std::to_string(r.peak_live_blocks) + " blocks; expected " +
                                 std::to_string(expected.ops) + " ops, " +
                                 std::to_string(expected.peak_live_bytes) + " B in " +
                                 std::to_string(expected.peak_live_blocks) + " blocks)";
                }
                if (!have_first) {
                    first = r;
                    have_first = true;
                }

                write_metrics_row(metrics, name, policy, r);
                for (const FragSample& s : samples)
                    frag << name << ',' << policy << ',' << s.op << ',' << s.live_bytes << ','
                         << s.heap_bytes << ',' << s.free_bytes << ',' << s.largest_free << ','
                         << fmt("%.6f", s.fragmentation()) << '\n';

                char line[160];
                std::snprintf(line, sizeof line, "  %-10s %9.2f %7.3f %10.3f %11.3f %14.2f %12llu\n",
                              policy.c_str(), r.ops_per_sec() / 1e6, r.utilization(), r.frag_mean,
                              r.frag_final, r.blocks_per_search(),
                              static_cast<unsigned long long>(r.heap_bytes));
                rows << line;
                std::cout << "  " << policy << ": " << fmt("%.2f", r.seconds) << " s, "
                          << fmt("%.2f", r.ops_per_sec() / 1e6) << " Mops/s, utilization "
                          << fmt("%.3f", r.utilization()) << ", fragmentation "
                          << fmt("%.3f", r.frag_mean) << "\n";
            }

            summary << "\n" << name << ": " << ops.size() << " ops, peak live "
                    << (have_first ? first.peak_live_bytes : expected.peak_live_bytes) << " B in "
                    << (have_first ? first.peak_live_blocks : expected.peak_live_blocks) << " blocks ("
                    << check_note << ")\n";
            if (have_first)
                summary << "  hash table: " << fmt("%.2f", first.probes_per_search())
                        << " probes per search over " << first.table.searches << " searches\n";
            summary << "  policy        Mops/s    util  frag mean  frag final  blocks/search   heap bytes\n"
                    << rows.str();
        }

        std::ofstream out = open_output(opt.results_dir + "/summary.txt");
        out << summary.str();
        if (!all_checks_passed) {
            out << "\nReplay check FAILED for at least one trace; see above.\n";
            std::cerr << "allocsim: replay check failed, see " << opt.results_dir << "/summary.txt\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "allocsim: error: " << e.what() << '\n';
        return 1;
    }
    return all_checks_passed ? 0 : 1;
}
