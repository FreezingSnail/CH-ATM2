// WAV peak/RMS checker for the headless emulator's --wav output.
// Native C++, no dependencies:
//   make wavpeak WAV=out.wav [FROM=0] [TO=6] [LP=0] [TONE=0]
//
// The bare pin signal carries the 16 kHz PWM carrier at full scale, so its
// peak does not fall when the mixer centers the duty. LP (a two-pole low pass
// in Hz) keeps the audio-band envelope: 2000 leaves the chord signal and
// drops the carrier, which is what a transducer's inertia does.
//
// TONE (Hz, optional) adds a Goertzel amplitude at that frequency over the
// same window and filtered signal. Filter first (LP=2000): it is how the note
// pitch of a device binary is checked against AtmFx's note table, e.g. note 25
// = 261.6 Hz, note 13 = 130.8 Hz.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s file.wav [fromSec] [toSec] [lowpassHz] [toneHz]\n",
                     argv[0]);
        return 2;
    }
    const double from = argc > 2 ? std::atof(argv[2]) : 0.0;
    const double to = argc > 3 ? std::atof(argv[3]) : 1e9;
    const double lpHz = argc > 4 ? std::atof(argv[4]) : 0.0;
    const double toneHz = argc > 5 ? std::atof(argv[5]) : 0.0;

    std::FILE *f = std::fopen(argv[1], "rb");
    if (!f) {
        std::perror(argv[1]);
        return 1;
    }
    unsigned char h[44];
    if (std::fread(h, 1, sizeof h, f) != sizeof h || std::memcmp(h, "RIFF", 4) != 0) {
        std::fprintf(stderr, "%s: not a WAV\n", argv[1]);
        std::fclose(f);
        return 1;
    }
    uint32_t rate = 0, dataBytes = 0;
    std::memcpy(&rate, h + 24, 4);
    std::memcpy(&dataBytes, h + 40, 4);
    if (rate == 0 || dataBytes == 0) {
        std::fprintf(stderr, "%s: empty or malformed\n", argv[1]);
        std::fclose(f);
        return 1;
    }

    std::vector<int16_t> pcm(dataBytes / 2);
    const size_t got = std::fread(pcm.data(), 2, pcm.size(), f);
    std::fclose(f);

    const size_t first = (size_t)(from * rate);
    const size_t last = to * rate < (double)got ? (size_t)(to * rate) : got;
    const double a = lpHz > 0.0 ? 1.0 - std::exp(-2.0 * 3.141592653589793 * lpHz / rate) : 1.0;
    double lp1 = 0.0, lp2 = 0.0;
    double peak = 0.0, sum = 0.0;
    /* Goertzel state for the optional tone probe (same filtered signal). */
    const double w = 2.0 * 3.141592653589793 * toneHz / (double)rate;
    const double coeff = 2.0 * std::cos(w);
    double s1 = 0.0, s2 = 0.0;
    size_t n = 0, peakAt = 0, firstNonZero = got;
    for (size_t i = 0; i < last; ++i) {
        double v = pcm[i] / 32768.0;
        if (lpHz > 0.0) {
            lp1 += a * (v - lp1);
            lp2 += a * (lp1 - lp2);
            v = lp2;
        }
        if (i < first)
            continue;
        const double av = std::fabs(v);
        if (av > peak) {
            peak = av;
            peakAt = i;
        }
        if (v != 0.0 && firstNonZero == got)
            firstNonZero = i;
        sum += v * v;
        if (toneHz > 0.0) {
            const double s0 = v + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        ++n;
    }
    if (n == 0) {
        std::fprintf(stderr, "%s: no samples in [%g, %g) s\n", argv[1], from, to);
        return 1;
    }
    std::printf("%s  %.3f-%.3f s  lp %g Hz  peak %.3f @ %.3f s  rms %.3f", argv[1], from,
                (double)last / rate, lpHz, peak, (double)peakAt / rate, std::sqrt(sum / (double)n));
    if (firstNonZero != got)
        std::printf("  first nonzero %.6f s", (double)firstNonZero / rate);
    if (toneHz > 0.0) {
        const double mag2 = s1 * s1 + s2 * s2 - coeff * s1 * s2;
        std::printf("  tone %g Hz %.3f", toneHz,
                    n > 0 ? 2.0 * std::sqrt(mag2 > 0.0 ? mag2 : 0.0) / (double)n : 0.0);
    }
    std::printf("  samples %zu\n", n);
    return 0;
}
