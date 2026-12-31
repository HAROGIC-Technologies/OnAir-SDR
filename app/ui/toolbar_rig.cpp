// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "../app.h"

// HAROGIC Ethernet connections are managed in the Source panel.
void netRadioWindow(App& a) { a.netAddOpen = false; }
void hamlibRigWindow(App& a) { a.hamlibAddOpen = false; }
void kiwiFindWindow(App& a) { a.kiwiFindOpen = false; }
void iqStreamFollow(App&) {}
void hamlibFollowRig(App&) {}
