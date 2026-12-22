/*
 * NativeOptimizer.h - host-only CHGame native ATMlib2 full-score optimizer.
 *
 * C++17, no Arduino/device headers, no heap retained from callers. Reads and
 * writes standard four-channel ATM_SCORE_FMT_FULL (0x03) scores only. The
 * playback verifier is supplied by the caller so CHAtm tests can use the
 * shared host player and Coreward can use its vendored player copy.
 */
#ifndef CHATM_TRACKER_NATIVE_OPTIMIZER_H
#define CHATM_TRACKER_NATIVE_OPTIMIZER_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace chatm::tracker {

struct ScoreCommand {
    uint8_t id = 0;
    uint8_t params[3] = {0, 0, 0};
    uint8_t size = 1;

    bool operator==(const ScoreCommand &other) const;
    bool operator!=(const ScoreCommand &other) const { return !(*this == other); }
};

struct ScorePattern {
    uint32_t offset = 0;  // source byte offset (0 after generation)
    std::vector<ScoreCommand> commands;
};

struct FullScore {
    std::vector<ScorePattern> patterns;
    uint8_t entries[4] = {0, 0, 0, 0};
    bool canonical_layout = true;
};

struct ParseResult {
    bool ok = false;
    FullScore score;
    std::string diagnostic;
};

/* Bounds-checked reader for ATMlib2 full scores. Validates header, offsets,
 * channel count, entries, command widths, supported opcodes, targets and
 * pattern termination. Operands are never scanned as commands. */
ParseResult parseFullScore(const uint8_t *data, size_t len);

/* Typed serializer. Returns false (and a diagnostic) if the model is invalid
 * or would exceed the 65,535-byte score limit. */
bool serializeFullScore(const FullScore &score, std::vector<uint8_t> &out,
                        std::string *diagnostic = nullptr);

struct AnalysisStats {
    uint32_t original_bytes = 0;
    uint32_t pattern_count = 0;
    uint32_t max_call_depth = 0;
    uint32_t peak_commands = 0;
    uint32_t peak_command_tick = 0;  // 0-based music tick of the first peak
    uint64_t simulated_ticks = 0;
    bool looped = false;
    bool finite = false;
};

struct AnalyzeResult {
    bool ok = false;
    bool baseline_valid = false;
    bool truncated = false;
    std::string diagnostic;
    AnalysisStats stats;
};

struct FinalizeOptions {
    uint32_t max_ticks = 200000;       // structural simulation work bound
    uint64_t max_states = 200000;      // recurrence state table bound
    uint32_t max_candidates = 2000000; // total deterministic sequence probes
};

struct PlaybackCoverage {
    uint64_t frames = 0;
    uint64_t samples = 0;
};

/* Playback verifier: compare original and candidate from fresh player state.
 * Return true on exact equivalence. On failure set diagnostic with song name,
 * frame/sample or tick, channel and values. Caller pointers are only valid for
 * the duration of the call. Fill coverage when known. */
using PlaybackVerifier =
    std::function<bool(const std::string &name, const uint8_t *original,
                       size_t original_len, const uint8_t *candidate,
                       size_t candidate_len, std::string &diagnostic,
                       PlaybackCoverage *coverage)>;

struct FinalizeReport {
    std::string name;
    size_t original_bytes = 0;
    size_t emitted_bytes = 0;
    uint32_t original_patterns = 0;
    uint32_t emitted_patterns = 0;
    uint32_t max_call_depth = 0;
    uint32_t peak_commands = 0;
    uint32_t peak_command_tick = 0;
    uint32_t rejected_rewrites = 0;
    uint32_t rejected_candidates = 0;
    uint32_t duplicate_patterns_removed = 0;
    uint32_t repeat_folds = 0;
    uint32_t phrases_extracted = 0;
    uint32_t existing_pattern_reuses = 0;
    bool truncated = false;
    bool verified = false;
    uint64_t verified_frames = 0;
    uint64_t verified_samples = 0;
    std::string status;  // optimized | unchanged | failed
    std::string reason;
};

struct FinalizeResult {
    bool ok = false;
    std::vector<uint8_t> bytes;
    FinalizeReport report;
    std::string diagnostic;
};

/* Analyze one score with bounded static/dynamic checks. */
AnalyzeResult analyzeNativeScore(const uint8_t *data, size_t len,
                                 const FinalizeOptions &options = {});

/* Finalize one score. Returns owned bytes and a report, or a diagnostic on
 * malformed input, invalid baseline playback, verifier failure or a final
 * mismatch. Never retains caller pointers. */
FinalizeResult finalizeNative(const std::string &name, const uint8_t *data,
                              size_t len, const PlaybackVerifier &verifier,
                              const FinalizeOptions &options = {});

struct BatchInput {
    std::string name;
    const uint8_t *data = nullptr;
    size_t len = 0;
    PlaybackVerifier verifier;
};

struct BatchResult {
    bool ok = false;
    std::vector<FinalizeResult> results;
    std::string diagnostic;
};

/* Finalize every input in memory first. A failed input fails the batch and no
 * results are returned for publishing. */
BatchResult finalizeNativeBatch(const std::vector<BatchInput> &inputs,
                                const FinalizeOptions &options = {});

}  // namespace chatm::tracker

#endif  // CHATM_TRACKER_NATIVE_OPTIMIZER_H
