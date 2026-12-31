// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/fastscan/fwsweep.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace dect2 {
namespace fastscan {

size_t parseSweepBuffer(const uint8_t* buf, size_t len, double offsetHz, const std::function<void(double, const cf32*, size_t)>& cb) {
    constexpr size_t kHeader = 16, kN = (kSweepBlockBytes - kHeader) / 2;
    cf32 tmp[kN];
    size_t good = 0;
    for (size_t off = 0; off + kSweepBlockBytes <= len; off += kSweepBlockBytes) {
        const uint8_t* b = buf + off;
        if (b[0] != 0x7F || b[1] != 0x7F) continue;
        uint64_t f = 0;
        for (int i = 0; i < 8; i++) f |= (uint64_t)b[2 + i] << (8 * i);
        const int8_t* p = reinterpret_cast<const int8_t*>(b + kHeader);
        for (size_t k = 0; k < kN; k++) tmp[k] = cf32(p[2 * k] * (1.0f / 128), p[2 * k + 1] * (1.0f / 128));
        cb((double)f + offsetHz, tmp, kN);
        good++;
    }
    return good;
}

bool firmwareSweepApplies(const FastPlanConfig& wanted, const RadioProfile& r) {
    if (!r.nativeSweep) return false;
    double lo = 1e18, hi = 0;
    for (const FreqRange& b : wanted.bands) if (b.hiHz > b.loHz) { lo = std::min(lo, b.loHz); hi = std::max(hi, b.hiHz); }
    return hi > lo && hi - lo > r.rateHz * r.usableFrac;
}

FwSweepPlan planFirmwareSweep(const FastPlanConfig& wanted, const RadioProfile&, bool interleaved) {
    FwSweepPlan p;
    p.plan = wanted;
    double lo = 1e18, hi = 0;
    for (const FreqRange& b : wanted.bands) if (b.hiHz > b.loHz) { lo = std::min(lo, b.loHz); hi = std::max(hi, b.hiHz); }
    if (hi <= lo) return p;
    // linear: the whole 20 MHz capture per step (1 GHz = 50 steps); the firmware always runs at kFirmwareRateHz, whatever the scan profile says
    const double hop = interleaved ? 20e6 : kFirmwareRateHz;
    p.stepHz = hop; p.offsetHz = interleaved ? 7.5e6 : hop / 2;
    p.interleaved = interleaved;
    const double lo0 = std::max(1.0, std::floor(lo / 1e6));
    const double n = std::max(1.0, std::ceil((hi - lo0 * 1e6) / hop));
    p.loMhz = (uint16_t)lo0;
    p.hiMhz = (uint16_t)std::min(7250.0, lo0 + n * hop / 1e6);
    p.plan.bands = {{lo0 * 1e6, lo0 * 1e6 + n * hop - kFirmwareRateHz / 512.0}};   // one grid starting on the whole MHz; the firmware steps are the hops
    return p;
}

bool HackrfFwSweep::open(const FwSweepPlan& p, double lnaDb, double vgaDb, bool amp, const std::string& serial, std::string& err) {
    (void)p; (void)lnaDb; (void)vgaDb; (void)amp; (void)serial;
    err = "Firmware sweep is not available in this HAROGIC build.";
    return false;
}

void HackrfFwSweep::close() {
    open_ = false;
    cv_.notify_all();
}

int HackrfFwSweep::cb(void* t) {
    (void)t;
    return 0;
}

void HackrfFwSweep::push(double c, const cf32* s, size_t n) {
    std::lock_guard<std::mutex> l(m_);
    if (q_.size() >= 4096) { q_.pop_front(); dropped_++; }     // the consumer fell behind: the oldest look goes
    q_.push_back({c, std::vector<cf32>(s, s + n)});
    cv_.notify_one();
}

bool HackrfFwSweep::next(double& centerHz, std::vector<cf32>& out, const std::atomic<bool>* cancel, std::string& err) {
    std::unique_lock<std::mutex> l(m_);
    int idle = 0;
    while (q_.empty()) {
        if (!open_) { err = "the radio stopped"; return false; }
        if (cancel && cancel->load()) return false;
        if (!cv_.wait_for(l, std::chrono::milliseconds(200), [&] { return !q_.empty() || !open_; }) && ++idle > 15) { err = "no sweep data from the radio for 3 s"; return false; }
    }
    Blk b = std::move(q_.front());
    q_.pop_front();
    centerHz = b.c;
    out = std::move(b.s);
    return true;
}

}  // namespace fastscan
}  // namespace dect2
