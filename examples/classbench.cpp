#include "acl_context.h"
#include "trie_matcher.h"

#include <arpa/inet.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

#ifdef __linux__
#include <sched.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

using Ipv4Rule = cppacl::AclRuleFor<5>;

struct Trace {
    std::vector<query_params> queries;
    std::vector<uint32_t> labels;
};

template <typename UInt = uint32_t>
UInt number(std::string_view input, uint64_t max, int base = 10) {
    UInt result = 0;
    const auto parsed = std::from_chars(input.data(), input.data() + input.size(), result, base);
    if (parsed.ec != std::errc{} || parsed.ptr != input.data() + input.size() || result > max) {
        throw std::runtime_error("invalid number " + std::string(input));
    }
    return result;
}

uint32_t hex(std::string_view input) {
    if (input.substr(0, 2) == "0x" || input.substr(0, 2) == "0X") input.remove_prefix(2);
    return number(input, UINT8_MAX, 16);
}

unsigned cidr(const std::string &input, uint32_t &first, uint32_t &last) {
    const auto slash = input.find('/');
    if (slash == std::string::npos) throw std::runtime_error("missing CIDR prefix length");
    in_addr address{};
    if (inet_pton(AF_INET, input.substr(0, slash).c_str(), &address) != 1) {
        throw std::runtime_error("invalid IPv4 address " + input);
    }
    const auto length = number(std::string_view(input).substr(slash + 1), 32);
    const uint32_t mask = length ? UINT32_MAX << (32 - length) : 0;
    first = ntohl(address.s_addr) & mask;
    last = first | ~mask;
    return length;
}

template <typename Read>
void read_lines(const std::string &path, Read read) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path);
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(file, line)) {
        ++line_number;
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == '#') continue;
        std::istringstream fields(line);
        try {
            read(fields);
        } catch (const std::exception &error) {
            throw std::runtime_error(path + ":" + std::to_string(line_number) + ": " + error.what());
        }
    }
    if (!file.eof()) throw std::runtime_error("cannot read " + path);
}

std::vector<acl_rule> load_rules(const std::string &path, std::vector<Ipv4Rule> &native, bool allow_flags) {
    std::vector<acl_rule> rules;
    read_lines(path, [&](std::istringstream &fields) {
        std::string src, dst, sport, sport_end, dport, dport_end, proto, extra;
        char source_separator, destination_separator;
        if (!(fields >> src >> dst >> sport >> source_separator >> sport_end
                     >> dport >> destination_separator >> dport_end >> proto) ||
            src.front() != '@' ||
            source_separator != ':' || destination_separator != ':') {
            throw std::runtime_error("expected @source destination sport : end dport : end protocol/mask");
        }
        // Original ClassBench rules may include a flags/mask column after protocol.
        if (allow_flags && fields >> extra) {
            const auto slash = extra.find('/');
            if (slash == std::string::npos) throw std::runtime_error("expected ClassBench flags/mask");
        }
        if (fields >> extra) throw std::runtime_error("unexpected field after ACL rule");
        if (rules.size() == cppacl::acl_max_priority) {
            throw std::runtime_error("too many rules for distinct AclContext priorities");
        }
        acl_rule rule{};
        rule.id = rules.size() + 1;
        // TrieMatcher resolves equal priorities by ascending rule ID.
        rule.priority = 1;
        rule.action = ACL_ACTION_ALLOW;
        auto &m = rule.match;
        const auto src_prefix = cidr(src.substr(1), m.src_ip_start, m.src_ip_end);
        const auto dst_prefix = cidr(dst, m.dst_ip_start, m.dst_ip_end);
        m.src_port_start = number(sport, UINT16_MAX);
        m.src_port_end = number(sport_end, UINT16_MAX);
        m.dst_port_start = number(dport, UINT16_MAX);
        m.dst_port_end = number(dport_end, UINT16_MAX);
        if (m.src_port_start > m.src_port_end || m.dst_port_start > m.dst_port_end) {
            throw std::runtime_error("reversed port range");
        }
        const auto slash = proto.find('/');
        if (slash == std::string::npos) throw std::runtime_error("missing protocol mask");
        const auto value = hex(std::string_view(proto).substr(0, slash));
        const auto mask = hex(std::string_view(proto).substr(slash + 1));
        for (unsigned p = 0; p <= UINT8_MAX; ++p) {
            if ((p & mask) == (value & mask)) proto_mask_set(&m.protocol_mask, p);
        }
        rules.push_back(rule);
        Ipv4Rule wire_rule{};
        wire_rule.userdata = rule.id;
        wire_rule.priority = cppacl::acl_max_priority - static_cast<int32_t>(rules.size() - 1);
        wire_rule.category_mask = 1;
        wire_rule.fields[0] = {m.src_ip_start, src_prefix};
        wire_rule.fields[1] = {m.dst_ip_start, dst_prefix};
        wire_rule.fields[2] = {m.src_port_start, m.src_port_end};
        wire_rule.fields[3] = {m.dst_port_start, m.dst_port_end};
        wire_rule.fields[4] = {value, mask};
        native.push_back(wire_rule);
    });
    if (rules.empty()) throw std::runtime_error("empty rules file " + path);
    return rules;
}

uint32_t trace_ip(std::string_view input) {
    if (input.substr(0, 2) == "0x" || input.substr(0, 2) == "0X") {
        return number(input.substr(2), UINT32_MAX, 16);
    }
    return number(input, UINT32_MAX);
}

Trace load_trace(const std::string &path, uint32_t rule_count, bool dpdk_ipv4, bool classbench_raw) {
    Trace trace;
    read_lines(path, [&](std::istringstream &fields) {
        std::string src, dst, sport, dport, proto, label, extra;
        if (!(fields >> src >> dst >> sport >> dport >> proto >> label)) {
            throw std::runtime_error("expected source destination sport dport protocol rule_id");
        }
        // Legacy ClassBench traces place a flags field before the rule number.
        if ((dpdk_ipv4 || classbench_raw) && fields >> extra) label = extra;
        if (fields >> extra) throw std::runtime_error("unexpected field after trace record");
        query_params query{};
        query.src_ip = trace_ip(src);
        query.dst_ip = trace_ip(dst);
        query.src_port = number(sport, UINT16_MAX);
        query.dst_port = number(dport, UINT16_MAX);
        query.protocol = number(proto, UINT8_MAX);
        trace.queries.push_back(query);
        // DPDK fixtures use rule indices starting at zero.
        trace.labels.push_back(classbench_raw ? 0 : dpdk_ipv4 ? number(label, rule_count - 1) + 1
                                                            : number(label, rule_count));
    });
    if (trace.queries.empty()) throw std::runtime_error("empty trace file " + path);
    return trace;
}

uint32_t linear_match(const std::vector<acl_rule> &rules, const query_params &q) {
    for (const auto &rule : rules) {
        const auto &m = rule.match;
        if (q.src_ip >= m.src_ip_start && q.src_ip <= m.src_ip_end &&
            q.dst_ip >= m.dst_ip_start && q.dst_ip <= m.dst_ip_end &&
            q.src_port >= m.src_port_start && q.src_port <= m.src_port_end &&
            q.dst_port >= m.dst_port_start && q.dst_port <= m.dst_port_end &&
            proto_mask_test(&m.protocol_mask, q.protocol)) return rule.id;
    }
    return 0;
}

uint32_t rule_id(const acl_rule *rule) { return rule ? rule->id : 0; }
uint32_t rule_id(uint32_t id) { return id; }

template <typename Result>
void check_results(const char *name, const Trace &trace, const std::vector<Result> &results) {
    for (std::size_t i = 0; i < results.size(); ++i) {
        const uint32_t actual = rule_id(results[i]);
        if (actual != trace.labels[i]) {
            throw std::runtime_error(std::string(name) + " packet " + std::to_string(i + 1) +
                " expected " + std::to_string(trace.labels[i]) + " got " + std::to_string(actual));
        }
    }
}

void print_rate(const char *name, double build_ms, double count, double seconds) {
    std::cout << std::fixed << std::setprecision(2) << name << " build_ms=" << build_ms
              << " ns_per_query=" << seconds * 1e9 / count
              << " Mqps=" << count / seconds / 1e6 << '\n';
}

template <typename Result, typename Classify>
void run(const char *name, const Trace &trace, uint32_t repeats, double build_ms,
         Classify classify) {
    std::vector<Result> results(trace.queries.size());
    classify(results.data());
    check_results(name, trace, results);

    const auto start = Clock::now();
    for (uint32_t i = 0; i < repeats; ++i) classify(results.data());
    print_rate(name, build_ms, static_cast<double>(results.size()) * repeats,
               std::chrono::duration<double>(Clock::now() - start).count());
}

std::vector<unsigned> parse_cpus(std::string_view list) {
#ifdef __linux__
    cpu_set_t allowed;
    if (sched_getaffinity(0, sizeof(allowed), &allowed) != 0) {
        throw std::runtime_error("cannot get CPU affinity");
    }
    std::vector<unsigned> cpus;
    for (;;) {
        const auto comma = list.find(',');
        const auto cpu = number<unsigned>(list.substr(0, comma), CPU_SETSIZE - 1);
        if (!CPU_ISSET(cpu, &allowed) || std::find(cpus.begin(), cpus.end(), cpu) != cpus.end()) {
            throw std::runtime_error("--cpus requires distinct CPUs from the process affinity");
        }
        cpus.push_back(cpu);
        if (comma == std::string_view::npos) return cpus;
        list.remove_prefix(comma + 1);
    }
#else
    (void)list;
    throw std::runtime_error("--cpus requires Linux CPU affinity");
#endif
}

template <typename Result, typename Classify>
void run_parallel(const char *name, const Trace &trace, uint32_t repeats, double build_ms,
                  const std::vector<unsigned> &cpus, std::size_t burst, Classify classify) {
#ifdef __linux__
    const auto count = trace.queries.size();
    const auto bursts = 1 + (count - 1) / burst;
    if (cpus.size() > bursts) throw std::runtime_error("each CPU needs at least one burst of the trace");

    struct Worker {
        std::promise<void> ready;
        std::exception_ptr error;
        Clock::time_point finished;
    };
    std::vector<Result> results(count);
    std::vector<Worker> workers(cpus.size());
    std::vector<std::thread> threads;
    threads.reserve(cpus.size());
    std::promise<bool> start_workers;
    const auto start_signal = start_workers.get_future().share();
    try {
        for (std::size_t i = 0; i < cpus.size(); ++i) {
            threads.emplace_back([&, i] {
                auto &worker = workers[i];
                const auto first = bursts * i / cpus.size() * burst;
                const auto end = std::min(count, bursts * (i + 1) / cpus.size() * burst);
                const auto sweep = [&] {
                    for (auto pos = first; pos < end; pos += burst) {
                        classify(pos, results.data() + pos, std::min(burst, end - pos));
                    }
                };
                try {
                    cpu_set_t pin;
                    CPU_ZERO(&pin);
                    CPU_SET(cpus[i], &pin);
                    if (sched_setaffinity(0, sizeof(pin), &pin) != 0) {
                        throw std::runtime_error("cannot bind worker to CPU " + std::to_string(cpus[i]));
                    }
                    sweep();
                } catch (...) {
                    worker.error = std::current_exception();
                }
                worker.ready.set_value();
                if (!start_signal.get() || worker.error) return;
                try {
                    for (uint32_t pass = 0; pass < repeats; ++pass) sweep();
                    worker.finished = Clock::now();
                } catch (...) {
                    worker.error = std::current_exception();
                }
            });
        }
    } catch (...) {
        start_workers.set_value(false);
        for (auto &thread : threads) thread.join();
        throw;
    }

    for (auto &worker : workers) worker.ready.get_future().wait();
    const auto start = Clock::now();
    start_workers.set_value(true);
    for (auto &thread : threads) thread.join();
    auto end = start;
    for (const auto &worker : workers) {
        if (worker.error) std::rethrow_exception(worker.error);
        end = std::max(end, worker.finished);
    }
    check_results(name, trace, results);
    print_rate(name, build_ms, static_cast<double>(count) * repeats,
               std::chrono::duration<double>(end - start).count());
#else
    (void)name;
    (void)trace;
    (void)repeats;
    (void)build_ms;
    (void)cpus;
    (void)burst;
    (void)classify;
#endif
}

constexpr unsigned protocol_offset = 9;
constexpr unsigned source_ip_offset = 12;
constexpr unsigned destination_ip_offset = 16;
constexpr unsigned source_port_offset = 20;
constexpr unsigned destination_port_offset = 22;

cppacl::AclConfig native_config(const cppacl::FieldOrder &order) {
    using Type = cppacl::FieldType;
    const cppacl::FieldDef src_ip{Type::Mask, 4, 0, 1, source_ip_offset - protocol_offset};
    const cppacl::FieldDef dst_ip{Type::Mask, 4, 1, 2, destination_ip_offset - protocol_offset};
    const cppacl::FieldDef src_port{Type::Range, 2, 2, 3, source_port_offset - protocol_offset};
    const cppacl::FieldDef dst_port{Type::Range, 2, 3, 3, destination_port_offset - protocol_offset};
    cppacl::AclConfig config{{{Type::Bitmask, 1, 4, 0, 0}}};
    bool ports_added = false;
    for (const auto field : order) {
        switch (field) {
            case cppacl::TupleField::SourceIp: config.fields.push_back(src_ip); break;
            case cppacl::TupleField::DestinationIp: config.fields.push_back(dst_ip); break;
            case cppacl::TupleField::SourcePort:
            case cppacl::TupleField::DestinationPort:
                if (!ports_added) {
                    config.fields.push_back(src_port);
                    config.fields.push_back(dst_port);
                    ports_added = true;
                }
                break;
        }
    }
    return config;
}

using Ipv4Header = std::array<uint8_t, destination_port_offset + 2>;

Ipv4Header packet_header(const query_params &query) {
    Ipv4Header packet{};
    packet[0] = 0x45;
    packet[protocol_offset] = query.protocol;
    const auto store = [&](unsigned offset, unsigned size, uint32_t value) {
        for (unsigned i = size; i > 0; --i) {
            packet[offset + i - 1] = static_cast<uint8_t>(value);
            value >>= 8;
        }
    };
    store(source_ip_offset, 4, query.src_ip);
    store(destination_ip_offset, 4, query.dst_ip);
    store(source_port_offset, 2, query.src_port);
    store(destination_port_offset, 2, query.dst_port);
    return packet;
}

constexpr std::array<std::string_view, 4> field_names{"src-ip", "dst-ip", "src-port", "dst-port"};

cppacl::FieldOrder parse_order(std::string_view input) {
    constexpr std::string_view protocol = "proto,";
    if (input.substr(0, protocol.size()) == protocol) input.remove_prefix(protocol.size());
    cppacl::FieldOrder order;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto comma = input.find(',');
        if ((comma == std::string_view::npos) != (i + 1 == order.size())) {
            throw std::runtime_error("--order requires four comma-separated tuple fields");
        }
        const auto name = input.substr(0, comma);
        std::size_t field = 0;
        while (field < field_names.size() && field_names[field] != name) ++field;
        if (field == field_names.size()) throw std::runtime_error("unknown tuple field " + std::string(name));
        order[i] = static_cast<cppacl::TupleField>(field);
        if (comma != std::string_view::npos) input.remove_prefix(comma + 1);
    }
    return order;
}

} // namespace

int main(int argc, char **argv) {
    try {
        bool dpdk_ipv4 = false;
        bool classbench_raw = false;
        std::optional<cppacl::FieldOrder> order;
        std::size_t max_index_bytes = 0;
        std::size_t max_build_bytes = 0;
        auto deduplication = cppacl::IndexDeduplication::Disabled;
        std::size_t ipv4_batch = 64;
        auto index_pages = cppacl::IndexPagePolicy::Default;
        std::optional<unsigned> burst_size;
        auto algorithm = cppacl::AclAlgorithm::Automatic;
        std::vector<unsigned> cpus;
        int first = 1;
        for (; first < argc; ++first) {
            const std::string_view argument(argv[first]);
            constexpr std::string_view order_option = "--order=";
            constexpr std::string_view index_budget_option = "--max-index-bytes=";
            constexpr std::string_view build_budget_option = "--max-build-bytes=";
            constexpr std::string_view algorithm_option = "--native-algorithm=";
            constexpr std::string_view cpus_option = "--cpus=";
            constexpr std::string_view burst_option = "--burst=";
            constexpr std::string_view ipv4_batch_option = "--ipv4-batch=";
            if (argument == "--dpdk-ipv4") {
                dpdk_ipv4 = true;
            } else if (argument == "--classbench-raw") {
                classbench_raw = true;
            } else if (argument == "--index-huge-pages") {
                index_pages = cppacl::IndexPagePolicy::PreferHugePages;
            } else if (argument == "--deduplicate-nodes") {
                deduplication = cppacl::IndexDeduplication::Enabled;
            } else if (argument.substr(0, order_option.size()) == order_option) {
                order = parse_order(argument.substr(order_option.size()));
            } else if (argument.substr(0, index_budget_option.size()) == index_budget_option) {
                max_index_bytes = number<std::size_t>(argument.substr(index_budget_option.size()),
                                                      std::numeric_limits<std::size_t>::max());
            } else if (argument.substr(0, build_budget_option.size()) == build_budget_option) {
                max_build_bytes = number<std::size_t>(argument.substr(build_budget_option.size()),
                                                      std::numeric_limits<std::size_t>::max());
            } else if (argument.substr(0, algorithm_option.size()) == algorithm_option) {
                const auto name = argument.substr(algorithm_option.size());
                if (name == "auto") algorithm = cppacl::AclAlgorithm::Automatic;
                else if (name == "scalar") algorithm = cppacl::AclAlgorithm::Scalar;
                else if (name == "avx2") algorithm = cppacl::AclAlgorithm::Avx2;
                else if (name == "avx512") algorithm = cppacl::AclAlgorithm::Avx512;
                else if (name == "sse") algorithm = cppacl::AclAlgorithm::Sse;
                else if (name == "avx512x16") algorithm = cppacl::AclAlgorithm::Avx512X16;
                else if (name == "avx512-idle") algorithm = cppacl::AclAlgorithm::Avx512Idle;
                else if (name == "avx512x16-idle") algorithm = cppacl::AclAlgorithm::Avx512X16Idle;
                else if (name == "avx512x32-pair") algorithm = cppacl::AclAlgorithm::Avx512X32Pair;
                else if (name == "avx512x32-first-gather") algorithm = cppacl::AclAlgorithm::Avx512X32FirstGather;
                else if (name == "avx512x32-qword-gather") algorithm = cppacl::AclAlgorithm::Avx512X32QwordGather;
                else if (name == "avx512-refill") algorithm = cppacl::AclAlgorithm::Avx512Refill;
                else if (name == "avx2-refill") algorithm = cppacl::AclAlgorithm::Avx2Refill;
                else if (name == "sse-refill") algorithm = cppacl::AclAlgorithm::SseRefill;
                else throw std::runtime_error("invalid native algorithm");
            } else if (argument.substr(0, cpus_option.size()) == cpus_option) {
                cpus = parse_cpus(argument.substr(cpus_option.size()));
            } else if (argument.substr(0, burst_option.size()) == burst_option) {
                burst_size = number<unsigned>(argument.substr(burst_option.size()), UINT32_MAX);
                if (*burst_size == 0) throw std::runtime_error("--burst must be positive");
            } else if (argument.substr(0, ipv4_batch_option.size()) == ipv4_batch_option) {
                ipv4_batch = number<unsigned>(argument.substr(ipv4_batch_option.size()), 256);
                if (ipv4_batch != 64 && ipv4_batch != 128 && ipv4_batch != 256) {
                    throw std::runtime_error("--ipv4-batch must be 64, 128 or 256");
                }
            } else {
                break;
            }
        }
        if (argc != first + 2 && argc != first + 3) {
            std::cerr << "Usage: benchmark_classbench [--dpdk-ipv4|--classbench-raw] [--order=FIELDS] [--max-index-bytes=BYTES]"
                         " [--max-build-bytes=BYTES] [--deduplicate-nodes] [--ipv4-batch=64|128|256]"
                         " [--index-huge-pages] [--native-algorithm=ALGORITHM] [--cpus=LIST] [--burst=N] RULES TRACE [REPEATS]\n";
            return 2;
        }
        if (dpdk_ipv4 && classbench_raw) throw std::runtime_error("select only one input format");
        std::vector<Ipv4Rule> native_rules;
        const auto rules = load_rules(argv[first], native_rules, dpdk_ipv4 || classbench_raw);
        auto trace = load_trace(argv[first + 1], rules.size(), dpdk_ipv4, classbench_raw);
        const auto trace_count = trace.queries.size();
        const auto burst = burst_size ? std::min<std::size_t>(*burst_size, trace_count)
                                     : cpus.empty() ? trace_count : std::size_t{64};
        const auto classify_trace = [burst, trace_count](auto *results, const auto &classify) {
            for (std::size_t pos = 0; pos < trace_count; pos += burst) {
                classify(pos, results + pos, std::min(burst, trace_count - pos));
            }
        };
        const auto repeats = argc == first + 3 ? number(argv[first + 2], UINT32_MAX) : 5;
        if (repeats == 0) throw std::runtime_error("REPEATS must be positive");
        for (std::size_t i = 0; i < trace.queries.size(); ++i) {
            const auto expected = linear_match(rules, trace.queries[i]);
            if (classbench_raw) {
                trace.labels[i] = expected;
            } else if (trace.labels[i] != expected) {
                throw std::runtime_error("trace packet " + std::to_string(i + 1) +
                    " label " + std::to_string(trace.labels[i]) +
                    " disagrees with first matching rule " + std::to_string(expected));
            }
        }
        std::cout << "rules=" << rules.size() << " packets=" << trace.queries.size()
                  << " repeats=" << repeats << '\n';

        cppacl::TrieMatcher trie;
        const auto field_order = order ? *order : cppacl::choose_field_order(rules.data(), rules.size(),
                                                                            max_index_bytes, max_build_bytes,
                                                                            deduplication);
        const auto start = Clock::now();
        if (deduplication == cppacl::IndexDeduplication::Enabled) {
            trie.build(rules.data(), rules.size(), field_order, max_index_bytes, index_pages, max_build_bytes,
                       deduplication);
        } else {
            trie.build(rules.data(), rules.size(), field_order, max_index_bytes, index_pages, max_build_bytes);
        }
        const double build_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        const auto classify_batch = [&](std::size_t first, const acl_rule **results, std::size_t count) {
            if (ipv4_batch == 64) trie.classify(trace.queries.data() + first, results, count);
            else trie.classify(trace.queries.data() + first, results, count, ipv4_batch);
        };
        if (cpus.empty()) {
            run<const acl_rule *>("trie_single", trace, repeats, build_ms, [&](const acl_rule **results) {
                for (std::size_t i = 0; i < trace.queries.size(); ++i) {
                    results[i] = trie.match(trace.queries[i]);
                }
            });
            run<const acl_rule *>("trie_batch", trace, repeats, build_ms, [&](const acl_rule **results) {
                classify_trace(results, classify_batch);
            });
        } else {
            run_parallel<const acl_rule *>("trie_batch", trace, repeats, build_ms, cpus, burst, classify_batch);
        }
        auto config = native_config(trie.field_order());
        config.max_index_bytes = max_index_bytes;
        config.max_build_bytes = max_build_bytes;
        config.index_pages = index_pages;
        config.deduplication = deduplication;
        cppacl::AclContext native(native_rules.size(), 5);
        const auto native_start = Clock::now();
        native.add_rules(native_rules.data(), native_rules.size());
        native.build(config);
        const auto native_build_ms = std::chrono::duration<double, std::milli>(
            Clock::now() - native_start).count();
        std::vector<Ipv4Header> packets;
        packets.reserve(trace.queries.size());
        for (const auto &query : trace.queries) packets.push_back(packet_header(query));
        std::vector<const uint8_t *> data;
        data.reserve(packets.size());
        for (const auto &packet : packets) data.push_back(packet.data() + protocol_offset);
        const auto classify_native = [&](std::size_t first, uint32_t *results, std::size_t count) {
            native.classify(data.data() + first, results, count, 1, algorithm);
        };
        if (cpus.empty()) {
            run<uint32_t>("acl_scalar", trace, repeats, native_build_ms, [&](uint32_t *results) {
                native.classify(data.data(), results, data.size(), 1, cppacl::AclAlgorithm::Scalar);
            });
            run<uint32_t>("acl_native", trace, repeats, native_build_ms, [&](uint32_t *results) {
                classify_trace(results, classify_native);
            });
        } else {
            run_parallel<uint32_t>("acl_native", trace, repeats, native_build_ms, cpus, burst, classify_native);
        }
        std::cout << "trie_index_bytes=" << trie.index_bytes()
                  << " tries=" << trie.trie_count() << " trie_order=proto";
        for (const auto field : trie.field_order()) {
            std::cout << ',' << field_names[static_cast<unsigned>(field)];
        }
        std::cout << '\n';
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
