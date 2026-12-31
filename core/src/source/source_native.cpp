// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "native_common.h"
#include "dect2/common/diag.h"

namespace dect2 {
namespace native {
void listHarogic(std::vector<DeviceInfo>& out);
std::unique_ptr<IqSource> makeHarogic(const DeviceInfo& d);
}

std::vector<DeviceInfo> listNativeDevices(std::string& err) {
    std::vector<DeviceInfo> out;
    if (native::nativeDisabled()) return out;
    try {
        native::listHarogic(out);
    } catch (const std::exception& e) {
        DIAG_ERROR(853436, "Listing the native radios failed (%s), so the list may be incomplete.", e.what());
        err = std::string("HAROGIC: ") + e.what();
    }
    return out;
}

std::unique_ptr<TxSink> makeNativeTxSink(const DeviceInfo&) { return nullptr; }

std::unique_ptr<IqSource> makeNativeSource(const DeviceInfo& d) {
    return d.board == "harogic" ? native::makeHarogic(d) : nullptr;
}
} // namespace dect2
