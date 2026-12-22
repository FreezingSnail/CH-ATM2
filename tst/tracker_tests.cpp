// Host-only native tracker optimizer tests. Framework-free C++17; run by
// `make test` (in addition to the existing CHAtm core tests).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "NativeOptimizer.h"
#include "NativeVerifier.h"
#include "atm_cmd_constants.h"

using namespace chatm::tracker;

namespace {

int g_checks = 0;
int g_failures = 0;
const char *g_test = "";

#define CHECK(cond)                                                            \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            std::printf("  FAIL [%s] %s:%d: %s\n", g_test, __FILE__, __LINE__, \
                        #cond);                                                \
        }                                                                      \
    } while (0)

#define CHECK_EQ(actual, expected)                                             \
    do {                                                                       \
        ++g_checks;                                                            \
        const long long a_ = (long long)(actual);                              \
        const long long e_ = (long long)(expected);                            \
        if (a_ != e_) {                                                        \
            ++g_failures;                                                      \
            std::printf("  FAIL [%s] %s:%d: %s == %s (%lld != %lld)\n",        \
                        g_test, __FILE__, __LINE__, #actual, #expected, a_,    \
                        e_);                                                   \
        }                                                                      \
    } while (0)

#define CHECK_STR(actual, expected)                                            \
    do {                                                                       \
        ++g_checks;                                                            \
        if (std::string(actual) != std::string(expected)) {                    \
            ++g_failures;                                                      \
            std::printf("  FAIL [%s] %s:%d: %s == %s ('%s' != '%s')\n",        \
                        g_test, __FILE__, __LINE__, #actual, #expected,        \
                        std::string(actual).c_str(),                           \
                        std::string(expected).c_str());                        \
        }                                                                      \
    } while (0)

constexpr uint8_t kFormat = 0x03;
constexpr uint8_t kEnd = ATM_CMD_I_PATTERN_END;      // 97
constexpr uint8_t kLoop = ATM_CMD_P_SET_LOOP_PATTERN; // 128
constexpr uint8_t kCall = ATM_CMD_P_CALL;            // 130
constexpr uint8_t kRepeat = ATM_CMD_P_CALL_REPEAT;   // 146
constexpr uint8_t kU8Delay = ATM_CMD_P_U8_DELAY;     // 133
constexpr uint8_t kU16Delay = ATM_CMD_P_U16_DELAY;   // 149
constexpr uint8_t kVolume = ATM_CMD_1P_SET_VOLUME;   // 116
constexpr uint8_t kCue = ATM_CMD_1P_SET_CUE;         // 119
constexpr uint8_t kDelay1 = ATM_CMD_I_DELAY_1_TICK;  // 64

ScoreCommand c1(uint8_t id) {
    ScoreCommand c;
    c.id = id;
    c.size = 1;
    return c;
}
ScoreCommand c2(uint8_t id, uint8_t p0) {
    ScoreCommand c;
    c.id = id;
    c.size = 2;
    c.params[0] = p0;
    return c;
}
ScoreCommand c3(uint8_t id, uint8_t p0, uint8_t p1) {
    ScoreCommand c;
    c.id = id;
    c.size = 3;
    c.params[0] = p0;
    c.params[1] = p1;
    return c;
}
ScoreCommand c4(uint8_t id, uint8_t p0, uint8_t p1, uint8_t p2) {
    ScoreCommand c;
    c.id = id;
    c.size = 4;
    c.params[0] = p0;
    c.params[1] = p1;
    c.params[2] = p2;
    return c;
}
ScoreCommand end() { return c1(kEnd); }
ScoreCommand loop(uint8_t target) { return c2(kLoop, target); }
ScoreCommand call(uint8_t target) { return c2(kCall, target); }
ScoreCommand repeat(uint8_t target, unsigned plays) {
    return c3(kRepeat, target, uint8_t(plays - 1));
}
ScoreCommand volume(uint8_t v) { return c2(kVolume, v); }
ScoreCommand delay1(uint8_t ticks) {
    return c1(uint8_t(kDelay1 + ticks - 1));  // 1..32
}

FullScore makeModel(std::vector<std::vector<ScoreCommand>> patterns,
                    std::vector<uint8_t> entries) {
    FullScore s;
    for (auto &p : patterns) {
        ScorePattern sp;
        sp.commands = std::move(p);
        s.patterns.push_back(std::move(sp));
    }
    for (int i = 0; i < 4; ++i) s.entries[i] = entries[size_t(i)];
    s.canonical_layout = true;
    return s;
}

std::vector<uint8_t> serializeModel(const FullScore &s) {
    std::vector<uint8_t> bytes;
    std::string diag;
    CHECK(serializeFullScore(s, bytes, &diag));
    return bytes;
}

bool parseOk(const std::vector<uint8_t> &bytes, FullScore *out = nullptr) {
    ParseResult r = parseFullScore(bytes.data(), bytes.size());
    if (r.ok && out) *out = r.score;
    return r.ok;
}

PlaybackVerifier mixerVerifier(uint64_t frames) {
    return [frames](const std::string &name, const uint8_t *a, size_t al,
                    const uint8_t *b, size_t bl, std::string &diag,
                    PlaybackCoverage *cov) {
        MixerVerifyResult r = verifyMixerPair(name, a, al, b, bl, frames);
        if (!r.ok) {
            diag = r.detail;
            return false;
        }
        if (cov) {
            cov->frames = r.frames;
            cov->samples = r.samples;
        }
        return true;
    };
}

bool verifierFalse(const std::string &, const uint8_t *, size_t,
                   const uint8_t *, size_t, std::string &diag,
                   PlaybackCoverage *) {
    diag = "forced verifier failure";
    return false;
}

// Macro-defined score fixture and raw byte fixture (plan step 1).
static const uint8_t macro_score[] = {
    kFormat, 2, 11, 0, 22, 0, 4, 0, 1, 1, 1,
    ATM_CMD_M_SET_LOOP_PATTERN(0), ATM_CMD_M_SET_TEMPO(50),
    ATM_CMD_M_CUE(7), ATM_CMD_M_CALL(1), ATM_CMD_M_DELAY_TICKS_1(40),
    ATM_CMD_I_PATTERN_END,
    ATM_CMD_M_SET_VOLUME(33), ATM_CMD_I_NOTE_C4,
    ATM_CMD_M_DELAY_TICKS(2), ATM_CMD_I_PATTERN_END,
};

static const uint8_t raw_fixture[] = {
    3, 1, 9, 0, 4, 0, 0, 0, 0,
    118, 80, 116, 40, 1, 64, 97,
};

// Pattern with an operand byte that looks like PATTERN_END (0x61).
static const uint8_t opcode_operand_fixture[] = {
    3, 1, 9, 0, 4, 0, 0, 0, 0,
    kU8Delay, 0x61, 1, 97,
};

void test_reader_roundtrip_and_baseline() {
    // Raw byte fixture round-trips exactly.
    std::vector<uint8_t> raw(raw_fixture, raw_fixture + sizeof(raw_fixture));
    FullScore parsed;
    CHECK(parseOk(raw, &parsed));
    CHECK(parsed.canonical_layout);
    CHECK(parsed.patterns.size() == 1);
    CHECK(serializeModel(parsed) == raw);

    // Macro-defined fixture round-trips exactly.
    std::vector<uint8_t> macro(macro_score, macro_score + sizeof(macro_score));
    FullScore mp;
    CHECK(parseOk(macro, &mp));
    CHECK(mp.canonical_layout);
    CHECK(serializeModel(mp) == macro);

    // Operand 0x61 is not treated as a command.
    std::vector<uint8_t> operands(opcode_operand_fixture,
                                  opcode_operand_fixture +
                                      sizeof(opcode_operand_fixture));
    FullScore op;
    CHECK(parseOk(operands, &op));
    CHECK_EQ(op.patterns[0].commands.size(), 3);
    CHECK_EQ(op.patterns[0].commands[0].id, kU8Delay);
    CHECK_EQ(op.patterns[0].commands[0].params[0], 0x61);
    CHECK(serializeModel(op) == operands);

    // Pass-through finalizer emits owned exact bytes and a report, even when
    // the data is incompressible.
    FullScore uniqueModel =
        makeModel({{c1(1), c1(2), c1(3), c1(4), end()}}, {0, 0, 0, 0});
    const std::vector<uint8_t> in = serializeModel(uniqueModel);
    const std::string name = "unique-fixture";
    FinalizeResult fr =
        finalizeNative(name, in.data(), in.size(), mixerVerifier(200));
    CHECK(fr.ok);
    CHECK(fr.bytes == in);
    CHECK_EQ(fr.report.original_bytes, in.size());
    CHECK_EQ(fr.report.emitted_bytes, in.size());
    CHECK_STR(fr.report.status, "unchanged");
    CHECK(fr.report.verified);
    CHECK_STR(fr.report.name, name);

    // Aliases (two pattern indices sharing an offset) parse, are marked
    // non-canonical and pass through byte-for-byte.
    std::vector<uint8_t> alias = {
        3, 2, 11, 0, 11, 0, 4, 0, 0, 0, 0,
        c1(1).id, c1(2).id, uint8_t(kEnd)};
    FullScore ap;
    CHECK(parseOk(alias, &ap));
    CHECK(!ap.canonical_layout);
    FinalizeResult ar =
        finalizeNative("alias-fixture", alias.data(), alias.size(), {});
    CHECK(ar.ok);
    CHECK(ar.bytes == alias);
    CHECK_STR(ar.report.status, "unchanged");
}

void test_reader_rejects_malformed() {
    std::vector<uint8_t> good(raw_fixture, raw_fixture + sizeof(raw_fixture));
    CHECK(!parseFullScore(nullptr, 0).ok);

    for (size_t len = 0; len < good.size(); ++len) {
        // Every length below a complete command header/body is rejected.
        // Some shorter lengths may still be valid header-only checks; only
        // verify the known minimum boundary explicitly below.
        if (len < 13) CHECK(!parseFullScore(good.data(), len).ok);
    }

    {
        auto b = good;
        b[0] = 2;
        CHECK(!parseOk(b));
    }
    {
        auto b = good;
        b[1] = 0;
        CHECK(!parseOk(b));
    }
    {
        auto b = good;
        b[4] = 3;  // channel count
        CHECK(!parseOk(b));
    }
    {
        auto b = good;
        b[5] = 1;  // entry out of range
        CHECK(!parseOk(b));
    }
    {
        auto b = good;
        b[2] = 4;
        b[3] = 0;  // offset below data start
        CHECK(!parseOk(b));
    }
    {
        auto b = good;
        b[2] = uint8_t(sizeof(raw_fixture));
        b[3] = 0;  // offset at/after end
        CHECK(!parseOk(b));
    }
    {
        auto b = good;
        b[6] = 2;  // CALL target out of range
        CHECK(!parseOk(b));
    }
    {
        auto b = good;
        b[6] = kLoop;
        CHECK(!parseOk(b));
    }
    {
        auto b = good;
        b[6] = 0x6F;  // unsupported opcode
        CHECK(!parseOk(b));
    }
    {
        auto b = good;
        b[6] = 0xC0;  // unsupported multi-param opcode
        CHECK(!parseOk(b));
    }
    {
        auto b = good;
        b.pop_back();  // truncated final PATTERN_END / operand
        CHECK(!parseOk(b));
    }
    {
        // Missing operand for a 2-byte command immediately before end.
        std::vector<uint8_t> b = {
            3, 1, 9, 0, 4, 0, 0, 0, 0, kCall, 0};
        CHECK(!parseOk(b));
    }
    {
        // Unterminated pattern (runs out of bytes).
        std::vector<uint8_t> b = {3, 1, 9, 0, 4, 0, 0, 0, 0, 1, 2, 3};
        CHECK(!parseOk(b));
    }
    {
        // Overlapping pattern offset points into command bytes.
        std::vector<uint8_t> b = {
            3, 2, 11, 0, 12, 0, 4, 0, 0, 0, 0,
            volume(10).id, 10, uint8_t(kEnd), uint8_t(kEnd)};
        CHECK(!parseOk(b));
    }
    {
        // Score over 65,535 bytes is rejected.
        std::vector<uint8_t> big(65536, 0);
        big[0] = 3;
        big[1] = 1;
        big[2] = 9;
        big[3] = 0;
        big[4] = 4;
        big[9] = kEnd;
        CHECK(!parseOk(big));
    }
    {
        // Maximum score length 65,535 is accepted; one byte more is rejected.
        FullScore big;
        ScorePattern p;
        // 7 + 2*1 header = 9; pattern data must be 65,526 bytes: 65,525
        // one-byte notes plus PATTERN_END.
        p.commands.assign(65525, c1(1));
        p.commands.push_back(end());
        big.patterns.push_back(p);
        std::vector<uint8_t> bytes;
        std::string diag;
        CHECK(serializeFullScore(big, bytes, &diag));
        CHECK_EQ(bytes.size(), 65535u);
        CHECK(parseOk(bytes));
        big.patterns[0].commands.insert(big.patterns[0].commands.begin(),
                                        c1(2));
        std::vector<uint8_t> tooBig;
        CHECK(!serializeFullScore(big, tooBig, &diag));
    }
    {
        // Maximum pattern count 255 works; 256 cannot be encoded.
        std::vector<std::vector<ScoreCommand>> pats;
        for (int i = 0; i < 255; ++i)
            pats.push_back({c2(kU8Delay, uint8_t(i)), end()});
        FullScore s = makeModel(pats, {0, 1, 2, 3});
        std::vector<uint8_t> bytes = serializeModel(s);
        CHECK(parseOk(bytes));
        FullScore parsed;
        CHECK(parseOk(bytes, &parsed));
        CHECK_EQ(parsed.patterns.size(), 255u);
        pats.push_back({end()});
        FullScore tooMany = makeModel(pats, {0, 1, 2, 3});
        std::vector<uint8_t> out;
        std::string tooManyDiag;
        CHECK(!serializeFullScore(tooMany, out, &tooManyDiag));
    }
    {
        // Call depth three and recursive calls are rejected.
        FullScore depth3 = makeModel(
            {{call(1), end()},
             {call(2), end()},
             {call(3), end()},
             {end()}},
            {0, 3, 3, 3});
        auto b = serializeModel(depth3);
        AnalyzeResult ar = analyzeNativeScore(b.data(), b.size());
        CHECK(!ar.ok);
        FullScore cyc = makeModel({{call(1), end()}, {call(0), end()}},
                                  {0, 1, 0, 1});
        auto cb = serializeModel(cyc);
        CHECK(!analyzeNativeScore(cb.data(), cb.size()).ok);
    }
    {
        // Depth two is accepted and reported.
        FullScore depth2 = makeModel(
            {{call(1), end()}, {call(2), end()}, {delay1(1), end()}},
            {0, 2, 2, 2});
        auto b = serializeModel(depth2);
        AnalyzeResult ar = analyzeNativeScore(b.data(), b.size());
        CHECK(ar.ok);
        CHECK_EQ(ar.stats.max_call_depth, 2u);
    }
}

void test_budget_and_limits() {
    // Exactly 64 combined fetches in one tick is valid; 65 is rejected.
    for (int extra : {0, 1}) {
        int notes = 60 + extra;
        std::vector<ScoreCommand> p0;
        for (int i = 0; i < 60 + extra; ++i) p0.push_back(c1(1));
        // Replace note count: 60 notes + delay + 3 stops = 64; 61 + 1 + 3 = 65.
        (void)notes;
        p0.push_back(delay1(1));
        p0.push_back(end());
        FullScore s = makeModel({p0, {end()}}, {0, 1, 1, 1});
        auto b = serializeModel(s);
        AnalyzeResult ar = analyzeNativeScore(b.data(), b.size());
        if (extra == 0) {
            CHECK(ar.ok);
            CHECK_EQ(ar.stats.peak_commands, 64u);
        } else {
            CHECK(!ar.ok);
            CHECK(!ar.baseline_valid);
        }
    }

    // Same-tick loop restart counts both passes in the shared budget.
    for (int extra : {0, 1}) {
        int notes = 58 + extra;
        // entry 0: SET_LOOP(2), STOP (2); other channels stop (3);
        // loop target 2: notes + delay (K+1). Total = K + 6 = 64 or 65.
        std::vector<ScoreCommand> p2;
        for (int i = 0; i < notes; ++i) p2.push_back(c1(uint8_t(1 + (i % 5))));
        p2.push_back(delay1(1));
        p2.push_back(end());
        FullScore s =
            makeModel({{loop(2), end()}, {end()}, p2}, {0, 1, 1, 1});
        auto b = serializeModel(s);
        FinalizeOptions opt;
        opt.max_ticks = 2000;
        AnalyzeResult ar = analyzeNativeScore(b.data(), b.size(), opt);
        if (extra == 0) {
            CHECK(ar.ok);
            CHECK_EQ(ar.stats.peak_commands, 64u);
            CHECK(ar.stats.looped);
        } else {
            CHECK(!ar.ok);
        }
    }

    // A delay-free loop that restarts and stops all channels again on the
    // second pass falls through tracker.inc's loop to invalid/error. The
    // analyzer must fail closed instead of accepting a zero-progress loop.
    {
        FullScore zero = makeModel({{loop(0), end()}}, {0, 0, 0, 0});
        auto zb = serializeModel(zero);
        FinalizeOptions opt;
        opt.max_ticks = 200;
        AnalyzeResult zar = analyzeNativeScore(zb.data(), zb.size(), opt);
        CHECK(!zar.ok);
        CHECK(!zar.baseline_valid);
        FinalizeResult zfr =
            finalizeNative("zero-progress-loop", zb.data(), zb.size(), {},
                           opt);
        CHECK(!zfr.ok);
        CHECK(zfr.bytes.empty());
        CHECK_STR(zfr.report.status, "failed");
    }

    // Repeat counts 1 and 256, long delay, cue, finite stop.
    {
        FullScore rep1 = makeModel(
            {{repeat(1, 1), end()}, {delay1(1), end()}}, {0, 0, 0, 0});
        auto b1 = serializeModel(rep1);
        FinalizeOptions opt;
        opt.max_ticks = 2000;
        AnalyzeResult a1 = analyzeNativeScore(b1.data(), b1.size(), opt);
        CHECK(a1.ok);
        CHECK(a1.stats.finite);

        FullScore rep256 = makeModel(
            {{repeat(1, 256), end()}, {c1(1), delay1(1), end()}},
            {0, 0, 0, 0});
        auto b256 = serializeModel(rep256);
        opt.max_ticks = 2000;
        AnalyzeResult a256 = analyzeNativeScore(b256.data(), b256.size(), opt);
        CHECK(a256.ok);
        CHECK(a256.stats.finite);
        CHECK(a256.stats.simulated_ticks > 250);
    }
    {
        // 65536-tick delay: 0xFFFF encodes 65,536 ticks with no 16-bit wrap.
        std::vector<uint8_t> longDelay = {
            3, 1, 9, 0, 4, 0, 0, 0, 0,
            kU16Delay, 255, 255, uint8_t(kEnd)};
        FinalizeOptions opt;
        opt.max_ticks = 70000;
        opt.max_states = 80000;
        AnalyzeResult ar =
            analyzeNativeScore(longDelay.data(), longDelay.size(), opt);
        CHECK(ar.ok);
        CHECK(ar.stats.finite);
        CHECK_EQ(ar.stats.simulated_ticks, 65537u);
    }
    {
        // Cue and finite stop with exact mixer playback self-check.
        std::vector<uint8_t> cueScore = {
            3, 1, 9, 0, 4, 0, 0, 0, 0,
            kVolume, 40, kCue, 9, 1, 65, 97};
        MixerVerifyResult self = verifyMixerPair(
            "cue-self", cueScore.data(), cueScore.size(), cueScore.data(),
            cueScore.size(), 120);
        CHECK(self.ok);
        CHECK_EQ(self.samples, 120u * 8u);
    }
    {
        // Mutating note, delay and volume independently must produce useful
        // first-difference diagnostics.
        std::vector<uint8_t> base = {
            3, 1, 9, 0, 4, 0, 0, 0, 0,
            kVolume, 40, 1, 2, 65, 3, 97};
        auto checkMutation = [&](const char *label, auto mutate) {
            std::vector<uint8_t> mut = base;
            mutate(mut);
            MixerVerifyResult r = verifyMixerPair(label, base.data(),
                                                  base.size(), mut.data(),
                                                  mut.size(), 1000);
            CHECK(!r.ok);
            CHECK(r.detail.find(label) != std::string::npos);
            CHECK(r.detail.find("frame") != std::string::npos);
        };
        // Header is 9 bytes: 9=VOL id, 10=vol operand, 11=note1,
        // 12=note2 (sounds through delay), 13=delay command id, 14=note3,
        // 15=END. The first note is overwritten by note2 in the same tick.
        checkMutation("note-mutation",
                      [](std::vector<uint8_t> &b) { b[12] = 5; });
        checkMutation("delay-mutation",
                      [](std::vector<uint8_t> &b) { b[13] = 64; });
        checkMutation("volume-mutation",
                      [](std::vector<uint8_t> &b) { b[10] = 65; });
    }
}

void test_dedupe_and_repeat_folding() {
    // Duplicate shared bar patterns are merged automatically.
    FullScore dup = makeModel(
        {{call(1), call(1), end()},
         {c1(1), delay1(1), end()},
         {c1(1), delay1(1), end()}},
        {0, 1, 2, 0});
    auto b = serializeModel(dup);
    // Verify baseline valid first (duplicate patterns are harmless).
    FinalizeResult r = finalizeNative(
        "duplicate-bars", b.data(), b.size(), mixerVerifier(1500));
    CHECK(r.ok);
    CHECK(r.report.verified);
    CHECK(r.bytes.size() < b.size());
    CHECK(r.report.duplicate_patterns_removed >= 1);
    CHECK(r.report.emitted_patterns < r.report.original_patterns);
    CHECK(parseOk(r.bytes));
    // Repeat folding on adjacent identical calls.
    CHECK(r.report.repeat_folds >= 1);
    FullScore out;
    CHECK(parseOk(r.bytes, &out));

    // Adjacent calls beyond 256 plays fold into legal chunks.
    std::vector<ScoreCommand> many;
    for (int i = 0; i < 257; ++i) many.push_back(call(1));
    many.push_back(end());
    FullScore overflow = makeModel(
        {many, {delay1(1), end()}}, {0, 0, 0, 0});
    auto ob = serializeModel(overflow);
    FinalizeResult orr =
        finalizeNative("repeat-overflow", ob.data(), ob.size(),
                       mixerVerifier(20000));
    CHECK(orr.ok);
    CHECK(orr.bytes.size() < ob.size());
    FullScore overOut;
    CHECK(parseOk(orr.bytes, &overOut));
    bool sawRepeat = false;
    for (const auto &cmd : overOut.patterns[0].commands) {
        if (cmd.id == kRepeat) {
            sawRepeat = true;
            CHECK(cmd.params[1] <= 255);
        }
    }
    CHECK(sawRepeat);

    // Non-identical operands are not merged solely by shape.
    FullScore operands = makeModel(
        {{volume(10), c1(1), delay1(1), end()},
         {volume(11), c1(1), delay1(1), end()}},
        {0, 0, 0, 0});
    auto nb = serializeModel(operands);
    FinalizeResult nr = finalizeNative(
        "operand-difference", nb.data(), nb.size(), mixerVerifier(600));
    CHECK(nr.ok);
    CHECK(nr.bytes == nb);
    CHECK_STR(nr.report.status, "unchanged");

    // A failed playback verification returns no bytes for publishing.
    FullScore tiny = makeModel({{call(1), call(1), end()},
                                {delay1(1), end()}},
                               {0, 0, 0, 0});
    auto tb = serializeModel(tiny);
    FinalizeResult failed =
        finalizeNative("verifier-failure", tb.data(), tb.size(),
                       verifierFalse);
    CHECK(!failed.ok);
    CHECK(failed.bytes.empty());
    CHECK(failed.diagnostic.find("forced verifier failure") !=
          std::string::npos);

    // Batch staging: one failure rejects the whole batch and returns no
    // publishable results.
    std::vector<uint8_t> in2 = tb;
    BatchInput good{"good", tb.data(), tb.size(), mixerVerifier(1000)};
    BatchInput bad{"bad", tb.data(), tb.size(), verifierFalse};
    BatchResult brGood = finalizeNativeBatch({good});
    CHECK(brGood.ok);
    CHECK_EQ(brGood.results.size(), 1u);
    BatchResult brBad = finalizeNativeBatch({good, bad});
    CHECK(!brBad.ok);
    CHECK(brBad.results.empty());
    CHECK(brBad.diagnostic.find("forced verifier failure") !=
          std::string::npos);
}

void test_phrase_extraction() {
    // Overlapping repeated phrase selection must stay disjoint and exact.
    {
        ScoreCommand A = c4(0xA6, 1, 2, 3);
        ScoreCommand B = c4(0xA6, 4, 5, 6);
        FullScore s = makeModel(
            {{A, B, A, B, A, B, delay1(4), end()}}, {0, 0, 0, 0});
        auto b = serializeModel(s);
        FinalizeResult r = finalizeNative(
            "overlap", b.data(), b.size(), mixerVerifier(3000));
        CHECK(r.ok);
        CHECK(r.report.verified);
        CHECK(r.bytes.size() < b.size());
        CHECK(r.report.phrases_extracted >= 1);
        FullScore out;
        CHECK(parseOk(r.bytes, &out));
        // Determinism: identical input produces identical bytes and report.
        FinalizeResult r2 = finalizeNative(
            "overlap", b.data(), b.size(), mixerVerifier(3000));
        CHECK(r2.ok);
        CHECK(r2.bytes == r.bytes);
        CHECK_EQ(r2.report.phrases_extracted, r.report.phrases_extracted);
    }

    // Shared envelope phrase across two voices.
    {
        std::vector<ScoreCommand> env = {volume(20), delay1(1), volume(40),
                                         delay1(1), volume(10), delay1(1)};
        std::vector<ScoreCommand> pa = env;
        pa.push_back(c1(5));
        pa.push_back(end());
        std::vector<ScoreCommand> pb = env;
        pb.push_back(c1(9));
        pb.push_back(end());
        FullScore s = makeModel({pa, pb, {end()}}, {0, 1, 2, 2});
        auto b = serializeModel(s);
        FinalizeResult r = finalizeNative(
            "shared-envelope", b.data(), b.size(), mixerVerifier(8000));
        CHECK(r.ok);
        CHECK(r.report.verified);
        CHECK(r.bytes.size() < b.size());
    }

    // Operand-only byte patterns are never split as commands.
    {
        FullScore s = makeModel(
            {{c4(0xA6, 1, 2, 3), c4(0xA6, 1, 2, 4), volume(9),
              c4(0xA6, 1, 2, 3), c4(0xA6, 1, 2, 4), delay1(3), end()}},
            {0, 0, 0, 0});
        auto b = serializeModel(s);
        // The whole command sequence repeats and may be extracted, but the
        // resulting score must stay valid and exact: operand bytes cannot
        // become standalone commands.
        FinalizeResult r = finalizeNative(
            "operand-offsets", b.data(), b.size(), mixerVerifier(3000));
        CHECK(r.ok);
        CHECK(r.report.verified);
        FullScore out;
        CHECK(parseOk(r.bytes, &out));
        for (const auto &p : out.patterns) {
            for (const auto &cmd : p.commands) {
                if (cmd.id == 0xA6) CHECK_EQ(cmd.size, 4);
            }
        }
    }

    // Zero-savings candidate is rejected and the score is unchanged.
    {
        std::vector<ScoreCommand> p;
        for (int i = 0; i < 6; ++i) {
            p.push_back(volume(10));
            p.push_back(c1(1));
            p.push_back(c1(uint8_t(20 + i)));  // unique separator
        }
        p.push_back(end());
        FullScore s = makeModel({p, {end()}}, {0, 1, 1, 1});
        auto b = serializeModel(s);
        FinalizeResult r =
            finalizeNative("zero-savings", b.data(), b.size(), {});
        CHECK(r.ok);
        CHECK(r.bytes == b);
        CHECK_STR(r.report.status, "unchanged");
        CHECK(r.report.rejected_candidates >= 1);
    }

    // Saturated pattern count: 255 patterns means no new pattern can be added.
    {
        std::vector<std::vector<ScoreCommand>> pats;
        std::vector<ScoreCommand> p0;
        for (int i = 0; i < 7; ++i) {
            p0.push_back(volume(10));
            p0.push_back(c1(1));
        }
        p0.push_back(end());
        pats.push_back(p0);
        for (int i = 1; i < 255; ++i)
            pats.push_back({c2(kU8Delay, uint8_t(i - 1)), end()});
        FullScore s = makeModel(pats, {0, 1, 2, 3});
        auto b = serializeModel(s);
        FinalizeResult r =
            finalizeNative("saturated", b.data(), b.size(), {});
        CHECK(r.ok);
        CHECK(r.bytes == b);
        CHECK_EQ(r.report.emitted_patterns, 255u);
        CHECK(r.report.rejected_candidates >= 1);
    }

    // Mixed caller depths: occurrences at call depth 2 cannot be wrapped in a
    // new call; occurrences at depth 1 still improve safely.
    {
        std::vector<ScoreCommand> phrase = {
            volume(10), c1(1), volume(20), c1(2),
            volume(30), c1(3), volume(40), c1(4)};
        std::vector<ScoreCommand> a = phrase;
        for (auto &c : phrase) a.push_back(c);
        // actually build [phrase, phrase, CALL(B), RETURN]
        a.clear();
        std::vector<ScoreCommand> p1 = {volume(10), c1(1), volume(20), c1(2),
                                        volume(30), c1(3), volume(40), c1(4)};
        a.insert(a.end(), p1.begin(), p1.end());
        a.insert(a.end(), p1.begin(), p1.end());
        a.push_back(call(2));
        a.push_back(c1(kEnd));  // return at depth 1
        std::vector<ScoreCommand> bpat = p1;
        bpat.insert(bpat.end(), p1.begin(), p1.end());
        bpat.push_back(c1(kEnd));  // return at depth 2
        FullScore s = makeModel({{call(1), end()}, a, bpat, {end()}},
                                {0, 3, 3, 3});
        auto bytes = serializeModel(s);
        FinalizeResult r = finalizeNative(
            "mixed-depths", bytes.data(), bytes.size(), mixerVerifier(400));
        CHECK(r.ok);
        CHECK(r.report.verified);
        CHECK(r.bytes.size() < bytes.size());
        AnalyzeResult ar =
            analyzeNativeScore(r.bytes.data(), r.bytes.size());
        CHECK(ar.ok);
        CHECK(ar.stats.max_call_depth <= 2u);
    }

    // A profitable rewrite that would exceed the 64-command tick budget is
    // rejected; the score stays unchanged with a rejection recorded.
    {
        std::vector<ScoreCommand> phrase = {
            volume(10), volume(20), volume(30), c1(1), c1(2)};
        std::vector<ScoreCommand> p;
        p.insert(p.end(), phrase.begin(), phrase.end());
        p.insert(p.end(), phrase.begin(), phrase.end());
        int filler = 0;
        int nextNote = 10;
        while (p.size() < 59) {
            // Unique filler commands: distinct notes/volumes.
            if (filler % 2 == 0) {
                p.push_back(c1(uint8_t(nextNote++)));
            } else {
                p.push_back(volume(uint8_t(60 + (filler / 2))));
            }
            ++filler;
        }
        // Trim/pad to exactly 59 commands before final stop.
        p.resize(59);
        p.push_back(end());
        FullScore s = makeModel({p, {end()}}, {0, 1, 1, 1});
        auto bytes = serializeModel(s);
        AnalyzeResult before =
            analyzeNativeScore(bytes.data(), bytes.size());
        CHECK(before.ok);
        CHECK_EQ(before.stats.peak_commands, 63u);
        FinalizeOptions opt;
        opt.max_ticks = 2000;
        FinalizeResult r = finalizeNative(
            "tick-limit", bytes.data(), bytes.size(), {}, opt);
        CHECK(r.ok);
        CHECK(r.bytes == bytes);
        CHECK(r.report.rejected_rewrites >= 1);
    }

    // Existing subpattern reuse: an existing pattern body matching a repeated
    // phrase is called instead of creating a new pattern.
    {
        std::vector<ScoreCommand> seq = {
            volume(10), c1(1), volume(20), c1(2),
            volume(30), c1(3), volume(40), c1(4)};
        std::vector<ScoreCommand> p = seq;
        p.insert(p.end(), seq.begin(), seq.end());
        p.push_back(end());
        std::vector<ScoreCommand> t = seq;
        t.push_back(end());
        FullScore s = makeModel({p, t, {end()}}, {0, 1, 2, 2});
        auto bytes = serializeModel(s);
        FinalizeResult r = finalizeNative(
            "reuse-existing", bytes.data(), bytes.size(),
            mixerVerifier(300));
        CHECK(r.ok);
        CHECK(r.report.verified);
        CHECK(r.report.existing_pattern_reuses >= 1);
        CHECK(r.bytes.size() < bytes.size());
        CHECK_EQ(r.report.emitted_patterns, r.report.original_patterns);
    }

    // Selective inlining: a call-containing phrase inside a callee cannot be
    // wrapped within the two-call limit as calls, but inlining a pure leaf
    // body into a new leaf phrase stays depth-safe and verifies exactly.
    {
        // Q (pattern 2): pure leaf body [VOL 10, note 1] + return/end.
        std::vector<ScoreCommand> q = {volume(10), c1(1), end()};
        // S = [VOL 30, CALL Q, note 5]; P (depth 1) repeats S four times
        // with unique separator notes; inline expansion of S is 6 bytes.
        std::vector<ScoreCommand> p;
        for (int i = 0; i < 4; ++i) {
            p.push_back(volume(30));
            p.push_back(call(2));
            p.push_back(c1(5));
            p.push_back(c1(uint8_t(20 + i)));  // unique separator
        }
        p.push_back(end());  // return from P
        FullScore s = makeModel({{call(1), end()}, p, q, {end()}},
                                {0, 3, 3, 3});
        auto bytes = serializeModel(s);
        FinalizeResult r = finalizeNative(
            "inline-extract", bytes.data(), bytes.size(),
            mixerVerifier(200));
        CHECK(r.ok);
        CHECK(r.report.verified);
        CHECK(r.bytes.size() < bytes.size());
        AnalyzeResult ar =
            analyzeNativeScore(r.bytes.data(), r.bytes.size());
        CHECK(ar.ok);
        CHECK(ar.stats.max_call_depth <= 2u);
    }
}

struct TestCase {
    const char *name;
    void (*fn)();
};

const TestCase kTests[] = {
    {"reader_roundtrip_baseline", test_reader_roundtrip_and_baseline},
    {"reader_rejects_malformed", test_reader_rejects_malformed},
    {"budget_and_limits", test_budget_and_limits},
    {"dedupe_repeat_verification", test_dedupe_and_repeat_folding},
    {"phrase_extraction", test_phrase_extraction},
};

}  // namespace

int main() {
    int passed = 0;
    for (const TestCase &t : kTests) {
        g_test = t.name;
        const int before = g_failures;
        t.fn();
        const bool ok = (g_failures == before);
        std::printf("%-28s %s\n", t.name, ok ? "PASS" : "FAIL");
        if (ok) ++passed;
    }
    std::printf("\n%d/%d tracker tests passed, %d checks, %d failures\n",
                passed, int(sizeof(kTests) / sizeof(kTests[0])), g_checks,
                g_failures);
    return g_failures == 0 ? 0 : 1;
}
