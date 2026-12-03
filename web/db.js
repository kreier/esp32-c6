/**
 * Browser-side SQLite persistence layer (sql.js WASM + IndexedDB).
 * Stores historical Wi-Fi AP sightings, BLE environmental sensor readings
 * (10-min averages & live snapshots), daily battery averages, custom sensor aliases,
 * 10-min channel congestion buckets, and IEEE 802.15.4 Zigbee/Thread nodes.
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
        seen_count INTEGER NOT NULL DEFAULT 1,
        is_live INTEGER NOT NULL DEFAULT 0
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

      CREATE TABLE IF NOT EXISTS sensor_aliases (
        mac TEXT PRIMARY KEY,
        custom_name TEXT NOT NULL,
        updated_at TEXT NOT NULL
      );

      CREATE TABLE IF NOT EXISTS daily_battery (
        mac TEXT NOT NULL,
        day TEXT NOT NULL,
        avg_batt REAL NOT NULL,
        samples INTEGER NOT NULL DEFAULT 1,
        PRIMARY KEY (mac, day)
      );

      CREATE TABLE IF NOT EXISTS channel_history (
        bucket_ts TEXT PRIMARY KEY,
        samples INTEGER NOT NULL,
        wifi_avg_json TEXT NOT NULL,
        z154_avg_json TEXT NOT NULL
      );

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
        packet_count INTEGER NOT NULL DEFAULT 1,
        is_live INTEGER NOT NULL DEFAULT 0
      );
    `);

    // Migrate older v0.2.0 DBs lacking is_live column
    try { db.run('ALTER TABLE wifi_networks ADD COLUMN is_live INTEGER NOT NULL DEFAULT 0;'); } catch {}
    try { db.run('ALTER TABLE ieee154_nodes ADD COLUMN is_live INTEGER NOT NULL DEFAULT 0;'); } catch {}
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

  function resolveC6Timestamp(entryTs, refTs, isUtc) {
    if (!entryTs) return new Date().toISOString();
    if (isUtc) return new Date(entryTs * 1000).toISOString();
    const deltaMs = Math.max(0, (refTs - entryTs) * 1000);
    return new Date(Date.now() - deltaMs).toISOString();
  }

  async function ingestScan(payload, timestampIso = new Date().toISOString()) {
    await init();
    if (!payload || typeof payload !== 'object') return;

    // Support full /api/export JSON containing both snapshot and C6 RAM history
    if (payload.snapshot || payload.channels_10m || payload.wifi_registry) {
      if (payload.snapshot) {
        await ingestScan(payload.snapshot, timestampIso);
      }
      await ingestHistory(payload);
      if (!payload.snapshot && !payload.wifi) return;
    }

    // Mark all Wi-Fi & 802.15.4 entries non-live before updating live set
    if (Array.isArray(payload.wifi)) {
      db.run('UPDATE wifi_networks SET is_live = 0;');
    }
    if (Array.isArray(payload.ieee154)) {
      db.run('UPDATE ieee154_nodes SET is_live = 0;');
    }

    const wifiStmt = db.prepare(`
      INSERT INTO wifi_networks (bssid, ssid, channel, gen, first_seen, last_seen, last_rssi, max_rssi, seen_count, is_live)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, 1, 1)
      ON CONFLICT(bssid) DO UPDATE SET
        ssid = CASE WHEN excluded.ssid != '<Hidden SSID>' THEN excluded.ssid ELSE wifi_networks.ssid END,
        channel = excluded.channel,
        gen = excluded.gen,
        last_seen = excluded.last_seen,
        last_rssi = excluded.last_rssi,
        max_rssi = MAX(wifi_networks.max_rssi, excluded.max_rssi),
        seen_count = wifi_networks.seen_count + 1,
        is_live = 1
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

    const battDay = timestampIso.slice(0, 10);
    const battStmt = db.prepare(`
      INSERT INTO daily_battery (mac, day, avg_batt, samples)
      VALUES (?, ?, ?, 1)
      ON CONFLICT(mac, day) DO UPDATE SET
        avg_batt = ROUND(((daily_battery.avg_batt * daily_battery.samples) + excluded.avg_batt) / (daily_battery.samples + 1), 1),
        samples = daily_battery.samples + 1
    `);

    for (const dev of (payload.ble || [])) {
      const hasNumeric = dev.temp_c !== undefined || dev.humidity !== undefined || dev.battery !== undefined;
      const parsed = hasNumeric ? {} : parseFallbackSensorText(dev.sensor);
      const tempC = dev.temp_c ?? parsed.temp_c ?? null;
      const humidity = dev.humidity ?? parsed.humidity ?? null;
      const battery = dev.battery ?? parsed.battery ?? null;
      const mac = (dev.mac || '').toLowerCase();

      if (tempC !== null || humidity !== null || battery !== null || (dev.sensor && dev.sensor.length > 0)) {
        sensorStmt.run([
          mac,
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
      if (battery !== null && mac) {
        battStmt.run([mac, battDay, battery]);
      }
    }
    sensorStmt.free();
    battStmt.free();

    const zStmt = db.prepare(`
      INSERT INTO ieee154_nodes (node_key, protocol, channel, pan_id, src_addr, frame_type, first_seen, last_seen, last_rssi, lqi, packet_count, is_live)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 1)
      ON CONFLICT(node_key) DO UPDATE SET
        protocol = excluded.protocol,
        channel = excluded.channel,
        frame_type = excluded.frame_type,
        last_seen = excluded.last_seen,
        last_rssi = excluded.last_rssi,
        lqi = excluded.lqi,
        packet_count = ieee154_nodes.packet_count + excluded.packet_count,
        is_live = 1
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

  async function ingestHistory(hist) {
    await init();
    if (!hist || typeof hist !== 'object') return;
    const isUtc = !!hist.utc;
    const refTs = hist.ts || 0;

    // 1. 10-minute channel congestion buckets
    const chStmt = db.prepare(`
      INSERT INTO channel_history (bucket_ts, samples, wifi_avg_json, z154_avg_json)
      VALUES (?, ?, ?, ?)
      ON CONFLICT(bucket_ts) DO UPDATE SET
        samples = MAX(channel_history.samples, excluded.samples),
        wifi_avg_json = excluded.wifi_avg_json,
        z154_avg_json = excluded.z154_avg_json
    `);
    for (const b of (hist.channels_10m || [])) {
      const iso = resolveC6Timestamp(b.ts, refTs, isUtc);
      chStmt.run([iso, b.n || 1, JSON.stringify(b.w || []), JSON.stringify(b.z || [])]);
    }
    chStmt.free();

    // 2. 10-minute sensor averages (deduplicate by mac + recorded_at)
    const checkSensorStmt = db.prepare('SELECT id FROM sensor_readings WHERE mac = ? AND recorded_at = ? LIMIT 1');
    const insSensorStmt = db.prepare(`
      INSERT INTO sensor_readings (mac, name, vendor, temp_c, humidity, battery, rssi, raw_text, recorded_at)
      VALUES (?, ?, 'C6 10m Avg', ?, ?, ?, ?, ?, ?)
    `);
    for (const s of (hist.sensors_10m || [])) {
      const mac = (s.mac || '').toLowerCase();
      if (!mac) continue;
      const iso = resolveC6Timestamp(s.ts, refTs, isUtc);
      checkSensorStmt.bind([mac, iso]);
      const exists = checkSensorStmt.step();
      checkSensorStmt.reset();
      if (!exists) {
        const raw = `${s.temp_c != null ? s.temp_c + '°C ' : ''}${s.humidity != null ? s.humidity + '% ' : ''}(10m avg, n=${s.n || 1})`;
        insSensorStmt.run([
          mac, '', s.temp_c ?? null, s.humidity ?? null, s.battery ?? null, s.rssi ?? -99, raw.trim(), iso
        ]);
      }
    }
    checkSensorStmt.free();
    insSensorStmt.free();

    // 3. Daily battery averages
    const battStmt = db.prepare(`
      INSERT INTO daily_battery (mac, day, avg_batt, samples)
      VALUES (?, ?, ?, ?)
      ON CONFLICT(mac, day) DO UPDATE SET
        avg_batt = excluded.avg_batt,
        samples = MAX(daily_battery.samples, excluded.samples)
    `);
    for (const b of (hist.daily_battery || [])) {
      const mac = (b.mac || '').toLowerCase();
      if (!mac) continue;
      const dayIso = resolveC6Timestamp(b.day_ts, refTs, isUtc).slice(0, 10);
      battStmt.run([mac, dayIso, b.avg_batt, b.n || 1]);
    }
    battStmt.free();

    // 4. Wi-Fi registry (1 row per BSSID)
    const wifiRegStmt = db.prepare(`
      INSERT INTO wifi_networks (bssid, ssid, channel, gen, first_seen, last_seen, last_rssi, max_rssi, seen_count, is_live)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      ON CONFLICT(bssid) DO UPDATE SET
        ssid = CASE WHEN excluded.ssid != '<Hidden SSID>' THEN excluded.ssid ELSE wifi_networks.ssid END,
        channel = excluded.channel,
        gen = excluded.gen,
        last_seen = MAX(wifi_networks.last_seen, excluded.last_seen),
        last_rssi = excluded.last_rssi,
        max_rssi = MAX(wifi_networks.max_rssi, excluded.max_rssi),
        seen_count = MAX(wifi_networks.seen_count, excluded.seen_count),
        is_live = excluded.is_live
    `);
    for (const w of (hist.wifi_registry || [])) {
      if (!w.bssid) continue;
      const iso = resolveC6Timestamp(w.last_ts, refTs, isUtc);
      wifiRegStmt.run([
        w.bssid.toLowerCase(), w.ssid || '<Hidden SSID>', w.ch || 0, w.gen || 'Unknown',
        iso, iso, w.last_rssi ?? -99, w.max_rssi ?? -99, w.seen ?? 1, w.live ? 1 : 0
      ]);
    }
    wifiRegStmt.free();

    // 5. IEEE 802.15.4 registry
    const zRegStmt = db.prepare(`
      INSERT INTO ieee154_nodes (node_key, protocol, channel, pan_id, src_addr, frame_type, first_seen, last_seen, last_rssi, lqi, packet_count, is_live)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      ON CONFLICT(node_key) DO UPDATE SET
        channel = excluded.channel,
        frame_type = excluded.frame_type,
        last_seen = MAX(ieee154_nodes.last_seen, excluded.last_seen),
        last_rssi = excluded.last_rssi,
        lqi = excluded.lqi,
        packet_count = MAX(ieee154_nodes.packet_count, excluded.packet_count),
        is_live = excluded.is_live
    `);
    for (const z of (hist.z154_registry || [])) {
      const key = `${z.proto || '802.15.4'}|${z.ch || 0}|${z.pan || '0x----'}|${z.src || 'anon'}`;
      const iso = resolveC6Timestamp(z.last_ts, refTs, isUtc);
      zRegStmt.run([
        key, z.proto || '802.15.4', z.ch || 0, z.pan || '0x----', z.src || 'anon',
        z.type || 'Frame', iso, iso, z.last_rssi ?? -99, z.lqi ?? 0, z.pkts ?? 1, z.live ? 1 : 0
      ]);
    }
    zRegStmt.free();

    await persist();
  }

  async function setSensorAlias(mac, customName) {
    await init();
    const cleanMac = mac.toLowerCase().trim();
    const cleanName = customName.trim();
    if (!cleanMac) return;
    if (!cleanName) {
      db.run('DELETE FROM sensor_aliases WHERE mac = ?', [cleanMac]);
    } else {
      db.run(`
        INSERT INTO sensor_aliases (mac, custom_name, updated_at)
        VALUES (?, ?, ?)
        ON CONFLICT(mac) DO UPDATE SET
          custom_name = excluded.custom_name,
          updated_at = excluded.updated_at
      `, [cleanMac, cleanName, new Date().toISOString()]);
    }
    await persist();
  }

  function getSensorAliases() {
    if (!db) return {};
    const rows = query('SELECT mac, custom_name FROM sensor_aliases');
    const map = {};
    for (const r of rows) map[r.mac] = r.custom_name;
    return map;
  }

  function getDbStats() {
    if (!db) return null;
    const bytes = db.export().byteLength;
    const pageCount = query('PRAGMA page_count')[0]?.page_count || 0;
    const pageSize = query('PRAGMA page_size')[0]?.page_size || 0;
    const freelistCount = query('PRAGMA freelist_count')[0]?.freelist_count || 0;
    return {
      bytes,
      pageCount,
      pageSize,
      freelistCount,
      wifiCount: query('SELECT COUNT(*) AS c FROM wifi_networks')[0]?.c || 0,
      sensorCount: query('SELECT COUNT(*) AS c FROM sensor_readings')[0]?.c || 0,
      z154Count: query('SELECT COUNT(*) AS c FROM ieee154_nodes')[0]?.c || 0,
      chanBuckets: query('SELECT COUNT(*) AS c FROM channel_history')[0]?.c || 0,
      battRows: query('SELECT COUNT(*) AS c FROM daily_battery')[0]?.c || 0,
      aliasCount: query('SELECT COUNT(*) AS c FROM sensor_aliases')[0]?.c || 0
    };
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
    ingestHistory,
    setSensorAlias,
    getSensorAliases,
    getDbStats,
    query,
    execRaw,
    exportBytes,
    importBytes,
    reset
  };
})();
