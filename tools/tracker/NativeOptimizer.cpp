#include "NativeOptimizer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace atmfx::tracker {
namespace {

constexpr uint8_t ID_PATTERN_END = 0x61;      // 97
constexpr uint8_t ID_SET_LOOP = 0x80;         // 128
constexpr uint8_t ID_CALL = 0x82;             // 130
constexpr uint8_t ID_U8_DELAY = 0x85;         // 133
constexpr uint8_t ID_CALL_REPEAT = 0x92;      // 146
constexpr uint8_t ID_U16_DELAY = 0x95;        // 149
constexpr uint8_t ID_SET_CUE = 0x77;          // 119
constexpr uint8_t ID_SET_TEMPO = 0x72;        // 114
constexpr uint8_t ID_ADD_TEMPO = 0x73;        // 115
constexpr uint8_t ID_CHANNEL_END = 0x61;      // 97, same opcode

constexpr unsigned MAX_CALL_DEPTH = 2;
constexpr unsigned COMMAND_BUDGET = 64;
constexpr unsigned MAX_PATTERNS = 255;
constexpr unsigned MAX_SCORE_BYTES = 65535;

bool isTargetCommand(uint8_t id) {
    return id == ID_SET_LOOP || id == ID_CALL || id == ID_CALL_REPEAT;
}

uint8_t commandSize(uint8_t id) {
    if (id <= 100) return 1;
    if (id >= 0x70 && id <= 0x77) return 2;
    switch (id) {
        case 0x80:
        case 0x81:
        case 0x82:
        case 0x83:
        case 0x84:
        case 0x85:
        case 0x86:
            return 2;
        case 0x91:
        case 0x92:
        case 0x94:
        case 0x95:
            return 3;
        case 0xA1:
        case 0xA6:
            return 4;
        default:
            return 0;
    }
}

ScoreCommand makeCommand(uint8_t id, std::initializer_list<uint8_t> params = {}) {
    ScoreCommand c;
    c.id = id;
    c.size = commandSize(id);
    unsigned i = 0;
    for (uint8_t p : params) {
        if (i < c.size - 1) c.params[i++] = p;
    }
    return c;
}

ScoreCommand makeCall(uint8_t target) { return makeCommand(ID_CALL, {target}); }
ScoreCommand makeCallRepeat(uint8_t target, unsigned plays) {
    ScoreCommand c = makeCommand(ID_CALL_REPEAT, {target, uint8_t(plays - 1)});
    return c;
}
ScoreCommand makePatternEnd() { return makeCommand(ID_PATTERN_END); }

void appendCommandBytes(std::string &out, const ScoreCommand &c) {
    out.push_back(char(c.id));
    for (unsigned i = 0; i + 1 < c.size; ++i) out.push_back(char(c.params[i]));
}

bool commandBytesEqual(const ScoreCommand &a, const ScoreCommand &b) {
    if (a.id != b.id || a.size != b.size) return false;
    for (unsigned i = 0; i + 1 < a.size; ++i) {
        if (a.params[i] != b.params[i]) return false;
    }
    return true;
}

uint32_t patternByteLength(const ScorePattern &p) {
    uint32_t n = 0;
    for (const auto &c : p.commands) n += c.size;
    return n;
}

std::string commandKey(const std::vector<ScoreCommand> &cmds) {
    std::string out;
    for (const auto &c : cmds) appendCommandBytes(out, c);
    return out;
}

bool serializeScore(const FullScore &score, std::vector<uint8_t> &out,
                    std::string *diagnostic) {
    auto fail = [&](const std::string &msg) {
        if (diagnostic) *diagnostic = msg;
        out.clear();
        return false;
    };
    const size_t n = score.patterns.size();
    if (n == 0 || n > MAX_PATTERNS) return fail("pattern count out of range");
    for (int i = 0; i < 4; ++i) {
        if (score.entries[i] >= n) return fail("entry pattern out of range");
    }
    const size_t header = 2 + 2 * n;
    const size_t data_start = header + 1 + 4;
    std::vector<uint8_t> data;
    std::vector<uint16_t> offsets;
    offsets.reserve(n);
    for (size_t p = 0; p < n; ++p) {
        if (score.patterns[p].commands.empty()) return fail("empty pattern");
        if (score.patterns[p].commands.back().id != ID_PATTERN_END)
            return fail("pattern does not end with PATTERN_END");
        if (data_start + data.size() > MAX_SCORE_BYTES)
            return fail("score exceeds 65535 bytes");
        offsets.push_back(uint16_t(data_start + data.size()));
        for (const auto &c : score.patterns[p].commands) {
            if (commandSize(c.id) == 0) return fail("unsupported opcode");
            if (c.size != commandSize(c.id)) return fail("command size mismatch");
            if (isTargetCommand(c.id) && c.params[0] >= n)
                return fail("pattern target out of range");
            data.push_back(c.id);
            for (unsigned i = 0; i + 1 < c.size; ++i)
                data.push_back(c.params[i]);
            if (data_start + data.size() > MAX_SCORE_BYTES)
                return fail("score exceeds 65535 bytes");
        }
    }
    const size_t total = data_start + data.size();
    if (total > MAX_SCORE_BYTES) return fail("score exceeds 65535 bytes");
    out.clear();
    out.reserve(total);
    out.push_back(0x03);
    out.push_back(uint8_t(n));
    for (uint16_t off : offsets) {
        out.push_back(uint8_t(off & 0xFF));
        out.push_back(uint8_t(off >> 8));
    }
    out.push_back(4);
    for (int i = 0; i < 4; ++i) out.push_back(score.entries[i]);
    out.insert(out.end(), data.begin(), data.end());
    return true;
}

// ---------------------------------------------------------------------------
// Structural graph and bounded tracker simulator

struct GraphInfo {
    std::vector<std::vector<uint8_t>> callEdges;
    std::vector<uint8_t> loopTargets;
    std::vector<int> incomingDepth;   // -1 = unreachable
    std::vector<int> depthBelow;      // longest call chain inside pattern
    std::vector<std::vector<uint8_t>> reach;
    int maxDepth = 0;
};

bool buildGraph(const FullScore &score, GraphInfo &g, std::string &diag) {
    const size_t n = score.patterns.size();
    g = GraphInfo{};
    g.callEdges.resize(n);
    g.incomingDepth.assign(n, -1);
    g.depthBelow.assign(n, 0);
    g.reach.assign(n, std::vector<uint8_t>(n, 0));
    std::set<uint8_t> loops;
    for (size_t p = 0; p < n; ++p) {
        for (const auto &c : score.patterns[p].commands) {
            if (c.id == ID_CALL || c.id == ID_CALL_REPEAT) {
                uint8_t t = c.params[0];
                if (t >= n) {
                    diag = "call target out of range";
                    return false;
                }
                if (std::find(g.callEdges[p].begin(), g.callEdges[p].end(), t) ==
                    g.callEdges[p].end()) {
                    g.callEdges[p].push_back(t);
                }
            } else if (c.id == ID_SET_LOOP) {
                uint8_t t = c.params[0];
                if (t >= n) {
                    diag = "loop target out of range";
                    return false;
                }
                loops.insert(t);
            }
        }
    }
    g.loopTargets.assign(loops.begin(), loops.end());

    // Call graph must be acyclic.
    std::vector<int> color(n, 0);
    std::function<bool(size_t)> visit = [&](size_t p) -> bool {
        color[p] = 1;
        for (uint8_t q : g.callEdges[p]) {
            if (color[q] == 1) return false;
            if (color[q] == 0 && !visit(q)) return false;
        }
        color[p] = 2;
        return true;
    };
    for (size_t p = 0; p < n; ++p) {
        if (color[p] == 0 && !visit(p)) {
            diag = "recursive call graph";
            return false;
        }
    }

    // Longest call chain below each pattern.
    std::function<int(size_t)> below = [&](size_t p) -> int {
        int best = 0;
        for (uint8_t q : g.callEdges[p]) best = std::max(best, 1 + below(q));
        g.depthBelow[p] = best;
        return best;
    };
    for (size_t p = 0; p < n; ++p) {
        if (g.depthBelow[p] == 0) below(p);
    }

    // Reachability within the call graph.
    for (size_t p = 0; p < n; ++p) {
        std::vector<uint8_t> stack;
        for (uint8_t q : g.callEdges[p]) {
            if (!g.reach[p][q]) {
                g.reach[p][q] = 1;
                stack.push_back(q);
            }
        }
        while (!stack.empty()) {
            uint8_t u = stack.back();
            stack.pop_back();
            for (uint8_t q : g.callEdges[u]) {
                if (!g.reach[p][q]) {
                    g.reach[p][q] = 1;
                    stack.push_back(q);
                }
            }
        }
    }

    // Maximum call depth from every entry and every loop root.
    auto relax = [&](auto &&self, size_t p, int depth) -> void {
        if (depth <= g.incomingDepth[p]) return;
        g.incomingDepth[p] = depth;
        g.maxDepth = std::max(g.maxDepth, depth);
        for (uint8_t q : g.callEdges[p]) self(self, q, depth + 1);
    };
    for (int i = 0; i < 4; ++i) relax(relax, score.entries[i], 0);
    for (uint8_t t : g.loopTargets) relax(relax, t, 0);
    if (g.maxDepth > int(MAX_CALL_DEPTH)) {
        diag = "call depth exceeds 2";
        return false;
    }
    return true;
}

struct SimFrame {
    uint32_t pc = 0;
    uint8_t pattern = 0;
    uint8_t repeats = 0;
};

struct SimVoice {
    SimFrame stack[3];
    uint8_t depth = 0;
    uint8_t loop = 255;
};

struct SimState {
    SimVoice voice[4];
    uint16_t delay[4] = {0, 0, 0, 0};
    uint8_t active_mask = 0xF0;
    uint8_t tick_rate = 25;
    bool stopped = false;
    bool error = false;
};

struct SimEvent {
    uint8_t channel = 0;
    uint8_t size = 0;
    uint8_t bytes[4] = {0, 0, 0, 0};

    bool operator==(const SimEvent &o) const {
        if (channel != o.channel || size != o.size) return false;
        for (int i = 0; i < size; ++i) {
            if (bytes[i] != o.bytes[i]) return false;
        }
        return true;
    }
};

struct SimStats {
    uint32_t max_call_depth = 0;
    uint32_t peak_commands = 0;
    uint32_t peak_command_tick = 0;
    uint64_t ticks = 0;
};

void pushEvent(std::vector<SimEvent> &events, uint8_t channel,
               const ScoreCommand &c) {
    SimEvent e;
    e.channel = channel;
    e.size = c.size;
    e.bytes[0] = c.id;
    for (unsigned i = 0; i + 1 < c.size; ++i) e.bytes[i + 1] = c.params[i];
    events.push_back(e);
}

SimState initialState(const FullScore &score) {
    SimState s;
    for (int n = 0; n < 4; ++n) {
        s.voice[n].depth = 0;
        s.voice[n].loop = 255;
        s.voice[n].stack[0] = {0, score.entries[n], 0};
        s.delay[n] = 0;
    }
    s.active_mask = 0xF0;
    s.tick_rate = 25;
    s.stopped = false;
    s.error = false;
    return s;
}

// Returns false on tracker error. Mirrors tracker.inc's tracker_tick and
// tracker_step scheduling exactly, recording applied (non-control) commands.
bool runTick(const FullScore &score, SimState &state, SimStats &stats,
             uint32_t tickIndex, std::vector<SimEvent> &events) {
    events.clear();
    uint8_t budget = COMMAND_BUDGET;
    uint32_t fetched = 0;
    uint32_t dynamicDepth = stats.max_call_depth;
    auto finish = [&]() {
        if (fetched > stats.peak_commands) {
            stats.peak_commands = fetched;
            stats.peak_command_tick = tickIndex;
        }
    };

    auto stepChannel = [&](int n) -> bool {
        SimVoice &v = state.voice[n];
        while (state.delay[n] == 0) {
            SimFrame *f = &v.stack[v.depth];
            if (f->pattern >= score.patterns.size()) return false;
            const auto &cmds = score.patterns[f->pattern].commands;
            if (!budget || f->pc >= cmds.size()) return false;
            --budget;
            ++fetched;
            const ScoreCommand cmd = cmds[f->pc++];

            if (cmd.id == ID_U16_DELAY) {
                state.delay[n] =
                    (uint16_t(cmd.params[0]) << 8) | cmd.params[1];
                pushEvent(events, uint8_t(n), cmd);
                return true;  // early return, no delay decrement
            }
            if (cmd.id == ID_CALL || cmd.id == ID_CALL_REPEAT) {
                uint8_t target = cmd.params[0];
                if (target >= score.patterns.size()) return false;
                if (v.depth + 1u >= 3) return false;
                ++v.depth;
                dynamicDepth = std::max<uint32_t>(dynamicDepth, v.depth);
                v.stack[v.depth] = {
                    0, target,
                    uint8_t(cmd.id == ID_CALL_REPEAT ? cmd.params[1] : 0)};
                continue;
            }
            if (cmd.id == ID_SET_LOOP) {
                uint8_t target = cmd.params[0];
                if (target >= score.patterns.size()) return false;
                v.loop = target;
                continue;
            }
            if (cmd.id == ID_PATTERN_END && v.depth > 0) {
                if (f->repeats) {
                    --f->repeats;
                    f->pc = 0;
                } else {
                    --v.depth;
                }
                continue;
            }
            if (cmd.id == ID_CHANNEL_END) {
                // stop_channel at depth zero
                state.active_mask ^= uint8_t(1u << (n + 4));
                state.delay[n] = 0xFFFF;
                continue;
            }
            pushEvent(events, uint8_t(n), cmd);
            if (cmd.id >= 64 && cmd.id <= 95) {
                state.delay[n] = uint16_t(cmd.id - 63);
            } else if (cmd.id == ID_U8_DELAY) {
                state.delay[n] = uint16_t(cmd.params[0]) + 1;
            } else if (cmd.id == ID_SET_TEMPO) {
                state.tick_rate = cmd.params[0];
            } else if (cmd.id == ID_ADD_TEMPO) {
                state.tick_rate =
                    uint8_t(state.tick_rate + int8_t(cmd.params[0]));
            }
        }
        --state.delay[n];
        return true;
    };

    for (unsigned pass = 0; pass < 2; ++pass) {
        for (int n = 0; n < 4; ++n) {
            if ((state.active_mask & (0x10u << n)) && !stepChannel(n)) {
                state.error = true;
                stats.max_call_depth = dynamicDepth;
                finish();
                return false;
            }
        }
        if (state.active_mask & 0xF0) {
            if (!state.tick_rate) {
                state.error = true;
                stats.max_call_depth = dynamicDepth;
                finish();
                return false;
            }
            stats.max_call_depth = dynamicDepth;
            finish();
            return true;
        }
        for (int n = 0; n < 4; ++n) {
            SimVoice &v = state.voice[n];
            if (v.loop == 255) continue;
            v.stack[0] = {0, v.loop, 0};
            state.delay[n] = 0;
            state.active_mask |= uint8_t(0x10u << n);
        }
        if (!(state.active_mask & 0xF0)) {
            state.stopped = true;
            stats.max_call_depth = dynamicDepth;
            finish();
            return true;
        }
    }
    // tracker.inc falls through to its invalid label if pass 1 restarts a
    // loop and then stops all channels again: a zero-progress loop is an
    // error, not a valid active state.
    state.error = true;
    stats.max_call_depth = dynamicDepth;
    finish();
    return false;
}

void appendStateKey(std::string &key, const SimState &s) {
    key.push_back(char(s.active_mask));
    key.push_back(char(s.tick_rate));
    for (int n = 0; n < 4; ++n) {
        const SimVoice &v = s.voice[n];
        key.push_back(char(v.loop));
        key.push_back(char(v.depth));
        key.push_back(char(s.delay[n] & 0xFF));
        key.push_back(char(s.delay[n] >> 8));
        for (unsigned i = 0; i <= v.depth && i < 3; ++i) {
            const SimFrame &f = v.stack[i];
            key.push_back(char(f.pattern));
            key.push_back(char(f.repeats));
            key.push_back(char(f.pc & 0xFF));
            key.push_back(char((f.pc >> 8) & 0xFF));
            key.push_back(char((f.pc >> 16) & 0xFF));
            key.push_back(char((f.pc >> 24) & 0xFF));
        }
    }
}

struct EquivResult {
    bool ok = false;
    bool workBound = false;
    std::string diagnostic;
    SimStats candidateStats;
    uint64_t ticks = 0;
    bool looped = false;
    bool finite = false;
};

EquivResult verifyEquivalent(const FullScore &original, const FullScore &candidate,
                             const FinalizeOptions &options) {
    EquivResult result;
    SimState a = initialState(original);
    SimState b = initialState(candidate);
    SimStats statsA, statsB;
    std::vector<SimEvent> eventsA, eventsB;
    std::unordered_map<std::string, uint64_t> seen;
    seen.reserve(4096);
    auto pairKey = [&]() {
        std::string key;
        key.reserve(128);
        appendStateKey(key, a);
        key.push_back('\xFE');
        appendStateKey(key, b);
        return key;
    };
    seen.emplace(pairKey(), 0);
    uint64_t tick = 0;
    while (tick < options.max_ticks) {
        bool okA = runTick(original, a, statsA, uint32_t(tick), eventsA);
        bool okB = runTick(candidate, b, statsB, uint32_t(tick), eventsB);
        if (!okA || !okB || a.error || b.error) {
            result.diagnostic =
                "tracker error during equivalence check at tick " +
                std::to_string(tick);
            result.workBound = false;
            return result;
        }
        if (eventsA.size() != eventsB.size()) {
            result.diagnostic = "expanded command count differs at tick " +
                                std::to_string(tick);
            return result;
        }
        for (size_t i = 0; i < eventsA.size(); ++i) {
            if (!(eventsA[i] == eventsB[i])) {
                result.diagnostic =
                    "expanded command differs at tick " +
                    std::to_string(tick) + " ch " +
                    std::to_string(int(eventsA[i].channel)) + " vs " +
                    std::to_string(int(eventsB[i].channel));
                return result;
            }
        }
        if (a.stopped || b.stopped) {
            if (a.stopped && b.stopped) {
                result.ok = true;
                result.finite = true;
                result.ticks = tick + 1;
                result.candidateStats = statsB;
                statsB.ticks = tick + 1;
                result.candidateStats.ticks = tick + 1;
                return result;
            }
            result.diagnostic = "stop timing differs at tick " +
                                std::to_string(tick);
            return result;
        }
        ++tick;
        std::string key = pairKey();
        if (seen.find(key) != seen.end()) {
            result.ok = true;
            result.looped = true;
            result.ticks = tick;
            statsB.ticks = tick;
            result.candidateStats = statsB;
            return result;
        }
        if (seen.size() >= options.max_states) {
            result.workBound = true;
            result.diagnostic = "equivalence state bound exceeded";
            return result;
        }
        seen.emplace(std::move(key), tick);
    }
    result.workBound = true;
    result.diagnostic = "equivalence tick bound exceeded";
    return result;
}

bool analyzeModel(const FullScore &score, const FinalizeOptions &options,
                  AnalysisStats &stats, bool &baselineValid, bool &truncated,
                  std::string &diag) {
    GraphInfo graph;
    if (!buildGraph(score, graph, diag)) {
        baselineValid = false;
        return false;
    }
    SimState state = initialState(score);
    SimStats sim;
    std::vector<SimEvent> events;
    std::unordered_map<std::string, uint64_t> seen;
    seen.reserve(8192);
    auto keyOf = [&]() {
        std::string key;
        appendStateKey(key, state);
        return key;
    };
    seen.emplace(keyOf(), 0);
    uint64_t tick = 0;
    while (tick < options.max_ticks) {
        if (!runTick(score, state, sim, uint32_t(tick), events)) {
            baselineValid = false;
            diag = "tracker error at tick " + std::to_string(tick);
            return false;
        }
        if (state.stopped) {
            stats = {};
            stats.max_call_depth = std::max<uint32_t>(
                uint32_t(graph.maxDepth), sim.max_call_depth);
            stats.peak_commands = sim.peak_commands;
            stats.peak_command_tick = sim.peak_command_tick;
            stats.simulated_ticks = tick + 1;
            stats.finite = true;
            stats.looped = false;
            baselineValid = true;
            return true;
        }
        ++tick;
        std::string key = keyOf();
        if (seen.find(key) != seen.end()) {
            stats = {};
            stats.max_call_depth = std::max<uint32_t>(
                uint32_t(graph.maxDepth), sim.max_call_depth);
            stats.peak_commands = sim.peak_commands;
            stats.peak_command_tick = sim.peak_command_tick;
            stats.simulated_ticks = tick;
            stats.looped = true;
            stats.finite = false;
            baselineValid = true;
            return true;
        }
        if (seen.size() >= options.max_states) {
            truncated = true;
            baselineValid = false;
            diag = "analysis state bound exceeded";
            return false;
        }
        seen.emplace(std::move(key), tick);
    }
    truncated = true;
    baselineValid = false;
    diag = "analysis tick bound exceeded";
    return false;
}

// ---------------------------------------------------------------------------
// Rewrites: canonical dedupe + repeat folding

uint32_t dedupePatterns(FullScore &score) {
    const size_t n = score.patterns.size();
    if (n < 2) return 0;
    std::vector<int> cls(n, 0);
    for (size_t iteration = 0; iteration <= n + 2; ++iteration) {
        std::map<std::string, int> ids;
        std::vector<int> next(n, 0);
        for (size_t p = 0; p < n; ++p) {
            std::string sig;
            for (const auto &c : score.patterns[p].commands) {
                sig.push_back(char(c.id));
                for (unsigned i = 0; i + 1 < c.size; ++i) {
                    if (i == 0 && isTargetCommand(c.id)) {
                        uint8_t t = c.params[0];
                        sig.push_back(char(t < n ? cls[t] : 0));
                    } else {
                        sig.push_back(char(c.params[i]));
                    }
                }
            }
            auto it = ids.find(sig);
            if (it == ids.end()) {
                int id = int(ids.size());
                ids.emplace(sig, id);
                next[p] = id;
            } else {
                next[p] = it->second;
            }
        }
        if (next == cls) break;
        bool samePartition = true;
        for (size_t i = 0; i < n && samePartition; ++i) {
            for (size_t j = i + 1; j < n; ++j) {
                if ((cls[i] == cls[j]) != (next[i] == next[j])) {
                    samePartition = false;
                    break;
                }
            }
        }
        cls = next;
        if (samePartition) break;
    }
    std::map<int, int> classToNew;
    std::vector<int> rep;
    std::vector<int> clsToNewIndex;
    for (size_t p = 0; p < n; ++p) {
        int c = cls[p];
        auto it = classToNew.find(c);
        if (it == classToNew.end()) {
            int idx = int(rep.size());
            classToNew[c] = idx;
            rep.push_back(int(p));
            clsToNewIndex.push_back(idx);
        }
    }
    if (rep.size() == n) return 0;
    std::vector<ScorePattern> next;
    next.reserve(rep.size());
    for (size_t ni = 0; ni < rep.size(); ++ni) {
        ScorePattern out;
        out.offset = 0;
        out.commands = score.patterns[rep[ni]].commands;
        for (auto &c : out.commands) {
            if (isTargetCommand(c.id)) {
                int oldTarget = c.params[0];
                c.params[0] = uint8_t(classToNew[cls[oldTarget]]);
            }
        }
        next.push_back(std::move(out));
    }
    uint8_t newEntries[4];
    for (int i = 0; i < 4; ++i) {
        newEntries[i] = uint8_t(classToNew[cls[score.entries[i]]]);
    }
    score.patterns = std::move(next);
    for (int i = 0; i < 4; ++i) score.entries[i] = newEntries[i];
    return uint32_t(n - score.patterns.size());
}

uint32_t foldPattern(ScorePattern &pattern) {
    std::vector<ScoreCommand> out;
    out.reserve(pattern.commands.size());
    uint32_t edits = 0;
    const auto &in = pattern.commands;
    for (size_t i = 0; i < in.size();) {
        if (in[i].id == ID_CALL || in[i].id == ID_CALL_REPEAT) {
            const uint8_t target = in[i].params[0];
            size_t j = i;
            uint32_t plays = 0;
            while (j < in.size() &&
                   (in[j].id == ID_CALL || in[j].id == ID_CALL_REPEAT) &&
                   in[j].params[0] == target) {
                plays += in[j].id == ID_CALL_REPEAT
                             ? uint32_t(in[j].params[1]) + 1u
                             : 1u;
                ++j;
            }
            std::vector<ScoreCommand> emitted;
            uint32_t remaining = plays;
            while (remaining > 0) {
                uint32_t chunk = std::min<uint32_t>(remaining, 256);
                if (chunk == 1)
                    emitted.push_back(makeCall(target));
                else
                    emitted.push_back(makeCallRepeat(target, chunk));
                remaining -= chunk;
            }
            bool changed = (j - i) != emitted.size();
            if (!changed) {
                for (size_t k = 0; k < emitted.size(); ++k) {
                    if (!commandBytesEqual(emitted[k], in[i + k])) {
                        changed = true;
                        break;
                    }
                }
            }
            if (changed) ++edits;
            out.insert(out.end(), emitted.begin(), emitted.end());
            i = j;
        } else {
            out.push_back(in[i++]);
        }
    }
    if (edits) pattern.commands = std::move(out);
    return edits;
}

uint32_t foldRepeats(FullScore &score) {
    uint32_t edits = 0;
    for (auto &p : score.patterns) edits += foldPattern(p);
    return edits;
}

struct NormalizeCounts {
    uint32_t removed = 0;
    uint32_t folds = 0;
};

void normalizeScore(FullScore &score, NormalizeCounts &counts) {
    for (unsigned iter = 0; iter < 8; ++iter) {
        bool changed = false;
        uint32_t removed = dedupePatterns(score);
        if (removed) {
            counts.removed += removed;
            changed = true;
        }
        uint32_t folds = foldRepeats(score);
        if (folds) {
            counts.folds += folds;
            changed = true;
        }
        if (!changed) break;
    }
    score.canonical_layout = true;
}

// ---------------------------------------------------------------------------
// Deterministic phrase extraction

struct Occurrence {
    int pattern = 0;
    int start = 0;  // command index
    int end = 0;    // exclusive
};

struct PhraseCandidate {
    std::string key;
    std::vector<ScoreCommand> sequence;
    int existingTarget = -1;
    std::vector<Occurrence> occurrences;
    int64_t savings = 0;
    uint32_t targetDepth = 0;
    int firstPattern = 0;
    int firstStart = 0;
    uint32_t byteLength = 0;
};

bool isBarrier(uint8_t id, bool allowCalls) {
    if (id == ID_PATTERN_END || id == ID_SET_LOOP || id == ID_SET_CUE)
        return true;
    if (!allowCalls && (id == ID_CALL || id == ID_CALL_REPEAT)) return true;
    return false;
}

std::vector<ScoreCommand> applyToPattern(const ScorePattern &pattern,
                                         const std::vector<Occurrence> &allOccs,
                                         int patternIndex, uint8_t target) {
    std::vector<Occurrence> local;
    for (const auto &o : allOccs) {
        if (o.pattern == patternIndex) local.push_back(o);
    }
    std::vector<ScoreCommand> out;
    size_t oi = 0;
    for (int i = 0; i < int(pattern.commands.size());) {
        if (oi < local.size() && local[oi].start == i) {
            out.push_back(makeCall(target));
            i = local[oi].end;
            ++oi;
        } else {
            out.push_back(pattern.commands[size_t(i)]);
            ++i;
        }
    }
    return out;
}

uint32_t commandsByteLength(const std::vector<ScoreCommand> &cmds) {
    uint32_t n = 0;
    for (const auto &c : cmds) n += c.size;
    return n;
}

struct PhraseSearchResult {
    bool accepted = false;
    FullScore score;
    NormalizeCounts counts;
    uint32_t rejectedCandidates = 0;
    uint32_t rejectedRewrites = 0;
    uint32_t phrasesExtracted = 0;
    uint32_t reuses = 0;
    bool truncated = false;
};

PhraseSearchResult runPhraseSearch(const FullScore &start,
                                   const FullScore &originalBaseline,
                                   const FinalizeOptions &options,
                                   uint64_t &probeBudget) {
    PhraseSearchResult result;
    result.score = start;
    std::vector<uint8_t> currentBytes;
    {
        std::string diag;
        if (!serializeScore(result.score, currentBytes, &diag)) return result;
    }
    bool madeProgress = true;
    while (madeProgress && !result.truncated) {
        madeProgress = false;
        for (int phase = 0; phase < 2; ++phase) {
            if (result.truncated) break;
            const bool allowCalls = phase == 1;
            GraphInfo graph;
            std::string gdiag;
            if (!buildGraph(result.score, graph, gdiag)) break;

            // Body map for reusing existing subpatterns.
            std::unordered_map<std::string, int> bodyMap;
            for (size_t p = 0; p < result.score.patterns.size(); ++p) {
                const auto &cmds = result.score.patterns[p].commands;
                if (cmds.empty() || cmds.back().id != ID_PATTERN_END) continue;
                std::vector<ScoreCommand> body(cmds.begin(), cmds.end() - 1);
                if (body.empty()) continue;
                std::string key = commandKey(body);
                if (bodyMap.find(key) == bodyMap.end())
                    bodyMap.emplace(std::move(key), int(p));
            }

            struct GroupData {
                uint32_t byteLength = 0;
                std::vector<Occurrence> occurrences;
            };
            std::unordered_map<std::string, GroupData> groups;
            bool probeTruncated = false;
            const size_t n = result.score.patterns.size();
            for (size_t p = 0; p < n && !probeTruncated; ++p) {
                const auto &cmds = result.score.patterns[p].commands;
                int segStart = 0;
                for (int i = 0; i <= int(cmds.size()) && !probeTruncated; ++i) {
                    if (i < int(cmds.size()) &&
                        !isBarrier(cmds[size_t(i)].id, allowCalls))
                        continue;
                    // segment [segStart, i)
                    for (int s = segStart; s < i && !probeTruncated; ++s) {
                        std::string key;
                        uint32_t L = 0;
                        for (int e = s; e < i; ++e) {
                            appendCommandBytes(key, cmds[size_t(e)]);
                            L += cmds[size_t(e)].size;
                            if (probeBudget == 0) {
                                result.truncated = true;
                                probeTruncated = true;
                                break;
                            }
                            --probeBudget;
                            if (L <= 2) continue;
                            auto &g = groups[key];
                            if (g.byteLength == 0) g.byteLength = L;
                            g.occurrences.push_back(
                                {int(p), s, e + 1});
                        }
                    }
                    segStart = i + 1;
                }
            }

            std::vector<PhraseCandidate> candidates;
            std::vector<std::string> sortedKeys;
            sortedKeys.reserve(groups.size());
            for (const auto &kv : groups) sortedKeys.push_back(kv.first);
            std::sort(sortedKeys.begin(), sortedKeys.end());
            auto inlineableBody = [&](uint8_t target,
                                      std::vector<ScoreCommand> &body) -> bool {
                if (target >= result.score.patterns.size()) return false;
                if (graph.depthBelow[target] != 0) return false;
                const auto &cmds = result.score.patterns[target].commands;
                if (cmds.size() < 2 || cmds.back().id != ID_PATTERN_END)
                    return false;
                body.assign(cmds.begin(), cmds.end() - 1);
                if (body.empty()) return false;
                for (const auto &c : body) {
                    if (c.id == ID_CALL || c.id == ID_CALL_REPEAT ||
                        c.id == ID_PATTERN_END || c.id == ID_SET_LOOP ||
                        c.id == ID_SET_CUE)
                        return false;
                }
                return true;
            };

            for (const auto &key : sortedKeys) {
                const GroupData &g = groups[key];
                if (g.occurrences.size() < 2 && bodyMap.find(key) == bodyMap.end())
                    continue;
                std::vector<ScoreCommand> seq;
                {
                    const Occurrence &o = g.occurrences.front();
                    const auto &p = result.score.patterns[o.pattern].commands;
                    seq.assign(p.begin() + o.start, p.begin() + o.end);
                }

                auto considerCandidate =
                    [&](std::vector<ScoreCommand> candidateSeq,
                        std::string tieKey) {
                        const std::string lookupKey =
                            !tieKey.empty() && tieKey[0] == '\x01'
                                ? tieKey.substr(1)
                                : tieKey;
                        auto bodyIt = bodyMap.find(lookupKey);
                        int existingTarget =
                            bodyIt == bodyMap.end() ? -1 : bodyIt->second;
                        uint32_t targetDepth = 0;
                        if (existingTarget >= 0) {
                            targetDepth =
                                uint32_t(graph.depthBelow[existingTarget]);
                        } else {
                            for (const auto &c : candidateSeq) {
                                if (c.id == ID_CALL ||
                                    c.id == ID_CALL_REPEAT) {
                                    uint8_t q = c.params[0];
                                    targetDepth = std::max<uint32_t>(
                                        targetDepth,
                                        uint32_t(1 + graph.depthBelow[q]));
                                }
                            }
                        }
                        // Determine eligibility by depth and acyclic graph.
                        std::vector<Occurrence> eligible;
                        for (const auto &o : g.occurrences) {
                            int D = graph.incomingDepth[o.pattern] >= 0
                                        ? graph.incomingDepth[o.pattern]
                                        : 0;
                            if (D + 1 + int(targetDepth) >
                                int(MAX_CALL_DEPTH))
                                continue;
                            if (existingTarget >= 0) {
                                if (existingTarget == o.pattern ||
                                    graph.reach[existingTarget][o.pattern])
                                    continue;
                            }
                            eligible.push_back(o);
                        }
                        // Select disjoint occurrences per pattern (earliest).
                        std::sort(eligible.begin(), eligible.end(),
                                  [](const Occurrence &a, const Occurrence &b) {
                                      if (a.pattern != b.pattern)
                                          return a.pattern < b.pattern;
                                      if (a.start != b.start)
                                          return a.start < b.start;
                                      return a.end < b.end;
                                  });
                        std::vector<Occurrence> chosen;
                        int lastPattern = -1;
                        int lastEnd = -1;
                        for (const auto &o : eligible) {
                            if (o.pattern != lastPattern) {
                                lastPattern = o.pattern;
                                lastEnd = -1;
                            }
                            if (o.start < lastEnd) continue;
                            chosen.push_back(o);
                            lastEnd = o.end;
                        }
                        if (chosen.empty()) return;
                        if (chosen.size() < 2 && existingTarget < 0) {
                            ++result.rejectedCandidates;
                            return;
                        }
                        if (existingTarget < 0 &&
                            result.score.patterns.size() >= MAX_PATTERNS) {
                            ++result.rejectedCandidates;
                            return;
                        }
                        if (existingTarget >= 0 && g.byteLength <= 2) {
                            ++result.rejectedCandidates;
                            return;
                        }
                        // Exact local size delta including repeat folding.
                        uint8_t targetPlaceholder =
                            existingTarget >= 0
                                ? uint8_t(existingTarget)
                                : uint8_t(result.score.patterns.size());
                        int64_t oldAffectedBytes = 0;
                        int64_t newAffectedBytes = 0;
                        std::set<int> affected;
                        for (const auto &o : chosen)
                            affected.insert(o.pattern);
                        for (int p : affected) {
                            const auto &pat =
                                result.score.patterns[size_t(p)];
                            oldAffectedBytes += patternByteLength(pat);
                            ScorePattern temp;
                            temp.commands = applyToPattern(
                                pat, chosen, p, targetPlaceholder);
                            foldPattern(temp);
                            newAffectedBytes +=
                                commandsByteLength(temp.commands);
                        }
                        uint32_t replacementBytes =
                            commandsByteLength(candidateSeq);
                        int64_t overhead =
                            existingTarget >= 0
                                ? 0
                                : int64_t(replacementBytes) + 1 + 2;
                        int64_t savings =
                            oldAffectedBytes - newAffectedBytes - overhead;
                        if (savings <= 0) {
                            ++result.rejectedCandidates;
                            return;
                        }
                        PhraseCandidate cand;
                        cand.key = std::move(tieKey);
                        cand.sequence = std::move(candidateSeq);
                        cand.existingTarget = existingTarget;
                        cand.occurrences = chosen;
                        cand.savings = savings;
                        cand.targetDepth = targetDepth;
                        cand.firstPattern = chosen.front().pattern;
                        cand.firstStart = chosen.front().start;
                        cand.byteLength = g.byteLength;
                        candidates.push_back(std::move(cand));
                    };

                considerCandidate(seq, key);

                // Selective inlining: when a call-containing sequence cannot
                // be nested within the two-call limit as calls, inline pure
                // leaf bodies into a new leaf phrase. Depth stays bounded and
                // the structural verifier remains the acceptance gate.
                if (allowCalls) {
                    bool sawCall = false;
                    bool inlineOk = true;
                    std::vector<ScoreCommand> expanded;
                    for (const auto &c : seq) {
                        if (c.id == ID_CALL) {
                            sawCall = true;
                            std::vector<ScoreCommand> body;
                            if (!inlineableBody(c.params[0], body)) {
                                inlineOk = false;
                                break;
                            }
                            expanded.insert(expanded.end(), body.begin(),
                                            body.end());
                        } else if (c.id == ID_CALL_REPEAT) {
                            sawCall = true;
                            inlineOk = false;
                            break;
                        } else {
                            expanded.push_back(c);
                        }
                        if (expanded.size() > 2048) {
                            inlineOk = false;
                            break;
                        }
                    }
                    if (sawCall && inlineOk && !expanded.empty()) {
                        std::string expandedKey = commandKey(expanded);
                        considerCandidate(std::move(expanded),
                                          std::string(1, '\x01') + expandedKey);
                    }
                }
            }
            if (candidates.empty()) {
                if (probeTruncated) break;
                continue;
            }
            std::sort(candidates.begin(), candidates.end(),
                      [](const PhraseCandidate &a, const PhraseCandidate &b) {
                          if (a.savings != b.savings)
                              return a.savings > b.savings;
                          if (a.targetDepth != b.targetDepth)
                              return a.targetDepth < b.targetDepth;
                          if (a.firstPattern != b.firstPattern)
                              return a.firstPattern < b.firstPattern;
                          if (a.firstStart != b.firstStart)
                              return a.firstStart < b.firstStart;
                          return a.key < b.key;
                      });

            bool acceptedThisPhase = false;
            for (const auto &cand : candidates) {
                FullScore trial = result.score;
                uint8_t target = 0;
                if (cand.existingTarget >= 0) {
                    target = uint8_t(cand.existingTarget);
                } else {
                    target = uint8_t(trial.patterns.size());
                    ScorePattern fresh;
                    fresh.offset = 0;
                    fresh.commands = cand.sequence;
                    fresh.commands.push_back(makePatternEnd());
                    trial.patterns.push_back(std::move(fresh));
                }
                std::set<int> affected;
                for (const auto &o : cand.occurrences) affected.insert(o.pattern);
                for (int p : affected) {
                    trial.patterns[size_t(p)].commands = applyToPattern(
                        trial.patterns[size_t(p)], cand.occurrences, p, target);
                }
                NormalizeCounts norm;
                normalizeScore(trial, norm);
                std::vector<uint8_t> trialBytes;
                std::string diag;
                if (!serializeScore(trial, trialBytes, &diag)) {
                    ++result.rejectedRewrites;
                    continue;
                }
                ParseResult reparsed = parseFullScore(trialBytes.data(),
                                                      trialBytes.size());
                if (!reparsed.ok) {
                    ++result.rejectedRewrites;
                    continue;
                }
                AnalysisStats trialStats;
                bool baselineValid = false, truncated = false;
                std::string analyzeDiag;
                if (!analyzeModel(reparsed.score, options, trialStats,
                                  baselineValid, truncated, analyzeDiag)) {
                    ++result.rejectedRewrites;
                    continue;
                }
                if (trialStats.peak_commands > COMMAND_BUDGET ||
                    trialStats.max_call_depth > MAX_CALL_DEPTH) {
                    ++result.rejectedRewrites;
                    continue;
                }
                EquivResult eq = verifyEquivalent(
                    originalBaseline, reparsed.score, options);
                if (!eq.ok) {
                    ++result.rejectedRewrites;
                    continue;
                }
                if (trialBytes.size() >= currentBytes.size()) {
                    ++result.rejectedRewrites;
                    continue;
                }
                // Accept.
                result.score = std::move(reparsed.score);
                currentBytes = std::move(trialBytes);
                result.counts.removed += norm.removed;
                result.counts.folds += norm.folds;
                if (cand.existingTarget >= 0)
                    ++result.reuses;
                else
                    ++result.phrasesExtracted;
                result.accepted = true;
                madeProgress = true;
                acceptedThisPhase = true;
                break;
            }
            if (acceptedThisPhase) break;
            if (result.truncated) break;
            // If phase 0 had candidates but all rejected, continue to phase 1.
        }
    }
    return result;
}

}  // namespace

bool ScoreCommand::operator==(const ScoreCommand &other) const {
    if (id != other.id || size != other.size) return false;
    for (unsigned i = 0; i + 1 < size; ++i) {
        if (params[i] != other.params[i]) return false;
    }
    return true;
}

ParseResult parseFullScore(const uint8_t *data, size_t len) {
    ParseResult result;
    auto fail = [&](const std::string &msg) {
        result.ok = false;
        result.diagnostic = msg;
        result.score = FullScore{};
        return result;
    };
    if (!data) return fail("null score pointer");
    if (len < 2) return fail("score shorter than header");
    if (len > MAX_SCORE_BYTES) return fail("score exceeds 65535 bytes");
    if (data[0] != 0x03) return fail("unsupported score format");
    const unsigned n = data[1];
    if (n == 0) return fail("zero patterns");
    const size_t header = 2 + 2 * n;
    const size_t dataStart = header + 1 + 4;  // 7 + 2n
    if (len <= dataStart) return fail("score truncated in header");
    if (data[header] != 4) return fail("channel count must be 4");
    std::vector<uint16_t> offsets(n);
    for (unsigned i = 0; i < n; ++i) {
        offsets[i] = uint16_t(data[2 + 2 * i]) |
                     (uint16_t(data[3 + 2 * i]) << 8);
        if (offsets[i] < dataStart || offsets[i] >= len)
            return fail("pattern offset out of bounds");
    }
    uint8_t entries[4];
    for (int i = 0; i < 4; ++i) {
        entries[i] = data[header + 1 + i];
        if (entries[i] >= n) return fail("entry pattern out of range");
    }
    FullScore score;
    score.entries[0] = entries[0];
    score.entries[1] = entries[1];
    score.entries[2] = entries[2];
    score.entries[3] = entries[3];
    score.patterns.resize(n);
    std::vector<size_t> ends(n, 0);
    for (unsigned p = 0; p < n; ++p) {
        size_t pos = offsets[p];
        score.patterns[p].offset = uint32_t(pos);
        while (true) {
            if (pos >= len) return fail("unterminated pattern");
            uint8_t id = data[pos];
            uint8_t size = commandSize(id);
            if (size == 0) return fail("unsupported opcode");
            if (size > len - pos) return fail("truncated command");
            ScoreCommand c;
            c.id = id;
            c.size = size;
            for (unsigned i = 0; i + 1 < size; ++i)
                c.params[i] = data[pos + 1 + i];
            if (isTargetCommand(id) && c.params[0] >= n)
                return fail("pattern target out of range");
            score.patterns[p].commands.push_back(c);
            pos += size;
            if (id == ID_PATTERN_END) break;
        }
        ends[p] = pos;
    }
    // Overlapping pattern command spans are rejected; identical aliases are
    // accepted but marked non-canonical so the optimizer preserves them.
    for (unsigned i = 0; i < n; ++i) {
        for (unsigned j = i + 1; j < n; ++j) {
            if (offsets[i] == offsets[j]) continue;
            size_t si = offsets[i], ei = ends[i];
            size_t sj = offsets[j], ej = ends[j];
            if ((si < sj && sj < ei) || (sj < si && si < ej) ||
                (si < sj && ej < ei) || (sj < si && ei < ej))
                return fail("overlapping pattern layout");
        }
    }
    bool canonical = true;
    size_t expected = dataStart;
    for (unsigned p = 0; p < n; ++p) {
        if (offsets[p] != expected) {
            canonical = false;
            break;
        }
        if (ends[p] <= offsets[p]) {
            canonical = false;
            break;
        }
        expected = ends[p];
    }
    if (expected != len) canonical = false;
    score.canonical_layout = canonical;
    result.ok = true;
    result.score = std::move(score);
    return result;
}

bool serializeFullScore(const FullScore &score, std::vector<uint8_t> &out,
                        std::string *diagnostic) {
    return serializeScore(score, out, diagnostic);
}

AnalyzeResult analyzeNativeScore(const uint8_t *data, size_t len,
                                 const FinalizeOptions &options) {
    AnalyzeResult result;
    ParseResult parsed = parseFullScore(data, len);
    if (!parsed.ok) {
        result.diagnostic = parsed.diagnostic;
        return result;
    }
    AnalysisStats stats;
    bool baselineValid = false, truncated = false;
    std::string diag;
    if (!analyzeModel(parsed.score, options, stats, baselineValid, truncated,
                      diag)) {
        result.truncated = truncated;
        result.baseline_valid = baselineValid;
        result.diagnostic = diag;
        result.stats = stats;
        result.stats.original_bytes = uint32_t(len);
        result.stats.pattern_count = uint32_t(parsed.score.patterns.size());
        return result;
    }
    stats.original_bytes = uint32_t(len);
    stats.pattern_count = uint32_t(parsed.score.patterns.size());
    result.ok = true;
    result.baseline_valid = true;
    result.stats = stats;
    return result;
}

FinalizeResult finalizeNative(const std::string &name, const uint8_t *data,
                              size_t len, const PlaybackVerifier &verifier,
                              const FinalizeOptions &options) {
    FinalizeResult result;
    result.report.name = name;
    result.report.original_bytes = len;
    auto fail = [&](const std::string &diagnostic, const char *reason) {
        result.ok = false;
        result.bytes.clear();
        result.diagnostic = name + ": " + diagnostic;
        result.report.status = "failed";
        result.report.reason = reason;
        return result;
    };

    ParseResult parsed = parseFullScore(data, len);
    if (!parsed.ok) return fail(parsed.diagnostic, "malformed score");
    result.report.original_patterns = uint32_t(parsed.score.patterns.size());

    AnalysisStats baselineStats;
    bool baselineValid = false, baselineTruncated = false;
    std::string baselineDiag;
    if (!analyzeModel(parsed.score, options, baselineStats, baselineValid,
                      baselineTruncated, baselineDiag)) {
        return fail("invalid baseline playback: " + baselineDiag,
                    "invalid baseline");
    }

    std::vector<uint8_t> original(data, data + len);
    std::vector<uint8_t> emitted = original;
    FullScore finalScore = parsed.score;
    AnalysisStats finalStats = baselineStats;
    NormalizeCounts totalCounts;
    bool changed = false;
    uint32_t rejectedCandidates = 0;
    uint32_t rejectedRewrites = 0;
    uint32_t phrasesExtracted = 0;
    uint32_t reuses = 0;
    bool truncated = false;
    std::string reason;

    if (!parsed.score.canonical_layout) {
        reason = "unfamiliar layout preserved";
    } else {
        FullScore current = parsed.score;
        NormalizeCounts initialNorm;
        normalizeScore(current, initialNorm);
        totalCounts.removed += initialNorm.removed;
        totalCounts.folds += initialNorm.folds;
        bool normalizedChanged =
            initialNorm.removed > 0 || initialNorm.folds > 0;
        GraphInfo initialGraph;
        std::string gdiag;
        if (!buildGraph(current, initialGraph, gdiag))
            return fail(gdiag, "invalid baseline");
        uint64_t probeBudget = options.max_candidates;
        PhraseSearchResult search =
            runPhraseSearch(current, parsed.score, options, probeBudget);
        rejectedCandidates += search.rejectedCandidates;
        rejectedRewrites += search.rejectedRewrites;
        phrasesExtracted += search.phrasesExtracted;
        reuses += search.reuses;
        truncated = search.truncated;
        totalCounts.removed += search.counts.removed;
        totalCounts.folds += search.counts.folds;
        changed = normalizedChanged || search.accepted ||
                  search.counts.removed > 0 || search.counts.folds > 0 ||
                  phrasesExtracted > 0 || reuses > 0;
        if (changed) {
            current = std::move(search.score);
            NormalizeCounts pre;
            normalizeScore(current, pre);
            totalCounts.removed += pre.removed;
            totalCounts.folds += pre.folds;
            std::vector<uint8_t> bytes;
            std::string serDiag;
            if (!serializeScore(current, bytes, &serDiag))
                return fail(serDiag, "serialization failed");
            ParseResult finalParsed = parseFullScore(bytes.data(), bytes.size());
            if (!finalParsed.ok)
                return fail(finalParsed.diagnostic, "final parse failed");
            AnalysisStats fStats;
            bool fValid = false, fTruncated = false;
            std::string fDiag;
            if (!analyzeModel(finalParsed.score, options, fStats, fValid,
                              fTruncated, fDiag))
                return fail("final analysis failed: " + fDiag,
                            "final analysis failed");
            EquivResult eq =
                verifyEquivalent(parsed.score, finalParsed.score, options);
            if (!eq.ok)
                return fail("final structural verification failed: " +
                                eq.diagnostic,
                            "structural verification failed");
            if (bytes.size() < original.size()) {
                emitted = std::move(bytes);
                finalScore = std::move(finalParsed.score);
                finalStats = fStats;
            } else {
                changed = false;
                reason = "no profitable rewrite";
            }
        } else {
            reason = truncated ? "search truncated" : "no profitable rewrite";
        }
    }
    if (!changed) {
        emitted = original;
        finalScore = parsed.score;
        finalStats = baselineStats;
    }

    result.report.emitted_bytes = emitted.size();
    result.report.emitted_patterns = uint32_t(finalScore.patterns.size());
    result.report.max_call_depth = finalStats.max_call_depth;
    result.report.peak_commands = finalStats.peak_commands;
    result.report.peak_command_tick = finalStats.peak_command_tick;
    result.report.rejected_candidates = rejectedCandidates;
    result.report.rejected_rewrites = rejectedRewrites;
    result.report.duplicate_patterns_removed = totalCounts.removed;
    result.report.repeat_folds = totalCounts.folds;
    result.report.phrases_extracted = phrasesExtracted;
    result.report.existing_pattern_reuses = reuses;
    result.report.truncated = truncated;

    if (verifier) {
        std::string verifyDiag;
        PlaybackCoverage coverage;
        bool verified =
            verifier(name, original.data(), original.size(), emitted.data(),
                     emitted.size(), verifyDiag, &coverage);
        result.report.verified = verified;
        result.report.verified_frames = coverage.frames;
        result.report.verified_samples = coverage.samples;
        if (!verified) {
            return fail("playback verification failed: " +
                            (verifyDiag.empty() ? "mismatch" : verifyDiag),
                        "playback verification failed");
        }
    }

    result.ok = true;
    result.bytes = std::move(emitted);
    result.report.status = changed ? "optimized" : "unchanged";
    result.report.reason = changed ? "" : reason;
    return result;
}

BatchResult finalizeNativeBatch(const std::vector<BatchInput> &inputs,
                                const FinalizeOptions &options) {
    BatchResult batch;
    batch.results.reserve(inputs.size());
    for (const auto &in : inputs) {
        FinalizeResult one =
            finalizeNative(in.name, in.data, in.len, in.verifier, options);
        if (!one.ok) {
            batch.ok = false;
            batch.results.clear();
            batch.diagnostic =
                one.diagnostic.empty() ? (in.name + ": failed") : one.diagnostic;
            return batch;
        }
        batch.results.push_back(std::move(one));
    }
    batch.ok = true;
    return batch;
}

}  // namespace atmfx::tracker
