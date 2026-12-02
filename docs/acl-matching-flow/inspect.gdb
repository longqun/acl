set pagination off
set disable-randomization off

python
import gdb
from itertools import groupby

PORT_HIGH_PREFIX = bytes.fromhex("06 96 A1 AF F4 D2 37 5F 80 FF FF")
CATEGORY_PACKET = bytes.fromhex("06 AB CD EF 01 00 00 01 02 00 00 00 50")
NODE_TYPES = {0: "DFA", 1: "SINGLE", 3: "QRANGE", 4: "MATCH"}


def array_storage(value, item_type):
    return value.address.cast(gdb.lookup_type(item_type).pointer())


def edges_at(node):
    for i in range(int(node["edge_count"])):
        edge = node["edges"][i]
        if int(edge["child"]):
            yield i, edge


def byte_targets(node):
    targets = [None] * 256
    for _, edge in edges_at(node):
        words = array_storage(edge["bytes"]["words"], "uint32_t")
        for i in range(256):
            if int(words[i // 32]) & (1 << (i % 32)):
                targets[i] = edge["child"]
    return targets


def stop_at(symbol, command, condition=None):
    breakpoint = gdb.Breakpoint(symbol, internal=True, temporary=True)
    if condition:
        breakpoint.condition = condition
    gdb.execute(command, to_string=True)


def follow_bytes(node, data):
    for byte in data:
        if int(node["match"]):
            break
        target = byte_targets(node)[byte]
        if target is None:
            return None
        node = target.dereference()
    return node


def match_table(index):
    return (index["transitions"] + int(index["match_index"])).cast(
        gdb.lookup_type("cppacl::detail::MatchResult").pointer())


def dump_node(node, targets):
    print("Node H at {:#x}: sizeof={}, edges={:#x}, edge_count={}, capacity={}, references={}".format(
        int(node.address), node.type.sizeof, int(node["edges"]), int(node["edge_count"]),
        int(node["capacity"]), int(node["references"])))
    for i, edge in edges_at(node):
        words = array_storage(edge["bytes"]["words"], "uint32_t")
        bitmap = " ".join("{:08X}".format(int(words[j])) for j in range(8))
        print("  Edge[{}] at {:#x}: {} -> {:#x}".format(i, int(edge.address), bitmap, int(edge["child"])))

    runs = groupby(range(256), lambda i: int(targets[i ^ 128]) if targets[i ^ 128] is not None else 0)
    print("Runs in signed byte order:")
    for child, positions in runs:
        values = [i ^ 128 for i in positions]
        print("  {:02X}–{:02X} -> {}".format(values[0], values[-1], hex(child) if child else "miss"))


def dump_index(node, index):
    encoded = int(node["encoded"])
    low = encoded & 0xFFFFFFFF
    node_type = NODE_TYPES[low >> 29]
    base = low & 0x1FFFFFFF
    count = int(node["entries"])
    transitions = index["transitions"]
    print("H = 0x{:016X} ({}, base={}, entries={})".format(encoded, node_type, base, count))
    if node_type == "DFA":
        slots = array_storage(node["dfa_slots"], "uint8_t")
        print("  DFA physical block per logical block: {}".format(", ".join(str(int(slots[i])) for i in range(4))))
    for value, slots in groupby(range(base, base + count), lambda i: int(transitions[i])):
        slots = list(slots)
        label = str(slots[0]) if len(slots) == 1 else "{}..{}".format(slots[0], slots[-1])
        print("  table[{}] = 0x{:016X}".format(label, value))

    trie = index["tries"]["_M_elems"][0]
    offsets = trie["offsets"]
    match_base = match_table(index)
    match_offset = int(match_base) - int(offsets)
    print("Index bytes={}, Trie root={}, offsets={}, MATCH offset={}".format(
        int(index["bytes"]), int(trie["root"]), ", ".join(str(int(offsets[i])) for i in range(4)),
        match_offset))
    match_count = (int(index["bytes"]) - match_offset) // match_base.type.target().sizeof
    for i in range(match_count):
        hit = match_base[i]
        value = int(array_storage(hit["values"], "uint32_t")[0])
        priority = int(array_storage(hit["priorities"], "int32_t")[0])
        print("  MATCH[{}]: value={}, priority={}".format(i, value, priority))


class DumpPortNode(gdb.Command):
    """Dump the documented H node using the Debug benchmark and an extracted fixture."""

    def __init__(self):
        super().__init__("acl-dump-port-node", gdb.COMMAND_USER)

    def invoke(self, arg, from_tty):
        stop_at("cppacl::detail::generate_index", "run")
        if int(gdb.parse_and_eval("count")) != 1:
            raise gdb.GdbError("Expected a single Trie from the two-rule or three-rule fixture.")
        node = follow_bytes(gdb.parse_and_eval("tries[0].root").dereference(), PORT_HIGH_PREFIX)
        if node is None or int(node["match"]):
            raise gdb.GdbError("The fixture path to the destination port is missing.")
        dump_node(node, byte_targets(node))
        # The caller still owns the build pool after generate_index returns.
        gdb.execute("finish", to_string=True)
        dump_index(node, gdb.history(0))
        gdb.execute("continue", to_string=True)
        if str(gdb.parse_and_eval("$_exitcode")) != "0":
            raise gdb.GdbError("ClassBench fixture validation failed.")


class DumpCategoryMatches(gdb.Command):
    """Dump both MATCH records and the scalar result from batch_across_tries."""

    def __init__(self):
        super().__init__("acl-dump-category-matches", gdb.COMMAND_USER)

    def invoke(self, arg, from_tty):
        stop_at("cppacl::AclContext::build", "run", "config.categories == 16")
        stop_at("cppacl::detail::generate_index", "continue")
        count = int(gdb.parse_and_eval("count"))
        if count != 2:
            raise gdb.GdbError("Expected two Tries in the multi-category regression.")

        tries = gdb.parse_and_eval("tries")
        leaves = []
        for i in range(count):
            trie = tries[i]
            offsets = array_storage(trie["offsets"], "uint32_t")
            data = bytes([CATEGORY_PACKET[int(offsets[0])]])
            for j in range(1, int(trie["offset_size"])):
                offset = int(offsets[j])
                data += CATEGORY_PACKET[offset:offset + 4]
            leaf = follow_bytes(trie["root"].dereference(), data)
            if leaf is None or not int(leaf["match"]):
                raise gdb.GdbError("Expected the sample packet to reach a leaf in each Trie.")
            leaves.append(leaf)

        gdb.execute("finish", to_string=True)
        matches = match_table(gdb.history(0))
        for i, leaf in enumerate(leaves):
            position = int(leaf["encoded"]) & 0x1FFFFFFF
            values = array_storage(matches[position]["values"], "uint32_t")
            priorities = array_storage(matches[position]["priorities"], "int32_t")
            print("Trie {} MATCH@{:X}: values={} priorities={}".format(
                i, position, [int(values[j]) for j in range(4)], [int(priorities[j]) for j in range(4)]))

        stop_at("cppacl::detail::RuntimeIndex::classify", "continue",
                "categories == 4 && count == 265 && vector_classifier == 0")
        key = gdb.parse_and_eval("keys[1]")
        if bytes(int(key[i]) for i in range(len(CATEGORY_PACKET))) != CATEGORY_PACKET:
            raise gdb.GdbError("The scalar regression no longer uses the documented packet.")
        output = gdb.parse_and_eval("results") + 4
        gdb.execute("finish", to_string=True)
        print("results[4..7] = {}".format([int(output[i]) for i in range(4)]))
        gdb.execute("continue", to_string=True)
        if str(gdb.parse_and_eval("$_exitcode")) != "0":
            raise gdb.GdbError("Multi-category regression failed.")


def rss_kib(status_path):
    with open(status_path) as status:
        return {key: int(value.split()[0]) for key, _, value in
                (line.partition(":") for line in status) if key in ("VmRSS", "VmHWM")}


class BuildRss(gdb.Command):
    """Measure the Linux benchmark process RSS during just the IPv4 build."""

    def __init__(self):
        super().__init__("acl-build-rss", gdb.COMMAND_USER)

    def invoke(self, arg, from_tty):
        breakpoints = gdb.rbreak(r"^cppacl::TrieMatcher::build[(]", minsyms=True)
        if not breakpoints:
            raise gdb.GdbError("The benchmark must retain TrieMatcher::build symbols.")
        gdb.execute("run", to_string=True)
        for breakpoint in breakpoints:
            breakpoint.delete()
        pid = gdb.selected_inferior().pid
        if not pid:
            raise gdb.GdbError("The benchmark did not enter TrieMatcher::build.")
        proc = "/proc/{}".format(pid)
        before = rss_kib(proc + "/status")["VmRSS"]
        with open(proc + "/clear_refs", "w") as refs:
            refs.write("5\n")
        gdb.execute("finish", to_string=True)
        after = rss_kib(proc + "/status")
        print("build_rss_before_kib={} build_rss_peak_kib={} build_rss_after_kib={}".format(
            before, after["VmHWM"], after["VmRSS"]))


DumpPortNode()
DumpCategoryMatches()
BuildRss()
end
