// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "dect2/source/source.h"

namespace dect2::native {

struct HarogicConnectResult {
    bool ok = false;
    DeviceInfo device;
    std::string error;
};

inline bool harogicEthernetTemplate(const DeviceInfo& d) {
    return d.kind == DeviceInfo::Native && d.board == "harogic" &&
           d.nativeArgs == "eth";
}

// Probes the device without starting IQ; call on a worker thread.
HarogicConnectResult harogicConnectEthernet(const TuneSettings& settings);
std::vector<DeviceInfo> harogicEthernetDevices();

} // namespace dect2::native
