/*
 * NativeVerifier.h - paired host playback comparison with the actual CHAtm
 * mixer + stub oscillator. Works against either shared CHAtm or Coreward's
 * vendored player objects (same ABI, separate builds).
 */
#ifndef CHATM_TRACKER_NATIVE_VERIFIER_H
#define CHATM_TRACKER_NATIVE_VERIFIER_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace chatm::tracker {

struct MixerVerifyResult {
    bool ok = false;
    std::string detail;
    uint64_t frames = 0;   // 2 kHz trace frames compared
    uint64_t samples = 0;  // 16 kHz integer samples compared
};

/* Render original and candidate from identical fresh player/oscillator state
 * for `frames` 2 kHz frames and compare every integer mixer sample, all four
 * channel volumes, cue reads, tick rate and active/error transitions.
 * `name` is included in the first-difference detail. */
MixerVerifyResult verifyMixerPair(const std::string &name, const uint8_t *original,
                                  size_t original_len, const uint8_t *candidate,
                                  size_t candidate_len, uint64_t frames);

}  // namespace chatm::tracker

#endif  // CHATM_TRACKER_NATIVE_VERIFIER_H
