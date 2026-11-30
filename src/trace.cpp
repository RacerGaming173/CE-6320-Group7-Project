// Trace reader and stats.csv lookup.
#include "trace.h"

#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

static std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(path + ": cannot open");
    in.seekg(0, std::ios::end);
    std::string data(static_cast<std::size_t>(in.tellg()), '\0');
    in.seekg(0, std::ios::beg);
    in.read(&data[0], static_cast<std::streamsize>(data.size()));
    if (!in) throw std::runtime_error(path + ": read failed");
    return data;
}

namespace {

class Parser {
public:
    Parser(const std::string& path, const std::string& data)
        : path_(path), p_(data.data()), end_(data.data() + data.size()) {}

    bool done() const { return p_ == end_; }
    uint64_t line() const { return line_; }

    [[noreturn]] void fail(const char* what) const {
        throw std::runtime_error(path_ + ":" + std::to_string(line_) + ": " + what);
    }

    char take() {
        if (p_ == end_) fail("unexpected end of file");
        return *p_++;
    }

    void expect(char c, const char* what) {
        if (take() != c) fail(what);
    }

    uint64_t hex() {
        uint64_t v = 0;
        int digits = 0;
        while (p_ != end_ && ((*p_ >= '0' && *p_ <= '9') || (*p_ >= 'a' && *p_ <= 'f'))) {
            if (++digits > 16) fail("id has more than 16 hex digits");
            v = (v << 4) | uint64_t(*p_ <= '9' ? *p_ - '0' : *p_ - 'a' + 10);
            ++p_;
        }
        if (digits == 0) fail("expected a lowercase hex id");
        return v;
    }

    uint64_t dec() {
        uint64_t v = 0;
        int digits = 0;
        while (p_ != end_ && *p_ >= '0' && *p_ <= '9') {
            uint64_t d = uint64_t(*p_ - '0');
            if (v > (UINT64_MAX - d) / 10) fail("size overflows 64 bits");
            v = v * 10 + d;
            ++digits;
            ++p_;
        }
        if (digits == 0) fail("expected a decimal size");
        return v;
    }

    void next_line() { ++line_; }

private:
    std::string path_;
    const char* p_;
    const char* end_;
    uint64_t line_ = 1;
};

}  // namespace

std::vector<TraceOp> read_trace(const std::string& path) {
    const std::string data = read_file(path);
    std::vector<TraceOp> ops;
    std::size_t lines = 0;
    for (char c : data) lines += (c == '\n');
    ops.reserve(lines);

    Parser in(path, data);
    while (!in.done()) {
        TraceOp op{0, 0, 0, TraceOp::Alloc};
        const char kind = in.take();
        if (kind == 'a') op.kind = TraceOp::Alloc;
        else if (kind == 'r') op.kind = TraceOp::Realloc;
        else if (kind == 'f') op.kind = TraceOp::Free;
        else in.fail("unknown op letter (expected a, r, or f)");

        in.expect(' ', "expected one space after the op letter");
        op.id = in.hex();
        if (op.kind != TraceOp::Free) {
            in.expect(' ', "expected one space before the size");
            op.size = in.dec();
        }
        if (op.kind == TraceOp::Realloc) {
            if (op.size == 0) in.fail("realloc to size 0 must be written as f");
            in.expect(' ', "expected one space before the new id");
            op.new_id = in.hex();
        }
        in.expect('\n', "expected end of line");
        ops.push_back(op);
        in.next_line();
    }
    return ops;
}

static std::vector<std::string> split_csv_line(const std::string& line) {
    std::vector<std::string> fields;
    std::stringstream ss(line);
    std::string field;
    while (std::getline(ss, field, ',')) fields.push_back(field);
    return fields;
}

TraceStats read_trace_stats(const std::string& csv_path, const std::string& trace_name) {
    std::ifstream in(csv_path);
    if (!in) throw std::runtime_error(csv_path + ": cannot open");
    std::string line;
    if (!std::getline(in, line)) throw std::runtime_error(csv_path + ": empty file");
    const std::vector<std::string> header = split_csv_line(line);
    auto column = [&](const char* name) {
        for (std::size_t i = 0; i < header.size(); ++i)
            if (header[i] == name) return i;
        throw std::runtime_error(csv_path + ": no column named " + name);
    };
    const std::size_t c_trace = column("trace"), c_ops = column("ops"),
                      c_bytes = column("peak_live_bytes"), c_blocks = column("peak_live_blocks");

    TraceStats stats;
    while (std::getline(in, line)) {
        const std::vector<std::string> f = split_csv_line(line);
        if (f.size() != header.size() || f[c_trace] != trace_name) continue;
        stats.found = true;
        stats.ops = std::stoull(f[c_ops]);
        stats.peak_live_bytes = std::stoull(f[c_bytes]);
        stats.peak_live_blocks = std::stoull(f[c_blocks]);
        break;
    }
    return stats;
}
