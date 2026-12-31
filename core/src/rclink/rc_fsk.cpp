// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Burst finder and FSK slicer of the hopping links; see rc_fsk.h.
#include "dect2/rclink/rc_fsk.h"
#include "dect2/dsp/fir_dot.h"
#include "dect2/dsp/simd.h"
#include "dect2/dsp/fast_phase.h"
#if defined(DECT2_X86_DISPATCH)
#include <immintrin.h>
#endif
#include <algorithm>
#include <cmath>
#include <complex>

namespace dect2 {
namespace rclink {

DECT2_SIMD_BODY void mixBurstBody(const cf32* x, cf32* out, int64_t n, double stepRe, double stepIm) {
    constexpr int block = 64;
    double c[block], s[block]; c[0] = 1; s[0] = 0;
    for (int j = 1; j < block; j++) { c[j] = c[j - 1] * stepRe - s[j - 1] * stepIm; s[j] = c[j - 1] * stepIm + s[j - 1] * stepRe; }
    const double bigRe = c[block - 1] * stepRe - s[block - 1] * stepIm;
    const double bigIm = c[block - 1] * stepIm + s[block - 1] * stepRe;
    double re = 1, im = 0;
    for (int64_t i = 0; i < n; i += block) {
        const int count = (int)std::min<int64_t>(block, n - i);
        for (int j = 0; j < count; j++) {
            const float a = (float)(re * c[j] - im * s[j]), b = (float)(re * s[j] + im * c[j]);
            out[i + j] = cf32(x[i + j].real() * a - x[i + j].imag() * b, x[i + j].real() * b + x[i + j].imag() * a);
        }
        const double next = re * bigRe - im * bigIm;
        im = re * bigIm + im * bigRe; re = next;
    }
}
DECT2_AVX2_DISPATCH(void, mixBurst, (const cf32* x, cf32* out, int64_t n, double re, double im), (x,out,n,re,im))

void BurstFinder::configure(double rate, double thresholdDb, double maxSec) {
    fs_ = rate;
    thr_ = std::pow(10.0, thresholdDb / 10.0);
    maxSec_ = maxSec;
    int n = 64;
    while (n < 2048 && rate / n > 40e3) n <<= 1;
    N_ = n;
    hop_ = n / 2;
    win_.resize(n);
    for (int i = 0; i < n; i++) win_[i] = (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * (i + 0.5) / n));
    fft_.resize(n);
    fftPlan_ = std::make_unique<Fft>(n);
    shifted_.resize(3 * (size_t)n);
    for (int i = 0; i < n; i++) {
        const int a = (i + n / 2) % n;
        shifted_[3 * (size_t)i] = (a + n - 1) % n; shifted_[3 * (size_t)i + 1] = a; shifted_[3 * (size_t)i + 2] = (a + 1) % n;
    }
    power_.assign(n, 0.f);
    smooth_.assign(n, 0.f);
    floor_.assign(n, 0.f);
    reset();
}

void BurstFinder::reset() {
    frames_ = 0;
    base_ = 0;
    next_ = 0;
    hist_.clear();
    open_.clear();
    floorSet_ = false;
}

void BurstFinder::close(const Open& o, const std::function<void(const Burst&)>& cb) {
    if (o.frames < 2) return;                                     // one lit frame is noise or a splatter
    Burst b;
    const int64_t pre = (int64_t)N_, post = (int64_t)N_;
    b.start = std::max<int64_t>(base_, o.startFrame * hop_ - pre);
    b.end = std::min<int64_t>(end(), (o.lastFrame + 1) * (int64_t)hop_ + N_ + post);
    const double binHz = fs_ / N_;
    b.freqHz = (o.e > 0 ? o.ef / o.e : (o.lo + o.hi) * 0.5) * binHz;
    b.bwHz = o.width / o.frames * binHz;                           // the mean over its frames: the switch-on splatter must not count
    b.snrDb = (float)(10.0 * std::log10(std::max(1e-3, o.peak)));
    if (b.end > b.start) cb(b);
}

void BurstFinder::frame(const cf32* w, const std::function<void(const Burst&)>& cb) {
    for (int i = 0; i < N_; i++) fft_[i] = w[i] * win_[i];
    fftPlan_->forward(fft_.data());
    for (int i = 0; i < N_; i++) power_[i] = std::norm(fft_[i]);
    // bin k of the shifted spectrum: k - N/2
    for (int i = 0; i < N_; i++) {
        const int* q = &shifted_[3 * (size_t)i];
        smooth_[i] = (power_[q[0]] + 2.f * power_[q[1]] + power_[q[2]]) * 0.25f;
    }
    if (!floorSet_) {
        floor_ = smooth_;
        if (frames_ == 0) {
            // the first frame may hold a signal: start from the median of the spectrum for every bin
            std::vector<float> s = smooth_;
            std::nth_element(s.begin(), s.begin() + N_ / 2, s.end());
            std::fill(floor_.begin(), floor_.end(), s[N_ / 2]);
        }
        floorSet_ = true;
    }
    std::vector<std::array<int, 2>>& segs = segs_;
    segs.clear();
    for (int i = 0; i < N_;) {
        if (smooth_[i] > (float)thr_ * floor_[i]) {
            int j = i;
            while (j + 1 < N_ && (smooth_[j + 1] > (float)thr_ * floor_[j + 1] || (j + 2 < N_ && smooth_[j + 2] > (float)thr_ * floor_[j + 2]))) j++;
            segs.push_back({i, j});
            i = j + 2;
        } else i++;
    }
    for (int i = 0; i < N_; i++) {                                 // the noise floor follows slowly, and only where nothing is lit up
        if (smooth_[i] <= (float)thr_ * floor_[i]) floor_[i] += 0.02f * (smooth_[i] - floor_[i]);
        else floor_[i] *= 1.002f;                                  // a constant carrier eventually becomes the floor
    }
    for (const auto& s : segs) {
        const int lo = s[0], hi = s[1];
        double e = 0, ef = 0, pk = 0;
        for (int k = lo; k <= hi; k++) {
            e += smooth_[k];
            ef += smooth_[k] * (k - N_ / 2);
            pk = std::max(pk, (double)(smooth_[k] / floor_[k]));
        }
        Open* o = nullptr;
        for (Open& c : open_) if (lo <= c.hi + 1 && hi >= c.lo - 1) { o = &c; break; }
        if (o) {
            o->lo = lo; o->hi = hi;
            o->lastFrame = (int)frames_; o->e += e; o->ef += ef; o->peak = std::max(o->peak, pk);
            o->frames++; o->width += hi - lo + 1;
        } else open_.push_back({lo, hi, (int)frames_, frames_, e, ef, pk, 1, (double)(hi - lo + 1)});
    }
    const int maxFrames = (int)(maxSec_ * fs_ / hop_);
    for (size_t i = 0; i < open_.size();) {
        Open& o = open_[i];
        if ((int)frames_ - o.lastFrame > 2 || (int)frames_ - (int)o.startFrame > maxFrames) {
            close(o, cb);
            open_.erase(open_.begin() + (std::ptrdiff_t)i);
        } else i++;
    }
    frames_++;
}

void BurstFinder::feed(const cf32* x, size_t n, const std::function<void(const Burst&)>& cb) {
    if (fs_ <= 0) return;
    hist_.insert(hist_.end(), x, x + n);
    while (next_ + N_ <= end()) {
        frame(at(next_), cb);
        next_ += hop_;
    }
    int64_t keep = next_ - N_ * 3;
    for (const Open& o : open_) keep = std::min<int64_t>(keep, o.startFrame * hop_ - 2 * N_);
    keep = std::max(keep, base_);
    const size_t drop = (size_t)(keep - base_);
    if (drop > (1u << 18)) {
        hist_.erase(hist_.begin(), hist_.begin() + (std::ptrdiff_t)drop);
        base_ += (int64_t)drop;
    }
}

void BurstFinder::flush(const std::function<void(const Burst&)>& cb) {
    for (const Open& o : open_) close(o, cb);
    open_.clear();
}

DECT2_SIMD_BODY std::vector<float> discriminateBody(const BurstFinder& f, const Burst& b, double cutoffHz, double outRate, double* actualRate) {
    const double fs = f.rate();
    const int64_t n = b.end - b.start;
    std::vector<float> out;
    if (n <= 0) return out;
    int D = std::max(1, (int)std::floor(fs / outRate));
    const int taps = std::max(15, (int)(4 * fs / cutoffHz)) | 1;
    struct Filter { double fs, cutoff; std::vector<float> doubled; };
    static thread_local std::vector<Filter> filters;
    const Filter* cached = nullptr;
    for (const auto& f : filters) if (f.fs == fs && f.cutoff == cutoffHz) { cached = &f; break; }
    if (!cached) {
        std::vector<float> h(taps);
        const int M = taps / 2;
        double sum = 0;
        for (int i = -M; i <= M; i++) {
            const double x = 2.0 * cutoffHz / fs * i;
            const double v = (i == 0 ? 1.0 : std::sin(M_PI * x) / (M_PI * x)) * (0.54 + 0.46 * std::cos(M_PI * i / (double)M));
            h[i + M] = (float)v; sum += v;
        }
        for (float& v : h) v = (float)(v / sum);
        if (filters.size() == 32) filters.erase(filters.begin());
        filters.push_back({fs, cutoffHz, firDoubleTaps(h.data(), taps)});
        cached = &filters.back();
    }
    const cf32* x = f.at(b.start);
    std::vector<cf32> mixed((size_t)n);
    const double inc = -2.0 * M_PI * b.freqHz / fs;
    const double stepRe = std::cos(inc), stepIm = std::sin(inc);
    mixBurst(x, mixed.data(), n, stepRe, stepIm);
    const auto& h2 = cached->doubled;
    std::vector<cf32> dec;
    dec.reserve((size_t)(n / D + 2));
    for (int64_t i = 0; i + taps <= n; i += D) {
        dec.push_back(firDot(h2.data(), mixed.data() + i, taps));
    }
    if (actualRate) *actualRate = fs / D;
    out.resize(dec.size() > 0 ? dec.size() - 1 : 0);
    for (size_t i = 1; i < dec.size(); i++) {
        const cf32 v = dec[i] * std::conj(dec[i - 1]);
        out[i - 1] = preciseAtan2(v.imag(), v.real());
    }
    return out;
}

DECT2_AVX2_DISPATCH(std::vector<float>, discriminate, (const BurstFinder& f, const Burst& b, double cutoffHz, double outRate, double* actualRate), (f,b,cutoffHz,outRate,actualRate))

#if defined(DECT2_X86_DISPATCH)
// The same necessary pair-order test, for four adjacent trial positions.
DECT2_AVX2_TARGET static std::vector<uint8_t> syncCandidates(const std::vector<double>& run, const std::vector<size_t>& ones,
        const std::vector<size_t>& zeros, size_t pairs, int w, int64_t last, int maxErrors, bool invertedOk) {
    std::vector<uint8_t> eligible((size_t)last + 1, 1);
    const __m256d one = _mm256_set1_pd(1), limit = _mm256_set1_pd(maxErrors);
    for (int64_t p = 0; p + 3 <= last; p += 4) {
        __m256d bad = _mm256_setzero_pd(), inverse = bad, rejected = bad;
        for (size_t j = 0; j < pairs; j++) {
            const double* a = run.data() + p + ones[j];
            const double* b = run.data() + p + zeros[j];
            const __m256d va = _mm256_sub_pd(_mm256_loadu_pd(a + w), _mm256_loadu_pd(a));
            const __m256d vb = _mm256_sub_pd(_mm256_loadu_pd(b + w), _mm256_loadu_pd(b));
            bad = _mm256_add_pd(bad, _mm256_and_pd(_mm256_cmp_pd(va, vb, _CMP_LE_OQ), one));
            rejected = _mm256_cmp_pd(bad, limit, _CMP_GT_OQ);
            if (invertedOk) {
                inverse = _mm256_add_pd(inverse, _mm256_and_pd(_mm256_cmp_pd(va, vb, _CMP_GE_OQ), one));
                rejected = _mm256_and_pd(rejected, _mm256_cmp_pd(inverse, limit, _CMP_GT_OQ));
            }
            if (_mm256_movemask_pd(rejected) == 15) break;
        }
        const int mask = _mm256_movemask_pd(rejected);
        for (int j = 0; j < 4; j++) eligible[(size_t)p + j] = (uint8_t)((mask & (1 << j)) == 0);
    }
    return eligible;
}
#endif

SyncHit findSync(const std::vector<float>& d, double sps, const std::vector<uint8_t>& pat, int maxErrors, bool invertedOk) {
    SyncHit best;
    const size_t L = pat.size();
    if (L == 0 || d.size() < (size_t)(L * sps) + 2) return best;
    // running sum for a boxcar of one symbol
    std::vector<double> run(d.size() + 1, 0.0);
    for (size_t i = 0; i < d.size(); i++) run[i + 1] = run[i] + d[i];
    const int w = std::max(1, (int)std::lround(sps));
    const int stepPts = std::max(1, (int)(sps / 8));
    const int64_t last = (int64_t)d.size() - (int64_t)((L + 2) * sps) - w;
    // where each symbol of the pattern starts after the trial position (a whole number of samples): the same for every position, and the last
    // position leaves room for all of them
    std::vector<size_t> at(L);
    for (size_t i = 0; i < L; i++) at[i] = (size_t)std::lround((double)i * sps);
    // Every disjoint one/zero pair in the wrong order requires at least
    // one bit error. Reject impossible positions before the full correlation;
    // this preserves the existing score, offset and accepted error count.
    std::vector<size_t> ones, zeros;
    for (size_t j = 0; j < L; j++) (pat[j] ? ones : zeros).push_back(at[j]);
    if (ones.empty() || zeros.empty()) return best;
    const size_t pairs = std::min(ones.size(), zeros.size());
    std::vector<uint8_t> eligible;
#if defined(DECT2_X86_DISPATCH)
    if (last >= 4 && stepPts == 1 && maxErrors < (int)pairs && cpuHasAvx2())
        eligible = syncCandidates(run, ones, zeros, pairs, w, last, maxErrors, invertedOk);
#endif
    double bestScore = -1;
    std::vector<double> vals(L);
    for (int64_t p = 0; p <= last; p += stepPts) {
        int bad = 0, badInv = 0;
        if (!eligible.empty()) { if (!eligible[(size_t)p]) continue; }
        else if (maxErrors < (int)pairs) {
            for (size_t j = 0; j < pairs; j++) {
                const double* a = &run[(size_t)p + ones[j]];
                const double* b = &run[(size_t)p + zeros[j]];
                const double va = a[w] - a[0], vb = b[w] - b[0];
                bad += va <= vb;
                badInv += va >= vb;
                if (bad > maxErrors && (!invertedOk || badInv > maxErrors)) break;
            }
            if (bad > maxErrors && (!invertedOk || badInv > maxErrors)) continue;
        }

        double one = 0, zero = 0; int n1 = 0, n0 = 0;
        for (size_t i = 0; i < L; i++) {
            const double* r = &run[(size_t)p + at[i]];
            vals[i] = (r[w] - r[0]) / w;                           // mean over one symbol
            if (pat[i]) { one += vals[i]; n1++; } else { zero += vals[i]; n0++; }
        }
        if (!n1 || !n0) continue;
        const double m1 = one / n1, m0 = zero / n0, mid = 0.5 * (m1 + m0);
        const double sep = m1 - m0;
        if (std::fabs(sep) < 1e-6) continue;
        const bool inv = sep < 0;
        if (inv && !invertedOk) continue;
        int err = 0;
        for (size_t i = 0; i < L; i++) if (((vals[i] - mid) > 0) != ((pat[i] != 0) != inv)) err++;
        const double score = std::fabs(sep) * (double)(L - err);
        if (err <= maxErrors && score > bestScore) {
            bestScore = score;
            best.found = true;
            best.errors = err;
            best.position = (double)p + L * sps;
            best.offset = mid;
        }
    }
    return best;
}

std::vector<uint8_t> sliceBytes(const std::vector<float>& d, double sps, const SyncHit& hit, size_t nBytes, bool msbFirst) {
    std::vector<uint8_t> out;
    const int w = std::max(1, (int)std::lround(sps));
    double pos = hit.position;
    for (size_t b = 0; b < nBytes; b++) {
        uint8_t v = 0;
        bool complete = true;
        for (int i = 0; i < 8; i++) {
            int64_t a = (int64_t)std::lround(pos);
            if (a < 0 || (size_t)(a + w) > d.size()) { complete = false; break; }
            double s = 0;
            for (int k = 0; k < w; k++) s += d[(size_t)(a + k)];
            const int bit = (s / w - hit.offset) > 0;
            if (msbFirst) v = (uint8_t)((v << 1) | bit);
            else v = (uint8_t)(v | (bit << i));
            pos += sps;
        }
        if (!complete) break;
        out.push_back(v);
    }
    return out;
}

std::vector<uint8_t> bitsOfBytes(const std::vector<uint8_t>& bytes, bool msbFirst) {
    std::vector<uint8_t> out;
    for (uint8_t v : bytes)
        for (int i = 0; i < 8; i++) out.push_back(msbFirst ? (uint8_t)((v >> (7 - i)) & 1) : (uint8_t)((v >> i) & 1));
    return out;
}

} // namespace rclink
} // namespace dect2
