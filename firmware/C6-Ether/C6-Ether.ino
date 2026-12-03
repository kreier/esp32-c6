#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <esp_wifi.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>

// ===================== CONFIGURATION =====================
const char* MDNS_HOST        = "c6-scanner";        // http://c6-scanner.local
const char* AP_SETUP_SSID    = "C6-Spectrum-Setup"; // Captive portal SSID
const uint32_t WIFI_DWELL_MS     = 250;             // 250 ms/ch (~3.25s for CH 1-13)
const uint32_t BLE_SCAN_TIME_SEC = 4;               // 4s BLE scan
const bool     BLE_ACTIVE_SCAN   = true;            // true = requests SCAN_RESP (Xiaomi/Qingping)
const uint32_t SCAN_INTERVAL_MS  = 15000;           // Scan cycle every 15s
// =========================================================

WebServer server(80);
DNSServer dnsServer;
Preferences prefs;
BLEScan* pBLEScan = nullptr;

bool isPortalMode = false;
String savedSsid = "";
String savedPass = "";

String latestJsonPayload = "{\"status\":\"initializing\",\"wifi\":[],\"ble\":[],\"channels\":[0,0,0,0,0,0,0,0,0,0,0,0,0]}";
unsigned long lastScanTime = 0;
bool scanInProgress = false;

String jsonEscape(const String& s) {
  String out;
  out.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '\"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\b') out += "\\b";
    else if (c == '\f') out += "\\f";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if ((uint8_t)c >= 0x20) out += c;
  }
  return out;
}

const char* getVendorName(uint16_t companyId) {
  switch (companyId) {
    case 0x004C: return "Apple";
    case 0x0075: return "Samsung";
    case 0x0006: return "Microsoft";
    case 0x00E0: return "Google";
    case 0x038F: return "Xiaomi";
    case 0x0157: return "Huami/Amazfit";
    case 0x000D: return "Texas Instruments";
    case 0x0059: return "Nordic Semi";
    case 0x02E5: return "Espressif";
    case 0x0087: return "Garmin";
    case 0x0171: return "Amazon";
    case 0x0822: return "Goodix";
    case 0x00D2: return "Dialog Semi";
    default:     return "Unknown";
  }
}

String parseEnvironmentalServiceData(const String& svcDataUuid, const uint8_t* buf, size_t len) {
  String uuidLower = svcDataUuid;
  uuidLower.toLowerCase();

  // 1. Xiaomi MiBeacon (0xFE95)
  if (uuidLower.indexOf("fe95") >= 0 && len >= 5) {
    uint16_t frameCtrl = buf[0] | (buf[1] << 8);
    uint16_t productId = buf[2] | (buf[3] << 8);
    bool isEncrypted   = (frameCtrl & 0x0008) != 0;
    bool hasMac        = (frameCtrl & 0x0010) != 0;
    bool hasCapability = (frameCtrl & 0x0020) != 0;
    bool hasObject     = (frameCtrl & 0x0040) != 0;

    char header[32];
    snprintf(header, sizeof(header), "MiBeacon 0x%04X", productId);
    if (isEncrypted) return String(header) + " (Encrypted)";
    if (!hasObject)  return String(header) + " (No Obj)";

    size_t idx = 5;
    if (hasMac) idx += 6;
    if (hasCapability) {
      if (idx >= len) return String(header);
      uint8_t cap = buf[idx++];
      if ((cap & 0x20) != 0) idx += 2;
    }

    String readings = "";
    while (idx + 3 <= len) {
      uint16_t objId = buf[idx] | (buf[idx + 1] << 8);
      uint8_t objLen = buf[idx + 2];
      idx += 3;
      if (idx + objLen > len) break;

      if (objId == 0x1004 && objLen >= 2) {
        int16_t rawT = (int16_t)(buf[idx] | (buf[idx + 1] << 8));
        readings += String(rawT / 10.0f, 1) + "°C ";
      } else if (objId == 0x1006 && objLen >= 2) {
        uint16_t rawH = buf[idx] | (buf[idx + 1] << 8);
        readings += String(rawH / 10.0f, 1) + "% ";
      } else if (objId == 0x100A && objLen >= 1) {
        readings += "Batt:" + String(buf[idx]) + "% ";
      } else if (objId == 0x100D && objLen >= 4) {
        int16_t rawT  = (int16_t)(buf[idx] | (buf[idx + 1] << 8));
        uint16_t rawH = buf[idx + 2] | (buf[idx + 3] << 8);
        readings += String(rawT / 10.0f, 1) + "°C " + String(rawH / 10.0f, 1) + "% ";
      }
      idx += objLen;
    }
    return readings.length() > 0 ? readings : String(header);
  }

  // 2. Qingping (0xFDCD)
  if (uuidLower.indexOf("fdcd") >= 0 && len >= 8) {
    size_t idx = 8;
    String readings = "";
    while (idx + 2 <= len) {
      uint8_t dataId  = buf[idx];
      uint8_t dataLen = buf[idx + 1];
      idx += 2;
      if (idx + dataLen > len) break;

      if (dataId == 0x01 && dataLen >= 4) {
        int16_t rawT  = (int16_t)(buf[idx] | (buf[idx + 1] << 8));
        uint16_t rawH = buf[idx + 2] | (buf[idx + 3] << 8);
        readings += String(rawT / 10.0f, 1) + "°C " + String(rawH / 10.0f, 1) + "% ";
      } else if (dataId == 0x02 && dataLen >= 1) {
        readings += "Batt:" + String(buf[idx]) + "% ";
      }
      idx += dataLen;
    }
    return readings;
  }

  // 3. PVVX / ATC (0x181A)
  if (uuidLower.indexOf("181a") >= 0) {
    if (len == 15) {
      int16_t rawT  = (int16_t)(buf[6] | (buf[7] << 8));
      uint16_t rawH = buf[8] | (buf[9] << 8);
      return String(rawT / 100.0f, 2) + "°C " + String(rawH / 100.0f, 2) + "% Batt:" + String(buf[12]) + "%";
    } else if (len == 13) {
      int16_t rawT = (int16_t)((buf[6] << 8) | buf[7]);
      return String(rawT / 10.0f, 1) + "°C " + String(buf[8]) + "% Batt:" + String(buf[9]) + "%";
    }
  }
  return "";
}

String decodePayloadHint(uint16_t companyId, const uint8_t* data, size_t len, const String& svcUuid, const String& mac, bool& isBle5) {
  if (companyId == 0x004C && len >= 3) {
    switch (data[2]) {
      case 0x02: isBle5 = false; return "iBeacon";
      case 0x05: isBle5 = true;  return "AirDrop";
      case 0x07: isBle5 = true;  return "AirPods / Beats";
      case 0x09: isBle5 = true;  return "AirPlay Target";
      case 0x0C: isBle5 = true;  return "Handoff";
      case 0x10: isBle5 = true;  return "Nearby Info";
      case 0x12: isBle5 = true;  return "Find My / AirTag";
      case 0x16: isBle5 = true;  return "Find My Accessory";
      default:   isBle5 = true;  return "Continuity 0x" + String(data[2], HEX);
    }
  }
  if (companyId == 0x0075 && len >= 4) {
    isBle5 = true;
    if (data[2] == 0x42) return "SmartThings / Continuity";
    if (data[2] == 0x02) return "Galaxy Nearby / Buds";
    return "Samsung Beacon";
  }
  if (companyId == 0x0006 && len >= 4) {
    isBle5 = true;
    if (data[2] == 0x01 && data[3] == 0x09) return "Windows CDP / Nearby";
    return "Swift Pair";
  }
  if (svcUuid.indexOf("fe95") >= 0 || svcUuid.indexOf("fdcd") >= 0 || svcUuid.indexOf("181a") >= 0 || mac.startsWith("58:2d:34")) {
    isBle5 = false;
    return "Env Sensor";
  }
  if (svcUuid.indexOf("fef3") >= 0) { isBle5 = true;  return "Fast Pair"; }
  if (svcUuid.indexOf("ffe0") >= 0) { isBle5 = false; return "BLE UART (0xFFE0)"; }
  return "-";
}

const char* getWifiGeneration(const wifi_ap_record_t* ap) {
  if (!ap) return "Unknown";
  if (ap->phy_11ax) return "Wi-Fi 6";
  if (ap->phy_11n)  return "Wi-Fi 4";
  if (ap->phy_11g)  return "Wi-Fi 3";
  if (ap->phy_11b)  return "Wi-Fi 1";
  return "Unknown";
}

void runFullScanCycle() {
  scanInProgress = true;
  int channelCounts[14] = {0};
  int wifi6Count = 0, wifi4Count = 0, wifiLegacyCount = 0;

  // 1. Wi-Fi Scan
  int n = WiFi.scanNetworks(false, true, false, WIFI_DWELL_MS);
  String wifiJson = "[";
  for (int i = 0; i < n; i++) {
    int ch = WiFi.channel(i);
    if (ch >= 1 && ch <= 13) channelCounts[ch]++;

    const wifi_ap_record_t* ap = reinterpret_cast<const wifi_ap_record_t*>(WiFi.getScanInfoByIndex(i));
    const char* gen = getWifiGeneration(ap);
    if (strcmp(gen, "Wi-Fi 6") == 0) wifi6Count++;
    else if (strcmp(gen, "Wi-Fi 4") == 0) wifi4Count++;
    else wifiLegacyCount++;

    String ssid = WiFi.SSID(i);
    if (ssid.length() == 0) ssid = "<Hidden SSID>";

    if (i > 0) wifiJson += ",";
    wifiJson += "{\"ch\":" + String(ch) +
                ",\"rssi\":" + String(WiFi.RSSI(i)) +
                ",\"gen\":\"" + String(gen) + "\"" +
                ",\"bssid\":\"" + WiFi.BSSIDstr(i) + "\"" +
                ",\"ssid\":\"" + jsonEscape(ssid) + "\"}";
  }
  wifiJson += "]";
  WiFi.scanDelete();

  server.handleClient();
  if (isPortalMode) dnsServer.processNextRequest();
  delay(200);

  // 2. BLE Scan
  int ble4Count = 0, ble5Count = 0;
  pBLEScan->clearResults();
  BLEScanResults* results = pBLEScan->start(BLE_SCAN_TIME_SEC, false);
  int totalBle = results->getCount();

  String bleJson = "[";
  for (int i = 0; i < totalBle; i++) {
    BLEAdvertisedDevice device = results->getDevice(i);
    String mac = device.getAddress().toString().c_str();
    mac.toLowerCase();
    size_t payloadLen = device.getPayloadLength();

    String svcUuid = device.haveServiceUUID() ? String(device.getServiceUUID().toString().c_str()) : "";
    svcUuid.toLowerCase();
    String svcDataUuid = device.haveServiceData() ? String(device.getServiceDataUUID().toString().c_str()) : "";
    svcDataUuid.toLowerCase();
    String combinedUuid = svcUuid + " " + svcDataUuid;

    uint16_t companyId = 0xFFFF;
    String vendor = "Unknown";
    String sensorReadings = "";
    bool isBle5 = (payloadLen > 31);

    if (device.haveManufacturerData()) {
      String mfg = device.getManufacturerData();
      size_t mLen = mfg.length();
      if (mLen >= 2) {
        companyId = (uint8_t)mfg[0] | ((uint8_t)mfg[1] << 8);
        vendor = getVendorName(companyId);
      }
    }

    String hint = decodePayloadHint(
      companyId,
      device.haveManufacturerData() ? (const uint8_t*)device.getManufacturerData().c_str() : nullptr,
      device.haveManufacturerData() ? device.getManufacturerData().length() : 0,
      combinedUuid, mac, isBle5
    );

    if (device.haveServiceData()) {
      String sData = device.getServiceData();
      sensorReadings = parseEnvironmentalServiceData(svcDataUuid, (const uint8_t*)sData.c_str(), sData.length());
    }

    if (companyId == 0x038F || combinedUuid.indexOf("fe95") >= 0 || combinedUuid.indexOf("fdcd") >= 0 || combinedUuid.indexOf("181a") >= 0 || mac.startsWith("58:2d:34")) {
      vendor = "Xiaomi/Qingping";
    } else if (companyId == 0x00E0 || combinedUuid.indexOf("fef3") >= 0) {
      vendor = "Google";
    }

    if (isBle5) ble5Count++;
    else ble4Count++;

    String name = device.haveName() ? String(device.getName().c_str()) : "";

    if (i > 0) bleJson += ",";
    bleJson += "{\"mac\":\"" + mac + "\"" +
               ",\"rssi\":" + String(device.getRSSI()) +
               ",\"ver\":\"" + String(isBle5 ? "BLE 5.x" : "BLE 4.x") + "\"" +
               ",\"vendor\":\"" + jsonEscape(vendor) + "\"" +
               ",\"type\":\"" + jsonEscape(hint) + "\"" +
               ",\"name\":\"" + jsonEscape(name) + "\"" +
               ",\"sensor\":\"" + jsonEscape(sensorReadings) + "\"}";
  }
  bleJson += "]";

  String chJson = "[";
  for (int ch = 1; ch <= 13; ch++) {
    if (ch > 1) chJson += ",";
    chJson += String(channelCounts[ch]);
  }
  chJson += "]";

  String modeStr = isPortalMode ? ("Field AP (" + String(AP_SETUP_SSID) + ")") : ("LAN (" + WiFi.SSID() + ")");

  latestJsonPayload = "{\"uptime_s\":" + String(millis() / 1000) +
                      ",\"mode\":\"" + jsonEscape(modeStr) + "\"" +
                      ",\"wifi_total\":" + String(n) +
                      ",\"wifi6\":" + String(wifi6Count) +
                      ",\"wifi4\":" + String(wifi4Count) +
                      ",\"wifi_legacy\":" + String(wifiLegacyCount) +
                      ",\"ble_total\":" + String(totalBle) +
                      ",\"ble5\":" + String(ble5Count) +
                      ",\"ble4\":" + String(ble4Count) +
                      ",\"channels\":" + chJson +
                      ",\"wifi\":" + wifiJson +
                      ",\"ble\":" + bleJson + "}";

  lastScanTime = millis();
  scanInProgress = false;
}

// ===================== WEB UI: MAIN DASHBOARD =====================
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>SpectraC6 - 2.4GHz Wi-Fi & BLE Monitor</title>
<style>
  :root {
    --bg: #0f172a; --card: #1e293b; --border: #334155;
    --text: #f8fafc; --muted: #94a3b8; --accent: #38bdf8;
    --w6: #22c55e; --w4: #eab308; --w3: #ef4444;
    --b5: #818cf8; --b4: #f472b6;
  }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body { font-family: system-ui, -apple-system, sans-serif; background: var(--bg); color: var(--text); padding: 16px; max-width: 1200px; margin: 0 auto; }
  header { display: flex; flex-wrap: wrap; justify-content: space-between; align-items: center; gap: 12px; margin-bottom: 16px; }
  h1 { font-size: 1.25rem; font-weight: 600; }
  .controls { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; font-size: 0.85rem; color: var(--muted); }
  .btn { background: var(--accent); color: #0f172a; border: none; padding: 6px 12px; border-radius: 6px; font-weight: 600; cursor: pointer; text-decoration: none; font-size: 0.82rem; }
  .btn-sec { background: #334155; color: var(--text); }
  .btn:disabled { opacity: 0.5; cursor: wait; }
  .stats { display: grid; grid-template-columns: repeat(auto-fit, minmax(150px, 1fr)); gap: 12px; margin-bottom: 16px; }
  .stat-card { background: var(--card); border: 1px solid var(--border); border-radius: 8px; padding: 12px; }
  .stat-label { font-size: 0.75rem; color: var(--muted); text-transform: uppercase; letter-spacing: 0.05em; }
  .stat-val { font-size: 1.5rem; font-weight: 700; margin-top: 4px; }
  .panel { background: var(--card); border: 1px solid var(--border); border-radius: 8px; padding: 16px; margin-bottom: 16px; overflow-x: auto; }
  .panel h2 { font-size: 1rem; margin-bottom: 12px; color: var(--accent); }
  .chart { display: flex; align-items: flex-end; gap: 8px; height: 140px; padding-top: 20px; border-bottom: 1px solid var(--border); }
  .bar-col { flex: 1; display: flex; flex-direction: column; align-items: center; height: 100%; justify-content: flex-end; }
  .bar { width: 100%; max-width: 42px; background: var(--accent); border-radius: 4px 4px 0 0; transition: height 0.3s; min-height: 2px; }
  .bar.crowded { background: var(--w3); }
  .bar.moderate { background: var(--w4); }
  .bar.clear { background: var(--w6); }
  .bar-num { font-size: 0.75rem; margin-bottom: 4px; font-weight: 600; }
  .bar-lbl { font-size: 0.72rem; color: var(--muted); margin-top: 6px; }
  table { width: 100%; border-collapse: collapse; font-size: 0.85rem; }
  th, td { text-align: left; padding: 8px 10px; border-bottom: 1px solid var(--border); white-space: nowrap; }
  th { color: var(--muted); font-weight: 600; font-size: 0.75rem; text-transform: uppercase; }
  .badge { padding: 2px 8px; border-radius: 999px; font-size: 0.72rem; font-weight: 600; color: #0f172a; }
  .bg-w6 { background: var(--w6); } .bg-w4 { background: var(--w4); } .bg-w3 { background: var(--w3); color: #fff; }
  .bg-b5 { background: var(--b5); } .bg-b4 { background: var(--b4); }
  .mono { font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 0.8rem; }
  .sensor { color: #34d399; font-weight: 600; }
</style>
</head>
<body>
  <header>
    <h1>SpectraC6 &bull; 2.4 GHz Monitor</h1>
    <div class="controls">
      <span id="status">Loading...</span>
      <button class="btn" id="btnScan" onclick="triggerScan()">Scan Now</button>
      <a class="btn btn-sec" href="/wifi">Wi-Fi Setup</a>
    </div>
  </header>

  <div class="stats">
    <div class="stat-card"><div class="stat-label">Wi-Fi APs (CH 1-13)</div><div class="stat-val" id="sWifi">-</div></div>
    <div class="stat-card"><div class="stat-label">Wi-Fi 6 / Wi-Fi 4</div><div class="stat-val" id="sWifiGen">-</div></div>
    <div class="stat-card"><div class="stat-label">BLE Devices</div><div class="stat-val" id="sBle">-</div></div>
    <div class="stat-card"><div class="stat-label">BLE 5.x / 4.x</div><div class="stat-val" id="sBleVer">-</div></div>
  </div>

  <div class="panel">
    <h2>2.4 GHz Channel Congestion (APs per Channel)</h2>
    <div class="chart" id="chChart"></div>
  </div>

  <div class="panel">
    <h2>Nearby Wi-Fi Networks</h2>
    <table>
      <thead><tr><th>CH</th><th>RSSI</th><th>Standard</th><th>SSID</th><th>BSSID</th></tr></thead>
      <tbody id="wifiBody"></tbody>
    </table>
  </div>

  <div class="panel">
    <h2>Nearby Bluetooth Low Energy (BLE) Devices</h2>
    <table>
      <thead><tr><th>RSSI</th><th>Version</th><th>Vendor</th><th>Type / Sensor</th><th>Name</th><th>MAC</th></tr></thead>
      <tbody id="bleBody"></tbody>
    </table>
  </div>

<script>
function badgeClass(val) {
  if (val === 'Wi-Fi 6') return 'bg-w6';
  if (val === 'Wi-Fi 4') return 'bg-w4';
  if (val === 'BLE 5.x') return 'bg-b5';
  if (val === 'BLE 4.x') return 'bg-b4';
  return 'bg-w3';
}

function render(data) {
  document.getElementById('sWifi').textContent = data.wifi_total ?? 0;
  document.getElementById('sWifiGen').textContent = `${data.wifi6 ?? 0} / ${data.wifi4 ?? 0}`;
  document.getElementById('sBle').textContent = data.ble_total ?? 0;
  document.getElementById('sBleVer').textContent = `${data.ble5 ?? 0} / ${data.ble4 ?? 0}`;
  document.getElementById('status').textContent = `${data.mode || ''} | Up ${data.uptime_s ?? 0}s`;

  const chart = document.getElementById('chChart');
  chart.innerHTML = '';
  const maxVal = Math.max(1, ...(data.channels || [1]));
  (data.channels || []).forEach((cnt, idx) => {
    const pct = Math.round((cnt / maxVal) * 100);
    const cls = cnt >= 5 ? 'crowded' : (cnt >= 2 ? 'moderate' : 'clear');
    chart.innerHTML += `
      <div class="bar-col">
        <div class="bar-num">${cnt}</div>
        <div class="bar ${cls}" style="height:${Math.max(4, pct)}%"></div>
        <div class="bar-lbl">CH${idx + 1}</div>
      </div>`;
  });

  const wBody = document.getElementById('wifiBody');
  wBody.innerHTML = '';
  (data.wifi || []).sort((a, b) => b.rssi - a.rssi).forEach(ap => {
    wBody.innerHTML += `
      <tr>
        <td><strong>${ap.ch}</strong></td>
        <td class="mono">${ap.rssi} dBm</td>
        <td><span class="badge ${badgeClass(ap.gen)}">${ap.gen}</span></td>
        <td><strong>${ap.ssid}</strong></td>
        <td class="mono">${ap.bssid}</td>
      </tr>`;
  });

  const bBody = document.getElementById('bleBody');
  bBody.innerHTML = '';
  (data.ble || []).sort((a, b) => b.rssi - a.rssi).forEach(dev => {
    const info = dev.sensor ? `<span class="sensor">${dev.sensor}</span>` : dev.type;
    bBody.innerHTML += `
      <tr>
        <td class="mono">${dev.rssi} dBm</td>
        <td><span class="badge ${badgeClass(dev.ver)}">${dev.ver}</span></td>
        <td><strong>${dev.vendor}</strong></td>
        <td>${info}</td>
        <td>${dev.name || '-'}</td>
        <td class="mono">${dev.mac}</td>
      </tr>`;
  });
}

async function fetchStatus() {
  try {
    const res = await fetch('/api/status');
    const data = await res.json();
    render(data);
  } catch (e) {
    document.getElementById('status').textContent = 'Scanning radio (retrying...)';
  }
}

async function triggerScan() {
  const btn = document.getElementById('btnScan');
  btn.disabled = true;
  document.getElementById('status').textContent = 'Scanning CH 1-13 & BLE...';
  try {
    const res = await fetch('/api/scan');
    const data = await res.json();
    render(data);
  } catch (e) {}
  btn.disabled = false;
}

fetchStatus();
setInterval(fetchStatus, 5000);
</script>
</body>
</html>
)rawliteral";

// ===================== WEB UI: WI-FI CONFIG PORTAL =====================
const char WIFI_CONFIG_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>SpectraC6 - Wi-Fi Configuration</title>
<style>
  :root { --bg: #0f172a; --card: #1e293b; --border: #334155; --text: #f8fafc; --muted: #94a3b8; --accent: #38bdf8; --danger: #ef4444; }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body { font-family: system-ui, -apple-system, sans-serif; background: var(--bg); color: var(--text); padding: 20px; max-width: 480px; margin: 0 auto; }
  .card { background: var(--card); border: 1px solid var(--border); border-radius: 10px; padding: 20px; }
  h1 { font-size: 1.25rem; margin-bottom: 6px; color: var(--accent); }
  p { font-size: 0.85rem; color: var(--muted); margin-bottom: 16px; }
  label { display: block; font-size: 0.8rem; color: var(--muted); margin-bottom: 6px; text-transform: uppercase; }
  input { width: 100%; padding: 10px; border-radius: 6px; border: 1px solid var(--border); background: #0f172a; color: var(--text); font-size: 0.95rem; margin-bottom: 14px; }
  .btn { width: 100%; padding: 10px; border: none; border-radius: 6px; background: var(--accent); color: #0f172a; font-weight: 700; font-size: 0.95rem; cursor: pointer; margin-bottom: 10px; }
  .btn-danger { background: var(--danger); color: #fff; }
  .btn-sec { background: #334155; color: var(--text); display: block; text-align: center; text-decoration: none; }
  .net-list { margin-bottom: 16px; max-height: 180px; overflow-y: auto; border: 1px solid var(--border); border-radius: 6px; }
  .net-item { padding: 8px 12px; border-bottom: 1px solid var(--border); cursor: pointer; display: flex; justify-content: space-between; font-size: 0.85rem; }
  .net-item:hover { background: #334155; }
  .net-item:last-child { border-bottom: none; }
</style>
</head>
<body>
  <div class="card">
    <h1>SpectraC6 Wi-Fi Setup</h1>
    <p>Select a 2.4 GHz network below or enter credentials manually. Saved securely in ESP32 NVS Flash.</p>

    <label>Detected Networks (Click to fill)</label>
    <div class="net-list" id="netList"><div class="net-item">Loading scanned SSIDs...</div></div>

    <form action="/save" method="POST">
      <label for="ssid">Wi-Fi SSID</label>
      <input type="text" id="ssid" name="ssid" required placeholder="Enter Wi-Fi name">

      <label for="pass">Wi-Fi Password</label>
      <input type="password" id="pass" name="pass" placeholder="Leave blank if open network">

      <button type="submit" class="btn">Save &amp; Reboot</button>
    </form>

    <form action="/reset" method="POST" onsubmit="return confirm('Clear saved Wi-Fi credentials and reboot into Setup AP mode?');">
      <button type="submit" class="btn btn-danger">Forget Saved Wi-Fi (Field AP Mode)</button>
    </form>

    <a href="/" class="btn btn-sec">Back to Scanner Dashboard</a>
  </div>

<script>
fetch('/api/status')
  .then(r => r.json())
  .then(data => {
    const list = document.getElementById('netList');
    const seen = new Set();
    const aps = (data.wifi || []).filter(ap => ap.ssid && ap.ssid !== '<Hidden SSID>' && !seen.has(ap.ssid) && seen.add(ap.ssid));
    aps.sort((a, b) => b.rssi - a.rssi);
    if (aps.length === 0) {
      list.innerHTML = '<div class="net-item">No networks cached yet.</div>';
      return;
    }
    list.innerHTML = '';
    aps.forEach(ap => {
      const div = document.createElement('div');
      div.className = 'net-item';
      div.innerHTML = `<span><strong>${ap.ssid}</strong> (CH ${ap.ch})</span><span>${ap.rssi} dBm</span>`;
      div.onclick = () => { document.getElementById('ssid').value = ap.ssid; document.getElementById('pass').focus(); };
      list.appendChild(div);
    });
  })
  .catch(() => {});
</script>
</body>
</html>
)rawliteral";

// ===================== HTTP & PORTAL HANDLERS =====================
void handleRoot() {
  // In Captive Portal mode, show Wi-Fi setup if no SSID is saved yet, otherwise dashboard
  if (isPortalMode && savedSsid.length() == 0) {
    server.send_P(200, "text/html", WIFI_CONFIG_HTML);
  } else {
    server.send_P(200, "text/html", INDEX_HTML);
  }
}

void handleWifiPage() {
  server.send_P(200, "text/html", WIFI_CONFIG_HTML);
}

void handleSaveWifi() {
  if (!server.hasArg("ssid") || server.arg("ssid").length() == 0) {
    server.send(400, "text/plain", "SSID cannot be empty");
    return;
  }
  String newSsid = server.arg("ssid");
  String newPass = server.hasArg("pass") ? server.arg("pass") : "";

  prefs.begin("c6_scanner", false);
  prefs.putString("ssid", newSsid);
  prefs.putString("pass", newPass);
  prefs.end();

  String resp = "<html><body style='font-family:sans-serif;background:#0f172a;color:#f8fafc;padding:24px;'>"
                "<h2>Saved Wi-Fi: " + newSsid + "</h2>"
                "<p>Rebooting ESP32-C6 now. Reconnect to your LAN and open <b>http://" + String(MDNS_HOST) + ".local</b></p>"
                "</body></html>";
  server.send(200, "text/html", resp);
  delay(1500);
  ESP.restart();
}

void handleResetWifi() {
  prefs.begin("c6_scanner", false);
  prefs.clear();
  prefs.end();

  String resp = "<html><body style='font-family:sans-serif;background:#0f172a;color:#f8fafc;padding:24px;'>"
                "<h2>Credentials Cleared</h2>"
                "<p>Rebooting into Field AP mode (<b>" + String(AP_SETUP_SSID) + "</b> at <b>192.168.4.1</b>)...</p>"
                "</body></html>";
  server.send(200, "text/html", resp);
  delay(1500);
  ESP.restart();
}

void handleStatus() {
  server.send(200, "application/json", latestJsonPayload);
}

void handleTriggerScan() {
  if (!scanInProgress) {
    runFullScanCycle();
  }
  server.send(200, "application/json", latestJsonPayload);
}

void handleNotFound() {
  if (isPortalMode) {
    server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/wifi", true);
    server.send(302, "text/plain", "");
  } else {
    server.send(404, "text/plain", "Not Found");
  }
}

void startCaptivePortal() {
  isPortalMode = true;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP_STA); // AP_STA allows hosting SoftAP while scanning CH 1-13
  WiFi.softAP(AP_SETUP_SSID);

  IPAddress apIP = WiFi.softAPIP();
  dnsServer.start(53, "*", apIP);

  Serial.printf("\n[PORTAL MODE] Connect to Wi-Fi '%s' -> Open http://%s\n",
                AP_SETUP_SSID, apIP.toString().c_str());
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== SpectraC6 Booting ===");

  // Load saved Wi-Fi credentials from NVS
  prefs.begin("c6_scanner", true);
  savedSsid = prefs.getString("ssid", "");
  savedPass = prefs.getString("pass", "");
  prefs.end();

  WiFi.mode(WIFI_STA);
  wifi_country_t country = {
    .cc = "VN",
    .schan = 1,
    .nchan = 13,
    .policy = WIFI_COUNTRY_POLICY_MANUAL
  };
  esp_wifi_set_country(&country);

  if (savedSsid.length() > 0) {
    Serial.printf("Connecting to saved Wi-Fi: %s", savedSsid.c_str());
    WiFi.begin(savedSsid.c_str(), savedPass.c_str());

    unsigned long startAttempt = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 10000) {
      delay(500);
      Serial.print(".");
    }

    if (WiFi.status() == WL_CONNECTED) {
      isPortalMode = false;
      Serial.printf("\n[LAN MODE] Connected! IP: http://%s | mDNS: http://%s.local\n",
                    WiFi.localIP().toString().c_str(), MDNS_HOST);
      if (MDNS.begin(MDNS_HOST)) {
        MDNS.addService("http", "tcp", 80);
      }
    } else {
      Serial.println("\nConnection timed out -> Falling back to Captive Portal.");
      startCaptivePortal();
    }
  } else {
    Serial.println("No Wi-Fi credentials in NVS -> Starting Captive Portal.");
    startCaptivePortal();
  }

  // Initialize BLE Scanner
  BLEDevice::init("");
  pBLEScan = BLEDevice::getScan();
  pBLEScan->setActiveScan(BLE_ACTIVE_SCAN);
  pBLEScan->setInterval(100);
  pBLEScan->setWindow(99);

  // Register HTTP Routes
  server.on("/", HTTP_GET, handleRoot);
  server.on("/wifi", HTTP_GET, handleWifiPage);
  server.on("/save", HTTP_POST, handleSaveWifi);
  server.on("/reset", HTTP_POST, handleResetWifi);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/scan", HTTP_GET, handleTriggerScan);
  server.onNotFound(handleNotFound);
  server.begin();

  // Run initial scan so the portal/dashboard immediately has live Wi-Fi & BLE data
  runFullScanCycle();
}

void loop() {
  if (isPortalMode) {
    dnsServer.processNextRequest();
  }
  server.handleClient();

  if (millis() - lastScanTime >= SCAN_INTERVAL_MS && !scanInProgress) {
    runFullScanCycle();
  }
}
