// Tests for the trace reader's format errors, line numbers, and stats.csv lookup,
// and for the replay loop's bookkeeping on small hand-written traces.
//   test_replay SCRATCH_DIR
#include "allocator.h"
#include "replay.h"
#include "trace.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#define REQUIRE(condition)                                                        \
    do {                                                                          \
        if (!(condition))                                                         \
            throw std::runtime_error(std::to_string(__LINE__) + ": " #condition); \
    } while (0)

static std::string g_dir;

static std::string write_file(const std::string& name, const std::string& text) {
    const std::string path = g_dir + "/" + name;
    std::ofstream out(path, std::ios::binary);
    out << text;
    if (!out) throw std::runtime_error("cannot write " + path);
    return path;
}

// Parsing text must fail with an error that names line `line` and contains `what`.
static void expect_parse_error(const std::string& text, int line, const std::string& what) {
    const std::string path = write_file("bad.trace", text);
    try {
        read_trace(path);
    } catch (const std::runtime_error& e) {
        const std::string msg = e.what();
        const std::string where = path + ":" + std::to_string(line) + ": ";
        if (msg.find(where) == 0 && msg.find(what) != std::string::npos) return;
        throw std::runtime_error("wrong error for \"" + text + "\": " + msg);
    }
    throw std::runtime_error("no error for \"" + text + "\"");
}

static void test_valid_trace() {
    const std::string path = write_file(
        "ok.trace", "a 5641a2b3c4d0 24\nr 5641a2b3c4d0 48 5641a2b3c4e0\nf 5641a2b3c4e0\na 0 0\n");
    const std::vector<TraceOp> ops = read_trace(path);
    REQUIRE(ops.size() == 4);
    REQUIRE(ops[0].kind == TraceOp::Alloc && ops[0].id == 0x5641a2b3c4d0 && ops[0].size == 24);
    REQUIRE(ops[1].kind == TraceOp::Realloc && ops[1].id == 0x5641a2b3c4d0 && ops[1].size == 48 &&
            ops[1].new_id == 0x5641a2b3c4e0);
    REQUIRE(ops[2].kind == TraceOp::Free && ops[2].id == 0x5641a2b3c4e0);
    REQUIRE(ops[3].kind == TraceOp::Alloc && ops[3].id == 0 && ops[3].size == 0);

    REQUIRE(read_trace(write_file("empty.trace", "")).empty());
    REQUIRE(read_trace(write_file("max.trace", "f ffffffffffffffff\n"))[0].id == ~0ull);
}

static void test_format_errors() {
    expect_parse_error("a 10 24\nx 10\n", 2, "unknown op letter");
    expect_parse_error("a 10 24", 1, "unexpected end of file");
    expect_parse_error("a 1A 24\n", 1, "expected one space before the size");
    expect_parse_error("a  10 24\n", 1, "expected a lowercase hex id");
    expect_parse_error("a 0x10 24\n", 1, "expected one space before the size");
    expect_parse_error("a 10 24\r\n", 1, "expected end of line");
    expect_parse_error("a 10 24 \n", 1, "expected end of line");
    expect_parse_error("a 10\n", 1, "expected one space before the size");
    expect_parse_error("f 10\n\n", 2, "unknown op letter");
    expect_parse_error("a 10 1\nr 10 0 20\n", 2, "realloc to size 0");
    expect_parse_error("r 10 8\n", 1, "expected one space before the new id");
    expect_parse_error("a 10 99999999999999999999\n", 1, "overflows");
    expect_parse_error("f 11112222333344445\n", 1, "more than 16 hex digits");
}

static void test_stats_csv() {
    const std::string csv = write_file(
        "stats.csv", "peak_live_blocks,trace,ops,peak_live_bytes,extra\n7,foo,10,300,x\n9,bar,20,500,y\n");
    TraceStats s = read_trace_stats(csv, "bar");
    REQUIRE(s.found && s.ops == 20 && s.peak_live_bytes == 500 && s.peak_live_blocks == 9);
    REQUIRE(!read_trace_stats(csv, "baz").found);

    const std::string bad = write_file("bad_stats.csv", "trace,ops\nfoo,10\n");
    bool threw = false;
    try {
        read_trace_stats(bad, "foo");
    } catch (const std::runtime_error&) {
        threw = true;
    }
    REQUIRE(threw);
}

static RunResult run(const std::string& text, const char* policy, uint64_t sample_every,
                     std::vector<FragSample>& samples) {
    const std::vector<TraceOp> ops = read_trace(write_file("run.trace", text));
    std::unique_ptr<Allocator> allocator = make_allocator(policy);
    allocator->init(0);
    ReplayOptions options;
    options.sample_every = sample_every;
    return replay(ops, *allocator, options, samples);
}

static void test_replay_bookkeeping() {
    // Live bytes after each op are 100, 300, 200, 260, and 60. The first realloc
    // keeps id 1, and the second moves it to id 3.
    const std::string text = "a 1 100\na 2 200\nf 2\nr 1 160 1\nr 1 60 3\n";
    for (const char* policy : {"implicit", "explicit", "segregated", "rbtree"}) {
        std::vector<FragSample> samples;
        const RunResult r = run(text, policy, 1, samples);
        REQUIRE(r.ops == 5);
        REQUIRE(r.peak_live_bytes == 300 && r.peak_live_blocks == 2);
        REQUIRE(r.alloc.mallocs == 2 && r.alloc.frees == 1 && r.alloc.reallocs == 2);
        REQUIRE(r.utilization() > 0 && r.utilization() <= 1);
        REQUIRE(samples.size() == 5);  // one per op, and no duplicate at the end
        REQUIRE(samples[1].live_bytes == 300 && samples[4].live_bytes == 60);
        for (const FragSample& s : samples) {
            REQUIRE(s.largest_free <= s.free_bytes && s.free_bytes < s.heap_bytes);
            REQUIRE(s.fragmentation() >= 0 && s.fragmentation() < 1);
        }
        // Each malloc inserts once. The free looks up and removes. The realloc
        // that keeps its id only looks up; the one that changes it also removes and inserts.
        REQUIRE(r.table.searches == 8 && r.table.probes >= 8);
    }
}

static void test_fragmentation_value() {
    // Freeing id 2 leaves a 48 B hole between live blocks. The other free block
    // is the rest of the first 4096 B extension, after three 48 B blocks.
    std::vector<FragSample> samples;
    run("a 1 24\na 2 24\na 3 24\nf 2\n", "explicit", 0, samples);
    REQUIRE(samples.size() == 1);
    const FragSample& s = samples[0];
    REQUIRE(s.free_bytes == 4096 - 48 * 2 && s.largest_free == 4096 - 48 * 3);
    const double expected = 1.0 - double(4096 - 48 * 3) / double(4096 - 48 * 2);
    REQUIRE(s.fragmentation() > expected - 1e-12 && s.fragmentation() < expected + 1e-12);
}

static void expect_replay_error(const std::string& text, const std::string& what) {
    std::vector<FragSample> samples;
    try {
        run(text, "segregated", 0, samples);
    } catch (const std::runtime_error& e) {
        if (std::string(e.what()).find(what) != std::string::npos) return;
        throw std::runtime_error("wrong replay error: " + std::string(e.what()));
    }
    throw std::runtime_error("no replay error for \"" + text + "\"");
}

static void test_replay_errors() {
    expect_replay_error("a 1 8\nf 2\n", "trace line 2: unknown id");
    expect_replay_error("a 1 8\na 1 8\n", "trace line 2: id is already live");
    expect_replay_error("a 1 8\na 2 8\nr 1 16 2\n", "trace line 3: new id is already live");
    expect_replay_error("r 5 16 6\n", "trace line 1: unknown id");
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: test_replay SCRATCH_DIR\n");
        return EXIT_FAILURE;
    }
    g_dir = argv[1];
    const char* test = "?";
    try {
        test = "valid trace";           test_valid_trace();
        test = "format errors";         test_format_errors();
        test = "stats.csv";             test_stats_csv();
        test = "replay bookkeeping";    test_replay_bookkeeping();
        test = "fragmentation value";   test_fragmentation_value();
        test = "replay errors";         test_replay_errors();
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "%s failed at %s\n", test, failure.what());
        return EXIT_FAILURE;
    }
    std::puts("all trace reader and replay tests passed");
    return EXIT_SUCCESS;
}
