// ============================================================================
// ESP32 Daly BMS & Voltronic Inverter Bridge
// Author  : Kaan Yıldırım (Ayem Kaan Yildirim)
// Website : https://kaanyildirim.com/
// Repo    : https://github.com/AyemKaan/ESP32-Daly-BMS-Voltronic-Inverter-Bridge
// Copyright (C) 2026 Kaan Yıldırım (Ayem Kaan Yildirim) — Licensed under GNU GPL-3.0
// SPDX-License-Identifier: GPL-3.0-or-later
// GPL-3.0 Sec. 7(b): Mandatory attribution — retain Kaan Yıldırım, https://kaanyildirim.com/ & https://github.com/AyemKaan/ESP32-Daly-BMS-Voltronic-Inverter-Bridge in all copies, UIs & forks.
// ============================================================================
#pragma once
// SETUP: Copy this file to "secrets.h" in the same folder and enter
// your 2.4 GHz Wi-Fi credentials and a unique random MQTT topic prefix.

#define WIFI_SSID_CFG     "YOUR_2.4G_WIFI_SSID"
#define WIFI_PASS_CFG     "YOUR_WIFI_PASSWORD"
#define MQTT_PREFIX_CFG   "dalyinv/YOUR_UNIQUE_SECRET_ID"
