const http = require("http");
const fs = require("fs");
const path = require("path");

const HOST = process.env.HOST || "127.0.0.1";
const PORT = Number(process.env.PORT || 8000);
const BGM_DIR = path.join(__dirname, "bgm");
const PCM_CACHE_DIR = path.join(__dirname, ".pcm_cache");
const EXPERIMENT_LOG_DIR = path.join(__dirname, "experiment_logs");
const PCM_RATE = 22050;
const PCM_CHANNELS = 2;
const PCM_FILTERS = {
  default: {
    label: "default",
    chain: "pan=stereo|c0=0.5*FL+0.5*FR|c1=0.5*FL+0.5*FR,highpass=f=120,lowpass=f=8000,volume=0.45",
  },
  soft: {
    label: "soft: lower bass, limiter",
    chain: "pan=stereo|c0=0.5*FL+0.5*FR|c1=0.5*FL+0.5*FR,highpass=f=220,lowpass=f=6000,volume=0.65,alimiter=limit=0.55",
  },
  narrow: {
    label: "narrow: bone-conduction band",
    chain: "pan=stereo|c0=0.5*FL+0.5*FR|c1=0.5*FL+0.5*FR,highpass=f=420,lowpass=f=4200,volume=0.85,alimiter=limit=0.50",
  },
  thin: {
    label: "thin: anti-rattle voice band",
    chain: "pan=stereo|c0=0.5*FL+0.5*FR|c1=0.5*FL+0.5*FR,highpass=f=750,lowpass=f=3000,volume=1.00,alimiter=limit=0.45",
  },
};

const TRACKS = [
  "M1宽频粉噪.mp3",
  "ceshi (2).m4a",
  "ceshi (4).m4a",
  "ceshi (5).m4a",
  "ceshi (6).m4a",
  "M5.mp3",
];
const TRACK_PCM_GAINS = {
  2: 5.0,
  3: 5.0,
  4: 4.0,
  5: 4.0,
};
const TRACK_FILTER_OVERRIDES = {};

const MIME_TYPES = {
  ".mp3": "audio/mpeg",
  ".wav": "audio/wav",
  ".m4a": "audio/mp4",
  ".aac": "audio/aac",
  ".flac": "audio/flac",
};

fs.mkdirSync(PCM_CACHE_DIR, { recursive: true });
fs.mkdirSync(EXPERIMENT_LOG_DIR, { recursive: true });

let activeExperiment = null;

function sendText(res, status, text) {
  res.writeHead(status, {
    "Content-Type": "text/plain; charset=utf-8",
    "Content-Length": Buffer.byteLength(text),
  });
  res.end(text);
}

function sendJson(res, status, data) {
  const text = JSON.stringify(data, null, 2);
  res.writeHead(status, {
    "Content-Type": "application/json; charset=utf-8",
    "Content-Length": Buffer.byteLength(text),
  });
  res.end(text);
}

function readJsonBody(req, callback) {
  let raw = "";
  req.on("data", (chunk) => {
    raw += chunk;
    if (raw.length > 64 * 1024) {
      req.destroy();
    }
  });
  req.on("end", () => {
    try {
      callback(null, raw ? JSON.parse(raw) : {});
    } catch (err) {
      callback(err);
    }
  });
  req.on("error", (err) => callback(err));
}

function timestampForFolder(date = new Date()) {
  const pad = (n) => String(n).padStart(2, "0");
  return `${date.getFullYear()}${pad(date.getMonth() + 1)}${pad(date.getDate())}_${pad(date.getHours())}${pad(date.getMinutes())}${pad(date.getSeconds())}`;
}

function csvCell(value) {
  if (value === undefined || value === null) {
    return "";
  }
  const text = String(value);
  if (/[",\r\n]/.test(text)) {
    return `"${text.replace(/"/g, '""')}"`;
  }
  return text;
}

function appendCsv(filePath, values) {
  fs.appendFileSync(filePath, `${values.map(csvCell).join(",")}\n`, "utf8");
}

function writeExperimentSummary() {
  if (!activeExperiment) {
    return;
  }
  fs.writeFileSync(
    activeExperiment.summaryPath,
    JSON.stringify(activeExperiment.summary, null, 2),
    "utf8"
  );
}

function finishActiveExperiment(reason = "stopped") {
  if (!activeExperiment) {
    return null;
  }
  const now = new Date();
  activeExperiment.summary.status = reason;
  activeExperiment.summary.serverEndIso = now.toISOString();
  activeExperiment.summary.durationMs = Date.now() - activeExperiment.startedAtMs;
  activeExperiment.summary.chewCount = activeExperiment.chewCount;
  activeExperiment.summary.firstChewClientMs = activeExperiment.firstChewClientMs;
  activeExperiment.summary.lastChewClientMs = activeExperiment.lastChewClientMs;
  activeExperiment.summary.chewSpanMs =
    activeExperiment.firstChewClientMs !== null && activeExperiment.lastChewClientMs !== null
      ? activeExperiment.lastChewClientMs - activeExperiment.firstChewClientMs
      : 0;
  writeExperimentSummary();
  fs.appendFileSync(activeExperiment.eventsPath, `[${now.toISOString()}] experiment ${reason}\n`, "utf8");
  const finished = activeExperiment;
  activeExperiment = null;
  return finished.summary;
}

function startExperiment(payload, req) {
  if (activeExperiment) {
    finishActiveExperiment("auto_stopped_by_new_start");
  }

  const now = new Date();
  const idBase = `exp_${timestampForFolder(now)}`;
  let id = idBase;
  let dir = path.join(EXPERIMENT_LOG_DIR, id);
  let suffix = 1;
  while (fs.existsSync(dir)) {
    id = `${idBase}_${suffix++}`;
    dir = path.join(EXPERIMENT_LOG_DIR, id);
  }
  fs.mkdirSync(dir, { recursive: true });

  activeExperiment = {
    id,
    dir,
    startedAtMs: Date.now(),
    chewCount: 0,
    firstChewClientMs: null,
    lastChewClientMs: null,
    summaryPath: path.join(dir, "summary.json"),
    chewPath: path.join(dir, "chew_events.csv"),
    imuPath: path.join(dir, "imu_samples.csv"),
    eventsPath: path.join(dir, "events.log"),
    summary: {
      id,
      status: "running",
      serverStartIso: now.toISOString(),
      startPayload: {
        hapticMode: payload.hapticMode,
        audioMode: payload.audioMode,
        audioTrack: payload.audioTrack,
        pcmGainPercent: payload.pcmGainPercent,
        audioOnlyMode: payload.audioOnlyMode,
      },
      chewCount: 0,
      durationMs: 0,
      firstChewClientMs: null,
      lastChewClientMs: null,
      chewSpanMs: 0,
    },
  };

  appendCsv(activeExperiment.chewPath, [
    "server_iso",
    "client_ms",
    "elapsed_ms",
    "chew_index",
    "haptic_mode",
    "audio_mode",
    "audio_track",
    "x",
    "y",
    "z",
    "mag",
    "jerk",
    "linear_event_count",
    "no_event_polls",
    "ignored_events",
  ]);
  appendCsv(activeExperiment.imuPath, [
    "server_iso",
    "client_ms",
    "elapsed_ms",
    "haptic_mode",
    "audio_mode",
    "audio_track",
    "x",
    "y",
    "z",
    "mag",
    "jerk",
    "linear_event_count",
    "no_event_polls",
    "ignored_events",
  ]);
  fs.writeFileSync(activeExperiment.eventsPath, `[${now.toISOString()}] experiment started\n`, "utf8");
  writeExperimentSummary();
  return activeExperiment.summary;
}

function handleExperimentPost(req, res, kind) {
  readJsonBody(req, (err, payload) => {
    if (err) {
      sendJson(res, 400, { ok: false, error: err.message });
      return;
    }

    try {
      if (kind === "start") {
        const summary = startExperiment(payload, req);
        sendJson(res, 200, { ok: true, summary });
        return;
      }

      if (kind === "stop") {
        const summary = finishActiveExperiment("stopped");
        sendJson(res, 200, { ok: true, summary });
        return;
      }

      if (!activeExperiment) {
        sendJson(res, 409, { ok: false, error: "No active experiment" });
        return;
      }

      const now = new Date();
      if (kind === "chew") {
        activeExperiment.chewCount += 1;
        const clientMs = Number(payload.clientMs || 0);
        if (activeExperiment.firstChewClientMs === null) {
          activeExperiment.firstChewClientMs = clientMs;
        }
        activeExperiment.lastChewClientMs = clientMs;
        appendCsv(activeExperiment.chewPath, [
          now.toISOString(),
          payload.clientMs,
          payload.elapsedMs,
          activeExperiment.chewCount,
          payload.hapticMode,
          payload.audioMode,
          payload.audioTrack,
          payload.x,
          payload.y,
          payload.z,
          payload.mag,
          payload.jerk,
          payload.linearEventCount,
          payload.noEventPolls,
          payload.ignoredEvents,
        ]);
        activeExperiment.summary.chewCount = activeExperiment.chewCount;
        writeExperimentSummary();
      } else if (kind === "imu") {
        appendCsv(activeExperiment.imuPath, [
          now.toISOString(),
          payload.clientMs,
          payload.elapsedMs,
          payload.hapticMode,
          payload.audioMode,
          payload.audioTrack,
          payload.x,
          payload.y,
          payload.z,
          payload.mag,
          payload.jerk,
          payload.linearEventCount,
          payload.noEventPolls,
          payload.ignoredEvents,
        ]);
      }

      sendJson(res, 200, { ok: true, id: activeExperiment.id, chewCount: activeExperiment.chewCount });
    } catch (err2) {
      sendJson(res, 500, { ok: false, error: err2.message });
    }
  });
}

function getTrackPath(trackNumber) {
  const index = Number(trackNumber) - 1;
  if (!Number.isInteger(index) || index < 0 || index >= TRACKS.length) {
    return null;
  }
  return path.resolve(BGM_DIR, TRACKS[index]);
}

function getPcmFilter(req, trackNumber = null) {
  const parsed = new URL(req.url, `http://${HOST}:${PORT}`);
  const profile = parsed.searchParams.get("profile") || "default";
  const trackOverride = TRACK_FILTER_OVERRIDES[Number(trackNumber)];
  const base = profile === "default" && trackOverride ? trackOverride : (PCM_FILTERS[profile] || PCM_FILTERS.default);
  const gain = TRACK_PCM_GAINS[Number(trackNumber)] || 1.0;
  if (gain === 1.0) {
    return base;
  }

  return {
    label: `${base.label}; track gain x${gain}`,
    chain: `${base.chain},volume=${gain},alimiter=limit=0.85`,
  };
}

function pcmCachePath(trackNumber, filter) {
  const safeLabel = filter.label.replace(/[^a-z0-9]+/gi, "_").replace(/^_+|_+$/g, "").toLowerCase();
  return path.join(PCM_CACHE_DIR, `track${trackNumber}_${PCM_RATE}hz_${safeLabel}.pcm`);
}

function ensurePcmCache(trackNumber, filePath, filter) {
  const cachePath = pcmCachePath(trackNumber, filter);
  const sourceStat = fs.statSync(filePath);

  if (fs.existsSync(cachePath)) {
    const cacheStat = fs.statSync(cachePath);
    if (cacheStat.size > 0 && cacheStat.mtimeMs >= sourceStat.mtimeMs) {
      return cachePath;
    }
  }

  console.log(`[CACHE] Decoding ${path.basename(filePath)} -> ${path.basename(cachePath)} filter=${filter.label}`);
  const { spawnSync } = require("child_process");
  const result = spawnSync("ffmpeg", [
    "-hide_banner",
    "-loglevel",
    "error",
    "-y",
    "-nostdin",
    "-i",
    filePath,
    "-vn",
    "-af",
    filter.chain,
    "-f",
    "s16le",
    "-ac",
    String(PCM_CHANNELS),
    "-ar",
    String(PCM_RATE),
    cachePath,
  ], {
    windowsHide: true,
    encoding: "utf8",
  });

  if (result.status !== 0) {
    throw new Error(`ffmpeg cache decode failed: ${result.stderr || result.error || result.status}`);
  }

  return cachePath;
}

function warmDefaultPcmCaches() {
  console.log("[CACHE] Warming default PCM caches for tracks 1-6...");
  for (let i = 1; i <= TRACKS.length; i++) {
    const filePath = getTrackPath(i);
    if (!filePath || !fs.existsSync(filePath)) {
      console.log(`[CACHE] Track ${i} missing; skipped.`);
      continue;
    }

    try {
      const cachePath = ensurePcmCache(String(i), filePath, getPcmFilter({ url: "/pcm/1" }, i));
      console.log(`[CACHE] Track ${i} ready: ${path.basename(cachePath)}`);
    } catch (err) {
      console.log(`[CACHE] Track ${i} failed: ${err.message}`);
    }
  }
  console.log("[CACHE] Default PCM cache warmup complete.");
}

function getRequestInfo(reqUrl) {
  const parsed = new URL(reqUrl, `http://${HOST}:${PORT}`);
  const pathname = parsed.pathname;
  let decoded;
  try { decoded = decodeURIComponent(pathname); } catch { return null; }
  let relative = decoded.replace(/^\/+/, "");
  let audioOnly = parsed.searchParams.has("audio");
  let streamMode = parsed.searchParams.has("stream");

  if (relative === "M5_audio.mp3") {
    relative = "M5.mp3";
    audioOnly = true;
  }

  if (relative === "M5_stream.mp3") {
    relative = "M5.mp3";
    audioOnly = true;
    streamMode = true;
  }

  const fullPath = path.resolve(BGM_DIR, relative);

  if (!fullPath.startsWith(path.resolve(BGM_DIR) + path.sep)) {
    return null;
  }
  return {
    filePath: fullPath,
    audioOnly,
    streamMode,
  };
}

function mp3AudioOffset(filePath) {
  const fd = fs.openSync(filePath, "r");
  try {
    const stat = fs.fstatSync(fd);
    const probeSize = Math.min(stat.size, 2 * 1024 * 1024);
    const buffer = Buffer.alloc(probeSize);
    fs.readSync(fd, buffer, 0, probeSize, 0);

    let start = 0;
    if (buffer.slice(0, 3).toString() === "ID3" && probeSize >= 10) {
      const tagSize =
        ((buffer[6] & 0x7f) << 21) |
        ((buffer[7] & 0x7f) << 14) |
        ((buffer[8] & 0x7f) << 7) |
        (buffer[9] & 0x7f);
      start = tagSize + 10;
    }

    for (let i = start; i < probeSize - 1; i++) {
      if (buffer[i] === 0xff && (buffer[i + 1] & 0xe0) === 0xe0) {
        return i;
      }
    }
    return start;
  } finally {
    fs.closeSync(fd);
  }
}

function serveFile(req, res, filePath, audioOnly) {
  const stat = fs.statSync(filePath);
  const ext = path.extname(filePath).toLowerCase();
  const contentType = MIME_TYPES[ext] || "application/octet-stream";
  const offset = audioOnly && ext === ".mp3" ? mp3AudioOffset(filePath) : 0;
  const total = stat.size - offset;
  const range = req.headers.range;
  const requestLabel = `${req.socket.remoteAddress} ${req.method} ${req.url}`;

  console.log(
    `[REQ] ${requestLabel} range=${range || "none"} audioOnly=${audioOnly ? "yes" : "no"} offset=${offset} total=${total}`
  );

  res.on("close", () => {
    console.log(`[CLOSE] ${requestLabel} bytesWritten=${res.socket ? res.socket.bytesWritten : "n/a"}`);
  });

  res.setHeader("Accept-Ranges", "bytes");
  res.setHeader("Content-Type", contentType);
  res.setHeader("Cache-Control", "no-store");

  if (range) {
    const match = /^bytes=(\d*)-(\d*)$/.exec(range);
    if (!match) {
      res.writeHead(416, { "Content-Range": `bytes */${total}` });
      res.end();
      return;
    }

    const start = match[1] === "" ? 0 : Number(match[1]);
    const end = match[2] === "" ? total - 1 : Number(match[2]);

    if (Number.isNaN(start) || Number.isNaN(end) || start > end || start >= total) {
      res.writeHead(416, { "Content-Range": `bytes */${total}` });
      res.end();
      return;
    }

    const safeEnd = Math.min(end, total - 1);
    const chunkSize = safeEnd - start + 1;
    res.writeHead(206, {
      "Content-Length": chunkSize,
      "Content-Range": `bytes ${start}-${safeEnd}/${total}`,
    });

    console.log(`[RES] ${requestLabel} status=206 contentRange=bytes ${start}-${safeEnd}/${total}`);

    if (req.method === "HEAD") {
      res.end();
      return;
    }

    fs.createReadStream(filePath, { start: start + offset, end: safeEnd + offset }).pipe(res);
    return;
  }

  res.writeHead(200, { "Content-Length": total });
  console.log(`[RES] ${requestLabel} status=200 contentLength=${total}`);
  if (req.method === "HEAD") {
    res.end();
    return;
  }
  fs.createReadStream(filePath, { start: offset }).pipe(res);
}

function streamMp3Forever(req, res, filePath, audioOnly) {
  const ext = path.extname(filePath).toLowerCase();
  const contentType = MIME_TYPES[ext] || "application/octet-stream";
  const offset = audioOnly && ext === ".mp3" ? mp3AudioOffset(filePath) : 0;
  const requestLabel = `${req.socket.remoteAddress} ${req.method} ${req.url}`;

  console.log(`[REQ] ${requestLabel} stream=yes audioOnly=${audioOnly ? "yes" : "no"} offset=${offset}`);

  res.writeHead(200, {
    "Content-Type": contentType,
    "Cache-Control": "no-store",
    "Connection": "keep-alive",
  });

  if (req.method === "HEAD") {
    res.end();
    return;
  }

  let closed = false;
  res.on("close", () => {
    closed = true;
    console.log(`[CLOSE] ${requestLabel} stream=yes bytesWritten=${res.socket ? res.socket.bytesWritten : "n/a"}`);
  });

  const pump = () => {
    if (closed) {
      return;
    }

    const input = fs.createReadStream(filePath, {
      start: offset,
      highWaterMark: 16 * 1024,
    });

    input.on("data", (chunk) => {
      if (closed) {
        input.destroy();
        return;
      }
      if (!res.write(chunk)) {
        input.pause();
        res.once("drain", () => {
          if (!closed) input.resume();
        });
      }
    });

    input.on("end", () => {
      if (!closed) {
        setTimeout(pump, 20);
      }
    });

    input.on("error", (err) => {
      console.log(`[ERROR] ${requestLabel} ${err.message}`);
      if (!closed) res.end();
    });
  };

  pump();
}

function streamPcm(req, res, trackNumber) {
  const filePath = getTrackPath(trackNumber);
  const requestLabel = `${req.socket.remoteAddress} ${req.method} ${req.url}`;
  const filter = getPcmFilter(req, trackNumber);

  if (!filePath || !fs.existsSync(filePath)) {
    sendText(res, 404, "Track not found");
    return;
  }

  let cachePath;
  try {
    cachePath = ensurePcmCache(trackNumber, filePath, filter);
  } catch (err) {
    console.log(`[ERROR] ${requestLabel} ${err.message}`);
    sendText(res, 500, err.message);
    return;
  }

  console.log(`[REQ] ${requestLabel} pcm-cache-stream=yes file=${path.basename(filePath)} filter=${filter.label}`);

  res.writeHead(200, {
    "Content-Type": "application/octet-stream",
    "X-Audio-Format": `s16le; rate=${PCM_RATE}; channels=${PCM_CHANNELS}`,
    "X-Audio-Filter": filter.label,
    "X-Audio-Source": "predecoded-pcm-file",
    "Cache-Control": "no-store",
    "Connection": "keep-alive",
  });

  if (req.method === "HEAD") {
    res.end();
    return;
  }

  let closed = false;
  let input = null;

  const pump = () => {
    if (closed) {
      return;
    }

    input = fs.createReadStream(cachePath, {
      highWaterMark: 16 * 1024,
    });

    input.on("data", (chunk) => {
      if (closed) {
        input.destroy();
        return;
      }
      if (!res.write(chunk)) {
        input.pause();
        res.once("drain", () => {
          if (!closed && input) input.resume();
        });
      }
    });

    input.on("end", () => {
      if (!closed) {
        setImmediate(pump);
      }
    });

    input.on("error", (err) => {
      console.log(`[ERROR] ${requestLabel} ${err.message}`);
      if (!closed) res.end();
    });
  };

  pump();

  res.on("close", () => {
    closed = true;
    if (input) {
      input.destroy();
    }
    console.log(`[CLOSE] ${requestLabel} pcm-cache-stream=yes bytesWritten=${res.socket ? res.socket.bytesWritten : "n/a"}`);
  });
}

function streamPcmSilence(req, res) {
  const requestLabel = `${req.socket.remoteAddress} ${req.method} ${req.url}`;
  console.log(`[REQ] ${requestLabel} pcm-silence=yes`);

  res.writeHead(200, {
    "Content-Type": "application/octet-stream",
    "X-Audio-Format": `s16le; rate=${PCM_RATE}; channels=${PCM_CHANNELS}`,
    "Cache-Control": "no-store",
    "Connection": "keep-alive",
  });

  if (req.method === "HEAD") {
    res.end();
    return;
  }

  const bytesPerSecond = PCM_RATE * PCM_CHANNELS * 2;
  const chunk = Buffer.alloc(Math.floor(bytesPerSecond / 20));
  const timer = setInterval(() => {
    if (!res.write(chunk)) {
      return;
    }
  }, 50);

  res.on("close", () => {
    clearInterval(timer);
    console.log(`[CLOSE] ${requestLabel} pcm-silence=yes bytesWritten=${res.socket ? res.socket.bytesWritten : "n/a"}`);
  });
}

function streamPcmTone(req, res) {
  const requestLabel = `${req.socket.remoteAddress} ${req.method} ${req.url}`;
  const parsed = new URL(req.url, `http://${HOST}:${PORT}`);
  const toneHz = Number(parsed.searchParams.get("hz") || "1000");
  const gain = Number(parsed.searchParams.get("gain") || "0.20");
  const safeHz = Number.isFinite(toneHz) && toneHz > 20 && toneHz < 8000 ? toneHz : 1000;
  const safeGain = Number.isFinite(gain) && gain > 0 && gain <= 1 ? gain : 0.20;

  console.log(`[REQ] ${requestLabel} pcm-tone=yes hz=${safeHz} gain=${safeGain}`);

  res.writeHead(200, {
    "Content-Type": "application/octet-stream",
    "X-Audio-Format": `s16le; rate=${PCM_RATE}; channels=${PCM_CHANNELS}`,
    "X-Audio-Filter": `network sine ${safeHz}Hz gain=${safeGain}`,
    "Cache-Control": "no-store",
    "Connection": "keep-alive",
  });

  if (req.method === "HEAD") {
    res.end();
    return;
  }

  const framesPerChunk = Math.floor(PCM_RATE / 20);
  const chunk = Buffer.alloc(framesPerChunk * PCM_CHANNELS * 2);
  let phase = 0;
  const phaseStep = (2 * Math.PI * safeHz) / PCM_RATE;
  const amplitude = Math.floor(32767 * safeGain);

  const timer = setInterval(() => {
    for (let i = 0; i < framesPerChunk; i++) {
      const sample = Math.max(-32768, Math.min(32767, Math.round(Math.sin(phase) * amplitude)));
      for (let ch = 0; ch < PCM_CHANNELS; ch++) {
        const offset = (i * PCM_CHANNELS + ch) * 2;
        chunk.writeInt16LE(sample, offset);
      }
      phase += phaseStep;
      if (phase >= 2 * Math.PI) phase -= 2 * Math.PI;
    }
    res.write(chunk);
  }, 50);

  res.on("close", () => {
    clearInterval(timer);
    console.log(`[CLOSE] ${requestLabel} pcm-tone=yes bytesWritten=${res.socket ? res.socket.bytesWritten : "n/a"}`);
  });
}

const server = http.createServer((req, res) => {
  const parsed = new URL(req.url, `http://${HOST}:${PORT}`);
  if (req.method === "POST" && parsed.pathname.startsWith("/experiment/")) {
    const kind = parsed.pathname.slice("/experiment/".length);
    if (["start", "imu", "chew", "stop"].includes(kind)) {
      handleExperimentPost(req, res, kind);
      return;
    }
    sendJson(res, 404, { ok: false, error: "Unknown experiment endpoint" });
    return;
  }

  if (req.method !== "GET" && req.method !== "HEAD") {
    sendText(res, 405, "Method not allowed");
    return;
  }

  if (parsed.pathname === "/pcm/silence") {
    streamPcmSilence(req, res);
    return;
  }

  if (parsed.pathname === "/pcm/tone") {
    streamPcmTone(req, res);
    return;
  }

  const pcmMatch = /^\/pcm\/([1-6])$/.exec(parsed.pathname);
  if (pcmMatch) {
    streamPcm(req, res, pcmMatch[1]);
    return;
  }

  const info = getRequestInfo(req.url);
  if (!info || !fs.existsSync(info.filePath) || !fs.statSync(info.filePath).isFile()) {
    sendText(res, 404, "Not found");
    return;
  }

  try {
    if (info.streamMode) {
      streamMp3Forever(req, res, info.filePath, info.audioOnly);
    } else {
      serveFile(req, res, info.filePath, info.audioOnly);
    }
  } catch (err) {
    sendText(res, 500, `Server error: ${err.message}`);
  }
});

server.listen(PORT, HOST, () => {
  warmDefaultPcmCaches();
  console.log(`BGM server: http://${HOST}:${PORT}/`);
  console.log(`Serving: ${BGM_DIR}`);
  console.log("Range requests: enabled");
});
