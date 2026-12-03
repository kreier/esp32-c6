/**
 * Browser-side SQLite persistence layer (sql.js WASM + IndexedDB).
 * Stores historical Wi-Fi AP sightings, BLE environmental sensor readings
 * (Xiaomi MiBeacon / Qingping / PVVX), and IEEE 802.15.4 Zigbee/Thread nodes.
 */
const SpectraDB = (() => {
  const IDB_NAME = 'spectrac6-sqlite-store';
  const IDB_STORE = 'dbfiles';
  const IDB_KEY = 'main.sqlite';

  let SQL = null;
  let db = null;

  function openIDB() {
    return new Promise((resolve, reject) => {
      const req = indexedDB.open(IDB_NAME, 1);
      req.onupgradeneeded = () => {
        if (!req.result.objectStoreNames.contains(IDB_STORE)) {
          req.result.createObjectStore(IDB_STORE);
        }
      };
      req.onsuccess = () => resolve(req.result);
      req.onerror = () => reject(req.error);
    });
  }

  async function idbGet(key) {
    const idb = await openIDB();
    return new Promise((resolve, reject) => {
      const tx = idb.transaction(IDB_STORE, 'readonly');
      const req = tx.objectStore(IDB_STORE).get(key);
      req.onsuccess = () => resolve(req.result || null);
      req.onerror = () => reject(req.error);
    });
  }

  async function idbSet(key, val) {
    const idb = await openIDB();
    return new Promise((resolve, reject) => {
      const tx = idb.transaction(IDB_STORE, 'readwrite');
      tx.objectStore(IDB_STORE).put(val, key);
      tx.oncomplete = () => resolve();
      tx.onerror = () => reject(tx.error);
    });
  }

  function ensureSchema() {
    db.run(`
      CREATE TABLE IF NOT EXISTS wifi_networks (
        bssid TEXT PRIMARY KEY,
        ssid TEXT NOT NULL,
        channel INTEGER,
        gen TEXT,
        first_seen TEXT NOT NULL,
        last_seen TEXT NOT NULL,
        last_rssi INTEGER,
        max_rssi INTEGER,
        seen_count INTEGER NOT NULL DEFAULT 1
      );

      CREATE TABLE IF NOT EXISTS sensor_readings (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        mac TEXT NOT NULL,
        name TEXT,
        vendor TEXT,
        temp_c REAL,
        humidity REAL,
        battery INTEGER,
        rssi INTEGER,
        raw_text TEXT,
        recorded_at TEXT NOT NULL
      );

      CREATE INDEX IF NOT EXISTS idx_sensor_mac_time
        ON sensor_readings(mac, recorded_at DESC);

      CREATE TABLE IF NOT EXISTS ieee154_nodes (
        node_key TEXT PRIMARY KEY,
        protocol TEXT NOT NULL,
        channel INTEGER,
        pan_id TEXT,
        src_addr TEXT,
        frame_type TEXT,
        first_seen TEXT NOT NULL,
        last_seen TEXT NOT NULL,
        last_rssi INTEGER,
        lqi INTEGER,
        packet_count INTEGER NOT NULL DEFAULT 1
      );
    `);
  }

  async function init() {
    if (db) return db;
    SQL = await initSqlJs({
      locateFile: (file) => `https://cdnjs.cloudflare.com/ajax/libs/sql.js/1.10.3/${file}`
    });
    const savedBytes = await idbGet(IDB_KEY);
    db = savedBytes ? new SQL.Database(new Uint8Array(savedBytes)) : new SQL.Database();
    ensureSchema();
    await persist();
    return db;
  }

  async function persist() {
    if (!db) return;
    const data = db.export();
    await idbSet(IDB_KEY, data);
  }

  function parseFallbackSensorText(text) {
    if (!text) return {};
    const out = {};
    const tMatch = text.match(/(-?\d+(?:\.\d+)?)\s*°?C/i);
    const hMatch = text.match(/(\d+(?:\.\d+)?)\s*%/);
    const bMatch = text.match(/Batt:\s*(\d+)\s*%/i);
    if (tMatch) out.temp_c = parseFloat(tMatch[1]);
    if (hMatch) out.humidity = parseFloat(hMatch[1]);
    if (bMatch) out.battery = parseInt(bMatch[1], 10);
    return out;
  }

  async function ingestScan(payload, timestampIso = new Date().toISOString()) {
    await init();
    if (!payload) return;

    const wifiStmt = db.prepare(`
      INSERT INTO wifi_networks (bssid, ssid, channel, gen, first_seen, last_seen, last_rssi, max_rssi, seen_count)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, 1)
      ON CONFLICT(bssid) DO UPDATE SET
        ssid = CASE WHEN excluded.ssid != '<Hidden SSID>' THEN excluded.ssid ELSE wifi_networks.ssid END,
        channel = excluded.channel,
        gen = excluded.gen,
        last_seen = excluded.last_seen,
        last_rssi = excluded.last_rssi,
        max_rssi = MAX(wifi_networks.max_rssi, excluded.max_rssi),
        seen_count = wifi_networks.seen_count + 1
    `);

    for (const ap of (payload.wifi || [])) {
      if (!ap.bssid) continue;
      wifiStmt.run([
        ap.bssid.toLowerCase(),
        ap.ssid || '<Hidden SSID>',
        ap.ch || 0,
        ap.gen || 'Unknown',
        timestampIso,
        timestampIso,
        ap.rssi ?? -99,
        ap.rssi ?? -99
      ]);
    }
    wifiStmt.free();

    const sensorStmt = db.prepare(`
      INSERT INTO sensor_readings (mac, name, vendor, temp_c, humidity, battery, rssi, raw_text, recorded_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
    `);

    for (const dev of (payload.ble || [])) {
      const hasNumeric = dev.temp_c !== undefined || dev.humidity !== undefined || dev.battery !== undefined;
      const parsed = hasNumeric ? {} : parseFallbackSensorText(dev.sensor);
      const tempC = dev.temp_c ?? parsed.temp_c ?? null;
      const humidity = dev.humidity ?? parsed.humidity ?? null;
      const battery = dev.battery ?? parsed.battery ?? null;

      if (tempC !== null || humidity !== null || battery !== null || (dev.sensor && dev.sensor.length > 0)) {
        sensorStmt.run([
          (dev.mac || '').toLowerCase(),
          dev.name || '',
          dev.vendor || 'Unknown',
          tempC,
          humidity,
          battery,
          dev.rssi ?? -99,
          dev.sensor || '',
          timestampIso
        ]);
      }
    }
    sensorStmt.free();

    const zStmt = db.prepare(`
      INSERT INTO ieee154_nodes (node_key, protocol, channel, pan_id, src_addr, frame_type, first_seen, last_seen, last_rssi, lqi, packet_count)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      ON CONFLICT(node_key) DO UPDATE SET
        protocol = excluded.protocol,
        channel = excluded.channel,
        frame_type = excluded.frame_type,
        last_seen = excluded.last_seen,
        last_rssi = excluded.last_rssi,
        lqi = excluded.lqi,
        packet_count = ieee154_nodes.packet_count + excluded.packet_count
    `);

    for (const node of (payload.ieee154 || [])) {
      const pan = node.pan || '0x----';
      const src = node.src || 'unknown';
      const key = `${node.proto || '802.15.4'}|${node.ch || 0}|${pan}|${src}`;
      zStmt.run([
        key,
        node.proto || '802.15.4',
        node.ch || 0,
        pan,
        src,
        node.type || 'Frame',
        timestampIso,
        timestampIso,
        node.rssi ?? -99,
        node.lqi ?? 0,
        node.pkts ?? 1
      ]);
    }
    zStmt.free();

    await persist();
  }

  function query(sql, params = []) {
    if (!db) return [];
    const stmt = db.prepare(sql);
    if (params.length) stmt.bind(params);
    const rows = [];
    while (stmt.step()) {
      rows.push(stmt.getAsObject());
    }
    stmt.free();
    return rows;
  }

  function execRaw(sql) {
    if (!db) return [];
    return db.exec(sql);
  }

  function exportBytes() {
    if (!db) return new Uint8Array();
    return db.export();
  }

  async function importBytes(uint8Array) {
    await init();
    db.close();
    db = new SQL.Database(uint8Array);
    ensureSchema();
    await persist();
  }

  async function reset() {
    await init();
    db.close();
    db = new SQL.Database();
    ensureSchema();
    await persist();
  }

  return {
    init,
    ingestScan,
    query,
    execRaw,
    exportBytes,
    importBytes,
    reset
  };
})();
