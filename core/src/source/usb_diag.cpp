// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "dect2/source/usb_diag.h"

namespace dect2 {
// Device discovery and USB errors come from the HTRA API.
std::vector<std::string> usbRadioHints() { return {}; }
std::vector<UsbRadio> usbRadiosPresent() { return {}; }
} // namespace dect2
