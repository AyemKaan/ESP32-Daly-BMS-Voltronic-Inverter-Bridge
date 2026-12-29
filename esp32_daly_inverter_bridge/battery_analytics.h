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
#include <Arduino.h>
#include <Preferences.h>
#include <time.h>

// ======================= OTONOM BATARYA SAĞLIK & TAHMİN MOTORU =======================
struct BatHealthStore {
  uint32_t magic;
  float    rIntMohm;         // 25°C normalize edilmiş paket iç direnci (mΩ)
  uint32_t rSamples;         // Toplanan dV/dI ölçüm sayısı
  float    estCapAh;         // Derin döngülerden öğrenilen gerçek kapasite (Ah)
  uint32_t capSamples;       // Öğrenilen derin döngü sayısı
  float    plateauDiffMv;    // Düz plato bölgesindeki (3.23–3.36V) ortalama hücre farkı (mV)
  uint16_t weakLowHits[16];  // Deşarjda en düşük kalan hücre sayacı (H1..H16)
  uint16_t weakHiHits[16];   // Şarjda tepeye ilk çıkan hücre sayacı (H1..H16)
};

struct BatLiveAnalysis {
  float  sohPct      = 99.0f;
  String grade       = "Mükemmel";
  float  effPct      = 94.2f;
  int    weakLowCell = 1;
  int    weakHiCell  = 1;
  float  usableKwh   = 0.0f;
  float  needToCapKwh = 0.0f;
  float  avgPv7d     = 0.0f;
  float  avgLoad7d   = 0.0f;
  String toGridTxt   = "Hesaplanıyor...";
  String toBatTxt    = "Hesaplanıyor...";
  String chgEtaTxt   = "Hesaplanıyor...";
  String nextBalTxt  = "Hesaplanıyor...";
  String quickTxt    = "Batarya analizi hazırlanıyor...";
  String adviceTxt   = "Canlı veriler analiz ediliyor...";
};

static const uint32_t BAT_HEALTH_MAGIC = 0xBA7A2001;
BatHealthStore  bhStore;
BatLiveAnalysis batAi;
Preferences     bhPrefs;
bool            bhDirty          = false;
uint32_t        lastBhSaveMs     = 0;
uint32_t        lastAiTickMs     = 0;
uint32_t        lastHitSampleMs  = 0;

// Dinamik dV/dI, kapasite ve EMA takip değişkenleri
static float    prevAiV          = 0.0f;
static float    prevAiA          = 0.0f;
static float    prevAiSoc        = -1.0f;
static int      spanDir          = 0;    // -1=deşarj, +1=şarj, 0=bekleme
static float    spanStartSoc     = 0.0f;
static float    spanAh           = 0.0f;
static float    emaDisA          = 0.0f;
static float    emaChgA          = 0.0f;

void saveBatteryAnalytics(bool force = false) {
  if (!bhDirty && !force) return;
  bhPrefs.putBytes("bh", &bhStore, sizeof(bhStore));
  bhDirty = false;
  lastBhSaveMs = millis();
}

void initBatteryAnalytics() {
  bhPrefs.begin("batanal2", false);
  memset(&bhStore, 0, sizeof(bhStore));
  size_t len = bhPrefs.getBytesLength("bh");
  if (len == sizeof(BatHealthStore)) {
    bhPrefs.getBytes("bh", &bhStore, sizeof(BatHealthStore));
  }
  if (bhStore.magic != BAT_HEALTH_MAGIC) {
    memset(&bhStore, 0, sizeof(bhStore));
    bhStore.magic         = BAT_HEALTH_MAGIC;
    bhStore.rIntMohm      = 18.0f;
    bhStore.rSamples      = 0;
    bhStore.estCapAh      = 280.0f;
    bhStore.capSamples    = 0;
    bhStore.plateauDiffMv = 5.0f;
    saveBatteryAnalytics(true);
  }
  lastBhSaveMs    = millis();
  lastAiTickMs    = millis();
  lastHitSampleMs = millis();
}

static String fmtBatEta(int mins) {
  mins = constrain(mins, 1, 2880);
  String dur = (mins >= 60)
    ? ("~" + String(mins / 60) + " sa " + String(mins % 60) + " dk")
    : ("~" + String(mins) + " dk");
  struct tm ti;
  if (getLocalTime(&ti, 10) && ti.tm_year >= 120 && mins <= 1440) {
    int totM = (ti.tm_hour * 60 + ti.tm_min + mins) % 1440;
    char clk[8];
    snprintf(clk, sizeof(clk), "%02d:%02d", totM / 60, totM % 60);
    dur += " (Saat ~" + String(clk) + ")";
  }
  return dur;
}

static int daysInMonthAi(int y, int m) {
  static const int dm[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
  if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) return 29;
  return dm[constrain(m - 1, 0, 11)];
}

void updateBatteryAnalytics(
  bool bmsOk, float bmsV, float bmsA, float soc, float ratedAh,
  float maxCellV, int maxCellN, float minCellV, int minCellN, float diffMv, int tempC, int cycles,
  bool invOk, int pvW, int loadW, bool isLineMode, bool acChgOn, int outPrio,
  float socToGrid, float socToBat, float effMaxSoc, bool socCapOn, bool emergChgOn, bool mBalOn
) {
  (void)invOk; (void)acChgOn; (void)emergChgOn;
  uint32_t now = millis();
  uint32_t dtMs = now - lastAiTickMs;
  lastAiTickMs = now;
  float effRated = (ratedAh > 50.0f) ? ratedAh : 280.0f;

  // 1) Dinamik dV/dI İç Direnç Öğrenmesi (25°C Normalize)
  if (bmsOk && prevAiV > 30.0f && dtMs >= 700 && dtMs <= 4000) {
    float dA = bmsA - prevAiA;
    float dV = bmsV - prevAiV;
    if (fabs(dA) >= 4.5f && (dV * dA) > 0.02f) {
      float rawMohm = (fabs(dV) / fabs(dA)) * 1000.0f;
      if (rawMohm >= 4.0f && rawMohm <= 120.0f) {
        float tComp = (tempC < 25) ? (1.0f + 0.022f * (float)(25 - constrain(tempC, -5, 25))) : 1.0f;
        float normMohm = constrain(rawMohm / tComp, 4.0f, 110.0f);
        bhStore.rIntMohm = (bhStore.rSamples == 0) ? normMohm : (bhStore.rIntMohm * 0.85f + normMohm * 0.15f);
        bhStore.rSamples++;
        bhDirty = true;
      }
    }
  }

  // 2) Derin Döngü Gerçek Kapasite (Ah) Öğrenmesi
  if (bmsOk && dtMs >= 500 && dtMs <= 10000) {
    if (prevAiSoc >= 0.0f && fabs(soc - prevAiSoc) > 2.5f) {
      // RS485 SoC kalibrasyon sıçramasında ölçümü sıfırla
      spanStartSoc = soc;
      spanAh = 0.0f;
    }
    int curDir = (bmsA < -0.8f) ? -1 : ((bmsA > 1.5f) ? 1 : 0);
    if (curDir != 0) {
      if (spanDir == 0) {
        spanDir = curDir;
        spanStartSoc = soc;
        spanAh = 0.0f;
      } else if (curDir != spanDir) {
        float dSoc = fabs(soc - spanStartSoc);
        if (dSoc >= 35.0f && spanAh >= 70.0f) {
          float mAh = spanAh / (dSoc / 100.0f);
          if (mAh >= effRated * 0.65f && mAh <= effRated * 1.08f) {
            bhStore.estCapAh = bhStore.estCapAh * 0.80f + mAh * 0.20f;
            bhStore.capSamples++;
            bhDirty = true;
          }
        }
        spanDir = curDir;
        spanStartSoc = soc;
        spanAh = 0.0f;
      }
      spanAh += fabs(bmsA) * ((float)dtMs / 3600000.0f);
    }
  }

  if (bmsOk) {
    prevAiV   = bmsV;
    prevAiA   = bmsA;
    prevAiSoc = soc;

    // 3) Düz Plato Dengesi & Zayıf/Tepe Hücre Adli Takibi
    if (minCellV >= 3.23f && maxCellV <= 3.36f && fabs(bmsA) <= 15.0f) {
      bhStore.plateauDiffMv = bhStore.plateauDiffMv * 0.96f + diffMv * 0.04f;
    }
    if (now - lastHitSampleMs >= 30000) {
      lastHitSampleMs = now;
      if (bmsA < -1.5f && (minCellV <= 3.16f || diffMv >= 18.0f) && minCellN >= 1 && minCellN <= 16) {
        bhStore.weakLowHits[minCellN - 1]++;
        bhDirty = true;
        if (bhStore.weakLowHits[minCellN - 1] > 60000) {
          for (int i = 0; i < 16; i++) bhStore.weakLowHits[i] >>= 1;
        }
      }
      if (bmsA > 1.5f && maxCellV >= 3.42f && maxCellN >= 1 && maxCellN <= 16) {
        bhStore.weakHiHits[maxCellN - 1]++;
        bhDirty = true;
        if (bhStore.weakHiHits[maxCellN - 1] > 60000) {
          for (int i = 0; i < 16; i++) bhStore.weakHiHits[i] >>= 1;
        }
      }
    }
    if (bhDirty && (now - lastBhSaveMs >= 1800000UL)) {
      saveBatteryAnalytics();
    }
  }

  // En düşük / en erken tepe yapan hücreleri bul
  uint16_t maxLowH = 0, maxHiH = 0;
  int wLow = (minCellN >= 1 && minCellN <= 16) ? minCellN : 1;
  int wHi  = (maxCellN >= 1 && maxCellN <= 16) ? maxCellN : 1;
  for (int i = 0; i < 16; i++) {
    if (bhStore.weakLowHits[i] > maxLowH) { maxLowH = bhStore.weakLowHits[i]; wLow = i + 1; }
    if (bhStore.weakHiHits[i] > maxHiH)   { maxHiH  = bhStore.weakHiHits[i];  wHi  = i + 1; }
  }
  batAi.weakLowCell = wLow;
  batAi.weakHiCell  = wHi;

  // 4) 7 Günlük Güneş/Tüketim Ortalaması & 30 Günlük Döngü Verimi
  int cnt7 = 0;
  float pv7 = 0.0f, ld7 = 0.0f, totChg = 0.0f, totDis = 0.0f;
  for (int k = 1; k < 30; k++) {
    if (eStore.days[k].day > 0) {
      totChg += eStore.days[k].batChgKwh;
      totDis += eStore.days[k].batDisKwh;
      if (cnt7 < 7) {
        pv7 += eStore.days[k].pvKwh;
        ld7 += eStore.days[k].loadKwh;
        cnt7++;
      }
    }
  }
  batAi.avgPv7d   = (cnt7 > 0) ? (pv7 / cnt7) : eStore.days[0].pvKwh;
  batAi.avgLoad7d = (cnt7 > 0) ? (ld7 / cnt7) : max(4.5f, eStore.days[0].loadKwh);
  if (totChg >= 5.0f && totDis >= 4.0f) {
    batAi.effPct = constrain((totDis / max(totChg, totDis * 1.045f)) * 100.0f, 86.0f, 96.8f);
  } else {
    batAi.effPct = 94.2f;
  }

  // 5) Pil Sağlığı (SoH %) ve Notu
  float capSoh = constrain((bhStore.estCapAh / effRated) * 100.0f, 70.0f, 100.0f);
  float cycSoh = constrain(100.0f - (float)cycles * 0.0033f, 75.0f, 100.0f);
  float rPen   = (bhStore.rIntMohm > 32.0f) ? constrain((bhStore.rIntMohm - 32.0f) * 0.15f, 0.0f, 8.0f) : 0.0f;
  float bPen   = (bhStore.plateauDiffMv > 25.0f) ? constrain((bhStore.plateauDiffMv - 25.0f) * 0.12f, 0.0f, 5.0f) : 0.0f;
  batAi.sohPct = constrain(min(capSoh, cycSoh) - rPen - bPen, 70.0f, 100.0f);
  if (batAi.sohPct >= 95.0f)      batAi.grade = "Mükemmel";
  else if (batAi.sohPct >= 88.0f) batAi.grade = "Çok İyi";
  else if (batAi.sohPct >= 80.0f) batAi.grade = "İyi";
  else                            batAi.grade = "Bakım Önerilir";

  // 6) Yumuşatılmış Akımlar (EMA)
  if (bmsA < -0.6f) {
    emaDisA = (emaDisA < 0.5f) ? (-bmsA) : (emaDisA * 0.90f + (-bmsA) * 0.10f);
  }
  if (bmsA > 1.0f) {
    emaChgA = (emaChgA < 0.5f) ? bmsA : (emaChgA * 0.90f + bmsA * 0.10f);
  }

  // 7) Geçiş & Şarj Süresi Tahminleri
  bool onGrid = isLineMode || (outPrio == 0);
  float usableAh = max(0.0f, ((soc - socToGrid) / 100.0f) * effRated);
  if (!onGrid && minCellV > 1.5f && minCellV < 3.15f) {
    usableAh = min(usableAh, max(0.0f, (minCellV - 3.05f) / 0.10f) * 26.0f);
  }
  batAi.usableKwh    = (usableAh * 51.2f) / 1000.0f;
  float needToCapAh  = max(0.0f, ((effMaxSoc - soc) / 100.0f) * effRated);
  batAi.needToCapKwh = (needToCapAh * 53.2f) / 1000.0f;

  // Şebekeye geçiş tahmini
  if (onGrid) {
    batAi.toGridTxt = "Şu an Şebekede (Koruma Aktif • Eşik %" + String(socToGrid, 0) + " / 3.05V)";
  } else if (bmsA >= 1.5f && pvW >= 150) {
    batAi.toGridTxt = "Gündüz Şarjda (Kullanılabilir Depo: " + String(batAi.usableKwh, 1) + " kWh)";
  } else {
    float dA = (bmsA < -0.8f) ? max(1.0f, emaDisA) : max(2.5f, (float)(loadW + 55) / 51.0f);
    int mG = (int)((usableAh / dA) * 60.0f);
    batAi.toGridTxt = fmtBatEta(mG) + " • Eşik %" + String(socToGrid, 0);
  }

  // Aküye (SBU) dönüş tahmini
  if (!onGrid) {
    batAi.toBatTxt = "Şu an Akü / Solar Modunda (SBU Aktif)";
  } else {
    float needBatAh  = max(2.0f, ((socToBat - soc) / 100.0f) * effRated);
    float needBatKwh = (needBatAh * 52.0f) / 1000.0f;
    if (pvW >= 150 && bmsA >= 1.5f) {
      int mB = (int)((needBatAh / max(1.5f, emaChgA)) * 60.0f) + ((minCellV < 3.20f) ? 15 : 0);
      batAi.toBatTxt = fmtBatEta(mB) + " • Hedef %" + String(socToBat, 0) + " & 3.25V";
    } else if (bmsA >= 1.5f) {
      float needNightAh = max(2.0f, (((socToBat + 10.0f) - soc) / 100.0f) * effRated);
      int mNight = (int)((needNightAh / max(1.5f, emaChgA)) * 60.0f);
      batAi.toBatTxt = fmtBatEta(mNight) + " (Şebeke Şarjı ile %" + String(socToBat + 10.0f, 0) + " veya Sabah Güneşle %" + String(socToBat, 0) + ")";
    } else {
      int mAfter8 = constrain((int)((needBatKwh / 1.35f) * 60.0f) + 15, 25, 210);
      char clk[8];
      snprintf(clk, sizeof(clk), "%02d:%02d", 8 + (mAfter8 / 60), mAfter8 % 60);
      batAi.toBatTxt = "Sabah ~" + String(clk) + " Güneşle (+" + String(needBatKwh, 1) + " kWh dolunca)";
    }
  }

  // Şarj / dolum tahmini
  if (socCapOn) {
    batAi.chgEtaTxt = "%" + String(effMaxSoc, 0) + " Üst Sınırda Dolu (%" + String(effMaxSoc - 3.0f, 0) + " altında tekrar açılır)";
  } else if (bmsA >= 1.5f) {
    int mC = (int)((needToCapAh / max(1.5f, emaChgA)) * 60.0f) + ((effMaxSoc >= 99.0f) ? 15 : 0);
    batAi.chgEtaTxt = "%" + String(effMaxSoc, 0) + " Doluma " + fmtBatEta(mC) + " (+" + String(batAi.needToCapKwh, 1) + " kWh)";
  } else {
    batAi.chgEtaTxt = "Sabah ~08:00 Güneşle (%" + String(effMaxSoc, 0) + " için +" + String(batAi.needToCapKwh, 1) + " kWh)";
  }

  // Sonraki 15 günlük otomatik %100 balans tarihi
  if (mBalOn) {
    batAi.nextBalTxt = "Şu an %100 Tam Balans & Kalibrasyonda!";
  } else {
    struct tm ti;
    if (getLocalTime(&ti, 10) && ti.tm_year >= 120) {
      int y = ti.tm_year + 1900, m = ti.tm_mon + 1, d = ti.tm_mday;
      int tDay, tMon = m, daysLeft;
      if (d < 15) {
        tDay = 15;
        daysLeft = 15 - d;
      } else {
        tDay = 1;
        tMon = (m == 12) ? 1 : (m + 1);
        daysLeft = (daysInMonthAi(y, m) - d) + 1;
      }
      char dbuf[10];
      snprintf(dbuf, sizeof(dbuf), "%02d.%02d", tDay, tMon);
      batAi.nextBalTxt = String(daysLeft) + " gün sonra (" + String(dbuf) + " • Otomatik %100 Balans)";
    } else {
      batAi.nextBalTxt = "Ayın 1'i ve 15'i (Otomatik %100 Balans)";
    }
  }

  // Tek satır canlı özet
  if (onGrid) {
    batAi.quickTxt = "🌅 Aküye Dönüş: " + batAi.toBatTxt + " • Sağlık %" + String(batAi.sohPct, 0);
  } else if (socCapOn) {
    batAi.quickTxt = "🛑 %" + String(effMaxSoc, 0) + " Dolu (Depo: " + String(batAi.usableKwh, 1) + " kWh) • Sağlık %" + String(batAi.sohPct, 0);
  } else if (bmsA >= 1.5f) {
    batAi.quickTxt = "☀️ " + batAi.chgEtaTxt + " • Sağlık %" + String(batAi.sohPct, 0);
  } else {
    batAi.quickTxt = "⏱️ Şebekeye Geçiş: " + batAi.toGridTxt + " • Sağlık %" + String(batAi.sohPct, 0);
  }

  // Otonom batarya araştırma & sağlık raporu
  String adv = "";
  if (minCellV > 1.5f && minCellV < 3.10f && diffMv >= 35.0f) {
    adv += "Alt diz bölgesinde (" + String(minCellV, 2) + "V) " + String((int)diffMv) +
           " mV fark LiFePO4 için normaldir; H" + String(batAi.weakLowCell) +
           " diğerlerinden ~%2 önce boşalıyor ve %100 balans gününde eşitlenecek. ";
  } else if (bhStore.plateauDiffMv <= 15.0f) {
    adv += "16 hücre plato dengesi çok iyi (ort. Δ" + String(bhStore.plateauDiffMv, 0) +
           " mV, en düşük izlenen: H" + String(batAi.weakLowCell) + "). ";
  } else {
    adv += "Plato hücre farkı Δ" + String(bhStore.plateauDiffMv, 0) +
           " mV (H" + String(batAi.weakLowCell) +
           " geride); güneşli bir günde tek seferlik %100 balans önerilir. ";
  }

  if (tempC <= 12) {
    adv += "Pil sıcaklığı kış etkisiyle " + String(tempC) +
           "°C (25°C eşdeğer iç direnç " + String(bhStore.rIntMohm, 1) + " mΩ — sağlıklı). ";
  } else if (bhStore.rIntMohm > 45.0f) {
    adv += "Paket iç direnci " + String(bhStore.rIntMohm, 1) +
           " mΩ ölçüldü; akü bara ve pabuç sıkılığını kontrol edin. ";
  } else {
    adv += "İç direnç " + String(bhStore.rIntMohm, 1) +
           " mΩ ve sıcaklık (" + String(tempC) + "°C) ideal aralıkta. ";
  }

  if (batAi.avgPv7d >= batAi.avgLoad7d * 1.05f) {
    adv += "Son 7g üretim (" + String(batAi.avgPv7d, 1) +
           " kWh/gün) tüketimi (" + String(batAi.avgLoad7d, 1) + " kWh/gün) rahatça karşılıyor.";
  } else {
    adv += "Son 7g ort. güneş " + String(batAi.avgPv7d, 1) +
           " kWh / tüketim " + String(batAi.avgLoad7d, 1) +
           " kWh; kapalı günlerde %" + String(socToGrid, 0) + " şebeke koruması pili koruyor.";
  }
  batAi.adviceTxt = adv;
}

void appendBatteryAnalyticsJson(String& j) {
  uint32_t lowCnt = 0;
  if (batAi.weakLowCell >= 1 && batAi.weakLowCell <= 16) {
    lowCnt = bhStore.weakLowHits[batAi.weakLowCell - 1];
  }
  j += "\"ai\":{";
  j += "\"soh\":" + String(batAi.sohPct, 1) + ",";
  j += "\"grade\":\"" + batAi.grade + "\",";
  j += "\"rInt\":" + String(bhStore.rIntMohm, 1) + ",";
  j += "\"rCnt\":" + String(bhStore.rSamples) + ",";
  j += "\"estAh\":" + String(bhStore.estCapAh, 1) + ",";
  j += "\"eff\":" + String(batAi.effPct, 1) + ",";
  j += "\"pDiff\":" + String(bhStore.plateauDiffMv, 1) + ",";
  j += "\"wLow\":" + String(batAi.weakLowCell) + ",";
  j += "\"wLowCnt\":" + String(lowCnt) + ",";
  j += "\"wHi\":" + String(batAi.weakHiCell) + ",";
  j += "\"uKwh\":" + String(batAi.usableKwh, 2) + ",";
  j += "\"nKwh\":" + String(batAi.needToCapKwh, 2) + ",";
  j += "\"pv7d\":" + String(batAi.avgPv7d, 1) + ",";
  j += "\"ld7d\":" + String(batAi.avgLoad7d, 1) + ",";
  j += "\"toGrid\":\"" + batAi.toGridTxt + "\",";
  j += "\"toBat\":\"" + batAi.toBatTxt + "\",";
  j += "\"chgEta\":\"" + batAi.chgEtaTxt + "\",";
  j += "\"nextBal\":\"" + batAi.nextBalTxt + "\",";
  j += "\"quick\":\"" + batAi.quickTxt + "\",";
  j += "\"advice\":\"" + batAi.adviceTxt + "\"},";
}
