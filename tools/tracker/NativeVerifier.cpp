#include "NativeVerifier.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "AtmFx.h"
#include "atm_synth.h"
#include "mixer.h"
#include "stub_osc.h"

extern "C" struct atm_channel_state channels[OSC_CH_COUNT];

namespace atmfx::tracker {
namespace {

struct FrameTrace {
    int16_t samples[OSC_ISR_PRESCALER_DIV];
    uint8_t volumes[4];
    uint8_t cue = 0;
    uint8_t active = 0;
    uint8_t error = 0;
    uint8_t tick_rate = 0;
};

struct RunResult {
    bool started = false;
    std::vector<FrameTrace> frames;
};

void resetPlayerState() {
    std::memset(&atmlib_state, 0, sizeof(atmlib_state));
    std::memset(channels, 0, sizeof(struct atm_channel_state) * OSC_CH_COUNT);
    atm_synth_setup();  // osc_setup() -> osc_reset(): fresh osc/LFSR/callbacks
}

RunResult renderScore(const uint8_t *score, size_t len, uint64_t frames) {
    RunResult run;
    resetPlayerState();
    run.started = atmfx_play_tracker(score, uint32_t(len)) != 0;
    run.frames.resize(size_t(frames));
    auto *params = osc_stub_params();
    auto *acc = osc_stub_phase_acc();
    for (uint64_t f = 0; f < frames; ++f) {
        FrameTrace &trace = run.frames[size_t(f)];
        for (int i = 0; i < OSC_ISR_PRESCALER_DIV; ++i) {
            osc_stub_step_samples(1);
            int sample = int(atmfx_mix_sample(params, acc)) - 512;
            trace.samples[i] = int16_t(sample);
        }
        for (int ch = 0; ch < 4; ++ch) trace.volumes[ch] = params[ch].vol;
        trace.cue = atm_synth_get_cue();
        trace.active = atmfx_is_active();
        trace.error = atmlib_state.error;
        trace.tick_rate = atmlib_state.tick_rate;
    }
    return run;
}

std::string mismatch(const std::string &name, uint64_t frame, int sample,
                     const std::string &field, long long a, long long b) {
    std::string out = name + ": ";
    if (sample >= 0) {
        out += "sample mismatch at frame " + std::to_string(frame) +
               " sample " + std::to_string(sample) + " (" + field + "): " +
               std::to_string(a) + " != " + std::to_string(b);
    } else {
        out += field + " mismatch at frame " + std::to_string(frame) + ": " +
               std::to_string(a) + " != " + std::to_string(b);
    }
    return out;
}

}  // namespace

MixerVerifyResult verifyMixerPair(const std::string &name, const uint8_t *original,
                                  size_t original_len, const uint8_t *candidate,
                                  size_t candidate_len, uint64_t frames) {
    MixerVerifyResult result;
    result.frames = frames;
    result.samples = frames * OSC_ISR_PRESCALER_DIV;
    RunResult a = renderScore(original, original_len, frames);
    RunResult b = renderScore(candidate, candidate_len, frames);
    if (a.started != b.started) {
        result.detail = name + ": playback start differs";
        return result;
    }
    if (!a.started) {
        result.detail = name + ": playback did not start";
        return result;
    }
    for (uint64_t f = 0; f < frames; ++f) {
        const FrameTrace &x = a.frames[size_t(f)];
        const FrameTrace &y = b.frames[size_t(f)];
        for (int ch = 0; ch < 4; ++ch) {
            if (x.volumes[ch] != y.volumes[ch]) {
                result.detail = mismatch(name, f, -1,
                                         "channel " + std::to_string(ch) +
                                             " volume",
                                         x.volumes[ch], y.volumes[ch]);
                return result;
            }
        }
        if (x.cue != y.cue) {
            result.detail = mismatch(name, f, -1, "cue", x.cue, y.cue);
            return result;
        }
        if (x.active != y.active) {
            result.detail = mismatch(name, f, -1, "active", x.active, y.active);
            return result;
        }
        if (x.error != y.error) {
            result.detail = mismatch(name, f, -1, "error", x.error, y.error);
            return result;
        }
        if (x.tick_rate != y.tick_rate) {
            result.detail = mismatch(name, f, -1, "tick_rate", x.tick_rate,
                                     y.tick_rate);
            return result;
        }
        for (int i = 0; i < OSC_ISR_PRESCALER_DIV; ++i) {
            if (x.samples[i] != y.samples[i]) {
                result.detail = mismatch(name, f, i, "pcm",
                                         x.samples[i], y.samples[i]);
                return result;
            }
        }
    }
    result.ok = true;
    return result;
}

}  // namespace atmfx::tracker
