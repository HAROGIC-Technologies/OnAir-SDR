// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {
// USB discovery and failures are reported by the HTRA API.
std::vector<std::string> usbRadioHints();
struct UsbRadio {
    std::string radio;
    uint16_t vid = 0, pid = 0;
    std::string problem;
};
std::vector<UsbRadio> usbRadiosPresent();
} // namespace dect2
