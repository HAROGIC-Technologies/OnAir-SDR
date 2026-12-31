// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/fastscan/radio_caps.h"
#include <algorithm>
#include <cmath>

namespace dect2 {
namespace fastscan {

const std::vector<SweepCaps>& allSweepCaps() {
    // Preserve the generic planner defaults; these are not model specifications.
    static const std::vector<SweepCaps> caps = [] {
        SweepCaps c;
        c.id = "harogic";
        c.name = "HAROGIC (default scan profile)";
        c.hopLatencySec = 0.015;
        c.settleSec = 0.020;
        c.minHz = 1e6;
        return std::vector<SweepCaps>{c};
    }();
    return caps;
}

const SweepCaps& sweepCapsById(const std::string&) {
    return allSweepCaps().front();
}

SweepCaps sweepCapsForBoard(const std::string&, double maxRate) {
    SweepCaps c = allSweepCaps().front();
    if (maxRate > 0 && c.maxRateHz > maxRate) c.maxRateHz = maxRate;
    return c;
}

double estimateFullRangeSec(const SweepCaps& c, double spanHz, double dwellSec) {
    const double hopHz = c.maxRateHz * c.usableFrac * (1.0 - c.edgeOverlapFrac);
    if (!(hopHz > 0) || !(spanHz > 0)) return 0;
    const double hops = std::ceil(spanHz / hopHz);
    const double lat = c.hwSweep ? c.hwHopLatencySec : c.settleSec;
    return hops * (lat + std::max(dwellSec, c.minDwellSec));
}

} // namespace fastscan
} // namespace dect2
