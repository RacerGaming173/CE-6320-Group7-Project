// Trace reader. Parses a decompressed trace file into a vector of operations,
// and reads the per-trace statistics that tools/capture.sh wrote to stats.csv.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

// One trace line. Each line is one op, so an op's line number is its index + 1.
struct TraceOp {
    enum Kind : uint8_t { Alloc, Realloc, Free };
    uint64_t id;      // the id being allocated, reallocated, or freed
    uint64_t new_id;  // set for Realloc only
    uint64_t size;    // set for Alloc and Realloc only
    Kind kind;
};

// Parses the whole file. Throws std::runtime_error naming the file and line on
// any line that breaks the format contract in README.md.
std::vector<TraceOp> read_trace(const std::string& path);

// The stats.csv columns the simulator uses. found is false if the trace has no row.
struct TraceStats {
    bool found = false;
    uint64_t ops = 0;
    uint64_t peak_live_bytes = 0;
    uint64_t peak_live_blocks = 0;
};

// Throws std::runtime_error if the file can't be read or lacks a needed column.
TraceStats read_trace_stats(const std::string& csv_path, const std::string& trace_name);
